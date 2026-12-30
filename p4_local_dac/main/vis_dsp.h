#pragma once

#include <stdbool.h>
#include <stdint.h>

// 視覺化用的訊號分析 (純 C，主機端可測試)。x 為交錯的左右聲道樣本，最舊的在前
#define VIS_FRAMES      4096U       // 頻譜窗長：48 kHz 為 85 ms，解析度 11.7 Hz
#define VIS_BANDS       27U         // 1/3 倍頻程，40 Hz ~ 16 kHz
#define VIS_FLOOR_DB    (-72.0f)

bool     vis_dsp_init(void);        // 配置旋轉因子表；失敗時頻譜固定為底值
// 各頻帶的左右合計能量；兩聲道皆為滿刻度正弦波時為 0 dB。x 有 VIS_FRAMES 個樣本，直接作為運算空間，內容會被覆寫
void     vis_spectrum(float (*x)[2], float fs, float db[VIS_BANDS]);
// 於 [from, to) 找出斜率最大的上升過零點，讓波形停在固定位置；找不到時回傳 from
uint32_t vis_trigger(const float (*x)[2], uint32_t from, uint32_t to);
float    vis_peak(const float (*x)[2], uint32_t n);
float    vis_correlation(const float (*x)[2], uint32_t n);      // -1 (反相) ~ +1 (單聲道)
