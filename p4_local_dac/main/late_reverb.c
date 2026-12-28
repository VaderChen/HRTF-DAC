#include "late_reverb.h"
#include "dsp_port.h"

#include <math.h>
#include <stdbool.h>

#define LINES       16U
#define B           DSP_BLOCK_FRAMES
#define PREDELAY    400U
#define PRE_CAP     1024U                   // 2 的冪次，需 > PREDELAY + B
#define AP_STAGES   2U
#define AP_GAIN     0.6f

// 互質延遲長度 (約 15 ~ 47 ms @ 48 kHz)；全部大於一個區塊，因此可以整塊讀寫
static const uint16_t s_len[LINES] = {
    743, 811, 877, 953, 1031, 1103, 1187, 1277, 1361, 1453, 1549, 1657, 1777, 1901, 2053, 2239
};
static const uint16_t s_ap_len[4][AP_STAGES] = { {149, 331}, {163, 307}, {173, 347}, {191, 293} };

static float   *s_line[LINES];
static uint32_t s_pos[LINES];
static float   *s_pre[4];
static uint32_t s_pre_wr;
static float    s_ap[4][AP_STAGES][352];
static uint32_t s_ap_pos[4][AP_STAGES];
static float    s_lp[LINES], s_a[LINES], s_b[LINES];
static float    s_gain, s_gain_target;
static bool     s_active;

// 相干度整形：S = 0.707 x 二階 Butterworth 高通；M 為其功率互補濾波 (|M|^2 + |S|^2 = 1)
typedef struct { float b0, b1, b2, a1, a2, z1, z2; } biq_t;
static biq_t s_mid, s_side;

static float s_d[LINES][B];
static float s_u1[B], s_u2[B];

void late_reverb_init(void)
{
    for (uint32_t i = 0; i < LINES; i++) {
        if (!s_line[i]) {
            s_line[i] = dsp_alloc_big(s_len[i] * sizeof(float));
        }
    }
    for (uint32_t c = 0; c < 4; c++) {
        if (!s_pre[c]) {
            s_pre[c] = dsp_alloc_big(PRE_CAP * sizeof(float));
        }
    }
    late_reverb_reset();
}

void late_reverb_reset(void)
{
    for (uint32_t i = 0; i < LINES; i++) {
        memset(s_line[i], 0, s_len[i] * sizeof(float));
        s_pos[i] = 0;
        s_lp[i] = 0.0f;
    }
    for (uint32_t c = 0; c < 4; c++) {
        memset(s_pre[c], 0, PRE_CAP * sizeof(float));
    }
    memset(s_ap, 0, sizeof(s_ap));
    memset(s_ap_pos, 0, sizeof(s_ap_pos));
    s_pre_wr = 0;
    s_mid.z1 = s_mid.z2 = s_side.z1 = s_side.z2 = 0.0f;
}

void late_reverb_config(uint32_t fs, float rt60, float rho0, float level)
{
    const float gain = (rt60 > 0.0f) ? level : 0.0f;
    if (gain <= 0.0f) {
        s_gain_target = 0.0f;       // 淡出後停止運算
        return;
    }

    float total = 0.0f;
    const float rt_hf = 0.45f * rt60;               // 高頻衰減較快 (空氣與軟質表面吸收)
    for (uint32_t i = 0; i < LINES; i++) {
        const float t = (float)s_len[i] / (float)fs;
        const float g_lo = powf(10.0f, -3.0f * t / rt60);
        const float g_hi = powf(10.0f, -3.0f * t / rt_hf);
        s_a[i] = (g_lo - g_hi) / (g_lo + g_hi);
        s_b[i] = g_lo * (1.0f - s_a[i]);
        total += (float)s_len[i];
    }
    // 單位能量注入時，輸出能量密度 = 1 / total (每樣本)；換算成目標密度並補償預延遲的衰減
    const float rho_fs = rho0 / (float)fs * powf(10.0f, -6.0f * (float)PREDELAY / ((float)fs * rt60));
    s_gain_target = gain * sqrtf(rho_fs * total);

    const float k = tanf((float)M_PI * 400.0f / (float)fs);
    const float k2 = k * k, n = 1.0f / (1.0f + 1.41421356f * k + k2);
    s_side.b0 = 0.70710678f * n;
    s_side.b1 = -2.0f * s_side.b0;
    s_side.b2 = s_side.b0;
    s_mid.b0 = (0.70710678f + 1.18920712f * k + k2) * n;
    s_mid.b1 = 2.0f * (k2 - 0.70710678f) * n;
    s_mid.b2 = (0.70710678f - 1.18920712f * k + k2) * n;
    s_side.a1 = s_mid.a1 = 2.0f * (k2 - 1.0f) * n;
    s_side.a2 = s_mid.a2 = (1.0f - 1.41421356f * k + k2) * n;
}

