#include "hrtf_engine.h"
#include "brir_data.h"
#include "center_eq.h"
#include "dsp_port.h"
#include "fft_conv.h"
#include "late_reverb.h"

#include <math.h>
#include <stdatomic.h>

#define B               DSP_BLOCK_FRAMES
#define HEADROOM        0.5f            // -6 dB：多聲道同時滿載時留給限幅器的餘裕
#define KEMAR_HEAD_CM   57.0f           // ITD 縮放基準
#define CENTER_ER       0.70f           // 中置 (對白) 的反射量略減，維持清晰度
#define HEIGHT_HZ       7000.0f         // 這個頻帶的能量愈多，前方聲音聽起來愈高
#define HEIGHT_Q        3.0f
#define LIM_THRESH      0.944f          // -0.5 dBFS
#define LIM_LOOK        64U             // 前視 1.3 ms

static const uint8_t s_ch_map[HRTF_DIR_CHANNELS] = {
    AUDIO_CH_FL, AUDIO_CH_FR, AUDIO_CH_FC, AUDIO_CH_SL, AUDIO_CH_SR, AUDIO_CH_BL, AUDIO_CH_BR,
    AUDIO_CH_TFL, AUDIO_CH_TFR, AUDIO_CH_TBL, AUDIO_CH_TBR
};
// 各格式使用的聲道數與 BRIR 資料聲道
static const uint8_t s_src_count[HRTF_LAYOUT_COUNT] = { 5, 7, 11, 2 };
static const uint8_t s_data_ch[HRTF_LAYOUT_COUNT][HRTF_EAR_CHANNELS] = {
    { 0, 1, 2, 3, 4 }, { 0, 1, 2, 5, 6, 7, 8 }, { 0, 1, 2, 5, 6, 7, 8 }, { 0, 1 }
};
// 濾波器放在 bank 的 7 個位置，每個位置 12 段。7.1.4 時天花板聲道 TFL TFR TBL TBR 借用 SL SR BL BR 位置的最後 4 段，
// 因此換組時同一位置的兩個聲道要一起換
#define EAR             HRTF_EAR_CHANNELS
#define TOP_SLOT0       3U
static inline bool has_top(uint32_t n_src) { return n_src > EAR; }

// ---- 參數 (跨任務，短臨界區複製) ----
DSP_LOCK_DEFINE(s_lock);
static hrtf_params_t s_params;
static float         s_host_gain = 1.0f;
static _Atomic uint32_t s_fs;

// ---- BRIR 換組 ----
//   平時 DSP 使用內部記憶體的 s_live。更新時控制任務先在 PSRAM 的 s_stage 建好整組濾波器，
//   再逐一聲道換上，讓同時從 PSRAM 讀取的聲道不超過一個 (PSRAM 較慢，整組一起讀會超出一個區塊的時間)：
//     IDLE   -> 控制任務建好 s_stage                          -> READY
//     READY  -> DSP 用一個區塊把聲道 s_swap_pos 淡化到 s_stage -> STAGED
//     STAGED -> 控制任務把該聲道複製回 s_live                 -> COPIED
//     COPIED -> DSP 切回 s_live (內容相同，不需淡化)，接著換下一聲道，全部完成 -> IDLE
enum { IR_IDLE = 0, IR_READY, IR_STAGED, IR_COPIED };

typedef struct {
    uint8_t  layout, profile, room;
    float    ambience, head_cm, height_db;
    uint32_t fs;
} ir_key_t;

typedef struct {
    float    rt60, rho0, late_level, hp_hz;    // 換組時一併交給晚期殘響
    uint32_t fs, n_src, parts;
    center_eq_info_t center;
    float    itd;
} ir_info_t;

static brir_data_t      s_data;
static fc_bank_t       *s_live, *s_stage;
static ir_info_t        s_info;         // s_stage 的屬性；READY 之後控制任務不再更動
static _Atomic uint32_t s_ir_state;
static fc_view_t        s_view[HRTF_DIR_CHANNELS];
static uint32_t         s_n_src;
static uint32_t         s_swap_pos;     // DSP 寫入；STAGED 期間控制任務讀取
static ir_key_t         s_built;        // 僅由 service 使用
static _Atomic uint32_t s_max_parts = HRTF_IR_PARTS;
static _Atomic uint32_t s_active_taps;

// ---- DSP 狀態 ----
typedef struct { float b0, b1, b2, a1, a2; } bq_coef_t;
typedef struct { float z1, z2; } bq_state_t;
static bq_coef_t  s_lfe_c, s_bass_c, s_treb_c;
static bq_state_t s_lfe_z[2], s_bass_z[2], s_treb_z[2];
static float      s_bass_db, s_treb_db;
static uint32_t   s_bass_run, s_treb_run;      // 還要執行的區塊數，見 tone()
static float      s_wlp_l, s_wlp_r;
static uint32_t   s_dsp_fs;
static float      s_g[HRTF_DIR_CHANNELS], s_g_lfe, s_g_out, s_g_width, s_bypass_mix;

static float s_in[HRTF_DIR_CHANNELS][B] __attribute__((aligned(64)));
static float s_lfe[B], s_bus[4][B];

