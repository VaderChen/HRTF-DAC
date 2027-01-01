#include "audio_task.h"

#include <math.h>
#include "driver/i2s_std.h"
#include "esp_cpu.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "audio_input.h"
#include "usb_audio.h"
#include "dsp_port.h"
#include "hrtf_engine.h"
#include "rate_conv.h"
#include "resampler.h"
#include "stereo_tone.h"

static const char *TAG = "audio";

#define B DSP_BLOCK_FRAMES

static ring_t           *s_ring;
static i2s_chan_handle_t s_tx;
static _Atomic bool      s_playing, s_test_req, s_exact, s_host_clock;
static _Atomic uint32_t  s_rate, s_out_rate, s_want_out, s_underruns, s_max_parts = HRTF_IR_PARTS;
static _Atomic float     s_load_avg, s_load_peak, s_ppm, s_level, s_gap_ms, s_buffer_ms;
static _Atomic uint32_t  s_dma_late;
static _Atomic bool      s_feeding;     // I2S 剛啟動、還沒有資料時不算斷音

// =============================================================================
// I2S
// =============================================================================
static IRAM_ATTR bool on_dma_late(i2s_chan_handle_t h, i2s_event_data_t *e, void *ctx)
{
    (void)h; (void)e; (void)ctx;
    if (atomic_load_explicit(&s_feeding, memory_order_relaxed)) {
        atomic_fetch_add_explicit(&s_dma_late, 1U, memory_order_relaxed);
    }
    return false;
}

static esp_err_t i2s_open(uint32_t fs, uint32_t bufs, uint32_t frames)
{
    i2s_chan_config_t ch = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    ch.dma_desc_num  = bufs;
    ch.dma_frame_num = frames;
    ch.auto_clear    = true;
    i2s_std_config_t std = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(fs),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,            // PCM5102 由 BCK (64 fs) 以內部 PLL 產生主時脈
            .bclk = I2S_PIN_BCLK,
            .ws   = I2S_PIN_LRC,
            .dout = I2S_PIN_DOUT,
            .din  = I2S_GPIO_UNUSED,
        },
    };
    std.clk_cfg.clk_src = I2S_CLK_SRC_APLL;     // 音訊專用 PLL：整數分頻，BCK 抖動低於預設的小數分頻
    if (rc_level(fs) == 3U) {
        std.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_128;      // 256 fs 會超出 APLL 的範圍；BCK 仍是 64 fs
    }
    const i2s_event_callbacks_t cb = { .on_send_q_ovf = on_dma_late };
    esp_err_t err = i2s_new_channel(&ch, &s_tx, NULL);
    if (err != ESP_OK) {
        s_tx = NULL;
        return err;
    }
    if ((err = i2s_channel_init_std_mode(s_tx, &std)) != ESP_OK || (err = i2s_channel_register_event_callback(s_tx, &cb, NULL)) != ESP_OK ||
        (err = i2s_channel_enable(s_tx)) != ESP_OK) {
        i2s_del_channel(s_tx);
        s_tx = NULL;
    }
    return err;
}

#define I2S_DMA_RESERVE 12288U
static void i2s_start(uint32_t fs, bool small)
{
    static const uint8_t descs[4] = { I2S_DMA_DESC_NUM, I2S_DMA_DESC_NUM, 8, 12 };      // 約 8 ~ 11 ms；每個緩衝區最多 4092 位元組
    const uint32_t lv = rc_level(fs), frames = I2S_DMA_FRAME_NUM << (lv ? 1U : 0U);
    atomic_store(&s_feeding, false);
    if (s_tx) {
        ESP_ERROR_CHECK(i2s_channel_disable(s_tx));
        ESP_ERROR_CHECK(i2s_del_channel(s_tx));
        s_tx = NULL;
    }
    uint32_t bufs = descs[lv];
    if (small && bufs > 6U) {
        bufs = 6;
    }
    while (bufs > I2S_DMA_DESC_NUM && heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA) < bufs * frames * 8U + I2S_DMA_RESERVE) {
        bufs--;                                                 // 留給 Wi-Fi 與 USB
    }
    esp_err_t err;
    while ((err = i2s_open(fs, bufs, frames)) == ESP_ERR_NO_MEM && bufs > 3U) {
        bufs--;                                                 // 內部記憶體不足：緩衝短一點仍可播放
    }
    ESP_ERROR_CHECK(err);
    atomic_store(&s_buffer_ms, (float)(bufs * frames) * 1000.0f / (float)fs);
    ESP_LOGI(TAG, "I2S %u Hz, 32-bit, %u x %u frames, BCK=GPIO%d LCK=GPIO%d DIN=GPIO%d", (unsigned)fs, (unsigned)bufs, (unsigned)frames,
             I2S_PIN_BCLK, I2S_PIN_LRC, I2S_PIN_DOUT);
}

