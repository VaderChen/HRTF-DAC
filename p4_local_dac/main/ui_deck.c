#include "ui_deck.h"
#include "dsp_port.h"
#include "ui_rotate.h"

#include <math.h>
#include <string.h>

// 三層：底圖 (不動) → 加上磁帶捲或唱臂 (偶爾更新) → 轉盤與唱片標籤 (每個畫面更新)。
// 前兩層為 XRGB8888，最後以抖色轉為面板的 RGB565；每個畫面只重畫轉動的圓，其餘部分不動。
// 座標以畫布左上角的像素中心為原點
#define W_MAX       412
#define H_MAX       338
#define TEX         208                 // 轉動部分的貼圖邊長，為畫面尺寸的兩倍，旋轉後仍清楚
#define TEX_C       ((TEX - 1) * 0.5f)
#define DEG         ((float)M_PI / 180.0f)

#define TAPE_SPEED  47.6f               // mm/s
#define TAPE_SIDE   1800.0f             // 一面 30 分鐘，播完自動換向
#define LP_SPEED    (200.0f * DEG)      // 33 1/3 rpm
#define LP_SIDE     1200.0f             // 一面 20 分鐘，播完唱臂回到最外圈
#define SPIN_TIME   0.35f               // 啟動與停止的時間常數 (秒)
#define STEPS       256.0f              // 磁帶捲與唱臂在一面之中的更新次數
#define HUB_MM      9.6f                // 錄音帶尺寸 (mm)，外殼為 100 x 64
#define PACK_MIN    11.0f
#define PACK_MAX    22.5f
#define REEL_DX     21.25f
#define BANDS       32                  // 透明窗與唱臂分段更新，每個畫面最多一段 (約 1 秒換完)，繪圖時間才不會忽長忽短

enum { TAPE, LP, DECKS };

typedef struct {
    float    x, y, hw, hh, r;           // 中心、半寬、半高、圓角
    uint32_t c0, c1;                    // 上緣到下緣的漸層
    float    opa;
    float    deg;                       // 順時針旋轉
    float    taper;                     // 每往下 1 px，左右各增加的寬度
    float    line;                      // 大於 0：只畫邊緣內側這個寬度的框線
    float    soft;                      // 邊緣柔化的寬度 (陰影)；0 為一般的反鋸齒
} shape_t;

static ui_vis_style_t s_st;
static lv_obj_t *s_canvas[DECKS];
static int32_t   s_w, s_h;
static uint32_t *s_base[DECKS], *s_tex[DECKS], *s_still;
static uint16_t *s_out;
static bool      s_drawn[DECKS];        // 底圖與貼圖已依目前的配色與尺寸畫好
static struct { uint32_t *px; int32_t w; lv_area_t clip; } s_to;        // 目前的繪圖對象

static float     s_run, s_reel[2], s_lp_angle;      // 轉速 (0 ~ 1) 與角度，旋轉畫面後接續
static float     s_tape_pos, s_tape_dir = 1.0f, s_lp_pos, s_arm;        // 一面之中的位置 (0 ~ 1)
static float     s_tape_shown[BANDS], s_arm_shown[BANDS];              // 各段在畫面上的位置
static uint32_t  s_band;
static uint32_t  s_tick;

static struct { float k, x, y; shape_t window; } s_tp;                  // 錄音帶：每 mm 的像素、外殼左上角
static struct { float r, cx, cy, px, py, len, out, in, label; } s_lp;   // 唱片半徑與圓心、唱臂支點與長度、最外與最內圈的角度

// =============================================================================
// 繪圖
// =============================================================================
static uint32_t rgb(lv_color_t c) { return 0xFF000000U | (uint32_t)c.red << 16 | (uint32_t)c.green << 8 | c.blue; }

static inline uint32_t blend(uint32_t a, uint32_t b, uint32_t t)        // t：0 (a) ~ 256 (b)
{
    const uint32_t rb = ((a & 0xFF00FFU) * (256U - t) + (b & 0xFF00FFU) * t) >> 8, g = ((a & 0xFF00U) * (256U - t) + (b & 0xFF00U) * t) >> 8;
    return 0xFF000000U | (rb & 0xFF00FFU) | (g & 0xFF00U);
}

static uint32_t mix(uint32_t a, uint32_t b, float t) { return blend(a, b, (uint32_t)(t * 256.0f + 0.5f)); }
static uint32_t light(uint32_t c, float t)           { return mix(c, 0xFFFFFFU, t); }
static uint32_t dark(uint32_t c, float t)            { return mix(c, 0x000000U, t); }
static float    luma(uint32_t c) { return (0.299f * (float)(c >> 16 & 255U) + 0.587f * (float)(c >> 8 & 255U) + 0.114f * (float)(c & 255U)) / 255.0f; }

static void draw_to(uint32_t *px, int32_t w, int32_t h)
{
    s_to.px = px;
    s_to.w = w;
    s_to.clip = (lv_area_t){ 0, 0, w - 1, h - 1 };
}

static shape_t shape(float x, float y, float hw, float hh, float r, uint32_t c0, uint32_t c1, float opa)
{
    return (shape_t){ .x = x, .y = y, .hw = hw, .hh = hh, .r = r, .c0 = c0, .c1 = c1, .opa = opa };
}

typedef struct { float cs, sn, bw, bh, k; } edge_t;
static edge_t edge_of(const shape_t *s)
{
    return (edge_t){ cosf(s->deg * DEG), sinf(s->deg * DEG), s->hw - s->r, s->hh - s->r, 1.0f / fmaxf(s->soft, 1.0f) };
}

// 圓角矩形 (含圓、膠囊、梯形、框線與陰影) 在一點的覆蓋率
static inline float cover(const shape_t *s, const edge_t *e, float dx, float dy, float *ly)
{
    const float x = dx * e->cs + dy * e->sn, y = dy * e->cs - dx * e->sn;
    const float qx = fabsf(x) - e->bw - s->taper * y, qy = fabsf(y) - e->bh;
    float d = (qx > 0.0f && qy > 0.0f ? sqrtf(qx * qx + qy * qy) : fmaxf(qx, qy)) - s->r;
    if (s->line > 0.0f) {
        d = fabsf(d + 0.5f * s->line) - 0.5f * s->line;
    }
    *ly = y;
    const float c = fminf(fmaxf(0.5f - d * e->k, 0.0f), 1.0f);
    return s->soft > 0.0f ? c * c * (3.0f - 2.0f * c) : c;
}

