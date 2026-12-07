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

// 五組 HRTF 演算法模型的左右耳 224-tap 時間反轉係數查表
static float *const s_profile_coeffs_l[HRTF_PROFILE_MAX][HRTF_DIR_CHANNELS] = {
    [HRTF_PROFILE_KEMAR_ULTRA_STD] = { hrir_p0_fl_l, hrir_p0_fr_l, hrir_p0_fc_l, hrir_p0_sl_l, hrir_p0_sr_l },
    [HRTF_PROFILE_KEMAR_ULTRA_LRG] = { hrir_p1_fl_l, hrir_p1_fr_l, hrir_p1_fc_l, hrir_p1_sl_l, hrir_p1_sr_l },
    [HRTF_PROFILE_SPHERICAL_HIFI]  = { hrir_p2_fl_l, hrir_p2_fr_l, hrir_p2_fc_l, hrir_p2_sl_l, hrir_p2_sr_l },
    [HRTF_PROFILE_KEMAR_DF_PLUS]   = { hrir_p3_fl_l, hrir_p3_fr_l, hrir_p3_fc_l, hrir_p3_sl_l, hrir_p3_sr_l },
    [HRTF_PROFILE_KEMAR_DF_RAW]    = { hrir_p4_fl_l, hrir_p4_fr_l, hrir_p4_fc_l, hrir_p4_sl_l, hrir_p4_sr_l },
};

static float *const s_profile_coeffs_r[HRTF_PROFILE_MAX][HRTF_DIR_CHANNELS] = {
    [HRTF_PROFILE_KEMAR_ULTRA_STD] = { hrir_p0_fl_r, hrir_p0_fr_r, hrir_p0_fc_r, hrir_p0_sl_r, hrir_p0_sr_r },
    [HRTF_PROFILE_KEMAR_ULTRA_LRG] = { hrir_p1_fl_r, hrir_p1_fr_r, hrir_p1_fc_r, hrir_p1_sl_r, hrir_p1_sr_r },
    [HRTF_PROFILE_SPHERICAL_HIFI]  = { hrir_p2_fl_r, hrir_p2_fr_r, hrir_p2_fc_r, hrir_p2_sl_r, hrir_p2_sr_r },
    [HRTF_PROFILE_KEMAR_DF_PLUS]   = { hrir_p3_fl_r, hrir_p3_fr_r, hrir_p3_fc_r, hrir_p3_sl_r, hrir_p3_sr_r },
    [HRTF_PROFILE_KEMAR_DF_RAW]    = { hrir_p4_fl_r, hrir_p4_fr_r, hrir_p4_fc_r, hrir_p4_sl_r, hrir_p4_sr_r },
};

// 10 組 FIR 濾波器控制結構與最大長度延遲線 (16-byte 對齊供 ESP32-S3 _aes3 SIMD 向量加速)
static fir_f32_t s_fir_l[HRTF_DIR_CHANNELS];
static fir_f32_t s_fir_r[HRTF_DIR_CHANNELS];
static float __attribute__((aligned(16))) s_delay_l[HRTF_DIR_CHANNELS][HRTF_FIR_MAX_TAPS + 4];
static float __attribute__((aligned(16))) s_delay_r[HRTF_DIR_CHANNELS][HRTF_FIR_MAX_TAPS + 4];

// 區塊運算暫存緩衝區
static float __attribute__((aligned(16))) s_in_ch[AUDIO_IN_CHANNELS][DSP_BLOCK_FRAMES];
static float __attribute__((aligned(16))) s_tmp_conv[DSP_BLOCK_FRAMES];
static float __attribute__((aligned(16))) s_mix_l[DSP_BLOCK_FRAMES];
static float __attribute__((aligned(16))) s_mix_r[DSP_BLOCK_FRAMES];

// =============================================================================
// 進階空間聲學與音質增強引擎狀態
// =============================================================================
// 1. SW / LFE 專用 120 Hz 四階 Linkwitz-Riley (LR4, 24 dB/oct) 分頻低通濾波器
//    由兩級二階 Butterworth (Fs = 44100 Hz, Fc = 120 Hz, Q = 0.7071) 串接而成；
//    Classic 模式使用單級 12 dB/oct，Ultra/Extreme 模式啟用完整兩級 LR4 24 dB/oct！
#define LFE_LP_B0   0.00007257f
#define LFE_LP_B1   0.00014514f
#define LFE_LP_B2   0.00007257f
#define LFE_LP_A1  -1.97581524f
#define LFE_LP_A2   0.97610552f
static float s_lfe_s1_z1 = 0.0f, s_lfe_s1_z2 = 0.0f;
static float s_lfe_s2_z1 = 0.0f, s_lfe_s2_z2 = 0.0f;

