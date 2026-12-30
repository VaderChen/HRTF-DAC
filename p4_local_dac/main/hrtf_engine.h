#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "app_config.h"

// =============================================================================
// 5.1 / 7.1 / 7.1.4 -> 雙耳 HRTF 引擎 (ESP32-P4)
//   直達音：KEMAR 最小相位 HRIR + 可調頭圍的分數延遲 ITD
//   早期反射：每道反射以各自入射方向的實測 HRTF 濾波 (0-32 ms，頻域分割卷積)
//   天花板聲道：前段 10.7 ms (直達 + 最早的反射)，使用含耳廓線索的高處 HRTF
//   晚期殘響：16 線 FDN，雙耳相干度符合擴散場
//   LFE：LR4 120 Hz；輸出：前視峰值限幅，全程 32-bit float
// =============================================================================
#define HRTF_LFE_DEFAULT_DB 6.0f

typedef enum {
    HRTF_PROFILE_NATURAL = 0,   // 預設：標準耳廓，保留一半頻譜特徵、降低染色
    HRTF_PROFILE_MUSIC,         // 音色最平坦，適合音樂
    HRTF_PROFILE_MEASURED,      // 完全保留實測頻譜，前後定位線索最強
    HRTF_PROFILE_LARGE_EAR,     // KEMAR 大耳廓
    // S3 版的 224-tap 算法 (直達音濾波與 S3 韌體相同，房間與其餘處理用 P4 版)
    HRTF_PROFILE_S3_HD_STD,     // KEMAR Ultra-HD Std
    HRTF_PROFILE_S3_HD_LARGE,   // KEMAR Ultra-HD Large
    HRTF_PROFILE_S3_SPHERICAL,  // Spherical Hi-Fi Ultra
    // 耳罩式耳機專用：前方不加 KEMAR 耳廓細節，由聆聽者自己的耳廓提供，其他方向只加上與正前方的差別；
    // 前方喇叭 ±22 度並降低高度，另有自己的房間，並修正左右喇叭合成的中間聲音
    HRTF_PROFILE_OVER_EAR,
    HRTF_PROFILE_COUNT
} hrtf_profile_t;

typedef enum {
    HRTF_ROOM_OFF = 0,
    HRTF_ROOM_STUDIO,
    HRTF_ROOM_CINEMA,
    HRTF_ROOM_HALL,
    HRTF_ROOM_COUNT
} hrtf_room_t;

typedef enum {
    HRTF_LAYOUT_51 = 0,         // 環繞 110 度
    HRTF_LAYOUT_71,             // 側環繞 90 度 + 後環繞 135 度
    HRTF_LAYOUT_714,            // 7.1 + 天花板 4 聲道
    HRTF_LAYOUT_STEREO,         // 兩聲道直通，44.1 ~ 384 kHz：不經過本引擎，見 audio_task.c
    HRTF_LAYOUT_USB_COUNT,      // 以上為 USB 的格式
    HRTF_LAYOUT_AIRPLAY = HRTF_LAYOUT_USB_COUNT,    // 立體聲 (FL、FR)，聲音來源改為 AirPlay
    HRTF_LAYOUT_COUNT
} hrtf_layout_t;

typedef struct {
    uint8_t layout;             // hrtf_layout_t：同時決定聲音來源，以及 USB 對電腦宣告的聲道數
    uint8_t profile;            // hrtf_profile_t
    uint8_t room;               // hrtf_room_t
    bool    bypass;             // true = 只做 ITU 平面降混與音量，其餘演算全部停止 (聲道格式沿用 layout)
    float   ambience;           // 房間反射與殘響量 0.0 ~ 1.5 (1.0 = 物理模型原值)
    float   head_cm;            // 頭圍 52 ~ 63 cm，決定雙耳時間差
    float   width;              // 150 Hz 以上的左右寬度 0.5 ~ 1.5
    float   center_db, surround_db;             // -12 ~ +6 dB
    float   lfe_db;             // -12 ~ +10 dB (+10 = 電影院 LFE 標準；預設 +6 與 S3 版音量相同)
    float   bass_db, treble_db;                 // -6 ~ +6 dB
    float   volume_db;          // 本機音量 -60 ~ 0 dB (與電腦端音量相乘)
    // 以下為設定檔第 3 版新增。新欄位一律加在最後，control.c 才能讀取舊版設定
    float   height_db;          // 前方喇叭直達音在 7 kHz 的增益 -6 ~ +6 dB：愈低，前方聲音的位置愈低 (0 = 演算法原值)
} hrtf_params_t;

