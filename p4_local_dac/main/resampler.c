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

// 位置以定點表示：P4 沒有雙精度 FPU，double 會由軟體模擬
#define POS_ONE     (1ULL << 40)
_Static_assert(RS_PHASES == 256U && RS_TAPS % 4U == 0U, "fixed-point position and the unrolled loop assume this");

static DSP_HOT void interp1(const float *restrict c, const float (*restrict x)[2], float t, float *restrict out)
{
    float a = 0.0f, b = 0.0f;
    for (uint32_t k = 0; k < RS_TAPS; k++) {
        const float w = c[k] + t * (c[k + RS_TAPS] - c[k]);
        a += w * x[k][0];
        b += w * x[k][1];
    }
    out[0] = a;
    out[1] = b;
}

// 連續四個輸出落在同一相位區間 (漂移很小，絕大多數情況)：係數只讀一次，樣本留在暫存器輪替
static DSP_HOT void interp4(const float *restrict c, const float (*restrict x)[2], const float t[4], float *restrict out)
{
    const float t0 = t[0], t1 = t[1], t2 = t[2], t3 = t[3];
    float a0 = 0.0f, b0 = 0.0f, a1 = 0.0f, b1 = 0.0f, a2 = 0.0f, b2 = 0.0f, a3 = 0.0f, b3 = 0.0f;
    float l0 = x[0][0], r0 = x[0][1], l1 = x[1][0], r1 = x[1][1], l2 = x[2][0], r2 = x[2][1], l3, r3;
#define RS_TAP(K, LA, RA, LB, RB, LC, RC, LD, RD) do {                          \
        const float e = c[K], d = c[(K) + RS_TAPS] - e;                         \
        const float w0 = e + t0 * d, w1 = e + t1 * d, w2 = e + t2 * d, w3 = e + t3 * d; \
        LD = x[(K) + 3U][0];                                                    \
        RD = x[(K) + 3U][1];                                                    \
        a0 += w0 * LA; b0 += w0 * RA;                                           \
        a1 += w1 * LB; b1 += w1 * RB;                                           \
        a2 += w2 * LC; b2 += w2 * RC;                                           \
        a3 += w3 * LD; b3 += w3 * RD;                                           \
    } while (0)
    for (uint32_t k = 0; k < RS_TAPS; k += 4U) {
        RS_TAP(k,      l0, r0, l1, r1, l2, r2, l3, r3);
        RS_TAP(k + 1U, l1, r1, l2, r2, l3, r3, l0, r0);
        RS_TAP(k + 2U, l2, r2, l3, r3, l0, r0, l1, r1);
        RS_TAP(k + 3U, l3, r3, l0, r0, l1, r1, l2, r2);
    }
#undef RS_TAP
    out[0] = a0; out[1] = b0;
    out[2] = a1; out[3] = b1;
    out[4] = a2; out[5] = b2;
    out[6] = a3; out[7] = b3;
}

DSP_HOT uint32_t rs_process(resampler_t *rs, const float *l, const float *r, float *out_stereo)
{
    float (*buf)[2] = rs->buf;
    for (uint32_t i = 0; i < DSP_BLOCK_FRAMES; i++) {
        buf[RS_TAPS + i][0] = l[i];
        buf[RS_TAPS + i][1] = r[i];
    }

    const uint64_t end = (uint64_t)DSP_BLOCK_FRAMES * POS_ONE;
    const uint64_t step = POS_ONE + (uint64_t)(int64_t)(rs->corr * (float)POS_ONE);
    uint64_t pos = rs->pos;
    uint32_t n = 0;
    while (pos < end && n < RS_MAX_OUT_FRAMES) {
        const uint64_t p1 = pos + step, p2 = p1 + step, p3 = p2 + step;
        const uint32_t hi = (uint32_t)(pos >> 32);
        const float *c = s_tab[hi & (RS_PHASES - 1U)];
        const float (*x)[2] = (const float (*)[2])&buf[(hi >> 8) + 1U];
        const float k = 1.0f / 4294967296.0f;
        if ((uint32_t)(p3 >> 32) == hi + 3U * RS_PHASES && p3 < end && n + 4U <= RS_MAX_OUT_FRAMES) {
            const float t[4] = { (float)(uint32_t)pos * k, (float)(uint32_t)p1 * k, (float)(uint32_t)p2 * k, (float)(uint32_t)p3 * k };
            interp4(c, x, t, &out_stereo[2U * n]);
            n += 4U;
            pos = p3 + step;
        } else {
            interp1(c, x, (float)(uint32_t)pos * k, &out_stereo[2U * n]);
            n++;
            pos = p1;
        }
    }
    memcpy(buf, &buf[DSP_BLOCK_FRAMES], RS_TAPS * sizeof(buf[0]));
    rs->pos = pos - end;
    return n;
}