// 2. 實測 KEMAR 專用低頻球面繞射能量補償擱架 (補償無響室小喇叭低頻滾降，還原 <180 Hz 渾厚彈性)
//    - Ultra 224-tap 母帶 (Profile 0/1)：FIR 已精確還原至 ~120 Hz，以 145 Hz 低通擱架補齊超低頻至 0 dB
//    - Classic 128-tap (Profile 3)：維持既有 190 Hz 擱架參數
#define ULTRA_BASS_ALPHA    0.0204f // Fc ≈ 145 Hz @ 44.1 kHz
#define ULTRA_BASS_BOOST    1.10f   // 補齊 <100 Hz 能量至與 1 kHz 平齊 (±0.5 dB)
#define CLASSIC_BASS_ALPHA  0.0267f // Fc ≈ 190 Hz @ 44.1 kHz
#define CLASSIC_BASS_BOOST  0.78f
static float s_bass_lp_l = 0.0f, s_bass_lp_r = 0.0f;

// 3. 150 Hz 低頻相位錨定空間寬度分離器 (Bass-Anchored Mid/Side Width)
//    保持 <150 Hz 低頻永遠居中凝聚不發散，僅針對 >150 Hz 方向頻段擴展空間寬度或套用自然 Crossfeed
#define WIDTH_XOVER_ALPHA   0.0211f // Fc ≈ 150 Hz @ 44.1 kHz
static float s_width_lp_l = 0.0f, s_width_lp_r = 0.0f;

// 4. 高頻音色傾斜濾波器 (Tone Tilt @ ~3.8 kHz -> alpha = 0.418)
#define TONE_TILT_ALPHA     0.418f
static float s_tone_lp_l = 0.0f, s_tone_lp_r = 0.0f;

// 5. 雙耳去相關早期房間反射環 (2048 frames ≈ 46.4 ms，16 KB SRAM)
//    Classic 模式使用 4 抽頭，Ultra/Extreme 模式擴展為 8 抽頭雙側牆與地板非對稱反射
#define ER_BUF_FRAMES       2048U
#define ER_BUF_MASK         (ER_BUF_FRAMES - 1U)
static float s_er_buf_l[ER_BUF_FRAMES];
static float s_er_buf_r[ER_BUF_FRAMES];
static uint32_t s_er_wr = 0;
static float s_er_damp_l = 0.0f, s_er_damp_r = 0.0f;

// 6. 4x4 Householder 正交么正回饋延遲網路 (Unitary Feedback Delay Network, FDN) 漫射空間殘響
//    採用四條互質延遲線 (1277, 1627, 1907, 2339 samples ≈ 29.0, 36.9, 43.2, 53.0 ms，共 ~28 KB SRAM)
//    搭配 Householder 正交矩陣 H = I - 0.5 * 1*1^T 與牆面高頻阻尼吸收，營造真實劇院與音樂廳頭外空氣感
#define FDN_LEN_0           1277U
#define FDN_LEN_1           1627U
#define FDN_LEN_2           1907U
#define FDN_LEN_3           2339U
static float s_fdn_buf0[FDN_LEN_0];
static float s_fdn_buf1[FDN_LEN_1];
static float s_fdn_buf2[FDN_LEN_2];
static float s_fdn_buf3[FDN_LEN_3];
static uint32_t s_fdn_idx0 = 0, s_fdn_idx1 = 0, s_fdn_idx2 = 0, s_fdn_idx3 = 0;
static float s_fdn_lp0 = 0.0f, s_fdn_lp1 = 0.0f, s_fdn_lp2 = 0.0f, s_fdn_lp3 = 0.0f;
static float s_fdn_in_lp_l = 0.0f, s_fdn_in_lp_r = 0.0f; // 140 Hz 輸入高通 (去除低頻殘響混濁並阻絕直流累積)

typedef struct {
    float er_wet;     // 早期反射混音比例
    float fdn_wet;    // 晚期漫射 FDN 混音比例
    float fdn_fb;     // Householder FDN 回饋衰減係數 (嚴格 < 1.0 保證無條件穩定)
    float fdn_damp;   // 牆面高頻吸收一階低通係數
} room_preset_cfg_t;

static const room_preset_cfg_t s_room_cfg[HRTF_ROOM_MAX] = {
    [HRTF_ROOM_OFF]    = { .er_wet = 0.00f, .fdn_wet = 0.000f, .fdn_fb = 0.00f, .fdn_damp = 0.38f },
    [HRTF_ROOM_STUDIO] = { .er_wet = 0.15f, .fdn_wet = 0.065f, .fdn_fb = 0.68f, .fdn_damp = 0.38f }, // RT60 ~0.24s
    [HRTF_ROOM_CINEMA] = { .er_wet = 0.23f, .fdn_wet = 0.125f, .fdn_fb = 0.81f, .fdn_damp = 0.32f }, // RT60 ~0.48s
    [HRTF_ROOM_HALL]   = { .er_wet = 0.31f, .fdn_wet = 0.200f, .fdn_fb = 0.89f, .fdn_damp = 0.26f }, // RT60 ~0.85s
};

