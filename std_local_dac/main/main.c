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
#include "esp_system.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_private/esp_psram_extram.h"
#include "esp_cache.h"
#include "esp_rtc_time.h"
#include "driver/i2s_std.h"
#include "driver/i2s_pdm.h"

#include "tusb.h"
#include "usb_device_uac.h"

#include "app_config.h"
#include "ring_buffer.h"
#include "hrtf_engine.h"
#include "drift_comp.h"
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

// DSP 實際寫入 I2S 的幀數 (含靜音補幀)，CDC 'u' 以此量測輸出端真實速率
static _Atomic uint32_t s_i2s_out_frames = 0;

// 時脈漂移補償即時診斷值 (由 Core 1 更新、Core 0 CDC 'u' / 定期日誌讀取)
static _Atomic float s_drift_corr_ppm = 0.0f;
static _Atomic float s_drift_lvl_f    = (float)RING_BUF_PREFILL_FRAMES;

#if AUDIO_OUT_PDM
// PDM 調變參數組 (CDC 'p' 即時切換，用耳朵比較底噪)
//   PDM 時脈固定用 IDF 預設 up_sample_fs = Fs/100 (128 x 48 kHz)：實測改成 128 x Fs (up_sample_fs = 480)
//   時 I2S 實際消耗 ~48 kHz 而非 44.1 kHz，會持續 underrun 斷音，故只保留抖動開關
//   dither：Sigma-delta 抖動 (sd_dither2)，關閉可降低嘶聲但可能出現微弱的固定音
typedef struct {
    const char *name;
    uint32_t    dither;
} pdm_preset_t;

static const pdm_preset_t s_pdm_presets[] = {
    { "A: IDF default (dither on)", 1 },
    { "B: dither off",              0 },
};
#define PDM_PRESET_NUM ((int)(sizeof(s_pdm_presets) / sizeof(s_pdm_presets[0])))

static _Atomic int s_pdm_preset_req = -1;   // CLI 設定、DSP 任務套用 (-1 = 無請求)
static _Atomic int s_pdm_preset_cur = 0;

static void pdm_build_cfg(int idx, uint32_t rate, i2s_pdm_tx_clk_config_t *clk, i2s_pdm_tx_slot_config_t *slot)
{
    *clk = (i2s_pdm_tx_clk_config_t)I2S_PDM_TX_CLK_DAC_DEFAULT_CONFIG(rate);
    *slot = (i2s_pdm_tx_slot_config_t)I2S_PDM_TX_SLOT_DAC_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                                          I2S_SLOT_MODE_STEREO);
    slot->sd_dither2 = s_pdm_presets[idx].dither;   // IDF 預設 sd_dither = 0、sd_dither2 = 1
}
#endif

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

// =============================================================================
// ESP32-S3 USB OTG (DWC2) RX FIFO 修正：攔截 usbd_edpt_iso_alloc (linker --wrap)
//   ESP32-S3 OTG FS 的 DFIFO 總共只有 1024 bytes (256 words)。TinyUSB 以「可容納 2 個最大封包」
//   公式配置 RX FIFO：13 + 1 + 2 x (MPS/4 + 1) + 2 x ep_count，MPS 600 bytes 需 330 words > 256，
//   dfifo_alloc 失敗，但 audio_device.c 忽略回傳值 → RX FIFO 停在 EP0 預設的 62 words (248 bytes)，
//   每個 528/540 bytes 的 5.1 ISO 封包都被硬體丟棄，uac_output_cb 永遠不會被呼叫 (VU 不動、無聲)。
//   修正：TinyUSB 配置失敗時改配「單一最大封包」大小 (600 bytes → 179 words)。Slave 模式下
//   RXFLVL 中斷每 1 ms 立即取走封包，單封包緩衝已足夠，剩餘空間仍保留給後續 CDC 的 TX FIFO。
//   usbd_edpt_iso_alloc 定義於 usbd.c、由 audio_device.c 呼叫 (跨編譯單元)，因此 --wrap 有效。
// =============================================================================
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32S2
#define USB_DWC2_BASE               0x60080000UL   // 與 TinyUSB dwc2_esp32.h 的 DWC2_FS_REG_BASE 相同
#define USB_DWC2_EP_COUNT           7U             // ESP32-S2/S3 OTG FS 端點數 (含 EP0)
#define USB_DWC2_TX_RESERVE_WORDS   32U            // 保留給 RX FIFO 之後才配置的 IN 端點 (CDC 需 18 words)
#define USB_DWC2_REG(off)           (*(volatile uint32_t *)(USB_DWC2_BASE + (off)))
#define USB_DWC2_GRXFSIZ            0x024U
#define USB_DWC2_DIEPTXF0           0x028U
#define USB_DWC2_DIEPTXF(n)         (0x104U + 4U * ((n) - 1U))
#define USB_DWC2_DSTS               0x808U
#define USB_DWC2_DIEPCTL(n)         (0x900U + 0x20U * (n))
#define USB_DWC2_DOEPCTL(n)         (0xB00U + 0x20U * (n))
#define USB_DWC2_EPCTL_USBACTEP     (1UL << 15)

static _Atomic uint16_t s_usb_rxfifo_fix_words = 0; // 0 = TinyUSB 自行配置成功、未介入

// 已配置 TX FIFO 的最低起始位址 (words)，RX FIFO 不可超過此值
static uint16_t usb_dwc2_tx_fifo_top(void)
{
    uint16_t top = (uint16_t)(USB_DWC2_REG(USB_DWC2_DIEPTXF0) & 0xFFFFU);
    for (uint32_t n = 1; n < USB_DWC2_EP_COUNT; n++) {
        if (USB_DWC2_REG(USB_DWC2_DIEPCTL(n)) & USB_DWC2_EPCTL_USBACTEP) {
            uint16_t start = (uint16_t)(USB_DWC2_REG(USB_DWC2_DIEPTXF(n)) & 0xFFFFU);
            if (start < top) {
                top = start;
            }
        }
    }
    return top;
}

extern bool __real_usbd_edpt_iso_alloc(uint8_t rhport, uint8_t ep_addr, uint16_t largest_packet_size);

