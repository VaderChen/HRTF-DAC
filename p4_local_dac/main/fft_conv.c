#include "fft_conv.h"
#include "dsp_port.h"

#include <math.h>

#define N FC_FFT_N
#define B FC_BLOCK

static fc_cpx_t s_tw[N];
static fc_cpx_t s_tmp[N] __attribute__((aligned(64)));
static fc_cpx_t s_work[N] __attribute__((aligned(64)));
static fc_bin_t s_acc[B] __attribute__((aligned(64)));
static fc_bin_t s_acc2[B] __attribute__((aligned(64)));
static float    s_prev[FC_SRC][B];
static float    s_xfade_l[B], s_xfade_r[B];
static fc_cpx_t (*s_fdl)[FC_PARTS][B];      // [聲道][分割][頻點] 輸入頻譜延遲線
static uint32_t s_head, s_src;

void fc_init(void)
{
    for (uint32_t i = 0; i < N; i++) {
        s_tw[i].re = (float)cos(2.0 * M_PI * i / N);
        s_tw[i].im = (float)-sin(2.0 * M_PI * i / N);
    }
    if (!s_fdl) {
        s_fdl = dsp_alloc_fast(sizeof(fc_cpx_t) * FC_SRC * FC_PARTS * B);
    }
    s_src = 0;
    fc_reset();
}

void fc_reset(void)
{
    memset(s_prev, 0, sizeof(s_prev));
    memset(s_fdl, 0, sizeof(fc_cpx_t) * FC_SRC * FC_PARTS * B);
    s_head = 0;
}

void fc_set_sources(uint32_t n)
{
    for (uint32_t c = s_src; c < n; c++) {
        memset(s_prev[c], 0, sizeof(s_prev[c]));
        memset(s_fdl[c], 0, sizeof(s_fdl[c]));
    }
    s_src = n;
}

// Stockham 自動排序 radix-4：256 = 4^4，四級、偶數次 ping-pong 後結果回到 x
static DSP_HOT void fft256(fc_cpx_t *restrict x, fc_cpx_t *restrict tmp)
{
    fc_cpx_t *src = x, *dst = tmp;
    for (uint32_t n = N, s = 1; n > 1; n >>= 2, s <<= 2) {
        const uint32_t m = n >> 2;
        for (uint32_t p = 0; p < m; p++) {
            const fc_cpx_t w1 = s_tw[p * s], w2 = s_tw[2 * p * s], w3 = s_tw[3 * p * s];
            const fc_cpx_t *a = &src[s * p], *b = &src[s * (p + m)];
            const fc_cpx_t *c = &src[s * (p + 2 * m)], *d = &src[s * (p + 3 * m)];
            fc_cpx_t *y0 = &dst[s * 4 * p], *y1 = y0 + s, *y2 = y1 + s, *y3 = y2 + s;
            for (uint32_t q = 0; q < s; q++) {
                const float apcr = a[q].re + c[q].re, apci = a[q].im + c[q].im;
                const float amcr = a[q].re - c[q].re, amci = a[q].im - c[q].im;
                const float bpdr = b[q].re + d[q].re, bpdi = b[q].im + d[q].im;
                const float bmdr = b[q].re - d[q].re, bmdi = b[q].im - d[q].im;
                y0[q].re = apcr + bpdr;
                y0[q].im = apci + bpdi;
                const float t1r = amcr + bmdi, t1i = amci - bmdr;      // (a-c) - j(b-d)
                const float t2r = apcr - bpdr, t2i = apci - bpdi;
                const float t3r = amcr - bmdi, t3i = amci + bmdr;      // (a-c) + j(b-d)
                y1[q].re = t1r * w1.re - t1i * w1.im;
                y1[q].im = t1r * w1.im + t1i * w1.re;
                y2[q].re = t2r * w2.re - t2i * w2.im;
                y2[q].im = t2r * w2.im + t2i * w2.re;
                y3[q].re = t3r * w3.re - t3i * w3.im;
                y3[q].im = t3r * w3.im + t3i * w3.re;
            }
        }
        fc_cpx_t *t = src;
        src = dst;
        dst = t;
    }
}

