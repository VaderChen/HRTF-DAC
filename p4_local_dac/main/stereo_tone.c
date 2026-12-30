#include "stereo_tone.h"

#include <math.h>
#include "dsp_port.h"

#define WIDTH_HZ    150.0f
#define BASS_HZ     110.0f
#define TREBLE_HZ   6000.0f
#define STEP_DB     0.05f           // 每段最多改變的量
#define STEP_W      0.01f
#define RELEASE_S   0.20f           // 限幅後恢復的時間常數

// 梯形積分的狀態變數濾波器：384 kHz 時極點非常接近 1，直接型二階濾波器的 float 誤差太大，這種結構不會
typedef struct { float g, a, m[3], p[3]; } svf_t;       // a = 1 / (1 + g (g + k))；p：上一段的 m，在一段內線性變化到 m
typedef struct { float s1, s2; } svf_state_t;
#define SVF_K 1.41421356f           // 1 / Q，與 RBJ 擱架 (S = 1) 的響應相同

static float       s_fs = 48000.0f, s_al;               // s_al：寬度分頻的一階低通
static float       s_w = 1.0f, s_bass, s_treb, s_boost; // 目前值，逐步接近設定值
static svf_t       s_cb, s_ct;
static svf_state_t s_zb[2], s_zt[2];
static float       s_lp[2];
static float       s_kd = 1.0f, s_kx, s_gb = 1.0f;      // 上一段結束時的寬度係數與數位增益

typedef enum { ST_OFF = 0, ST_ENTER, ST_ON, ST_LEAVE } st_state_t;
static st_state_t  s_state;
static union { float f[ST_MAX_FRAMES][2]; int32_t i[ST_MAX_FRAMES][2]; } s_prev;     // 上一段：限幅前的聲音
static bool        s_prev_float = true;
static float       s_need = 1.0f, s_gain = 1.0f;        // 上一段需要的增益；目前的限幅增益

static void design(svf_t *c, float hz, float db, bool high)
{
    const float a = powf(10.0f, db / 40.0f), t = tanf((float)M_PI * hz / s_fs);
    c->g  = high ? t * sqrtf(a) : t / sqrtf(a);
    c->a  = 1.0f / (1.0f + c->g * (c->g + SVF_K));
    c->m[0] = high ? a * a : 1.0f;
    c->m[1] = high ? SVF_K * (1.0f - a) * a : SVF_K * (a - 1.0f);
    c->m[2] = high ? 1.0f - a * a : a * a - 1.0f;
}

static bool active(const svf_t *c) { return c->m[1] != 0.0f || c->m[2] != 0.0f || c->p[1] != 0.0f || c->p[2] != 0.0f; }

static void clear_tone(void)
{
    s_w = s_kd = s_gb = 1.0f;
    s_kx = s_bass = s_treb = s_boost = 0.0f;
    design(&s_cb, BASS_HZ, 0.0f, false);
    design(&s_ct, TREBLE_HZ, 0.0f, true);
    memcpy(s_cb.p, s_cb.m, sizeof(s_cb.p));
    memcpy(s_ct.p, s_ct.m, sizeof(s_ct.p));
    memset(s_zb, 0, sizeof(s_zb));
    memset(s_zt, 0, sizeof(s_zt));
    memset(s_lp, 0, sizeof(s_lp));
}

void st_reset(uint32_t fs)
{
    s_fs = (float)fs;
    s_al = 1.0f - expf(-2.0f * (float)M_PI * WIDTH_HZ / s_fs);
    clear_tone();
    memset(&s_prev, 0, sizeof(s_prev));
    s_prev_float = true;
    s_need = s_gain = 1.0f;
    s_state = ST_OFF;
}

static bool approach(float *v, float target, float step)
{
    const float d = target - *v;
    if (d == 0.0f) {
        return false;
    }
    *v = (fabsf(d) <= step) ? target : *v + copysignf(step, d);
    return true;
}

static float width_gain(float w) { return sqrtf(2.0f / (1.0f + w * w)); }      // 等功率補償

static bool neutral(void) { return s_w == 1.0f && s_bass == 0.0f && s_treb == 0.0f && s_boost == 0.0f; }

bool st_update(float width, float bass_db, float treble_db, float boost_db)
{
    const bool flat = width == 1.0f && bass_db == 0.0f && treble_db == 0.0f && boost_db == 0.0f;
    if (s_state == ST_LEAVE) {              // 上一段已接回原本的聲音
        clear_tone();
        s_state = ST_OFF;
    }
    if (s_state == ST_OFF && flat) {
        return false;
    }
    s_state = s_state == ST_OFF ? ST_ENTER : ST_ON;
    approach(&s_w, width, STEP_W);
    approach(&s_boost, boost_db, STEP_DB);
    if (approach(&s_bass, bass_db, STEP_DB))   design(&s_cb, BASS_HZ, s_bass, false);
    if (approach(&s_treb, treble_db, STEP_DB)) design(&s_ct, TREBLE_HZ, s_treb, true);
    if (flat && neutral()) {
        s_state = ST_LEAVE;
    }
    return true;
}

DSP_HOT void st_keep(const void *x, uint32_t n, bool is_float)
{
    memcpy(&s_prev, x, n * sizeof(s_prev.f[0]));
    s_prev_float = is_float;
}

