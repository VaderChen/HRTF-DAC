// P4 版 DSP 主機端測試。於 p4_local_dac 目錄執行：
//   cc -O2 -std=gnu11 -Imain test_host/test_p4_dsp.c main/{fft_conv,late_reverb,resampler,rate_conv,brir_data,hrtf_engine,center_eq,vis_dsp,stereo_tone,room_tuning}.c -lm -o /tmp/test_p4 && /tmp/test_p4 main/brir_data.bin
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "brir_data.h"
#include "center_eq.h"
#include "dsp_port.h"
#include "fft_conv.h"
#include "hrtf_engine.h"
#include "late_reverb.h"
#include "rate_conv.h"
#include "resampler.h"
#include "ring_buffer.h"
#include "room_tuning.h"
#include "stereo_tone.h"
#include "vis_dsp.h"

#define B DSP_BLOCK_FRAMES
static int s_fail;
#define CHECK(cond, ...) do { int ok_ = (cond); printf("  [%s] ", ok_ ? "PASS" : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!ok_) s_fail++; } while (0)

static float rnd(void) { return (float)rand() / (float)RAND_MAX * 2.0f - 1.0f; }
static int32_t to_i32(double x) { x *= 2147483647.0; return (int32_t)(x > 2147483647.0 ? 2147483647.0 : (x < -2147483648.0 ? -2147483648.0 : x)); }

static uint8_t *load(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(2); }
    fseek(f, 0, SEEK_END); *len = (size_t)ftell(f); rewind(f);
    uint8_t *p = malloc(*len);
    if (fread(p, 1, *len, f) != *len) exit(2);
    fclose(f);
    return p;
}

// 單頻最小平方擬合後的殘差比 (dB)
static double sine_snr(const float *x, int n, double w)
{
    double sc = 0, ss = 0, cc = 0, xs = 0, xc = 0;
    for (int i = 0; i < n; i++) { double s = sin(w * i), c = cos(w * i); ss += s * s; cc += c * c; sc += s * c; xs += x[i] * s; xc += x[i] * c; }
    double det = ss * cc - sc * sc, a = (xs * cc - xc * sc) / det, b = (xc * ss - xs * sc) / det, sig = 0, err = 0;
    for (int i = 0; i < n; i++) { double y = a * sin(w * i) + b * cos(w * i), e = x[i] - y; sig += y * y; err += e * e; }
    return 10 * log10(sig / (err + 1e-30));
}

static void test_conv(void)
{
    printf("1. FFT 與分割卷積\n");
    fc_init();
    fc_cpx_t x[256], ref[256];
    for (int i = 0; i < 256; i++) { x[i].re = rnd(); x[i].im = rnd(); }
    double err = 0;
    for (int k = 0; k < 256; k++) {
        double re = 0, im = 0;
        for (int n = 0; n < 256; n++) { double a = -2 * M_PI * k * n / 256; re += x[n].re * cos(a) - x[n].im * sin(a); im += x[n].re * sin(a) + x[n].im * cos(a); }
        ref[k].re = (float)re; ref[k].im = (float)im;
    }
    fc_fft256(x);
    for (int k = 0; k < 256; k++) err = fmax(err, hypot(x[k].re - ref[k].re, x[k].im - ref[k].im));
    CHECK(err < 1e-4, "FFT-256 對 DFT 最大誤差 %.2e", err);

    enum { BL = 40 };
    static float h[FC_SRC][2][HRTF_IR_TAPS], in[FC_SRC][BL * B], ol[BL * B], or_[BL * B];
    fc_bank_t *bank = calloc(1, sizeof(*bank));
    fc_view_t view[FC_SRC];
    fc_set_sources(FC_SRC);
    // 與 7.1.4 的配置相同：前三聲道 12 段；側 / 後 8 段，同一位置的最後 4 段給天花板聲道
    for (uint32_t c = 0; c < FC_SRC; c++) {
        const uint32_t slot = (c < FC_SLOTS) ? c : c - 4U, first = (c < FC_SLOTS) ? 0U : HRTF_SURR_PARTS_714;
        const uint32_t parts = (c < 3U) ? FC_PARTS : (c < FC_SLOTS) ? HRTF_SURR_PARTS_714 : FC_TOP_PARTS;
        view[c] = (fc_view_t){ &bank->h[slot][first], parts };
        for (int e = 0; e < 2; e++) { for (uint32_t i = 0; i < parts * B; i++) h[c][e][i] = rnd() * 0.05f; fc_bank_set(bank, slot, first, parts, e, h[c][e]); }
        for (int i = 0; i < BL * (int)B; i++) in[c][i] = rnd();
    }
    for (int b = 0; b < BL; b++) {
        float blk[FC_SRC][B];
        for (uint32_t c = 0; c < FC_SRC; c++) memcpy(blk[c], &in[c][b * B], sizeof(blk[c]));
        fc_process(view, NULL, 0, FC_PARTS, (const float (*)[B])blk, &ol[b * B], &or_[b * B]);
    }
    double e2 = 0, s2 = 0;
    for (int n = 0; n < BL * (int)B; n += 7) {
        double l = 0, r = 0;
        for (uint32_t c = 0; c < FC_SRC; c++) for (int k = 0; k < (int)HRTF_IR_TAPS && k <= n; k++) { l += (double)h[c][0][k] * in[c][n - k]; r += (double)h[c][1][k] * in[c][n - k]; }
        e2 += (l - ol[n]) * (l - ol[n]) + (r - or_[n]) * (r - or_[n]); s2 += l * l + r * r;
    }
    double snr = 10 * log10(s2 / e2);
    CHECK(snr > 110, "7.1.4 配置 (22 條濾波器) 分割卷積對時域直接卷積 SNR %.1f dB", snr);
}