// ---- 限幅器 ----
#define LIM_ONE         (1U << 25)      // 增益 1.0 的定點值：64 個相加剛好是 2^31。P4 沒有雙精度 FPU，累加以整數進行
_Static_assert(B == 2 * LIM_LOOK, "limiter_delay() and the ring position assume this");
static float    s_dl[LIM_LOOK], s_dr[LIM_LOOK];
static uint32_t s_gh[LIM_LOOK], s_lim_sum, s_lim_low;   // s_lim_low：最近一次需要衰減的時間
static bool     s_lim_idle;             // 視窗內完全沒有衰減
static float    s_lim_g, s_lim_rel;
static float    s_dq_v[LIM_LOOK * 2U];  // 滑動視窗最小值的單調佇列
static uint32_t s_dq_t[LIM_LOOK * 2U], s_dq_h, s_dq_e, s_lim_t;

// ---- 電平表 ----
static _Atomic float s_pk_in[AUDIO_IN_CHANNELS], s_pk_hold[AUDIO_IN_CHANNELS], s_pk_out[AUDIO_OUT_CHANNELS], s_lim_min;

// ---- 視覺化用的輸出記錄 ----
#define SCOPE_FRAMES    8192U           // 2 的冪次；讀取上限為一半，讀取期間寫入端不會追上
static float          (*s_scope)[2];
static _Atomic uint32_t s_scope_pos;

static inline float db2lin(float db) { return powf(10.0f, db * 0.05f); }
static inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

// =============================================================================
// 參數
// =============================================================================
void hrtf_params_default(hrtf_params_t *p)
{
    *p = (hrtf_params_t){
        .layout = HRTF_LAYOUT_51, .profile = HRTF_PROFILE_NATURAL, .room = HRTF_ROOM_STUDIO, .bypass = false,
        .ambience = 1.0f, .head_cm = KEMAR_HEAD_CM, .width = 1.0f,
        .center_db = 0.0f, .surround_db = 0.0f, .lfe_db = HRTF_LFE_DEFAULT_DB,
        .bass_db = 0.0f, .treble_db = 0.0f, .volume_db = 0.0f, .height_db = 0.0f,
    };
}

void hrtf_params_clamp(hrtf_params_t *p)
{
    if (p->layout >= HRTF_LAYOUT_COUNT)   p->layout = HRTF_LAYOUT_51;
    if (p->profile >= HRTF_PROFILE_COUNT) p->profile = HRTF_PROFILE_NATURAL;
    if (p->room >= HRTF_ROOM_COUNT)       p->room = HRTF_ROOM_STUDIO;
    p->ambience    = clampf(p->ambience, 0.0f, 1.5f);
    p->head_cm     = clampf(p->head_cm, 52.0f, 63.0f);
    p->height_db   = clampf(p->height_db, -6.0f, 6.0f);
    p->width       = clampf(p->width, 0.5f, 1.5f);
    p->center_db   = clampf(p->center_db, -12.0f, 6.0f);
    p->surround_db = clampf(p->surround_db, -12.0f, 6.0f);
    p->lfe_db      = clampf(p->lfe_db, -12.0f, 10.0f);
    p->bass_db     = clampf(p->bass_db, -6.0f, 6.0f);
    p->treble_db   = clampf(p->treble_db, -6.0f, 6.0f);
    p->volume_db   = clampf(p->volume_db, -60.0f, 0.0f);
}

void hrtf_engine_set_params(const hrtf_params_t *p)
{
    hrtf_params_t c = *p;
    hrtf_params_clamp(&c);
    DSP_LOCK(&s_lock);
    s_params = c;
    DSP_UNLOCK(&s_lock);
}

void hrtf_engine_get_params(hrtf_params_t *p)
{
    DSP_LOCK(&s_lock);
    *p = s_params;
    DSP_UNLOCK(&s_lock);
}

void hrtf_engine_set_host_volume(float db, bool mute)
{
    const float g = (mute || db <= -100.0f) ? 0.0f : db2lin(fminf(db, 0.0f));
    DSP_LOCK(&s_lock);
    s_host_gain = g;
    DSP_UNLOCK(&s_lock);
}

const char *hrtf_layout_name(uint32_t l)
{
    static const char *const names[HRTF_LAYOUT_COUNT] = { "5.1", "7.1", "7.1.4", "AirPlay" };
    return names[l < HRTF_LAYOUT_COUNT ? l : 0U];
}

uint32_t hrtf_layout_channels(uint32_t l)
{
    static const uint8_t n[HRTF_LAYOUT_COUNT] = { 6, 8, 12, 2 };
    return n[l < HRTF_LAYOUT_COUNT ? l : 0U];
}

const char *hrtf_profile_name(uint32_t p)
{
    static const char *const n[] = { "Natural", "Music", "Measured", "Large Ear", "HD Std", "HD Large", "Spherical", "Over-Ear" };
    return p < HRTF_PROFILE_COUNT ? n[p] : "?";
}

const char *hrtf_room_name(uint32_t r)
{
    static const char *const n[] = { "Off", "Studio", "Cinema", "Hall" };
    return r < HRTF_ROOM_COUNT ? n[r] : "?";
}

