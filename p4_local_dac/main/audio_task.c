#include "audio_task.h"

#include <math.h>
#include "driver/i2s_std.h"
#include "esp_cpu.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "audio_input.h"
#include "hrtf_engine.h"
#include "resampler.h"

static const char *TAG = "audio";

#define B DSP_BLOCK_FRAMES

static ring_t           *s_ring;
static i2s_chan_handle_t s_tx;
static _Atomic bool      s_playing, s_test_req;
static _Atomic uint32_t  s_rate, s_underruns, s_max_parts = HRTF_IR_PARTS;
static _Atomic float     s_load_avg, s_load_peak, s_ppm, s_level, s_gap_ms;
static _Atomic uint32_t  s_dma_late;

static IRAM_ATTR bool on_dma_late(i2s_chan_handle_t h, i2s_event_data_t *e, void *ctx)
{
    (void)h; (void)e; (void)ctx;
    atomic_fetch_add_explicit(&s_dma_late, 1U, memory_order_relaxed);
    return false;
}

static void i2s_start(uint32_t fs)
{
    if (!s_tx) {
        i2s_chan_config_t ch = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
        ch.dma_desc_num  = I2S_DMA_DESC_NUM;
        ch.dma_frame_num = I2S_DMA_FRAME_NUM;
        ch.auto_clear    = true;
        ESP_ERROR_CHECK(i2s_new_channel(&ch, &s_tx, NULL));

        i2s_std_config_t std = {
            .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(fs),
            .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
            .gpio_cfg = {
                .mclk = I2S_GPIO_UNUSED,        // PCM5102 由 BCK (64 fs) 以內部 PLL 產生主時脈
                .bclk = I2S_PIN_BCLK,
                .ws   = I2S_PIN_LRC,
                .dout = I2S_PIN_DOUT,
                .din  = I2S_GPIO_UNUSED,
            },
        };
        std.clk_cfg.clk_src = I2S_CLK_SRC_APLL; // 音訊專用 PLL：整數分頻，BCK 抖動低於預設的小數分頻
        ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &std));
        const i2s_event_callbacks_t cb = { .on_send_q_ovf = on_dma_late };
        ESP_ERROR_CHECK(i2s_channel_register_event_callback(s_tx, &cb, NULL));
    } else {
        ESP_ERROR_CHECK(i2s_channel_disable(s_tx));
        i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(fs);
        clk.clk_src = I2S_CLK_SRC_APLL;
        ESP_ERROR_CHECK(i2s_channel_reconfig_std_clock(s_tx, &clk));
    }
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));
    ESP_LOGI(TAG, "I2S %u Hz, 32-bit, BCK=GPIO%d LCK=GPIO%d DIN=GPIO%d", (unsigned)fs, I2S_PIN_BCLK, I2S_PIN_LRC, I2S_PIN_DOUT);
}

// 自我測試：每聲道 0.8 秒，1 秒間隔；LFE 用 60 Hz
static bool selftest_fill(int32_t in[][AUDIO_IN_CHANNELS], uint32_t *pos, uint32_t fs)
{
    static const float freq[AUDIO_IN_CHANNELS] = { 440.0f, 554.4f, 659.3f, 60.0f, 392.0f, 493.9f, 349.2f, 466.2f,
                                                    523.3f, 587.3f, 698.5f, 784.0f };
    const uint32_t channels = hrtf_layout_channels(audio_input_layout());
    const uint32_t slot = fs, on = fs * 8U / 10U, fade = fs / 100U;
    memset(in, 0, sizeof(int32_t) * AUDIO_IN_CHANNELS * B);
    for (uint32_t n = 0; n < B; n++, (*pos)++) {
        const uint32_t ch = *pos / slot, t = *pos % slot;
        if (ch >= channels) {
            return false;
        }
        if (t < on) {
            float env = 1.0f;
            if (t < fade) env = (float)t / (float)fade;
            if (t > on - fade) env = (float)(on - t) / (float)fade;
            const float ph = freq[ch] / (float)fs * (float)t;
            in[n][ch] = (int32_t)(0.35f * env * sinf(2.0f * (float)M_PI * (ph - floorf(ph))) * 2147483647.0f);
        }
    }
    return true;
}