static void test_reverb(void)
{
    printf("2. 晚期殘響 FDN\n");
    const uint32_t fs = 48000;
    const float rt = 0.6f, rho = 20.0f;
    late_reverb_init();
    late_reverb_config(fs, rt, rho, 1.0f, 0.0f);
    static float z[4][B], l[48000 + B], r[48000 + B];
    memset(z, 0, sizeof(z));
    for (int b = 0; b < 400; b++) { float a[B] = {0}, c[B] = {0}; late_reverb_process((const float (*)[B])z, a, c); }   // 增益就位
    memset(l, 0, sizeof(l)); memset(r, 0, sizeof(r));
    for (uint32_t n = 0; n < 48000; n += B) { z[0][0] = (n == 0) ? 1.0f : 0.0f; late_reverb_process((const float (*)[B])z, &l[n], &r[n]); }
    // 能量衰減曲線：以 60-400 ms 的斜率推算 RT60
    double e[10] = {0};
    for (int k = 0; k < 8; k++) for (int i = 0; i < 2400; i++) { int n = 2880 + k * 2400 + i; e[k] += l[n] * l[n] + r[n] * r[n]; }
    double t60 = -60.0 * 0.35 / (10 * log10(e[7] / e[0]));
    CHECK(t60 > 0.3 * rt && t60 < 1.1 * rt, "寬頻 RT60 %.2f s (低頻設定 %.2f s，高頻設計值較短)", t60, rt);
    double d = e[0] / 2 / 2400 * fs, want = rho * pow(10, -6 * (0.060 + 0.025) / rt);
    CHECK(fabs(10 * log10(d / want)) < 6, "60-110 ms 能量密度 %.2f /s，目標 %.2f /s (%.1f dB)", d, want, 10 * log10(d / want));
    double pk = 0; for (int n = 40000; n < 48000; n++) pk = fmax(pk, fabs(l[n]));
    CHECK(pk < 1e-3, "1 秒後殘留 %.1e，無發散", pk);

    // 以白噪音量測雙耳相干度
    late_reverb_reset();
    // 目標為 generate_brir_p4.py 由 KEMAR 710 方向計算的擴散場雙耳相干度
    const double fr[4] = {200, 400, 1000, 4000}, th[4] = {0.91, 0.60, 0.00, 0.00};
    double cr[4] = {0}, pl[4] = {0}, pr[4] = {0};
    enum { W = 4096 }; static float wl[W], wr[W]; int fill = 0;
    double el = 0, er = 0;
    for (int b = 0; b < 9000; b++) {
        for (int c = 0; c < 4; c++) for (uint32_t n = 0; n < B; n++) z[c][n] = rnd();
        float a[B] = {0}, c2[B] = {0};
        late_reverb_process((const float (*)[B])z, a, c2);
        for (uint32_t n = 0; n < B; n++) { el += a[n] * a[n]; er += c2[n] * c2[n]; }
        memcpy(&wl[fill], a, sizeof(a)); memcpy(&wr[fill], c2, sizeof(a)); fill += B;
        if (fill == W) {
            fill = 0;
            for (int k = 0; k < 4; k++) for (int m = 0; m < 9; m++) {          // 1/3 八度內取 9 個頻點
                double w = 2 * M_PI * round(fr[k] * pow(2, (m - 4) / 24.0) * W / fs) / W, lr = 0, li = 0, rr = 0, ri = 0;
                for (int n = 0; n < W; n++) { double win = 0.5 - 0.5 * cos(2 * M_PI * n / W), c = cos(w * n) * win, s = sin(w * n) * win; lr += wl[n] * c; li -= wl[n] * s; rr += wr[n] * c; ri -= wr[n] * s; }
                cr[k] += lr * rr + li * ri; pl[k] += lr * lr + li * li; pr[k] += rr * rr + ri * ri;
            }
        }
    }
    int ok = 1; printf("     雙耳相干度 ");
    for (int k = 0; k < 4; k++) { double g = cr[k] / sqrt(pl[k] * pr[k]); printf("%.0fHz=%.2f(KEMAR %.2f) ", fr[k], g, th[k]); if (fabs(g - th[k]) > 0.12) ok = 0; }
    printf("\n"); CHECK(ok, "相干度符合擴散場目標 (容許 ±0.12)");
    double nb = 0; for (int k = 0; k < 4; k++) nb = fmax(nb, fabs(10 * log10(pl[k] / pr[k])));
    CHECK(fabs(10 * log10(el / er)) < 0.3, "左右耳全頻段能量差 %.2f dB (1/3 八度最大 %.2f dB)", 10 * log10(el / er), nb);
}

// 不同取樣率之間的轉換：頻率 f、振幅 0.5 的正弦波，回傳輸出樣本數 (只取左聲道)
static float s_conv[400000];
static int convert(uint32_t fi, uint32_t fo, bool track, float corr, double f, uint32_t *most)
{
    static float in[RC_MAX_IN][2], out[RC_MAX_OUT + 1U][2];
    const uint32_t c = rc_chunk(fi);
    int n = 0; double ph = 0;
    rc_config(fi, fo, track); rc_set_corr(corr);
    out[RC_MAX_OUT][0] = 123.0f;
    for (uint32_t i = 0; i < fi / c / 4U; i++) {
        for (uint32_t k = 0; k < c; k++) { in[k][0] = (float)(0.5 * sin(ph)); in[k][1] = -in[k][0]; ph += 2 * M_PI * f / fi; if (ph > 2 * M_PI) ph -= 2 * M_PI; }
        const uint32_t m = rc_process((const float (*)[2])in, c, out);
        if (m > *most) *most = m;
        for (uint32_t k = 0; k < m; k++) { if (out[k][0] != -out[k][1]) s_fail++; s_conv[n++] = out[k][0]; }
    }
    if (out[RC_MAX_OUT][0] != 123.0f) s_fail++;
    return n;
}

static void test_rate_conv(void)
{
    printf("3. 取樣率轉換與時脈追蹤\n");
    rc_init();
    double worst = 1e9, flat = 0, ratio = 0; uint32_t most = 0;
    for (uint32_t a = 0; a < RC_RATES; a++) for (uint32_t b = 0; b < RC_RATES; b++) for (int t = 0; t < 2; t++) {
        const uint32_t fi = rc_rates[a], fo = rc_rates[b]; const float corr = t ? 0.000237f : 0.0f;
        if (a == b && !t) { rc_config(fi, fo, false); if (!rc_bypassed()) s_fail++; continue; }
        const double hz[3] = { 997, 10007, 19001 };
        for (int k = 0; k < 3; k++) {
            const int n = convert(fi, fo, t, corr, hz[k], &most), skip = (int)fo / 50, len = n - skip;
            const double w = 2 * M_PI * hz[k] * (1.0 + (double)corr) / fo;
            worst = fmin(worst, sine_snr(s_conv + skip, len, w));
            double e = 0; for (int i = skip; i < n; i++) e += s_conv[i] * s_conv[i];
            if (k < 2) flat = fmax(flat, fabs(10 * log10(e / len / 0.125)));
            ratio = fmax(ratio, fabs((double)n / (fi / rc_chunk(fi) / 4U * rc_chunk(fi)) * fi / fo * (1.0 + (double)corr) - 1.0) * n);
        }
    }
    CHECK(worst > 98, "8 x 8 種取樣率 (固定與追蹤時脈)：最差 SNR %.1f dB", worst);        // 含 20 kHz 以上的殘餘
    CHECK(flat < 0.01 && ratio < 5 && most <= RC_MAX_OUT, "10 kHz 以下增益誤差 %.4f dB，長度誤差 %.1f 幀，單次最多輸出 %u 幀", flat, ratio, (unsigned)most);
    // 輸出取樣率的設定：自動、2 倍、4 倍 (不超過同系列的最高取樣率)、固定
    static const uint32_t want[RC_RATES][3] = {
        { 44100, 88200, 176400 }, { 48000, 96000, 192000 }, { 88200, 176400, 352800 }, { 96000, 192000, 384000 },
        { 176400, 352800, 352800 }, { 192000, 384000, 384000 }, { 352800, 352800, 352800 }, { 384000, 384000, 384000 } };
    int wrong = 0;
    for (uint32_t a = 0; a < RC_RATES; a++) {
        for (uint32_t s = 0; s < RC_OUT_SETTINGS; s++) wrong += rc_output_rate(s, rc_rates[a]) != (s < RC_OUT_FIXED ? want[a][s] : rc_rates[s - RC_OUT_FIXED]);
        wrong += rc_output_rate(RC_OUT_SETTINGS, rc_rates[a]) != rc_rates[a];
    }
    CHECK(wrong == 0, "輸出取樣率的設定：%u 種來源 x %u 種設定", (unsigned)RC_RATES, (unsigned)RC_OUT_SETTINGS);
    // 超過輸出上限的頻率不可折回 20 kHz 以下
    double alias = 0;
    for (double f = 28500; f < 191000; f += 3300) { if (fabs(f - 48000 * round(f / 48000)) > 20000) continue; const int n = convert(384000, 48000, false, 0, f, &most); for (int i = 1000; i < n; i++) alias = fmax(alias, fabs(s_conv[i])); }
    CHECK(alias < 0.5 * 2e-6, "384 -> 48 kHz：會折回 20 kHz 以下的聲音衰減 %.0f dB", 20 * log10(alias / 0.5));

    // 兩種追蹤方式：在板子上重取樣，或請電腦調整傳送速度 (都以 mult 倍的取樣率測試)
    const double ppm[4] = {-800, -60, 120, 800};
    for (int k = 0; k < 8; k++) {
        const bool host = k >= 4; const double err = ppm[k % 4] * 1e-6; const int mult = host ? 8 : 1;
        const double target = host ? 1536 : RING_BUF_PREFILL_FRAMES, cap = host ? RING_BUF_WORDS / 2 : RING_BUF_WORDS / AUDIO_IN_CHANNELS;
        drift_t d; drift_reset(&d, (float)target);
        double ring = target, lo = 1e9, hi = 0, acc = 0;
        for (int b = 0; b < 375 * 240; b++) {
            drift_update(&d, (uint32_t)ring);
            // 板子播放一個區塊的期間，電腦送入的幀數
            acc += host ? B * mult * (1.0 + err) * (1.0 - (double)d.corr) : B * (1.0 + err) / (1.0 + (double)d.corr);
            const double in = floor(acc / (6 * mult)) * 6 * mult; acc -= in; ring += in - B * mult;
            if (b > 375 * 3) { lo = fmin(lo, ring); hi = fmax(hi, ring); }
        }
        CHECK(lo > B * mult / 4 && hi < cap - 48 && fabs((double)d.corr - err) < 20e-6,
              "時脈差 %+.0f ppm，%s：補償 %+.0f ppm，水位 %.0f ~ %.0f (容量 %.0f)", err * 1e6, host ? "電腦調整" : "重取樣", d.corr * 1e6, lo, hi, cap);
    }
}

