#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <math.h>
#include <inttypes.h>
#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "driver/i2s_std.h"

#include "tusb.h"
#include "usb_device_uac.h"

#include "app_config.h"
#include "ring_buffer.h"
#include "hrtf_engine.h"
#include "oled_ui.h"

static const char *TAG = "STD_DAC";

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// 全域無鎖環形緩衝區 (Core 0 USB 寫入 -> Core 1 DSP 讀取)
static lockfree_ringbuf_t s_audio_rb;

// I2S TX 通道控制代碼 (輸出至 PCM5102A)
static i2s_chan_handle_t s_i2s_tx_handle = NULL;

// 內建 5.1 HRTF & PCM5102A 自檢旗標 (由 CDC CLI 觸發，Core 1 執行)
static _Atomic bool s_selftest_req = false;

// 供 OLED 儀表板顯示的執行期狀態快照
static _Atomic uint8_t  s_ui_volume_pct     = 100;
static _Atomic bool     s_ui_muted          = false;
static _Atomic uint8_t  s_ui_cpu_load_pct   = 0;
static _Atomic uint32_t s_current_sr_hz     = AUDIO_SAMPLE_RATE; // 預設 44100 Hz，可由主機切換至 48000 Hz
static _Atomic uint32_t s_reconfig_sr_req   = 0;

// =============================================================================
// UAC2 雙取樣率 (44.1 kHz / 48 kHz) Clock Entity 攔截實作
//   透過 linker --wrap 擴充 espressif/usb_device_uac，讓 Windows / macOS
//   可於系統音效設定中自由切換 44.1 kHz 或 48 kHz，並即時重設 PCM5102A I2S 時脈
// =============================================================================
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
                if (target_sr != atomic_load_explicit(&s_current_sr_hz, memory_order_relaxed)) {
                    atomic_store_explicit(&s_current_sr_hz, target_sr, memory_order_relaxed);
                    atomic_store_explicit(&s_reconfig_sr_req, target_sr, memory_order_release);
                }
                return true;
            }
        }
        return false;
    }
    return __real_tud_audio_set_req_entity_cb(rhport, p_request, buf);
}

// 除錯日誌同步：同時輸出至 UART0 與 TinyUSB CDC 虛擬序列埠
static vprintf_like_t s_orig_vprintf = NULL;

static int cdc_log_vprintf(const char *fmt, va_list args)
{
    char buf[256];
    va_list args_copy;
    va_copy(args_copy, args);
    int len = vsnprintf(buf, sizeof(buf), fmt, args_copy);
    va_end(args_copy);

    // 若主機端有開啟 USB CDC 序列埠監控，非阻塞寫入 CDC TX FIFO
    if (len > 0 && tud_cdc_connected()) {
        size_t to_write = (size_t)len < sizeof(buf) ? (size_t)len : (sizeof(buf) - 1);
        if (tud_cdc_write_available() >= to_write) {
            tud_cdc_write(buf, to_write);
            tud_cdc_write_flush();
        }
    }

    // 同步保留 UART0 輸出 (D1=TX0/GPIO43, D0=RX0/GPIO44)
    return s_orig_vprintf ? s_orig_vprintf(fmt, args) : len;
}

// =============================================================================
// I2S 初始化 (ESP-IDF v5.x 標準驅動 -> PCM5102A DAC)
//   BCLK = Nano D2 (GPIO 5)
//   LRC  = Nano D3 (GPIO 6)
//   DIN  = Nano D4 (GPIO 7)
//   格式 = 44.1 kHz / 16-bit / Philips Standard Stereo
// =============================================================================
static esp_err_t i2s_dac_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num  = 8;     // 8 組 DMA 描述符
    chan_cfg.dma_frame_num = 128;   // 每組 128 frames (總 DMA 緩衝 ≈ 23ms)
    chan_cfg.auto_clear    = true;  // 欠載時自動輸出靜音，避免雜音

    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_i2s_tx_handle, NULL));

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_PIN_MCLK,
            .bclk = I2S_PIN_BCLK,
            .ws   = I2S_PIN_LRC,
            .dout = I2S_PIN_DOUT,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv   = false,
            },
        },
    };

    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_tx_handle, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_tx_handle));

    ESP_LOGI(TAG, "I2S PCM5102A initialized: %u Hz, 16-bit Stereo (BCLK=GPIO%d, LRC=GPIO%d, DIN=GPIO%d)",
             (unsigned)AUDIO_SAMPLE_RATE, I2S_PIN_BCLK, I2S_PIN_LRC, I2S_PIN_DOUT);
    return ESP_OK;
}

