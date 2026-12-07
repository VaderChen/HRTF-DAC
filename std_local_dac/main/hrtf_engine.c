#include "hrtf_engine.h"
#include "hrir_coeffs.h"
#include "app_config.h"

#include <math.h>
#include <string.h>
#include <stdatomic.h>
#include "esp_dsp.h"
#include "esp_log.h"

static const char *TAG = "HRTF_DSP";

// 5 個方向聲道索引對應：0=FL, 1=FR, 2=FC, 3=SL, 4=SR
static const uint8_t s_dir_ch_map[HRTF_DIR_CHANNELS] = {
    AUDIO_CH_FL,
    AUDIO_CH_FR,
    AUDIO_CH_FC,
    AUDIO_CH_SL,
    AUDIO_CH_SR
};

// 10 組 FIR 濾波器控制結構 (左耳 5 組 + 右耳 5 組)
static fir_f32_t s_fir_l[HRTF_DIR_CHANNELS];
static fir_f32_t s_fir_r[HRTF_DIR_CHANNELS];

// 延遲線緩衝區：esp-dsp _aes3 最佳化組合語言要求 16-byte 對齊，且預留 +4 float 安全邊界
static float __attribute__((aligned(16))) s_delay_l[HRTF_DIR_CHANNELS][HRTF_FIR_TAPS + 4];
static float __attribute__((aligned(16))) s_delay_r[HRTF_DIR_CHANNELS][HRTF_FIR_TAPS + 4];

// 區塊運算暫存緩衝區 (皆置於內部 SRAM 並 16-byte 對齊)
static float __attribute__((aligned(16))) s_in_ch[AUDIO_IN_CHANNELS][DSP_BLOCK_FRAMES];
static float __attribute__((aligned(16))) s_tmp_conv[DSP_BLOCK_FRAMES];
static float __attribute__((aligned(16))) s_mix_l[DSP_BLOCK_FRAMES];
static float __attribute__((aligned(16))) s_mix_r[DSP_BLOCK_FRAMES];

// 執行期控制參數 (由 Core 0 UAC2 / CDC CLI 更新，Core 1 DSP 讀取)
static _Atomic float s_volume_gain = 1.0f;
static _Atomic bool  s_muted       = false;
static _Atomic bool  s_bypass      = false;
static _Atomic float s_lfe_gain    = HRTF_LFE_GAIN;

// 6 聲道即時峰值偵測 (供 CDC VU 表指令讀取)
static _Atomic float s_ch_peak[AUDIO_IN_CHANNELS];

// 軟限幅 (Soft-Clipping) + 硬飽和保護：避免 6 聲道疊加產生 int16 溢位爆音
static inline int16_t float_to_pcm16_sat(float x)
{
    // 超過 ±0.92 開始以 tanh 平滑壓縮，超過 ±1.0 硬截斷
    if (x > 0.92f) {
        x = 0.92f + 0.08f * tanhf((x - 0.92f) / 0.08f);
    } else if (x < -0.92f) {
        x = -0.92f + 0.08f * tanhf((x + 0.92f) / 0.08f);
    }

    if (x >= 1.0f) {
        return 32767;
    }
    if (x <= -1.0f) {
        return -32768;
    }
    return (int16_t)(x * 32767.0f);
}

esp_err_t hrtf_engine_init(void)
{
    float *coeffs_l[HRTF_DIR_CHANNELS] = {
        hrir_fl_l, hrir_fr_l, hrir_fc_l, hrir_sl_l, hrir_sr_l
    };
    float *coeffs_r[HRTF_DIR_CHANNELS] = {
        hrir_fl_r, hrir_fr_r, hrir_fc_r, hrir_sl_r, hrir_sr_r
    };

    memset(s_delay_l, 0, sizeof(s_delay_l));
    memset(s_delay_r, 0, sizeof(s_delay_r));

    for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
        atomic_store_explicit(&s_ch_peak[c], 0.0f, memory_order_relaxed);
    }

    for (uint32_t i = 0; i < HRTF_DIR_CHANNELS; i++) {
        esp_err_t err = dsps_fir_init_f32(&s_fir_l[i], coeffs_l[i], s_delay_l[i], HRTF_FIR_TAPS);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Left FIR[%lu] init failed: %s", (unsigned long)i, esp_err_to_name(err));
            return err;
        }
        err = dsps_fir_init_f32(&s_fir_r[i], coeffs_r[i], s_delay_r[i], HRTF_FIR_TAPS);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Right FIR[%lu] init failed: %s", (unsigned long)i, esp_err_to_name(err));
            return err;
        }
    }

    ESP_LOGI(TAG, "HRTF Engine initialized: 10 x %u-tap FIR (ESP32-S3 _aes3 accelerated)",
             (unsigned)HRTF_FIR_TAPS);
    return ESP_OK;
}

void hrtf_engine_set_volume(uint32_t volume_percent)
{
    if (volume_percent > 100) {
        volume_percent = 100;
    }
    // usb_device_uac 把主機的 UAC2 音量 (-50 ~ 0 dB) 線性換成 0 ~ 100：percent = (dB + 50) x 2
    // 這裡反推回 dB 再換成線性增益，讓系統音量滑桿的每一格都是實際的 dB 變化 (0% = 完全靜音)
    float gain = 0.0f;
    if (volume_percent > 0) {
        float db = (float)volume_percent * 0.5f - 50.0f;
        gain = powf(10.0f, db / 20.0f);
    }
    atomic_store_explicit(&s_volume_gain, gain, memory_order_relaxed);
}