void fc_fft256(fc_cpx_t *x)
{
    fc_cpx_t tmp[N];
    fft256(x, tmp);
}

// 一次複數 FFT 取得兩條實數訊號 (re = a, im = b) 的半頻譜
static DSP_HOT void split_pair(const fc_cpx_t *restrict z, fc_cpx_t *restrict a, fc_cpx_t *restrict b)
{
    a[0].re = z[0].re;
    a[0].im = z[B].re;
    if (b) {
        b[0].re = z[0].im;
        b[0].im = z[B].im;
    }
    for (uint32_t k = 1; k < B; k++) {
        const fc_cpx_t p = z[k], q = z[N - k];
        a[k].re = 0.5f * (p.re + q.re);
        a[k].im = 0.5f * (p.im - q.im);
        if (b) {
            b[k].re = 0.5f * (p.im + q.im);
            b[k].im = 0.5f * (q.re - p.re);
        }
    }
}

void fc_bank_set(fc_bank_t *bank, uint32_t src, uint32_t ear, const float *taps)
{
    // 由控制任務呼叫：使用自己的暫存區，不碰 DSP 任務的 s_work / s_tmp
    fc_cpx_t z[N], tmp[N];
    const float norm = 1.0f / (float)N;
    for (uint32_t p = 0; p < FC_PARTS; p++) {
        for (uint32_t i = 0; i < B; i++) {
            z[i].re = taps[p * B + i] * norm;
            z[i].im = 0.0f;
            z[i + B].re = z[i + B].im = 0.0f;
        }
        fft256(z, tmp);
        fc_bin_t *h = bank->h[src][p];
        for (uint32_t k = 0; k < B; k++) {
            const float re = z[k].re, im = (k == 0) ? z[B].re : z[k].im;
            if (ear == 0) {
                h[k].lr = re;
                h[k].li = im;
            } else {
                h[k].rr = re;
                h[k].ri = im;
            }
        }
    }
}

// 四個分割一次累加：累加器留在暫存器，減少記憶體往返
static DSP_HOT void mac4(const fc_cpx_t *restrict x0, const fc_cpx_t *restrict x1,
                         const fc_cpx_t *restrict x2, const fc_cpx_t *restrict x3,
                         const fc_bin_t *restrict h, fc_bin_t *restrict y)
{
    const fc_bin_t *restrict h0 = h, *restrict h1 = h + B, *restrict h2 = h + 2 * B, *restrict h3 = h + 3 * B;

    // bin 0：DC 與 Nyquist 各自為實數乘法
    y[0].lr += x0[0].re * h0[0].lr + x1[0].re * h1[0].lr + x2[0].re * h2[0].lr + x3[0].re * h3[0].lr;
    y[0].li += x0[0].im * h0[0].li + x1[0].im * h1[0].li + x2[0].im * h2[0].li + x3[0].im * h3[0].li;
    y[0].rr += x0[0].re * h0[0].rr + x1[0].re * h1[0].rr + x2[0].re * h2[0].rr + x3[0].re * h3[0].rr;
    y[0].ri += x0[0].im * h0[0].ri + x1[0].im * h1[0].ri + x2[0].im * h2[0].ri + x3[0].im * h3[0].ri;

    for (uint32_t k = 1; k < B; k++) {
        float lr = y[k].lr, li = y[k].li, rr = y[k].rr, ri = y[k].ri;
#define FC_CMAC(X, H) do {                                  \
        const float xr = (X)[k].re, xi = (X)[k].im;         \
        const float a = (H)[k].lr, b = (H)[k].li;           \
        const float c = (H)[k].rr, d = (H)[k].ri;           \
        lr += xr * a; lr -= xi * b;                         \
        li += xr * b; li += xi * a;                         \
        rr += xr * c; rr -= xi * d;                         \
        ri += xr * d; ri += xi * c;                         \
    } while (0)
        FC_CMAC(x0, h0);
        FC_CMAC(x1, h1);
        FC_CMAC(x2, h2);
        FC_CMAC(x3, h3);
#undef FC_CMAC
        y[k].lr = lr;
        y[k].li = li;
        y[k].rr = rr;
        y[k].ri = ri;
    }
}

