#include "ui_vis.h"
#include "dsp_port.h"
#include "hrtf_engine.h"
#include "ui_deck.h"
#include "ui_decor.h"
#include "vis_dsp.h"

#include <math.h>

#define LEFT        18                  // 圖形區 (卡片座標)，與電平表相同
#define TOP         40
#define PLOT_W      412
#define PLOT_H      s_st.plot_h         // 直式 212、橫式 312，以下尺寸隨之改變
#define PLOT_H_MAX  312
#define AXIS_Y      (TOP + PLOT_H + 6)  // 刻度文字
#define INSET       6                   // 頁面與卡片邊緣的距離
#define SILENT      1.0e-5f             // -100 dB 以下視為靜音

#define BAR_PITCH   14                  // 頻譜
#define BAR_W       10
#define WAVE_X      22                  // 波形：左側留給 L / R 標示
#define WAVE_W      (PLOT_W - WAVE_X)
#define LANE_H      ((PLOT_H - 12) / 2)
#define PHASE_R     (PLOT_H / 2 - 2)    // 相位圖半徑
#define PHASE_RX    (PLOT_W / 2 - 2)    // 左右方向占滿寬度
#define SIDE_BOOST  4.0f                // 左右方向最多比上下方向多放大的倍數
#define PHASE_D     (2 * PHASE_RX + 4)
#define AXIS_DOTS   14                  // 相位圖斜線的半邊點數
#define CORR_W      240
#define FIELD_CX    224                 // 聲場：聆聽者位置與喇叭所在橢圓的半徑
#define FIELD_CY    (66 + PLOT_H / 2)
#define FIELD_RX    180.0f
#define FIELD_RY    ((float)(PLOT_H / 2 - 1))

static ui_vis_style_t s_st;
static uint32_t  s_mode;
static lv_obj_t *s_pg[VIS_COUNT], *s_canvas[VIS_COUNT], *s_spk[AUDIO_IN_CHANNELS];
static float   (*s_x)[2];               // 最近的輸出
static uint8_t  *s_px;                  // A8 圖層，波形與相位圖共用
static lv_area_t s_ink;                 // 相位圖中有內容的範圍
static float     s_gain = 1.0f, s_side = 1.0f, s_corr, s_band[VIS_BANDS], s_peak[VIS_BANDS];
static uint8_t   s_hold[VIS_BANDS];
static int       s_quiet;               // 連續靜音的畫面數
static int       s_layout;
static bool      s_bypass;
static float     s_lvl_in[AUDIO_IN_CHANNELS], s_lvl_out[AUDIO_OUT_CHANNELS];     // 0 ~ 1

// 喇叭位置：正前方為 0 度、順時針為正；天花板聲道畫在內圈
typedef struct { int16_t deg; float r; } spk_pos_t;
static spk_pos_t spk_pos(int ch, int layout)
{
    static const int16_t deg[AUDIO_IN_CHANNELS] = { -30, 30, 0, -58, -90, 90, -135, 135, -55, 55, -125, 125 };
    if (layout == HRTF_LAYOUT_51 && (ch == AUDIO_CH_SL || ch == AUDIO_CH_SR)) {
        return (spk_pos_t){ ch == AUDIO_CH_SL ? -110 : 110, 1.0f };
    }
    return (spk_pos_t){ deg[ch], ch >= AUDIO_CH_TFL ? 0.44f : 1.0f };
}

static void spk_xy(int ch, int layout, int32_t *x, int32_t *y)
{
    const spk_pos_t p = spk_pos(ch, layout);
    const float a = (float)p.deg * (float)M_PI / 180.0f;
    const float ry = p.r < 1.0f ? FIELD_RY * 0.75f : FIELD_RY;      // 內圈較圓，避開中央圓點
    *x = FIELD_CX + (int32_t)lroundf(FIELD_RX * p.r * sinf(a));
    *y = FIELD_CY - (int32_t)lroundf(ry * cosf(a));
}