// Classic 模式保留原本單純早期反射比例
static const float s_classic_er_wet[HRTF_ROOM_MAX] = {
    [HRTF_ROOM_OFF]    = 0.00f,
    [HRTF_ROOM_STUDIO] = 0.16f,
    [HRTF_ROOM_CINEMA] = 0.25f,
    [HRTF_ROOM_HALL]   = 0.37f,
};

// 執行期控制參數 (Atomic 跨核心無鎖更新)
static _Atomic float    s_volume_gain   = 1.0f;
static _Atomic bool     s_muted         = false;
static _Atomic bool     s_bypass        = false;
static _Atomic int      s_profile       = (int)HRTF_PROFILE_KEMAR_ULTRA_STD;
static _Atomic int      s_applied_prof  = (int)HRTF_PROFILE_KEMAR_ULTRA_STD;
static _Atomic int      s_tier          = (int)HRTF_TIER_ULTRA;
static _Atomic uint32_t s_target_taps   = HRTF_FIR_ULTRA_TAPS;
static _Atomic uint32_t s_applied_taps  = HRTF_FIR_ULTRA_TAPS;
static _Atomic int      s_room          = (int)HRTF_ROOM_STUDIO;
static _Atomic float    s_stereo_width  = 1.00f;
static _Atomic float    s_center_gain   = 1.00f;
static _Atomic float    s_surround_gain = 1.00f;
static _Atomic float    s_lfe_gain      = HRTF_LFE_GAIN;
static _Atomic int      s_tone          = (int)HRTF_TONE_NEUTRAL;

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

static inline uint32_t sanitize_taps(uint32_t taps)
{
    if (taps < HRTF_FIR_CLASSIC_TAPS) taps = HRTF_FIR_CLASSIC_TAPS;
    if (taps > HRTF_FIR_MAX_TAPS)     taps = HRTF_FIR_MAX_TAPS;
    return taps & ~3U; // 必須為 4 的倍數以滿足 ESP32-S3 _aes3 16-byte 對齊與迴圈展開要求
}

// 零爆音無縫重組單一 FIR 延遲線長度與係數指標：
// 將環形延遲線內最新的樣本展開對齊至 new_delay[0 .. new_taps-1] 尾端並重設 pos = 0，確保正弦波相位連續不中斷
static void resize_single_fir_seamless(fir_f32_t *fir, float *delay_buf, float *full_rev_coeffs, uint32_t new_taps)
{
    float unrolled[HRTF_FIR_MAX_TAPS];
    const uint32_t old_taps = (uint32_t)fir->N;
    const uint32_t old_pos  = (old_taps > 0 && (uint32_t)fir->pos < old_taps) ? (uint32_t)fir->pos : 0U;

    if (old_taps > 0 && old_taps <= HRTF_FIR_MAX_TAPS) {
        // 依時間由最舊 (k=0) 至最新 (k=old_taps-1) 取出既有歷史樣本
        uint32_t first_chunk = old_taps - old_pos;
        memcpy(unrolled, &delay_buf[old_pos], first_chunk * sizeof(float));
        if (old_pos > 0) {
            memcpy(&unrolled[first_chunk], &delay_buf[0], old_pos * sizeof(float));
        }

        if (new_taps <= old_taps) {
            memcpy(delay_buf, &unrolled[old_taps - new_taps], new_taps * sizeof(float));
        } else {
            uint32_t pad = new_taps - old_taps;
            memset(delay_buf, 0, pad * sizeof(float));
            memcpy(&delay_buf[pad], unrolled, old_taps * sizeof(float));
        }
    } else {
        memset(delay_buf, 0, new_taps * sizeof(float));
    }

    // 清除尾端 +4 SIMD 安全邊界
    memset(&delay_buf[new_taps], 0, (HRTF_FIR_MAX_TAPS + 4U - new_taps) * sizeof(float));

    fir->coeffs = &full_rev_coeffs[HRTF_FIR_MAX_TAPS - new_taps];
    fir->delay  = delay_buf;
    fir->N      = (int)new_taps;
    fir->pos    = 0;
}

