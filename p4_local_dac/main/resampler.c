#include "resampler.h"
#include "dsp_port.h"

#include <math.h>

// 水位以封包為單位跳動，直接拿來控制會讓取樣位置每個區塊抖一下 (高頻的旁波帶)，因此先經兩級低通 (各約 0.6 Hz)。
// 迴路為臨界阻尼：頻寬 0.5 rad/s，約 10 秒追上兩邊的時脈差，不來回擺盪
#define ALPHA       0.01f
#define KP          4.0e-3f         // 水位偏差 100% -> 4000 ppm
#define KI          1.3e-6f
#define MAX_CORR    0.005f          // ±5000 ppm

void drift_reset(drift_t *d, float target_frames)
{
    *d = (drift_t){ .target = target_frames, .lvl_f = target_frames, .lvl_f2 = target_frames };
}

void drift_update(drift_t *d, uint32_t ring_level)
{
    d->lvl_f += ALPHA * ((float)ring_level - d->lvl_f);
    d->lvl_f2 += ALPHA * (d->lvl_f - d->lvl_f2);
    const float e = (d->lvl_f2 - d->target) / d->target;
    d->integ = fminf(fmaxf(d->integ + KI * e, -MAX_CORR), MAX_CORR);
    d->corr = fminf(fmaxf(KP * e + d->integ, -MAX_CORR), MAX_CORR);
}

// =============================================================================
// 分數重取樣
// =============================================================================
static float *s_long, *s_short;     // [RS_PHASES + 1][taps]
static float *s_ratio;              // [分母][RS_SHORT_TAPS]
static uint32_t s_num, s_den;       // 每個輸出前進 s_num / s_den 個輸入樣本

#define SHORT_BETA  13.5f
#define LONG_BETA   10.0f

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

// 第 p 列是位於兩個樣本之間 p / den 處的內插係數
static void fill_table(float *tab, uint32_t rows, uint32_t den, uint32_t taps, float beta)
{
    const float half = (float)taps * 0.5f, norm = 1.0f / bessel_i0(beta);
    for (uint32_t p = 0; p < rows; p++) {
        float *const c = tab + p * taps;
        const float frac = (float)p / (float)den;
        const float sp = sinf((float)M_PI * frac);          // sin(pi (n - frac)) = -+ sin(pi frac)
        float sum = 0.0f;
        for (uint32_t k = 0; k < taps; k++) {
            const int   n = (int)k - (int)(taps / 2U - 1U);
            const float t = (float)n - frac, x = t / half;
            const float win = (fabsf(x) < 1.0f) ? bessel_i0(beta * sqrtf(1.0f - x * x)) * norm : 0.0f;
            const float sinc = (fabsf(t) < 1.0e-6f) ? 1.0f : ((n & 1) ? sp : -sp) / ((float)M_PI * t);
            c[k] = sinc * win;
            sum += c[k];
        }
        for (uint32_t k = 0; k < taps; k++) {
            c[k] /= sum;
        }
    }
}

static float *make_table(uint32_t taps, float beta)
{
    float *tab = dsp_alloc_big(sizeof(float) * (RS_PHASES + 1U) * taps);
    if (tab) {
        fill_table(tab, RS_PHASES + 1U, RS_PHASES, taps, beta);
    }
    return tab;
}

void rs_init(void)
{
    if (!s_long)  s_long  = make_table(RS_LONG_TAPS, LONG_BETA);
    if (!s_short) s_short = make_table(RS_SHORT_TAPS, SHORT_BETA);
    if (!s_ratio) s_ratio = dsp_alloc_big(sizeof(float) * RS_RATIO_MAX * RS_SHORT_TAPS);
}

// 固定比例：相位只有 den 種，逐一備妥係數就不必內插，也不必反覆從 PSRAM 讀取整張大表
void rs_ratio_config(uint32_t fs_in, uint32_t fs_out)
{
    uint32_t a = fs_in, b = fs_out;
    while (b) {
        const uint32_t t = a % b;
        a = b;
        b = t;
    }
    const uint32_t num = fs_in / a, den = fs_out / a;
    if (den > RS_RATIO_MAX) {
        abort();                    // 只在 rc_rates 改變後可能發生
    }
    if (num != s_num || den != s_den) {
        fill_table(s_ratio, den, den, RS_SHORT_TAPS, SHORT_BETA);
        s_num = num;
        s_den = den;
    }
}