#define ORBIT       72                  // 每圈的點數
static lv_point_t s_orbit[2 * ORBIT];   // 外圈、內圈
static void build_orbit(void)
{
    for (int i = 0; i < 2 * ORBIT; i++) {
        const float a = (float)(i % ORBIT) * 2.0f * (float)M_PI / (float)ORBIT, r = i < ORBIT ? 1.0f : 0.44f;
        s_orbit[i].x = FIELD_CX + (int32_t)lroundf(FIELD_RX * r * sinf(a));
        s_orbit[i].y = FIELD_CY - (int32_t)lroundf(FIELD_RY * (i < ORBIT ? 1.0f : 0.75f) * cosf(a));
    }
}

static lv_obj_t *text(lv_obj_t *parent, const char *t, lv_color_t color, lv_align_t align, int32_t x, int32_t y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text_static(l, t);
    lv_obj_set_style_text_font(l, s_st.font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    if (align == LV_ALIGN_CENTER) {         // (x, y) 為文字中心
        lv_obj_update_layout(l);
        const int32_t w = lv_obj_get_width(l);
        lv_obj_set_width(l, w + 4);         // 字的邊緣可能超出文字寬度 1 px，局部重畫剛好從那裡開始時 LVGL 不會畫
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(l, x - w / 2 - 2, y - lv_obj_get_height(l) / 2);
    } else {
        lv_obj_align(l, align, x, y);
    }
    return l;
}

// =============================================================================
// 繪圖 (o = 卡片左上角)
// =============================================================================
// 畫面分段重畫，每一段都會執行整個繪圖函式：不在這一段內的圖形不必送出
static bool outside(const lv_layer_t *la, const lv_area_t *a)
{
    const lv_area_t *const c = &la->_clip_area;
    return a->x1 > c->x2 || a->x2 < c->x1 || a->y1 > c->y2 || a->y2 < c->y1;
}

static void rect(lv_layer_t *la, const lv_point_t *o, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, lv_color_t c, lv_opa_t opa)
{
    const lv_area_t a = { o->x + x, o->y + y, o->x + x + w - 1, o->y + y + h - 1 };
    if (outside(la, &a)) {
        return;
    }
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = c;
    d.bg_opa = opa;
    d.radius = radius;
    lv_draw_rect(la, &d, &a);
}

static void disc(lv_layer_t *la, const lv_point_t *o, int32_t cx, int32_t cy, int32_t r, lv_color_t c, lv_opa_t opa)
{
    rect(la, o, cx - r, cy - r, 2 * r + 1, 2 * r + 1, LV_RADIUS_CIRCLE, c, opa);
}

// 點線的顏色與其中一點
static lv_color_t dot_color(void) { return lv_color_mix(s_st.muted, s_st.card, 110); }
static void dot(lv_layer_t *la, const lv_point_t *o, int32_t x, int32_t y, lv_color_t c) { rect(la, o, x - 1, y - 1, 2, 2, 0, c, LV_OPA_COVER); }

static int32_t band_y(float db) { return TOP + (int32_t)lroundf((float)PLOT_H * db / VIS_FLOOR_DB); }
static int32_t bar_y(uint32_t b)  { return LV_MIN(band_y(s_band[b]), TOP + PLOT_H - 2); }     // 長條頂端
static int32_t peak_y(uint32_t b) { return LV_MAX(band_y(s_peak[b]) - 4, TOP); }              // 峰值線

static void draw_spectrum(lv_layer_t *la, const lv_point_t *o)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = 3;
    d.bg_grad.dir = LV_GRAD_DIR_VER;
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0] = (lv_grad_stop_t){ .color = ui_decor_shade(s_st.out, 50), .opa = LV_OPA_COVER, .frac = 0 };
    d.bg_grad.stops[1] = (lv_grad_stop_t){ .color = lv_color_mix(s_st.out, s_st.card, 150), .opa = LV_OPA_COVER, .frac = 255 };
    for (int db = -20; db > (int)VIS_FLOOR_DB; db -= 20) {
        rect(la, o, LEFT, band_y((float)db), (int32_t)VIS_BANDS * BAR_PITCH - (BAR_PITCH - BAR_W), 1, 0, s_st.track, LV_OPA_COVER);
    }
    for (int32_t b = 0; b < (int32_t)VIS_BANDS; b++) {
        const int32_t x = LEFT + b * BAR_PITCH, y = bar_y((uint32_t)b);
        const lv_area_t a = { o->x + x, o->y + y, o->x + x + BAR_W - 1, o->y + TOP + PLOT_H - 1 };
        if (!outside(la, &a)) {
            lv_draw_rect(la, &d, &a);
        }
        if (band_y(s_peak[b]) < y) {
            rect(la, o, x, peak_y((uint32_t)b), BAR_W, 2, 0, s_st.text, LV_OPA_COVER);
        }
    }
}