void hrtf_engine_reset_defaults(void)
{
    atomic_store_explicit(&s_bypass, false, memory_order_relaxed);
    atomic_store_explicit(&s_profile, (int)HRTF_PROFILE_KEMAR_ULTRA_STD, memory_order_relaxed);
    atomic_store_explicit(&s_tier, (int)HRTF_TIER_ULTRA, memory_order_relaxed);
    atomic_store_explicit(&s_target_taps, HRTF_FIR_ULTRA_TAPS, memory_order_relaxed);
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
    memset(s_fdn_buf0, 0, sizeof(s_fdn_buf0));
    memset(s_fdn_buf1, 0, sizeof(s_fdn_buf1));
    memset(s_fdn_buf2, 0, sizeof(s_fdn_buf2));
    memset(s_fdn_buf3, 0, sizeof(s_fdn_buf3));

    s_er_wr = 0;
    s_er_damp_l = s_er_damp_r = 0.0f;
    s_fdn_idx0 = s_fdn_idx1 = s_fdn_idx2 = s_fdn_idx3 = 0;
    s_fdn_lp0 = s_fdn_lp1 = s_fdn_lp2 = s_fdn_lp3 = 0.0f;
    s_fdn_in_lp_l = s_fdn_in_lp_r = 0.0f;

    s_lfe_s1_z1 = s_lfe_s1_z2 = 0.0f;
    s_lfe_s2_z1 = s_lfe_s2_z2 = 0.0f;
    s_bass_lp_l = s_bass_lp_r = 0.0f;
    s_width_lp_l = s_width_lp_r = 0.0f;
    s_tone_lp_l = s_tone_lp_r = 0.0f;

    for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
        atomic_store_explicit(&s_ch_peak[c], 0.0f, memory_order_relaxed);
    }

    int prof = atomic_load_explicit(&s_profile, memory_order_relaxed);
    if (prof < 0 || prof >= (int)HRTF_PROFILE_MAX) {
        prof = (int)HRTF_PROFILE_KEMAR_ULTRA_STD;
    }
    uint32_t init_taps = sanitize_taps(atomic_load_explicit(&s_target_taps, memory_order_relaxed));

    atomic_store_explicit(&s_applied_prof, prof, memory_order_relaxed);
    atomic_store_explicit(&s_applied_taps, init_taps, memory_order_relaxed);

    const uint32_t coeff_offset = HRTF_FIR_MAX_TAPS - init_taps;
    for (uint32_t i = 0; i < HRTF_DIR_CHANNELS; i++) {
        esp_err_t err = dsps_fir_init_f32(&s_fir_l[i],
                                          &s_profile_coeffs_l[prof][i][coeff_offset],
                                          s_delay_l[i],
                                          (int)init_taps);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Left FIR[%lu] init failed: %s", (unsigned long)i, esp_err_to_name(err));
            return err;
        }
        err = dsps_fir_init_f32(&s_fir_r[i],
                                &s_profile_coeffs_r[prof][i][coeff_offset],
                                s_delay_r[i],
                                (int)init_taps);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Right FIR[%lu] init failed: %s", (unsigned long)i, esp_err_to_name(err));
            return err;
        }
    }

    ESP_LOGI(TAG, "HRTF Engine initialized: 10 x %u-tap FIR (max %u) [%s] | Tier: %s",
             (unsigned)init_taps, (unsigned)HRTF_FIR_MAX_TAPS,
             hrtf_profile_name((hrtf_profile_t)prof),
             hrtf_tier_name(hrtf_engine_get_tier()));
    return ESP_OK;
}

const char *hrtf_profile_name(hrtf_profile_t p)
{
    switch (p) {
        case HRTF_PROFILE_KEMAR_ULTRA_STD: return "KEMAR Ultra-HD Std (512-Master True DF-EQ, DB-061 Pinna)";
        case HRTF_PROFILE_KEMAR_ULTRA_LRG: return "KEMAR Ultra-HD Large (512-Master True DF-EQ, DB-065 Pinna)";
        case HRTF_PROFILE_SPHERICAL_HIFI:  return "Spherical Hi-Fi Ultra (Brown-Duda + Pinna + Torso)";
        case HRTF_PROFILE_KEMAR_DF_PLUS:   return "KEMAR-DF+ Classic (128-tap MIT Diffuse + Bass Comp)";
        case HRTF_PROFILE_KEMAR_DF_RAW:    return "KEMAR-DF Raw Classic (128-tap MIT Anechoic)";
        default:                           return "Unknown";
    }
}

const char *hrtf_profile_short_tag(hrtf_profile_t p)
{
    switch (p) {
        case HRTF_PROFILE_KEMAR_ULTRA_STD: return "K-HD";
        case HRTF_PROFILE_KEMAR_ULTRA_LRG: return "KLRG";
        case HRTF_PROFILE_SPHERICAL_HIFI:  return "SPHR";
        case HRTF_PROFILE_KEMAR_DF_PLUS:   return "KDF+";
        case HRTF_PROFILE_KEMAR_DF_RAW:    return "KRAW";
        default:                           return "HRTF";
    }
}

const char *hrtf_tier_name(hrtf_compute_tier_t tier)
{
    switch (tier) {
        case HRTF_TIER_ULTRA:   return "Ultra-HD >90% (Adaptive 192~224t + 4x4 FDN + LR4 + 6pt-Lagrange)";
        case HRTF_TIER_EXTREME: return "Extreme Max (Fixed 224t + 4x4 FDN + LR4 + 6pt-Lagrange, Safety Guard)";
        case HRTF_TIER_CLASSIC: return "Classic Eco (~62% Load: 128t + 4-tap ER + 2nd-LPF + 4pt-Hermite)";
        default:                return "Unknown";
    }
}