static lv_area_t bounds(const shape_t *s)
{
    const float a = fabsf(cosf(s->deg * DEG)), b = fabsf(sinf(s->deg * DEG)), w = s->hw + fabsf(s->taper) * s->hh, m = 0.5f * s->soft + 1.0f;
    const float ex = w * a + s->hh * b + m, ey = w * b + s->hh * a + m;
    return (lv_area_t){ LV_MAX((int32_t)floorf(s->x - ex), s_to.clip.x1), LV_MAX((int32_t)floorf(s->y - ey), s_to.clip.y1),
                        LV_MIN((int32_t)ceilf(s->x + ex), s_to.clip.x2), LV_MIN((int32_t)ceilf(s->y + ey), s_to.clip.y2) };
}

// 旋轉的圖形在高度 dy 處可能碰到的範圍：細長的唱臂只佔外框的一小部分，不必逐點檢查整個外框
static void narrow(const shape_t *s, const edge_t *e, float dy, int32_t *x1, int32_t *x2)
{
    const float m = 0.5f * s->soft + 1.0f, w = s->hw + fabsf(s->taper) * s->hh + m, h = s->hh + m;
    if (fabsf(e->cs) > 0.01f) {
        const float mid = s->x - dy * e->sn / e->cs, half = w / fabsf(e->cs);
        *x1 = LV_MAX(*x1, (int32_t)floorf(mid - half));
        *x2 = LV_MIN(*x2, (int32_t)ceilf(mid + half));
    }
    if (fabsf(e->sn) > 0.01f) {
        const float mid = s->x + dy * e->cs / e->sn, half = h / fabsf(e->sn);
        *x1 = LV_MAX(*x1, (int32_t)floorf(mid - half));
        *x2 = LV_MIN(*x2, (int32_t)ceilf(mid + half));
    }
}

// 未旋轉的圖形在高度 dy 處，距邊緣至少 m 的半寬；沒有時為負值
static float inner(const shape_t *s, float dy, float m)
{
    const float t = fabsf(dy) - (s->hh - s->r), q = s->r - m;
    if (t <= 0.0f) {
        return s->hw - m;
    }
    return t < q ? s->hw - s->r + sqrtf(q * q - t * t) : -1.0f;
}

static void paint_in(const shape_t *s, const shape_t *in)       // in：只畫在此範圍內，可為 NULL
{
    const edge_t e = edge_of(s), ei = in ? edge_of(in) : e;
    const lv_area_t a = bounds(s);
    const float kt = 128.0f / s->hh, m = 0.5f * fmaxf(s->soft, 1.0f) + s->line;
    const bool plain = !in && s->deg == 0.0f && s->taper == 0.0f;
    const uint32_t full = (uint32_t)(s->opa * 256.0f + 0.5f);
    float ly, unused;
    for (int32_t y = a.y1; y <= a.y2; y++) {
        uint32_t *p = s_to.px + y * s_to.w;
        const float dy = (float)y - s->y, solid = plain && fabsf(dy) <= s->hh - m ? inner(s, dy, m) : -1.0f;
        const int32_t from = LV_MAX((int32_t)ceilf(s->x - solid), a.x1), to = solid > 0.0f ? LV_MIN((int32_t)floorf(s->x + solid), a.x2) : from - 1;
        if (to >= from && s->line == 0.0f) {                    // 內部整列同色，不必逐點計算；框線的內部則是空的
            const uint32_t c = blend(s->c0, s->c1, (uint32_t)fminf(fmaxf(128.0f + dy * kt, 0.0f), 256.0f));
            for (int32_t x = from; x <= to; x++) {
                p[x] = full == 256U ? c : blend(p[x], c, full);
            }
        }
        int32_t x1 = a.x1, x2 = a.x2;
        if (s->deg != 0.0f) {
            narrow(s, &e, dy, &x1, &x2);
        }
        for (int32_t x = x1; x <= x2; x++) {
            if (x == from && to >= from) {
                x = to;
                continue;
            }
            float c = cover(s, &e, (float)x - s->x, (float)y - s->y, &ly) * s->opa;
            if (c > 0.0f && in) {
                c *= cover(in, &ei, (float)x - in->x, (float)y - in->y, &unused);
            }
            if (c > 0.0f) {
                const float t = fminf(fmaxf(128.0f + ly * kt, 0.0f), 256.0f);
                p[x] = blend(p[x], blend(s->c0, s->c1, (uint32_t)t), (uint32_t)(c * 256.0f + 0.5f));
            }
        }
    }
}

static void paint(shape_t s) { paint_in(&s, NULL); }

static void disc(float x, float y, float r, uint32_t c0, uint32_t c1, float opa) { paint(shape(x, y, r, r, r, c0, c1, opa)); }
static void ring(float x, float y, float r, float w, uint32_t c0, uint32_t c1, float opa) { paint((shape_t){ x, y, r, r, r, c0, c1, opa, .line = w }); }

// 細密同心圓的反光：唱片溝槽與磁帶捲。亮部是方向固定的扇形，不隨轉動改變
static inline uint32_t groove(float dx, float dy, float r, uint32_t base, uint32_t shine, float amount, const float *tone)
{
    static const float lx = 0.469f, ly = -0.883f, mx = 0.970f, my = 0.242f;     // 主光 -62 度、副光 14 度
    const float n = 1.0f / fmaxf(r, 1.0f);
    float u = (dx * lx + dy * ly) * n, v = (dx * mx + dy * my) * n;
    u *= u; u *= u; u *= u;                         // 8 次方：窄的扇形
    v *= v; v *= v; v *= v; v *= v;
    const int32_t i = (int32_t)r;
    const float g = tone[i] + (r - (float)i) * (tone[i + 1] - tone[i]);
    return blend(base, shine, (uint32_t)(256.0f * fminf(amount * g * (0.10f + 0.30f * u + 0.70f * u * u * u + 0.45f * v), 1.0f)));
}

static void grooves(float cx, float cy, float r1, uint32_t base, uint32_t shine, float amount, const float *tone, const shape_t *in)
{
    const shape_t s = shape(cx, cy, r1, r1, r1, base, base, 1.0f);
    const edge_t ei = edge_of(in);
    const lv_area_t a = bounds(&s);
    float unused;
    for (int32_t y = a.y1; y <= a.y2; y++) {
        uint32_t *p = s_to.px + y * s_to.w;
        for (int32_t x = a.x1; x <= a.x2; x++) {
            const float dx = (float)x - cx, dy = (float)y - cy, r = sqrtf(dx * dx + dy * dy);
            float c = fminf(r1 + 0.5f - r, 1.0f);
            if (c > 0.0f) {
                c *= cover(in, &ei, (float)x - in->x, (float)y - in->y, &unused);
            }
            if (c > 0.0f) {
                p[x] = blend(p[x], groove(dx, dy, r, base, shine, amount, tone), (uint32_t)(c * 256.0f + 0.5f));
            }
        }
    }
}