static void draw_wave(lv_layer_t *la, const lv_point_t *o)
{
    for (int32_t c = 0; c < 2; c++) {
        rect(la, o, LEFT + WAVE_X, TOP + LANE_H / 2 + c * (PLOT_H - LANE_H), WAVE_W, 1, 0, s_st.track, LV_OPA_COVER);
    }
}

static void draw_phase(lv_layer_t *la, const lv_point_t *o)
{
    const int32_t cx = LEFT + PLOT_W / 2, cy = TOP + PLOT_H / 2, dx = PHASE_RX / 2, dy = PHASE_R / 2, x0 = cx - CORR_W / 2, y = AXIS_Y + 6;
    const lv_color_t axis = dot_color();
    for (int32_t i = -AXIS_DOTS; i <= AXIS_DOTS; i++) {     // 只有左聲道或只有右聲道的方向
        dot(la, o, cx + dx * i / AXIS_DOTS, cy + dy * i / AXIS_DOTS, axis);
        dot(la, o, cx - dx * i / AXIS_DOTS, cy + dy * i / AXIS_DOTS, axis);
    }
    rect(la, o, x0, y, CORR_W, 6, 3, s_st.track, LV_OPA_COVER);
    rect(la, o, cx, y - 3, 1, 12, 0, s_st.muted, LV_OPA_COVER);
    if (s_quiet < 2) {
        rect(la, o, cx - 5 + (int32_t)lroundf(s_corr * (float)(CORR_W / 2 - 5)), y - 5, 10, 16, 4, s_st.out, LV_OPA_COVER);
    }
}

// 喇叭 (0 ~ 11) 與中央圓點 (其餘) 的半徑，含光暈
static int32_t spk_r(int ch) { return ch >= AUDIO_CH_TFL ? 13 : 17; }
static int32_t glow_r(int ch, float lvl)
{
    if (ch >= (int)AUDIO_IN_CHANNELS) {
        return 8 + (int32_t)lroundf(lvl * 18.0f);
    }
    return spk_r(ch) + 1 + (int32_t)lroundf(lvl * (ch >= AUDIO_CH_TFL ? 10.0f : 14.0f));
}