bool __wrap_usbd_edpt_iso_alloc(uint8_t rhport, uint8_t ep_addr, uint16_t largest_packet_size)
{
    if (__real_usbd_edpt_iso_alloc(rhport, ep_addr, largest_packet_size)) {
        return true;
    }
    if (tu_edpt_dir(ep_addr) != TUSB_DIR_OUT) {
        return false;
    }

    const uint16_t need = (uint16_t)(13U + 1U + (tu_div_ceil(largest_packet_size, 4U) + 1U) +
                                     2U * USB_DWC2_EP_COUNT);
    if ((USB_DWC2_REG(USB_DWC2_GRXFSIZ) & 0xFFFFU) >= need) {
        return true;
    }
    if ((uint32_t)need + USB_DWC2_TX_RESERVE_WORDS > usb_dwc2_tx_fifo_top()) {
        return false;
    }
    USB_DWC2_REG(USB_DWC2_GRXFSIZ) = need;
    atomic_store_explicit(&s_usb_rxfifo_fix_words, need, memory_order_relaxed);
    return true;
}
#endif

// USB 音訊接收統計 (CDC 指令 'u')
static _Atomic uint32_t s_uac_cb_count = 0;
static _Atomic uint32_t s_uac_cb_bytes = 0;
static _Atomic uint32_t s_uac_cb_last_len = 0;
static _Atomic uint32_t s_uac_extra_bytes = 0;   // 超出 usb_device_uac 原本要求量而多讀的位元組
static esp_reset_reason_t s_boot_reset_reason = ESP_RST_UNKNOWN;

// =============================================================================
// 44.1 kHz 取樣率修正：攔截 tud_audio_n_read (linker --wrap)
//   usb_device_uac 以整數計算每 ms 讀取量：44100 / 1000 = 44 幀 (528 bytes)，但主機平均每 ms
//   送 44.1 幀 (44 / 45 幀交替)。每秒少讀 100 幀 → TinyUSB FIFO 塞滿溢位丟資料，DSP 每秒只拿到
//   44000 幀而 I2S 消耗 44100 幀 → 環形緩衝約每 4 秒抽乾一次 (週期性斷音)。
//   修正：FIFO 內資料多於要求量時一次讀出全部 (以 12 bytes 整幀對齊)，讓輸出跟上主機實際速率。
//   唯一呼叫者為 usb_device_uac 的 tud_audio_rx_done_isr (ISR 內)，其 spk_buf 大小即
//   CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ (= TinyUSB OUT FIFO 深度)，可用資料不可能超過，不會溢位。
//   tud_audio_n_read 定義於 audio_device.c、由 usb_device_uac.c 呼叫 (跨編譯單元)，--wrap 有效。
// =============================================================================
extern uint16_t __real_tud_audio_n_read(uint8_t func_id, void *buffer, uint16_t bufsize);

uint16_t __wrap_tud_audio_n_read(uint8_t func_id, void *buffer, uint16_t bufsize)
{
    const uint16_t frame_bytes = (uint16_t)sizeof(audio_frame_51_t);
    uint16_t want = bufsize;
    uint16_t avail = tud_audio_n_available(func_id);

    if (avail > want) {
        want = (avail < CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ) ? avail
                                                               : (uint16_t)CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ;
        want -= want % frame_bytes;
        if (want > bufsize) {
            atomic_fetch_add_explicit(&s_uac_extra_bytes, (uint32_t)(want - bufsize), memory_order_relaxed);
        } else {
            want = bufsize;
        }
    }
    return __real_tud_audio_n_read(func_id, buffer, want);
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
// I2S 初始化 (ESP-IDF v5.x 標準驅動 -> PCM5102A DAC；AUDIO_OUT_PDM=1 時改為 Nano 直接 PDM 輸出)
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

#if AUDIO_OUT_PDM
    // 不接 DAC：I2S0 PCM→PDM 轉換器，雙線 DAC 模式 (左 = dout、右 = dout2)，不輸出 PDM 時脈
    i2s_pdm_tx_config_t pdm_cfg = {
        .gpio_cfg = {
            .clk   = I2S_GPIO_UNUSED,
            .dout  = PDM_PIN_LEFT,
            .dout2 = PDM_PIN_RIGHT,
            .invert_flags = {
                .clk_inv = false,
            },
        },
    };

    pdm_build_cfg(0, AUDIO_SAMPLE_RATE, &pdm_cfg.clk_cfg, &pdm_cfg.slot_cfg);
    ESP_ERROR_CHECK(i2s_channel_init_pdm_tx_mode(s_i2s_tx_handle, &pdm_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_tx_handle));

    ESP_LOGI(TAG, "I2S PDM output initialized (no DAC): %u Hz, 16-bit Stereo (L=GPIO%d/D2, R=GPIO%d/D3, RC low-pass required)",
             (unsigned)AUDIO_SAMPLE_RATE, PDM_PIN_LEFT, PDM_PIN_RIGHT);
    return ESP_OK;
#else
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
#endif
}