static void test_ring(void)
{
    printf("   環形緩衝區\n");
    static ring_t r; static int32_t in[700 * 12], out[4200 * 12];
    int bad = 0;
    for (int f = 0; f < 6; f++) {
        const uint32_t w = f & 1 ? 2 : 12, cap = RING_BUF_WORDS / w;
        ring_close(&r); if (!ring_closed(&r)) bad++;
        ring_write(&r, in, w, 10); if (ring_level(&r)) bad++;            // 更換格式中：丟棄
        ring_open(&r, w);
        ring_write(&r, in, w == 2 ? 12 : 2, 10); if (ring_level(&r)) bad++;    // 寬度不符：丟棄
        uint32_t wr = 0, rd = 0, over = atomic_load(&r.overruns);
        for (int i = 0; i < 20000; i++) {
            uint32_t n = (uint32_t)rand() % 60U, m = (uint32_t)rand() % 60U, space = cap - (wr - rd);
            for (uint32_t k = 0; k < n * w; k++) in[k] = (int32_t)(wr * w + k);
            ring_write(&r, in, w, n);
            if (n > space) { over++; n = space; }
            wr += n;
            if (ring_level(&r) != wr - rd || atomic_load(&r.overruns) != over) bad++;
            const uint32_t got = ring_read(&r, out, m), want = m < wr - rd ? m : wr - rd;
            if (got != want) bad++;
            for (uint32_t k = 0; k < m * w; k++) if (out[k] != (k < got * w ? (int32_t)(rd * w + k) : 0)) bad++;
            rd += got;
            if (i % 1000 == 999) { ring_flush(&r); rd = wr; if (ring_level(&r)) bad++; }
        }
    }
    CHECK(bad == 0, "12 與 2 聲道，跨越結尾、寫滿、讀空、更換格式：%d 個錯誤", bad);
}

static int32_t s_in[B][AUDIO_IN_CHANNELS];
static float s_l[B], s_r[B];
static void run_silence(int blocks) { memset(s_in, 0, sizeof(s_in)); for (int i = 0; i < blocks; i++) hrtf_engine_process(s_in, s_l, s_r); }
static void settle(void) { for (int i = 0; i < 24; i++) { hrtf_engine_service(); run_silence(1); } run_silence(600); }

static void engine_ir(int ch, float *l, float *r, int blocks)
{
    for (int b = 0; b < blocks; b++) {
        memset(s_in, 0, sizeof(s_in));
        if (b == 0) s_in[0][ch] = to_i32(0.5);
        hrtf_engine_process(s_in, &l[b * B], &r[b * B]);
    }
    for (int i = 0; i < blocks * (int)B; i++) { l[i] *= 4.0f; r[i] *= 4.0f; }       // 補回 0.5 輸入與 -6 dB headroom
}

static double tone_db(const float *x, int n, double hz)
{
    double re = 0, im = 0;
    for (int i = 0; i < n; i++) { re += x[i] * cos(2 * M_PI * hz / 48000 * i); im -= x[i] * sin(2 * M_PI * hz / 48000 * i); }
    return 10 * log10(re * re + im * im + 1e-20);
}

// 中間聲音修正：以噪音量測單一頻率的增益
static double center_gain(const center_eq_info_t *info, float hz, float left_only, float *side_db)
{
    static float l[B], r[B];
    center_eq_config(48000, info, 1.0f); center_eq_reset();
    double c[2] = {0}, s[2] = {0}, in = 0, c2 = 0, s2 = 0; long n = 0;
    for (int b = 0; b < 4000; b++) {
        for (uint32_t i = 0; i < B; i++, n++) {
            const double x = 0.1 * sin(2 * M_PI * hz / 48000 * n), y = left_only * 0.1 * sin(2 * M_PI * hz * 1.03 / 48000 * n);    // 共同成分與只在左邊的成分
            l[i] = (float)(x + y); r[i] = (float)x;
        }
        center_eq_process(l, r);
        if (b < 2000) continue;
        for (uint32_t i = 0; i < B; i++) {
            const double w = 2 * M_PI * hz / 48000 * (double)(n - B + i), v = w * 1.03;
            c[0] += r[i] * cos(w); s[0] += r[i] * sin(w); in += 0.1 * sin(w) * sin(w);
            c2 += l[i] * cos(v); s2 += l[i] * sin(v); c[1] += r[i] * cos(v); s[1] += r[i] * sin(v);
        }
    }
    if (side_db) *side_db = (float)(10 * log10((c[1] * c[1] + s[1] * s[1] + 1e-12) / (c2 * c2 + s2 * s2)));        // 只在左邊的聲音漏到右聲道的量
    return 20 * log10(hypot(c[0], s[0]) / in);
}

static void test_center(void)
{
    printf("4. 中間聲音修正\n");
    const center_eq_info_t on = { 800, -2.7f, 2500, 2.0f, 5.5f }, off = { 800, 0, 2500, 2.0f, 0 };
    const double g0 = center_gain(&on, 60, 0, NULL), g1 = center_gain(&on, 2500, 0, NULL);
    CHECK(fabs(g0 + 2.7) < 0.15 && fabs(g1 - 5.3) < 0.4, "左右相同：60 Hz %+.2f dB、2.5 kHz %+.2f dB", g0, g1);
    float leak;
    const double g2 = center_gain(&on, 2500, 1.0f, &leak);
    CHECK(g2 > 3.0 && leak < -30, "加上同音量、只在左邊的聲音：中間仍修正 %+.2f dB，左邊的聲音漏到右聲道 %.0f dB", g2, leak);
    static float l[B], r[B], x[B], y[B]; double e = 0;
    center_eq_config(48000, &on, 1.0f); center_eq_reset();
    for (int b = 0; b < 500; b++) { for (uint32_t i = 0; i < B; i++) { l[i] = x[i] = rnd(); r[i] = 0; } center_eq_process(l, r); for (uint32_t i = 0; i < B; i++) e = fmax(e, fmax(fabs(l[i] - x[i]), fabs(r[i]))); }
    CHECK(e < 1e-12, "只有左聲道時完全不變 (最大差異 %.1e)", e);
    for (int b = 0; b < 500; b++) { for (uint32_t i = 0; i < B; i++) { l[i] = x[i] = rnd(); r[i] = y[i] = -x[i]; } center_eq_process(l, r); for (uint32_t i = 0; b > 400 && i < B; i++) e = fmax(e, fmax(fabs(l[i] - x[i]), fabs(r[i] - y[i]))); }
    CHECK(e < 1e-6, "左右反相時不修正 (最大差異 %.1e)", e);
    CHECK(fabs(center_gain(&off, 2500, 0, NULL)) < 1e-3, "增益為 0 dB 時不變");
}