// 以靜音填滿緩衝：不足就開始播放，會為了追趕而讀空來源
static void i2s_fill(void)
{
    static const int32_t silence[256];
    size_t written;
    do {
        i2s_channel_write(s_tx, silence, sizeof(silence), &written, 0);
    } while (written == sizeof(silence));
}

// =============================================================================
// 自我測試：每聲道 0.8 秒，1 秒間隔；LFE 用 60 Hz
// =============================================================================
static bool selftest_fill(int32_t *in, uint32_t frames, uint32_t width, uint32_t *pos, uint32_t fs)
{
    static const float freq[AUDIO_IN_CHANNELS] = { 440.0f, 554.4f, 659.3f, 60.0f, 392.0f, 493.9f, 349.2f, 466.2f,
                                                    523.3f, 587.3f, 698.5f, 784.0f };
    const uint32_t channels = hrtf_layout_channels(audio_input_layout());
    const uint32_t slot = fs, on = fs * 8U / 10U, fade = fs / 100U;
    memset(in, 0, sizeof(int32_t) * width * frames);
    for (uint32_t n = 0; n < frames; n++, (*pos)++) {
        const uint32_t ch = *pos / slot, t = *pos % slot;
        if (ch >= channels || ch >= width) {
            return false;
        }
        if (t < on) {
            float env = 1.0f;
            if (t < fade) env = (float)t / (float)fade;
            if (t > on - fade) env = (float)(on - t) / (float)fade;
            const float ph = freq[ch] / (float)fs * (float)t;
            in[n * width + ch] = (int32_t)(0.35f * env * sinf(2.0f * (float)M_PI * (ph - floorf(ph))) * 2147483647.0f);
        }
    }
    return true;
}

// =============================================================================
// 輸出：浮點 -> 32-bit
// =============================================================================
static DSP_HOT void to_i32(const float (*x)[2], uint32_t n, int32_t *out)
{
    static uint32_t dith = 0x1234567U;
    const float *const v = &x[0][0];
    uint32_t s = dith;
    for (uint32_t i = 0; i < n * 2U; i++) {
        // 24-bit TPDF 抖動後以 32-bit slot 送出 (PCM5102 有效 24-bit 以上)
        s = s * 1664525U + 1013904223U;
        const float d = (float)((int32_t)(s >> 24) - (int32_t)((s >> 16) & 0xFFU));
        const float y = v[i] * 2147483392.0f + d;
        out[i] = (y >= 2147483392.0f) ? 2147483392 : (y <= -2147483392.0f) ? -2147483392 : (int32_t)y;
    }
    dith = s;
}

// 立體聲模式不需任何處理時：音量 0 dB 時逐位元相同，否則以整數相乘 (捨入誤差在 32-bit 的最低位)
#define GAIN_ONE (1U << 30)
static DSP_HOT void scale_i32(int32_t *x, uint32_t n, uint32_t g0, uint32_t g1)
{
    if (g0 == GAIN_ONE && g1 == GAIN_ONE) {
        return;
    }
    const int32_t dg = ((int32_t)g1 - (int32_t)g0) / (int32_t)n;
    int32_t g = (int32_t)g0;
    for (uint32_t i = 0; i < n; i++) {
        g += dg;
        x[2U * i]      = (int32_t)(((int64_t)x[2U * i] * g + (1 << 29)) >> 30);
        x[2U * i + 1U] = (int32_t)(((int64_t)x[2U * i + 1U] * g + (1 << 29)) >> 30);
    }
}

// =============================================================================
// DSP 任務：每次迴圈處理 128 個 44.1 / 48 kHz 樣本的時間 (約 2.7 ms)；轉換取樣率時分成四段送出，暫存區才不必很大
// =============================================================================
#define CONVERT_GAIN_MAX    0.7079f     // -3 dB：內插後樣本之間的峰值可能高於原本的樣本
#define FEEDBACK_LIMIT      0.0025f     // 水位持續偏離 (約 60%)：電腦沒有依照回授調整，改用重取樣
#define FEEDBACK_PATIENCE   1100U       // 約 3 秒

