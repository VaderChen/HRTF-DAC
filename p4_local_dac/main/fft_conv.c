#include "fft_conv.h"
#include "dsp_port.h"

#include <math.h>

#define N FC_FFT_N
#define B FC_BLOCK

static fc_cpx_t s_tw1[64][3], s_tw2[16][3], s_tw3[4][3];     // 前三級的旋轉因子 w^p、w^2p、w^3p；第四級皆為 1
static fc_cpx_t s_tmp[N] __attribute__((aligned(64)));
static fc_cpx_t s_work[N] __attribute__((aligned(64)));
static fc_bin_t s_acc[B] __attribute__((aligned(64)));
static fc_bin_t s_acc2[B] __attribute__((aligned(64)));
static float    s_prev[FC_SRC][B];
static float    s_xfade_l[B], s_xfade_r[B];
static fc_cpx_t (*s_fdl[FC_SRC])[B];        // [聲道][分割][頻點] 輸入頻譜延遲線
static uint32_t s_head, s_src;

static void make_twiddles(fc_cpx_t (*tw)[3], uint32_t count)
{
    for (uint32_t p = 0; p < count; p++) {
        for (uint32_t k = 0; k < 3; k++) {
            const double a = 2.0 * M_PI * (double)(p * (k + 1U)) / (4.0 * count);
            tw[p][k] = (fc_cpx_t){ (float)cos(a), (float)-sin(a) };
        }
    }
}

// 延遲線長度：天花板聲道較短。FC_PARTS 為 FC_TOP_PARTS 的倍數，兩者可共用 s_head
_Static_assert(FC_PARTS % FC_TOP_PARTS == 0U, "both delay lines share one head index");
static inline uint32_t fdl_len(uint32_t c) { return (c < FC_SLOTS) ? FC_PARTS : FC_TOP_PARTS; }

static void fdl_clear(uint32_t c)
{
    memset(s_prev[c], 0, sizeof(s_prev[c]));
    memset(s_fdl[c], 0, sizeof(*s_fdl[c]) * fdl_len(c));
}

void fc_init(void)
{
    make_twiddles(s_tw1, 64);
    make_twiddles(s_tw2, 16);
    make_twiddles(s_tw3, 4);
    if (!s_fdl[0]) {
        for (uint32_t c = 0; c < FC_SRC; c++) {
            // 天花板聲道只在 7.1.4 使用且較短，放 PSRAM：內部記憶體要留給 Wi-Fi 的 DMA
            const size_t bytes = sizeof(*s_fdl[c]) * fdl_len(c);
            s_fdl[c] = (c < FC_SLOTS) ? dsp_alloc_fast(bytes) : dsp_alloc_big(bytes);
        }
    }
    s_src = 0;
    fc_reset();
}

void fc_reset(void)
{
    for (uint32_t c = 0; c < FC_SRC; c++) {
        fdl_clear(c);
    }
    s_head = 0;
}

void fc_set_sources(uint32_t n)
{
    for (uint32_t c = s_src; c < n; c++) {
        fdl_clear(c);
    }
    s_src = n;
}

// Stockham 自動排序 radix-4：256 = 4^4，四級各自展開。蝶形的輸入為 a b c d：
//   y0 = a+c + b+d，y1 = (a-c - j(b-d)) w^p，y2 = (a+c - (b+d)) w^2p，y3 = (a-c + j(b-d)) w^3p
#define SUMS(ar, ai, br, bi, cr, ci, dr, di)                                    \
    const float apcr = (ar) + (cr), apci = (ai) + (ci), amcr = (ar) - (cr), amci = (ai) - (ci); \
    const float bpdr = (br) + (dr), bpdi = (bi) + (di), bmdr = (br) - (dr), bmdi = (bi) - (di)

static inline __attribute__((always_inline)) void rotate(fc_cpx_t *y, float re, float im, fc_cpx_t w)
{
    y->re = re * w.re - im * w.im;
    y->im = re * w.im + im * w.re;
}