// =============================================================================
// Core 0: UAC2 回呼函式 (在 TinyUSB 任務背景執行，必須極簡且不可阻塞！)
// =============================================================================
static esp_err_t uac_output_cb(uint8_t *buf, size_t len, void *arg)
{
    (void)arg;
    const uint32_t frame_bytes = sizeof(audio_frame_51_t);
    uint32_t n_frames = (uint32_t)(len / frame_bytes);

    if (n_frames > 0) {
        rb_write_frames(&s_audio_rb, (const audio_frame_51_t *)buf, n_frames);
    }
    return ESP_OK;
}

static void uac_set_mute_cb(uint32_t mute, void *arg)
{
    (void)arg;
    bool m = (mute != 0);
    atomic_store_explicit(&s_ui_muted, m, memory_order_relaxed);
    hrtf_engine_set_mute(m);
    ESP_LOGI(TAG, "UAC Host Mute -> %" PRIu32, mute);
}

static void uac_set_volume_cb(uint32_t volume, void *arg)
{
    (void)arg;
    uint8_t vol = (volume > 100U) ? 100U : (uint8_t)volume;
    atomic_store_explicit(&s_ui_volume_pct, vol, memory_order_relaxed);
    hrtf_engine_set_volume(vol);
    ESP_LOGI(TAG, "UAC Host Volume -> %u%%", (unsigned)vol);
}

// =============================================================================
// Core 1 輔助函式：內建 5.1 環繞聲道自檢音 (不需電腦播放即可驗證 DAC 與 HRTF)
//   依序掃過 FL -> FR -> FC -> LFE(80Hz) -> SL -> SR，每聲道播放 0.6 秒
// =============================================================================
static void run_pcm5102a_hrtf_selftest(void)
{
    static const char *ch_names[AUDIO_IN_CHANNELS] = {
        "FL (-30 deg)", "FR (+30 deg)", "FC (0 deg)",
        "LFE (80Hz Sub)", "SL (-110 deg)", "SR (+110 deg)"
    };
    static const float ch_freqs[AUDIO_IN_CHANNELS] = {
        440.0f, 554.37f, 659.25f, 80.0f, 392.0f, 493.88f
    };

    static audio_frame_51_t test_block[DSP_BLOCK_FRAMES];
    static int16_t          out_stereo[DSP_BLOCK_FRAMES * AUDIO_OUT_CHANNELS];

    const uint32_t frames_per_ch = (AUDIO_SAMPLE_RATE * 6U) / 10U; // 0.6s
    const uint32_t gap_frames    = (AUDIO_SAMPLE_RATE * 2U) / 10U; // 0.2s 靜音間隔

    ESP_LOGI(TAG, ">>> Starting 5.1 HRTF + PCM5102A Self-Test (%s mode) <<<",
             hrtf_engine_get_bypass() ? "BYPASS" : "HRTF 3D");

    for (uint32_t ch = 0; ch < AUDIO_IN_CHANNELS; ch++) {
        ESP_LOGI(TAG, "  Testing channel [%lu]: %s (%.1f Hz)",
                 (unsigned long)ch, ch_names[ch], ch_freqs[ch]);

        float phase = 0.0f;
        const float phase_inc = 2.0f * (float)M_PI * ch_freqs[ch] / (float)AUDIO_SAMPLE_RATE;

        for (uint32_t done = 0; done < frames_per_ch; done += DSP_BLOCK_FRAMES) {
            memset(test_block, 0, sizeof(test_block));
            for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++) {
                // 簡易淡入淡出包絡線，避免測試音起停產生喀噠聲
                uint32_t idx = done + n;
                float env = 1.0f;
                if (idx < 441U) {
                    env = (float)idx / 441.0f;
                } else if (idx > frames_per_ch - 441U) {
                    env = (float)(frames_per_ch - idx) / 441.0f;
                }
                int16_t sample = (int16_t)(sinf(phase) * 20000.0f * env);
                test_block[n].ch[ch] = sample;
                phase += phase_inc;
                if (phase >= 2.0f * (float)M_PI) {
                    phase -= 2.0f * (float)M_PI;
                }
            }
            hrtf_engine_process_block(test_block, out_stereo, DSP_BLOCK_FRAMES);
            size_t written = 0;
            i2s_channel_write(s_i2s_tx_handle, out_stereo, sizeof(out_stereo),
                              &written, portMAX_DELAY);
        }

        // 0.2s 間隔 (仍跑過 FIR 讓延遲線自然歸零)
        memset(test_block, 0, sizeof(test_block));
        for (uint32_t done = 0; done < gap_frames; done += DSP_BLOCK_FRAMES) {
            hrtf_engine_process_block(test_block, out_stereo, DSP_BLOCK_FRAMES);
            size_t written = 0;
            i2s_channel_write(s_i2s_tx_handle, out_stereo, sizeof(out_stereo),
                              &written, portMAX_DELAY);
        }
    }

    ESP_LOGI(TAG, ">>> Self-Test Complete <<<");
}