static DSP_HOT void allpass(float *x, float *buf, uint32_t len, uint32_t *pos)
{
    uint32_t p = *pos;
    for (uint32_t n = 0; n < B; n++) {
        const float d = buf[p];
        const float v = x[n] - AP_GAIN * d;
        buf[p] = v;
        x[n] = d + AP_GAIN * v;
        if (++p >= len) {
            p = 0;
        }
    }
    *pos = p;
}

static inline float biq(biq_t *f, float x)
{
    const float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}

DSP_HOT void late_reverb_process(const float bus[4][DSP_BLOCK_FRAMES], float *out_l, float *out_r)
{
    if (s_gain_target == 0.0f && s_gain == 0.0f) {
        if (s_active) {
            late_reverb_reset();
            s_active = false;
        }
        return;
    }
    s_active = true;

    // 1. 預延遲 + 擴散全通：讓打擊類瞬態不會聽到顆粒感
    static float in[4][B];
    for (uint32_t c = 0; c < 4; c++) {
        for (uint32_t n = 0; n < B; n++) {
            s_pre[c][(s_pre_wr + n) & (PRE_CAP - 1U)] = bus[c][n];
            in[c][n] = 0.5f * s_pre[c][(s_pre_wr + n - PREDELAY) & (PRE_CAP - 1U)] + 1.0e-18f;
        }
        for (uint32_t s = 0; s < AP_STAGES; s++) {
            allpass(in[c], s_ap[c][s], s_ap_len[c][s], &s_ap_pos[c][s]);
        }
    }
    s_pre_wr = (s_pre_wr + B) & (PRE_CAP - 1U);

    // 2. 讀出延遲線並套用頻率相關衰減
    memset(s_u1, 0, sizeof(s_u1));
    memset(s_u2, 0, sizeof(s_u2));
    for (uint32_t i = 0; i < LINES; i++) {
        const uint32_t len = s_len[i], p = s_pos[i];
        const uint32_t first = (len - p < B) ? (len - p) : B;
        memcpy(s_d[i], &s_line[i][p], first * sizeof(float));
        memcpy(&s_d[i][first], s_line[i], (B - first) * sizeof(float));
        const float g1 = ((0x7888U >> i) & 1U) ? -0.25f : 0.25f;    // 兩組正交輸出向量 (bent 序列，
        const float g2 = ((0x111EU >> i) & 1U) ? -0.25f : 0.25f;    // 乘積為 Thue-Morse 排列，長短線左右平均)
        const float a = s_a[i], b = s_b[i];
        float z = s_lp[i];
        for (uint32_t n = 0; n < B; n++) {
            const float d = s_d[i][n];
            z = b * d + a * z;
            s_u1[n] += g1 * z;
            s_u2[n] += g2 * z;
            s_d[i][n] = z;
        }
        s_lp[i] = z;
    }

    // 3. 16x16 正規化 Hadamard 混合 (四級蝶形)，注入新訊號後寫回
    for (uint32_t n = 0; n < B; n++) {
        float v[LINES];
        for (uint32_t i = 0; i < LINES; i++) {
            v[i] = s_d[i][n];
        }
        for (uint32_t h = 1; h < LINES; h <<= 1) {
            for (uint32_t i = 0; i < LINES; i += h << 1) {
                for (uint32_t j = i; j < i + h; j++) {
                    const float x = v[j], y = v[j + h];
                    v[j] = x + y;
                    v[j + h] = x - y;
                }
            }
        }
        for (uint32_t i = 0; i < LINES; i++) {
            s_d[i][n] = 0.25f * v[i];
        }
    }
    for (uint32_t i = 0; i < LINES; i++) {
        const float *x = in[i & 3U];                        // 每個聲道注入 4 條線
        const float sg = ((i >> 2) & 1U) ? -1.0f : 1.0f;
        for (uint32_t n = 0; n < B; n++) {
            s_d[i][n] += sg * x[n];
        }
        const uint32_t len = s_len[i], p = s_pos[i];
        const uint32_t first = (len - p < B) ? (len - p) : B;
        memcpy(&s_line[i][p], s_d[i], first * sizeof(float));
        memcpy(s_line[i], &s_d[i][first], (B - first) * sizeof(float));
        s_pos[i] = (p + B) % len;
    }

    // 4. 雙耳相干度整形與輸出 (增益於約 20 ms 內平滑)
    float g = s_gain;
    const float step = (s_gain_target - g) / (float)(8U * B);
    for (uint32_t n = 0; n < B; n++) {
        const float m = biq(&s_mid, s_u1[n]);
        const float s = biq(&s_side, s_u2[n]);
        out_l[n] += g * (m + s);
        out_r[n] += g * (m - s);
        g += step;
    }
    s_gain = (fabsf(s_gain_target - g) < 1.0e-5f) ? s_gain_target : g;
}