float hrtf_room_rt60(uint32_t profile, uint32_t room)
{
    if (room == HRTF_ROOM_OFF || room >= HRTF_ROOM_COUNT || profile >= HRTF_PROFILE_COUNT || !s_data.rooms) {
        return 0.0f;
    }
    brir_room_info_t ri;
    brir_data_room(&s_data, profile, room - 1U, &ri);
    return ri.rt60;
}

// =============================================================================
// BRIR 重建 (控制任務)
// =============================================================================
#define FD_TAPS 32
static void add_delayed(float *dst, const float *src, uint32_t n, float delay, float gain)
{
    const int   di = (int)floorf(delay);
    const float fr = delay - (float)di;
    float w[FD_TAPS], sum = 0.0f;
    for (int k = 0; k < FD_TAPS; k++) {
        const float t = (float)(k - (FD_TAPS / 2 - 1)) - fr;
        const float c = cosf((float)M_PI * t / (float)FD_TAPS);
        const float win = c * c;                                                   // Hann
        w[k] = win * ((fabsf(t) < 1e-6f) ? 1.0f : sinf((float)M_PI * t) / ((float)M_PI * t));
        sum += w[k];
    }
    for (int k = 0; k < FD_TAPS; k++) {
        const int off = di + k - (FD_TAPS / 2 - 1);
        const float g = gain * w[k] / sum;
        for (uint32_t i = 0; i < n; i++) {
            const int j = off + (int)i;
            if (j >= 0 && j < (int)HRTF_IR_TAPS) {
                dst[j] += g * src[i];
            }
        }
    }
}

static void run_peak(float *x, uint32_t n, float fc, float q, float db, float fs)
{
    if (db == 0.0f) {
        return;
    }
    const float A = powf(10.0f, db / 40.0f), w = 2.0f * (float)M_PI * fc / fs, al = sinf(w) / (2.0f * q);
    const float a0 = 1.0f / (1.0f + al / A), b1 = -2.0f * cosf(w) * a0;
    const float b0 = (1.0f + al * A) * a0, b2 = (1.0f - al * A) * a0, a2 = (1.0f - al / A) * a0;
    float z1 = 0.0f, z2 = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        const float in = x[i], y = b0 * in + z1;
        z1 = b1 * in - b1 * y + z2;
        z2 = b2 * in - a2 * y;
        x[i] = y;
    }
}

// 一個聲道一隻耳朵的完整響應：直達音 + (有房間時) 前 taps 個樣本的早期反射
static void build_channel(const ir_key_t *key, uint32_t rate, uint32_t dc, uint32_t ear, bool front,
                          float norm, float er_gain, uint32_t taps, float *h, float *tmp)
{
    memset(h, 0, HRTF_IR_TAPS * sizeof(float));
    brir_data_direct(&s_data, rate, key->profile, dc, ear, tmp);
    if (front) {
        run_peak(tmp, s_data.direct_taps, HEIGHT_HZ, HEIGHT_Q, key->height_db, (float)key->fs);
    }
    const float d = (float)s_data.predelay +
                    brir_data_toa(&s_data, key->profile, dc, ear) * (key->head_cm / KEMAR_HEAD_CM) * (float)key->fs;
    add_delayed(h, tmp, s_data.direct_taps, d, norm);
    if (er_gain == 0.0f) {
        return;
    }
    brir_data_er(&s_data, rate, key->profile, key->room - 1U, dc, ear, tmp);
    const uint32_t stored = (dc < s_data.n_ch) ? s_data.er_taps : s_data.top_er_taps;
    const uint32_t fade = (taps < stored) ? 2U * B : 0U;                // 比資料短時，結尾等功率淡出
    for (uint32_t i = 0; i < taps; i++) {
        const uint32_t left = taps - i;
        const float w = (left < fade) ? sinf(0.5f * (float)M_PI * (float)left / (float)fade) : 1.0f;
        h[i] += er_gain * w * tmp[i];
    }
}

static bool build_ir(const ir_key_t *key)
{
    const int rate = brir_data_rate_index(&s_data, key->fs);
    if (rate < 0) {
        return false;
    }
    static float *tmp, *h;
    if (!tmp) {
        tmp = dsp_alloc_big(HRTF_IR_TAPS * sizeof(float));
        h   = dsp_alloc_big(HRTF_IR_TAPS * sizeof(float));
    }

    const bool room_on = key->room != HRTF_ROOM_OFF && key->ambience > 0.0f;
    brir_room_info_t ri = {0};
    float amb = 0.0f, norm = 1.0f;
    if (room_on) {
        brir_data_room(&s_data, key->profile, key->room - 1U, &ri);
        amb = key->ambience;
        norm = 1.0f / sqrtf(1.0f + amb * amb * (ri.e_er + ri.e_late));      // 切換房間時維持響度
    }
    // 無房間時只有直達音 (約 440 taps)，運算量降為三分之一
    const uint32_t need = s_data.predelay + s_data.direct_taps + 32U;
    const uint32_t parts = room_on ? HRTF_IR_PARTS : ((need + 4U * B - 1U) / (4U * B)) * 4U;
    const uint32_t n_src = s_src_count[key->layout];
    const float er = amb * norm;

    for (uint32_t c = 0; c < n_src && c < EAR; c++) {
        const bool shared = has_top(n_src) && c >= TOP_SLOT0;
        const uint32_t len = shared ? HRTF_SURR_PARTS_714 : HRTF_IR_PARTS;
        for (uint32_t e = 0; e < 2; e++) {
            build_channel(key, (uint32_t)rate, s_data_ch[key->layout][c], e, c < 3U, norm, (c == 2U) ? er * CENTER_ER : er, len * B, h, tmp);
            fc_bank_set(s_stage, c, 0, len, e, h);
            if (shared) {
                build_channel(key, (uint32_t)rate, s_data.n_ch + c - TOP_SLOT0, e, false, norm, er, HRTF_TOP_TAPS, h, tmp);
                fc_bank_set(s_stage, c, HRTF_SURR_PARTS_714, HRTF_TOP_PARTS, e, h);
            }
        }
    }
    s_info = (ir_info_t){
        .rt60 = ri.rt60, .rho0 = ri.rho0, .late_level = amb * norm, .hp_hz = ri.hp_hz, .fs = key->fs, .n_src = n_src, .parts = parts,
        .itd = key->head_cm / KEMAR_HEAD_CM,
    };
    brir_data_center(&s_data, key->profile, &s_info.center);
    return true;
}

