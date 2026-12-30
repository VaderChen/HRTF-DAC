#include "airplay.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include "ap2_hap.h"
#include "apple_clock.h"
#include "audio_input.h"
#include "audio_task.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "mdns.h"
#include "mdns_airplay.h"
#include "rtsp_remote.h"
#include "rtsp_server.h"
#include "settings.h"
#include "sound_engine.h"

static const char *TAG = "airplay";

#define CHUNK               64U
#define FEED_TASK_PRIORITY  19      // 高於 Wi-Fi 與網路任務，低於 Core 1 的 DSP
#define NET_TASK_PRIORITY   3
#define TASK_CORE           0       // 必須與 USB 中斷、控制任務同一核心，見 audio_input_poll()

static ring_t *s_ring;
static _Atomic bool  s_active, s_streaming, s_mute, s_ready, s_failed, s_remote;
static _Atomic float s_volume_db = -12.0f;
static TaskHandle_t  s_feed_task, s_net_task;

// 每毫秒依 Apple 時鐘補上這段時間的聲音，等同一台以 Apple 時鐘送資料的 USB 主機；
// 與 I2S 時鐘的微小差異由 audio_task 既有的漂移補償處理
static void feed_task(void *arg)
{
    (void)arg;
    static int32_t pcm[CHUNK][2], frames[CHUNK][AUDIO_IN_CHANNELS];     // 立體聲放 FL / FR，其餘聲道為零
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        if (!atomic_load(&s_active)) {
            atomic_store(&s_streaming, false);
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            wake = xTaskGetTickCount();
            continue;
        }
        vTaskDelayUntil(&wake, 1);
        audio_status_t a;
        audio_task_get_status(&a, false);
        if (a.rate != sound_engine_rate()) {
            continue;                               // 等 I2S 換好取樣率
        }
        bool active = false;
        for (int k = 0; k < 8; k++) {
            const uint32_t n = sound_engine_pull(pcm, CHUNK, &active);
            if (n == 0U || !atomic_load(&s_active)) {       // 等待收訊引擎期間可能已切回 USB
                break;
            }
            for (uint32_t i = 0; i < n; i++) {
                frames[i][AUDIO_CH_FL] = pcm[i][0];
                frames[i][AUDIO_CH_FR] = pcm[i][1];
            }
            ring_write(s_ring, &frames[0][0], AUDIO_IN_CHANNELS, n);
        }
        atomic_store(&s_streaming, active);
    }
}

static bool services_start(void)
{
    static bool clock_on, identity_on;
    esp_err_t err = ESP_OK;
    if (!clock_on) {                    // 啟動後持續使用同一組 socket
        err = apple_clock_start();
        clock_on = err == ESP_OK;
    }
    if (err == ESP_OK && !identity_on) {
        err = ap2_hap_identity_init();
        identity_on = err == ESP_OK;
    }
    err = err == ESP_OK ? rtsp_server_start() : err;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "start: %s", esp_err_to_name(err));       // 網路介面剛就緒時，加入群播可能還會失敗
        return false;
    }
    mdns_airplay_init();
    return true;
}

static void services_stop(void)
{
    mdns_free();                        // 通知手機從清單移除
    rtsp_server_stop();                 // 結束播放中的連線
    vTaskDelay(pdMS_TO_TICKS(100));     // 斷開 Wi-Fi 前先讓封包送完
}