static void st_settle(float w, float b, float t, float g) { for (int i = 0; i < 3000; i++) st_update(w, b, t, g); }

// 送入正弦波，回傳左聲道增益 (dB)；r 為右聲道相對左聲道的音量，snr 為輸出的失真與雜訊比
static double st_gain(uint32_t fs, double hz, float r, double *snr)
{
    enum { N = 64 };
    const int skip = (int)(fs / N), blocks = (int)(fs / 4 / N);
    static float keep[384000 / 4]; float x[N][2]; double e = 0; int k = 0;
    const double w = 2 * M_PI * hz / fs;
    for (int b = 0, i = 0; b < skip + blocks; b++) {
        for (int n = 0; n < N; n++, i++) { x[n][0] = (float)(0.25 * sin(w * i)); x[n][1] = r * x[n][0]; }
        st_process(x, N);
        for (int n = 0; b >= skip && n < N; n++) { keep[k++] = x[n][0]; e += x[n][0] * (double)x[n][0]; }
    }
    if (snr) *snr = sine_snr(keep, k, w);
    return 10 * log10(e / k / (0.25 * 0.25 / 2) + 1e-30);
}

static void test_stereo(void)
{
    printf("5. 立體聲模式的寬度與音調\n");
    static const uint32_t rate[] = { 44100, 48000, 96000, 192000, 384000 };
    st_reset(48000); CHECK(!st_update(1, 0, 0, 0), "預設值：不處理");
    for (unsigned i = 0; i < 5; i++) {
        const uint32_t fs = rate[i]; double s0, s1, s2;
        st_reset(fs); st_settle(1, 6, -6, 0);
        const double lo = st_gain(fs, 25, 1, &s0), mid = st_gain(fs, 900, 1, &s1), hi = st_gain(fs, 19000, 1, &s2);
        const double a = st_gain(fs, 110, 1, NULL), b = st_gain(fs, 6000, 1, NULL);
        CHECK(fabs(lo - 6) < 0.1 && fabs(mid) < 0.15 && fabs(hi + 6) < 0.25 && fabs(a - 3) < 0.1 && fabs(b + 3) < 0.1, "%6u Hz 低音 +6 / 高音 -6：25 Hz %+.2f、110 Hz %+.2f、900 Hz %+.2f、6 kHz %+.2f、19 kHz %+.2f dB", fs, lo, a, mid, b, hi);
        CHECK(s0 > 110 && s1 > 118 && s2 > 118, "         運算雜訊：25 Hz %.0f、900 Hz %.0f、19 kHz %.0f dB", s0, s1, s2);
        st_reset(fs); st_settle(1.5f, 0, 0, 0);
        const double m = st_gain(fs, 2000, 1, NULL), d = st_gain(fs, 2000, -1, NULL), l = st_gain(fs, 15, -1, NULL);
        CHECK(fabs(d - m - 20 * log10(1.5)) < 0.1 && fabs(l) < 0.15, "         寬度 150%%：左右差異相對中間 %+.2f dB，15 Hz 不變 (%+.2f dB)", d - m, l);
    }
    st_reset(192000); st_settle(1, 0, 0, 3); const double g3 = st_gain(192000, 1000, 1, NULL); st_settle(1, 0, 0, 6); const double g6 = st_gain(192000, 1000, 1, NULL);
    CHECK(fabs(g3 - 3) < 0.01 && fabs(g6 - 6) < 0.01, "數位增益 +3 / +6 dB：%+.2f / %+.2f dB", g3, g6);

    // 播放中由直通切換到各種設定再切回：不產生跳動，回到預設值後停止處理，輸出等於輸入
    enum { N = 256 };
    static float x[N][2], in[N][2]; static int32_t pcm[N][2];
    float last = 0, jump = 0, diff = 0; int off = -1;
    st_reset(384000);
    for (int b = 0, i = 0; b < 4000; b++) {
        const int part = b / 1000; const bool up = b % 1000 >= 100 && b % 1000 < 600;
        const bool run = up ? st_update(part == 0 ? 1.5f : 1, part == 0 ? 6 : 0, part == 0 ? 6 : 0, part == 1 ? 6 : part == 2 ? 3 : 0) : st_update(1, 0, 0, 0);
        for (int n = 0; n < N; n++, i++) { in[n][0] = in[n][1] = x[n][0] = x[n][1] = (float)(0.45 * sin(2 * M_PI * 50 * i / 384000.0)); }
        if (run) { st_process(x, N); st_limit(x, N, 1.0f); }
        else { for (int n = 0; n < N; n++) pcm[n][0] = pcm[n][1] = to_i32(x[n][0]); if (part & 1) st_keep(pcm, N, false); else st_keep(x, N, true); if (b > 600 && off < 0) off = b; }
        for (int n = 0; n < N; n++) { jump = fmaxf(jump, fabsf(x[n][0] - last)); last = x[n][0]; if (!run) diff = fmaxf(diff, fabsf(x[n][0] - in[n][0])); }
    }
    const double own = 0.45 * 2 * 2 * M_PI * 50 / 384000;
    CHECK(jump < own * 1.6 && off > 600 && diff == 0, "切換途中相鄰樣本最大差 %.5f (最大音量的正弦本身 %.5f)，%.2f 秒後回到直通", jump, own, (off - 600) * N / 384000.0);

    // 已壓到滿刻度的音樂 (削平的低頻加高頻)：任何設定都不超過上限；沒有超過時不改變音量
    static const float set[][4] = { {1.5f,6,6,6}, {0.5f,6,6,3}, {1,6,0,0}, {1,0,6,0}, {1.15f,2,-1,0}, {1,-6,-6,0}, {1.5f,0,0,6}, {1,0,0,6}, {1,0,0,3} };
    for (int c0 = 0; c0 < 2; c0++) {
        const float ceiling = c0 ? 0.7079f : 1.0f; float worst = 0, low = 1; int at = 0;
        for (unsigned k = 0; k < 9; k++) for (unsigned i = 0; i < 5; i += 2) {
            st_reset(rate[i]); st_settle(set[k][0], set[k][1], set[k][2], set[k][3]);
            float z[4] = {0}; const float al = 1 - expf(-2 * (float)M_PI * 300 / rate[i]), ah = 1 - expf(-2 * (float)M_PI * 9000 / rate[i]);
            const int m = 32 << (i == 0 ? 0 : i == 2 ? 1 : 3);
            for (int b = 0; b < 4000; b++) {
                for (int n = 0; n < m; n++) for (int c = 0; c < 2; c++) { const float r = rnd() * sqrtf(rate[i] / 48000.0f); z[c] += al * (r - z[c]); z[2 + c] += ah * (r - z[2 + c]); x[n][c] = fmaxf(-1, fminf(1, 14 * z[c] + 1.2f * z[2 + c])); }
                st_process(x, m); low = fminf(low, st_limit(x, m, ceiling));
                for (int n = 0; n < m; n++) for (int c = 0; c < 2; c++) { const float y = fabsf(x[n][c]); if (y > worst) { worst = y; at = (int)k; } }
            }
        }
        CHECK(worst <= ceiling * 1.00001f && low < 0.5f, "上限 %.2f：輸出峰值最高 %.4f (設定 %d)，最多壓低 %.1f dB", ceiling, worst, at, 20 * log10f(low));
    }
    // 限幅中的正弦：增益平穩，失真很小
    st_reset(48000); st_settle(1, 0, 0, 6);
    static float keep[48000]; float loud = 0, low = 1;
    for (int b = 0, i = 0, k = 0; b < 1500 + 1500; b++) {
        for (int n = 0; n < 32; n++, i++) x[n][0] = x[n][1] = (float)(0.9 * sin(2 * M_PI * 1000.5 * i / 48000.0));
        st_process(x, 32); const float g = st_limit(x, 32, 1.0f);
        if (b >= 1500) { low = fminf(low, g); for (int n = 0; n < 32; n++) { loud = fmaxf(loud, fabsf(x[n][0])); keep[k++] = x[n][0]; } }
    }
    const double thd = sine_snr(keep, 48000, 2 * M_PI * 1000.5 / 48000);
    CHECK(thd > 45 && loud <= 1.00001f, "+6 dB 把 1 kHz 推到滿刻度：峰值 %.3f，壓低 %.1f dB，失真 %.0f dB", loud, 20 * log10f(low), -thd);
}