// 聲道 src 在某個 bank 中的濾波器；未使用的聲道為 0 段
static fc_view_t view_in(const fc_bank_t *bank, uint32_t src)
{
    const uint32_t n = s_info.n_src;
    if (src >= EAR) {
        const bool on = src < n;
        return (fc_view_t){ .h = &bank->h[src - EAR + TOP_SLOT0][HRTF_SURR_PARTS_714], .parts = on ? HRTF_TOP_PARTS : 0U };
    }
    const uint32_t limit = (has_top(n) && src >= TOP_SLOT0) ? HRTF_SURR_PARTS_714 : HRTF_IR_PARTS;
    return (fc_view_t){ .h = bank->h[src], .parts = (src >= n) ? 0U : (s_info.parts < limit ? s_info.parts : limit) };
}

bool hrtf_engine_service(void)
{
    const uint32_t state = atomic_load_explicit(&s_ir_state, memory_order_acquire);
    if (state == IR_STAGED) {
        memcpy(s_live->h[s_swap_pos], s_stage->h[s_swap_pos], sizeof(s_live->h[0]));
        atomic_store_explicit(&s_ir_state, IR_COPIED, memory_order_release);
        return true;
    }
    if (state != IR_IDLE) {
        return false;                                   // 等待 DSP 任務
    }
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    const ir_key_t key = {
        .layout = p.layout, .profile = p.profile, .room = p.room, .ambience = p.ambience, .head_cm = p.head_cm,
        .height_db = p.height_db, .fs = atomic_load(&s_fs),
    };
    if (key.layout == s_built.layout && key.profile == s_built.profile && key.room == s_built.room &&
        key.ambience == s_built.ambience && key.head_cm == s_built.head_cm &&
        key.height_db == s_built.height_db && key.fs == s_built.fs) {
        return false;
    }
    if (!build_ir(&key)) {
        return false;
    }
    s_built = key;
    atomic_store_explicit(&s_ir_state, IR_READY, memory_order_release);
    return true;
}

// =============================================================================
// 濾波器係數 (RBJ)
// =============================================================================
static bq_coef_t design_lowpass(float fc, float fs)
{
    const float w = 2.0f * (float)M_PI * fc / fs, cw = cosf(w), al = sinf(w) * 0.70710678f;
    const float a0 = 1.0f / (1.0f + al);
    return (bq_coef_t){ .b0 = 0.5f * (1.0f - cw) * a0, .b1 = (1.0f - cw) * a0, .b2 = 0.5f * (1.0f - cw) * a0,
                        .a1 = -2.0f * cw * a0, .a2 = (1.0f - al) * a0 };
}

static bq_coef_t design_shelf(float fc, float fs, float db, bool high)
{
    const float A = powf(10.0f, db / 40.0f), w = 2.0f * (float)M_PI * fc / fs;
    const float s = high ? -1.0f : 1.0f, cw = cosf(w), al = sinf(w) * 0.70710678f, sq = 2.0f * sqrtf(A) * al;
    const float a0 = 1.0f / ((A + 1.0f) + s * (A - 1.0f) * cw + sq);
    return (bq_coef_t){
        .b0 = A * ((A + 1.0f) - s * (A - 1.0f) * cw + sq) * a0,
        .b1 = s * 2.0f * A * ((A - 1.0f) - s * (A + 1.0f) * cw) * a0,
        .b2 = A * ((A + 1.0f) - s * (A - 1.0f) * cw - sq) * a0,
        .a1 = -s * 2.0f * ((A - 1.0f) + s * (A + 1.0f) * cw) * a0,
        .a2 = ((A + 1.0f) + s * (A - 1.0f) * cw - sq) * a0,
    };
}

static DSP_SHARED void bq_run(const bq_coef_t *c, bq_state_t *z, float *x)
{
    float z1 = z->z1, z2 = z->z2;
    for (uint32_t n = 0; n < B; n++) {
        const float in = x[n], y = c->b0 * in + z1;
        z1 = c->b1 * in - c->a1 * y + z2;
        z2 = c->b2 * in - c->a2 * y;
        x[n] = y;
    }
    z->z1 = z1;
    z->z2 = z2;
}

