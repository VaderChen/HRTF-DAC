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

// 三組 HRTF 演算法模型的左右耳係數查表
static float *const s_profile_coeffs_l[HRTF_PROFILE_MAX][HRTF_DIR_CHANNELS] = {
    [HRTF_PROFILE_KEMAR_DF_PLUS]  = { hrir_p0_fl_l, hrir_p0_fr_l, hrir_p0_fc_l, hrir_p0_sl_l, hrir_p0_sr_l },
    [HRTF_PROFILE_SPHERICAL_HIFI] = { hrir_p1_fl_l, hrir_p1_fr_l, hrir_p1_fc_l, hrir_p1_sl_l, hrir_p1_sr_l },
    [HRTF_PROFILE_KEMAR_DF_RAW]   = { hrir_p2_fl_l, hrir_p2_fr_l, hrir_p2_fc_l, hrir_p2_sl_l, hrir_p2_sr_l },
};

static float *const s_profile_coeffs_r[HRTF_PROFILE_MAX][HRTF_DIR_CHANNELS] = {
    [HRTF_PROFILE_KEMAR_DF_PLUS]  = { hrir_p0_fl_r, hrir_p0_fr_r, hrir_p0_fc_r, hrir_p0_sl_r, hrir_p0_sr_r },
    [HRTF_PROFILE_SPHERICAL_HIFI] = { hrir_p1_fl_r, hrir_p1_fr_r, hrir_p1_fc_r, hrir_p1_sl_r, hrir_p1_sr_r },
    [HRTF_PROFILE_KEMAR_DF_RAW]   = { hrir_p2_fl_r, hrir_p2_fr_r, hrir_p2_fc_r, hrir_p2_sl_r, hrir_p2_sr_r },
};

// 10 組 FIR 濾波器控制結構與延遲線 (16-byte 對齊供 ESP32-S3 _aes3 向量加速)
static fir_f32_t s_fir_l[HRTF_DIR_CHANNELS];
static fir_f32_t s_fir_r[HRTF_DIR_CHANNELS];
static float __attribute__((aligned(16))) s_delay_l[HRTF_DIR_CHANNELS][HRTF_FIR_TAPS + 4];
static float __attribute__((aligned(16))) s_delay_r[HRTF_DIR_CHANNELS][HRTF_FIR_TAPS + 4];

// 區塊運算暫存緩衝區
static float __attribute__((aligned(16))) s_in_ch[AUDIO_IN_CHANNELS][DSP_BLOCK_FRAMES];
static float __attribute__((aligned(16))) s_tmp_conv[DSP_BLOCK_FRAMES];
static float __attribute__((aligned(16))) s_mix_l[DSP_BLOCK_FRAMES];
static float __attribute__((aligned(16))) s_mix_r[DSP_BLOCK_FRAMES];

// =============================================================================
// 附加音質與空間感增強 DSP 狀態 (總耗時 < 35 µs / block)
// =============================================================================
// 1. SW / LFE 專用 120 Hz 二階 Butterworth 低通濾波器 (消除重低音聲道中高頻混濁串擾)
//    Fs = 44100 Hz, Fc = 120 Hz, Q = 0.7071
#define LFE_LP_B0   0.00007257f
#define LFE_LP_B1   0.00014514f
#define LFE_LP_B2   0.00007257f
#define LFE_LP_A1  -1.97581524f
#define LFE_LP_A2   0.97610552f
static float s_lfe_z1 = 0.0f, s_lfe_z2 = 0.0f;

// 2. KEMAR-DF+ 專用 190 Hz IIR 低頻繞射補償擱架 (補回 128-tap 視窗截斷的 +5.5 dB 渾厚低頻)
//    一階低通分離器 (Fc = 190 Hz @ 44.1 kHz -> alpha = 0.0267)，僅於 Profile 0 套用
#define BASS_COMP_ALPHA  0.0267f
#define BASS_COMP_BOOST  0.78f     // 1.0 + 0.78 = 1.78 (+5.0 dB @ DC, 平滑銜接至 250 Hz)
static float s_bass_lp_l = 0.0f, s_bass_lp_r = 0.0f;

// 3. 高頻音色傾斜濾波器 (Tone Tilt @ ~3.8 kHz -> alpha = 0.418)
#define TONE_TILT_ALPHA  0.418f
static float s_tone_lp_l = 0.0f, s_tone_lp_r = 0.0f;