// =============================================================================
// Core 1: 即時 HRTF DSP 運算與 I2S 輸出任務
// =============================================================================
static void dsp_i2s_task(void *pvParameters)
{
    (void)pvParameters;

    static audio_frame_51_t in_block[DSP_BLOCK_FRAMES];
    static int16_t          out_stereo[DSP_BLOCK_FRAMES * AUDIO_OUT_CHANNELS];
    static const int16_t    silence_block[DSP_BLOCK_FRAMES * AUDIO_OUT_CHANNELS] = {0};

    bool streaming = false;
    int64_t last_stat_us = esp_timer_get_time();
    int64_t dsp_accum_us = 0;
    uint32_t dsp_blocks  = 0;

    ESP_LOGI(TAG, "DSP+I2S task started on Core %d", xPortGetCoreID());

    while (1) {
        // 優先檢查主機是否動態切換取樣率 (44.1 kHz <-> 48 kHz)
        uint32_t new_sr = atomic_exchange_explicit(&s_reconfig_sr_req, 0, memory_order_acquire);
        if (new_sr == 44100U || new_sr == 48000U) {
            i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(new_sr);
            i2s_channel_disable(s_i2s_tx_handle);
            ESP_ERROR_CHECK(i2s_channel_reconfig_std_clock(s_i2s_tx_handle, &clk_cfg));
            ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_tx_handle));
            rb_init(&s_audio_rb);
            streaming = false;
            ESP_LOGI(TAG, "Sample rate switched dynamically -> %" PRIu32 " Hz", new_sr);
        }

        // 檢查是否有自檢音請求
        if (atomic_exchange(&s_selftest_req, false)) {
            run_pcm5102a_hrtf_selftest();
            streaming = false;
            continue;
        }

        uint32_t avail = rb_available_frames(&s_audio_rb);

        // 啟動前先等待緩衝區預填達到 RING_BUF_PREFILL_FRAMES，避免剛起播時頻繁欠載
        if (!streaming) {
            if (avail >= RING_BUF_PREFILL_FRAMES) {
                streaming = true;
            } else {
                size_t written = 0;
                i2s_channel_write(s_i2s_tx_handle, silence_block, sizeof(silence_block),
                                  &written, portMAX_DELAY);
                continue;
            }
        }

        // 若緩衝區資料不足一個 DSP 區塊，輸出靜音並回到預填狀態
        if (avail < DSP_BLOCK_FRAMES) {
            streaming = false;
            atomic_fetch_add_explicit(&s_audio_rb.underrun_count, 1, memory_order_relaxed);
            size_t written = 0;
            i2s_channel_write(s_i2s_tx_handle, silence_block, sizeof(silence_block),
                              &written, portMAX_DELAY);
            continue;
        }

        // 1. 從無鎖環形緩衝區讀取 64 幀 5.1 交錯 PCM
        rb_read_frames(&s_audio_rb, in_block, DSP_BLOCK_FRAMES);

        // 2. 執行 10 組 128-tap HRTF FIR 卷積 + LFE 混音 + 飽和防溢位
        int64_t t0 = esp_timer_get_time();
        hrtf_engine_process_block(in_block, out_stereo, DSP_BLOCK_FRAMES);
        dsp_accum_us += (esp_timer_get_time() - t0);
        dsp_blocks++;

        // 3. 寫入 I2S DMA 輸出至 PCM5102A (阻塞等待 DMA 節拍，自然同步 44.1kHz 時脈)
        size_t bytes_written = 0;
        i2s_channel_write(s_i2s_tx_handle, out_stereo, sizeof(out_stereo),
                          &bytes_written, portMAX_DELAY);

        // 4. 每 2 秒透過 CDC/UART0 輸出一次效能與緩衝區健康診斷資訊
        int64_t now_us = esp_timer_get_time();
        if ((now_us - last_stat_us) >= 2000000LL) {
            uint32_t cur_sr = atomic_load_explicit(&s_current_sr_hz, memory_order_relaxed);
            float avg_dsp_us = (dsp_blocks > 0) ? ((float)dsp_accum_us / (float)dsp_blocks) : 0.0f;
            float block_budget_us = ((float)DSP_BLOCK_FRAMES / (float)cur_sr) * 1e6f;
            float cpu_load_pct = (avg_dsp_us / block_budget_us) * 100.0f;
            uint8_t load_u8 = (cpu_load_pct > 99.0f) ? 99U : (uint8_t)cpu_load_pct;
            atomic_store_explicit(&s_ui_cpu_load_pct, load_u8, memory_order_relaxed);

            ESP_LOGI(TAG, "[%s %" PRIu32 "Hz] RB:%4lu/%u | DSP:%.1fus (Core1 ~%.1f%%) | OVR:%lu UDR:%lu",
                     hrtf_engine_get_bypass() ? "BYPASS" : "HRTF3D",
                     cur_sr,
                     (unsigned long)rb_available_frames(&s_audio_rb),
                     (unsigned)RING_BUF_CAPACITY_FRAMES,
                     avg_dsp_us,
                     cpu_load_pct,
                     (unsigned long)atomic_load(&s_audio_rb.overrun_count),
                     (unsigned long)atomic_load(&s_audio_rb.underrun_count));

            last_stat_us = now_us;
            dsp_accum_us = 0;
            dsp_blocks   = 0;
        }
    }
}