// =============================================================================
// 前視峰值限幅：增益取滑動視窗最小值再做移動平均，峰值抵達輸出時增益必已到位
// =============================================================================
static DSP_SHARED float block_peak(const float *x, uint32_t n)
{
    float pk = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        pk = fmaxf(pk, fabsf(x[i]));
    }
    return pk;
}

static inline void raise_to(_Atomic float *hold, float v)
{
    if (v > atomic_load_explicit(hold, memory_order_relaxed)) atomic_store_explicit(hold, v, memory_order_relaxed);
}

// 沒有衰減時只剩前視延遲，不需逐樣本計算增益
static DSP_SHARED void limiter_delay(float *restrict x, float *restrict d)
{
    for (uint32_t n = 0; n < LIM_LOOK; n++) {
        const float t = d[n];
        d[n] = x[B - LIM_LOOK + n];
        x[B - LIM_LOOK + n] = x[n];
        x[n] = t;
    }
}

static DSP_HOT void limiter(float *l, float *r)
{
    if (s_lim_idle && block_peak(l, B) <= LIM_THRESH && block_peak(r, B) <= LIM_THRESH) {
        limiter_delay(l, s_dl);
        limiter_delay(r, s_dr);
        raise_to(&s_pk_out[0], block_peak(l, B));
        raise_to(&s_pk_out[1], block_peak(r, B));
        return;
    }
    if (s_lim_idle) {
        s_lim_idle = false;
        s_dq_h = s_dq_e;                                    // 視窗內的增益都是 1，可從空佇列開始
    }
    uint32_t gmin = LIM_ONE * LIM_LOOK, sum = s_lim_sum;
    for (uint32_t n = 0; n < B; n++) {
        const uint32_t pos = n % LIM_LOOK;
        const float p = fmaxf(fabsf(l[n]), fabsf(r[n]));
        float want = 1.0f;
        if (p > LIM_THRESH) {
            want = LIM_THRESH / p;
            s_lim_low = s_lim_t;
        }
        // 過去 LIM_LOOK + 1 個樣本的最小需求增益
        const uint32_t mask = LIM_LOOK * 2U - 1U;
        while (s_dq_e != s_dq_h && s_dq_v[(s_dq_e - 1U) & mask] >= want) {
            s_dq_e--;
        }
        s_dq_v[s_dq_e & mask] = want;
        s_dq_t[s_dq_e & mask] = s_lim_t;
        s_dq_e++;
        if (s_lim_t - s_dq_t[s_dq_h & mask] > LIM_LOOK) {
            s_dq_h++;
        }
        s_lim_t++;
        const float win = s_dq_v[s_dq_h & mask];
        s_lim_g += (1.0f - s_lim_g) * s_lim_rel;            // 釋放約 80 ms
        if (s_lim_g > 0.99985f) {
            s_lim_g = fminf(s_lim_g + 3.0e-7f, 1.0f);       // 最後 0.001 dB 等速回到 1，否則增量小於浮點解析度而停住
        }
        if (s_lim_g > win) {
            s_lim_g = win;
        }
        const uint32_t q = (uint32_t)(s_lim_g * (float)LIM_ONE);
        sum += q - s_gh[pos];
        s_gh[pos] = q;
        const float g = (float)sum * (1.0f / ((float)LIM_ONE * (float)LIM_LOOK));
        const float ol = clampf(s_dl[pos] * g, -1.0f, 1.0f);
        const float or = clampf(s_dr[pos] * g, -1.0f, 1.0f);
        s_dl[pos] = l[n];
        s_dr[pos] = r[n];
        l[n] = ol;
        r[n] = or;
        if (sum < gmin) gmin = sum;
    }
    s_lim_sum = sum;
    s_lim_idle = sum == LIM_ONE * LIM_LOOK && s_lim_t - s_lim_low > LIM_LOOK + 1U;
    const float g = (float)gmin * (1.0f / ((float)LIM_ONE * (float)LIM_LOOK));
    if (g < atomic_load_explicit(&s_lim_min, memory_order_relaxed)) atomic_store_explicit(&s_lim_min, g, memory_order_relaxed);
    raise_to(&s_pk_out[0], block_peak(l, B));
    raise_to(&s_pk_out[1], block_peak(r, B));
}

// 高低音：0 dB 時濾波器等於直通，略過不算 (也免去它的捨入雜訊)。
// 剛調回 0 dB 時再執行 64 個區塊 (約 170 ms)，讓先前的暫態自然結束
#define TONE_TAIL       64U
static DSP_HOT void tone(const bq_coef_t *c, bq_state_t z[2], float db, uint32_t *run, float *l, float *r)
{
    if (db != 0.0f) {
        *run = TONE_TAIL;
    } else if (*run == 0U) {
        return;
    } else if (--*run == 0U) {
        memset(z, 0, 2U * sizeof(*z));
        return;
    }
    bq_run(c, &z[0], l);
    bq_run(c, &z[1], r);
}

// =============================================================================
// DSP
// =============================================================================
static void apply_info(void)
{
    late_reverb_config(s_info.fs, s_info.rt60, s_info.rho0, s_info.late_level, s_info.hp_hz);
    center_eq_config(s_info.fs, &s_info.center, s_info.itd);
}