typedef struct {
    float    in_peak[AUDIO_IN_CHANNELS];        // 讀取後歸零
    float    out_peak[AUDIO_OUT_CHANNELS];
    float    limiter_db;                        // 期間最大限幅量 (<= 0)
    uint32_t active_taps;                       // 目前實際卷積長度；0 = 沒有執行 HRTF
} hrtf_meters_t;

bool hrtf_engine_init(const uint8_t *brir_blob, size_t len, uint32_t fs);

void hrtf_params_default(hrtf_params_t *p);
void hrtf_params_clamp(hrtf_params_t *p);
void hrtf_engine_set_params(const hrtf_params_t *p);    // 任意任務可呼叫
void hrtf_engine_get_params(hrtf_params_t *p);
void hrtf_engine_set_host_volume(float db, bool mute);  // UAC2 Feature Unit
void hrtf_engine_set_boost(float db);                   // 數位增益 0 ~ +6 dB，超過滿刻度的峰值由限幅器壓低；BYPASS 時不套用
float hrtf_engine_get_boost(void);
const char *hrtf_layout_name(uint32_t l);
uint32_t    hrtf_layout_channels(uint32_t l);           // 含 LFE 的輸入聲道數
const char *hrtf_profile_name(uint32_t p);
const char *hrtf_room_name(uint32_t r);
float hrtf_room_rt60(uint32_t profile, uint32_t room);      // 殘響時間 (秒)；Off 或資料尚未載入時為 0

// 由低優先權任務定期呼叫：參數或取樣率改變時重建 BRIR，由 DSP 任務無縫換組。
// 回傳 true 表示本次有進度，可再次呼叫
bool hrtf_engine_service(void);

// 以下僅由 DSP 任務呼叫
void hrtf_engine_set_rate(uint32_t fs);
void hrtf_engine_set_max_parts(uint32_t parts);         // 過載保護：限制卷積分割數 (4 的倍數)
void hrtf_engine_process(const int32_t in[][AUDIO_IN_CHANNELS], float *out_l, float *out_r);
void hrtf_engine_read_meters(hrtf_meters_t *m);         // 任意任務可呼叫
// 立體聲模式：取得音量 (電腦 x 本機)；更新電平表與波形，decim 為取樣率相對 44.1 / 48 kHz 的倍數 (n 須為其倍數)
float hrtf_engine_output_gain(void);
void hrtf_engine_note_stereo(const int32_t (*x)[2], uint32_t n, uint32_t decim, float gain);     // 輸入與輸出只差音量
void hrtf_engine_note_input(const int32_t (*x)[2], uint32_t n);                                   // 有調整音調時，輸入與輸出分開更新
void hrtf_engine_note_output(const float (*x)[2], uint32_t n, uint32_t decim, float gain, float limit);  // x：已乘上音量 gain 與限幅；limit 為限幅增益
void hrtf_engine_read_scope(float (*dst)[2], uint32_t n);        // 最近 n 個輸出樣本 (最舊的在前，已除去音量)，n <= 4096，供畫面使用
void hrtf_engine_read_input_hold(float pk[AUDIO_IN_CHANNELS]);  // 上次呼叫以來的輸入最大峰值 (檢查電腦送出哪些聲道)