// 4. 雙耳去相關早期房間反射延遲環 (1024 frames ≈ 23.2 ms，佔用 8 KB SRAM)
//    採用質數非對稱抽頭模擬左右側牆與交叉耳反射，消除無響室 HRIR 的「頭內效應」
#define ER_BUF_FRAMES    1024U
#define ER_BUF_MASK      (ER_BUF_FRAMES - 1U)
static float s_er_buf_l[ER_BUF_FRAMES];
static float s_er_buf_r[ER_BUF_FRAMES];
static uint32_t s_er_wr = 0;
static float s_er_damp_l = 0.0f, s_er_damp_r = 0.0f; // 4.2 kHz 牆面吸音阻尼狀態

static const float s_room_wet_gain[HRTF_ROOM_MAX] = {
    [HRTF_ROOM_OFF]    = 0.0f,
    [HRTF_ROOM_STUDIO] = 0.16f, // ~ -16 dB (自然推開頭內音場，不染色)
    [HRTF_ROOM_CINEMA] = 0.25f, // ~ -12 dB (劇院空間包圍感)
    [HRTF_ROOM_HALL]   = 0.37f, // ~ -8.6 dB (寬闊音樂廳)
};

// 執行期控制參數 (Atomic 跨核心無鎖更新)
static _Atomic float s_volume_gain   = 1.0f;
static _Atomic bool  s_muted         = false;
static _Atomic bool  s_bypass        = false;
static _Atomic int   s_profile       = (int)HRTF_PROFILE_KEMAR_DF_PLUS;
static _Atomic int   s_applied_prof  = (int)HRTF_PROFILE_KEMAR_DF_PLUS;
static _Atomic int   s_room          = (int)HRTF_ROOM_STUDIO;
static _Atomic float s_stereo_width  = 1.00f;
static _Atomic float s_center_gain   = 1.00f;
static _Atomic float s_surround_gain = 1.00f;
static _Atomic float s_lfe_gain      = HRTF_LFE_GAIN;
static _Atomic int   s_tone          = (int)HRTF_TONE_NEUTRAL;

// 6 聲道即時峰值偵測
static _Atomic float s_ch_peak[AUDIO_IN_CHANNELS];

// 軟限幅 (Soft-Clipping) + 硬飽和保護
static inline int16_t float_to_pcm16_sat(float x)
{
    if (x > 0.92f) {
        x = 0.92f + 0.08f * tanhf((x - 0.92f) / 0.08f);
    } else if (x < -0.92f) {
        x = -0.92f + 0.08f * tanhf((x + 0.92f) / 0.08f);
    }
    if (x >= 1.0f)  return 32767;
    if (x <= -1.0f) return -32768;
    return (int16_t)(x * 32767.0f);
}

void hrtf_engine_reset_defaults(void)
{
    atomic_store_explicit(&s_bypass, false, memory_order_relaxed);
    atomic_store_explicit(&s_profile, (int)HRTF_PROFILE_KEMAR_DF_PLUS, memory_order_relaxed);
    atomic_store_explicit(&s_room, (int)HRTF_ROOM_STUDIO, memory_order_relaxed);
    atomic_store_explicit(&s_stereo_width, 1.00f, memory_order_relaxed);
    atomic_store_explicit(&s_center_gain, 1.00f, memory_order_relaxed);
    atomic_store_explicit(&s_surround_gain, 1.00f, memory_order_relaxed);
    atomic_store_explicit(&s_lfe_gain, HRTF_LFE_GAIN, memory_order_relaxed);
    atomic_store_explicit(&s_tone, (int)HRTF_TONE_NEUTRAL, memory_order_relaxed);
}