static void audio_task(void *arg)
{
    (void)arg;
    static int32_t in[B][AUDIO_IN_CHANNELS];
    static float l[B], r[B], res[RS_MAX_OUT_FRAMES * 2];
    static int32_t out[RS_MAX_OUT_FRAMES * 2];
    static resampler_t rs;

    uint32_t fs = audio_input_rate();
    i2s_start(fs);
    atomic_store(&s_rate, fs);
    rs_reset(&rs, (float)RING_BUF_PREFILL_FRAMES);
    bool playing = false, testing = false;
    uint32_t test_pos = 0, over = 0, dith = 0x1234567U;
    float avg = 0.0f;
    int64_t t_write = 0;
    float budget = (float)B / (float)fs * (float)esp_rom_get_cpu_ticks_per_us() * 1.0e6f;

    for (;;) {
        // --- 主機切換取樣率 ---
        const uint32_t want = audio_input_rate();
        if (want != fs) {
            fs = want;
            i2s_start(fs);
            t_write = 0;
            hrtf_engine_set_rate(fs);
            ring_flush(s_ring);
            rs_reset(&rs, (float)RING_BUF_PREFILL_FRAMES);
            playing = false;
            budget = (float)B / (float)fs * (float)esp_rom_get_cpu_ticks_per_us() * 1.0e6f;
            atomic_store(&s_rate, fs);
        }

        // --- 取得輸入：預填滿目標水位才起播 ---
        const uint32_t level = ring_level(s_ring);
        if (!playing && level >= RING_BUF_PREFILL_FRAMES) {
            playing = true;
            rs_reset(&rs, (float)RING_BUF_PREFILL_FRAMES);
        }
        if (playing) {
            rs_update(&rs, level);
            if (ring_read(s_ring, in, B) < B) {
                playing = false;            // 主機停止送資料：以靜音收尾，殘響自然衰減
                if (audio_input_streaming()) {
                    atomic_fetch_add(&s_underruns, 1U);
                }
            }
        } else {
            memset(in, 0, sizeof(in));
        }
        if (atomic_exchange(&s_test_req, false)) {
            testing = true;
            test_pos = 0;
        }
        if (testing && !playing) {
            testing = selftest_fill(in, &test_pos, fs);
        }

        // --- DSP ---
        const uint32_t t0 = esp_cpu_get_cycle_count();
        hrtf_engine_process((const int32_t (*)[AUDIO_IN_CHANNELS])in, l, r);
        const uint32_t frames = rs_process(&rs, l, r, res);
        for (uint32_t i = 0; i < frames * 2U; i++) {
            // 24-bit TPDF 抖動後以 32-bit slot 送出 (PCM5102 有效 24-bit 以上)
            dith = dith * 1664525U + 1013904223U;
            const float d = (float)((int32_t)(dith >> 24) - (int32_t)((dith >> 16) & 0xFFU));
            const float v = res[i] * 2147483392.0f + d;
            out[i] = (v >= 2147483392.0f) ? 2147483392 : (v <= -2147483392.0f) ? -2147483392 : (int32_t)v;
        }
        const float load = 100.0f * (float)(esp_cpu_get_cycle_count() - t0) / budget;

        // --- 過載保護：負載連續過高時縮短早期反射，餘裕恢復後不自動加回 (避免來回切換) ---
        avg += 0.02f * (load - avg);
        if (avg > 90.0f) {
            if (++over > 200U && atomic_load(&s_max_parts) > 4U) {
                atomic_fetch_sub(&s_max_parts, 4U);
                hrtf_engine_set_max_parts(atomic_load(&s_max_parts));
                over = 0;
            }
        } else {
            over = 0;
        }
        atomic_store_explicit(&s_load_avg, avg, memory_order_relaxed);
        if (load > atomic_load_explicit(&s_load_peak, memory_order_relaxed)) {
            atomic_store_explicit(&s_load_peak, load, memory_order_relaxed);
        }
        atomic_store_explicit(&s_ppm, playing ? rs.corr * 1.0e6f : 0.0f, memory_order_relaxed);
        atomic_store_explicit(&s_level, playing ? rs.lvl_f : (float)level, memory_order_relaxed);
        atomic_store_explicit(&s_playing, playing, memory_order_relaxed);

        size_t written;
        i2s_channel_write(s_tx, out, frames * 2U * sizeof(int32_t), &written, portMAX_DELAY);
        const int64_t now = esp_timer_get_time();
        const float gap = t_write ? (float)(now - t_write) * 1.0e-3f : 0.0f;
        t_write = now;
        if (gap > atomic_load_explicit(&s_gap_ms, memory_order_relaxed)) {
            atomic_store_explicit(&s_gap_ms, gap, memory_order_relaxed);
        }
    }
}

void audio_task_start(ring_t *ring)
{
    s_ring = ring;
    rs_init();
    xTaskCreatePinnedToCore(audio_task, "dsp", DSP_TASK_STACK_SIZE, NULL, DSP_TASK_PRIORITY, NULL, DSP_TASK_CORE);
}

void audio_task_selftest(void) { atomic_store(&s_test_req, true); }

void audio_task_get_status(audio_status_t *s, bool reset_peak)
{
    s->playing   = atomic_load(&s_playing);
    s->rate      = atomic_load(&s_rate);
    s->load_avg  = atomic_load(&s_load_avg);
    s->load_peak = reset_peak ? atomic_exchange(&s_load_peak, 0.0f) : atomic_load(&s_load_peak);
    s->gap_max_ms = reset_peak ? atomic_exchange(&s_gap_ms, 0.0f) : atomic_load(&s_gap_ms);
    s->dma_late  = atomic_load(&s_dma_late);
    s->drift_ppm = atomic_load(&s_ppm);
    s->level     = atomic_load(&s_level);
    s->underruns = atomic_load(&s_underruns);
    s->overruns  = atomic_load(&s_ring->overruns);
    s->max_taps  = atomic_load(&s_max_parts) * B;
}
