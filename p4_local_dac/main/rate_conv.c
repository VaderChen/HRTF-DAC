#include "rate_conv.h"
#include "dsp_port.h"
#include "rate_conv_coef.h"
#include "resampler.h"

#define MAX_STAGES  5U
#define ARENA       960U            // 各級緩衝區合計的幀數；所有組合由 test_host/test_p4_dsp.c 檢查

const uint32_t rc_rates[RC_RATES] = { 44100U, 48000U, 88200U, 96000U, 176400U, 192000U, 352800U, 384000U };

typedef enum { UP, DOWN, FRAC, RATIO } kind_t;      // FRAC：比例隨時脈差微調；RATIO：固定比例
typedef struct {
    kind_t   kind;
    uint8_t  sel;                   // UP、DOWN：半頻帶濾波器編號；FRAC：1 = 短濾波器
    uint16_t win;                   // 算一個輸出需要的輸入幀數
    uint16_t have, cap;
    float  (*buf)[2];
} stage_t;

static stage_t  s_st[MAX_STAGES];
static uint32_t s_n, s_fs_in, s_fs_out, s_frac_in, s_frac_out;
static uint64_t s_pos, s_step;
static uint32_t s_ratio_pos;
static float    s_arena[ARENA][2];

#define TAPS1       (2U * sizeof(s_h1) / sizeof(float))
#define TAPS2       (2U * sizeof(s_h2) / sizeof(float))
#define TAPS3       (2U * sizeof(s_h3) / sizeof(float))
static float s_c1[TAPS1], s_c2[TAPS2], s_c3[TAPS3];             // 左右對稱展開
static const uint8_t s_taps[3] = { TAPS1, TAPS2, TAPS3 };
_Static_assert(TAPS1 % 4U == 0U && TAPS2 % 4U == 0U && TAPS3 % 4U == 0U, "the unrolled loop assumes this");

bool rc_rate_valid(uint32_t fs)
{
    for (uint32_t i = 0; i < RC_RATES; i++) {
        if (rc_rates[i] == fs) return true;
    }
    return false;
}

uint32_t rc_level(uint32_t fs) { return fs > 192000U ? 3U : fs > 96000U ? 2U : fs > 48000U ? 1U : 0U; }

uint32_t rc_output_rate(uint32_t setting, uint32_t fs)
{
    if (setting >= RC_OUT_FIXED) {
        return setting < RC_OUT_SETTINGS ? rc_rates[setting - RC_OUT_FIXED] : fs;
    }
    const uint32_t room = 3U - rc_level(fs);
    return fs << (setting < room ? setting : room);
}

static void mirror(float *dst, const float *half, uint32_t taps)
{
    for (uint32_t i = 0; i < taps / 2U; i++) {
        dst[i] = dst[taps - 1U - i] = half[i];
    }
}

void rc_init(void)
{
    rs_init();
    mirror(s_c1, s_h1, TAPS1);
    mirror(s_c2, s_h2, TAPS2);
    mirror(s_c3, s_h3, TAPS3);
}

// 加入一級，回傳該級最多的輸出幀數
static uint32_t add_stage(kind_t kind, uint8_t sel, uint32_t max_in, uint32_t *used)
{
    stage_t *const s = &s_st[s_n++];
    s->kind = kind;
    s->sel  = sel;
    s->win  = (uint16_t)(kind == UP ? s_taps[sel] : kind == DOWN ? 2U * s_taps[sel] - 1U : sel ? RS_SHORT_TAPS : RS_LONG_TAPS);
    s->have = (uint16_t)(s->win - 1U);
    s->cap  = (uint16_t)(s->win + max_in);          // 降頻時可能留下一個未處理的樣本
    s->buf  = &s_arena[*used];
    *used += s->cap;
    return kind == UP ? 2U * max_in : kind == DOWN ? max_in / 2U + 1U : max_in * 111U / 100U + 2U;
}

