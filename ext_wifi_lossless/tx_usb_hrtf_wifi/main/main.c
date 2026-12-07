#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <inttypes.h>
#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "tusb.h"
#include "usb_device_uac.h"

#include "app_config.h"
#include "ring_buffer.h"
#include "hrtf_engine.h"
#include "wifi_tx.h"

static const char *TAG = "TX_MAIN";

// Core 0 USB -> Core 1 DSP 無鎖環形緩衝區
static lockfree_ringbuf_t s_audio_rb;
static _Atomic bool     s_host_muted    = false;
static _Atomic uint32_t s_current_sr_hz = AUDIO_SAMPLE_RATE;

// UAC2 雙取樣率 (44.1 kHz / 48 kHz) Clock Entity 攔截實作
extern bool __real_tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request);
extern bool __real_tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *buf);

static const uint32_t s_supported_rates[2] = { 44100U, 48000U };

bool __wrap_tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request)
{
    audio_control_request_t const *req = (audio_control_request_t const *)p_request;
    if (req->bEntityID == UAC2_ENTITY_CLOCK) {
        if (req->bControlSelector == AUDIO_CS_CTRL_SAM_FREQ) {
            if (req->bRequest == AUDIO_CS_REQ_CUR) {
                audio_control_cur_4_t curf = {
                    .bCur = (int32_t)tu_htole32(atomic_load_explicit(&s_current_sr_hz, memory_order_relaxed))
                };
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &curf, sizeof(curf));
            } else if (req->bRequest == AUDIO_CS_REQ_RANGE) {
                audio_control_range_4_n_t(2) rangef = {
                    .wNumSubRanges = tu_htole16(2),
                    .subrange = {
                        { .bMin = (int32_t)s_supported_rates[0], .bMax = (int32_t)s_supported_rates[0], .bRes = 0 },
                        { .bMin = (int32_t)s_supported_rates[1], .bMax = (int32_t)s_supported_rates[1], .bRes = 0 },
                    }
                };
                return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &rangef, sizeof(rangef));
            }
        } else if (req->bControlSelector == AUDIO_CS_CTRL_CLK_VALID && req->bRequest == AUDIO_CS_REQ_CUR) {
            audio_control_cur_1_t cur_valid = { .bCur = 1 };
            return tud_audio_buffer_and_schedule_control_xfer(rhport, p_request, &cur_valid, sizeof(cur_valid));
        }
        return false;
    }
    return __real_tud_audio_get_req_entity_cb(rhport, p_request);
}

bool __wrap_tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *p_request, uint8_t *buf)
{
    audio_control_request_t const *req = (audio_control_request_t const *)p_request;
    if (req->bEntityID == UAC2_ENTITY_CLOCK) {
        if (req->bRequest == AUDIO_CS_REQ_CUR &&
            req->bControlSelector == AUDIO_CS_CTRL_SAM_FREQ &&
            req->wLength == sizeof(audio_control_cur_4_t)) {
            uint32_t target_sr = (uint32_t)((audio_control_cur_4_t const *)buf)->bCur;
            if (target_sr == 44100U || target_sr == 48000U) {
                atomic_store_explicit(&s_current_sr_hz, target_sr, memory_order_relaxed);
                return true;
            }
        }
        return false;
    }
    return __real_tud_audio_set_req_entity_cb(rhport, p_request, buf);
}

// CDC + UART0 雙重除錯日誌分流
static vprintf_like_t s_orig_vprintf = NULL;

static int cdc_log_vprintf(const char *fmt, va_list args)
{
    char buf[256];
    va_list args_copy;
    va_copy(args_copy, args);
    int len = vsnprintf(buf, sizeof(buf), fmt, args_copy);
    va_end(args_copy);

    if (len > 0 && tud_cdc_connected()) {
        size_t to_write = (size_t)len < sizeof(buf) ? (size_t)len : (sizeof(buf) - 1);
        if (tud_cdc_write_available() >= to_write) {
            tud_cdc_write(buf, to_write);
            tud_cdc_write_flush();
        }
    }
    return s_orig_vprintf ? s_orig_vprintf(fmt, args) : len;
}

// =============================================================================
// Core 0: UAC2 回呼函式
// =============================================================================
static esp_err_t uac_output_cb(uint8_t *buf, size_t len, void *arg)
{
    (void)arg;
    uint32_t n_frames = (uint32_t)(len / sizeof(audio_frame_51_t));
    if (n_frames > 0) {
        rb_write_frames(&s_audio_rb, (const audio_frame_51_t *)buf, n_frames);
    }
    return ESP_OK;
}

static void uac_set_mute_cb(uint32_t mute, void *arg)
{
    (void)arg;
    bool m = (mute != 0);
    atomic_store(&s_host_muted, m);
    hrtf_engine_set_mute(m);
    ESP_LOGI(TAG, "UAC Host Mute -> %d", (int)m);
}

static void uac_set_volume_cb(uint32_t volume, void *arg)
{
    (void)arg;
    hrtf_engine_set_volume(volume);
    ESP_LOGI(TAG, "UAC Host Volume -> %" PRIu32 "%%", volume);
}