void hrtf_engine_set_rate(uint32_t fs)
{
    atomic_store(&s_fs, fs);
    s_dsp_fs = fs;
    s_lfe_c = design_lowpass(120.0f, (float)fs);
    s_bass_db = s_treb_db = 1000.0f;                    // 強制重算
    memset(s_lfe_z, 0, sizeof(s_lfe_z));
    memset(s_bass_z, 0, sizeof(s_bass_z));
    memset(s_treb_z, 0, sizeof(s_treb_z));
    s_wlp_l = s_wlp_r = 0.0f;
    memset(s_dl, 0, sizeof(s_dl));
    memset(s_dr, 0, sizeof(s_dr));
    for (uint32_t i = 0; i < LIM_LOOK; i++) s_gh[i] = LIM_ONE;
    s_lim_sum = LIM_ONE * LIM_LOOK;
    s_lim_g = 1.0f;
    s_lim_idle = true;
    s_bass_run = s_treb_run = 0;
    s_dq_h = s_dq_e = s_lim_t = s_lim_low = 0;
    s_lim_rel = 1.0f - expf(-1.0f / (0.080f * (float)fs));
    fc_reset();
    late_reverb_reset();
    center_eq_reset();
}

void hrtf_engine_set_max_parts(uint32_t parts)
{
    parts &= ~3U;
    atomic_store(&s_max_parts, parts < 4U ? 4U : (parts > HRTF_IR_PARTS ? HRTF_IR_PARTS : parts));
}

bool hrtf_engine_init(const uint8_t *brir_blob, size_t len, uint32_t fs)
{
    if (!brir_data_open(&s_data, brir_blob, len) || s_data.er_taps != HRTF_IR_TAPS ||
        s_data.n_ch != HRTF_DATA_CHANNELS || s_data.n_top != HRTF_TOP_CHANNELS || s_data.top_er_taps != HRTF_TOP_TAPS || s_data.n_profiles != HRTF_PROFILE_COUNT ||
        s_data.n_rooms < HRTF_ROOM_COUNT - 1U) {
        return false;
    }
    fc_init();
    late_reverb_init();
    if (!s_live) {
        s_live  = dsp_alloc_fast(sizeof(*s_live));
        s_stage = dsp_alloc_big(sizeof(*s_stage));
        s_scope = dsp_alloc_big(SCOPE_FRAMES * sizeof(*s_scope));
    }
    if (!s_live || !s_stage) {
        return false;
    }
    if (s_params.head_cm == 0.0f) {
        hrtf_params_default(&s_params);
    }
    hrtf_engine_set_rate(fs);
    atomic_store(&s_lim_min, 1.0f);
    s_g_width = 1.0f;
    s_built = (ir_key_t){0};
    s_swap_pos = 0;
    atomic_store(&s_ir_state, IR_IDLE);
    // 首組直接就位
    if (!hrtf_engine_service()) {
        return false;
    }
    memcpy(s_live, s_stage, sizeof(*s_live));
    s_n_src = s_info.n_src;
    fc_set_sources(s_n_src);
    for (uint32_t c = 0; c < HRTF_DIR_CHANNELS; c++) {
        s_view[c] = view_in(s_live, c);
    }
    atomic_store(&s_ir_state, IR_IDLE);
    apply_info();
    atomic_store(&s_active_taps, s_info.parts * B);
    return true;
}

static inline void note_peak(uint32_t ch, float pk)
{
    raise_to(&s_pk_in[ch], pk);
    raise_to(&s_pk_hold[ch], pk);
}

