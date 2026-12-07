#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "app_config.h"
#include "ring_buffer.h"

#ifdef __cplusplus
extern "C" {
#endif

// 可即時切換的五組 HRTF 演算法模型 (兼顧最新 512-tap 母帶高解析度模型與既有經典模型)
typedef enum {
    HRTF_PROFILE_KEMAR_ULTRA_STD = 0, // Ultra 預設推薦：MIT 512-tap 母帶 710 方向全球面擴散場均衡 (DB-061 標準耳廓)
    HRTF_PROFILE_KEMAR_ULTRA_LRG = 1, // MIT 512-tap 母帶全球面擴散場均衡 (DB-065 大耳廓人體工學模型，強化前後縱深)
    HRTF_PROFILE_SPHERICAL_HIFI  = 2, // Brown-Duda 物理球面繞射 + 多重耳廓凹口 + 軀幹反射模型 (音樂/人聲滑順無波紋)
    HRTF_PROFILE_KEMAR_DF_PLUS   = 3, // 保留經典：MIT diffuse.zip 128-tap 擴散場均衡 + 低頻球面繞射補償
    HRTF_PROFILE_KEMAR_DF_RAW    = 4, // 保留經典：MIT diffuse.zip 128-tap 原始無響室係數 (監聽/對照)
    HRTF_PROFILE_MAX             = 5
} hrtf_profile_t;

// DSP 算力與空間音質等級 (支援執行期零爆音切換，同時保留既有 ~62% 經典輕量管線)
typedef enum {
    HRTF_TIER_ULTRA   = 0, // 預設推薦 (>90% Core 1 算力)：動態鎖定 91.5%~95.0% (192..224-tap FIR + 8-tap ER + 4x4 FDN + LR4 + 6點 Lagrange)
    HRTF_TIER_EXTREME = 1, // 極限固定滿載 (208..224-tap FIR + 8-tap ER + 4x4 FDN + LR4 + 6點 Lagrange，附 >97% 過載保護)
    HRTF_TIER_CLASSIC = 2, // 保留既有經典管線 (~62% Core 1 算力：128-tap FIR + 4-tap ER + 2階 LFE + 4點 Hermite)
    HRTF_TIER_MAX     = 3
} hrtf_compute_tier_t;

// 早期房間反射 + 4x4 Householder FDN 頭外空間化強度 (消除頭內效應)
typedef enum {
    HRTF_ROOM_OFF    = 0, // 無響室純直達音
    HRTF_ROOM_STUDIO = 1, // 近場母帶監聽室 (RT60 ~0.24s, -16.5 dB，預設推薦：自然推開頭內音場且人聲凝聚清晰)
    HRTF_ROOM_CINEMA = 2, // 家庭劇院 (RT60 ~0.48s, -12.8 dB，豐富側牆反射與環繞包圍空氣感)
    HRTF_ROOM_HALL   = 3, // 寬闊音樂廳 (RT60 ~0.85s, -10.5 dB，開闊漫射殘響尾音)
    HRTF_ROOM_MAX    = 4
} hrtf_room_t;

// 高頻音色傾斜 (Tone Tilt @ ~3.8 kHz)
typedef enum {
    HRTF_TONE_NEUTRAL = 0, // 0 dB 原音 (預設)
    HRTF_TONE_WARM    = 1, // -3 dB 柔化高頻刺激感 (適合偏亮耳機)
    HRTF_TONE_AIRY    = 2, // +3 dB 補償空氣感與細節 (適合 PDM RC 低通輸出或暗聲喇叭)
    HRTF_TONE_MAX     = 3
} hrtf_tone_t;

// 目前完整 HRTF 調校參數快照 (供 CDC 'x' 指令與 UI 查詢)
typedef struct {
    hrtf_profile_t      profile;
    hrtf_compute_tier_t tier;
    uint32_t            active_taps;   // 目前實際運行中的 FIR 階數 (128 .. 224, 4 的倍數)
    bool                bypass;
    hrtf_room_t         room;
    float               stereo_width;  // 0.75 (Narrow/Crossfeed) ~ 1.50 (Ultra Wide), 預設 1.00
    float               center_gain;   // 中置人聲 FC 線性增益, 預設 1.00 (0 dB)
    float               surround_gain; // 後環繞 SL/SR 線性增益, 預設 1.00 (0 dB)
    float               lfe_gain;      // 重低音 SW/LFE 線性增益, 預設 0.7079 (-3 dB)
    hrtf_tone_t         tone;
} hrtf_params_t;

// 初始化 10 組高解析度 esp-dsp FIR 濾波器與 4x4 Householder FDN 空間化引擎
esp_err_t hrtf_engine_init(void);

// 一鍵還原所有 HRTF 演算法與調音參數至預設最佳值 (Ultra >90% 模式 + KEMAR Ultra-HD Std)
void hrtf_engine_reset_defaults(void);

// 取得目前所有 HRTF 參數快照與名稱輔助函式
void hrtf_engine_get_params(hrtf_params_t *out_params);
const char *hrtf_profile_name(hrtf_profile_t p);
const char *hrtf_profile_short_tag(hrtf_profile_t p); // 4 字元短標籤供 OLED 頂部狀態列顯示
const char *hrtf_tier_name(hrtf_compute_tier_t tier);
const char *hrtf_room_name(hrtf_room_t r);
const char *hrtf_tone_name(hrtf_tone_t t);

// 更新 UAC2 主機端傳來的主音量 (0 ~ 100) 與靜音狀態
void hrtf_engine_set_volume(uint32_t volume_percent);
void hrtf_engine_set_mute(bool mute);

// HRTF 演算法、算力等級與各項即時調音參數設定 API (皆為執行緒安全，Core 0 設定、Core 1 無爆音套用)
void hrtf_engine_set_profile(hrtf_profile_t profile);
hrtf_profile_t hrtf_engine_get_profile(void);

void hrtf_engine_set_tier(hrtf_compute_tier_t tier);
hrtf_compute_tier_t hrtf_engine_get_tier(void);
uint32_t hrtf_engine_get_active_taps(void);

// 由 Core 1 DSP 任務定期回報實測負載百分比，動態將 Ultra 模式鎖定於 91.5%~95.0% 並提供即時防過載保護
// 回傳 true 代表本次微調了 FIR 階數
bool hrtf_engine_govern_compute(float cpu_load_pct, uint32_t sample_rate_hz);

void hrtf_engine_set_bypass(bool bypass);
bool hrtf_engine_get_bypass(void);

void hrtf_engine_set_room(hrtf_room_t room);
hrtf_room_t hrtf_engine_get_room(void);

void hrtf_engine_set_width(float width);
float hrtf_engine_get_width(void);

void hrtf_engine_set_center_gain(float gain);
float hrtf_engine_get_center_gain(void);

void hrtf_engine_set_surround_gain(float gain);
float hrtf_engine_get_surround_gain(void);

void hrtf_engine_set_lfe_gain(float gain);
float hrtf_engine_get_lfe_gain(void);

void hrtf_engine_set_tone(hrtf_tone_t tone);
hrtf_tone_t hrtf_engine_get_tone(void);

// 讀取並重置 6 聲道輸入峰值電平 (線性值 0.0 ~ 1.0，順序：FL, FR, FC, LFE, SL, SR)
void hrtf_engine_get_and_reset_peaks(float out_peaks[AUDIO_IN_CHANNELS]);

// 將 n_frames 筆 5.1 交錯音訊幀即時卷積混音為 2 聲道立體聲 (L, R 交錯 int16_t)
void hrtf_engine_process_block(const audio_frame_51_t *in_51,
                               int16_t *out_stereo,
                               uint32_t n_frames);

#ifdef __cplusplus
}
#endif