static void draw_field(lv_layer_t *la, const lv_point_t *o)
{
    const int n = (int)hrtf_layout_channels((uint32_t)s_layout);
    int32_t x, y;
    const lv_color_t orbit = dot_color();
    for (int i = 0; i < 2 * ORBIT; i++) {               // 喇叭所在的軌道，以點線表示
        if (i < ORBIT || n > AUDIO_CH_TFL) {
            dot(la, o, s_orbit[i].x, s_orbit[i].y, orbit);
        }
    }
    for (int pass = 0; pass < 2; pass++) {              // 先畫所有光暈，再畫喇叭，標示才不會被蓋住
        for (int c = 0; c < n; c++) {
            spk_xy(c, s_layout, &x, &y);
            if (pass) {
                disc(la, o, x, y, spk_r(c), s_st.track, LV_OPA_COVER);
            } else if (s_lvl_in[c] > 0.02f) {
                disc(la, o, x, y, glow_r(c, s_lvl_in[c]), c >= AUDIO_CH_TFL ? s_st.top : s_st.accent, (lv_opa_t)(90.0f + 165.0f * s_lvl_in[c]));
            }
        }
    }
    const float out = fmaxf(s_lvl_out[0], s_lvl_out[1]);    // 中央圓點：聆聽位置，依輸出音量發光
    if (out > 0.02f) {
        disc(la, o, FIELD_CX, FIELD_CY, glow_r((int)AUDIO_IN_CHANNELS, out), s_st.out, (lv_opa_t)(50.0f + 90.0f * out));
    }
    disc(la, o, FIELD_CX, FIELD_CY, 7, s_st.out, LV_OPA_COVER);
}

static void on_draw(lv_event_t *e)
{
    static void (*const fn[VIS_CASSETTE])(lv_layer_t *, const lv_point_t *) = {
        [VIS_SPECTRUM] = draw_spectrum, [VIS_WAVE] = draw_wave, [VIS_FIELD] = draw_field, [VIS_PHASE] = draw_phase,
    };
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const lv_point_t o = { a.x1 - INSET, a.y1 - INSET };
    fn[(uintptr_t)lv_event_get_user_data(e)](lv_event_get_layer(e), &o);
}

// =============================================================================
// 建立
// =============================================================================
static void canvas(uint32_t mode, int32_t x, int32_t w)
{
    lv_obj_t *c = s_canvas[mode] = lv_canvas_create(s_pg[mode]);
    if (s_px) {
        lv_canvas_set_buffer(c, s_px, w, PLOT_H, LV_COLOR_FORMAT_A8);
    }
    lv_obj_set_style_image_recolor(c, s_st.out, 0);
    lv_obj_set_pos(c, x, TOP);
}

