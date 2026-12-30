#pragma once

#include <stdint.h>
#include "app_config.h"

// =============================================================================
// 時脈漂移補償：PI 水位控制 + 48-tap 多相 windowed-sinc 分數重取樣 (float)
//   USB 主機時脈與板上 I2S 時脈互不同步，以 ±0.5% 內的微調讓環形緩衝區水位維持定值
// =============================================================================
#define RS_TAPS             48U
#define RS_PHASES           256U
#define RS_MAX_OUT_FRAMES   (DSP_BLOCK_FRAMES + 4U)

typedef struct {
    float    buf[RS_TAPS + DSP_BLOCK_FRAMES][2];    // 前 RS_TAPS 個為上一塊的結尾
    uint64_t pos;               // 下一個輸出點相對於本塊視窗起點的位置：整數、8-bit 相位、32-bit 相位內小數
    float    target, lvl_f, integ, corr;
} resampler_t;

void     rs_init(void);
void     rs_reset(resampler_t *rs, float target_frames);
void     rs_update(resampler_t *rs, uint32_t ring_level);       // 每個區塊更新一次 PI
uint32_t rs_process(resampler_t *rs, const float *l, const float *r, float *out_stereo);