static void test_tuning(void)
{
    printf("6. 房間與立體聲各自的調整值\n");
    hrtf_params_t p; hrtf_params_default(&p); room_tuning_reset_all();
    room_tuning_select(&p, HRTF_ROOM_HALL); p.bass_db = 2; p.center_db = -4;
    room_tuning_set_layout(&p, HRTF_LAYOUT_STEREO);
    CHECK(p.layout == HRTF_LAYOUT_STEREO && p.width == 1 && p.bass_db == 0 && p.treble_db == 0 && p.center_db == -4, "大廳切到立體聲：寬度與音調為預設值，其餘不變");
    p.width = 1.3f; p.treble_db = 3; room_tuning_select(&p, HRTF_ROOM_CINEMA);
    CHECK(p.width == 1.3f && p.treble_db == 3 && p.lfe_db == 10, "立體聲中換房間：寬度與音調不變");
    room_tuning_set_layout(&p, HRTF_LAYOUT_714); CHECK(p.width == 1 && p.treble_db == -1.5f && p.lfe_db == 10, "回到 7.1.4：影院的值");
    room_tuning_select(&p, HRTF_ROOM_HALL); CHECK(p.width == 1.15f && p.bass_db == 2 && p.center_db == -4 && p.treble_db == -1, "大廳調整過的值仍在");
    room_tuning_t t[ROOM_TUNING_SETS]; room_tuning_export(t); room_tuning_reset_all(); room_tuning_import(t);
    room_tuning_set_layout(&p, HRTF_LAYOUT_AIRPLAY); CHECK(p.width == 1.15f, "切到 AirPlay 不換值");
    room_tuning_set_layout(&p, HRTF_LAYOUT_STEREO); CHECK(p.width == 1.3f && p.treble_db == 3 && p.bass_db == 0, "立體聲的值存檔後讀回");
    hrtf_params_t w; hrtf_params_default(&w); volatile float v = w.width; v += 0.05f; v -= 0.05f; w.width = w.ambience = v; hrtf_params_clamp(&w);
    CHECK(v != 1.0f && w.width == 1.0f && w.ambience == 1.0f, "寬度加減 5%% 後的 %.8f 視為 100%%", v);
    p.head_cm = 60; room_tuning_reset(&p); CHECK(p.width == 1 && p.treble_db == 0 && p.head_cm == 60 && p.center_db == -4, "立體聲重設：只重設三項");
    room_tuning_reset_all();
}

