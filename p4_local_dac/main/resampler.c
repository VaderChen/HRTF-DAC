#include "resampler.h"
#include "dsp_port.h"

#include <math.h>

#define RS_ALPHA        0.02f       // 水位低通
#define RS_KP           2.0e-3f     // 水位偏差 100% -> 2000 ppm
#define RS_KI           6.0e-6f
#define RS_MAX_CORR     0.005f      // ±5000 ppm

static float (*s_tab)[RS_TAPS];     // [RS_PHASES + 1][RS_TAPS]

// 單精度即可 (FPU 硬體運算)；雙精度在 P4 為軟體模擬，建表會多花 1.7 秒開機時間
static float bessel_i0(float x)
{
    float s = 1.0f, t = 1.0f;
    for (int k = 1; k < 32; k++) {
        const float h = x / (2.0f * (float)k);
        t *= h * h;
        s += t;
    }
    return s;
}

void rs_init(void)
{
    if (!s_tab) {
        s_tab = dsp_alloc_big(sizeof(float) * (RS_PHASES + 1U) * RS_TAPS);
    }
    const float beta = 10.0f, half = (float)RS_TAPS * 0.5f, norm = 1.0f / bessel_i0(beta);
    for (uint32_t p = 0; p <= RS_PHASES; p++) {
        const float frac = (float)p / (float)RS_PHASES;
        const float sp = sinf((float)M_PI * frac);          // sin(pi (n - frac)) = -+ sin(pi frac)
        float sum = 0.0f;
        for (uint32_t k = 0; k < RS_TAPS; k++) {
            const int   n = (int)k - (int)(RS_TAPS / 2U - 1U);
            const float t = (float)n - frac, x = t / half;
            const float win = (fabsf(x) < 1.0f) ? bessel_i0(beta * sqrtf(1.0f - x * x)) * norm : 0.0f;
            const float sinc = (fabsf(t) < 1.0e-6f) ? 1.0f : ((n & 1) ? sp : -sp) / ((float)M_PI * t);
            s_tab[p][k] = sinc * win;
            sum += s_tab[p][k];
        }
        for (uint32_t k = 0; k < RS_TAPS; k++) {
            s_tab[p][k] /= sum;
        }
    }
}

void rs_reset(resampler_t *rs, float target_frames)
{
    memset(rs, 0, sizeof(*rs));
    rs->target = target_frames;
    rs->lvl_f  = target_frames;
}

void rs_update(resampler_t *rs, uint32_t ring_level)
{
    rs->lvl_f += RS_ALPHA * ((float)ring_level - rs->lvl_f);
    const float e = (rs->lvl_f - rs->target) / rs->target;
    float i = rs->integ + RS_KI * e;
    i = fminf(fmaxf(i, -RS_MAX_CORR), RS_MAX_CORR);
    rs->integ = i;
    rs->corr = fminf(fmaxf(RS_KP * e + i, -RS_MAX_CORR), RS_MAX_CORR);
}

DSP_HOT uint32_t rs_process(resampler_t *rs, const float *l, const float *r, float *out_stereo)
{
    static float buf[RS_TAPS + DSP_BLOCK_FRAMES][2];
    memcpy(buf, rs->hist, sizeof(rs->hist));
    for (uint32_t i = 0; i < DSP_BLOCK_FRAMES; i++) {
        buf[RS_TAPS + i][0] = l[i];
        buf[RS_TAPS + i][1] = r[i];
    }

    const double step = 1.0 + (double)rs->corr;
    double pos = rs->pos;
    uint32_t n = 0;
    while (pos < (double)DSP_BLOCK_FRAMES && n < RS_MAX_OUT_FRAMES) {
        const uint32_t idx = (uint32_t)pos;
        const float ph = (float)(pos - (double)idx) * (float)RS_PHASES;
        const uint32_t p = (uint32_t)ph;
        const float t = ph - (float)p;
        const float *restrict c0 = s_tab[p], *restrict c1 = s_tab[p + 1U];
        const float (*restrict x)[2] = (const float (*)[2])&buf[idx + 1U];
        float a = 0.0f, b = 0.0f;
        for (uint32_t k = 0; k < RS_TAPS; k++) {
            const float c = c0[k] + t * (c1[k] - c0[k]);
            a += c * x[k][0];
            b += c * x[k][1];
        }
        out_stereo[2U * n]      = a;
        out_stereo[2U * n + 1U] = b;
        n++;
        pos += step;
    }
    memcpy(rs->hist, &buf[DSP_BLOCK_FRAMES], sizeof(rs->hist));
    rs->pos = pos - (double)DSP_BLOCK_FRAMES;
    return n;
}