const char *hrtf_room_name(hrtf_room_t r)
{
    switch (r) {
        case HRTF_ROOM_OFF:    return "Off (Anechoic)";
        case HRTF_ROOM_STUDIO: return "Studio (RT60 ~0.24s, -16.5 dB)";
        case HRTF_ROOM_CINEMA: return "Cinema (RT60 ~0.48s, -12.8 dB)";
        case HRTF_ROOM_HALL:   return "Hall (RT60 ~0.85s, -10.5 dB)";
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
    out_params->tier          = hrtf_engine_get_tier();
    out_params->active_taps   = hrtf_engine_get_active_taps();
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
    if (profile >= HRTF_PROFILE_MAX) profile = HRTF_PROFILE_KEMAR_ULTRA_STD;
    atomic_store_explicit(&s_profile, (int)profile, memory_order_relaxed);
}

hrtf_profile_t hrtf_engine_get_profile(void)
{
    return (hrtf_profile_t)atomic_load_explicit(&s_profile, memory_order_relaxed);
}

void hrtf_engine_set_tier(hrtf_compute_tier_t tier)
{
    if (tier >= HRTF_TIER_MAX) tier = HRTF_TIER_ULTRA;
    atomic_store_explicit(&s_tier, (int)tier, memory_order_relaxed);

    uint32_t init_taps = HRTF_FIR_ULTRA_TAPS;
    if (tier == HRTF_TIER_EXTREME) {
        init_taps = HRTF_FIR_MAX_TAPS;
    } else if (tier == HRTF_TIER_CLASSIC) {
        init_taps = HRTF_FIR_CLASSIC_TAPS;
    }
    atomic_store_explicit(&s_target_taps, init_taps, memory_order_relaxed);
}

hrtf_compute_tier_t hrtf_engine_get_tier(void)
{
    return (hrtf_compute_tier_t)atomic_load_explicit(&s_tier, memory_order_relaxed);
}

uint32_t hrtf_engine_get_active_taps(void)
{
    return atomic_load_explicit(&s_applied_taps, memory_order_relaxed);
}

bool hrtf_engine_govern_compute(float cpu_load_pct, uint32_t sample_rate_hz)
{
    // 靜音或 Bypass 期間不執行 FIR 卷積，不調整目標階數
    if (atomic_load_explicit(&s_muted, memory_order_relaxed) ||
        atomic_load_explicit(&s_bypass, memory_order_relaxed)) {
        return false;
    }

    hrtf_compute_tier_t tier = hrtf_engine_get_tier();
    if (tier == HRTF_TIER_CLASSIC) {
        return false;
    }

    uint32_t cur = sanitize_taps(atomic_load_explicit(&s_target_taps, memory_order_relaxed));
    uint32_t next = cur;

    if (tier == HRTF_TIER_EXTREME) {
        // Extreme 模式：維持最高 224 taps，僅在接近即時上限 (>96.8%) 時自動退階保護不斷音
        if (cpu_load_pct > 96.8f && cur > 144U) {
            next = (cur >= 156U) ? (cur - 12U) : 144U;
        } else if (sample_rate_hz <= 44100U && cpu_load_pct < 91.5f && cur < HRTF_FIR_MAX_TAPS) {
            next = cur + 4U;
        }
    } else {
        // Ultra >90% 預設模式：精確將 Core 1 算力鎖定在 [91.2%, 95.2%] 黃金滿載區間！
        const float hi_fast  = (sample_rate_hz > 44100U) ? 94.5f : 96.8f;
        const float hi_fine  = (sample_rate_hz > 44100U) ? 92.5f : 95.2f;
        const float lo_fine  = (sample_rate_hz > 44100U) ? 86.0f : 91.2f;

        if (cpu_load_pct > hi_fast && cur > 144U) {
            next = (cur >= 156U) ? (cur - 12U) : 144U;
        } else if (cpu_load_pct > hi_fine && cur > 144U) {
            next = cur - 4U;
        } else if (cpu_load_pct < lo_fine && cur < HRTF_FIR_MAX_TAPS) {
            next = cur + 4U;
        }
    }

    next = sanitize_taps(next);
    if (next != cur) {
        atomic_store_explicit(&s_target_taps, next, memory_order_relaxed);
        return true;
    }
    return false;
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

    const int target_prof = atomic_load_explicit(&s_profile, memory_order_relaxed);
    const int applied_prof = atomic_load_explicit(&s_applied_prof, memory_order_relaxed);
    const uint32_t target_taps = sanitize_taps(atomic_load_explicit(&s_target_taps, memory_order_relaxed));
    const uint32_t applied_taps = atomic_load_explicit(&s_applied_taps, memory_order_relaxed);
    const hrtf_compute_tier_t tier = (hrtf_compute_tier_t)atomic_load_explicit(&s_tier, memory_order_relaxed);
    const bool is_ultra_pipe = (tier != HRTF_TIER_CLASSIC);

    // 執行期無爆音熱切換 FIR 階數與 HRTF 模型係數
    if (target_taps != applied_taps) {
        for (uint32_t i = 0; i < HRTF_DIR_CHANNELS; i++) {
            resize_single_fir_seamless(&s_fir_l[i], s_delay_l[i], s_profile_coeffs_l[target_prof][i], target_taps);
            resize_single_fir_seamless(&s_fir_r[i], s_delay_r[i], s_profile_coeffs_r[target_prof][i], target_taps);
        }
        atomic_store_explicit(&s_applied_taps, target_taps, memory_order_relaxed);
        atomic_store_explicit(&s_applied_prof, target_prof, memory_order_relaxed);
    } else if (target_prof != applied_prof) {
        const uint32_t offset = HRTF_FIR_MAX_TAPS - target_taps;
        for (uint32_t i = 0; i < HRTF_DIR_CHANNELS; i++) {
            s_fir_l[i].coeffs = &s_profile_coeffs_l[target_prof][i][offset];
            s_fir_r[i].coeffs = &s_profile_coeffs_r[target_prof][i][offset];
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
        1.0f,       // LFE (下方經 LR4/Butterworth 120Hz 低通與 lfe_gain 處理)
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

    // 2. 初始化混音緩衝區：SW / LFE 重低音分頻濾波
    //    Ultra/Extreme 模式執行兩級串接四階 Linkwitz-Riley (24 dB/oct @ 120 Hz)；Classic 模式維持二階 (12 dB/oct)
    float s1_z1 = s_lfe_s1_z1, s1_z2 = s_lfe_s1_z2;
    float s2_z1 = s_lfe_s2_z1, s2_z2 = s_lfe_s2_z2;
    for (uint32_t n = 0; n < n_frames; n++) {
        float x = s_in_ch[AUDIO_CH_LFE][n];
        float y1 = LFE_LP_B0 * x + s1_z1;
        s1_z1 = LFE_LP_B1 * x - LFE_LP_A1 * y1 + s1_z2;
        s1_z2 = LFE_LP_B2 * x - LFE_LP_A2 * y1;

        float y_out = y1;
        if (is_ultra_pipe) {
            float y2 = LFE_LP_B0 * y1 + s2_z1;
            s2_z1 = LFE_LP_B1 * y1 - LFE_LP_A1 * y2 + s2_z2;
            s2_z2 = LFE_LP_B2 * y1 - LFE_LP_A2 * y2;
            y_out = y2;
        }
        float sub = y_out * lfe_gain;
        s_mix_l[n] = sub;
        s_mix_r[n] = sub;
    }
    s_lfe_s1_z1 = s1_z1; s_lfe_s1_z2 = s1_z2;
    s_lfe_s2_z1 = s2_z1; s_lfe_s2_z2 = s2_z2;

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
        // 3. 執行 10 組高解析度 esp-dsp _aes3 硬體加速 FIR 卷積
        for (uint32_t c = 0; c < HRTF_DIR_CHANNELS; c++) {
            const float *ch_in = s_in_ch[s_dir_ch_map[c]];

            dsps_fir_f32(&s_fir_l[c], ch_in, s_tmp_conv, (int)n_frames);
            dsps_add_f32(s_mix_l, s_tmp_conv, s_mix_l, (int)n_frames, 1, 1, 1);

            dsps_fir_f32(&s_fir_r[c], ch_in, s_tmp_conv, (int)n_frames);
            dsps_add_f32(s_mix_r, s_tmp_conv, s_mix_r, (int)n_frames, 1, 1, 1);
        }

        // 4. 實測 KEMAR 模型低頻球面繞射能量補償 (補齊無響室測量小喇叭低頻滾降)
        if (target_prof == (int)HRTF_PROFILE_KEMAR_ULTRA_STD ||
            target_prof == (int)HRTF_PROFILE_KEMAR_ULTRA_LRG ||
            target_prof == (int)HRTF_PROFILE_KEMAR_DF_PLUS) {
            const float alpha = (target_prof == (int)HRTF_PROFILE_KEMAR_DF_PLUS) ? CLASSIC_BASS_ALPHA : ULTRA_BASS_ALPHA;
            const float boost = (target_prof == (int)HRTF_PROFILE_KEMAR_DF_PLUS) ? CLASSIC_BASS_BOOST : ULTRA_BASS_BOOST;
            float bl = s_bass_lp_l, br = s_bass_lp_r;
            for (uint32_t n = 0; n < n_frames; n++) {
                bl += alpha * (s_mix_l[n] - bl);
                br += alpha * (s_mix_r[n] - br);
                s_mix_l[n] += boost * bl;
                s_mix_r[n] += boost * br;
            }
            s_bass_lp_l = bl;
            s_bass_lp_r = br;
        }

        // 5. 頭外空間化房間聲學引擎
        int room_idx = atomic_load_explicit(&s_room, memory_order_relaxed);
        if (room_idx < 0 || room_idx >= (int)HRTF_ROOM_MAX) room_idx = (int)HRTF_ROOM_OFF;

        uint32_t wr = s_er_wr;
        float dl = s_er_damp_l, dr = s_er_damp_r;

        if (is_ultra_pipe) {
            // Ultra / Extreme 模式：8 抽頭雙側牆非對稱早期反射 + 4x4 Householder 正交 FDN 漫射殘響
            // (即使切至 Off 亦持續更新溫熱延遲線，確保算力恆定且切換空間預設時零暫態爆音)
            const room_preset_cfg_t rcfg = s_room_cfg[room_idx];
            uint32_t i0 = s_fdn_idx0, i1 = s_fdn_idx1, i2 = s_fdn_idx2, i3 = s_fdn_idx3;
            float lp0 = s_fdn_lp0, lp1 = s_fdn_lp1, lp2 = s_fdn_lp2, lp3 = s_fdn_lp3;
            float in_lp_l = s_fdn_in_lp_l, in_lp_r = s_fdn_in_lp_r;
            const float anti_denorm = 1.0e-20f;

            for (uint32_t n = 0; n < n_frames; n++) {
                float in_l = s_mix_l[n];
                float in_r = s_mix_r[n];
                s_er_buf_l[wr] = in_l;
                s_er_buf_r[wr] = in_r;

                // 8 抽頭非對稱質數雙耳早期反射 (7.3 ms ~ 34.7 ms)
                float er_l = 0.36f * s_er_buf_l[(wr - 323U)  & ER_BUF_MASK]
                           + 0.29f * s_er_buf_r[(wr - 397U)  & ER_BUF_MASK]
                           - 0.22f * s_er_buf_l[(wr - 541U)  & ER_BUF_MASK]
                           + 0.19f * s_er_buf_l[(wr - 673U)  & ER_BUF_MASK]
                           - 0.16f * s_er_buf_r[(wr - 829U)  & ER_BUF_MASK]
                           + 0.14f * s_er_buf_r[(wr - 947U)  & ER_BUF_MASK]
                           - 0.11f * s_er_buf_l[(wr - 1217U) & ER_BUF_MASK]
                           + 0.09f * s_er_buf_r[(wr - 1483U) & ER_BUF_MASK];

                float er_r = 0.36f * s_er_buf_r[(wr - 347U)  & ER_BUF_MASK]
                           + 0.29f * s_er_buf_l[(wr - 419U)  & ER_BUF_MASK]
                           - 0.22f * s_er_buf_r[(wr - 569U)  & ER_BUF_MASK]
                           + 0.19f * s_er_buf_r[(wr - 701U)  & ER_BUF_MASK]
                           - 0.16f * s_er_buf_l[(wr - 857U)  & ER_BUF_MASK]
                           + 0.14f * s_er_buf_l[(wr - 977U)  & ER_BUF_MASK]
                           - 0.11f * s_er_buf_r[(wr - 1249U) & ER_BUF_MASK]
                           + 0.09f * s_er_buf_l[(wr - 1531U) & ER_BUF_MASK];

                dl += 0.45f * (er_l - dl);
                dr += 0.45f * (er_r - dr);

                // 140 Hz 輸入高通分離器：去除低頻殘響混濁並防止 FDN 迴路直流累積
                in_lp_l += 0.0198f * (in_l - in_lp_l);
                in_lp_r += 0.0198f * (in_r - in_lp_r);
                float hp_l = in_l - in_lp_l;
                float hp_r = in_r - in_lp_r;

                // 讀取四條互質 FDN 延遲線
                float d0 = s_fdn_buf0[i0];
                float d1 = s_fdn_buf1[i1];
                float d2 = s_fdn_buf2[i2];
                float d3 = s_fdn_buf3[i3];

                // 牆面空氣高頻吸收一階低通阻尼 (無源增益 <= 1.0)
                lp0 += rcfg.fdn_damp * (d0 - lp0) + anti_denorm;
                lp1 += rcfg.fdn_damp * (d1 - lp1) - anti_denorm;
                lp2 += rcfg.fdn_damp * (d2 - lp2) + anti_denorm;
                lp3 += rcfg.fdn_damp * (d3 - lp3) - anti_denorm;

                // 4x4 Householder 正交么正回饋矩陣：H * v = v - 0.5 * sum(v) * [1,1,1,1]^T
                // 注意：標準正交展開為 m_k = 0.5*(sum) - lp_k 或 lp_k - 0.5*(sum)，兩者特徵值絕對值皆恆為 1.0！
                float h_sum = 0.5f * (lp0 + lp1 + lp2 + lp3);
                float m0 = lp0 - h_sum;
                float m1 = lp1 - h_sum;
                float m2 = lp2 - h_sum;
                float m3 = lp3 - h_sum;

                // 注入去相關立體聲激勵並寫回互質延遲線
                s_fdn_buf0[i0] = hp_l + rcfg.fdn_fb * m0;
                s_fdn_buf1[i1] = hp_r + rcfg.fdn_fb * m1;
                s_fdn_buf2[i2] = (0.72f * hp_l - 0.38f * hp_r) + rcfg.fdn_fb * m2;
                s_fdn_buf3[i3] = (0.72f * hp_r - 0.38f * hp_l) + rcfg.fdn_fb * m3;

                if (++i0 >= FDN_LEN_0) i0 = 0;
                if (++i1 >= FDN_LEN_1) i1 = 0;
                if (++i2 >= FDN_LEN_2) i2 = 0;
                if (++i3 >= FDN_LEN_3) i3 = 0;

                // 正交雙耳漫射輸出組合 (低耳間相關度 IACC，營造自然環繞包圍空氣感)
                float fdn_l = 0.35f * (d0 - d2 + 0.70f * (d1 - d3));
                float fdn_r = 0.35f * (d1 + d3 - 0.70f * (d0 + d2));

                s_mix_l[n] = in_l + rcfg.er_wet * dl + rcfg.fdn_wet * fdn_l;
                s_mix_r[n] = in_r + rcfg.er_wet * dr + rcfg.fdn_wet * fdn_r;

                wr = (wr + 1U) & ER_BUF_MASK;
            }

            s_fdn_idx0 = i0; s_fdn_idx1 = i1; s_fdn_idx2 = i2; s_fdn_idx3 = i3;
            s_fdn_lp0 = lp0; s_fdn_lp1 = lp1; s_fdn_lp2 = lp2; s_fdn_lp3 = lp3;
            s_fdn_in_lp_l = in_lp_l; s_fdn_in_lp_r = in_lp_r;
        } else {
            // Classic 保留模式：輕量 4 抽頭雙耳早期反射
            const float wet = s_classic_er_wet[room_idx];
            for (uint32_t n = 0; n < n_frames; n++) {
                float in_l = s_mix_l[n];
                float in_r = s_mix_r[n];
                s_er_buf_l[wr] = in_l;
                s_er_buf_r[wr] = in_r;

                if (wet > 0.0f) {
                    float er_l = 0.42f * s_er_buf_l[(wr - 323U) & ER_BUF_MASK]
                               + 0.34f * s_er_buf_r[(wr - 397U) & ER_BUF_MASK]
                               - 0.25f * s_er_buf_l[(wr - 673U) & ER_BUF_MASK]
                               + 0.19f * s_er_buf_r[(wr - 947U) & ER_BUF_MASK];

                    float er_r = 0.42f * s_er_buf_r[(wr - 347U) & ER_BUF_MASK]
                               + 0.34f * s_er_buf_l[(wr - 419U) & ER_BUF_MASK]
                               - 0.25f * s_er_buf_r[(wr - 701U) & ER_BUF_MASK]
                               + 0.19f * s_er_buf_l[(wr - 977U) & ER_BUF_MASK];

                    dl += 0.45f * (er_l - dl);
                    dr += 0.45f * (er_r - dr);

                    s_mix_l[n] = in_l + wet * dl;
                    s_mix_r[n] = in_r + wet * dr;
                }
                wr = (wr + 1U) & ER_BUF_MASK;
            }
        }
        s_er_wr = wr;
        s_er_damp_l = dl;
        s_er_damp_r = dr;

        // 6. 音場寬度與 Crossfeed 處理
        const float width = atomic_load_explicit(&s_stereo_width, memory_order_relaxed);
        if (is_ultra_pipe) {
            // Ultra / Extreme 模式：150 Hz 低頻相位錨定空間寬度處理 (Bass-Anchored Mid/Side)
            // < 150 Hz 低頻維持 1.0x 原生凝聚相位，僅對 > 150 Hz 空間方向頻段調整寬度
            float wl = s_width_lp_l, wr_lp = s_width_lp_r;
            float norm = (width > 1.0f) ? (1.0f / (0.65f + 0.35f * width)) : 1.0f;
            for (uint32_t n = 0; n < n_frames; n++) {
                float l = s_mix_l[n];
                float r = s_mix_r[n];
                wl    += WIDTH_XOVER_ALPHA * (l - wl);
                wr_lp += WIDTH_XOVER_ALPHA * (r - wr_lp);
                float hi_l = l - wl;
                float hi_r = r - wr_lp;
                float mid  = 0.5f * (hi_l + hi_r);
                float side = 0.5f * (hi_l - hi_r) * width;
                s_mix_l[n] = wl    + (mid + side) * norm;
                s_mix_r[n] = wr_lp + (mid - side) * norm;
            }
            s_width_lp_l = wl;
            s_width_lp_r = wr_lp;
        } else if (fabsf(width - 1.0f) > 0.01f) {
            // Classic 保留模式：全頻段 Mid/Side 寬度微調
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
