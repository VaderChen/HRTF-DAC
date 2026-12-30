#pragma once

#include <stdbool.h>
#include <stdint.h>

// =============================================================================
// 幻像中央音色修正
//   左右聲道播放相同內容時 (人聲、對白)，左右喇叭到同一耳的時間差會互相抵消與疊加：約 2 kHz 凹陷、低頻增加。
//   這裡只對左右「共同」的成分做反向修正：由兩聲道的功率與相關程度估計共同成分 (最小平方誤差)，
//   只在一側的聲音不處理，因此不影響左右定位。
//   修正量 = 低頻擱架 (一階) + 峰值濾波器 (二階)，兩個頻帶各自判斷相關程度
// =============================================================================
typedef struct {
    float lo_hz, lo_db;             // 低頻擱架：轉折頻率、增益
    float hi_hz, hi_q, hi_db;       // 峰值濾波器：中心頻率、Q、增益
} center_eq_info_t;

void center_eq_reset(void);
// itd：雙耳時間差的縮放 (頭圍)，凹陷頻率與它成反比。增益皆為 0 dB 時停用
void center_eq_config(uint32_t fs, const center_eq_info_t *info, float itd);
// 直接修改左右聲道；on = false 時於一個區塊內淡出 (bypass)
void center_eq_process(float *l, float *r, bool on);
