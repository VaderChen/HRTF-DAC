#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "app_config.h"
#include "ring_buffer.h"

#ifdef __cplusplus
extern "C" {
#endif

// 可即時切換的 HRTF 演算法模型
typedef enum {
    HRTF_PROFILE_KEMAR_DF_PLUS  = 0, // MIT KEMAR 擴散場均衡 + 低頻球面繞射補償 (預設推薦)
    HRTF_PROFILE_SPHERICAL_HIFI = 1, // Brown-Duda 物理球面繞射 + 耳廓凹口模型 (音樂/人聲滑順無波紋)
    HRTF_PROFILE_KEMAR_DF_RAW   = 2, // MIT KEMAR 擴散場均衡原始無響室係數 (監聽/對照)
    HRTF_PROFILE_MAX            = 3
} hrtf_profile_t;

// 早期房間反射／頭外空間化強度 (消除頭內效應)
typedef enum {
    HRTF_ROOM_OFF    = 0, // 無響室純直達音
    HRTF_ROOM_STUDIO = 1, // 近場監聽室 (-16 dB，預設推薦：自然推開頭內音場且不影響清晰度)
    HRTF_ROOM_CINEMA = 2, // 家庭劇院 (-12 dB，明顯空間包圍感)
    HRTF_ROOM_HALL   = 3, // 寬闊廳堂 (-8.5 dB)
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
    hrtf_profile_t profile;
    bool           bypass;
    hrtf_room_t    room;
    float          stereo_width;   // 0.75 (Narrow/Crossfeed) ~ 1.50 (Ultra Wide), 預設 1.00
    float          center_gain;    // 中置人聲 FC 線性增益, 預設 1.00 (0 dB)
    float          surround_gain;  // 後環繞 SL/SR 線性增益, 預設 1.00 (0 dB)
    float          lfe_gain;       // 重低音 SW/LFE 線性增益, 預設 0.7079 (-3 dB)
    hrtf_tone_t    tone;
} hrtf_params_t;

// 初始化 10 組 128-tap esp-dsp FIR 濾波器與空間化引擎
esp_err_t hrtf_engine_init(void);

// 一鍵還原所有 HRTF 演算法與調音參數至預設最佳值
void hrtf_engine_reset_defaults(void);

// 取得目前所有 HRTF 參數快照與名稱輔助函式
void hrtf_engine_get_params(hrtf_params_t *out_params);
const char *hrtf_profile_name(hrtf_profile_t p);
const char *hrtf_profile_short_tag(hrtf_profile_t p); // 4 字元短標籤供 OLED 頂部狀態列顯示
const char *hrtf_room_name(hrtf_room_t r);
const char *hrtf_tone_name(hrtf_tone_t t);

// 更新 UAC2 主機端傳來的主音量 (0 ~ 100) 與靜音狀態
void hrtf_engine_set_volume(uint32_t volume_percent);
void hrtf_engine_set_mute(bool mute);

// HRTF 演算法與各項即時調音參數設定 API (皆為執行緒安全，Core 0 設定、Core 1 無爆音套用)
void hrtf_engine_set_profile(hrtf_profile_t profile);
hrtf_profile_t hrtf_engine_get_profile(void);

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