typedef struct {
    uint32_t fs, out, level;        // 來源與輸出取樣率、來源是基本取樣率的 2^level 倍
    bool     stereo;                // 立體聲模式
    bool     host_clock;            // 電腦依回授調整傳送速度
    bool     usb;
    float    target;                // 目標水位
    float    budget;                // 一次迴圈的 CPU 週期數
} plan_t;

// 直通 (BYPASS) 不做任何處理，因此也不轉換取樣率
static uint32_t output_for(uint32_t fs, bool bypass)
{
    const uint32_t want = atomic_load(&s_want_out);
    return (want && !bypass) ? want : fs;
}

static void configure(plan_t *p, bool stereo, uint32_t fs, uint32_t out, bool usb, bool host_clock)
{
    static const uint16_t targets[4] = { 384, 768, 1536, 1536 };        // 立體聲：8、8、8、4 ms
    const uint32_t width = stereo ? AUDIO_OUT_CHANNELS : AUDIO_IN_CHANNELS;
    ring_close(s_ring);                 // 設定期間收到的聲音不保留
    do {
        vTaskDelay(1);
    } while (!ring_closed(s_ring));
    if (!s_tx || out != p->out || (usb != p->usb && rc_level(out) > 1U)) {
        i2s_start(out, !usb);           // AirPlay 運算少，緩衝可以短一點，把記憶體留給 Wi-Fi
    }
    const uint32_t lv = rc_level(fs);
    if (!stereo && (p->stereo || fs != p->fs)) {
        hrtf_engine_set_rate(fs);
    }
    *p = (plan_t){
        .fs = fs, .out = out, .level = lv, .stereo = stereo, .usb = usb, .host_clock = host_clock,
        .target = stereo ? (float)targets[lv] : (float)RING_BUF_PREFILL_FRAMES,
        .budget = (float)(B << lv) / (float)fs * (float)esp_rom_get_cpu_ticks_per_us() * 1.0e6f,
    };
    rc_config(fs, out, !host_clock);
    st_reset(fs);
    i2s_fill();
    ring_open(s_ring, width);
    atomic_store(&s_rate, fs);
    atomic_store(&s_out_rate, out);
    ESP_LOGI(TAG, "%s %u -> %u Hz, %s", stereo ? "stereo" : "HRTF", (unsigned)fs, (unsigned)out,
             host_clock ? "source follows our clock" : "tracking the source clock");
}

