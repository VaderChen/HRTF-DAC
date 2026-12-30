// USB / AirPlay 來源切換的電腦端測試：真正的 audio_input.c 與 airplay.c + 模擬的 USB、Wi-Fi 與 AirPlay 服務。
// 任意時機切換模式、Wi-Fi 任意斷線，確認服務的啟停順序正確、最後狀態一致。於 p4_local_dac 目錄執行：
//   cc -std=gnu11 -O1 -Itest_host/airplay/fake -Imain -Imain/airplay -Icomponents/{ap2_core,apple_clock,helpers,settings,wifi}/include test_host/airplay/test_switch.c main/audio_input.c main/airplay/airplay.c -lm -o /tmp/switch && /tmp/switch
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "airplay.h"
#include "ap2_hap.h"
#include "apple_clock.h"
#include "audio_input.h"
#include "audio_task.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "hrtf_engine.h"
#include "mdns.h"
#include "mdns_airplay.h"
#include "rtsp_remote.h"
#include "rtsp_server.h"
#include "settings.h"
#include "sound_engine.h"
#include "usb_audio.h"

static _Atomic int s_ok, s_bad;
#define CHECK(c) do { if (c) s_ok++; else { s_bad++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
_Thread_local TaskHandle_t fake_self;

// --- 模擬的周邊 ---
static _Atomic bool s_wifi_on, s_link, s_rtsp, s_mdns, s_clock, s_usb_on = true, s_host_mute;
static _Atomic int  s_wifi_starts, s_engine_starts, s_fail_next;
static _Atomic uint8_t s_usb_layout;
static _Atomic float s_usb_db = -20.0f, s_host_db;

int  wifi_start(void) { s_wifi_starts++; return ESP_OK; }
void wifi_set_active(bool on) { if (!on) CHECK(!s_rtsp && !s_mdns); s_wifi_on = on; }       // 服務必須先停止才斷線
bool wifi_is_connected(void) { return s_wifi_on && s_link; }
int  wifi_rssi(void) { return -50; }
void wifi_get_info(wifi_info_t *w) { memset(w, 0, sizeof(*w)); w->state = wifi_is_connected() ? WIFI_ST_CONNECTED : WIFI_ST_OFF; }
esp_err_t settings_init(void) { return ESP_OK; }
esp_err_t ap2_hap_identity_init(void) { return ESP_OK; }
esp_err_t apple_clock_start(void) { CHECK(!s_clock); s_clock = true; return ESP_OK; }
esp_err_t rtsp_server_start(void) { CHECK(!s_rtsp); if (s_fail_next > 0) { s_fail_next--; return ESP_FAIL; } s_rtsp = true; return ESP_OK; }
void rtsp_server_stop(void) { CHECK(s_rtsp); s_rtsp = false; }
void mdns_airplay_init(void) { CHECK(!s_mdns && s_rtsp); s_mdns = true; }
void mdns_free(void) { CHECK(s_mdns); s_mdns = false; }
esp_err_t sound_engine_init(void) { s_engine_starts++; return ESP_OK; }
uint32_t sound_engine_rate(void) { return 44100; }
void sound_engine_get_stats(sound_stats_t *s) { memset(s, 0, sizeof(*s)); s->codec = "ALAC"; }
uint32_t sound_engine_pull(int32_t (*dst)[2], uint32_t max, bool *active)
{
    static _Thread_local int calls;
    *active = true;
    for (uint32_t i = 0; i < max; i++) { dst[i][0] = 1; dst[i][1] = 2; }
    return calls++ % 2 ? 0U : max;
}
void audio_task_get_status(audio_status_t *a, bool r) { (void)r; memset(a, 0, sizeof(*a)); a->rate = 44100; }
void hrtf_engine_set_host_volume(float db, bool mute) { s_host_db = db; s_host_mute = mute; }
void usb_audio_start(ring_t *r, uint8_t l) { (void)r; s_usb_layout = l; }
void usb_audio_poll_layout(uint8_t l) { CHECK(l < HRTF_LAYOUT_USB_COUNT); s_usb_layout = l; }
uint8_t usb_audio_layout(void) { return s_usb_layout; }
void usb_audio_set_enabled(bool on) { s_usb_on = on; }
void usb_audio_set_volume(float db) { s_usb_db = db; audio_input_apply_volume(); }
uint32_t usb_audio_rate(void) { return 48000; }
static _Atomic uint32_t s_fb;
void usb_audio_set_feedback(uint32_t fs, float corr) { (void)corr; s_fb = fs; }
bool usb_audio_streaming(void) { return true; }
void usb_audio_get_status(usb_audio_status_t *u) { memset(u, 0, sizeof(*u)); u->volume_db = s_usb_db; }
static _Atomic int s_usb_key = -1, s_air_key = -1;
bool usb_audio_can_control(void) { return true; }
void usb_audio_media_key(media_key_t k) { s_usb_key = (int)k; }
esp_err_t rtsp_remote_enqueue(uint8_t c, uint32_t *id) { (void)id; s_air_key = c; return ESP_OK; }
void rtsp_remote_get_status(rtsp_remote_status_t *r) { memset(r, 0, sizeof(*r)); r->connected = true; }