DSP_HOT uint32_t rs_ratio_run(const float (*x)[2], uint32_t n_in, uint32_t *pos_io, float (*out)[2])
{
    const uint32_t den = s_den, whole = s_num / den, part = s_num % den;
    uint32_t i = *pos_io / den, p = *pos_io % den, n = 0;
    while (i < n_in) {
        const float *restrict c = s_ratio + p * RS_SHORT_TAPS;
        const float (*restrict w)[2] = &x[i];
        float a0 = 0.0f, b0 = 0.0f, a1 = 0.0f, b1 = 0.0f;       // 兩組累加：不必等前一次乘加的結果
        for (uint32_t k = 0; k < RS_SHORT_TAPS; k += 4U) {
            const float c0 = c[k], c1 = c[k + 1U], c2 = c[k + 2U], c3 = c[k + 3U];
            a0 += c0 * w[k][0];
            b0 += c0 * w[k][1];
            a1 += c1 * w[k + 1U][0];
            b1 += c1 * w[k + 1U][1];
            a0 += c2 * w[k + 2U][0];
            b0 += c2 * w[k + 2U][1];
            a1 += c3 * w[k + 3U][0];
            b1 += c3 * w[k + 3U][1];
        }
        out[n][0] = a0 + a1;
        out[n][1] = b0 + b1;
        n++;
        i += whole;
        p += part;
        if (p >= den) {
            p -= den;
            i++;
        }
    }
    *pos_io = (i - n_in) * den + p;
    return n;
}

uint64_t rs_step(uint32_t fs_in, uint32_t fs_out, float corr)
{
    const uint64_t base = (RS_ONE * fs_in + fs_out / 2U) / fs_out;
    return base + (uint64_t)(int64_t)(corr * (float)base);
}

_Static_assert(RS_LONG_TAPS % 4U == 0U && RS_SHORT_TAPS % 4U == 0U, "the unrolled loop assumes this");
#define INLINE static inline __attribute__((always_inline))

INLINE void interp1(const float *restrict c, const float (*restrict x)[2], float t, float *restrict out, uint32_t taps)
{
    float a = 0.0f, b = 0.0f;
    for (uint32_t k = 0; k < taps; k++) {
        const float w = c[k] + t * (c[k + taps] - c[k]);
        a += w * x[k][0];
        b += w * x[k][1];
    }
    out[0] = a;
    out[1] = b;
}

// 連續四個輸出落在同一相位區間 (只有微小的時脈差時，絕大多數情況)：係數只讀一次，樣本留在暫存器輪替
INLINE void interp4(const float *restrict c, const float (*restrict x)[2], const float t[4], float *restrict out, uint32_t taps)
{
    const float t0 = t[0], t1 = t[1], t2 = t[2], t3 = t[3];
    float a0 = 0.0f, b0 = 0.0f, a1 = 0.0f, b1 = 0.0f, a2 = 0.0f, b2 = 0.0f, a3 = 0.0f, b3 = 0.0f;
    float l0 = x[0][0], r0 = x[0][1], l1 = x[1][0], r1 = x[1][1], l2 = x[2][0], r2 = x[2][1], l3, r3;
#define RS_TAP(K, LA, RA, LB, RB, LC, RC, LD, RD) do {                          \
        const float e = c[K], d = c[(K) + taps] - e;                            \
        const float w0 = e + t0 * d, w1 = e + t1 * d, w2 = e + t2 * d, w3 = e + t3 * d; \
        LD = x[(K) + 3U][0];                                                    \
        RD = x[(K) + 3U][1];                                                    \
        a0 += w0 * LA; b0 += w0 * RA;                                           \
        a1 += w1 * LB; b1 += w1 * RB;                                           \
        a2 += w2 * LC; b2 += w2 * RC;                                           \
        a3 += w3 * LD; b3 += w3 * RD;                                           \
    } while (0)
    for (uint32_t k = 0; k < taps; k += 4U) {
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

// 位置以定點表示：P4 沒有雙精度 FPU，double 會由軟體模擬
INLINE uint32_t run(const float *tab, uint32_t taps, const float (*x)[2], uint32_t n_in, uint64_t *pos_io, uint64_t step, float (*out)[2])
{
    const uint64_t end = (uint64_t)n_in * RS_ONE;
    const float k = 1.0f / 4294967296.0f;
    uint64_t pos = *pos_io;
    uint32_t n = 0;
    while (pos < end) {
        const uint64_t p1 = pos + step, p2 = p1 + step, p3 = p2 + step;
        const uint32_t hi = (uint32_t)(pos >> 32);
        const float *c = tab + (hi & (RS_PHASES - 1U)) * taps;
        const float (*w)[2] = &x[hi >> RS_PHASE_BITS];
        if ((uint32_t)(p3 >> 32) == hi + 3U * RS_PHASES && p3 < end) {
            const float t[4] = { (float)(uint32_t)pos * k, (float)(uint32_t)p1 * k, (float)(uint32_t)p2 * k, (float)(uint32_t)p3 * k };
            interp4(c, w, t, out[n], taps);
            n += 4U;
            pos = p3 + step;
        } else {
            interp1(c, w, (float)(uint32_t)pos * k, out[n], taps);
            n++;
            pos = p1;
        }
    }
    *pos_io = pos - end;
    return n;
}

DSP_HOT uint32_t rs_run(bool short_kernel, const float (*x)[2], uint32_t n_in, uint64_t *pos, uint64_t step, float (*out)[2])
{
    return short_kernel ? run(s_short, RS_SHORT_TAPS, x, n_in, pos, step, out) : run(s_long, RS_LONG_TAPS, x, n_in, pos, step, out);
}