void ui_vis_create(lv_obj_t *card, const ui_vis_style_t *style)
{
    static const char *const names[AUDIO_IN_CHANNELS] = { "FL", "FR", "FC", "LFE", "SL", "SR", "BL", "BR", "FL", "FR", "BL", "BR" };
    static const struct { uint8_t band; const char *t; } freq[] = { { 2, "63" }, { 8, "250" }, { 14, "1k" }, { 20, "4k" }, { 26, "16k" } };
    static const char *const grid[] = { "-20", "-40", "-60" };
    s_st = *style;
    build_orbit();
    if (!s_x) {
        s_x  = dsp_alloc_big(VIS_FRAMES * sizeof(*s_x));
        s_px = dsp_alloc_big((size_t)PLOT_W * PLOT_H_MAX);
        vis_dsp_init();
        for (uint32_t b = 0; b < VIS_BANDS; b++) s_band[b] = s_peak[b] = VIS_FLOOR_DB;
    }
    for (uint32_t m = VIS_METERS + 1U; m < VIS_COUNT; m++) {
        lv_obj_t *p = s_pg[m] = lv_obj_create(card);
        lv_obj_remove_style_all(p);
        // 不透明且避開卡片的框線：動態更新時 LVGL 從這一層畫起，不會重畫卡片與陰影。負的內距使子元件仍以卡片左上角為原點
        lv_obj_set_pos(p, INSET, INSET);
        lv_obj_set_size(p, lv_obj_get_style_width(card, 0) - 2 * INSET, lv_obj_get_style_height(card, 0) - 2 * INSET);
        lv_obj_set_style_pad_all(p, -INSET, 0);
        lv_obj_set_style_bg_color(p, s_st.card, 0);
        lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
        lv_obj_remove_flag(p, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);      // 觸控交給卡片
        lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
        if (m >= VIS_CASSETTE) {
            ui_deck_create(m, p, style, LEFT, TOP - 4, PLOT_W, PLOT_H + 26);
        } else {
            lv_obj_add_event_cb(p, on_draw, LV_EVENT_DRAW_MAIN_END, (void *)(uintptr_t)m);
        }
        text(p, s_st.titles[m], s_st.muted, LV_ALIGN_TOP_LEFT, LEFT, 12);
    }
    for (size_t i = 0; i < sizeof(freq) / sizeof(freq[0]); i++) {
        text(s_pg[VIS_SPECTRUM], freq[i].t, s_st.muted, LV_ALIGN_CENTER, LEFT + freq[i].band * BAR_PITCH + BAR_W / 2, AXIS_Y + 8);
    }
    for (int i = 0; i < 3; i++) {
        text(s_pg[VIS_SPECTRUM], grid[i], s_st.muted, LV_ALIGN_CENTER, LEFT + PLOT_W - 14, band_y(-20.0f * (float)(i + 1)));
    }
    canvas(VIS_WAVE, LEFT + WAVE_X, WAVE_W);
    for (int i = 0; i < 2; i++) {
        text(s_pg[VIS_WAVE], i ? "R" : "L", s_st.text, LV_ALIGN_CENTER, LEFT + 6, TOP + LANE_H / 2 + i * (PLOT_H - LANE_H));
    }
    text(s_pg[VIS_WAVE], "0", s_st.muted, LV_ALIGN_TOP_LEFT, LEFT + WAVE_X, AXIS_Y);
    text(s_pg[VIS_WAVE], "20 ms", s_st.muted, LV_ALIGN_TOP_RIGHT, -LEFT, AXIS_Y);

    canvas(VIS_PHASE, LEFT + PLOT_W / 2 - PHASE_D / 2, PHASE_D);
    for (int i = 0; i < 2; i++) {
        const int32_t s = i ? 1 : -1;
        text(s_pg[VIS_PHASE], i ? "R" : "L", s_st.text, LV_ALIGN_CENTER, LEFT + PLOT_W / 2 + s * (PHASE_RX / 2 + 12), TOP + PLOT_H / 2 - PHASE_R / 2 - 12);
        text(s_pg[VIS_PHASE], i ? "+1" : "-1", s_st.muted, LV_ALIGN_CENTER, LEFT + PLOT_W / 2 + s * (CORR_W / 2 + 18), AXIS_Y + 9);
    }
    for (int c = 0; c < (int)AUDIO_IN_CHANNELS; c++) {
        s_spk[c] = text(s_pg[VIS_FIELD], names[c], c >= AUDIO_CH_TFL ? s_st.top : s_st.text, LV_ALIGN_TOP_LEFT, 0, 0);
        lv_obj_update_layout(s_spk[c]);
    }
    s_layout = -1;
}

static void clear_canvas(void)
{
    if (s_px) memset(s_px, 0, (size_t)PLOT_W * PLOT_H_MAX);
    s_ink = (lv_area_t){ INT16_MAX, INT16_MAX, -1, -1 };
}

void ui_vis_show(uint32_t mode)
{
    s_mode = mode < VIS_COUNT ? mode : VIS_METERS;
    s_quiet = 0;
    clear_canvas();
    for (uint32_t m = VIS_METERS + 1U; m < VIS_COUNT; m++) {
        if (m == s_mode) lv_obj_remove_flag(s_pg[m], LV_OBJ_FLAG_HIDDEN);
        else             lv_obj_add_flag(s_pg[m], LV_OBJ_FLAG_HIDDEN);
    }
    if (s_mode >= VIS_CASSETTE) {
        ui_deck_show(s_mode);
    }
}