static inline __attribute__((always_inline)) void twiddled(fc_cpx_t *restrict y, uint32_t s, const fc_cpx_t w[3],
    float ar, float ai, float br, float bi, float cr, float ci, float dr, float di)
{
    SUMS(ar, ai, br, bi, cr, ci, dr, di);
    y[0].re = apcr + bpdr;
    y[0].im = apci + bpdi;
    rotate(&y[s], amcr + bmdi, amci - bmdr, w[0]);
    rotate(&y[2U * s], apcr - bpdr, apci - bpdi, w[1]);
    rotate(&y[3U * s], amcr - bmdi, amci + bmdr, w[2]);
}

// 第一級：實部與虛部各由前後兩段 (各 B 點) 讀入，st 為相鄰樣本的間距
static inline __attribute__((always_inline)) void stage1(const float *restrict re0, const float *restrict re1,
    const float *restrict im0, const float *restrict im1, uint32_t st, fc_cpx_t *restrict dst)
{
    for (uint32_t p = 0; p < 64; p++) {
        const uint32_t i = p * st, j = (p + 64U) * st;
        twiddled(&dst[4U * p], 1, s_tw1[p], re0[i], im0[i], re0[j], im0[j], re1[i], im1[i], re1[j], im1[j]);
    }
}

static inline __attribute__((always_inline)) void stage(const fc_cpx_t *restrict src, fc_cpx_t *restrict dst,
                                                        uint32_t m, uint32_t s, const fc_cpx_t (*tw)[3])
{
    for (uint32_t p = 0; p < m; p++) {
        const fc_cpx_t w[3] = { tw[p][0], tw[p][1], tw[p][2] };
        const fc_cpx_t *x = &src[s * p];
        fc_cpx_t *y = &dst[4U * s * p];
        for (uint32_t q = 0; q < s; q++) {
            const fc_cpx_t a = x[q], b = x[q + 64U], c = x[q + 128U], d = x[q + 192U];
            twiddled(&y[q], s, w, a.re, a.im, b.re, b.im, c.re, c.im, d.re, d.im);
        }
    }
}

static DSP_HOT void middle_stages(fc_cpx_t *restrict x, fc_cpx_t *restrict tmp)
{
    stage(x, tmp, 16, 4, s_tw2);
    stage(tmp, x, 4, 16, s_tw3);
}

// 第四級：旋轉因子皆為 1
static DSP_HOT void stage4(const fc_cpx_t *restrict src, fc_cpx_t *restrict dst)
{
    for (uint32_t q = 0; q < 64; q++) {
        const fc_cpx_t a = src[q], b = src[q + 64U], c = src[q + 128U], d = src[q + 192U];
        SUMS(a.re, a.im, b.re, b.im, c.re, c.im, d.re, d.im);
        dst[q]        = (fc_cpx_t){ apcr + bpdr, apci + bpdi };
        dst[q + 64U]  = (fc_cpx_t){ amcr + bmdi, amci - bmdr };
        dst[q + 128U] = (fc_cpx_t){ apcr - bpdr, apci - bpdi };
        dst[q + 192U] = (fc_cpx_t){ amcr - bmdi, amci + bmdr };
    }
}

// 第四級，只算後半段並直接拆成兩條實數輸出 (overlap-save 捨棄前半段)
static DSP_HOT void stage4_tail(const fc_cpx_t *restrict src, float *restrict re, float *restrict im)
{
    for (uint32_t q = 0; q < 64; q++) {
        const fc_cpx_t a = src[q], b = src[q + 64U], c = src[q + 128U], d = src[q + 192U];
        SUMS(a.re, a.im, b.re, b.im, c.re, c.im, d.re, d.im);
        re[q]       = apcr - bpdr;
        im[q]       = apci - bpdi;
        re[q + 64U] = amcr - bmdi;
        im[q + 64U] = amci + bmdr;
    }
}

void fc_fft256(fc_cpx_t *x)
{
    fc_cpx_t a[N], b[N];
    stage1(&x[0].re, &x[B].re, &x[0].im, &x[B].im, 2, a);
    middle_stages(a, b);
    stage4(a, x);
}