void hrtf_engine_set_mute(bool mute)
{
    atomic_store_explicit(&s_muted, mute, memory_order_relaxed);
}

void hrtf_engine_set_bypass(bool bypass)
{
    atomic_store_explicit(&s_bypass, bypass, memory_order_relaxed);
}

bool hrtf_engine_get_bypass(void)
{
    return atomic_load_explicit(&s_bypass, memory_order_relaxed);
}

void hrtf_engine_set_lfe_gain(float gain)
{
    if (gain < 0.0f) gain = 0.0f;
    if (gain > 1.5f) gain = 1.5f;
    atomic_store_explicit(&s_lfe_gain, gain, memory_order_relaxed);
}

float hrtf_engine_get_lfe_gain(void)
{
    return atomic_load_explicit(&s_lfe_gain, memory_order_relaxed);
}

void hrtf_engine_get_and_reset_peaks(float out_peaks[AUDIO_IN_CHANNELS])
{
    for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
        out_peaks[c] = atomic_exchange_explicit(&s_ch_peak[c], 0.0f, memory_order_relaxed);
    }
}

void hrtf_engine_process_block(const audio_frame_51_t *in_51,
                               int16_t *out_stereo,
                               uint32_t n_frames)
{
    if (n_frames == 0 || n_frames > DSP_BLOCK_FRAMES) {
        return;
    }

    const float raw_scale = 1.0f / 32768.0f;
    const float gain_scale = raw_scale *
                             HRTF_MASTER_HEADROOM_GAIN *
                             atomic_load_explicit(&s_volume_gain, memory_order_relaxed);
    const float lfe_gain = atomic_load_explicit(&s_lfe_gain, memory_order_relaxed);

    float local_peak[AUDIO_IN_CHANNELS] = {0.0f};

    // 1. 解交錯 (De-interleave) 6 聲道 PCM，同時更新原始峰值電平
    for (uint32_t n = 0; n < n_frames; n++) {
        for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
            int16_t s = in_51[n].ch[c];
            float abs_raw = fabsf((float)s) * raw_scale;
            if (abs_raw > local_peak[c]) {
                local_peak[c] = abs_raw;
            }
            s_in_ch[c][n] = (float)s * gain_scale;
        }
    }

    // 寫入峰值統計 (保留最大值直到 CLI 讀取重置)
    for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
        float prev = atomic_load_explicit(&s_ch_peak[c], memory_order_relaxed);
        if (local_peak[c] > prev) {
            atomic_store_explicit(&s_ch_peak[c], local_peak[c], memory_order_relaxed);
        }
    }

    // 靜音只影響輸出：峰值已於上方更新，主機靜音時 OLED VU 仍顯示輸入電平
    if (atomic_load_explicit(&s_muted, memory_order_relaxed)) {
        memset(out_stereo, 0, n_frames * AUDIO_OUT_CHANNELS * sizeof(int16_t));
        return;
    }

    // 2. 初始化雙耳混音緩衝區：先直接混入 LFE 重低音聲道 (不經方向濾波，均分至左右耳)
    for (uint32_t n = 0; n < n_frames; n++) {
        float lfe_sample = s_in_ch[AUDIO_CH_LFE][n] * lfe_gain;
        s_mix_l[n] = lfe_sample;
        s_mix_r[n] = lfe_sample;
    }

    if (atomic_load_explicit(&s_bypass, memory_order_relaxed)) {
        // Bypass 模式：傳統 ITU-R BS.775 5.1 -> 2.0 平面降混，供即時 A/B 盲測對比
        const float k_downmix = 0.70710678f; // -3 dB
        for (uint32_t n = 0; n < n_frames; n++) {
            s_mix_l[n] += s_in_ch[AUDIO_CH_FL][n] +
                          k_downmix * s_in_ch[AUDIO_CH_FC][n] +
                          k_downmix * s_in_ch[AUDIO_CH_SL][n];
            s_mix_r[n] += s_in_ch[AUDIO_CH_FR][n] +
                          k_downmix * s_in_ch[AUDIO_CH_FC][n] +
                          k_downmix * s_in_ch[AUDIO_CH_SR][n];
        }
    } else {
        // 3. 執行 5 個方向聲道 × 左右耳 = 10 組 128-tap FIR 卷積並累加
        //    在 ESP32-S3 且啟用 CONFIG_DSP_OPTIMIZED=y 時，dsps_fir_f32 會自動分派至 dsps_fir_f32_aes3
        for (uint32_t c = 0; c < HRTF_DIR_CHANNELS; c++) {
            const float *ch_in = s_in_ch[s_dir_ch_map[c]];

            // 左耳 HRIR 卷積 + 向量累加
            dsps_fir_f32(&s_fir_l[c], ch_in, s_tmp_conv, (int)n_frames);
            dsps_add_f32(s_mix_l, s_tmp_conv, s_mix_l, (int)n_frames, 1, 1, 1);

            // 右耳 HRIR 卷積 + 向量累加
            dsps_fir_f32(&s_fir_r[c], ch_in, s_tmp_conv, (int)n_frames);
            dsps_add_f32(s_mix_r, s_tmp_conv, s_mix_r, (int)n_frames, 1, 1, 1);
        }
    }

    // 4. 防溢位飽和處理並交錯打包輸出至 2 聲道立體聲 PCM16
    for (uint32_t n = 0; n < n_frames; n++) {
        out_stereo[2 * n]     = float_to_pcm16_sat(s_mix_l[n]);
        out_stereo[2 * n + 1] = float_to_pcm16_sat(s_mix_r[n]);
    }
}