static DSP_HOT void accumulate(uint32_t c, const fc_view_t *v, uint32_t max_parts, fc_bin_t *restrict acc)
{
    const uint32_t parts = (v->parts < max_parts) ? v->parts : max_parts;
    for (uint32_t p = 0; p + 4 <= parts; p += 4) {
#define FC_SLOT(i) s_fdl[c][(s_head + FC_PARTS - (i)) % FC_PARTS]
        mac4(FC_SLOT(p), FC_SLOT(p + 1), FC_SLOT(p + 2), FC_SLOT(p + 3), v->h[p], acc);
#undef FC_SLOT
    }
}

static DSP_HOT void inverse(const fc_bin_t *restrict acc, float *restrict out_l, float *restrict out_r)
{
    // 左右耳合併成一次複數 IFFT：W = YL + jYR；以 re/im 對調的正向 FFT 計算
    s_work[0].im = acc[0].lr;
    s_work[0].re = acc[0].rr;
    s_work[B].im = acc[0].li;
    s_work[B].re = acc[0].ri;
    for (uint32_t k = 1; k < B; k++) {
        const fc_bin_t y = acc[k];
        s_work[k].im     = y.lr - y.ri;
        s_work[k].re     = y.li + y.rr;
        s_work[N - k].im = y.lr + y.ri;
        s_work[N - k].re = y.rr - y.li;
    }
    fft256(s_work, s_tmp);
    for (uint32_t i = 0; i < B; i++) {
        out_l[i] = s_work[B + i].im;
        out_r[i] = s_work[B + i].re;
    }
}

DSP_HOT void fc_process(const fc_view_t cur[FC_SRC], const fc_view_t next[FC_SRC], uint32_t fade_mask, uint32_t max_parts,
                        const float in[FC_SRC][FC_BLOCK], float *out_l, float *out_r)
{
    s_head = (s_head + 1U) % FC_PARTS;
    for (uint32_t c = 0; c < s_src; c += 2) {
        const bool pair = (c + 1U) < s_src;
        for (uint32_t i = 0; i < B; i++) {
            s_work[i].re     = s_prev[c][i];
            s_work[i].im     = pair ? s_prev[c + 1][i] : 0.0f;
            s_work[B + i].re = in[c][i];
            s_work[B + i].im = pair ? in[c + 1][i] : 0.0f;
        }
        memcpy(s_prev[c], in[c], sizeof(s_prev[c]));
        if (pair) {
            memcpy(s_prev[c + 1], in[c + 1], sizeof(s_prev[c]));
        }
        fft256(s_work, s_tmp);
        split_pair(s_work, s_fdl[c][s_head], pair ? s_fdl[c + 1][s_head] : NULL);
    }

    memset(s_acc, 0, sizeof(s_acc));
    for (uint32_t c = 0; c < s_src; c++) {
        if (!((fade_mask >> c) & 1U)) {
            accumulate(c, &cur[c], max_parts, s_acc);
        }
    }
    if (!fade_mask) {
        inverse(s_acc, out_l, out_r);
        return;
    }
    memcpy(s_acc2, s_acc, sizeof(s_acc2));
    for (uint32_t c = 0; c < s_src; c++) {
        if ((fade_mask >> c) & 1U) {
            accumulate(c, &cur[c], max_parts, s_acc);
            accumulate(c, &next[c], max_parts, s_acc2);
        }
    }
    inverse(s_acc, out_l, out_r);
    inverse(s_acc2, s_xfade_l, s_xfade_r);
    for (uint32_t i = 0; i < B; i++) {
        const float t = ((float)i + 1.0f) / (float)B;
        out_l[i] += t * (s_xfade_l[i] - out_l[i]);
        out_r[i] += t * (s_xfade_r[i] - out_r[i]);
    }
}
