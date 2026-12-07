#include "drift_comp.h"

#include <string.h>
#include <math.h>

// PI 控制參數 (已透過 180 秒模擬驗證於 44170 / 44100 / 44030 / 44102 fps 穩定收斂)
#define DRIFT_ALPHA     0.02f
#define DRIFT_KP        2.0e-6f
#define DRIFT_KI        4.0e-9f
#define DRIFT_MAX_CORR  0.005f  // ±0.5% (±5000 ppm)

static inline float clampf(float v, float lo, float hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline int16_t float_to_i16_clamp(float v)
{
    if (v >= 32767.0f)  return 32767;
    if (v <= -32768.0f) return -32768;
    return (int16_t)lrintf(v);
}

void drift_comp_reset(drift_comp_t *dc, float target_frames)
{
    memset(dc->hist, 0, sizeof(dc->hist));
    dc->pos    = 1.0;
    dc->target = (target_frames > 1.0f) ? target_frames : 512.0f;
    dc->lvl_f  = dc->target;
    dc->integ  = 0.0f;
    dc->corr   = 0.0f;
}

uint32_t drift_comp_process(drift_comp_t *dc,
                            const int16_t *in_stereo,
                            uint32_t n_in,
                            uint32_t ring_level,
                            int16_t *out_stereo,
                            uint32_t max_out_frames)
{
    if (n_in == 0 || n_in > DSP_BLOCK_FRAMES) {
        return 0;
    }

    // 1. 每塊更新一次 PI 控制器
    dc->lvl_f += DRIFT_ALPHA * ((float)ring_level - dc->lvl_f);
    float e    = (dc->lvl_f - dc->target) / dc->target;
    dc->integ  = clampf(dc->integ + DRIFT_KI * e * 1000.0f, -DRIFT_MAX_CORR, DRIFT_MAX_CORR);
    dc->corr   = clampf(DRIFT_KP * e * 1000.0f + dc->integ, -DRIFT_MAX_CORR, DRIFT_MAX_CORR);

    const double step = 1.0 + (double)dc->corr;

    // 2. 組合連續視窗：buf[0..2] = 上塊最後 3 幀，buf[3..3+n_in-1] = 本塊輸入
    float buf[3 + DSP_BLOCK_FRAMES][AUDIO_OUT_CHANNELS];
    memcpy(buf, dc->hist, sizeof(dc->hist));
    for (uint32_t i = 0; i < n_in; i++) {
        buf[3U + i][0] = (float)in_stereo[2U * i];
        buf[3U + i][1] = (float)in_stereo[2U * i + 1U];
    }

    // 3. 4 點 cubic Hermite (Catmull-Rom) 重取樣
    //    pos < n_in + 1.0 保證 idx = (int)pos <= n_in，故 idx-1 >= 0 且 idx+2 <= n_in+2 (皆在界內)
    const double limit = (double)(n_in + 1U);
    double pos = dc->pos;
    uint32_t out_cnt = 0;

    while (pos < limit && out_cnt < max_out_frames) {
        int idx = (int)pos;
        float t = (float)(pos - (double)idx);

        // 左聲道 (0)
        float y0 = buf[idx - 1][0];
        float y1 = buf[idx    ][0];
        float y2 = buf[idx + 1][0];
        float y3 = buf[idx + 2][0];
        float c1 = 0.5f * (y2 - y0);
        float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        out_stereo[2U * out_cnt] = float_to_i16_clamp(((c3 * t + c2) * t + c1) * t + y1);

        // 右聲道 (1)
        y0 = buf[idx - 1][1];
        y1 = buf[idx    ][1];
        y2 = buf[idx + 1][1];
        y3 = buf[idx + 2][1];
        c1 = 0.5f * (y2 - y0);
        c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        out_stereo[2U * out_cnt + 1U] = float_to_i16_clamp(((c3 * t + c2) * t + c1) * t + y1);

        out_cnt++;
        pos += step;
    }

    // 4. 保存本塊最後 3 幀與剩餘小數相位，供下一塊無縫銜接
    dc->hist[0][0] = buf[n_in    ][0];
    dc->hist[0][1] = buf[n_in    ][1];
    dc->hist[1][0] = buf[n_in + 1][0];
    dc->hist[1][1] = buf[n_in + 1][1];
    dc->hist[2][0] = buf[n_in + 2][0];
    dc->hist[2][1] = buf[n_in + 2][1];
    dc->pos = pos - (double)n_in;

    return out_cnt;
}