static void net_task(void *arg)
{
    (void)arg;
    settings_init();
    if (sound_engine_init() != ESP_OK ||
        xTaskCreatePinnedToCoreWithCaps(feed_task, "air_feed", 4096, NULL, FEED_TASK_PRIORITY, &s_feed_task, TASK_CORE, MALLOC_CAP_SPIRAM) != pdPASS ||
        wifi_start() != ESP_OK) {
        ESP_LOGE(TAG, "not enough memory (internal free %u)", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        atomic_store(&s_failed, true);
        vTaskSuspend(NULL);             // 不刪除：之後切換模式仍會通知這個任務
    }
    atomic_store(&s_ready, true);

    bool up = false;
    for (;;) {
        const bool on = atomic_load(&s_active);
        TickType_t wait = portMAX_DELAY;
        if (on) {
            wifi_set_active(true);
            xTaskNotifyGive(s_feed_task);
            if (!up) {
                up = wifi_is_connected() && services_start();
                wait = up ? portMAX_DELAY : pdMS_TO_TICKS(500);
            }
        } else {
            if (up) {
                services_stop();
                up = false;
            }
            if (!atomic_load(&s_active)) {          // 停止期間可能又切回來
                wifi_set_active(false);
            } else {
                wait = 0;
            }
        }
        ulTaskNotifyTake(pdTRUE, wait);
    }
}

void airplay_init(ring_t *ring) { s_ring = ring; }

void airplay_set_active(bool on)
{
    atomic_store(&s_active, on);
    atomic_store(&s_remote, false);
    if (s_net_task) {
        xTaskNotifyGive(s_net_task);
    } else if (on && xTaskCreatePinnedToCoreWithCaps(net_task, "air_net", 6144, NULL, NET_TASK_PRIORITY, &s_net_task, TASK_CORE,
                                                     MALLOC_CAP_RTCRAM) != pdPASS) {      // 會寫 flash，因此放 LP RAM 而不是 PSRAM
        s_net_task = NULL;
        ESP_LOGE(TAG, "not enough memory");
    }
}

// =============================================================================
// 音量與狀態
// =============================================================================
// 手機或電腦調整 AirPlay 音量 (由 RTSP 伺服器呼叫)
void sound_engine_set_volume_q15(int32_t q15)
{
    atomic_store(&s_mute, q15 <= 0);
    if (q15 > 0) {
        atomic_store(&s_volume_db, fmaxf(20.0f * log10f((float)q15 / 32768.0f), VOLUME_MIN_DB));
    }
    audio_input_apply_volume();
}

void airplay_set_volume(float db)
{
    atomic_store(&s_volume_db, fminf(fmaxf(db, VOLUME_MIN_DB), 0.0f));
    atomic_store(&s_mute, false);
    audio_input_apply_volume();
}

float airplay_get_volume(bool *mute)
{
    *mute = atomic_load(&s_mute);
    return atomic_load(&s_volume_db);
}

// =============================================================================
// 播放控制：經由 AirPlay 的事件連線送回手機
// =============================================================================
void airplay_poll(void)
{
    static uint8_t n;
    if (atomic_load(&s_ready) && n++ % 20U == 0U) {     // 會等待 RTSP 的鎖，因此不由畫面查詢
        rtsp_remote_status_t r;
        rtsp_remote_get_status(&r);
        atomic_store(&s_remote, r.connected);
    }
}

bool airplay_can_control(void) { return atomic_load(&s_remote); }

void airplay_media_key(media_key_t key)
{
    static const uint8_t command[MEDIA_KEYS] = { [MEDIA_PREV] = 5, [MEDIA_PLAY_PAUSE] = 2, [MEDIA_NEXT] = 4 };      // 編號見 rtsp_remote.h
    if (key < MEDIA_KEYS && atomic_load(&s_remote)) {
        const esp_err_t err = rtsp_remote_enqueue(command[key], NULL);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "remote: %s", esp_err_to_name(err));
        }
    }
}

uint32_t airplay_rate(void)      { return sound_engine_rate(); }
bool     airplay_streaming(void) { return atomic_load(&s_streaming); }

void airplay_get_wifi(wifi_info_t *w)
{
    wifi_get_info(w);
    if (atomic_load(&s_failed)) {
        w->state = WIFI_ST_NO_RADIO;
    }
}

bool airplay_describe(char *buf, size_t size)
{
    if (!atomic_load(&s_ready)) {
        return false;
    }
    static const char *const wifi[] = { "off", "starting", "no radio", "setup", "connecting", "connected" };
    wifi_info_t w;
    sound_stats_t e;
    wifi_get_info(&w);
    sound_engine_get_stats(&e);
    snprintf(buf, size,
             "  AirPlay: Wi-Fi %s %d dBm, C6 firmware %s, clock %s, %s %s %u/%u %s\r\n"
             "    buffer=%.0f ms + %u KB packets=%u late=%u bad=%u lost=%u recovered=%u gaps=%u resync=%u\r\n",
             wifi[w.state], wifi_rssi(), w.radio[0] ? w.radio : "?", e.clock_ready ? "ok" : "waiting",
             e.type == SOUND_STREAM_BUFFERED ? "buffered" : e.type == SOUND_STREAM_REALTIME ? "realtime" : "no stream", e.codec, (unsigned)e.rate,
             (unsigned)e.bits, e.playing ? "playing" : "paused", e.pcm_ms, (unsigned)e.fifo_kb, (unsigned)e.packets, (unsigned)e.late, (unsigned)e.bad,
             (unsigned)e.lost, (unsigned)e.recovered, (unsigned)e.gaps, (unsigned)e.resyncs);
    return true;
}