static ring_t s_ring;
static uint32_t drain(void)                     // 代替 DSP 讀出：立體聲在 FL / FR，其餘聲道為零
{
    static int32_t f[256][AUDIO_IN_CHANNELS];
    uint32_t n, total = 0;
    while ((n = ring_read(&s_ring, &f[0][0], 256)) != 0U) {
        for (uint32_t i = 0; i < n; i++) {
            for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) CHECK(f[i][c] == (c == AUDIO_CH_FL ? 1 : c == AUDIO_CH_FR ? 2 : 0));
        }
        total += n;
    }
    return total;
}

static bool near(float a, float b) { return fabsf(a - b) < 0.01f; }
static bool wait_for(bool air, bool link)       // 等背景任務完成，最長 3 秒
{
    for (int i = 0; i < 300; i++) {
        if (s_rtsp == (air && link) && s_mdns == s_rtsp && (!s_wifi_starts || s_wifi_on == air)) return true;
        usleep(10000);
    }
    return false;
}

int main(void)
{
    char text[320];
    bool mute;
    s_link = true;
    ring_open(&s_ring, AUDIO_IN_CHANNELS);

    // 只用 USB：不啟動 Wi-Fi 與收訊引擎
    audio_input_start(&s_ring, HRTF_LAYOUT_71);
    for (int i = 0; i < 20; i++) { audio_input_poll(HRTF_LAYOUT_71); usleep(1000); }
    CHECK(s_wifi_starts == 0 && s_engine_starts == 0 && s_usb_on && audio_input_layout() == HRTF_LAYOUT_71);
    CHECK(audio_input_rate() == 48000 && near(s_host_db, -20.0f) && !airplay_describe(text, sizeof(text)));

    audio_input_set_feedback(48000, 0.0f); CHECK(s_fb == 48000);       // 時脈回授只給 USB
    s_fb = 0;

    // 切到 AirPlay：USB 保持原格式但不再送入聲音；音量改由手機決定
    s_fail_next = 2;                            // 前兩次啟動失敗，應自動重試
    audio_input_poll(HRTF_LAYOUT_AIRPLAY);
    CHECK(!s_usb_on && audio_input_layout() == HRTF_LAYOUT_AIRPLAY && audio_input_rate() == 44100 && s_usb_layout == HRTF_LAYOUT_71);
    CHECK(wait_for(true, true) && s_wifi_starts == 1 && s_engine_starts == 1);
    audio_input_set_feedback(44100, 0.0f); CHECK(s_fb == 0);
    usleep(50000);
    CHECK(drain() > 0 && audio_input_streaming());
    CHECK(airplay_describe(text, sizeof(text)) && strlen(text) < sizeof(text) - 1U);
    sound_engine_set_volume_q15(16384); CHECK(near(s_host_db, -6.02f) && !s_host_mute);
    usb_audio_set_volume(-3.0f);        CHECK(near(s_host_db, -6.02f));             // 電腦此時調音量不影響 AirPlay
    sound_engine_set_volume_q15(0);     CHECK(s_host_mute);
    audio_input_set_volume(-15.0f);     CHECK(near(s_host_db, -15.0f) && !s_host_mute && near(audio_input_get_volume(&mute), -15.0f) && !mute);

    for (int i = 0; i < 40; i++) audio_input_poll(HRTF_LAYOUT_AIRPLAY);         // 播放按鈕送給手機
    CHECK(audio_input_can_control());
    audio_input_media_key(MEDIA_NEXT); CHECK(s_air_key == 4 && s_usb_key == -1);

    // 切回 USB：停止寫入、停止服務，恢復電腦的音量
    audio_input_poll(HRTF_LAYOUT_51);
    CHECK(s_usb_on && audio_input_layout() == HRTF_LAYOUT_51 && near(s_host_db, -3.0f));
    usleep(20000);
    drain();
    CHECK(wait_for(false, true));
    usleep(50000);
    CHECK(drain() == 0 && !airplay_streaming());
    sound_engine_set_volume_q15(32768); CHECK(near(s_host_db, -3.0f));
    audio_input_media_key(MEDIA_PREV); CHECK(s_usb_key == MEDIA_PREV && s_air_key == 4);

    // 任意時機切換與斷線
    srand(1);
    for (int round = 0; round < 40; round++) {
        uint8_t mode = HRTF_LAYOUT_51;
        s_fail_next = round % 7 == 0;
        for (int i = 0; i < 12; i++) {
            mode = (uint8_t)(rand() % HRTF_LAYOUT_COUNT);
            if (rand() % 4 == 0) s_link = !s_link;
            audio_input_poll(mode);
            usleep((useconds_t)(rand() % (i % 3 ? 3000 : 150000)));
        }
        if (mode == HRTF_LAYOUT_AIRPLAY) s_link = true;
        CHECK(wait_for(mode == HRTF_LAYOUT_AIRPLAY, true));
        CHECK(s_usb_on == (mode != HRTF_LAYOUT_AIRPLAY) && audio_input_layout() == mode);
    }
    CHECK(s_wifi_starts == 1 && s_engine_starts == 1);
    printf("%d ok, %d failed\n", s_ok, s_bad);
    return s_bad != 0;
}
