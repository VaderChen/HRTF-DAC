#pragma once

// =============================================================================
// 佔位測試用 128-tap HRIR 係數 (44.1 kHz)
// -----------------------------------------------------------------------------
// 本檔案內建一組「合成 ITD (耳間時間差) + ILD (耳間音量差) + 簡易耳廓反射」
// 測試用脈衝響應，讓您在尚未匯入 MIT KEMAR 資料庫前，即可於 Windows / macOS
// 播放 5.1 測試音檔並立即聽出 FL / FR / FC / SL / SR 的左右與前後定位差異。
//
// 實際部署時，請執行 tools/kemar_to_header.py 將 MIT KEMAR WAV 轉換並覆寫本檔案。
// 注意：所有係數陣列皆加上 16-byte 對齊，以符合 ESP32-S3 esp-dsp 向量指令需求。
// =============================================================================

#include "app_config.h"

// FL (-30 deg): 左耳較早且較大 (tap 8, +0.88)，右耳延遲 ~0.25ms 且衰減 (tap 19, +0.52)
static float __attribute__((aligned(16))) hrir_fl_l[HRTF_FIR_TAPS] = {
    [8] = 0.8800f, [10] = -0.1200f, [13] = 0.0600f
};
static float __attribute__((aligned(16))) hrir_fl_r[HRTF_FIR_TAPS] = {
    [19] = 0.5200f, [20] = 0.1400f, [22] = -0.0500f
};

// FR (+30 deg): 與 FL 左右鏡像對稱
static float __attribute__((aligned(16))) hrir_fr_l[HRTF_FIR_TAPS] = {
    [19] = 0.5200f, [20] = 0.1400f, [22] = -0.0500f
};
static float __attribute__((aligned(16))) hrir_fr_r[HRTF_FIR_TAPS] = {
    [8] = 0.8800f, [10] = -0.1200f, [13] = 0.0600f
};

// FC (0 deg, 正前方): 雙耳到達時間與音量完全一致 (tap 10, +0.76)
static float __attribute__((aligned(16))) hrir_fc_l[HRTF_FIR_TAPS] = {
    [10] = 0.7600f, [12] = -0.0800f, [15] = 0.0400f
};
static float __attribute__((aligned(16))) hrir_fc_r[HRTF_FIR_TAPS] = {
    [10] = 0.7600f, [12] = -0.0800f, [15] = 0.0400f
};

// SL (-110 deg, 左後方): 左耳較早 (tap 8) 並模擬後方耳廓高頻凹口，右耳延遲 ~0.59ms (tap 34)
static float __attribute__((aligned(16))) hrir_sl_l[HRTF_FIR_TAPS] = {
    [8] = 0.7800f, [9] = 0.1600f, [14] = -0.1800f, [18] = 0.0700f
};
static float __attribute__((aligned(16))) hrir_sl_r[HRTF_FIR_TAPS] = {
    [34] = 0.4200f, [35] = 0.1500f, [38] = -0.0900f
};

// SR (+110 deg, 右後方): 與 SL 左右鏡像對稱
static float __attribute__((aligned(16))) hrir_sr_l[HRTF_FIR_TAPS] = {
    [34] = 0.4200f, [35] = 0.1500f, [38] = -0.0900f
};
static float __attribute__((aligned(16))) hrir_sr_r[HRTF_FIR_TAPS] = {
    [8] = 0.7800f, [9] = 0.1600f, [14] = -0.1800f, [18] = 0.0700f
};