// =============================================================================
// Core 0: UAC2 回呼函式 (在 TinyUSB 任務背景執行，必須極簡且不可阻塞！)
// =============================================================================
static esp_err_t uac_output_cb(uint8_t *buf, size_t len, void *arg)
{
    (void)arg;
    const uint32_t frame_bytes = sizeof(audio_frame_51_t);
    uint32_t n_frames = (uint32_t)(len / frame_bytes);

    atomic_fetch_add_explicit(&s_uac_cb_count, 1, memory_order_relaxed);
    atomic_fetch_add_explicit(&s_uac_cb_bytes, (uint32_t)len, memory_order_relaxed);
    atomic_store_explicit(&s_uac_cb_last_len, (uint32_t)len, memory_order_relaxed);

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
    static int16_t          resampled_stereo[DRIFT_MAX_OUT_FRAMES * AUDIO_OUT_CHANNELS];
    static const int16_t    silence_block[DSP_BLOCK_FRAMES * AUDIO_OUT_CHANNELS] = {0};
    static drift_comp_t     s_drift;

    s_drift.interp_mode = DRIFT_INTERP_LAGRANGE_6PT;
    drift_comp_reset(&s_drift, (float)RING_BUF_PREFILL_FRAMES);

    bool streaming = false;
    int64_t last_stat_us = esp_timer_get_time();
    int64_t dsp_accum_us = 0;
    uint32_t dsp_blocks  = 0;
    int64_t gov_accum_us = 0;
    uint32_t gov_blocks  = 0;

    ESP_LOGI(TAG, "DSP+I2S task started on Core %d", xPortGetCoreID());

    while (1) {
        // 優先檢查主機是否動態切換取樣率 (44.1 kHz <-> 48 kHz)
        uint32_t new_sr = atomic_exchange_explicit(&s_reconfig_sr_req, 0, memory_order_acquire);
        if (new_sr == 44100U || new_sr == 48000U) {
            i2s_channel_disable(s_i2s_tx_handle);
#if AUDIO_OUT_PDM
            i2s_pdm_tx_clk_config_t clk_cfg;
            i2s_pdm_tx_slot_config_t slot_cfg;
            pdm_build_cfg(atomic_load(&s_pdm_preset_cur), new_sr, &clk_cfg, &slot_cfg);
            ESP_ERROR_CHECK(i2s_channel_reconfig_pdm_tx_clock(s_i2s_tx_handle, &clk_cfg));
#else
            i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(new_sr);
            ESP_ERROR_CHECK(i2s_channel_reconfig_std_clock(s_i2s_tx_handle, &clk_cfg));
#endif
            ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_tx_handle));
            rb_init(&s_audio_rb);
            drift_comp_reset(&s_drift, (float)RING_BUF_PREFILL_FRAMES);
            atomic_store_explicit(&s_drift_corr_ppm, 0.0f, memory_order_relaxed);
            atomic_store_explicit(&s_drift_lvl_f, (float)RING_BUF_PREFILL_FRAMES, memory_order_relaxed);
            streaming = false;
            ESP_LOGI(TAG, "Sample rate switched dynamically -> %" PRIu32 " Hz", new_sr);
        }

#if AUDIO_OUT_PDM
        // CDC 'p'：切換 PDM 調變參數 (需先停用通道才能重設時脈 / slot)
        int preset = atomic_exchange_explicit(&s_pdm_preset_req, -1, memory_order_acquire);
        if (preset >= 0 && preset < PDM_PRESET_NUM) {
            i2s_pdm_tx_clk_config_t clk_cfg;
            i2s_pdm_tx_slot_config_t slot_cfg;
            pdm_build_cfg(preset, atomic_load_explicit(&s_current_sr_hz, memory_order_relaxed), &clk_cfg, &slot_cfg);
            i2s_channel_disable(s_i2s_tx_handle);
            esp_err_t e_clk  = i2s_channel_reconfig_pdm_tx_clock(s_i2s_tx_handle, &clk_cfg);
            esp_err_t e_slot = i2s_channel_reconfig_pdm_tx_slot(s_i2s_tx_handle, &slot_cfg);
            ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_tx_handle));
            atomic_store(&s_pdm_preset_cur, preset);
            ESP_LOGI(TAG, "PDM preset -> %s (clk:%s slot:%s)", s_pdm_presets[preset].name,
                     esp_err_to_name(e_clk), esp_err_to_name(e_slot));
        }