static void test_engine(const uint8_t *blob, size_t len, const char *dump)
{
    printf("7. HRTF 引擎\n");
    CHECK(hrtf_engine_init(blob, len, 48000), "BRIR 資料載入與初始化");
    hrtf_params_t p; hrtf_params_default(&p);

    // 無房間：左右鏡像對稱與 ITD
    p.room = HRTF_ROOM_OFF; hrtf_engine_set_params(&p); settle();
    static float a[2][32 * B], b[2][32 * B];
    engine_ir(AUDIO_CH_FL, a[0], a[1], 32); run_silence(60); engine_ir(AUDIO_CH_FR, b[0], b[1], 32);
    double d = 0; for (int i = 0; i < 32 * (int)B; i++) d = fmax(d, fmax(fabs(a[0][i] - b[1][i]), fabs(a[1][i] - b[0][i])));
    CHECK(d < 1e-4, "FL / FR 左右鏡像最大差異 %.1e", d);
    hrtf_meters_t m; hrtf_engine_read_meters(&m);
    CHECK(m.active_taps == 512, "無房間時自動縮短為 %u taps", (unsigned)m.active_taps);

    // 7.1：側環繞、後環繞鏡像對稱，且能切回 5.1
    p.layout = HRTF_LAYOUT_71; hrtf_engine_set_params(&p); settle();
    static const int pair[3][2] = { { AUDIO_CH_FL, AUDIO_CH_FR }, { AUDIO_CH_SL, AUDIO_CH_SR }, { AUDIO_CH_BL, AUDIO_CH_BR } };
    double er71[3];
    d = 0;
    for (int k = 0; k < 3; k++) {
        run_silence(60); engine_ir(pair[k][0], a[0], a[1], 32); run_silence(60); engine_ir(pair[k][1], b[0], b[1], 32);
        er71[k] = 0;
        for (int i = 0; i < 32 * (int)B; i++) { d = fmax(d, fmax(fabs(a[0][i] - b[1][i]), fabs(a[1][i] - b[0][i]))); er71[k] += a[0][i] * a[0][i] + a[1][i] * a[1][i]; }
    }
    CHECK(d < 1e-4, "7.1 前 / 側 / 後三對聲道左右鏡像最大差異 %.1e", d);
    CHECK(er71[1] > 0.3 && er71[1] < 3 && er71[2] > 0.3 && er71[2] < 3, "7.1 各對聲道能量：前 %.2f、側 %.2f、後 %.2f", er71[0], er71[1], er71[2]);
    p.layout = HRTF_LAYOUT_51; hrtf_engine_set_params(&p); settle();
    engine_ir(AUDIO_CH_SL, a[0], a[1], 32);
    double e51 = 0; for (int i = 0; i < 32 * (int)B; i++) e51 += a[0][i] * a[0][i] + a[1][i] * a[1][i];
    CHECK(fabs(e51 - er71[1]) > 1e-4 && e51 > 0.3, "切回 5.1 後 SL 改用 110 度濾波 (能量 %.2f)", e51);

    // 7.1.4：天花板聲道有自己的濾波器，左右鏡像；前方聲道與 7.1 完全相同；bypass 時以 -3 dB 併入同側聲道
    static const int top[4][2] = { { AUDIO_CH_TFL, AUDIO_CH_FL }, { AUDIO_CH_TFR, AUDIO_CH_FR }, { AUDIO_CH_TBL, AUDIO_CH_BL }, { AUDIO_CH_TBR, AUDIO_CH_BR } };
    static float hold[AUDIO_IN_CHANNELS], t[4][2][32 * B]; int own = 1;
    p.layout = HRTF_LAYOUT_714; hrtf_engine_set_params(&p); settle();
    double et[4];
    for (int k = 0; k < 4; k++) {
        run_silence(60); hrtf_engine_read_input_hold(hold);
        engine_ir(top[k][0], t[k][0], t[k][1], 32); hrtf_engine_read_input_hold(hold);
        for (int c = 0; c < (int)AUDIO_IN_CHANNELS; c++) own &= (hold[c] > 0.4f) == (c == top[k][0]);
        et[k] = 0; for (int i = 0; i < 32 * (int)B; i++) et[k] += t[k][0][i] * t[k][0][i] + t[k][1][i] * t[k][1][i];
    }
    d = 0; for (int k = 0; k < 4; k += 2) for (int i = 0; i < 32 * (int)B; i++) d = fmax(d, fmax(fabs(t[k][0][i] - t[k + 1][1][i]), fabs(t[k][1][i] - t[k + 1][0][i])));
    CHECK(d < 1e-4 && own && et[0] > 0.3 && et[0] < 3 && et[2] > 0.3 && et[2] < 3, "7.1.4 天花板聲道左右鏡像最大差異 %.1e，能量前 %.2f、後 %.2f，電平各自獨立", d, et[0], et[2]);
    run_silence(60); engine_ir(AUDIO_CH_FL, a[0], a[1], 32);
    double diff = 0; for (int i = 0; i < 32 * (int)B; i++) diff += pow(t[0][0][i] - 0.7071 * a[0][i], 2);
    CHECK(diff > 0.05, "天花板前左與前左的濾波器不同 (差異能量 %.2f)", diff);
    p.room = HRTF_ROOM_STUDIO; d = 0;
    for (int k = 0; k < 2; k++) {                       // 0：7.1，1：7.1.4
        p.layout = k ? HRTF_LAYOUT_714 : HRTF_LAYOUT_71; hrtf_engine_set_params(&p); settle();
        engine_ir(AUDIO_CH_FC, k ? b[0] : a[0], k ? b[1] : a[1], 32);
    }
    for (int e = 0; e < 2; e++) for (int i = 0; i < 32 * (int)B; i++) d = fmax(d, fabs(a[e][i] - b[e][i]));
    CHECK(d < 1e-6, "有房間時，前方聲道在 7.1 與 7.1.4 的響應相同 (差 %.1e)", d);
    p.room = HRTF_ROOM_OFF; p.bypass = true; hrtf_engine_set_params(&p); settle(); d = 0;
    for (int k = 0; k < 4; k++) {
        run_silence(60); engine_ir(top[k][1], b[0], b[1], 32); run_silence(60); engine_ir(top[k][0], a[0], a[1], 32);
        for (int e = 0; e < 2; e++) for (int i = 0; i < 32 * (int)B; i++) d = fmax(d, fabs(a[e][i] - 0.70710678 * b[e][i]));
    }
    CHECK(d < 1e-6, "BYPASS：天花板聲道以 -3 dB 併入同側聲道，最大差異 %.1e", d);

    // BYPASS：只剩固定延遲的降混，所有設定都不影響；切換設定時濾波器仍會更新；切回後與從未 BYPASS 相同
    {
        static float ref[2][32 * B]; hrtf_params_t q = p; double worst = 0, tail = 0; int nz = 0, at = -1;
        static const float want[AUDIO_IN_CHANNELS][2] = { {1, 0}, {0, 1}, {.70710678f, .70710678f}, {1.41421356f, 1.41421356f}, {.70710678f, 0}, {0, .70710678f},
                                                          {.70710678f, 0}, {0, .70710678f}, {.70710678f, 0}, {0, .70710678f}, {.5f, 0}, {0, .5f} };
        q.room = HRTF_ROOM_HALL; q.profile = HRTF_PROFILE_LARGE_EAR; q.bass_db = 6; q.treble_db = -6; q.width = 1.5f; q.center_db = -12; q.surround_db = 6; q.lfe_db = 10; q.ambience = 1.5f;
        hrtf_engine_set_params(&q); settle();
        for (int c = 0; c < (int)AUDIO_IN_CHANNELS; c++) {
            engine_ir(c, a[0], a[1], 32);
            for (int e = 0; e < 2; e++) for (int i = 0; i < 32 * (int)B; i++) if (fabsf(a[e][i]) > 1e-7f) { nz++; if (at < 0) at = i; if (i != at) nz += 1000; worst = fmax(worst, fabs(a[e][i] - want[c][e])); }
        }
        hrtf_engine_read_meters(&m);
        CHECK(nz == 14 && worst < 1e-6 && m.active_taps == 0, "BYPASS：每個聲道只剩一個延遲 %d 樣本的脈衝，降混比例誤差 %.1e，音調、寬度、聲道音量與房間都不套用", at, worst);
        q.bypass = false; hrtf_engine_set_params(&q); run_silence(12);
        for (int blk = 0; blk < 200; blk++) { hrtf_engine_process(s_in, s_l, s_r); for (uint32_t i = 0; i < B; i++) tail = fmax(tail, fmax(fabs(s_l[i]), fabs(s_r[i]))); }
        engine_ir(AUDIO_CH_FL, a[0], a[1], 32); hrtf_engine_init(blob, len, 48000); settle(); engine_ir(AUDIO_CH_FL, ref[0], ref[1], 32); worst = 0;
        for (int e = 0; e < 2; e++) for (int i = 0; i < 8 * (int)B; i++) worst = fmax(worst, fabs(a[e][i] - ref[e][i]));
        CHECK(tail < 1e-6 && worst < 1e-4, "離開 BYPASS：沒有殘留的聲音 (%.1e)，響應與重新開機後相同 (差 %.1e)", tail, worst);
    }
    // 數位增益：HRTF 的輸出變大，超過滿刻度時由限幅器壓低；BYPASS 不受影響
    {
        double worst[2] = {0}; float pk = 0;
        for (int byp = 0; byp < 2; byp++) {
            hrtf_params_t q = p; q.bypass = byp; hrtf_engine_set_boost(0); hrtf_engine_set_params(&q); settle(); engine_ir(AUDIO_CH_FL, a[0], a[1], 32); run_silence(60);
            hrtf_engine_set_boost(6); run_silence(2); engine_ir(AUDIO_CH_FL, b[0], b[1], 32);
            const float want = byp ? 1.0f : powf(10, 0.3f);
            for (int e = 0; e < 2; e++) for (int i = 0; i < 32 * (int)B; i++) worst[byp] = fmax(worst[byp], fabs(b[e][i] - want * a[e][i]));
            run_silence(60);
        }
        hrtf_params_t q = p; q.bypass = false; hrtf_engine_set_params(&q); settle();
        for (int blk = 0; blk < 400; blk++) {
            for (uint32_t n = 0; n < B; n++) for (int c = 0; c < 2; c++) s_in[n][c] = to_i32(rnd() > 0 ? 0.99 : -0.99);
            hrtf_engine_process(s_in, s_l, s_r); for (uint32_t i = 0; i < B; i++) pk = fmaxf(pk, fmaxf(fabsf(s_l[i]), fabsf(s_r[i])));
        }
        hrtf_engine_set_boost(0); run_silence(600); center_eq_reset(); hrtf_engine_read_meters(&m);     // 靜音時會保留中間聲音的比例，不影響後面的測試

        CHECK(worst[0] < 1e-4 && worst[1] < 1e-7 && pk < 0.95f, "數位增益 +6 dB：HRTF 剛好放大 (差 %.1e)，BYPASS 不變 (差 %.1e)，滿載輸入的峰值 %.3f", worst[0], worst[1], pk);
    }
    p.bypass = false;

    // 前方高度：只改變前方三聲道在 7 kHz 附近的直達音
    p.layout = HRTF_LAYOUT_71; double g7[2][2], g1[2];
    for (int k = 0; k < 2; k++) {
        p.height_db = k ? -6.0f : 0.0f; hrtf_engine_set_params(&p); settle();
        for (int c = 0; c < 2; c++) { run_silence(60); engine_ir(c ? AUDIO_CH_SL : AUDIO_CH_FC, a[0], a[1], 32); g7[k][c] = tone_db(a[0], 32 * B, 7000); if (!c) g1[k] = tone_db(a[0], 32 * B, 1000); }
    }
    p.height_db = 0;
    CHECK(fabs(g7[1][0] - g7[0][0] + 6) < 0.2 && fabs(g1[1] - g1[0]) < 0.1 && fabs(g7[1][1] - g7[0][1]) < 1e-3,
          "前方高度 -6 dB：FC 在 7 kHz 變化 %.2f dB、1 kHz %.2f dB，SL 不變", g7[1][0] - g7[0][0], g1[1] - g1[0]);

    // AirPlay：只用前方兩個聲道，結果與 5.1 的 FL / FR 相同；其他聲道的資料不會進入運算
    d = 0;
    for (int k = 0; k < 2; k++) {
        p.layout = HRTF_LAYOUT_51; hrtf_engine_set_params(&p); settle();
        engine_ir(pair[0][k], a[0], a[1], 32);
        p.layout = HRTF_LAYOUT_AIRPLAY; hrtf_engine_set_params(&p); settle();
        engine_ir(pair[0][k], b[0], b[1], 32);
        for (int e = 0; e < 2; e++) for (int i = 0; i < 32 * (int)B; i++) d = fmax(d, fabs(a[e][i] - b[e][i]));
    }
    run_silence(60); engine_ir(AUDIO_CH_FC, a[0], a[1], 32);
    double e_fc = 0; for (int i = 0; i < 32 * (int)B; i++) e_fc += a[0][i] * a[0][i] + a[1][i] * a[1][i];
    CHECK(d < 1e-4 && e_fc < 1e-9, "AirPlay 立體聲與 5.1 前方聲道最大差異 %.1e，中央聲道能量 %.1e", d, e_fc);

    // 各種濾波器：左右對稱、響度一致 (7.1，含房間)
    p.layout = HRTF_LAYOUT_71;
    double sym = 0, emin = 1e9, emax = 0;
    for (int f = 0; f < HRTF_PROFILE_COUNT; f++) {
        p.profile = (uint8_t)f; p.room = HRTF_ROOM_OFF; hrtf_engine_set_params(&p); settle();
        double e = 0;
        for (int k = 0; k < 3; k++) {
            run_silence(60); engine_ir(pair[k][0], a[0], a[1], 32); run_silence(60); engine_ir(pair[k][1], b[0], b[1], 32);
            for (int i = 0; i < 32 * (int)B; i++) {
                sym = fmax(sym, fmax(fabs(a[0][i] - b[1][i]), fabs(a[1][i] - b[0][i])));
                e += a[0][i] * a[0][i] + a[1][i] * a[1][i];
            }
        }
        emin = fmin(emin, e); emax = fmax(emax, e);
        printf("     %-9s 能量 %.2f\n", hrtf_profile_name((uint32_t)f), e / 3);
    }
    CHECK(sym < 1e-4, "各種濾波器左右鏡像最大差異 %.1e", sym);
    CHECK(emax / emin < 4, "各種濾波器能量差 %.1f dB", 10 * log10(emax / emin));
    hrtf_params_default(&p); hrtf_engine_set_params(&p); settle();

    // 換組無爆音：1 kHz 正弦持續播放，逐一切換所有設定
    double phase = 0, prev[2] = {0}, dmax = 0; int first = 1;
    for (int blk = 0; blk < 4000; blk++) {
        if (blk % 200 == 100) {
            int s = blk / 200; p.layout = (s / 3) % HRTF_LAYOUT_COUNT; p.profile = s % HRTF_PROFILE_COUNT; p.room = (s / 2) % 4; p.head_cm = 52 + s % 11; p.height_db = (float)(s % 5) * 3 - 6; p.bypass = (s % 5) == 4; p.width = 1.0f + 0.1f * (s % 3); p.volume_db = -(float)(s % 4) * 3;
            hrtf_engine_set_params(&p);
        }
        hrtf_engine_service();
        for (uint32_t n = 0; n < B; n++) { for (int c = 0; c < (int)AUDIO_IN_CHANNELS; c++) s_in[n][c] = to_i32(c == 3 ? 0 : 0.14 * sin(phase)); phase += 2 * M_PI * 1000 / 48000; }
        hrtf_engine_process(s_in, s_l, s_r);
        for (uint32_t n = 0; n < B; n++) { if (!first) dmax = fmax(dmax, fmax(fabs(s_l[n] - prev[0]), fabs(s_r[n] - prev[1]))); prev[0] = s_l[n]; prev[1] = s_r[n]; first = 0; }
    }
    // 最大合法斜率：十一個聲道 0.14 同相、每聲道雙耳增益 < 2.6、headroom 0.5
    CHECK(dmax < 0.14 * 11 * 2.6 * 0.5 * 2 * M_PI * 1000 / 48000, "播放中切換 20 次設定，相鄰樣本最大跳動 %.4f", dmax);

    // 限幅器：全部聲道滿刻度
    hrtf_params_default(&p); p.layout = HRTF_LAYOUT_714; p.room = HRTF_ROOM_CINEMA; p.bass_db = 6; hrtf_engine_set_params(&p); settle(); hrtf_engine_read_meters(&m);
    double pk = 0;
    for (int blk = 0; blk < 800; blk++) {
        for (uint32_t n = 0; n < B; n++) for (int c = 0; c < (int)AUDIO_IN_CHANNELS; c++) s_in[n][c] = to_i32((rand() & 1) ? 1.0 : -1.0);
        hrtf_engine_process(s_in, s_l, s_r);
        for (uint32_t n = 0; n < B; n++) pk = fmax(pk, fmax(fabs(s_l[n]), fabs(s_r[n])));
    }
    hrtf_engine_read_meters(&m);
    CHECK(pk <= 0.9445 && m.limiter_db < -1, "十二聲道滿刻度：輸出峰值 %.4f，限幅 %.1f dB", pk, m.limiter_db);
    run_silence(1500); hrtf_engine_read_meters(&m); run_silence(10); hrtf_engine_read_meters(&m);
    CHECK(m.limiter_db == 0.0f, "限幅結束後增益回到 0 dB (%.4f)", m.limiter_db);

    // 低電平解析度：-60 dBFS、997 Hz
    hrtf_params_default(&p); hrtf_engine_set_params(&p); settle(); run_silence(1500);
    static float x[160 * B]; phase = 0;
    for (int blk = 0; blk < 160; blk++) {
        for (uint32_t n = 0; n < B; n++) { memset(s_in[n], 0, sizeof(s_in[n])); s_in[n][0] = to_i32(0.001 * sin(phase)) & ~0xFF; phase += 2 * M_PI * 997 / 48000; }
        hrtf_engine_process(s_in, &x[blk * B], s_r);
    }
    double snr = sine_snr(x + 100 * B, 60 * B, 2 * M_PI * 997 / 48000);
    CHECK(snr > 70, "-60 dBFS 訊號 SNR %.1f dB (24-bit 輸入)", snr);

    // 44.1 kHz 切換
    hrtf_engine_set_rate(44100); settle();
    engine_ir(AUDIO_CH_FC, a[0], a[1], 32);
    double e = 0; for (int i = 0; i < 32 * (int)B; i++) e += a[0][i] * a[0][i];
    CHECK(e > 0.2 && e < 4, "切換 44.1 kHz 後 FC 能量 %.2f", e);

    // 兩種取樣率的音量相同：每個 Profile、每隻耳朵，100 Hz ~ 10 kHz 的平均能量
    static const int lev_ch[5] = { AUDIO_CH_FL, AUDIO_CH_FC, AUDIO_CH_SL, AUDIO_CH_BL, AUDIO_CH_TFL };
    static double lev[2][2][HRTF_PROFILE_COUNT][5][2];
    hrtf_params_default(&p); p.layout = HRTF_LAYOUT_714;
    for (int s = 0; s < 2; s++) {
        hrtf_engine_set_rate(s ? 48000 : 44100);
        for (int rm = 0; rm < 2; rm++) for (int pr = 0; pr < HRTF_PROFILE_COUNT; pr++) {
            p.room = rm ? HRTF_ROOM_STUDIO : HRTF_ROOM_OFF; p.profile = pr; hrtf_engine_set_params(&p); settle();
            for (int c = 0; c < 5; c++) {
                run_silence(100); engine_ir(lev_ch[c], a[0], a[1], 32);
                for (int ear = 0; ear < 2; ear++) {
                    lev[s][rm][pr][c][ear] = 0;
                    for (int k = 0; k < 240; k++) lev[s][rm][pr][c][ear] += pow(10, tone_db(a[ear], 32 * B, 100 * pow(100, k / 239.0) * (s ? 1.0 : 48000.0 / 44100)) / 10) / 240;
                }
            }
        }
    }
    double lev_d[2] = { 0, 0 };         // 晚期殘響在兩種取樣率是不同的隨機序列，單一聲道的量測會抖動，因此有房間時比較各聲道的總能量
    for (int pr = 0; pr < HRTF_PROFILE_COUNT; pr++) {
        double sum[2] = { 0, 0 };
        for (int c = 0; c < 5; c++) for (int ear = 0; ear < 2; ear++) {
            lev_d[0] = fmax(lev_d[0], fabs(10 * log10(lev[1][0][pr][c][ear] / lev[0][0][pr][c][ear])));
            sum[0] += lev[0][1][pr][c][ear]; sum[1] += lev[1][1][pr][c][ear];
        }
        lev_d[1] = fmax(lev_d[1], fabs(10 * log10(sum[1] / sum[0])));
    }
    CHECK(lev_d[0] < 0.25 && lev_d[1] < 0.25, "44.1 與 48 kHz 音量相同：無房間時每隻耳朵最大差 %.2f dB，Studio 總能量最大差 %.2f dB", lev_d[0], lev_d[1]);

    if (dump) {        // 供 Python 分析：[profile][room][ch 0..5][ear][16384]
        FILE *f = fopen(dump, "wb");
        hrtf_engine_set_rate(48000);
        static float l[16384], r[16384];
        for (int pr = 0; pr < 4; pr++) for (int rm = 0; rm < 4; rm++) {
            hrtf_params_default(&p); p.profile = pr; p.room = rm; hrtf_engine_set_params(&p); settle();
            for (int c = 0; c < 6; c++) { run_silence(700); engine_ir(c, l, r, 128); fwrite(l, 4, 16384, f); fwrite(r, 4, 16384, f); }
        }
        fclose(f);
    }
}