// =============================================================================
// 更新
// =============================================================================
// 重畫目前頁面的一塊 (卡片座標，含邊界)。整頁約 13 ~ 17 萬個像素，每次都重畫會用滿一個核心，因此各圖只重畫有變動的部分
static void redraw(int32_t x1, int32_t y1, int32_t x2, int32_t y2)
{
    lv_area_t p;
    lv_obj_get_coords(s_pg[s_mode], &p);
    const int32_t ox = p.x1 - INSET, oy = p.y1 - INSET;
    const lv_area_t a = { ox + x1, oy + y1, ox + x2, oy + y2 };
    lv_obj_invalidate_area(s_pg[s_mode], &a);
}

// 波形與相位圖放大到看得清楚：變大聲立即縮回，變小聲慢慢放大
static void auto_gain(float *gain, float pk, float most)
{
    const float want = fminf(fmaxf(0.92f / fmaxf(pk, 1.0e-3f), 1.0f), most);
    *gain = want < *gain ? want : *gain + 0.04f * (want - *gain);
}

static void update_spectrum(uint32_t rate)
{
    enum { GROUP = 5 };                         // 五條一組重畫，區塊數遠低於 LVGL 的上限 (32，超過就會重畫整個畫面)
    float db[VIS_BANDS];
    int32_t top = INT32_MAX;                    // 這一組有變動的最高點
    vis_spectrum(s_x, (float)rate, db);         // 覆寫 s_x，之後不可再使用
    for (uint32_t b = 0; b < VIS_BANDS; b++) {
        const int32_t bar = bar_y(b), peak = peak_y(b);
        s_band[b] = fminf(fmaxf(db[b], s_band[b] - 2.0f), 0.0f);    // 約 60 dB/s 回落
        if (s_band[b] >= s_peak[b]) {
            s_peak[b] = s_band[b];
            s_hold[b] = 24;                                         // 峰值停留約 0.8 秒
        } else if (s_hold[b]) {
            s_hold[b]--;
        } else {
            s_peak[b] = fmaxf(s_peak[b] - 0.7f, s_band[b]);
        }
        if (bar_y(b) != bar || peak_y(b) != peak) {                 // 漸層隨長度伸縮，因此要一直重畫到底
            top = LV_MIN(top, LV_MIN(LV_MIN(bar, bar_y(b)), LV_MIN(peak, peak_y(b))));
        }
        if (b % GROUP == GROUP - 1U || b == VIS_BANDS - 1U) {
            if (top != INT32_MAX) {
                redraw(LEFT + (int32_t)(b - b % GROUP) * BAR_PITCH, top, LEFT + (int32_t)b * BAR_PITCH + BAR_W - 1, TOP + PLOT_H - 1);
            }
            top = INT32_MAX;
        }
    }
}

static void update_wave(uint32_t rate)
{
    const uint32_t n = rate / 50U, stride = lv_canvas_get_draw_buf(s_canvas[VIS_WAVE])->header.stride;     // 20 ms
    const float (*x)[2] = (const float (*)[2])s_x + vis_trigger((const float (*)[2])s_x, VIS_FRAMES / 2U, VIS_FRAMES - n - 1U);
    clear_canvas();
    for (uint32_t ch = 0; ch < 2; ch++) {
        const float mid = (float)(LANE_H / 2) + (float)(ch * (PLOT_H - LANE_H)) + 0.5f, k = s_gain * (float)(LANE_H / 2 - 2);
        for (uint32_t c = 0; c < WAVE_W; c++) {
            // 每欄畫出該段樣本的最小值到最大值 (含下一欄的第一點，線條才會相連)，上下緣依覆蓋比例淡化
            const uint32_t a = c * n / WAVE_W, b = (c + 1U) * n / WAVE_W;
            float lo = x[a][ch], hi = lo;
            for (uint32_t i = a + 1U; i <= b; i++) {
                lo = fminf(lo, x[i][ch]);
                hi = fmaxf(hi, x[i][ch]);
            }
            const float y0 = mid - fminf(hi * k, (float)(LANE_H / 2 - 2)) - 0.9f, y1 = mid - fmaxf(lo * k, -(float)(LANE_H / 2 - 2)) + 0.9f;
            for (uint32_t y = (uint32_t)y0; (float)y < y1; y++) {
                const float cover = fminf(y1, (float)y + 1.0f) - fmaxf(y0, (float)y);
                s_px[y * stride + c] = (uint8_t)(255.0f * fminf(cover, 1.0f));
            }
        }
    }
}