static void audio_task(void *arg)
{
    (void)arg;
    // 各階段不同時使用，因此共用記憶體：輸入算完後改放轉換前的聲音，轉換結果則原地換成整數
    static union {
        int32_t multi[B][AUDIO_IN_CHANNELS];
        int32_t pair[RC_MAX_IN][2];
        float   mix[RC_MAX_IN][2];
    } in;
    static union {
        float   f[RC_MAX_OUT][2];
        int32_t i[RC_MAX_OUT * 2U];
    } out;
    static float l[B], r[B];

    plan_t p = {0};
    drift_t drift;
    drift_reset(&drift, 1.0f);
    bool playing = false, testing = false, follow = true, dry = false, exact = false;
    uint32_t test_pos = 0, over = 0, stray = 0, drops = 0, gain_q = 0;
    uint8_t last_sync = USB_SYNC_COUNT;
    float avg = 0.0f, gain = 0.0f;
    int64_t t_write = 0;

    for (;;) {
        // --- 來源的格式、取樣率或輸出設定改變 ---
        const uint8_t layout = audio_input_layout();
        const bool stereo = layout == HRTF_LAYOUT_STEREO, usb = layout < HRTF_LAYOUT_USB_COUNT;
        uint32_t fs = audio_input_rate();
        if (!rc_rate_valid(fs) || (!stereo && rc_level(fs) > 0U)) {
            fs = AUDIO_RATE_DEFAULT;                    // 正在切換格式
        }
        const uint8_t sync = audio_input_sync();
        if (stereo != p.stereo || usb != p.usb || fs != p.fs || sync != last_sync) {
            follow = true;                              // 新的連線或取樣率：重新嘗試由電腦調整
            last_sync = sync;
        }
        const bool host_clock = follow && sync != USB_SYNC_NONE;
        hrtf_params_t set;
        hrtf_engine_get_params(&set);
        const uint32_t want_out = output_for(fs, set.bypass);
        if (stereo != p.stereo || usb != p.usb || fs != p.fs || want_out != p.out || host_clock != p.host_clock) {
            configure(&p, stereo, fs, want_out, usb, host_clock);
            playing = dry = false;
            stray = drops = 0;
            t_write = 0;
        }

        // --- 水位與時脈：預填滿目標水位才起播 ---
        const uint32_t level = ring_level(s_ring);
        if (!audio_input_streaming()) {
            dry = false;                                // 來源已停止：先前讀空只是播放結束
            drops = 0;
        }
        if (!playing && level + (B << p.level) / 2U >= (uint32_t)p.target) {      // 每次迴圈才檢查一次，平均起來剛好是目標水位
            playing = true;
            drift_reset(&drift, p.target);
            if (dry) {                                  // 播放中途斷了一段又繼續
                dry = false;
                atomic_fetch_add(&s_underruns, 1U);
                if (p.host_clock && ++drops >= 3U) {
                    follow = false;                     // 反覆不足：不再依賴電腦調整
                }
            }
        }
        if (playing) {
            drift_update(&drift, level);
            if (!p.host_clock) {
                rc_set_corr(drift.corr);
            } else if (fabsf(drift.corr) < FEEDBACK_LIMIT) {
                stray = 0;
            } else if (++stray > FEEDBACK_PATIENCE) {
                ESP_LOGW(TAG, "the source ignores the clock feedback, resampling instead");
                follow = false;
            }
        }
        audio_input_set_feedback(p.fs, playing && p.host_clock ? drift.corr : 0.0f);
        if (atomic_exchange(&s_test_req, false)) {
            testing = true;
            test_pos = 0;
        }

        // --- 多聲道：一次算完整個區塊，再分段轉換 ---
        const uint32_t chunk = rc_chunk(p.fs), chunks = B / RC_CHUNK;
        uint32_t cycles = 0, short_read = 0;
        const float volume = hrtf_engine_output_gain();
        if (!p.stereo) {
            if (playing) {
                short_read = ring_read(s_ring, &in.multi[0][0], B) < B;
            } else {
                memset(&in, 0, sizeof(in));
            }
            if (testing && !playing) {
                testing = selftest_fill(&in.multi[0][0], B, AUDIO_IN_CHANNELS, &test_pos, p.fs);
            }
            const uint32_t t0 = esp_cpu_get_cycle_count();
            hrtf_engine_process((const int32_t (*)[AUDIO_IN_CHANNELS])in.multi, l, r);
            cycles += esp_cpu_get_cycle_count() - t0;
        }

        for (uint32_t k = 0; k < chunks; k++) {
            uint32_t n = chunk;
            const void *data = &out;
            if (p.stereo) {
                if (playing) {
                    short_read |= ring_read(s_ring, &in.pair[0][0], n) < n;
                } else {
                    memset(in.pair, 0, n * sizeof(in.pair[0]));
                }
                if (testing && !playing) {
                    testing = selftest_fill(&in.pair[0][0], n, 2, &test_pos, p.fs);
                }
            }
            const uint32_t t0 = esp_cpu_get_cycle_count();
            if (p.stereo) {
                const bool tone = set.bypass ? st_update(1.0f, 0.0f, 0.0f, 0.0f) : st_update(set.width, set.bass_db, set.treble_db, hrtf_engine_get_boost());
                const float g1 = rc_bypassed() ? volume : fminf(volume, CONVERT_GAIN_MAX);
                exact = !tone && rc_bypassed();
                if (tone) {
                    hrtf_engine_note_input((const int32_t (*)[2])in.pair, n);
                } else {
                    hrtf_engine_note_stereo((const int32_t (*)[2])in.pair, n, 1U << p.level, g1);
                }
                if (exact) {
                    const uint32_t g = g1 >= 1.0f ? GAIN_ONE : (uint32_t)(g1 * (float)GAIN_ONE);
                    scale_i32(&in.pair[0][0], n, gain_q, g);
                    gain_q = g;
                    data = in.pair;
                    st_keep(in.pair, n, false);
                } else {
                    for (uint32_t i = 0; i < n; i++) {
                        in.mix[i][0] = (float)in.pair[i][0] * (1.0f / 2147483648.0f);
                        in.mix[i][1] = (float)in.pair[i][1] * (1.0f / 2147483648.0f);
                    }
                    if (tone) {
                        st_process(in.mix, n);
                    }
                    const float dg = (g1 - gain) / (float)n;
                    float g = gain;
                    for (uint32_t i = 0; i < n; i++) {
                        g += dg;
                        in.mix[i][0] *= g;
                        in.mix[i][1] *= g;
                    }
                    if (tone) {
                        const float lim = st_limit(in.mix, n, rc_bypassed() ? 1.0f : CONVERT_GAIN_MAX);
                        hrtf_engine_note_output((const float (*)[2])in.mix, n, 1U << p.level, g1, lim);
                    } else {
                        st_keep(in.mix, n, true);
                    }
                    gain_q = (uint32_t)(g1 * (float)GAIN_ONE);
                }
                gain = g1;
            } else {
                for (uint32_t i = 0; i < n; i++) {
                    in.mix[i][0] = l[k * RC_CHUNK + i];
                    in.mix[i][1] = r[k * RC_CHUNK + i];
                }
            }
            if (data == &out) {
                const float (*x)[2] = (const float (*)[2])in.mix;
                if (!rc_bypassed()) {
                    n = rc_process(x, n, out.f);
                    x = (const float (*)[2])out.f;
                }
                to_i32(x, n, out.i);
            }
            cycles += esp_cpu_get_cycle_count() - t0;

            size_t written;
            i2s_channel_write(s_tx, data, n * 2U * sizeof(int32_t), &written, portMAX_DELAY);
            const int64_t now = esp_timer_get_time();
            const float gap = t_write ? (float)(now - t_write) * 1.0e-3f : 0.0f;
            if (t_write) {
                atomic_store_explicit(&s_feeding, true, memory_order_relaxed);
            }
            t_write = now;
            if (gap > atomic_load_explicit(&s_gap_ms, memory_order_relaxed)) {
                atomic_store_explicit(&s_gap_ms, gap, memory_order_relaxed);
            }
        }

        if (short_read) {
            playing = false;                    // 來源停止送資料：以靜音收尾，殘響自然衰減
            dry = true;
        }

        // --- 過載保護：負載連續過高時縮短早期反射，餘裕恢復後不自動加回 (避免來回切換) ---
        const float load = 100.0f * (float)cycles / p.budget;
        avg += 0.02f * (load - avg);
        if (avg > 90.0f && !p.stereo) {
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
        atomic_store_explicit(&s_ppm, playing ? drift.corr * 1.0e6f : 0.0f, memory_order_relaxed);
        atomic_store_explicit(&s_level, playing ? drift.lvl_f : (float)level, memory_order_relaxed);
        atomic_store_explicit(&s_playing, playing, memory_order_relaxed);
        atomic_store_explicit(&s_host_clock, p.host_clock, memory_order_relaxed);
        atomic_store_explicit(&s_exact, p.stereo && exact && gain_q == GAIN_ONE, memory_order_relaxed);
    }
}

void audio_task_start(ring_t *ring)
{
    s_ring = ring;
    rc_init();
    xTaskCreatePinnedToCore(audio_task, "dsp", DSP_TASK_STACK_SIZE, NULL, DSP_TASK_PRIORITY, NULL, DSP_TASK_CORE);
}

void audio_task_selftest(void) { atomic_store(&s_test_req, true); }
void audio_task_set_output_rate(uint32_t hz) { atomic_store(&s_want_out, rc_rate_valid(hz) ? hz : 0U); }

void audio_task_get_status(audio_status_t *s, bool reset_peak)
{
    s->playing    = atomic_load(&s_playing);
    s->rate       = atomic_load(&s_rate);
    s->out_rate   = atomic_load(&s_out_rate);
    s->scope_rate = s->rate >> rc_level(s->rate);
    s->exact      = atomic_load(&s_exact);
    s->host_clock = atomic_load(&s_host_clock);
    s->load_avg   = atomic_load(&s_load_avg);
    s->load_peak  = reset_peak ? atomic_exchange(&s_load_peak, 0.0f) : atomic_load(&s_load_peak);
    s->gap_max_ms = reset_peak ? atomic_exchange(&s_gap_ms, 0.0f) : atomic_load(&s_gap_ms);
    s->buffer_ms  = atomic_load(&s_buffer_ms);
    s->dma_late   = atomic_load(&s_dma_late);
    s->drift_ppm  = atomic_load(&s_ppm);
    s->level      = atomic_load(&s_level);
    s->underruns  = atomic_load(&s_underruns);
    s->overruns   = atomic_load(&s_ring->overruns);
    s->max_taps   = atomic_load(&s_max_parts) * B;
}