// 兩條實數訊號 (各為前一區塊接目前區塊) 以一次複數 FFT 轉換
static DSP_HOT void forward_pair(const float *re0, const float *re1, const float *im0, const float *im1)
{
    stage1(re0, re1, im0, im1, 1, s_tmp);
    middle_stages(s_tmp, s_work);
    stage4(s_tmp, s_work);
}

// 拆出兩條實數訊號 (re = a, im = b) 的半頻譜。結果為實際值的 2 倍，由 fc_bank_set 的係數補償
static DSP_HOT void split_pair(const fc_cpx_t *restrict z, fc_cpx_t *restrict a, fc_cpx_t *restrict b)
{
    a[0] = (fc_cpx_t){ 2.0f * z[0].re, 2.0f * z[B].re };
    b[0] = (fc_cpx_t){ 2.0f * z[0].im, 2.0f * z[B].im };
    for (uint32_t k = 1; k < B; k++) {
        const fc_cpx_t p = z[k], q = z[N - k];
        a[k].re = p.re + q.re;
        a[k].im = p.im - q.im;
        b[k].re = p.im + q.im;
        b[k].im = q.re - p.re;
    }
}

// 單獨一條實數訊號：虛部輸入為零，頻譜本身即共軛對稱
static DSP_HOT void split_single(const fc_cpx_t *restrict z, fc_cpx_t *restrict a)
{
    a[0] = (fc_cpx_t){ 2.0f * z[0].re, 2.0f * z[B].re };
    for (uint32_t k = 1; k < B; k++) {
        a[k].re = 2.0f * z[k].re;
        a[k].im = 2.0f * z[k].im;
    }
}

void fc_bank_set(fc_bank_t *bank, uint32_t slot, uint32_t first, uint32_t parts, uint32_t ear, const float *taps)
{
    // 由控制任務呼叫：使用自己的暫存區，不碰 DSP 任務的 s_work / s_tmp
    fc_cpx_t z[N];
    const float norm = 0.5f / (float)N;                 // IFFT 的 1/N，與輸入頻譜的 2 倍
    for (uint32_t p = 0; p < parts; p++) {
        for (uint32_t i = 0; i < B; i++) {
            z[i].re = taps[p * B + i] * norm;
            z[i].im = 0.0f;
            z[i + B].re = z[i + B].im = 0.0f;
        }
        fc_fft256(z);
        fc_bin_t *h = bank->h[slot][first + p];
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
    const uint32_t parts = (v->parts < max_parts) ? v->parts : max_parts, len = fdl_len(c);
    for (uint32_t p = 0; p + 4 <= parts; p += 4) {
#define FC_SLOT(i) s_fdl[c][(s_head + FC_PARTS - (i)) % len]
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
    stage1(&s_work[0].re, &s_work[B].re, &s_work[0].im, &s_work[B].im, 2, s_tmp);
    middle_stages(s_tmp, s_work);
    stage4_tail(s_tmp, out_r, out_l);
}

DSP_HOT void fc_process(const fc_view_t cur[FC_SRC], const fc_view_t next[FC_SRC], uint32_t fade_mask, uint32_t max_parts,
                        const float in[FC_SRC][FC_BLOCK], float *out_l, float *out_r)
{
    s_head = (s_head + 1U) % FC_PARTS;
    for (uint32_t c = 0; c < s_src; c += 2) {
        if (c + 1U < s_src) {
            forward_pair(s_prev[c], in[c], s_prev[c + 1U], in[c + 1U]);
            split_pair(s_work, s_fdl[c][s_head % fdl_len(c)], s_fdl[c + 1U][s_head % fdl_len(c + 1U)]);
            memcpy(s_prev[c + 1U], in[c + 1U], sizeof(s_prev[c]));
        } else {
            static const float zero[B];
            forward_pair(s_prev[c], in[c], zero, zero);
            split_single(s_work, s_fdl[c][s_head % fdl_len(c)]);
        }
        memcpy(s_prev[c], in[c], sizeof(s_prev[c]));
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