DSP_HOT void hrtf_engine_process(const int32_t in[][AUDIO_IN_CHANNELS], float *out_l, float *out_r)
{
    hrtf_params_t p;
    float host;
    DSP_LOCK(&s_lock);
    p = s_params;
    host = s_host_gain;
    DSP_UNLOCK(&s_lock);

    // 1. 解交錯、輸入峰值、每聲道增益 (區塊內線性斜坡，拖動滑桿無階梯雜音)
    const float scale = 1.0f / 2147483648.0f;
    static float s_last_c = 1000.0f, s_last_s, s_last_l, s_last_v, s_gc, s_gs, s_gl, s_gv;
    if (p.center_db != s_last_c || p.surround_db != s_last_s || p.lfe_db != s_last_l || p.volume_db != s_last_v) {
        s_last_c = p.center_db;
        s_last_s = p.surround_db;
        s_last_l = p.lfe_db;
        s_last_v = p.volume_db;
        s_gc = db2lin(p.center_db);
        s_gs = db2lin(p.surround_db);
        s_gl = db2lin(p.lfe_db);
        s_gv = (p.volume_db <= -59.9f) ? 0.0f : db2lin(p.volume_db);
    }
    const float tgt[HRTF_DIR_CHANNELS] = { 1.0f, 1.0f, s_gc, s_gs, s_gs, s_gs, s_gs, 1.0f, 1.0f, s_gs, s_gs };
    const bool top = p.layout == HRTF_LAYOUT_714 || has_top(s_n_src);       // 換組期間也要更新，否則會重複播放舊資料
    const uint32_t n_in = top ? HRTF_DIR_CHANNELS : EAR;
    for (uint32_t c = 0; c < n_in; c++) {
        const uint32_t ch = s_ch_map[c];
        float g = s_g[c] * scale, pk = 0.0f;            // 整數換算併入增益
        const float dg = (tgt[c] - s_g[c]) * (scale / (float)B);
        for (uint32_t n = 0; n < B; n++) {
            const float x = (float)in[n][ch];
            pk = fmaxf(pk, fabsf(x));
            g += dg;
            s_in[c][n] = x * g;
        }
        s_g[c] = tgt[c];
        note_peak(ch, pk * scale);
    }

    // 2. LFE：LR4 120 Hz 低通 (0.707：兩耳合計能量不變)
    {
        const float t = 0.70710678f * s_gl, dg = (t - s_g_lfe) * (scale / (float)B);
        float g = s_g_lfe * scale, pk = 0.0f;
        for (uint32_t n = 0; n < B; n++) {
            const float x = (float)in[n][AUDIO_CH_LFE];
            pk = fmaxf(pk, fabsf(x));
            g += dg;
            s_lfe[n] = x * g + 1.0e-18f;
        }
        s_g_lfe = t;
        note_peak(AUDIO_CH_LFE, pk * scale);
        bq_run(&s_lfe_c, &s_lfe_z[0], s_lfe);
        bq_run(&s_lfe_c, &s_lfe_z[1], s_lfe);
    }

    // 3. 左右喇叭合成的中間聲音：修正音色 (各 Profile 的修正量由資料指定，多數為 0)
    center_eq_process(s_in[0], s_in[1], !p.bypass);

    // 4. 雙耳渲染 (bypass 時延遲線仍持續更新，切回時沒有暫態)
    const uint32_t mp = atomic_load_explicit(&s_max_parts, memory_order_relaxed);
    uint32_t state = atomic_load_explicit(&s_ir_state, memory_order_acquire);
    if (state == IR_COPIED) {
        const uint32_t c = s_swap_pos;
        s_view[c] = view_in(s_live, c);
        if (c >= TOP_SLOT0) {
            s_view[c + EAR - TOP_SLOT0] = view_in(s_live, c + EAR - TOP_SLOT0);
        }
        state = IR_READY;
        if (++s_swap_pos >= (s_n_src < EAR ? s_n_src : EAR)) {
            s_swap_pos = 0;
            s_n_src = s_info.n_src;                     // 7.1 -> 5.1：停用多餘聲道
            fc_set_sources(s_n_src);
            atomic_store_explicit(&s_active_taps, (mp < s_info.parts ? mp : s_info.parts) * B, memory_order_relaxed);
            state = IR_IDLE;
            atomic_store_explicit(&s_ir_state, IR_IDLE, memory_order_release);
        }
    }
    if (state == IR_READY) {
        const uint32_t c = s_swap_pos;
        if (c == 0U) {
            if (s_info.n_src > s_n_src) {
                s_n_src = s_info.n_src;
                fc_set_sources(s_n_src);
            }
            apply_info();
        }
        fc_view_t next[HRTF_DIR_CHANNELS];
        uint32_t fade = 1U << c;
        next[c] = view_in(s_stage, c);
        if (has_top(s_n_src) && c >= TOP_SLOT0) {       // 同一位置的天花板聲道一起換
            const uint32_t t = c + EAR - TOP_SLOT0;
            next[t] = view_in(s_stage, t);
            fade |= 1U << t;
        }
        fc_process(s_view, next, fade, mp, (const float (*)[B])s_in, out_l, out_r);
        for (uint32_t k = c; k < HRTF_DIR_CHANNELS; k++) {
            if ((fade >> k) & 1U) s_view[k] = next[k];
        }
        atomic_store_explicit(&s_ir_state, IR_STAGED, memory_order_release);
    } else {
        fc_process(s_view, NULL, 0U, mp, (const float (*)[B])s_in, out_l, out_r);
    }

    if (late_reverb_active()) {
        for (uint32_t n = 0; n < B; n++) {
            const float fc = 0.5f * s_in[2][n];
            s_bus[0][n] = s_in[0][n] + fc;
            s_bus[1][n] = s_in[1][n] + fc;
        }
        for (uint32_t n = 0; n < B; n++) {
            s_bus[2][n] = s_in[3][n] + s_in[5][n];
            s_bus[3][n] = s_in[4][n] + s_in[6][n];
        }
        for (uint32_t c = 0; top && c < HRTF_TOP_CHANNELS; c++) {
            for (uint32_t n = 0; n < B; n++) {
                s_bus[c][n] += s_in[EAR + c][n];
            }
        }
        late_reverb_process((const float (*)[B])s_bus, out_l, out_r);
    }

    // 5. 150 Hz 以上的左右寬度；低頻維持原狀
    if (p.width != 1.0f || s_g_width != 1.0f) {
        const float al = 1.0f - expf(-2.0f * (float)M_PI * 150.0f / (float)s_dsp_fs);
        float w = s_g_width;
        const float dw = (p.width - w) / (float)B;
        float k = sqrtf(2.0f / (1.0f + w * w));                 // 等功率補償
        for (uint32_t n = 0; n < B; n++) {
            if (dw != 0.0f) {
                w += dw;
                k = sqrtf(2.0f / (1.0f + w * w));
            }
            s_wlp_l += al * (out_l[n] - s_wlp_l);
            s_wlp_r += al * (out_r[n] - s_wlp_r);
            const float hl = out_l[n] - s_wlp_l, hr = out_r[n] - s_wlp_r;
            const float m = 0.5f * (hl + hr), s = 0.5f * (hl - hr) * w;
            out_l[n] = s_wlp_l + k * (m + s);
            out_r[n] = s_wlp_r + k * (m - s);
        }
        s_g_width = p.width;
    }

    // 6. Bypass：ITU-R BS.775 平面降混 (天花板聲道以 -3 dB 併入同側的前 / 後聲道)，切換時於約 20 ms 內交叉淡化
    const float byp_t = p.bypass ? 1.0f : 0.0f;
    if (byp_t != 0.0f || s_bypass_mix != 0.0f) {
        const float k = 0.70710678f;
        float m = s_bypass_mix;
        const float dm = clampf(byp_t - m, -0.125f, 0.125f) / (float)B;
        for (uint32_t n = 0; n < B; n++) {
            const float bl = s_in[0][n] + k * (s_in[2][n] + s_in[3][n] + s_in[5][n]);
            const float br = s_in[1][n] + k * (s_in[2][n] + s_in[4][n] + s_in[6][n]);
            const float tl = top ? k * s_in[EAR][n] + 0.5f * s_in[EAR + 2U][n] : 0.0f;
            const float tr = top ? k * s_in[EAR + 1U][n] + 0.5f * s_in[EAR + 3U][n] : 0.0f;
            m += dm;
            out_l[n] += m * (bl + tl - out_l[n]);
            out_r[n] += m * (br + tr - out_r[n]);
        }
        s_bypass_mix = (fabsf(byp_t - m) < 1.0e-3f) ? byp_t : m;
    }

    // 7. 加入 LFE、音調、音量
    if (p.bass_db != s_bass_db) {
        s_bass_db = p.bass_db;
        s_bass_c = design_shelf(110.0f, (float)s_dsp_fs, s_bass_db, false);
    }
    if (p.treble_db != s_treb_db) {
        s_treb_db = p.treble_db;
        s_treb_c = design_shelf(6000.0f, (float)s_dsp_fs, s_treb_db, true);
    }
    const float gt = HEADROOM * s_gv * host, dg = (gt - s_g_out) / (float)B;
    float g = s_g_out;
    for (uint32_t n = 0; n < B; n++) {
        g += dg;
        out_l[n] = (out_l[n] + s_lfe[n]) * g;
        out_r[n] = (out_r[n] + s_lfe[n]) * g;
    }
    s_g_out = gt;
    tone(&s_bass_c, s_bass_z, p.bass_db, &s_bass_run, out_l, out_r);
    tone(&s_treb_c, s_treb_z, p.treble_db, &s_treb_run, out_l, out_r);

    limiter(out_l, out_r);

    // 8. 留一份給視覺化：除去音量，小音量時圖形仍看得清楚 (限幅器有前視延遲，取最近三個區塊的最大音量)
    if (s_scope) {
        static float v1, v2;
        const float v0 = s_gv * host, vm = fmaxf(v0, fmaxf(v1, v2)), inv = (vm > 1.0e-3f) ? 1.0f / vm : 0.0f;
        v2 = v1;
        v1 = v0;
        const uint32_t pos = atomic_load_explicit(&s_scope_pos, memory_order_relaxed);
        float (*dst)[2] = s_scope + (pos & (SCOPE_FRAMES - 1U));    // 區塊長度整除環形長度，不會跨越結尾
        for (uint32_t n = 0; n < B; n++) {
            dst[n][0] = out_l[n] * inv;
            dst[n][1] = out_r[n] * inv;
        }
        atomic_store_explicit(&s_scope_pos, pos + B, memory_order_release);
    }
}

