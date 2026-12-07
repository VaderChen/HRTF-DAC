#pragma once

#include <stdint.h>
#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

// 每 64 幀輸入在最極端 -0.5% 補償 (step = 0.995) 時最多產生 ceil(64 / 0.995) + 1 = 66 幀輸出
#define DRIFT_MAX_OUT_FRAMES    (DSP_BLOCK_FRAMES + 4U)

// 重取樣插值精度模式 (支援執行期零爆音無縫切換)
typedef enum {
    DRIFT_INTERP_HERMITE_4PT  = 0, // 經典模式：4 點 3 階 Cubic Hermite (Catmull-Rom)
    DRIFT_INTERP_LAGRANGE_6PT = 1, // Ultra-HD 模式：6 點 5 階 Lagrange 多項式插值 (>96 dB 音頻訊噪比)
} drift_interp_mode_t;

typedef struct {
    // 跨區塊連續歷史樣本視窗 (前一個區塊的最後 5 幀，同時相容 4 點 Hermite 與 6 點 Lagrange)
    float  hist[5][AUDIO_OUT_CHANNELS];
    double pos;        // 連續小數讀指標 (基準區間 [2.0, 2.0 + step))

    // PI 控制器狀態
    float  target;     // 目標環形緩衝水位 (512 幀)
    float  lvl_f;      // 一階低通濾波後的水位
    float  integ;      // 積分項 (限幅 ±0.005)
    float  corr;       // 目前補償量 (step = 1 + corr，限幅 ±0.005 = ±5000 ppm)

    drift_interp_mode_t interp_mode;
} drift_comp_t;

// 初始化或重置重取樣器與 PI 狀態 (開始播放、underrun 重新預填、取樣率切換時呼叫)
void drift_comp_reset(drift_comp_t *dc, float target_frames);

// 執行期切換插值精度模式 (保留既有相位與歷史樣本，零爆音)
void drift_comp_set_interp_mode(drift_comp_t *dc, drift_interp_mode_t mode);

// 根據當前環形緩衝水位更新 PI 並將 n_in 幀立體聲重取樣至 out_stereo
// out_stereo 容量至少須為 DRIFT_MAX_OUT_FRAMES * 2 個 int16_t
// 回傳實際產生的輸出立體聲幀數 (約 n_in / (1 + corr))
uint32_t drift_comp_process(drift_comp_t *dc,
                            const int16_t *in_stereo,
                            uint32_t n_in,
                            uint32_t ring_level,
                            int16_t *out_stereo,
                            uint32_t max_out_frames);

#ifdef __cplusplus
}
#endif
