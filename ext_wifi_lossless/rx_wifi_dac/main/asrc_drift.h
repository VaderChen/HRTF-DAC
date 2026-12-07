#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "jitter_buffer.h"

#ifdef __cplusplus
extern "C" {
#endif

// =============================================================================
// 軟體非同步取樣率微調器 (ASRC + PI 時脈漂移補償)
// -----------------------------------------------------------------------------
// 解決 PC USB 44.1kHz 與 RX 端 ESP32 本地晶振之間的長期時脈漂移 (典型 ±20~80 ppm)，
// 讓 Jitter Buffer 水位長期鎖定在 JB_TARGET_FILL_FRAMES，徹底消除溢位/欠載爆音。
// =============================================================================
typedef struct {
    stereo_frame_t prev;        // 上一個輸入取樣點 (用於分數內插)
    stereo_frame_t curr;        // 目前輸入取樣點
    bool           primed;      // 是否已載入初始兩點
    double         frac_pos;    // 分數相位 [0.0, 1.0)
    double         ratio;       // 目前消費速率比 (1.0 = 完全同步，±0.002 = ±2000 ppm)
    double         pi_integrator;
} asrc_drift_t;

void asrc_drift_init(asrc_drift_t *asrc);

// 從 Jitter Buffer 讀取並產生 out_frames 筆立體聲輸出至 out_pcm (交錯 int16_t)
// 回傳 true 代表正常輸出，false 代表資料欠載 (已自動填靜音)
bool asrc_drift_process(asrc_drift_t *asrc,
                        jitter_buffer_t *jb,
                        int16_t *out_pcm,
                        uint32_t out_frames);

// 取得目前估計的時脈補償量 (單位: ppm，供診斷監控)
float asrc_drift_get_ppm(const asrc_drift_t *asrc);

#ifdef __cplusplus
}
#endif