// =============================================================================
// Core 1: 即時 HRTF DSP 運算任務
//   每 4 個 64-frame DSP 區塊湊滿 256 stereo frames (1024 bytes)，
//   直接無損送往 Core 0 的 Wi-Fi UDP 發射任務
// =============================================================================
static void dsp_wifi_task(void *pvParameters)
{
    (void)pvParameters;

    static audio_frame_51_t in_block[DSP_BLOCK_FRAMES];
    static int16_t          pkt_pcm[WIFI_AUDIO_PKT_PCM_SAMPLES];

    uint32_t pkt_fill_frames = 0;
    int64_t last_stat_us = esp_timer_get_time();
    int64_t dsp_accum_us = 0;
    uint32_t dsp_blocks  = 0;

    ESP_LOGI(TAG, "HRTF DSP -> Wi-Fi task started on Core %d", xPortGetCoreID());

    while (1) {
        uint32_t avail = rb_available_frames(&s_audio_rb);
        if (avail < DSP_BLOCK_FRAMES) {
            // 等待 USB 進料，讓出 1ms 避免佔滿 CPU 與觸發 Watchdog
            vTaskDelay(1);
            continue;
        }

        // 1. 從無鎖環形緩衝區讀取 64 幀 5.1 PCM
        rb_read_frames(&s_audio_rb, in_block, DSP_BLOCK_FRAMES);

        // 2. 執行 10 組 128-tap HRTF FIR 卷積，直接寫入 256-frame 封包緩衝區對應偏移
        int64_t t0 = esp_timer_get_time();
        hrtf_engine_process_block(
            in_block,
            &pkt_pcm[pkt_fill_frames * AUDIO_OUT_CHANNELS],
            DSP_BLOCK_FRAMES
        );
        dsp_accum_us += (esp_timer_get_time() - t0);
        dsp_blocks++;
        pkt_fill_frames += DSP_BLOCK_FRAMES;

        // 3. 湊滿 256 stereo frames (1024 bytes) 即交給 Core 0 Wi-Fi UDP 發射 (夾帶目前取樣率供 RX 同步)
        if (pkt_fill_frames >= WIFI_AUDIO_PKT_FRAMES) {
            wifi_tx_submit_packet(
                pkt_pcm,
                WIFI_AUDIO_PKT_FRAMES,
                atomic_load_explicit(&s_current_sr_hz, memory_order_relaxed),
                atomic_load(&s_host_muted)
            );
            pkt_fill_frames = 0;
        }

        // 4. 每 2 秒輸出系統效能與無線串流健康狀態
        int64_t now_us = esp_timer_get_time();
        if ((now_us - last_stat_us) >= 2000000LL) {
            float avg_dsp_us = (dsp_blocks > 0) ? ((float)dsp_accum_us / (float)dsp_blocks) : 0.0f;
            float cpu_load   = (avg_dsp_us / 1451.25f) * 100.0f;
            uint32_t sent = 0, drop = 0;
            wifi_tx_get_stats(&sent, &drop);

            ESP_LOGI(TAG, "RB:%4lu/%u | DSP:%.1fus (~%.1f%%) | RX:%s | UDP Sent:%lu Drop:%lu | OVR:%lu",
                     (unsigned long)rb_available_frames(&s_audio_rb),
                     (unsigned)RING_BUF_CAPACITY_FRAMES,
                     avg_dsp_us, cpu_load,
                     wifi_tx_is_peer_connected() ? "ONLINE" : "WAIT",
                     (unsigned long)sent, (unsigned long)drop,
                     (unsigned long)atomic_load(&s_audio_rb.overrun_count));

            last_stat_us = now_us;
            dsp_accum_us = 0;
            dsp_blocks   = 0;
        }
    }
}

void app_main(void)
{
    s_orig_vprintf = esp_log_set_vprintf(cdc_log_vprintf);

    ESP_LOGI(TAG, "=== Phase 2 TX: ESP32-S3 5.1 UAC2 -> HRTF -> Lossless Wi-Fi UDP ===");

    rb_init(&s_audio_rb);
    ESP_ERROR_CHECK(hrtf_engine_init());
    ESP_ERROR_CHECK(wifi_tx_init());

    BaseType_t ret = xTaskCreatePinnedToCore(
        dsp_wifi_task,
        "dsp_wifi_task",
        DSP_TASK_STACK_SIZE,
        NULL,
        DSP_TASK_PRIORITY,
        NULL,
        DSP_TASK_CORE
    );
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create dsp_wifi_task on Core 1");
        return;
    }

    uac_device_config_t uac_cfg = {
        .skip_tinyusb_init = false,
        .output_cb         = uac_output_cb,
        .input_cb          = NULL,
        .set_mute_cb       = uac_set_mute_cb,
        .set_volume_cb     = uac_set_volume_cb,
        .cb_ctx            = NULL,
        .spk_itf_num       = 1,
        .mic_itf_num       = 0,
    };
    ESP_ERROR_CHECK(uac_device_init(&uac_cfg));

    ESP_LOGI(TAG, "Phase 2 TX Ready! SoftAP SSID='%s', waiting for RX & USB host...", WIFI_AP_SSID);
}