esp_err_t hrtf_engine_init(void)
{
    memset(s_delay_l, 0, sizeof(s_delay_l));
    memset(s_delay_r, 0, sizeof(s_delay_r));
    memset(s_er_buf_l, 0, sizeof(s_er_buf_l));
    memset(s_er_buf_r, 0, sizeof(s_er_buf_r));
    s_er_wr = 0;
    s_er_damp_l = s_er_damp_r = 0.0f;
    s_lfe_z1 = s_lfe_z2 = 0.0f;
    s_bass_lp_l = s_bass_lp_r = 0.0f;
    s_tone_lp_l = s_tone_lp_r = 0.0f;

    for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
        atomic_store_explicit(&s_ch_peak[c], 0.0f, memory_order_relaxed);
    }

    int prof = atomic_load_explicit(&s_profile, memory_order_relaxed);
    if (prof < 0 || prof >= (int)HRTF_PROFILE_MAX) {
        prof = (int)HRTF_PROFILE_KEMAR_DF_PLUS;
    }
    atomic_store_explicit(&s_applied_prof, prof, memory_order_relaxed);

    for (uint32_t i = 0; i < HRTF_DIR_CHANNELS; i++) {
        esp_err_t err = dsps_fir_init_f32(&s_fir_l[i], s_profile_coeffs_l[prof][i], s_delay_l[i], HRTF_FIR_TAPS);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Left FIR[%lu] init failed: %s", (unsigned long)i, esp_err_to_name(err));
            return err;
        }
        err = dsps_fir_init_f32(&s_fir_r[i], s_profile_coeffs_r[prof][i], s_delay_r[i], HRTF_FIR_TAPS);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Right FIR[%lu] init failed: %s", (unsigned long)i, esp_err_to_name(err));
            return err;
        }
    }

    ESP_LOGI(TAG, "HRTF Engine initialized: 10 x %u-tap FIR [%s] + Early Reflections",
             (unsigned)HRTF_FIR_TAPS, hrtf_profile_name((hrtf_profile_t)prof));
    return ESP_OK;
}

const char *hrtf_profile_name(hrtf_profile_t p)
{
    switch (p) {
        case HRTF_PROFILE_KEMAR_DF_PLUS:  return "KEMAR-DF+ (MIT Diffuse-Field + Bass Comp)";
        case HRTF_PROFILE_SPHERICAL_HIFI: return "Spherical Hi-Fi (Brown-Duda + Pinna)";
        case HRTF_PROFILE_KEMAR_DF_RAW:   return "KEMAR-DF Raw (MIT Anechoic)";
        default:                          return "Unknown";
    }
}

const char *hrtf_profile_short_tag(hrtf_profile_t p)
{
    switch (p) {
        case HRTF_PROFILE_KEMAR_DF_PLUS:  return "KDF+";
        case HRTF_PROFILE_SPHERICAL_HIFI: return "SPHR";
        case HRTF_PROFILE_KEMAR_DF_RAW:   return "KRAW";
        default:                          return "HRTF";
    }
}

const char *hrtf_room_name(hrtf_room_t r)
{
    switch (r) {
        case HRTF_ROOM_OFF:    return "Off (Anechoic)";
        case HRTF_ROOM_STUDIO: return "Studio (-16 dB)";
        case HRTF_ROOM_CINEMA: return "Cinema (-12 dB)";
        case HRTF_ROOM_HALL:   return "Hall (-8.5 dB)";
        default:               return "Unknown";
    }
}

const char *hrtf_tone_name(hrtf_tone_t t)
{
    switch (t) {
        case HRTF_TONE_NEUTRAL: return "Neutral (0 dB)";
        case HRTF_TONE_WARM:    return "Warm (-3 dB >3.8kHz)";
        case HRTF_TONE_AIRY:    return "Airy (+3 dB >3.8kHz)";
        default:                return "Neutral";
    }
}

void hrtf_engine_get_params(hrtf_params_t *out_params)
{
    if (!out_params) return;
    out_params->profile       = hrtf_engine_get_profile();
    out_params->bypass        = hrtf_engine_get_bypass();
    out_params->room          = hrtf_engine_get_room();
    out_params->stereo_width  = hrtf_engine_get_width();
    out_params->center_gain   = hrtf_engine_get_center_gain();
    out_params->surround_gain = hrtf_engine_get_surround_gain();
    out_params->lfe_gain      = hrtf_engine_get_lfe_gain();
    out_params->tone          = hrtf_engine_get_tone();
}