static void test_vis(void)
{
    printf("8. 視覺化分析\n");
    static float x[VIS_FRAMES][2], a[VIS_FRAMES][2], b[VIS_FRAMES][2];
    float db[VIS_BANDS], worst = 0, leak = -200;
    int wrong = 0;
    CHECK(vis_dsp_init(), "記憶體配置");
    for (int fs = 44100; fs <= 48000; fs += 3900) {
        for (int k = 0; k < (int)VIS_BANDS; k++) {
            const double w = 2 * M_PI * 1000 * pow(2, (k - 14) / 3.0) / fs;
            for (uint32_t n = 0; n < VIS_FRAMES; n++) x[n][0] = x[n][1] = (float)sin(w * n + k);
            vis_spectrum(x, (float)fs, db);
            int top = 0;
            for (int j = 0; j < (int)VIS_BANDS; j++) {
                if (db[j] > db[top]) top = j;
                if (k >= 8 && abs(j - k) > 1) leak = fmaxf(leak, db[j]);
            }
            wrong += top != k;
            if (k >= 8) worst = fmaxf(worst, fabsf(db[k]));
        }
    }
    CHECK(wrong == 0, "54 個頻帶中心音都落在正確的長條");
    CHECK(worst < 0.5f && leak < -55, "250 Hz 以上滿刻度正弦波誤差 %.2f dB，相隔兩條以上洩漏 %.0f dB", worst, leak);
    for (uint32_t n = 0; n < VIS_FRAMES; n++) { x[n][0] = (float)sin(2 * M_PI * 1000 * pow(2, 4.0) / 48000 * n); x[n][1] = 0; }      // 分析時會覆寫 x
    vis_spectrum(x, 48000, db);
    CHECK(fabsf(db[26] + 3.0f) < 0.5f, "只有單聲道時為 %.2f dB", db[26]);

    for (uint32_t n = 0; n < VIS_FRAMES; n++) { x[n][0] = (float)sin(0.03 * n); x[n][1] = x[n][0]; a[n][0] = x[n][0]; a[n][1] = -x[n][0]; b[n][0] = x[n][0]; b[n][1] = (float)cos(0.03 * n); }
    const float c1 = vis_correlation((const float (*)[2])x, VIS_FRAMES), c2 = vis_correlation((const float (*)[2])a, VIS_FRAMES), c3 = vis_correlation((const float (*)[2])b, VIS_FRAMES);
    CHECK(c1 > 0.999f && c2 < -0.999f && fabsf(c3) < 0.02f, "相關係數：同相 %.3f、反相 %.3f、90 度 %.3f", c1, c2, c3);
    float shift = 0;
    for (int s = 0; s < 50; s++) {
        for (uint32_t n = 0; n < VIS_FRAMES; n++) x[n][0] = x[n][1] = (float)sin(0.05 * (n + 37 * s));
        shift = fmaxf(shift, fabsf(x[vis_trigger((const float (*)[2])x, VIS_FRAMES / 2, VIS_FRAMES - 961)][0]));
    }
    CHECK(shift <= 0.051f, "波形觸發點固定在過零處 (偏差 %.3f)", shift);

    // 引擎的輸出記錄：與音量無關，靜音時為零
    static int32_t in[B][AUDIO_IN_CHANNELS];
    static float ref[4096][2], got[4096][2];
    float l[B], r[B], err = 0, pk = 0;
    hrtf_params_t p; hrtf_params_default(&p); hrtf_engine_set_params(&p);
    while (hrtf_engine_service()) { memset(in, 0, sizeof(in)); hrtf_engine_process((const int32_t (*)[AUDIO_IN_CHANNELS])in, l, r); }
    for (int pass = 0; pass < 3; pass++) {
        hrtf_engine_set_host_volume(pass == 1 ? -30.0f : 0.0f, pass == 2);
        for (int t = 0; t < 1200; t++) {
            for (uint32_t n = 0; n < B; n++) in[n][0] = (int32_t)(3e8 * sin(2 * M_PI * 3.0 * (t * (int)B + (int)n) / 1024.0));
            hrtf_engine_process((const int32_t (*)[AUDIO_IN_CHANNELS])in, l, r);
        }
        hrtf_engine_read_scope(pass ? got : ref, 4096);
        if (pass == 0) CHECK(ref[4095][0] == l[B - 1] && ref[4096 - B][1] == r[0], "記錄的最後一段就是目前輸出");
        if (pass == 1) {
            for (int n = 0; n < 4096; n++) { err = fmaxf(err, fabsf(got[n][0] - ref[n][0])); pk = fmaxf(pk, fabsf(ref[n][0])); }
            CHECK(pk > 0.01f && err < 0.01f * pk, "音量 -30 dB 時記錄不變 (峰值 %.3f，差 %.1e)", pk, err);
        }
        if (pass == 2) CHECK(vis_peak((const float (*)[2])got, 4096) == 0.0f, "靜音時記錄為零");
    }
    hrtf_engine_set_host_volume(0.0f, false);
}

int main(int argc, char **argv)
{
    size_t len; uint8_t *blob = load(argc > 1 ? argv[1] : "main/brir_data.bin", &len);
    srand(1);
    test_conv();
    test_reverb();
    test_rate_conv();
    test_ring();
    test_center();
    test_stereo();
    test_tuning();
    test_engine(blob, len, argc > 2 ? argv[2] : NULL);
    test_vis();
    printf(s_fail ? "\n%d 項失敗\n" : "\n全部通過\n", s_fail);
    return s_fail != 0;
}