// 整張唱片：反光對圓心對稱，只需計算一半
static void record(int32_t cx, int32_t cy, float r1, uint32_t base, uint32_t shine, float amount, const float *tone)
{
    const int32_t n = (int32_t)ceilf(r1);
    uint32_t *const mid = s_to.px + cy * s_to.w + cx;
    for (int32_t dy = -n; dy <= 0; dy++) {
        for (int32_t dx = -n; dx <= n; dx++) {
            const float r = sqrtf((float)(dx * dx + dy * dy)), c = fminf(r1 + 0.5f - r, 1.0f);
            if (c > 0.0f) {
                const uint32_t color = groove((float)dx, (float)dy, r, base, shine, amount, tone), t = (uint32_t)(c * 256.0f + 0.5f);
                uint32_t *const p = mid + dy * s_to.w + dx, *const q = mid - dy * s_to.w - dx;
                *p = blend(*p, color, t);
                *q = blend(*q, color, t);
            }
        }
    }
}

// 文字以 LVGL 畫入同一塊記憶體；(x, y) 為文字中心
static void print(uint32_t *px, int32_t w, int32_t h, const char *t, const lv_font_t *font, uint32_t color, float x, float y)
{
    lv_obj_t *c = lv_canvas_create(lv_screen_active());
    lv_canvas_set_buffer(c, px, w, h, LV_COLOR_FORMAT_ARGB8888);
    lv_layer_t la;
    lv_canvas_init_layer(c, &la);
    lv_point_t size;
    lv_text_get_size(&size, t, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = t;
    d.font = font;
    d.color = lv_color_hex(color & 0xFFFFFFU);
    const int32_t x1 = (int32_t)lroundf(x) - size.x / 2, y1 = (int32_t)lroundf(y) - size.y / 2;
    const lv_area_t a = { x1, y1, x1 + size.x, y1 + size.y };
    lv_draw_label(&la, &d, &a);
    lv_canvas_finish_layer(c, &la);
    lv_obj_delete(c);
}

// =============================================================================
// 輸出到畫布
// =============================================================================
// 有序抖色：暗部漸層在 RGB565 不會出現色帶。門檻避開兩端，面板能直接顯示的顏色 (例如卡片底色) 保持不變
static inline uint16_t to565(uint32_t c, int32_t x, int32_t y)
{
    static const uint16_t thr[4][4] = {
        #define T(n) ((n + 3) * 65536 / 21)
        { T(0), T(8), T(2), T(10) }, { T(12), T(4), T(14), T(6) }, { T(3), T(11), T(1), T(9) }, { T(15), T(7), T(13), T(5) },
        #undef T
    };
    const uint32_t t = thr[y & 3][x & 3];
    const uint32_t r = ((c >> 16 & 255U) * 7967U + t) >> 16, g = ((c >> 8 & 255U) * 16191U + t) >> 16, b = ((c & 255U) * 7967U + t) >> 16;
    return (uint16_t)(r << 11 | g << 5 | b);
}

static void invalidate(int deck, const lv_area_t *a)
{
    lv_area_t c;
    lv_obj_get_coords(s_canvas[deck], &c);
    const lv_area_t t = { c.x1 + a->x1, c.y1 + a->y1, c.x1 + a->x2, c.y1 + a->y2 };
    lv_obj_invalidate_area(s_canvas[deck], &t);
}

static void copy_out(const lv_area_t *a)
{
    for (int32_t y = a->y1; y <= a->y2; y++) {
        const uint32_t *p = s_still + y * s_w;
        uint16_t *q = s_out + y * s_w;
        for (int32_t x = a->x1; x <= a->x2; x++) {
            q[x] = to565(p[x], x, y);
        }
    }
}

// 將貼圖轉到 angle 後畫在 (cx, cy)。光線固定來自左上方，因此明暗不隨貼圖轉動
static void spin(int deck, int32_t cx, int32_t cy, float r, float angle)
{
    const uint32_t *const tex = s_tex[deck];
    const float cs = cosf(angle), sn = sinf(angle), rim = (r - 0.5f) * (r - 0.5f);
    const int32_t n = (int32_t)ceilf(r), du = (int32_t)lroundf(cs * 131072.0f), dv = (int32_t)lroundf(-sn * 131072.0f);
    const int32_t ds = (int32_t)lroundf(-20.0f * 65536.0f / r);
    for (int32_t dy = -n; dy <= n; dy++) {
        const float half2 = (r + 0.5f) * (r + 0.5f) - (float)(dy * dy);
        if (half2 <= 0.0f) {
            continue;
        }
        const int32_t half = (int32_t)sqrtf(half2), y = cy + dy;
        int32_t u = (int32_t)lroundf((TEX_C + 2.0f * ((float)-half * cs + (float)dy * sn)) * 65536.0f);
        int32_t v = (int32_t)lroundf((TEX_C + 2.0f * ((float)half * sn + (float)dy * cs)) * 65536.0f);
        int32_t shade = 234 * 65536 + ds * (dy - half);
        const uint32_t *bg = s_still + y * s_w + cx;
        uint16_t *q = s_out + y * s_w + cx;
        for (int32_t dx = -half; dx <= half; dx++, u += du, v += dv, shade += ds) {
            const uint32_t *t = tex + (v >> 16) * TEX + (u >> 16);
            const uint32_t fu = (uint32_t)u >> 8 & 255U, fv = (uint32_t)v >> 8 & 255U;
            uint32_t c = blend(blend(t[0], t[1], fu), blend(t[TEX], t[TEX + 1], fu), fv);
            c = blend(0U, c, (uint32_t)LV_MIN(shade >> 16, 256));
            const float d2 = (float)(dx * dx + dy * dy);
            if (d2 > rim) {
                c = blend(bg[dx], c, (uint32_t)(256.0f * fminf(fmaxf(r + 0.5f - sqrtf(d2), 0.0f), 1.0f)));
            }
            q[dx] = to565(c, cx + dx, y);
        }
    }
    const lv_area_t a = { cx - n, cy - n, cx + n, cy + n };
    invalidate(deck, &a);
}

// =============================================================================
// 錄音帶
// =============================================================================
#define MM(v)   ((v) * s_tp.k)
static float tx(float mm) { return s_tp.x + MM(mm); }
static float ty(float mm) { return s_tp.y + MM(mm); }
static shape_t box(float x1, float y1, float x2, float y2, float r, uint32_t c0, uint32_t c1)       // mm
{
    return shape(tx(0.5f * (x1 + x2)), ty(0.5f * (y1 + y2)), MM(0.5f * (x2 - x1)), MM(0.5f * (y2 - y1)), MM(r), c0, c1, 1.0f);
}
static int32_t reel_x(int i) { return (int32_t)lroundf(tx(i ? 50.0f + REEL_DX : 50.0f - REEL_DX)); }
static int32_t reel_y(void)  { return (int32_t)lroundf(ty(29.0f)); }

// 磁帶捲的半徑 (mm)：兩捲的面積和固定
static float pack_r(int i, float pos)
{
    const float full = PACK_MAX * PACK_MAX, empty = PACK_MIN * PACK_MIN;
    return sqrtf(i ? empty + pos * (full - empty) : full - pos * (full - empty));
}

static void draw_tape_base(void)
{
    const uint32_t card = rgb(s_st.card), body = luma(card) > 0.5f ? 0xFF3B3B40U : mix(card, rgb(s_st.text), 0.24f), ink = 0xFF2E2925U;
    const uint32_t stripe[3] = { rgb(s_st.accent), rgb(s_st.out), rgb(s_st.top) };
    shape_t s = box(0, 0, 100, 64, 3.4f, 0xFF000000U, 0xFF000000U);     // 陰影
    s.y += 5.0f; s.soft = 16.0f; s.opa = 0.42f; paint(s);
    paint(box(0, 0, 100, 64, 3.4f, light(body, 0.16f), dark(body, 0.22f)));                 // 外殼：受光邊、主體、內框線
    paint(box(0.35f, 0.45f, 99.65f, 63.6f, 3.1f, light(body, 0.05f), dark(body, 0.10f)));
    s = box(1.7f, 1.7f, 98.3f, 62.3f, 2.2f, dark(body, 0.35f), light(body, 0.14f)); s.line = 1.0f; s.opa = 0.7f; paint(s);

    // 下方的梯形與導孔
    s = box(23.5f, 52.8f, 76.5f, 64.0f, 0.8f, 0xFF000000U, 0xFF000000U); s.taper = 0.18f; s.soft = 6.0f; s.opa = 0.35f; paint(s);
    s = box(23.5f, 53.0f, 76.5f, 63.9f, 0.8f, light(body, 0.20f), dark(body, 0.04f)); s.taper = 0.18f; paint(s);
    s.line = 1.0f; s.c0 = light(body, 0.38f); s.c1 = dark(body, 0.25f); paint(s);
    for (int i = 0; i < 4; i++) {
        static const float at[4] = { 30.0f, 40.0f, 60.0f, 70.0f };
        const bool square = i == 1 || i == 2;
        const float r = square ? 1.5f : 2.1f, y = square ? 60.3f : 59.4f;
        paint(box(at[i] - r - 0.35f, y - r - 0.35f, at[i] + r + 0.35f, y + r + 0.35f, square ? 0.7f : r + 0.35f, dark(body, 0.4f), light(body, 0.35f)));
        paint(box(at[i] - r, y - r, at[i] + r, y + r, square ? 0.4f : r, dark(body, 0.75f), dark(body, 0.55f)));
    }

    // 螺絲
    for (int i = 0; i < 5; i++) {
        static const float at[5][3] = { { 4.6f, 4.6f, 20 }, { 95.4f, 4.6f, 65 }, { 4.6f, 59.4f, 50 }, { 95.4f, 59.4f, 10 }, { 50.0f, 58.2f, 35 } };
        const float x = tx(at[i][0]), y = ty(at[i][1]), r = MM(1.75f);
        disc(x, y, r + 1.0f, dark(body, 0.45f), light(body, 0.18f), 1.0f);
        disc(x, y, r, 0xFFD9DADCU, 0xFF85888DU, 1.0f);
        for (int j = 0; j < 2; j++) {
            paint((shape_t){ x, y, r * 0.72f, 0.75f, 0.3f, 0xFF3C3E42U, 0xFF3C3E42U, 1.0f, .deg = at[i][2] + 90.0f * (float)j });
        }
    }

    // 標籤貼紙：上方書寫欄、三色飾帶、下方小字
    s = box(7.5f, 5.0f, 92.5f, 50.6f, 1.6f, 0xFF000000U, 0xFF000000U); s.y += 1.0f; s.soft = 4.0f; s.opa = 0.45f; paint(s);
    const shape_t paper = box(7.5f, 5.0f, 92.5f, 50.6f, 1.6f, 0xFFF7F0E2U, 0xFFE6DCC8U);
    paint(paper);
    for (int i = 0; i < 3; i++) {
        const float y = 32.6f + 4.2f * (float)i;
        const shape_t b = box(7.5f, y, 92.5f, y + 4.2f, 0, light(stripe[i], 0.08f), dark(stripe[i], 0.06f));
        paint_in(&b, &paper);
    }
    s = box(20.0f, 13.6f, 80.0f, 13.6f, 0, ink, ink); s.hh = 0.5f; s.opa = 0.35f; paint(s);
    s = box(10.0f, 7.2f, 17.4f, 14.6f, 1.0f, ink, ink); paint(s);
    print(s_to.px, s_w, s_h, "A", &lv_font_montserrat_20, 0xF7F0E2U, tx(13.7f), ty(10.9f) + 1.0f);
    print(s_to.px, s_w, s_h, "HRTF DAC", &lv_font_montserrat_16, ink, tx(50.0f), ty(10.4f));
    print(s_to.px, s_w, s_h, "60", &lv_font_montserrat_16, ink, tx(87.0f), ty(11.0f));
    print(s_to.px, s_w, s_h, "STEREO", &lv_font_montserrat_14, ink, tx(50.0f), ty(47.8f));

    // 透明窗
    s_tp.window = box(17.0f, 17.6f, 83.0f, 40.4f, 3.0f, 0xFF1B1715U, 0xFF2A2421U);
    s = s_tp.window; s.hw += MM(1.3f); s.hh += MM(1.3f); s.r += MM(1.3f);
    s.c0 = dark(body, 0.45f); s.c1 = light(body, 0.30f); paint(s);
    s = s_tp.window; s.hw += 1.0f; s.hh += 1.0f; s.r += 1.0f; s.c0 = 0xFF0C0A09U; s.c1 = dark(body, 0.2f); paint(s);
    paint(s_tp.window);
}

// 轉盤貼圖：白色塑膠圈、六個齒、夾住磁帶頭的缺口
static void draw_hub(void)
{
    const float k = 2.0f * s_tp.k, r = HUB_MM * k, hole = 5.6f * k;
    disc(TEX_C, TEX_C, r + 3.0f, 0xFFDAD5CBU, 0xFFDAD5CBU, 1.0f);
    ring(TEX_C, TEX_C, r + 3.0f, 5.0f, 0xFF9C968BU, 0xFF9C968BU, 1.0f);
    disc(TEX_C, TEX_C, r * 0.88f, 0xFFF4F1EAU, 0xFFF4F1EAU, 1.0f);
    ring(TEX_C, TEX_C, r * 0.88f, 2.0f, 0xFFBDB7ABU, 0xFFBDB7ABU, 1.0f);
    const float c = 0.5f * (r * 0.88f + hole);
    for (int i = 0; i < 3; i++) {                       // 一個夾片與兩個小孔：不對稱，看得出轉動
        const float a = (float)(i * 120 - 90), x = TEX_C + c * cosf(a * DEG), y = TEX_C + c * sinf(a * DEG);
        if (i == 0) {
            const uint32_t mark = rgb(s_st.accent);
            paint((shape_t){ TEX_C + 0.80f * r * cosf(a * DEG), TEX_C + 0.80f * r * sinf(a * DEG), 0.26f * r, 0.20f * r, 0.06f * r, mark, mark, 1.0f, .deg = a + 90.0f });
        } else {
            disc(x, y, 0.085f * r, 0xFF8E887DU, 0xFF8E887DU, 1.0f);
        }
    }
    disc(TEX_C, TEX_C, hole + 2.0f, 0xFFA8A297U, 0xFFA8A297U, 1.0f);
    disc(TEX_C, TEX_C, hole, 0xFF14110FU, 0xFF14110FU, 1.0f);
    for (int i = 0; i < 6; i++) {
        const float a = (float)(i * 60), d = 0.80f * hole;
        paint((shape_t){ TEX_C + d * cosf(a * DEG), TEX_C + d * sinf(a * DEG), 0.26f * hole, 0.13f * hole, 0.05f * hole, 0xFFF4F1EAU, 0xFFF4F1EAU, 1.0f, .deg = a });
    }
}

// 透明窗的其中一段：磁帶捲、刻度與玻璃反光
static lv_area_t draw_packs(uint32_t band)
{
    static float tone[128];
    const shape_t *const w = &s_tp.window;
    if (tone[0] == 0.0f) {
        for (int i = 0; i < 128; i++) tone[i] = 0.75f + 0.25f * sinf((float)i * 2.4f) * sinf((float)i * 0.37f);
    }
    draw_to(s_still, s_w, s_h);
    const lv_area_t all = bounds(w);
    const int32_t h = all.y2 - all.y1 + 1;
    const lv_area_t a = { all.x1, all.y1 + h * (int32_t)band / BANDS, all.x2, all.y1 + h * (int32_t)(band + 1U) / BANDS - 1 };
    s_to.clip = a;
    for (int32_t y = a.y1; y <= a.y2; y++) {
        memcpy(s_still + y * s_w + a.x1, s_base[TAPE] + y * s_w + a.x1, (size_t)(a.x2 - a.x1 + 1) * sizeof(*s_still));
    }
    for (int i = 0; i < 2; i++) {
        const float x = (float)reel_x(i), y = (float)reel_y(), r = MM(pack_r(i, s_tape_shown[band]));
        const shape_t shadow = { x + 1.0f, y + 2.0f, r + 2.0f, r + 2.0f, r + 2.0f, 0xFF000000U, 0xFF000000U, 0.6f, .soft = 7.0f };
        paint_in(&shadow, w);
        grooves(x, y, r, 0xFF3A2A20U, 0xFFC9A98CU, 0.62f, tone, w);
        const shape_t rim = { x, y, r, r, r, 0xFF8A6D58U, 0xFF1F1611U, 0.8f, .line = 1.0f };
        paint_in(&rim, w);
        const shape_t under = { x, y + 1.0f, MM(HUB_MM) + 3.0f, MM(HUB_MM) + 3.0f, MM(HUB_MM) + 3.0f, 0xFF000000U, 0xFF000000U, 0.55f, .soft = 6.0f };
        paint_in(&under, w);
    }
    for (int i = -4; i <= 4; i++) {                     // 剩餘長度的刻度
        const float h = i % 2 ? 1.2f : 2.2f;
        shape_t t = box(50.0f + 2.1f * (float)i, 38.6f - h, 50.0f + 2.1f * (float)i, 38.6f, 0, 0xFFF7F0E2U, 0xFFF7F0E2U);
        t.hw = 0.6f; t.opa = 0.75f; paint(t);
    }
    shape_t g = *w;                                     // 上半部的反光與斜向光帶
    g.y -= 0.5f * g.hh; g.hh *= 0.5f; g.c0 = g.c1 = 0xFFFFFFFFU; g.opa = 0.07f; paint_in(&g, w);
    const shape_t beam = { w->x - 0.02f * w->hw, w->y, 0.085f * w->hw, 2.0f * w->hh, 0, 0xFFFFFFFFU, 0xFFFFFFFFU, 0.10f, .deg = 28.0f };
    paint_in(&beam, w);
    return a;
}

// =============================================================================
// 黑膠唱片
// =============================================================================
static float arm_deg(float pos) { return s_lp.out + pos * (s_lp.in - s_lp.out); }

static void draw_lp_base(void)
{
    static float tone[200];
    const uint32_t card = rgb(s_st.card), text = rgb(s_st.text), accent = rgb(s_st.accent);
    const bool bright = luma(card) > 0.5f;
    const uint32_t plinth = bright ? mix(rgb(s_st.track), 0xFFFFFFFFU, 0.35f) : mix(card, text, 0.17f);
    const float w = (float)s_w, h = (float)s_h, r = s_lp.r, cx = s_lp.cx, cy = s_lp.cy;
    const shape_t deck = shape(0.5f * (w - 1.0f), 0.5f * (h - 1.0f) - 3.0f, 0.5f * w - 6.0f, 0.5f * h - 7.0f, 14.0f, light(plinth, 0.14f), dark(plinth, 0.16f), 1.0f);
    shape_t s = deck;
    s.y += 5.0f; s.c0 = s.c1 = 0xFF000000U; s.soft = 14.0f; s.opa = bright ? 0.30f : 0.50f; paint(s);
    paint(deck);
    s = deck; s.line = 1.2f; s.c0 = light(plinth, 0.55f); s.c1 = dark(plinth, 0.35f); paint(s);
    s = deck; s.hw -= 5.0f; s.hh -= 5.0f; s.r -= 5.0f; s.line = 1.0f; s.c0 = dark(plinth, 0.18f); s.c1 = light(plinth, 0.20f); s.opa = 0.8f; paint(s);

    // 轉盤：陰影、金屬外圈與頻閃點
    paint((shape_t){ cx + 2.0f, cy + 4.0f, r + 8.0f, r + 8.0f, r + 8.0f, 0xFF000000U, 0xFF000000U, 0.50f, .soft = 14.0f });
    disc(cx, cy, r + 6.0f, 0xFFF1F2F4U, 0xFF7C8088U, 1.0f);
    disc(cx, cy, r + 5.0f, 0xFFB9BCC2U, 0xFF5F636BU, 1.0f);
    const int dots = (int)(r * 0.9f);
    for (int i = 0; i < dots; i++) {
        const float a = (float)i * 2.0f * (float)M_PI / (float)dots;
        disc(cx + (r + 3.0f) * cosf(a), cy + (r + 3.0f) * sinf(a), 1.0f, 0xFF2A2C30U, 0xFF2A2C30U, 0.85f);
    }

    // 唱片：曲間的空白較暗，外緣與標籤旁為平滑面
    uint32_t seed = 7;
    for (int i = 0; i < 200; i++) {
        seed = seed * 1103515245U + 12345U;
        const float q = ((float)i - s_lp.label) / (r - s_lp.label);
        float g = 0.62f + 0.38f * (float)(seed >> 16 & 1023U) / 1023.0f;
        static const float gap[] = { 0.30f, 0.47f, 0.66f, 0.82f };
        for (int j = 0; j < 4; j++) {
            if (fabsf((q - gap[j]) * (r - s_lp.label)) < 1.0f) g = 0.12f;
        }
        tone[i] = q < 0.14f || q > 0.965f ? 0.40f : g;
    }
    record((int32_t)cx, (int32_t)cy, r, 0xFF0D0D0FU, mix(0xFFF2F4F8U, accent, 0.18f), 0.62f, tone);
    ring(cx, cy, r, 1.4f, 0xFF7D818AU, 0xFF050506U, 0.9f);
    ring(cx, cy, s_lp.label + 3.0f, 1.0f, 0xFF050506U, 0xFF3A3C42U, 0.8f);

    // 唱臂底座
    const float px = s_lp.px, py = s_lp.py;
    paint((shape_t){ px + 1.0f, py + 3.0f, 31.0f, 31.0f, 31.0f, 0xFF000000U, 0xFF000000U, 0.35f, .soft = 9.0f });
    disc(px, py, 28.0f, light(plinth, 0.40f), dark(plinth, 0.40f), 1.0f);
    disc(px, py, 26.5f, dark(plinth, 0.20f), light(plinth, 0.06f), 1.0f);
    disc(px, py, 20.0f, 0xFFDADCE0U, 0xFF6E727AU, 1.0f);
    disc(px, py, 18.5f, 0xFF8D9198U, 0xFFB9BCC2U, 1.0f);

    // 右下角的音高滑桿，左下角的開關
    const float sx = w - 34.0f, sy = h - 62.0f - 0.06f * h, sh = 0.13f * h + 8.0f;
    paint(shape(sx, sy, 13.0f, sh + 9.0f, 5.0f, dark(plinth, 0.30f), light(plinth, 0.25f), 1.0f));
    paint(shape(sx, sy, 12.0f, sh + 8.0f, 4.0f, dark(plinth, 0.10f), plinth, 1.0f));
    paint(shape(sx, sy, 1.6f, sh, 1.6f, 0xFF08080AU, 0xFF2A2C30U, 1.0f));
    for (int i = -3; i <= 3; i++) {
        paint(shape(sx + 8.0f, sy + (float)i * sh / 3.4f, i ? 1.5f : 2.5f, 0.5f, 0, text, text, 0.55f));
    }
    paint((shape_t){ sx, sy + 2.0f, 9.0f, 5.5f, 2.0f, 0xFF000000U, 0xFF000000U, 0.5f, .soft = 5.0f });
    paint(shape(sx, sy, 8.5f, 5.0f, 1.5f, 0xFFF1F2F4U, 0xFF83878FU, 1.0f));
    paint(shape(sx, sy, 8.5f, 0.8f, 0, accent, accent, 1.0f));
    const float bx = 27.0f, by = h - 31.0f;
    paint(shape(bx, by, 11.0f, 11.0f, 4.0f, dark(plinth, 0.40f), light(plinth, 0.30f), 1.0f));
    paint(shape(bx, by, 9.5f, 9.5f, 3.0f, 0xFFECEEF1U, 0xFF9296A0U, 1.0f));
    disc(bx, 24.0f, 6.0f, accent, accent, 0.25f);       // 電源燈
    disc(bx, 24.0f, 3.2f, light(accent, 0.45f), accent, 1.0f);
}

// 標籤貼圖：上半主色、下半米白，中間兩道飾帶
static void draw_label(void)
{
    const uint32_t accent = rgb(s_st.accent), paper = 0xFFF5EEDFU, ink = 0xFF2E2925U, on = luma(accent) > 0.55f ? ink : 0xFFFFFFFFU;
    const float r = 2.0f * s_lp.label;
    const shape_t all = shape(TEX_C, TEX_C, r + 3.0f, r + 3.0f, r + 3.0f, paper, paper, 1.0f);
    paint(all);
    const shape_t top = shape(TEX_C, TEX_C - 0.5f * r - 4.0f, r + 4.0f, 0.5f * r + 4.0f, 0, accent, accent, 1.0f);
    paint_in(&top, &all);
    for (int i = 0; i < 2; i++) {
        const uint32_t c = rgb(i ? s_st.top : s_st.out);
        const shape_t band = shape(TEX_C, TEX_C + 0.045f * r + 0.09f * r * (float)i, r + 4.0f, 0.045f * r, 0, c, c, 1.0f);
        paint_in(&band, &all);
    }
    ring(TEX_C, TEX_C, r * 0.93f, 1.6f, ink, ink, 0.45f);
    print(s_to.px, TEX, TEX, "HRTF DAC", r > 85.0f ? &lv_font_montserrat_28 : &lv_font_montserrat_20, on, TEX_C, TEX_C - 0.47f * r);
    print(s_to.px, TEX, TEX, "SIDE A", r > 85.0f ? &lv_font_montserrat_20 : &lv_font_montserrat_16, ink, TEX_C, TEX_C + 0.42f * r);
    print(s_to.px, TEX, TEX, "33", r > 85.0f ? &lv_font_montserrat_20 : &lv_font_montserrat_16, ink, TEX_C, TEX_C + 0.70f * r);
    disc(TEX_C, TEX_C, 9.5f, ink, ink, 0.55f);
    disc(TEX_C, TEX_C, 7.0f, 0xFFC9CCD2U, 0xFFC9CCD2U, 1.0f);
    disc(TEX_C, TEX_C, 3.5f, 0xFFF4F5F7U, 0xFFF4F5F7U, 1.0f);
}

// 唱臂從最外圈移到最內圈所經過的範圍，分成 BANDS 段
static lv_area_t arm_band(uint32_t band)
{
    float x1 = s_lp.px, y2 = s_lp.py;
    for (int i = 0; i < 2; i++) {
        const float a = arm_deg((float)i) * DEG;
        x1 = fminf(x1, s_lp.px + s_lp.len * cosf(a));
        y2 = fmaxf(y2, s_lp.py + s_lp.len * sinf(a));
    }
    const int32_t top = LV_MAX((int32_t)s_lp.py - 48, 0), h = LV_MIN((int32_t)y2 + 34, s_h) - top;
    return (lv_area_t){ LV_MAX((int32_t)x1 - 34, 0), top + h * (int32_t)band / BANDS, LV_MIN((int32_t)s_lp.px + 48, s_w - 1), top + h * (int32_t)(band + 1U) / BANDS - 1 };
}

static lv_area_t draw_arm(uint32_t band)
{
    const lv_area_t a = arm_band(band);
    for (int32_t y = a.y1; y <= a.y2; y++) {
        memcpy(s_still + y * s_w + a.x1, s_base[LP] + y * s_w + a.x1, (size_t)(a.x2 - a.x1 + 1) * sizeof(*s_still));
    }
    draw_to(s_still, s_w, s_h);
    s_to.clip = a;
    const float deg = arm_deg(s_arm_shown[band]), c = cosf(deg * DEG), s = sinf(deg * DEG), px = s_lp.px, py = s_lp.py, len = s_lp.len;
    #define AT(d)   px + (d) * c, py + (d) * s
    #define TURN    .deg = deg - 90.0f              // 自身的 y 軸朝向唱頭
    const float hx = px + (len - 6.0f) * c, hy = py + (len - 6.0f) * s, hd = deg - 90.0f + 21.0f;      // 唱頭向內偏
    const float hc = cosf((hd + 90.0f) * DEG), hs = sinf((hd + 90.0f) * DEG);
    // 陰影
    paint((shape_t){ px + 0.5f * (len - 16.0f) * c + 5.0f, py + 0.5f * (len - 16.0f) * s + 6.0f, 3.5f, 0.5f * len, 3.5f, 0xFF000000U, 0xFF000000U, 0.45f, TURN, .soft = 6.0f });
    paint((shape_t){ hx + 5.0f, hy + 6.0f, 8.0f, 14.0f, 3.0f, 0xFF000000U, 0xFF000000U, 0.45f, .deg = hd, .soft = 6.0f });
    paint((shape_t){ px - 27.0f * c + 3.0f, py - 27.0f * s + 5.0f, 11.0f, 11.0f, 3.0f, 0xFF000000U, 0xFF000000U, 0.45f, TURN, .soft = 7.0f });
    // 配重與臂管 (圓柱的明暗以三層表現)
    paint((shape_t){ AT(-14.0f), 3.0f, 16.0f, 1.0f, 0xFF8B8F97U, 0xFF8B8F97U, 1.0f, TURN });
    paint((shape_t){ AT(-27.0f), 10.0f, 9.0f, 2.5f, 0xFF4A4D54U, 0xFF33363BU, 1.0f, TURN });
    paint((shape_t){ px - 27.0f * c - 3.5f * s, py - 27.0f * s + 3.5f * c, 2.6f, 8.0f, 2.0f, 0xFFA9ADB5U, 0xFF8B8F97U, 0.75f, TURN });
    paint((shape_t){ AT(-20.5f), 10.0f, 1.0f, 0.5f, 0xFFC9CCD2U, 0xFFC9CCD2U, 0.9f, TURN });
    paint((shape_t){ AT(0.5f * (len - 14.0f)), 3.4f, 0.5f * (len - 14.0f), 2.0f, 0xFF6B6F78U, 0xFF6B6F78U, 1.0f, TURN });
    paint((shape_t){ AT(0.5f * (len - 14.0f)), 2.4f, 0.5f * (len - 15.0f), 1.6f, 0xFFC4C7CDU, 0xFFC4C7CDU, 1.0f, TURN });
    paint((shape_t){ px + 0.5f * (len - 14.0f) * c - 0.7f * s, py + 0.5f * (len - 14.0f) * s + 0.7f * c, 0.8f, 0.5f * (len - 16.0f), 0.7f, 0xFFFFFFFFU, 0xFFFFFFFFU, 0.95f, TURN });
    // 唱頭：接環、殼、唱針座與提把
    paint((shape_t){ AT(len - 19.0f), 4.4f, 3.0f, 1.0f, 0xFFE4E6E9U, 0xFF8B8F97U, 1.0f, TURN });
    paint((shape_t){ hx + 8.5f * hs + 2.0f * hc, hy - 8.5f * hc + 2.0f * hs, 4.5f, 1.2f, 1.0f, 0xFFD0D3D8U, 0xFF8B8F97U, 1.0f, .deg = hd });
    paint((shape_t){ hx, hy, 6.8f, 13.0f, 2.2f, 0xFF3A3D43U, 0xFF17181BU, 1.0f, .deg = hd });
    paint((shape_t){ hx, hy, 6.8f, 13.0f, 2.2f, 0xFF8B8F97U, 0xFF4A4D54U, 0.9f, .deg = hd, .line = 1.0f });
    paint((shape_t){ hx + 6.5f * hc, hy + 6.5f * hs, 4.4f, 4.6f, 1.0f, rgb(s_st.accent), dark(rgb(s_st.accent), 0.25f), 1.0f, .deg = hd });
    // 支點
    disc(px, py, 11.0f, 0xFFF4F5F7U, 0xFF6B6F78U, 1.0f);
    disc(px, py, 9.5f, 0xFF9DA1A9U, 0xFFD6D8DCU, 1.0f);
    disc(px, py, 4.0f, 0xFF3A3D43U, 0xFF5F636BU, 1.0f);
    #undef AT
    #undef TURN
    return a;
}

// =============================================================================
// 版面與更新
// =============================================================================
static void measure(void)
{
    const float w = (float)s_w, h = (float)s_h;
    s_tp.k = fminf((w - 14.0f) / 100.0f, (h - 18.0f) / 64.0f);
    s_tp.x = 0.5f * (w - 1.0f - MM(100.0f));
    s_tp.y = 0.5f * (h - 1.0f - MM(64.0f)) - 3.0f;

    s_lp.r = fminf(0.5f * h - 23.0f, 134.0f);
    s_lp.cx = roundf(s_lp.r + 0.10f * w + 4.0f);
    s_lp.cy = roundf(0.5f * h - 3.0f);
    s_lp.label = roundf(0.345f * s_lp.r);
    s_lp.px = w - 58.0f;
    s_lp.py = roundf(0.10f * h + 30.0f);
    const float dx = s_lp.cx - s_lp.px, dy = s_lp.cy - s_lp.py, d = sqrtf(dx * dx + dy * dy), to = atan2f(dy, dx) / DEG;
    s_lp.len = d + 9.0f;                                // 唱針略超過圓心
    const float side[2] = { 0.94f * s_lp.r, 0.50f * s_lp.r };
    float a[2];
    for (int i = 0; i < 2; i++) {
        a[i] = to - acosf((d * d + s_lp.len * s_lp.len - side[i] * side[i]) / (2.0f * d * s_lp.len)) / DEG;
    }
    s_lp.out = a[0];
    s_lp.in = a[1];
}

static void spin_all(int deck)
{
    if (deck == TAPE) {
        for (int i = 0; i < 2; i++) spin(TAPE, reel_x(i), reel_y(), MM(HUB_MM), s_reel[i]);
    } else {
        spin(LP, (int32_t)s_lp.cx, (int32_t)s_lp.cy, s_lp.label, s_lp_angle);
    }
}

static float step_of(float pos) { return roundf(pos * STEPS) / STEPS; }

void ui_deck_create(uint32_t mode, lv_obj_t *page, const ui_vis_style_t *style, int32_t x, int32_t y, int32_t w, int32_t h)
{
    const int deck = mode == VIS_CASSETTE ? TAPE : LP;
    s_st = *style;
    s_w = LV_MIN(w, W_MAX);
    s_h = LV_MIN(h, H_MAX);
    s_drawn[deck] = false;
    s_canvas[deck] = lv_canvas_create(page);
    lv_obj_set_pos(s_canvas[deck], x, y);
    measure();
}

void ui_deck_show(uint32_t mode)
{
    const int deck = mode == VIS_CASSETTE ? TAPE : LP;
    const size_t area = (size_t)W_MAX * H_MAX;
    if (!s_out)        s_out = dsp_alloc_big(area * sizeof(*s_out));
    if (!s_still)      s_still = dsp_alloc_big(area * sizeof(*s_still));
    if (!s_base[deck]) s_base[deck] = dsp_alloc_big(area * sizeof(*s_still));
    if (!s_tex[deck])  s_tex[deck] = dsp_alloc_big((size_t)TEX * TEX * sizeof(*s_still));
    if (!s_out || !s_still || !s_base[deck] || !s_tex[deck]) {
        return;
    }
    if (!s_drawn[deck]) {
        s_drawn[deck] = true;
        const uint32_t card = rgb(s_st.card);
        for (int32_t i = 0; i < s_w * s_h; i++) s_base[deck][i] = card;
        for (int32_t i = 0; i < TEX * TEX; i++) s_tex[deck][i] = card;
        draw_to(s_base[deck], s_w, s_h);
        (deck == TAPE ? draw_tape_base : draw_lp_base)();
        draw_to(s_tex[deck], TEX, TEX);
        (deck == TAPE ? draw_hub : draw_label)();
    }
    memcpy(s_still, s_base[deck], (size_t)(s_w * s_h) * sizeof(*s_still));
    for (uint32_t b = 0; b < BANDS; b++) {
        (deck == TAPE ? draw_packs : draw_arm)(b);
    }
    const lv_area_t all = { 0, 0, s_w - 1, s_h - 1 };
    copy_out(&all);
    lv_canvas_set_buffer(s_canvas[deck], s_out, s_w, s_h, LV_COLOR_FORMAT_RGB565);
    spin_all(deck);
    lv_obj_invalidate(s_canvas[deck]);
}

static void turn(float *angle, float by)
{
    *angle = fmodf(*angle + by, 2.0f * (float)M_PI);
}

// 每個畫面檢查一段，位置有變動時才重畫
static void update_band(int deck, float *shown, float pos)
{
    s_band = (s_band + 1U) % BANDS;
    if (shown[s_band] != pos) {
        shown[s_band] = pos;
        const lv_area_t a = (deck == TAPE ? draw_packs : draw_arm)(s_band);
        copy_out(&a);
        invalidate(deck, &a);
    }
}

static void update_tape(float dt)
{
    for (int i = 0; i < 2; i++) {                       // 磁帶等速，捲越小轉越快。由左捲到右時，兩捲都逆時針轉
        turn(&s_reel[i], -s_tape_dir * s_run * dt * TAPE_SPEED / pack_r(i, s_tape_pos));
    }
    s_tape_pos += s_tape_dir * s_run * dt / TAPE_SIDE;
    if (s_tape_pos <= 0.0f || s_tape_pos >= 1.0f) {
        s_tape_dir = s_tape_pos <= 0.0f ? 1.0f : -1.0f;
        s_tape_pos = fminf(fmaxf(s_tape_pos, 0.0f), 1.0f);
    }
    update_band(TAPE, s_tape_shown, step_of(s_tape_pos));
}

static void update_lp(float dt)
{
    turn(&s_lp_angle, s_run * dt * LP_SPEED);
    s_lp_pos += s_run * dt / LP_SIDE;
    if (s_lp_pos >= 1.0f) {
        s_lp_pos = 0.0f;
    }
    s_arm += (s_lp_pos - s_arm) * fminf(dt * 3.0f, 1.0f);      // 換面時平順地移回外圈
    const float pos = step_of(s_arm);
    const bool fast = fabsf(pos - s_arm_shown[(s_band + 1U) % BANDS]) > 1.5f / STEPS;     // 移回外圈：動作快，各段要一起更新才不會錯開
    for (uint32_t b = 0; b < (fast ? BANDS : 1U); b++) {
        update_band(LP, s_arm_shown, pos);
    }
}

void ui_deck_update(uint32_t mode, bool playing)
{
    const int deck = mode == VIS_CASSETTE ? TAPE : LP;
    // 畫面只在面板掃描時更換，所以時間取整數次掃描；計時的誤差才不會變成轉動不均勻
    const uint32_t scans = (LV_MIN(lv_tick_elaps(s_tick), 100U) * 1000U + UI_SCAN_US / 2U) / UI_SCAN_US;
    const float dt = 1e-6f * (float)(scans * UI_SCAN_US), want = playing ? 1.0f : 0.0f;
    s_tick = lv_tick_get();
    if (!s_drawn[deck]) {
        return;
    }
    s_run += (want - s_run) * (1.0f - expf(-dt / SPIN_TIME));
    if (fabsf(want - s_run) < 0.01f) {
        s_run = want;
    }
    if (s_run == 0.0f) {                                // 停止：不再重畫
        return;
    }
    (deck == TAPE ? update_tape : update_lp)(dt);
    spin_all(deck);
}