// 相鄰兩段交界處的增益不高於兩段各自需要的增益，中間線性變化，因此任何樣本都不會超過上限
DSP_HOT float st_limit(float (*x)[2], uint32_t n, float ceiling)
{
    if (!s_prev_float) {
        for (uint32_t i = 0; i < n; i++) {
            const int32_t l = s_prev.i[i][0], r = s_prev.i[i][1];
            s_prev.f[i][0] = (float)l * (1.0f / 2147483648.0f);
            s_prev.f[i][1] = (float)r * (1.0f / 2147483648.0f);
        }
        s_prev_float = true;
    }
    if (s_state == ST_ENTER) {
        s_need = s_gain = 1.0f;
    }
    float pk = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        pk = fmaxf(pk, fmaxf(fabsf(x[i][0]), fabsf(x[i][1])));
    }
    const float need = pk > ceiling ? ceiling / pk : 1.0f;
    const float rel = s_gain + (1.0f - s_gain) * fminf(1.0f, (float)n / (RELEASE_S * s_fs));
    const float g1 = fminf(rel, fminf(s_need, need)), dg = (g1 - s_gain) / (float)n, low = fminf(g1, s_gain);
    // 開始與結束的那一段：在未延後 (v = 1) 與延後 (v = 0) 的聲音之間淡化
    float g = s_gain, v = s_state == ST_ENTER ? 1.0f : 0.0f;
    const float dv = s_state == ST_ENTER ? -1.0f / (float)n : s_state == ST_LEAVE ? 1.0f / (float)n : 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        g += dg;
        v += dv;
        const float l = x[i][0], r = x[i][1], pl = s_prev.f[i][0] * g, pr = s_prev.f[i][1] * g;
        s_prev.f[i][0] = l;
        s_prev.f[i][1] = r;
        x[i][0] = pl + v * (l - pl);
        x[i][1] = pr + v * (r - pr);
    }
    s_gain = g1;
    s_need = need;
    return low;
}

// 左右聲道在同一個迴圈計算：遞迴的相依運算交錯進行，不必互相等待
static DSP_SHARED void shelf(const svf_t *c, svf_state_t z[2], float (*x)[2], uint32_t n)
{
    const float g = c->g, a = c->a, gk = c->g + SVF_K, inv = 1.0f / (float)n;
    const float d0 = (c->m[0] - c->p[0]) * inv, d1 = (c->m[1] - c->p[1]) * inv, d2 = (c->m[2] - c->p[2]) * inv;
    float l1 = z[0].s1, l2 = z[0].s2, r1 = z[1].s1, r2 = z[1].s2, m0 = c->p[0], m1 = c->p[1], m2 = c->p[2];
    for (uint32_t i = 0; i < n; i++) {
        const float l = x[i][0], r = x[i][1];
        const float lu = g * a * (l - gk * l1 - l2), ru = g * a * (r - gk * r1 - r2);
        const float lb = l1 + lu, rb = r1 + ru;
        const float lv = g * lb, rv = g * rb;
        const float ll = l2 + lv, rl = r2 + rv;
        l1 = lb + lu;
        r1 = rb + ru;
        l2 = ll + lv;
        r2 = rl + rv;
        m0 += d0;
        m1 += d1;
        m2 += d2;
        x[i][0] = m0 * l + m1 * lb + m2 * ll;
        x[i][1] = m0 * r + m1 * rb + m2 * rl;
    }
    z[0] = (svf_state_t){ l1, l2 };
    z[1] = (svf_state_t){ r1, r2 };
}

DSP_HOT void st_process(float (*x)[2], uint32_t n)
{
    const float inv = 1.0f / (float)n;
    if (s_w != 1.0f || s_kx != 0.0f) {
        const float al = s_al, k = 0.5f * width_gain(s_w), kd1 = k * (1.0f + s_w), kx1 = k * (1.0f - s_w);
        const float dd = (kd1 - s_kd) * inv, dx = (kx1 - s_kx) * inv;
        float a = s_lp[0], b = s_lp[1], kd = s_kd, kx = s_kx;
        for (uint32_t i = 0; i < n; i++) {
            kd += dd;
            kx += dx;
            a += al * (x[i][0] - a);
            b += al * (x[i][1] - b);
            const float hl = x[i][0] - a, hr = x[i][1] - b;
            x[i][0] = a + kd * hl + kx * hr;
            x[i][1] = b + kd * hr + kx * hl;
        }
        s_lp[0] = a;
        s_lp[1] = b;
        s_kd = kd1;
        s_kx = kx1;
    }
    svf_t *const band[2] = { &s_cb, &s_ct };
    svf_state_t *const state[2] = { s_zb, s_zt };
    for (uint32_t k = 0; k < 2U; k++) {
        if (active(band[k])) {
            shelf(band[k], state[k], x, n);
            memcpy(band[k]->p, band[k]->m, sizeof(band[k]->p));
        }
    }
    if (s_boost != 0.0f || s_gb != 1.0f) {
        const float g1 = powf(10.0f, s_boost / 20.0f), dg = (g1 - s_gb) * inv;
        float g = s_gb;
        for (uint32_t i = 0; i < n; i++) {
            g += dg;
            x[i][0] *= g;
            x[i][1] *= g;
        }
        s_gb = g1;
    }
}