void hrtf_engine_set_volume(uint32_t volume_percent)
{
    if (volume_percent > 100) volume_percent = 100;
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

void hrtf_engine_set_profile(hrtf_profile_t profile)
{
    if (profile >= HRTF_PROFILE_MAX) profile = HRTF_PROFILE_KEMAR_DF_PLUS;
    atomic_store_explicit(&s_profile, (int)profile, memory_order_relaxed);
}

hrtf_profile_t hrtf_engine_get_profile(void)
{
    return (hrtf_profile_t)atomic_load_explicit(&s_profile, memory_order_relaxed);
}

void hrtf_engine_set_bypass(bool bypass)
{
    atomic_store_explicit(&s_bypass, bypass, memory_order_relaxed);
}

bool hrtf_engine_get_bypass(void)
{
    return atomic_load_explicit(&s_bypass, memory_order_relaxed);
}

void hrtf_engine_set_room(hrtf_room_t room)
{
    if (room >= HRTF_ROOM_MAX) room = HRTF_ROOM_OFF;
    atomic_store_explicit(&s_room, (int)room, memory_order_relaxed);
}

hrtf_room_t hrtf_engine_get_room(void)
{
    return (hrtf_room_t)atomic_load_explicit(&s_room, memory_order_relaxed);
}

void hrtf_engine_set_width(float width)
{
    if (width < 0.2f) width = 0.2f;
    if (width > 2.0f) width = 2.0f;
    atomic_store_explicit(&s_stereo_width, width, memory_order_relaxed);
}

float hrtf_engine_get_width(void)
{
    return atomic_load_explicit(&s_stereo_width, memory_order_relaxed);
}

void hrtf_engine_set_center_gain(float gain)
{
    if (gain < 0.0f) gain = 0.0f;
    if (gain > 2.5f) gain = 2.5f;
    atomic_store_explicit(&s_center_gain, gain, memory_order_relaxed);
}

float hrtf_engine_get_center_gain(void)
{
    return atomic_load_explicit(&s_center_gain, memory_order_relaxed);
}

void hrtf_engine_set_surround_gain(float gain)
{
    if (gain < 0.0f) gain = 0.0f;
    if (gain > 2.5f) gain = 2.5f;
    atomic_store_explicit(&s_surround_gain, gain, memory_order_relaxed);
}

float hrtf_engine_get_surround_gain(void)
{
    return atomic_load_explicit(&s_surround_gain, memory_order_relaxed);
}

void hrtf_engine_set_lfe_gain(float gain)
{
    if (gain < 0.0f) gain = 0.0f;
    if (gain > 2.0f) gain = 2.0f;
    atomic_store_explicit(&s_lfe_gain, gain, memory_order_relaxed);
}

float hrtf_engine_get_lfe_gain(void)
{
    return atomic_load_explicit(&s_lfe_gain, memory_order_relaxed);
}

void hrtf_engine_set_tone(hrtf_tone_t tone)
{
    if (tone >= HRTF_TONE_MAX) tone = HRTF_TONE_NEUTRAL;
    atomic_store_explicit(&s_tone, (int)tone, memory_order_relaxed);
}

hrtf_tone_t hrtf_engine_get_tone(void)
{
    return (hrtf_tone_t)atomic_load_explicit(&s_tone, memory_order_relaxed);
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

    // 檢查是否於執行期切換了 HRTF 模型：保留既有延遲線指標、僅無縫替換係數表以防爆音
    int target_prof = atomic_load_explicit(&s_profile, memory_order_relaxed);
    if (target_prof != atomic_load_explicit(&s_applied_prof, memory_order_relaxed)) {
        for (uint32_t i = 0; i < HRTF_DIR_CHANNELS; i++) {
            s_fir_l[i].coeffs = s_profile_coeffs_l[target_prof][i];
            s_fir_r[i].coeffs = s_profile_coeffs_r[target_prof][i];
        }
        atomic_store_explicit(&s_applied_prof, target_prof, memory_order_relaxed);
    }

    const float raw_scale  = 1.0f / 32768.0f;
    const float gain_scale = raw_scale *
                             HRTF_MASTER_HEADROOM_GAIN *
                             atomic_load_explicit(&s_volume_gain, memory_order_relaxed);

    const float fc_trim   = atomic_load_explicit(&s_center_gain, memory_order_relaxed);
    const float surr_trim = atomic_load_explicit(&s_surround_gain, memory_order_relaxed);
    const float lfe_gain  = atomic_load_explicit(&s_lfe_gain, memory_order_relaxed);
    const float ch_trim[AUDIO_IN_CHANNELS] = {
        1.0f,       // FL
        1.0f,       // FR
        fc_trim,    // FC (中置人聲獨立微調)
        1.0f,       // LFE (下方獨立經 120Hz 低通與 lfe_gain 處理)
        surr_trim,  // SL (後環繞獨立微調)
        surr_trim   // SR
    };

    float local_peak[AUDIO_IN_CHANNELS] = {0.0f};

    // 1. 解交錯 6 聲道 PCM，統計原始輸入峰值並套用各聲道獨立增益
    for (uint32_t n = 0; n < n_frames; n++) {
        for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
            int16_t s = in_51[n].ch[c];
            float abs_raw = fabsf((float)s) * raw_scale;
            if (abs_raw > local_peak[c]) {
                local_peak[c] = abs_raw;
            }
            s_in_ch[c][n] = (float)s * gain_scale * ch_trim[c];
        }
    }

    for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
        float prev = atomic_load_explicit(&s_ch_peak[c], memory_order_relaxed);
        if (local_peak[c] > prev) {
            atomic_store_explicit(&s_ch_peak[c], local_peak[c], memory_order_relaxed);
        }
    }

    if (atomic_load_explicit(&s_muted, memory_order_relaxed)) {
        memset(out_stereo, 0, n_frames * AUDIO_OUT_CHANNELS * sizeof(int16_t));
        return;
    }

    // 2. 初始化混音緩衝區：將 LFE 經 120 Hz 二階 Butterworth 低通濾波後均分混入左右耳
    float z1 = s_lfe_z1, z2 = s_lfe_z2;
    for (uint32_t n = 0; n < n_frames; n++) {
        float x = s_in_ch[AUDIO_CH_LFE][n];
        float y = LFE_LP_B0 * x + z1;
        z1 = LFE_LP_B1 * x - LFE_LP_A1 * y + z2;
        z2 = LFE_LP_B2 * x - LFE_LP_A2 * y;
        float sub = y * lfe_gain;
        s_mix_l[n] = sub;
        s_mix_r[n] = sub;
    }
    s_lfe_z1 = z1;
    s_lfe_z2 = z2;

    const bool bypass = atomic_load_explicit(&s_bypass, memory_order_relaxed);
    if (bypass) {
        // Bypass 模式：傳統 ITU-R BS.775 5.1 -> 2.0 平面降混
        const float k_downmix = 0.70710678f;
        for (uint32_t n = 0; n < n_frames; n++) {
            s_mix_l[n] += s_in_ch[AUDIO_CH_FL][n] +
                          k_downmix * s_in_ch[AUDIO_CH_FC][n] +
                          k_downmix * s_in_ch[AUDIO_CH_SL][n];
            s_mix_r[n] += s_in_ch[AUDIO_CH_FR][n] +
                          k_downmix * s_in_ch[AUDIO_CH_FC][n] +
                          k_downmix * s_in_ch[AUDIO_CH_SR][n];
        }
    } else {
        // 3. 執行 10 組 128-tap esp-dsp 硬體加速 FIR 卷積
        for (uint32_t c = 0; c < HRTF_DIR_CHANNELS; c++) {
            const float *ch_in = s_in_ch[s_dir_ch_map[c]];

            dsps_fir_f32(&s_fir_l[c], ch_in, s_tmp_conv, (int)n_frames);
            dsps_add_f32(s_mix_l, s_tmp_conv, s_mix_l, (int)n_frames, 1, 1, 1);

            dsps_fir_f32(&s_fir_r[c], ch_in, s_tmp_conv, (int)n_frames);
            dsps_add_f32(s_mix_r, s_tmp_conv, s_mix_r, (int)n_frames, 1, 1, 1);
        }

        // 4. KEMAR-DF+ 低頻繞射能量補償 (<190 Hz IIR 低頻擱架，還原測量喇叭滾降的渾厚低頻)
        if (target_prof == (int)HRTF_PROFILE_KEMAR_DF_PLUS) {
            float bl = s_bass_lp_l, br = s_bass_lp_r;
            for (uint32_t n = 0; n < n_frames; n++) {
                bl += BASS_COMP_ALPHA * (s_mix_l[n] - bl);
                br += BASS_COMP_ALPHA * (s_mix_r[n] - br);
                s_mix_l[n] += BASS_COMP_BOOST * bl;
                s_mix_r[n] += BASS_COMP_BOOST * br;
            }
            s_bass_lp_l = bl;
            s_bass_lp_r = br;
        }

        // 5. 雙耳去相關早期房間反射 (消除頭內效應，將音場自然推到頭外前方)
        int room_idx = atomic_load_explicit(&s_room, memory_order_relaxed);
        float wet = (room_idx >= 0 && room_idx < (int)HRTF_ROOM_MAX) ? s_room_wet_gain[room_idx] : 0.0f;
        uint32_t wr = s_er_wr;
        float dl = s_er_damp_l, dr = s_er_damp_r;

        for (uint32_t n = 0; n < n_frames; n++) {
            float in_l = s_mix_l[n];
            float in_r = s_mix_r[n];
            s_er_buf_l[wr] = in_l;
            s_er_buf_r[wr] = in_r;

            if (wet > 0.0f) {
                // 非對稱質數延遲抽頭 (7.3ms ~ 22.1ms) + 左右交叉牆面反射
                float er_l = 0.42f * s_er_buf_l[(wr - 323U) & ER_BUF_MASK]
                           + 0.34f * s_er_buf_r[(wr - 397U) & ER_BUF_MASK]
                           - 0.25f * s_er_buf_l[(wr - 673U) & ER_BUF_MASK]
                           + 0.19f * s_er_buf_r[(wr - 947U) & ER_BUF_MASK];

                float er_r = 0.42f * s_er_buf_r[(wr - 347U) & ER_BUF_MASK]
                           + 0.34f * s_er_buf_l[(wr - 419U) & ER_BUF_MASK]
                           - 0.25f * s_er_buf_r[(wr - 701U) & ER_BUF_MASK]
                           + 0.19f * s_er_buf_l[(wr - 977U) & ER_BUF_MASK];

                // 4.2 kHz 牆面吸音一階阻尼低通，讓反射音溫暖自然不刮耳
                dl += 0.45f * (er_l - dl);
                dr += 0.45f * (er_r - dr);

                s_mix_l[n] = in_l + wet * dl;
                s_mix_r[n] = in_r + wet * dr;
            }
            wr = (wr + 1U) & ER_BUF_MASK;
        }
        s_er_wr = wr;
        s_er_damp_l = dl;
        s_er_damp_r = dr;

        // 6. Mid/Side 音場寬度與 Crossfeed 微調
        float width = atomic_load_explicit(&s_stereo_width, memory_order_relaxed);
        if (fabsf(width - 1.0f) > 0.01f) {
            // 寬度大於 1 時微幅補償總增益，防止極端側向訊號過載
            float norm = (width > 1.0f) ? (1.0f / (0.65f + 0.35f * width)) : 1.0f;
            for (uint32_t n = 0; n < n_frames; n++) {
                float mid  = 0.5f * (s_mix_l[n] + s_mix_r[n]);
                float side = 0.5f * (s_mix_l[n] - s_mix_r[n]) * width;
                s_mix_l[n] = (mid + side) * norm;
                s_mix_r[n] = (mid - side) * norm;
            }
        }
    }

    // 7. 高頻音色傾斜 (Tone Tilt @ ~3.8 kHz：Warm -3dB / Airy +3dB)
    int tone = atomic_load_explicit(&s_tone, memory_order_relaxed);
    if (tone != (int)HRTF_TONE_NEUTRAL) {
        const float hf_gain = (tone == (int)HRTF_TONE_WARM) ? -0.30f : 0.41f;
        float tl = s_tone_lp_l, tr = s_tone_lp_r;
        for (uint32_t n = 0; n < n_frames; n++) {
            tl += TONE_TILT_ALPHA * (s_mix_l[n] - tl);
            tr += TONE_TILT_ALPHA * (s_mix_r[n] - tr);
            float hf_l = s_mix_l[n] - tl;
            float hf_r = s_mix_r[n] - tr;
            s_mix_l[n] += hf_gain * hf_l;
            s_mix_r[n] += hf_gain * hf_r;
        }
        s_tone_lp_l = tl;
        s_tone_lp_r = tr;
    }

    // 8. 防溢位軟限幅並打包輸出至 2 聲道 PCM16
    for (uint32_t n = 0; n < n_frames; n++) {
        out_stereo[2 * n]     = float_to_pcm16_sat(s_mix_l[n]);
        out_stereo[2 * n + 1] = float_to_pcm16_sat(s_mix_r[n]);
    }
}