#endif

        // 檢查是否有自檢音請求
        if (atomic_exchange(&s_selftest_req, false)) {
            run_pcm5102a_hrtf_selftest();
            drift_comp_reset(&s_drift, (float)RING_BUF_PREFILL_FRAMES);
            atomic_store_explicit(&s_drift_corr_ppm, 0.0f, memory_order_relaxed);
            atomic_store_explicit(&s_drift_lvl_f, (float)RING_BUF_PREFILL_FRAMES, memory_order_relaxed);
            streaming = false;
            continue;
        }

        uint32_t avail = rb_available_frames(&s_audio_rb);

        // 啟動前先等待緩衝區預填達到 RING_BUF_PREFILL_FRAMES，避免剛起播時頻繁欠載
        if (!streaming) {
            if (avail >= RING_BUF_PREFILL_FRAMES) {
                drift_comp_reset(&s_drift, (float)RING_BUF_PREFILL_FRAMES);
                atomic_store_explicit(&s_drift_corr_ppm, 0.0f, memory_order_relaxed);
                atomic_store_explicit(&s_drift_lvl_f, (float)RING_BUF_PREFILL_FRAMES, memory_order_relaxed);
                gov_accum_us = 0;
                gov_blocks   = 0;
                streaming = true;
            } else {
                size_t written = 0;
                i2s_channel_write(s_i2s_tx_handle, silence_block, sizeof(silence_block),
                                  &written, portMAX_DELAY);
                atomic_fetch_add_explicit(&s_i2s_out_frames, (uint32_t)(written / (AUDIO_OUT_CHANNELS * sizeof(int16_t))),
                                          memory_order_relaxed);
                continue;
            }
        }

        // 若緩衝區資料不足一個 DSP 區塊，輸出靜音並回到預填狀態
        if (avail < DSP_BLOCK_FRAMES) {
            streaming = false;
            drift_comp_reset(&s_drift, (float)RING_BUF_PREFILL_FRAMES);
            atomic_store_explicit(&s_drift_corr_ppm, 0.0f, memory_order_relaxed);
            atomic_store_explicit(&s_drift_lvl_f, (float)RING_BUF_PREFILL_FRAMES, memory_order_relaxed);
            atomic_fetch_add_explicit(&s_audio_rb.underrun_count, 1, memory_order_relaxed);
            size_t written = 0;
            i2s_channel_write(s_i2s_tx_handle, silence_block, sizeof(silence_block),
                              &written, portMAX_DELAY);
            atomic_fetch_add_explicit(&s_i2s_out_frames, (uint32_t)(written / (AUDIO_OUT_CHANNELS * sizeof(int16_t))),
                                      memory_order_relaxed);
            continue;
        }

        // 1. 從無鎖環形緩衝區讀取 64 幀 5.1 交錯 PCM
        rb_read_frames(&s_audio_rb, in_block, DSP_BLOCK_FRAMES);

        // 2. 執行 10 組高解析度 HRTF FIR 卷積 + 4x4 FDN 空間化 + LR4 重低音 + 6 點 Lagrange 時脈漂移重取樣
        drift_comp_set_interp_mode(&s_drift,
                                   (hrtf_engine_get_tier() == HRTF_TIER_CLASSIC)
                                       ? DRIFT_INTERP_HERMITE_4PT
                                       : DRIFT_INTERP_LAGRANGE_6PT);

        int64_t t0 = esp_timer_get_time();
        hrtf_engine_process_block(in_block, out_stereo, DSP_BLOCK_FRAMES);
        uint32_t out_frames = drift_comp_process(&s_drift, out_stereo, DSP_BLOCK_FRAMES,
                                                 avail, resampled_stereo, DRIFT_MAX_OUT_FRAMES);
        int64_t dt_us = esp_timer_get_time() - t0;
        dsp_accum_us += dt_us;
        dsp_blocks++;
        gov_accum_us += dt_us;
        gov_blocks++;

        // 每 256 個區塊 (~0.37 秒) 執行算力閉迴路調控：將 Ultra 模式鎖定於 91.2%~95.2% 並提供即時防過載保護
        if (gov_blocks >= 256U) {
            uint32_t cur_sr = atomic_load_explicit(&s_current_sr_hz, memory_order_relaxed);
            float gov_avg_us = (float)gov_accum_us / (float)gov_blocks;
            float budget_us  = ((float)DSP_BLOCK_FRAMES / (float)cur_sr) * 1e6f;
            hrtf_engine_govern_compute((gov_avg_us / budget_us) * 100.0f, cur_sr);
            gov_accum_us = 0;
            gov_blocks   = 0;
        }

        atomic_store_explicit(&s_drift_corr_ppm, s_drift.corr * 1e6f, memory_order_relaxed);
        atomic_store_explicit(&s_drift_lvl_f, s_drift.lvl_f, memory_order_relaxed);

        // 3. 寫入 I2S DMA 輸出 (以補償後的立體聲幀數對齊 I2S 時脈與 USB 時脈)
        size_t bytes_written = 0;
        i2s_channel_write(s_i2s_tx_handle, resampled_stereo,
                          out_frames * AUDIO_OUT_CHANNELS * sizeof(int16_t),
                          &bytes_written, portMAX_DELAY);
        atomic_fetch_add_explicit(&s_i2s_out_frames, (uint32_t)(bytes_written / (AUDIO_OUT_CHANNELS * sizeof(int16_t))),
                                  memory_order_relaxed);

        // 4. 每 2 秒透過 CDC/UART0 輸出一次效能與緩衝區健康診斷資訊
        int64_t now_us = esp_timer_get_time();
        if ((now_us - last_stat_us) >= 2000000LL) {
            uint32_t cur_sr = atomic_load_explicit(&s_current_sr_hz, memory_order_relaxed);
            float avg_dsp_us = (dsp_blocks > 0) ? ((float)dsp_accum_us / (float)dsp_blocks) : 0.0f;
            float block_budget_us = ((float)DSP_BLOCK_FRAMES / (float)cur_sr) * 1e6f;
            float cpu_load_pct = (avg_dsp_us / block_budget_us) * 100.0f;
            uint8_t load_u8 = (cpu_load_pct > 99.0f) ? 99U : (uint8_t)cpu_load_pct;
            atomic_store_explicit(&s_ui_cpu_load_pct, load_u8, memory_order_relaxed);

            ESP_LOGI(TAG, "[%s/%ut %" PRIu32 "Hz] RB:%4lu/%u (lvl_f:%.0f corr:%+.0fppm) | DSP:%.1fus (Core1 ~%.1f%%) | OVR:%lu UDR:%lu",
                     hrtf_engine_get_bypass() ? "BYPASS" : hrtf_profile_short_tag(hrtf_engine_get_profile()),
                     (unsigned)hrtf_engine_get_active_taps(),
                     cur_sr,
                     (unsigned long)rb_available_frames(&s_audio_rb),
                     (unsigned)RING_BUF_CAPACITY_FRAMES,
                     s_drift.lvl_f,
                     s_drift.corr * 1e6f,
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
// =============================================================================
// 進入 Arduino DFU 燒錄模式 (CDC 指令 'd'、1200 bps touch、或按 RST 後趁藍燈亮再按一次)
//   Arduino Nano ESP32 的 factory 分區是 Arduino 的 DFU recovery 韌體：它開機時檢查 PSRAM 尾端
//   (最後 0x20 bytes 之前) 的 3 個 magic token，有 → 停在 DFU 等待燒錄 (並清除 token)；
//   沒有 → 直接切回 OTA 分區的應用程式。所以只把開機分區指回 factory 不夠，必須先寫入 token。
//   協定與 arduino-esp32 variants/arduino_nano_nora/double_tap.c 相同，需啟用 PSRAM
//   (sdkconfig.defaults：CONFIG_SPIRAM=y 且關閉 CONFIG_SPIRAM_MEMTEST，否則開機會洗掉 token)。
//   燒錄完成後 DFU 韌體會自動把開機分區切回新韌體。
// =============================================================================
#define NORA_DFU_TOKEN_NUM      3
#define NORA_DOUBLE_TAP_MS      900     // 與 Arduino 相同：開機後 ~0.9 秒內再按一次 RST 即進入 DFU
static const uint32_t s_nora_dfu_tokens[NORA_DFU_TOKEN_NUM] = { 0xf01681de, 0xbd729b29, 0xd359be7a };
static volatile uint32_t *s_nora_token_area = NULL;
static _Atomic bool s_dfu_reboot_req = false;
static uint32_t s_boot_to_main_ms = 0;                        // 晶片重置 (含按 RST) 到 app_main 的時間
static uint32_t s_dtap_boot_words[NORA_DFU_TOKEN_NUM] = {0};  // 開機時讀到的 token 原始值 (CDC 'u' 診斷)

// PSRAM 實體尾端在 IDF 5+ 沒有固定虛擬位址：由 PSRAM 內的任一指標往回找到映射起點，再加上容量
static volatile uint32_t *nora_token_area(void)
{
    if (s_nora_token_area != NULL || !esp_psram_is_initialized()) {
        return s_nora_token_area;
    }
    void *probe = heap_caps_malloc(16, MALLOC_CAP_SPIRAM);
    if (probe == NULL) {
        return NULL;
    }
    uintptr_t base = (uintptr_t)probe & ~((uintptr_t)CONFIG_MMU_PAGE_SIZE - 1U);
    heap_caps_free(probe);
    while (esp_psram_check_ptr_addr((const void *)(base - CONFIG_MMU_PAGE_SIZE))) {
        base -= CONFIG_MMU_PAGE_SIZE;
    }
    uintptr_t area = base + esp_psram_get_size() - 0x20U - sizeof(s_nora_dfu_tokens);
    if (!esp_psram_check_ptr_addr((const void *)area)) {
        return NULL;
    }
    s_nora_token_area = (volatile uint32_t *)area;
    return s_nora_token_area;
}

static void nora_tokens_write(bool set)
{
    volatile uint32_t *area = nora_token_area();
    if (area == NULL) {
        return;
    }
    for (int i = 0; i < NORA_DFU_TOKEN_NUM; i++) {
        area[i] = set ? s_nora_dfu_tokens[i] : 0U;
    }
    // 寫回 PSRAM：重開機不會保留 cache 內容
    esp_cache_msync((void *)area, sizeof(s_nora_dfu_tokens),
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

static bool nora_tokens_present(void)
{
    volatile uint32_t *area = nora_token_area();
    if (area == NULL) {
        return false;
    }
    for (int i = 0; i < NORA_DFU_TOKEN_NUM; i++) {
        if (area[i] != s_nora_dfu_tokens[i]) {
            return false;
        }
    }
    return true;
}

// 主機以 1200 bps 開啟 CDC 序列埠 (Arduino 慣例) → 要求重開機進入 DFU；實際動作交給 CLI 任務執行
void tud_cdc_line_coding_cb(uint8_t itf, cdc_line_coding_t const *p_line_coding)
{
    (void)itf;
    if (p_line_coding->bit_rate == 1200U) {
        atomic_store(&s_dfu_reboot_req, true);
    }
}

static void reboot_to_arduino_dfu(void)
{
    const esp_partition_t *factory = esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                                              ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (factory == NULL) {
        ESP_LOGE(TAG, "找不到 factory 分區 (Arduino DFU recovery)，無法進入 DFU");
        return;
    }
    if (nora_token_area() == NULL) {
        ESP_LOGE(TAG, "PSRAM 未啟用，無法寫入 DFU token (recovery 會直接跳回本韌體)");
        return;
    }
    esp_err_t err = esp_ota_set_boot_partition(factory);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "設定開機分區失敗：%s", esp_err_to_name(err));
        return;
    }
    ESP_LOGW(TAG, "Rebooting into Arduino DFU mode...");
    vTaskDelay(pdMS_TO_TICKS(200));   // 讓上面的日誌送出 CDC
    nora_tokens_write(true);
    esp_restart();
}

static void double_tap_clear_cb(void *arg)
{
    (void)arg;
    nora_tokens_write(false);
    gpio_set_level(DFU_LED_PIN, 1);   // 偵測窗結束：藍燈熄滅
}

// 開機時呼叫：token 還在 = 上次開機不到 0.9 秒就被 RST (連按兩下) → 進入 DFU；
// 否則寫入 token，0.9 秒後由 esp_timer 清除 (不阻塞開機流程)
static void double_tap_check(void)
{
    volatile uint32_t *area = nora_token_area();
    if (area == NULL) {
        return;
    }
    for (int i = 0; i < NORA_DFU_TOKEN_NUM; i++) {
        s_dtap_boot_words[i] = area[i];
    }
    if (nora_tokens_present()) {
        ESP_LOGW(TAG, "RST double-tap detected");
        reboot_to_arduino_dfu();
        return;
    }
    nora_tokens_write(true);
    // 偵測窗期間點亮藍燈，提示此時再按一次 RST 即進入 DFU
    gpio_reset_pin(DFU_LED_PIN);
    gpio_set_direction(DFU_LED_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(DFU_LED_PIN, 0);
    const esp_timer_create_args_t args = {
        .callback = double_tap_clear_cb,
        .name     = "dfu_dtap",
    };
    esp_timer_handle_t timer = NULL;
    if (esp_timer_create(&args, &timer) != ESP_OK ||
        esp_timer_start_once(timer, (uint64_t)NORA_DOUBLE_TAP_MS * 1000U) != ESP_OK) {
        double_tap_clear_cb(NULL);
    }
}

static void print_hrtf_params_status(void)
{
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    float fc_db   = (p.center_gain > 1e-4f)   ? (20.0f * log10f(p.center_gain))   : -96.0f;
    float surr_db = (p.surround_gain > 1e-4f) ? (20.0f * log10f(p.surround_gain)) : -96.0f;
    float lfe_db  = (p.lfe_gain > 1e-4f)      ? (20.0f * log10f(p.lfe_gain))      : -96.0f;

    ESP_LOGI(TAG, "=== Current HRTF & Spatial Audio Parameters ===");
    ESP_LOGI(TAG, "  Mode / Profile [v/b] : %s%s",
             p.bypass ? "BYPASS (Standard 5.1 Downmix) | Selected: " : "",
             hrtf_profile_name(p.profile));
    ESP_LOGI(TAG, "  Compute Tier   [n]   : %s | Active FIR: %u taps (%.2f ms)",
             hrtf_tier_name(p.tier), (unsigned)p.active_taps, (float)p.active_taps / 44.1f);
    ESP_LOGI(TAG, "  Room Acoustic  [e]   : %s%s",
             hrtf_room_name(p.room),
             (p.tier == HRTF_TIER_CLASSIC) ? " [4-tap Classic ER]" : " [8-tap ER + 4x4 Householder FDN]");
    ESP_LOGI(TAG, "  Spatial Width  [w]   : %.0f%%%s",
             p.stereo_width * 100.0f,
             (p.tier == HRTF_TIER_CLASSIC) ? "" : " (150Hz Bass-Anchored)");
    ESP_LOGI(TAG, "  Center (FC)    [c]   : %+.1f dB (x%.2f)", fc_db, p.center_gain);
    ESP_LOGI(TAG, "  Surround SL/SR [s]   : %+.1f dB (x%.2f)", surr_db, p.surround_gain);
    if (p.lfe_gain <= 1e-4f) {
        ESP_LOGI(TAG, "  Subwoofer (SW) [l]   : Off (120Hz %s)",
                 (p.tier == HRTF_TIER_CLASSIC) ? "12dB/oct LPF" : "LR4 24dB/oct LPF");
    } else {
        ESP_LOGI(TAG, "  Subwoofer (SW) [l]   : %+.1f dB (x%.2f, 120Hz %s)",
                 lfe_db, p.lfe_gain,
                 (p.tier == HRTF_TIER_CLASSIC) ? "12dB/oct LPF" : "LR4 24dB/oct LPF");
    }
    ESP_LOGI(TAG, "  Tone Tilt      [k]   : %s", hrtf_tone_name(p.tone));
}

static void print_cli_help(void)
{
    ESP_LOGI(TAG, "=== CDC Debug & HRTF Tuning Commands ===");
    ESP_LOGI(TAG, "  [h] 顯示本說明");
    ESP_LOGI(TAG, "  --- HRTF 演算法、算力等級與聽感調校 ---");
    ESP_LOGI(TAG, "  [v] 切換 5 組 HRTF 模型 (KEMAR-Ultra-Std / KEMAR-Ultra-Large / Spherical / KEMAR-DF+ / KEMAR-Raw)");
    ESP_LOGI(TAG, "  [n] 切換 DSP 算力等級 (Ultra >90%% 動態滿載 / Extreme 224-tap / Classic ~62%% 經典保留)");
    ESP_LOGI(TAG, "  [b] 切換 HRTF 3D / 傳統 5.1 降混 Bypass (即時 A/B 盲測)");
    ESP_LOGI(TAG, "  [e] 切換空間外化與 4x4 FDN 房間殘響 (Off / Studio / Cinema / Hall)");
    ESP_LOGI(TAG, "  [w] 切換音場寬度／Crossfeed (75%% Narrow / 100%% Natural / 125%% Wide / 150%% Ultra)");
    ESP_LOGI(TAG, "  [c] 切換中置人聲 FC 增益 (-3dB / 0dB / +3dB / +6dB)");
    ESP_LOGI(TAG, "  [s] 切換後環繞 SL/SR 增益 (-3dB / 0dB / +3dB / +6dB)");
    ESP_LOGI(TAG, "  [l] 切換重低音 SW 增益 (Off / -6dB / -3dB / 0dB / +3dB，含 120Hz LR4 分頻)");
    ESP_LOGI(TAG, "  [k] 切換高頻音色傾斜 (Neutral 0dB / Warm -3dB / Airy +3dB)");
    ESP_LOGI(TAG, "  [x] 顯示目前所有 HRTF 參數與活躍 FIR 階數狀態");
    ESP_LOGI(TAG, "  [0] 一鍵還原所有 HRTF 參數至預設最佳值 (Ultra >90%% + KEMAR Ultra-Std)");
    ESP_LOGI(TAG, "  --- 硬體與系統診斷 ---");
    ESP_LOGI(TAG, "  [t] 執行 5.1 聲道內建自檢掃描音");
    ESP_LOGI(TAG, "  [m] 顯示 6 聲道輸入即時峰值電平 (dBFS)");
    ESP_LOGI(TAG, "  [i] OLED 狀態 + I2C 掃描");
    ESP_LOGI(TAG, "  [o] OLED 盲寫測試");
    ESP_LOGI(TAG, "  [u] USB 音訊接收、速率與時脈漂移補償狀態");
#if AUDIO_OUT_PDM
    ESP_LOGI(TAG, "  [p] 切換 PDM 抖動 A (開) / B (關)");
#endif
    ESP_LOGI(TAG, "  [r] 重置 Overrun / Underrun 計數器");
    ESP_LOGI(TAG, "  [d] 重新開機進入 Arduino DFU 燒錄模式");
}

static void print_usb_audio_status(void)
{
    // 與上一次 'u' 比較，量測 USB 輸入與 I2S 輸出的實際幀率 (間隔越長越準，建議 >= 10 秒)
    static int64_t  last_us = 0;
    static uint32_t last_in_bytes = 0, last_out_frames = 0;
    int64_t  now_us     = esp_timer_get_time();
    uint32_t in_bytes   = atomic_load_explicit(&s_uac_cb_bytes, memory_order_relaxed);
    uint32_t out_frames = atomic_load_explicit(&s_i2s_out_frames, memory_order_relaxed);
    if (last_us != 0 && now_us > last_us) {
        float dt = (float)(now_us - last_us) / 1e6f;
        ESP_LOGI(TAG, "Rate over %.1f s: USB in %.1f fps | I2S out %.1f fps",
                 dt, (float)(in_bytes - last_in_bytes) / (float)sizeof(audio_frame_51_t) / dt,
                 (float)(out_frames - last_out_frames) / dt);
    }
    last_us = now_us;
    last_in_bytes = in_bytes;
    last_out_frames = out_frames;

    ESP_LOGI(TAG, "Uptime %" PRIu32 " s | last reset reason=%d (1=power-on 3=SW 4=panic 5/6/7=watchdog 9=brownout)",
             (uint32_t)(esp_timer_get_time() / 1000000), (int)s_boot_reset_reason);
    ESP_LOGI(TAG, "PSRAM %u KB | DFU token area %p present=%d (double-tap window %u ms)",
             (unsigned)(esp_psram_get_size() / 1024U), (void *)nora_token_area(),
             (int)nora_tokens_present(), (unsigned)NORA_DOUBLE_TAP_MS);
    ESP_LOGI(TAG, "Reset -> app_main %" PRIu32 " ms | tokens seen at boot: %08" PRIx32 " %08" PRIx32 " %08" PRIx32,
             s_boot_to_main_ms, s_dtap_boot_words[0], s_dtap_boot_words[1], s_dtap_boot_words[2]);
    ESP_LOGI(TAG, "USB mounted=%d suspended=%d | UAC cb=%" PRIu32 " bytes=%" PRIu32 " last=%" PRIu32 " extra=%" PRIu32 " | TinyUSB FIFO avail=%" PRIu32,
             tud_mounted(), tud_suspended(),
             atomic_load_explicit(&s_uac_cb_count, memory_order_relaxed),
             atomic_load_explicit(&s_uac_cb_bytes, memory_order_relaxed),
             atomic_load_explicit(&s_uac_cb_last_len, memory_order_relaxed),
             atomic_load_explicit(&s_uac_extra_bytes, memory_order_relaxed),
             (uint32_t)tud_audio_available());
    ESP_LOGI(TAG, "Ring buffer: %" PRIu32 "/%u frames | overrun=%" PRIu32 " underrun=%" PRIu32,
             rb_available_frames(&s_audio_rb), (unsigned)RING_BUF_CAPACITY_FRAMES,
             atomic_load(&s_audio_rb.overrun_count), atomic_load(&s_audio_rb.underrun_count));
    ESP_LOGI(TAG, "Drift comp: corr=%+.1f ppm | lvl_f=%.1f (target=%u)",
             atomic_load_explicit(&s_drift_corr_ppm, memory_order_relaxed),
             atomic_load_explicit(&s_drift_lvl_f, memory_order_relaxed),
             (unsigned)RING_BUF_PREFILL_FRAMES);
#if CONFIG_IDF_TARGET_ESP32S3 || CONFIG_IDF_TARGET_ESP32S2
    uint32_t doepctl1 = USB_DWC2_REG(USB_DWC2_DOEPCTL(1));
    ESP_LOGI(TAG, "DWC2 GRXFSIZ=%" PRIu32 " words (fix=%u) TXtop=%u | EP1 OUT MPS=%" PRIu32 " active=%d enabled=%d type=%" PRIu32 " | SOF frame=%" PRIu32,
             USB_DWC2_REG(USB_DWC2_GRXFSIZ) & 0xFFFFU,
             (unsigned)atomic_load_explicit(&s_usb_rxfifo_fix_words, memory_order_relaxed),
             (unsigned)usb_dwc2_tx_fifo_top(),
             doepctl1 & 0x7FFU, (int)((doepctl1 >> 15) & 1U), (int)((doepctl1 >> 31) & 1U),
             (doepctl1 >> 18) & 3U,
             (USB_DWC2_REG(USB_DWC2_DSTS) >> 8) & 0x3FFFU);
#endif
}

static float linear_to_dbfs(float v)
{
    return (v > 1e-5f) ? (20.0f * log10f(v)) : -96.0f;
}

static void cdc_cli_task(void *pvParameters)
{
    (void)pvParameters;
    static const float lfe_presets[5]  = { 0.0f, 0.5012f, 0.7079f, 1.0000f, 1.4125f };
    static const char *lfe_labels[5]   = { "Off", "-6 dB", "-3 dB", "0 dB", "+3 dB" };

    static const float trim_presets[4] = { 0.7079f, 1.0000f, 1.4125f, 1.9953f };
    static const char *trim_labels[4]  = { "-3 dB", "0 dB", "+3 dB", "+6 dB" };

    static const float width_presets[4] = { 0.75f, 1.00f, 1.25f, 1.50f };
    static const char *width_labels[4]  = { "75% (Narrow / Crossfeed)", "100% (Natural)", "125% (Wide)", "150% (Ultra Wide)" };

    uint8_t lfe_idx   = 2; // 預設 -3 dB
    uint8_t fc_idx    = 1; // 預設  0 dB
    uint8_t surr_idx  = 1; // 預設  0 dB
    uint8_t width_idx = 1; // 預設 100%

    while (1) {
        if (atomic_exchange(&s_dfu_reboot_req, false)) {
            reboot_to_arduino_dfu();
        }
        if (tud_cdc_connected() && tud_cdc_available() > 0) {
            int ch = tud_cdc_read_char();
            switch (ch) {
                case 'h':
                case 'H':
                case '?':
                    print_cli_help();
                    break;

                case 'v':
                case 'V': {
                    hrtf_profile_t next_p = (hrtf_profile_t)((hrtf_engine_get_profile() + 1U) % HRTF_PROFILE_MAX);
                    hrtf_engine_set_profile(next_p);
                    if (hrtf_engine_get_bypass()) {
                        hrtf_engine_set_bypass(false);
                    }
                    ESP_LOGI(TAG, "HRTF Profile -> [%u/%u] %s",
                             (unsigned)next_p + 1U, (unsigned)HRTF_PROFILE_MAX, hrtf_profile_name(next_p));
                    break;
                }

                case 'n':
                case 'N': {
                    hrtf_compute_tier_t next_tier = (hrtf_compute_tier_t)((hrtf_engine_get_tier() + 1U) % HRTF_TIER_MAX);
                    hrtf_engine_set_tier(next_tier);
                    ESP_LOGI(TAG, "DSP Compute Tier -> %s", hrtf_tier_name(next_tier));
                    break;
                }

                case 'b':
                case 'B': {
                    bool next = !hrtf_engine_get_bypass();
                    hrtf_engine_set_bypass(next);
                    ESP_LOGI(TAG, "Mode switched -> %s",
                             next ? "BYPASS (Standard 5.1 Downmix)"
                                  : hrtf_profile_name(hrtf_engine_get_profile()));
                    break;
                }

                case 'e':
                case 'E': {
                    hrtf_room_t next_r = (hrtf_room_t)((hrtf_engine_get_room() + 1U) % HRTF_ROOM_MAX);
                    hrtf_engine_set_room(next_r);
                    ESP_LOGI(TAG, "Room Externalization -> %s", hrtf_room_name(next_r));
                    break;
                }

                case 'w':
                case 'W':
                    width_idx = (width_idx + 1U) % 4U;
                    hrtf_engine_set_width(width_presets[width_idx]);
                    ESP_LOGI(TAG, "Spatial Width -> %s", width_labels[width_idx]);
                    break;

                case 'c':
                case 'C':
                    fc_idx = (fc_idx + 1U) % 4U;
                    hrtf_engine_set_center_gain(trim_presets[fc_idx]);
                    ESP_LOGI(TAG, "Center (FC) Level -> %s (x%.2f)", trim_labels[fc_idx], trim_presets[fc_idx]);
                    break;

                case 's':
                case 'S':
                    surr_idx = (surr_idx + 1U) % 4U;
                    hrtf_engine_set_surround_gain(trim_presets[surr_idx]);
                    ESP_LOGI(TAG, "Surround (SL/SR) Level -> %s (x%.2f)", trim_labels[surr_idx], trim_presets[surr_idx]);
                    break;

                case 'l':
                case 'L':
                    lfe_idx = (lfe_idx + 1U) % 5U;
                    hrtf_engine_set_lfe_gain(lfe_presets[lfe_idx]);
                    ESP_LOGI(TAG, "Subwoofer (SW) Level -> %s (120Hz LPF)", lfe_labels[lfe_idx]);
                    break;

                case 'k':
                case 'K': {
                    hrtf_tone_t next_t = (hrtf_tone_t)((hrtf_engine_get_tone() + 1U) % HRTF_TONE_MAX);
                    hrtf_engine_set_tone(next_t);
                    ESP_LOGI(TAG, "Tone Tilt -> %s", hrtf_tone_name(next_t));
                    break;
                }

                case 'x':
                case 'X':
                    print_hrtf_params_status();
                    break;

                case '0':
                    hrtf_engine_reset_defaults();
                    lfe_idx   = 2;
                    fc_idx    = 1;
                    surr_idx  = 1;
                    width_idx = 1;
                    ESP_LOGI(TAG, "All HRTF parameters reset to recommended defaults.");
                    print_hrtf_params_status();
                    break;

                case 't':
                case 'T':
                    atomic_store(&s_selftest_req, true);
                    break;

                case 'm':
                case 'M': {
                    float peaks[AUDIO_IN_CHANNELS];
                    hrtf_engine_get_and_reset_peaks(peaks);
                    ESP_LOGI(TAG, "5.1 Peaks (dBFS) | FL:%5.1f FR:%5.1f FC:%5.1f SW:%5.1f SL:%5.1f SR:%5.1f",
                             linear_to_dbfs(peaks[AUDIO_CH_FL]),
                             linear_to_dbfs(peaks[AUDIO_CH_FR]),
                             linear_to_dbfs(peaks[AUDIO_CH_FC]),
                             linear_to_dbfs(peaks[AUDIO_CH_LFE]),
                             linear_to_dbfs(peaks[AUDIO_CH_SL]),
                             linear_to_dbfs(peaks[AUDIO_CH_SR]));
                    break;
                }

                case 'i':
                case 'I':
                    oled_ui_scan_i2c();
                    break;

                case 'o':
                case 'O':
                    oled_ui_blind_test();
                    break;

                case 'd':
                case 'D':
                    reboot_to_arduino_dfu();
                    break;

                case 'u':
                case 'U':
                    print_usb_audio_status();
                    break;

#if AUDIO_OUT_PDM
                case 'p':
                case 'P':
                    atomic_store(&s_pdm_preset_req, (atomic_load(&s_pdm_preset_cur) + 1) % PDM_PRESET_NUM);
                    break;
#endif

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

    // 延遲 500ms 待 USB 複合裝置完成列舉與電源穩定後再初始化 OLED
    vTaskDelay(pdMS_TO_TICKS(500));

    while (1) {
        // 尚未偵測到 OLED (或中途斷線) 時定期重新偵測，不結束任務：
        // 開機後才接上螢幕或修正接線後，最多 OLED_RETRY_MS 內即自動點亮
        if (!oled_ui_is_ready() && oled_ui_init() != ESP_OK) {
            vTaskDelay(pdMS_TO_TICKS(OLED_RETRY_MS));
            continue;
        }

        st.mode_tag       = hrtf_profile_short_tag(hrtf_engine_get_profile());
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
    s_boot_to_main_ms = (uint32_t)(esp_rtc_get_time_us() / 1000U);

    // 掛載 CDC 除錯日誌分流
    s_orig_vprintf = esp_log_set_vprintf(cdc_log_vprintf);

    // Arduino Nano ESP32 bootloader 啟用 rollback：DFU 燒入的韌體若未標記為有效，
    // 下次重開機 (拔插、按 RST、當機) 會被退回 DFU 模式 → 開機即標記有效
    esp_ota_mark_app_valid_cancel_rollback();
    s_boot_reset_reason = esp_reset_reason();

    // 連按兩下 RST 進入 Arduino DFU (同 Arduino 原廠草稿碼行為)
    double_tap_check();

    ESP_LOGI(TAG, "=== std_local_dac: ESP32-S3 5.1 UAC2 -> HRTF 3D Binaural DAC ===");

    // 1. 初始化無鎖環形緩衝區
    rb_init(&s_audio_rb);

    // 2. 初始化 10 組 128-tap esp-dsp HRTF 濾波器引擎
    ESP_ERROR_CHECK(hrtf_engine_init());

    // 3. 初始化 I2S 驅動 (PCM5102A DAC，或 PDM 版由 D2/D3 直接輸出)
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

    // 5. 初始化 UAC2 USB 複合裝置 (優先啟動 USB 確保不因外設阻塞)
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

    // 6. 在 Core 0 建立低優先權 CDC 除錯指令任務與 OLED 儀表板任務
    xTaskCreatePinnedToCore(cdc_cli_task, "cdc_cli_task", 3072, NULL, 2, NULL, 0);
    xTaskCreatePinnedToCore(oled_ui_task, "oled_ui_task", OLED_TASK_STACK_SIZE, NULL,
                            OLED_TASK_PRIORITY, NULL, OLED_TASK_CORE);

    ESP_LOGI(TAG, "USB UAC2 5.1 + CDC Composite Device ready! Press 'h' in CDC console for commands.");
}