static void update_phase(uint32_t rate)
{
    const uint32_t n = rate / 30U, stride = lv_canvas_get_draw_buf(s_canvas[VIS_PHASE])->header.stride;     // 一個畫面的樣本
    const float (*x)[2] = (const float (*)[2])s_x + VIS_FRAMES - n;
    const lv_area_t was = s_ink;
    lv_area_t ink = { INT16_MAX, INT16_MAX, -1, -1 };
    for (int32_t y = was.y1; y <= was.y2; y++) {                    // 前面的畫面逐漸淡出
        uint8_t *q = s_px + (uint32_t)y * stride;
        int32_t first = INT16_MAX, last = -1;
        for (int32_t c = was.x1; c <= was.x2; c++) {
            q[c] = (uint8_t)((q[c] * 150U) >> 8);
            if (q[c]) {
                first = LV_MIN(first, c);
                last = c;
            }
        }
        if (last >= 0) {
            ink = (lv_area_t){ LV_MIN(ink.x1, first), LV_MIN(ink.y1, y), LV_MAX(ink.x2, last), y };
        }
    }
    // 音樂的左右差異通常遠小於共同的部分 (經過 HRTF 後更小)，因此左右方向另外放大，才看得出左右的動作
    float side = 0.0f;
    for (uint32_t i = 0; i < n; i++) {
        side = fmaxf(side, 0.5f * fabsf(x[i][1] - x[i][0]));
    }
    auto_gain(&s_side, side, SIDE_BOOST * s_gain);
    const float kx = 0.5f * s_side * (float)PHASE_RX, k = 0.5f * s_gain * (float)PHASE_R, cx = (float)PHASE_D * 0.5f, cy = (float)PLOT_H * 0.5f;
    for (uint32_t i = 0; i < n; i++) {
        const float px = cx + kx * (x[i][1] - x[i][0]) - 0.5f, py = cy - k * (x[i][1] + x[i][0]) - 0.5f;     // 上 = 同相，左右 = 反相
        const int32_t ix = (int32_t)floorf(px), iy = (int32_t)floorf(py);
        if (ix < 0 || iy < 0 || ix + 1 >= PHASE_D || iy + 1 >= PLOT_H) {
            continue;
        }
        const float fx = px - (float)ix, fy = py - (float)iy;
        const float w[4] = { (1.0f - fx) * (1.0f - fy), fx * (1.0f - fy), (1.0f - fx) * fy, fx * fy };
        uint8_t *q = s_px + (uint32_t)iy * stride + (uint32_t)ix;
        for (int j = 0; j < 4; j++) {
            uint8_t *t = q + (j >> 1) * stride + (j & 1);
            *t = (uint8_t)fminf((float)*t + 170.0f * w[j], 255.0f);
        }
        ink = (lv_area_t){ LV_MIN(ink.x1, ix), LV_MIN(ink.y1, iy), LV_MAX(ink.x2, ix + 1), LV_MAX(ink.y2, iy + 1) };
    }
    s_ink = ink;
    ink = (lv_area_t){ LV_MIN(ink.x1, was.x1), LV_MIN(ink.y1, was.y1), LV_MAX(ink.x2, was.x2), LV_MAX(ink.y2, was.y2) };
    if (ink.x2 >= 0) {
        const int32_t left = LEFT + PLOT_W / 2 - PHASE_D / 2;
        redraw(left + ink.x1, TOP + ink.y1, left + ink.x2, TOP + ink.y2);
    }
    s_corr += 0.15f * (vis_correlation((const float (*)[2])s_x, VIS_FRAMES) - s_corr);
}

