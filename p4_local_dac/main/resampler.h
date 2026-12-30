#pragma once

#include <stdbool.h>
#include <stdint.h>

// =============================================================================
// 時脈追蹤與分數重取樣 (多相 windowed-sinc，float)
//   USB 主機時脈與板上 I2S 時脈互不同步。以緩衝區水位算出兩者的差 (drift_t.corr)，再擇一處理：
//     電腦接受回授時：請電腦調整傳送速度，聲音不需重取樣
//     其他來源：以 ±0.5% 內的微調重取樣，讓水位維持定值
// =============================================================================
typedef struct {
    float target, lvl_f, lvl_f2, integ;
    float corr;                 // 本機應多消耗的比例 (0.0001 = 100 ppm)
} drift_t;

void drift_reset(drift_t *d, float target_frames);
void drift_update(drift_t *d, uint32_t ring_level);     // 固定時間間隔 (約 2.7 ms) 呼叫一次

#define RS_LONG_TAPS        48U     // 原始頻寬的訊號
#define RS_SHORT_TAPS       20U     // 已升頻兩倍的訊號：鏡像離通帶很遠，可以短很多
#define RS_PHASE_BITS       10U     // 相位之間線性內插的誤差約與相位數平方成反比：1024 個時低於 -115 dB
#define RS_PHASES           (1U << RS_PHASE_BITS)
#define RS_ONE              (1ULL << (32U + RS_PHASE_BITS))     // 位置：整數、10-bit 相位、32-bit 相位內小數

void     rs_init(void);
uint64_t rs_step(uint32_t fs_in, uint32_t fs_out, float corr);  // 每個輸出點前進的位置

// x 為 n_in 個新樣本，之前需接續 taps - 1 個舊樣本 (x[0] 是最舊的)。回傳輸出幀數，*pos 更新為下一次的起點
// 固定比例 (44.1 與 48 kHz 系列互換，147:160)，使用短濾波器。pos 由 0 開始，單位為 1/分母 個輸入樣本
#define RS_RATIO_MAX    160U
void     rs_ratio_config(uint32_t fs_in, uint32_t fs_out);
uint32_t rs_ratio_run(const float (*x)[2], uint32_t n_in, uint32_t *pos, float (*out)[2]);

uint32_t rs_run(bool short_kernel, const float (*x)[2], uint32_t n_in, uint64_t *pos, uint64_t step, float (*out)[2]);