// =============================================================================
// Core 0 低優先權任務：USB CDC 互動除錯指令介面
//   連線至虛擬序列埠 (115200 bps) 後輸入單鍵即可即時測試與切換參數
// =============================================================================
static void print_cli_help(void)
{
    ESP_LOGI(TAG, "=== CDC Debug Commands ===");
    ESP_LOGI(TAG, "  [h] 顯示本說明");
    ESP_LOGI(TAG, "  [b] 切換 HRTF 3D / 傳統 5.1 降混 Bypass (即時 A/B 對比)");
    ESP_LOGI(TAG, "  [t] 執行 5.1 聲道 + PCM5102A 內建自檢音");
    ESP_LOGI(TAG, "  [m] 顯示 6 聲道輸入即時峰值電平 (dBFS)");
    ESP_LOGI(TAG, "  [l] 循環切換 LFE 增益 (-6dB / -3dB / 0dB)");
    ESP_LOGI(TAG, "  [i] 掃描 I2C 匯流排 (檢查 OLED 位址與接線)");
    ESP_LOGI(TAG, "  [r] 重置 Overrun / Underrun 計數器");
}

static float linear_to_dbfs(float v)
{
    return (v > 1e-5f) ? (20.0f * log10f(v)) : -96.0f;
}

static void cdc_cli_task(void *pvParameters)
{
    (void)pvParameters;
    static const float lfe_presets[3] = { 0.5012f, 0.7079f, 1.0000f }; // -6, -3, 0 dB
    static const char *lfe_labels[3]  = { "-6 dB", "-3 dB", "0 dB" };
    uint8_t lfe_idx = 1; // 預設 -3 dB

    while (1) {
        if (tud_cdc_connected() && tud_cdc_available() > 0) {
            int ch = tud_cdc_read_char();
            switch (ch) {
                case 'h':
                case 'H':
                case '?':
                    print_cli_help();
                    break;

                case 'b':
                case 'B': {
                    bool next = !hrtf_engine_get_bypass();
                    hrtf_engine_set_bypass(next);
                    ESP_LOGI(TAG, "Mode switched -> %s",
                             next ? "BYPASS (Standard 5.1 Downmix)" : "HRTF 3D Binaural");
                    break;
                }

                case 't':
                case 'T':
                    atomic_store(&s_selftest_req, true);
                    break;

                case 'm':
                case 'M': {
                    float peaks[AUDIO_IN_CHANNELS];
                    hrtf_engine_get_and_reset_peaks(peaks);
                    ESP_LOGI(TAG, "5.1 Peaks (dBFS) | FL:%5.1f FR:%5.1f FC:%5.1f LFE:%5.1f SL:%5.1f SR:%5.1f",
                             linear_to_dbfs(peaks[AUDIO_CH_FL]),
                             linear_to_dbfs(peaks[AUDIO_CH_FR]),
                             linear_to_dbfs(peaks[AUDIO_CH_FC]),
                             linear_to_dbfs(peaks[AUDIO_CH_LFE]),
                             linear_to_dbfs(peaks[AUDIO_CH_SL]),
                             linear_to_dbfs(peaks[AUDIO_CH_SR]));
                    break;
                }

                case 'l':
                case 'L':
                    lfe_idx = (lfe_idx + 1U) % 3U;
                    hrtf_engine_set_lfe_gain(lfe_presets[lfe_idx]);
                    ESP_LOGI(TAG, "LFE Gain -> %s (%.4f)", lfe_labels[lfe_idx], lfe_presets[lfe_idx]);
                    break;

                case 'i':
                case 'I':
                    oled_ui_scan_i2c();
                    break;

                case 'r':
                case 'R':
                    atomic_store(&s_audio_rb.overrun_count, 0);
                    atomic_store(&s_audio_rb.underrun_count, 0);
                    ESP_LOGI(TAG, "Overrun / Underrun counters reset.");
                    break;

                default:
                    break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// =============================================================================
// Core 0 最低優先權任務：128x64 I2C OLED 即時 5.1 VU 儀表板 (~15 FPS)
// =============================================================================
static void oled_ui_task(void *pvParameters)
{
    (void)pvParameters;
    oled_status_t st;

    while (1) {
        st.bypass_mode    = hrtf_engine_get_bypass();
        st.muted          = atomic_load_explicit(&s_ui_muted, memory_order_relaxed);
        st.volume_pct     = atomic_load_explicit(&s_ui_volume_pct, memory_order_relaxed);
        st.cpu_load_pct   = atomic_load_explicit(&s_ui_cpu_load_pct, memory_order_relaxed);
        st.sample_rate_hz = atomic_load_explicit(&s_current_sr_hz, memory_order_relaxed);
        hrtf_engine_get_and_reset_peaks(st.peaks);

        oled_ui_render(&st);
        vTaskDelay(pdMS_TO_TICKS(OLED_REFRESH_MS));
    }
}

// =============================================================================
// 應用程式進入點 (執行於 Core 0)
// =============================================================================
void app_main(void)
{
    // 掛載 CDC 除錯日誌分流
    s_orig_vprintf = esp_log_set_vprintf(cdc_log_vprintf);

    ESP_LOGI(TAG, "=== std_local_dac: ESP32-S3 5.1 UAC2 -> HRTF 3D Binaural DAC ===");

    // 1. 初始化無鎖環形緩衝區
    rb_init(&s_audio_rb);

    // 2. 初始化 10 組 128-tap esp-dsp HRTF 濾波器引擎
    ESP_ERROR_CHECK(hrtf_engine_init());

    // 3. 初始化 I2S 驅動 (PCM5102A DAC)
    ESP_ERROR_CHECK(i2s_dac_init());

    // 4. 在 Core 1 建立即時 HRTF DSP + I2S 輸出任務
    BaseType_t ret = xTaskCreatePinnedToCore(
        dsp_i2s_task,
        "dsp_i2s_task",
        DSP_TASK_STACK_SIZE,
        NULL,
        DSP_TASK_PRIORITY,
        NULL,
        DSP_TASK_CORE
    );
    if (ret != pdPASS) {
        ESP_LOGE(TAG, "Failed to create dsp_i2s_task on Core 1!");
        return;
    }

    // 5. 初始化 128x64 I2C OLED (若未接上螢幕僅印出警告，不影響音訊運作)
    if (oled_ui_init() == ESP_OK) {
        xTaskCreatePinnedToCore(
            oled_ui_task,
            "oled_ui_task",
            OLED_TASK_STACK_SIZE,
            NULL,
            OLED_TASK_PRIORITY,
            NULL,
            OLED_TASK_CORE
        );
    }

    // 6. 在 Core 0 建立低優先權 CDC 除錯指令任務
    xTaskCreatePinnedToCore(
        cdc_cli_task,
        "cdc_cli_task",
        3072,
        NULL,
        2,
        NULL,
        0
    );

    // 7. 初始化 UAC2 USB 複合裝置 (TinyUSB 任務依 sdkconfig 固定於 Core 0)
    uac_device_config_t uac_cfg = {
        .skip_tinyusb_init = false,
        .output_cb         = uac_output_cb,
        .input_cb          = NULL,
        .set_mute_cb       = uac_set_mute_cb,
        .set_volume_cb     = uac_set_volume_cb,
        .cb_ctx            = NULL,
        .spk_itf_num       = 1, // ITF_NUM_AUDIO_STREAMING_SPK (CONFIG_USB_DEVICE_UAC_AS_PART 必填)
        .mic_itf_num       = 0,
    };
    ESP_ERROR_CHECK(uac_device_init(&uac_cfg));

    ESP_LOGI(TAG, "USB UAC2 5.1 + CDC Composite Device ready! Press 'h' in CDC console for commands.");
}