void rc_config(uint32_t fs_in, uint32_t fs_out, bool track)
{
    const uint32_t a = rc_level(fs_in), b = rc_level(fs_out), base_in = fs_in >> a, base_out = fs_out >> b;
    const bool frac = track || base_in != base_out;
    uint32_t used = 0, max = rc_chunk(fs_in), lv = a;
    memset(s_arena, 0, sizeof(s_arena));
    s_n = 0;
    s_pos = 0;
    s_ratio_pos = 0;
    s_fs_in = fs_in;
    s_fs_out = fs_out;
    if (frac) {
        uint32_t at = a < b ? a : b;                // 分數重取樣所在的倍率
        if (at == 0U && (a != b || base_in != base_out)) {
            at = 1U;
        }
        // 降頻：離目標愈遠，要擋掉的頻率離可聽頻段愈遠，濾波器可以愈短
        for (; lv > at; lv--) max = add_stage(DOWN, (uint8_t)(lv - 1U - b), max, &used);
        for (; lv < at; lv++) max = add_stage(UP, (uint8_t)(lv - a), max, &used);
        s_frac_in  = base_in << at;
        s_frac_out = base_out << at;
        max = add_stage(FRAC, at > a || at > 1U, max, &used);         // 176.4 kHz 以上用短濾波器，到 44 kHz 仍然平坦
        s_step = rs_step(s_frac_in, s_frac_out, 0.0f);
        if (!track) {
            s_st[s_n - 1U].kind = RATIO;
            rs_ratio_config(s_frac_in, s_frac_out);
        }
    }
    for (; lv > b; lv--) max = add_stage(DOWN, (uint8_t)(lv - 1U - b), max, &used);
    for (; lv < b; lv++) max = add_stage(UP, (uint8_t)(lv - a), max, &used);
    if (used > ARENA || max > RC_MAX_OUT) {
        abort();                                    // 只在修改上方常數後可能發生，由主機端測試涵蓋
    }
}

bool rc_bypassed(void) { return s_n == 0U; }

void rc_set_corr(float corr)
{
    if (s_frac_out) {
        s_step = rs_step(s_frac_in, s_frac_out, corr);
    }
}

// 四個相鄰的 FIR 輸出一起算：係數只讀一次，樣本留在暫存器輪替。st：樣本間隔；結果寫到 o[0]、o[os]、o[2 os]、o[3 os]
static inline __attribute__((always_inline)) void fir4(const float *restrict c, uint32_t taps, const float (*restrict x)[2], uint32_t st,
                                                       float (*restrict o)[2], uint32_t os)
{
    float a0 = 0.0f, b0 = 0.0f, a1 = 0.0f, b1 = 0.0f, a2 = 0.0f, b2 = 0.0f, a3 = 0.0f, b3 = 0.0f;
    float l0 = x[0][0], r0 = x[0][1], l1 = x[st][0], r1 = x[st][1], l2 = x[2U * st][0], r2 = x[2U * st][1], l3, r3;
    x += 3U * st;
#define TAP(K, LA, RA, LB, RB, LC, RC, LD, RD) do {                             \
        const float w = c[K];                                                   \
        LD = x[(K) * st][0];                                                    \
        RD = x[(K) * st][1];                                                    \
        a0 += w * LA; b0 += w * RA;                                             \
        a1 += w * LB; b1 += w * RB;                                             \
        a2 += w * LC; b2 += w * RC;                                             \
        a3 += w * LD; b3 += w * RD;                                             \
    } while (0)
    for (uint32_t k = 0; k < taps; k += 4U) {
        TAP(0, l0, r0, l1, r1, l2, r2, l3, r3);
        TAP(1, l1, r1, l2, r2, l3, r3, l0, r0);
        TAP(2, l2, r2, l3, r3, l0, r0, l1, r1);
        TAP(3, l3, r3, l0, r0, l1, r1, l2, r2);
        c += 4;
        x += 4U * st;
    }