void hrtf_engine_read_scope(float (*dst)[2], uint32_t n)
{
    if (!s_scope || n > SCOPE_FRAMES / 2U) {
        memset(dst, 0, n * sizeof(*dst));
        return;
    }
    const uint32_t from = (atomic_load_explicit(&s_scope_pos, memory_order_acquire) - n) & (SCOPE_FRAMES - 1U);
    const uint32_t head = (n < SCOPE_FRAMES - from) ? n : SCOPE_FRAMES - from;
    memcpy(dst, s_scope + from, head * sizeof(*dst));
    memcpy(dst + head, s_scope, (n - head) * sizeof(*dst));
}

void hrtf_engine_read_input_hold(float pk[AUDIO_IN_CHANNELS])
{
    for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
        pk[c] = atomic_exchange_explicit(&s_pk_hold[c], 0.0f, memory_order_relaxed);
    }
}

void hrtf_engine_read_meters(hrtf_meters_t *m)
{
    for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
        m->in_peak[c] = atomic_exchange_explicit(&s_pk_in[c], 0.0f, memory_order_relaxed);
    }
    for (uint32_t c = 0; c < AUDIO_OUT_CHANNELS; c++) {
        m->out_peak[c] = atomic_exchange_explicit(&s_pk_out[c], 0.0f, memory_order_relaxed);
    }
    m->limiter_db = 20.0f * log10f(fmaxf(atomic_exchange_explicit(&s_lim_min, 1.0f, memory_order_relaxed), 1e-3f));
    m->active_taps = atomic_load_explicit(&s_active_taps, memory_order_relaxed);
}
