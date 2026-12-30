#include "late_reverb.h"
#include "dsp_port.h"

#include <math.h>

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

// 延遲線多留一個區塊，內容與開頭相同，任何位置都能連續讀寫 B 個樣本；存放的值為實際的 2 倍，省去混合與注入時的縮放
static float   *s_line[LINES];
static uint32_t s_pos[LINES];
static float   *s_pre[4];
static uint32_t s_pre_wr;
static float    s_ap_mem[149 + 331 + 163 + 307 + 173 + 347 + 191 + 293];   // s_ap_len 的總和
static float   *s_ap[4][AP_STAGES];
static uint32_t s_ap_pos[4][AP_STAGES];
static float    s_lp[LINES], s_a[LINES], s_b[LINES];
static float    s_gain, s_gain_target;
static bool     s_active;

// 相干度整形：S = 0.707 x 二階 Butterworth 高通；M 為其功率互補濾波 (|M|^2 + |S|^2 = 1)
typedef struct { float b0, b1, b2, a1, a2, z1, z2; } biq_t;
static biq_t s_mid, s_side;
static biq_t s_hp[2];                      // 兩耳相同的二階高通，不影響相干度
static bool  s_hp_on;

static float s_u1[B], s_u2[B];

void late_reverb_init(void)
{
    for (uint32_t i = 0; i < LINES; i++) {
        if (!s_line[i]) {
            s_line[i] = dsp_alloc_big((s_len[i] + B) * sizeof(float));
        }
    }
    float *ap = s_ap_mem;
    for (uint32_t c = 0; c < 4; c++) {
        if (!s_pre[c]) {
            s_pre[c] = dsp_alloc_big(PRE_CAP * sizeof(float));
        }
        for (uint32_t s = 0; s < AP_STAGES; s++) {
            s_ap[c][s] = ap;
            ap += s_ap_len[c][s];
        }
    }
    late_reverb_reset();
}

void late_reverb_reset(void)
{
    for (uint32_t i = 0; i < LINES; i++) {
        memset(s_line[i], 0, (s_len[i] + B) * sizeof(float));
        s_pos[i] = 0;
        s_lp[i] = 0.0f;
    }
    for (uint32_t c = 0; c < 4; c++) {
        memset(s_pre[c], 0, PRE_CAP * sizeof(float));
    }
    memset(s_ap_mem, 0, sizeof(s_ap_mem));
    memset(s_ap_pos, 0, sizeof(s_ap_pos));
    s_pre_wr = 0;
    s_mid.z1 = s_mid.z2 = s_side.z1 = s_side.z2 = 0.0f;
    s_hp[0].z1 = s_hp[0].z2 = s_hp[1].z1 = s_hp[1].z2 = 0.0f;
}

void late_reverb_config(uint32_t fs, float rt60, float rho0, float level, float hp_hz)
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
        s_b[i] = 0.25f * g_lo * (1.0f - s_a[i]);    // 含 Hadamard 的正規化 1/4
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

    if (hp_hz > 0.0f) {
        const float h = tanf((float)M_PI * hp_hz / (float)fs), h2 = h * h, m = 1.0f / (1.0f + 1.41421356f * h + h2);
        for (uint32_t c = 0; c < 2; c++) {
            s_hp[c] = (biq_t){ .b0 = m, .b1 = -2.0f * m, .b2 = m, .a1 = 2.0f * (h2 - 1.0f) * m,
                               .a2 = (1.0f - 1.41421356f * h + h2) * m, .z1 = s_hp[c].z1, .z2 = s_hp[c].z2 };
        }
    }
    s_hp_on = hp_hz > 0.0f;
}

static DSP_HOT void allpass(float *restrict x, float *restrict buf, uint32_t len, uint32_t *pos)
{
    uint32_t p = *pos;
    for (uint32_t n = 0; n < B; ) {             // 延遲線長於一個區塊，最多分成兩段
        const uint32_t end = (len - p < B - n) ? n + len - p : B;
        for (; n < end; n++, p++) {
            const float d = buf[p];
            const float v = x[n] - AP_GAIN * d + 1.0e-18f;      // 微小偏移避免次正規數
            buf[p] = v;
            x[n] = d + AP_GAIN * v;
        }
        if (p >= len) {
            p = 0;
        }
    }
    *pos = p;
}

// 四條延遲線一組：讀出、衰減、累加兩組輸出，並完成 Hadamard 混合的前兩級 (結果寫回原位)
// 輸出向量為 bent 序列 (乘積是 Thue-Morse 排列，長短線左右平均)，每組四條的正負號只差整組反相：
//   u1 = +(z0 + z1 + z2 - z3)，第 4 組反相；u2 = -(z0 - z1 - z2 - z3)，第 1 組反相
static inline __attribute__((always_inline)) void read_group(uint32_t g, bool neg1, bool neg2)
{
    float *restrict l0 = s_line[g] + s_pos[g], *restrict l1 = s_line[g + 1U] + s_pos[g + 1U];
    float *restrict l2 = s_line[g + 2U] + s_pos[g + 2U], *restrict l3 = s_line[g + 3U] + s_pos[g + 3U];
    const float a0 = s_a[g], a1 = s_a[g + 1U], a2 = s_a[g + 2U], a3 = s_a[g + 3U];
    const float b0 = s_b[g], b1 = s_b[g + 1U], b2 = s_b[g + 2U], b3 = s_b[g + 3U];
    float z0 = s_lp[g], z1 = s_lp[g + 1U], z2 = s_lp[g + 2U], z3 = s_lp[g + 3U];
    for (uint32_t n = 0; n < B; n++) {
        z0 = b0 * l0[n] + a0 * z0;
        z1 = b1 * l1[n] + a1 * z1;
        z2 = b2 * l2[n] + a2 * z2;
        z3 = b3 * l3[n] + a3 * z3;
        const float m = z1 + z2, d = z0 - z3;
        s_u1[n] = neg1 ? s_u1[n] - (m + d) : s_u1[n] + (m + d);
        s_u2[n] = neg2 ? s_u2[n] - (m - d) : s_u2[n] + (m - d);
        const float p = z0 + z1, q = z0 - z1, r = z2 + z3, s = z2 - z3;
        l0[n] = p + r;
        l1[n] = q + s;
        l2[n] = p - r;
        l3[n] = q - s;
    }
    s_lp[g] = z0;
    s_lp[g + 1U] = z1;
    s_lp[g + 2U] = z2;
    s_lp[g + 3U] = z3;
}