static void update_field(const ui_vis_data_t *d)
{
    if (d->layout != s_layout) {
        const int n = (int)hrtf_layout_channels(d->layout);
        s_layout = d->layout;
        for (int c = 0; c < (int)AUDIO_IN_CHANNELS; c++) {
            int32_t x, y;
            spk_xy(c, s_layout, &x, &y);
            lv_obj_set_pos(s_spk[c], x - lv_obj_get_width(s_spk[c]) / 2, y - lv_obj_get_height(s_spk[c]) / 2);
            if (c < n) lv_obj_remove_flag(s_spk[c], LV_OBJ_FLAG_HIDDEN);
            else       lv_obj_add_flag(s_spk[c], LV_OBJ_FLAG_HIDDEN);
        }
        lv_obj_invalidate(s_pg[VIS_FIELD]);
    }
    if (d->bypass != s_bypass) {                    // BYPASS 不經過虛擬喇叭：標示變暗，只剩中央的輸出
        s_bypass = d->bypass;
        for (int c = 0; c < (int)AUDIO_IN_CHANNELS; c++) {
            lv_obj_set_style_text_opa(s_spk[c], s_bypass ? LV_OPA_40 : LV_OPA_COVER, 0);
        }
    }
    float out = -1.0f;                              // 中央圓點有變動時，新舊電平的較大者
    for (int c = 0; c < (int)(AUDIO_IN_CHANNELS + AUDIO_OUT_CHANNELS); c++) {
        const bool in = c < (int)AUDIO_IN_CHANNELS;
        float *lvl = in ? &s_lvl_in[c] : &s_lvl_out[c - (int)AUDIO_IN_CHANNELS];
        const float db = in ? d->in_db[c] : d->out_db[c - (int)AUDIO_IN_CHANNELS], x = fminf(fmaxf(1.0f - db / d->floor_db, 0.0f), 1.0f);
        const float now = x * x, big = fmaxf(now, *lvl);    // 平方：拉開大小聲的差距
        if (now == *lvl) {
            continue;
        }
        *lvl = now;
        if (!in) {
            out = fmaxf(out, big);
        } else if (c < (int)hrtf_layout_channels((uint32_t)s_layout)) {
            const int32_t r = glow_r(c, big);
            int32_t cx, cy;
            spk_xy(c, s_layout, &cx, &cy);
            redraw(cx - r, cy - r, cx + r, cy + r);
        }
    }
    if (out >= 0.0f) {
        const int32_t r = glow_r((int)AUDIO_IN_CHANNELS, out);
        redraw(FIELD_CX - r, FIELD_CY - r, FIELD_CX + r, FIELD_CY + r);
    }
}

void ui_vis_update(const ui_vis_data_t *d)
{
    if (s_mode >= VIS_CASSETTE) {
        ui_deck_update(s_mode, d->playing);
        return;
    }
    if (s_mode == VIS_METERS || !s_x || !s_px) {
        return;
    }
    if (s_mode == VIS_FIELD) {
        update_field(d);
        return;
    }
    hrtf_engine_read_scope(s_x, VIS_FRAMES);
    const float pk = vis_peak((const float (*)[2])s_x, VIS_FRAMES);
    s_quiet = pk > SILENT ? 0 : s_quiet + 1;
    if (s_quiet > 160) {                            // 靜音且畫面已落到底：不再重畫
        s_quiet = 161;
        return;
    }
    auto_gain(&s_gain, pk, 8.0f);
    if (s_mode == VIS_SPECTRUM) {
        update_spectrum(d->rate);
        return;
    }
    if (s_mode == VIS_WAVE) {
        update_wave(d->rate);
        lv_obj_invalidate(s_canvas[VIS_WAVE]);
    } else {
        update_phase(d->rate);
        redraw(LEFT + (PLOT_W - CORR_W) / 2, AXIS_Y, LEFT + (PLOT_W + CORR_W) / 2, AXIS_Y + 18);       // 相關係數
    }
}
