#include "vis_dsp.h"
#include "dsp_port.h"

#include <math.h>

#define N       VIS_FRAMES
#define SLOPE   8U              // 過零點斜率的取樣間距

static float  (*s_z)[2], (*s_tw)[2];        // 工作區 [N]、旋轉因子 [N / 2]
static float    s_edge[VIS_BANDS + 1U];     // 頻帶邊界 (頻點編號)
static float    s_edge_fs;

bool vis_dsp_init(void)
{
    if (!s_z) {
        s_z  = dsp_alloc_big(N * sizeof(*s_z));
        s_tw = dsp_alloc_big(N / 2U * sizeof(*s_tw));
        for (uint32_t k = 0; s_tw && k < N / 2U; k++) {
            const float a = 2.0f * (float)M_PI * (float)k / (float)N;
            s_tw[k][0] = cosf(a);
            s_tw[k][1] = -sinf(a);
        }
    }
    return s_z && s_tw;
}

static void fft(float (*z)[2])
{
    for (uint32_t i = 1, j = 0; i < N; i++) {
        uint32_t bit = N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            const float re = z[i][0], im = z[i][1];
            z[i][0] = z[j][0]; z[i][1] = z[j][1];
            z[j][0] = re;      z[j][1] = im;
        }
    }
    for (uint32_t half = 1, step = N / 2U; half < N; half <<= 1, step >>= 1) {
        for (uint32_t i = 0; i < N; i += 2U * half) {
            float (*a)[2] = z + i, (*b)[2] = z + i + half;
            for (uint32_t k = 0; k < half; k++) {
                const float wr = s_tw[k * step][0], wi = s_tw[k * step][1];
                const float re = b[k][0] * wr - b[k][1] * wi, im = b[k][0] * wi + b[k][1] * wr;
                b[k][0] = a[k][0] - re; b[k][1] = a[k][1] - im;
                a[k][0] += re;          a[k][1] += im;
            }
        }
    }
}

void vis_spectrum(const float (*x)[2], float fs, float db[VIS_BANDS])
{
    if (!s_z || !s_tw) {
        for (uint32_t b = 0; b < VIS_BANDS; b++) db[b] = VIS_FLOOR_DB;
        return;
    }
    if (fs != s_edge_fs) {
        s_edge_fs = fs;
        for (uint32_t b = 0; b <= VIS_BANDS; b++) {     // 第 14 個頻帶的中心為 1 kHz
            s_edge[b] = 1000.0f * powf(2.0f, ((float)b - 14.5f) / 3.0f) * (float)N / fs;
        }
    }
    // 左聲道放實部、右聲道放虛部，一次 FFT 得到兩聲道：|L|^2 + |R|^2 = (|Z[k]|^2 + |Z[N-k]|^2) / 2
    for (uint32_t n = 0; n < N; n++) {
        const float c = n < N / 2U ? s_tw[n][0] : -s_tw[n - N / 2U][0], w = 0.5f - 0.5f * c;    // Hann
        s_z[n][0] = x[n][0] * w;
        s_z[n][1] = x[n][1] * w;
    }
    fft(s_z);
    const float norm = 1.0f / (0.1875f * (float)N * (float)N);
    for (uint32_t b = 0; b < VIS_BANDS; b++) {
        const float lo = s_edge[b] + 0.5f, hi = s_edge[b + 1U] + 0.5f;      // 頻點 k 涵蓋 [k, k + 1)
        float sum = 0.0f;
        for (uint32_t k = (uint32_t)lo; k < N / 2U && (float)k < hi; k++) {
            const float *p = s_z[k], *q = s_z[N - k];
            const float cover = fminf(hi, (float)k + 1.0f) - fmaxf(lo, (float)k);
            sum += cover * 0.5f * (p[0] * p[0] + p[1] * p[1] + q[0] * q[0] + q[1] * q[1]);
        }
        db[b] = fmaxf(10.0f * log10f(sum * norm + 1.0e-12f), VIS_FLOOR_DB);
    }
}

uint32_t vis_trigger(const float (*x)[2], uint32_t from, uint32_t to)
{
    uint32_t best = from;
    float best_slope = 0.0f;
    for (uint32_t i = from < SLOPE ? SLOPE : from; i < to; i++) {
        if (x[i - 1U][0] + x[i - 1U][1] < 0.0f && x[i][0] + x[i][1] >= 0.0f) {
            const float s = x[i + SLOPE][0] + x[i + SLOPE][1] - x[i - SLOPE][0] - x[i - SLOPE][1];
            if (s > best_slope) {
                best_slope = s;
                best = i;
            }
        }
    }
    return best;
}

float vis_peak(const float (*x)[2], uint32_t n)
{
    float pk = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        pk = fmaxf(pk, fmaxf(fabsf(x[i][0]), fabsf(x[i][1])));
    }
    return pk;
}

float vis_correlation(const float (*x)[2], uint32_t n)
{
    float ll = 0.0f, rr = 0.0f, lr = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        ll += x[i][0] * x[i][0];
        rr += x[i][1] * x[i][1];
        lr += x[i][0] * x[i][1];
    }
    const float e = sqrtf(ll * rr);
    return e > 1.0e-9f ? fmaxf(fminf(lr / e, 1.0f), -1.0f) : 0.0f;
}
