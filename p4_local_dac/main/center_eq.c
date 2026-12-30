#include "center_eq.h"
#include "app_config.h"
#include "dsp_port.h"

#include <math.h>

#define B           DSP_BLOCK_FRAMES
#define AVG_SEC     0.10f               // 相關程度的平均時間
#define POWER_MIN   1.0e-12f            // 低於 -120 dBFS 時維持上一次的判斷

typedef struct {
    float ll, rr, lr;                   // <L L>、<R R>、<L R>
    float wl, wr;                       // 共同成分的估計 = wl L + wr R
    float gl, gr;                       // 目前的增益 (含修正量)
    float k;                            // 修正量
} band_t;

static band_t   s_lo, s_hi;
static float    s_lp_a, s_lp[2];        // 一階低通
static float    s_bp_b, s_bp_a1, s_bp_a2, s_bp[2][2];
static float    s_avg;

void center_eq_reset(void)
{
    s_lo = (band_t){ .k = s_lo.k };
    s_hi = (band_t){ .k = s_hi.k };
    memset(s_lp, 0, sizeof(s_lp));
    memset(s_bp, 0, sizeof(s_bp));
}

void center_eq_config(uint32_t fs, const center_eq_info_t *info, float itd)
{
    s_lo.k = powf(10.0f, info->lo_db * 0.05f) - 1.0f;
    s_hi.k = powf(10.0f, info->hi_db * 0.05f) - 1.0f;
    s_avg = 1.0f - expf(-(float)B / (AVG_SEC * (float)fs));
    if (s_lo.k == 0.0f && s_hi.k == 0.0f) {
        return;                         // 保留原係數，讓目前的修正量淡出
    }
    s_lp_a = 1.0f - expf(-2.0f * (float)M_PI * info->lo_hz / (float)fs);
    // RBJ 帶通 (峰值 0 dB)：1 + k·BP 即為峰值濾波器。提升時 Q 要乘上振幅的平方根，頻寬才符合標示的 Q
    const float w = 2.0f * (float)M_PI * info->hi_hz / (itd * (float)fs);
    const float al = sinf(w) / (2.0f * info->hi_q * sqrtf(1.0f + s_hi.k)), a0 = 1.0f / (1.0f + al);
    s_bp_b  = al * a0;
    s_bp_a1 = -2.0f * cosf(w) * a0;
    s_bp_a2 = (1.0f - al) * a0;
}

static DSP_HOT void lowpass(const float *restrict x, float *restrict y, float *z)
{
    float v = *z;
    for (uint32_t n = 0; n < B; n++) {
        v += s_lp_a * (x[n] - v);
        y[n] = v;
    }
    *z = v + 1.0e-20f;
}

static DSP_HOT void bandpass(const float *restrict x, float *restrict y, float z[2])
{
    float z1 = z[0], z2 = z[1];
    for (uint32_t n = 0; n < B; n++) {
        const float in = s_bp_b * x[n], v = in + z1;
        z1 = z2 - s_bp_a1 * v;
        z2 = -in - s_bp_a2 * v;
        y[n] = v;
    }
    z[0] = z1 + 1.0e-20f;
    z[1] = z2;
}

// 設 L = c + a、R = c + b，三者互不相關：<L R> = <c c>，a、b 的功率為 <L L> - <c c>、<R R> - <c c>。
// c 的最小平方誤差估計會避開獨立成分較強的一側，例如人聲加上只在左邊的樂器時幾乎只取右聲道，樂器不受影響
static DSP_HOT void band_run(band_t *b, const float *restrict l, const float *restrict r, bool on, float *restrict add)
{
    float ll = 0.0f, rr = 0.0f, lr = 0.0f;
    for (uint32_t n = 0; n < B; n++) {
        ll += l[n] * l[n];
        rr += r[n] * r[n];
        lr += l[n] * r[n];
    }
    const float inv = 1.0f / (float)B;
    b->ll += s_avg * (ll * inv - b->ll);
    b->rr += s_avg * (rr * inv - b->rr);
    b->lr += s_avg * (lr * inv - b->lr);
    const float sum = b->ll + b->rr;
    if (sum > POWER_MIN) {
        const float pc = fmaxf(b->lr, 0.0f) / sum;              // 除以總功率，避免很小的數值相乘
        const float pa = fmaxf(b->ll / sum - pc, 1.0e-3f), pb = fmaxf(b->rr / sum - pc, 1.0e-3f);
        const float d = 1.0f / (pa * pb + pc * (pa + pb));
        b->wl = pc * pb * d;
        b->wr = pc * pa * d;
    }
    const float tl = on ? b->k * b->wl : 0.0f, tr = on ? b->k * b->wr : 0.0f;
    const float dl = (tl - b->gl) * inv, dr = (tr - b->gr) * inv;
    float gl = b->gl, gr = b->gr;
    for (uint32_t n = 0; n < B; n++) {
        gl += dl;
        gr += dr;
        add[n] += gl * l[n] + gr * r[n];
    }
    b->gl = tl;
    b->gr = tr;
}

DSP_HOT void center_eq_process(float *l, float *r, bool on)
{
    if (s_lo.k == 0.0f && s_hi.k == 0.0f && s_lo.gl == 0.0f && s_lo.gr == 0.0f &&
        s_hi.gl == 0.0f && s_hi.gr == 0.0f) {
        return;
    }
    static float x[2][B], add[B];
    memset(add, 0, sizeof(add));
    lowpass(l, x[0], &s_lp[0]);
    lowpass(r, x[1], &s_lp[1]);
    band_run(&s_lo, x[0], x[1], on, add);
    bandpass(l, x[0], s_bp[0]);
    bandpass(r, x[1], s_bp[1]);
    band_run(&s_hi, x[0], x[1], on, add);
    for (uint32_t n = 0; n < B; n++) {
        l[n] += add[n];
        r[n] += add[n];
    }
}