// Hadamard 混合的後兩級並注入新訊號 (正負號為 + - + -，等同混合前加到第二條)
static DSP_HOT void mix_column(uint32_t c, const float *restrict in)
{
    float *restrict l0 = s_line[c] + s_pos[c], *restrict l1 = s_line[c + 4U] + s_pos[c + 4U];
    float *restrict l2 = s_line[c + 8U] + s_pos[c + 8U], *restrict l3 = s_line[c + 12U] + s_pos[c + 12U];
    for (uint32_t n = 0; n < B; n++) {
        const float x = l1[n] + in[n];
        const float p = l0[n] + x, q = l0[n] - x, r = l2[n] + l3[n], s = l2[n] - l3[n];
        l0[n] = p + r;
        l1[n] = q + s;
        l2[n] = p - r;
        l3[n] = q - s;
    }
}

static inline float biq(biq_t *f, float x)
{
    const float y = f->b0 * x + f->z1;
    f->z1 = f->b1 * x - f->a1 * y + f->z2;
    f->z2 = f->b2 * x - f->a2 * y;
    return y;
}

bool late_reverb_active(void)
{
    if (s_gain_target != 0.0f || s_gain != 0.0f) {
        return true;
    }
    if (s_active) {
        late_reverb_reset();
        s_active = false;
    }
    return false;
}

DSP_HOT void late_reverb_process(const float bus[4][DSP_BLOCK_FRAMES], float *out_l, float *out_r)
{
    if (!late_reverb_active()) {
        return;
    }
    s_active = true;

    // 1. 預延遲 + 擴散全通：讓打擊類瞬態不會聽到顆粒感
    static float in[4][B];
    const uint32_t rd = (s_pre_wr - PREDELAY) & (PRE_CAP - 1U), run = (PRE_CAP - rd < B) ? PRE_CAP - rd : B;
    for (uint32_t c = 0; c < 4; c++) {
        memcpy(&s_pre[c][s_pre_wr], bus[c], B * sizeof(float));     // 容量為 B 的倍數，寫入不會跨越結尾
        memcpy(in[c], &s_pre[c][rd], run * sizeof(float));
        memcpy(&in[c][run], s_pre[c], (B - run) * sizeof(float));
        for (uint32_t s = 0; s < AP_STAGES; s++) {
            allpass(in[c], s_ap[c][s], s_ap_len[c][s], &s_ap_pos[c][s]);
        }
    }
    s_pre_wr = (s_pre_wr + B) & (PRE_CAP - 1U);

    // 2. 讀出延遲線並套用頻率相關衰減，經 16x16 Hadamard 混合後寫回原位
    memset(s_u1, 0, sizeof(s_u1));
    memset(s_u2, 0, sizeof(s_u2));
    read_group(0, false, true);
    read_group(4, false, false);
    read_group(8, false, false);
    read_group(12, true, false);
    for (uint32_t c = 0; c < 4; c++) {
        mix_column(c, in[c]);
    }

    // 3. 前進一個區塊；寫到開頭或結尾時同步重複的那一段
    for (uint32_t i = 0; i < LINES; i++) {
        const uint32_t len = s_len[i], p = s_pos[i];
        if (p + B > len) {
            memcpy(s_line[i], &s_line[i][len], (p + B - len) * sizeof(float));
        } else if (p < B) {
            memcpy(&s_line[i][len + p], &s_line[i][p], (B - p) * sizeof(float));
        }
        s_pos[i] = (p + B >= len) ? p + B - len : p + B;
    }

    if (s_hp_on) {
        for (uint32_t n = 0; n < B; n++) {
            s_u1[n] = biq(&s_hp[0], s_u1[n]);
            s_u2[n] = biq(&s_hp[1], s_u2[n]);
        }
    }

    // 4. 雙耳相干度整形與輸出 (增益於約 20 ms 內平滑)
    float g = s_gain;
    const float step = (s_gain_target - g) / (float)(8U * B);
    for (uint32_t n = 0; n < B; n++) {
        const float m = biq(&s_mid, s_u1[n]);
        const float s = biq(&s_side, s_u2[n]);
        const float k = 0.5f * g;               // 輸出向量的正規化 (1/4)，並還原 2 倍的存放比例
        out_l[n] += k * (m + s);
        out_r[n] += k * (m - s);
        g += step;
    }
    s_gain = (fabsf(s_gain_target - g) < 1.0e-5f) ? s_gain_target : g;
}