#undef TAP
    o[0][0] = a0; o[0][1] = b0;
    o[os][0] = a1; o[os][1] = b1;
    o[2U * os][0] = a2; o[2U * os][1] = b2;
    o[3U * os][0] = a3; o[3U * os][1] = b3;
}

static inline __attribute__((always_inline)) void fir1(const float *restrict c, uint32_t taps, const float (*restrict x)[2], uint32_t st, float *restrict o)
{
    float a = 0.0f, b = 0.0f;
    for (uint32_t k = 0; k < taps; k++) {
        a += c[k] * x[k * st][0];
        b += c[k] * x[k * st][1];
    }
    o[0] = a;
    o[1] = b;
}

// 每個輸入產生兩個輸出：原樣本，以及與下一個樣本之間的中點
static inline __attribute__((always_inline)) void up2(const float *c, uint32_t taps, const float (*x)[2], uint32_t n, float (*out)[2])
{
    uint32_t i = 0;
    for (; i + 4U <= n; i += 4U) fir4(c, taps, &x[i], 1U, &out[2U * i + 1U], 2U);
    for (; i < n; i++)           fir1(c, taps, &x[i], 1U, out[2U * i + 1U]);
    for (i = 0; i < n; i++) {
        out[2U * i][0] = x[i + taps / 2U - 1U][0];
        out[2U * i][1] = x[i + taps / 2U - 1U][1];
    }
}

static inline __attribute__((always_inline)) void down2(const float *c, uint32_t taps, const float (*x)[2], uint32_t n, float (*out)[2])
{
    uint32_t i = 0;
    for (; i + 4U <= n; i += 4U) fir4(c, taps, &x[2U * i], 2U, &out[i], 1U);
    for (; i < n; i++)           fir1(c, taps, &x[2U * i], 2U, out[i]);
    for (i = 0; i < n; i++) {
        out[i][0] = 0.5f * (out[i][0] + x[2U * i + taps - 1U][0]);
        out[i][1] = 0.5f * (out[i][1] + x[2U * i + taps - 1U][1]);
    }
}

static DSP_HOT uint32_t run_stage(stage_t *s, uint32_t n, float (*out)[2])
{
    const float (*x)[2] = (const float (*)[2])s->buf;
    s->have = (uint16_t)(s->have + n);
    uint32_t avail = s->have - s->win + 1U, made;       // 可用的視窗數
    switch (s->kind) {
        case UP:
            made = 2U * avail;
            if (s->sel == 0U)      up2(s_c1, TAPS1, x, avail, out);
            else if (s->sel == 1U) up2(s_c2, TAPS2, x, avail, out);
            else                   up2(s_c3, TAPS3, x, avail, out);
            break;
        case DOWN:
            made = (avail + 1U) / 2U;
            avail = 2U * made;                          // 最後一個視窗之後的樣本可能還沒到，此時保留的歷史少一個
            if (s->sel == 0U)      down2(s_c1, TAPS1, x, made, out);
            else if (s->sel == 1U) down2(s_c2, TAPS2, x, made, out);
            else                   down2(s_c3, TAPS3, x, made, out);
            break;
        case RATIO:
            made = rs_ratio_run(x, avail, &s_ratio_pos, out);
            break;
        default:
            made = rs_run(s->sel != 0U, x, avail, &s_pos, s_step, out);
            break;
    }
    s->have = (uint16_t)(s->have - avail);
    memmove(s->buf, &s->buf[avail], s->have * sizeof(s->buf[0]));
    return made;
}

DSP_HOT uint32_t rc_process(const float (*in)[2], uint32_t n, float (*out)[2])
{
    if (s_n == 0U) {
        memcpy(out, in, n * sizeof(*in));
        return n;
    }
    memcpy(&s_st[0].buf[s_st[0].have], in, n * sizeof(*in));
    for (uint32_t i = 0; i < s_n; i++) {
        n = run_stage(&s_st[i], n, i + 1U < s_n ? &s_st[i + 1U].buf[s_st[i + 1U].have] : out);
    }
    return n;
}
