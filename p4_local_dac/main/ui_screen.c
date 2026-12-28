#include "ui_screen.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include "hrtf_engine.h"
#include "ui_font.h"
#include "ui_vis.h"

// ---- 配色 ----
typedef struct {
    uint32_t bg, card, track, text, muted, accent, on_accent, out, top, warn, hot;
} theme_t;

static const theme_t s_themes[] = {
    { 0x0E1116, 0x1A2029, 0x2C3542, 0xE8ECF1, 0x93A0B1, 0x35C2B0, 0x07211E, 0x5AA2FF, 0xB58CFF, 0xF2B134, 0xF0645A },   // 青綠
    { 0x0B1220, 0x15203A, 0x283758, 0xE6ECF8, 0x92A3C4, 0x5AA2FF, 0x061A33, 0x35C2B0, 0xC29BFF, 0xF2B134, 0xF0645A },   // 藍
    { 0x130F1C, 0x1F192E, 0x352C4B, 0xEEE9F7, 0xA79CBD, 0xB794FF, 0x1D1038, 0x4FC3E8, 0xFF9BC8, 0xF2B134, 0xF0645A },   // 紫
    { 0x0D130E, 0x182219, 0x2B3A2D, 0xE8F1E9, 0x96AB99, 0x7ACB6B, 0x0B2207, 0x5AA2FF, 0xC29BFF, 0xF2B134, 0xF0645A },   // 綠
    { 0x000000, 0x141414, 0x333333, 0xFFFFFF, 0xB0B0B0, 0xF0F0F0, 0x000000, 0x5AA2FF, 0xC29BFF, 0xF2B134, 0xF0645A },   // 黑白
    { 0xE9EDF2, 0xFFFFFF, 0xCFD8E2, 0x18212C, 0x566474, 0x0A7568, 0xFFFFFF, 0x2A66C8, 0x7A48CC, 0x946000, 0xCF3E31 },   // 淺色
};
#define THEMES      (sizeof(s_themes) / sizeof(s_themes[0]))
_Static_assert(THEMES == T_THEME_LAST - T_THEME_0 + 1, "every theme needs a name in ui_text.c");
static const theme_t *s_th = &s_themes[0];

#define C_BG        lv_color_hex(s_th->bg)
#define C_CARD      lv_color_hex(s_th->card)
#define C_TRACK     lv_color_hex(s_th->track)
#define C_TEXT      lv_color_hex(s_th->text)
#define C_MUTED     lv_color_hex(s_th->muted)
#define C_ACCENT    lv_color_hex(s_th->accent)
#define C_ON_ACCENT lv_color_hex(s_th->on_accent)
#define C_OUT       lv_color_hex(s_th->out)     // 輸出 L、R，與輸入聲道區分
#define C_TOP       lv_color_hex(s_th->top)     // 天花板聲道
#define C_WARN      lv_color_hex(s_th->warn)
#define C_HOT       lv_color_hex(s_th->hot)

// ---- 語言與字型：內建 Montserrat，缺字時改用 ui_font_extra ----
static ui_prefs_t s_prefs;
static lv_font_t  s_f14, s_f16, s_f20;
#define TR(id)      ui_text(s_prefs.lang, (id))

#define W           480
#define H           800
#define PAD         16
#define HEADER_H    56
#define NAV_H       64
#define METER_MIN   (-60)
#define METER_H     212
#define CARD_H      (METER_H + 88)
enum { MODE_BYPASS = HRTF_LAYOUT_COUNT };       // 模式選擇器：各聲道格式依 hrtf_layout_t 順序，最後是 BYPASS
#define METERS      (AUDIO_IN_CHANNELS + AUDIO_OUT_CHANNELS)

// ---- Tune 頁的滑桿：內部以整數步進，scale 換算為實際值 ----
typedef struct {
    ui_text_id_t name;
    size_t      off;                // hrtf_params_t 欄位
    float       scale;
    int32_t     min, max;
    enum { F_PCT, F_CM, F_DB } fmt;
} tune_t;

static const tune_t s_tune[] = {
    { T_AMBIENCE, offsetof(hrtf_params_t, ambience),    0.05f,   0,  30, F_PCT },
    { T_HEAD,     offsetof(hrtf_params_t, head_cm),     0.50f, 104, 126, F_CM  },
    { T_WIDTH,    offsetof(hrtf_params_t, width),       0.05f,  10,  30, F_PCT },
    { T_CENTER,   offsetof(hrtf_params_t, center_db),   0.50f, -24,  12, F_DB  },
    { T_SURROUND, offsetof(hrtf_params_t, surround_db), 0.50f, -24,  12, F_DB  },
    { T_LFE,      offsetof(hrtf_params_t, lfe_db),      0.50f, -24,  20, F_DB  },
    { T_BASS,     offsetof(hrtf_params_t, bass_db),     0.50f, -12,  12, F_DB  },
    { T_TREBLE,   offsetof(hrtf_params_t, treble_db),   0.50f, -12,  12, F_DB  },
};
#define TUNES (sizeof(s_tune) / sizeof(s_tune[0]))

enum { PAGE_MAIN = 0, PAGE_TUNE, PAGE_SETTINGS, PAGES };
static lv_obj_t *s_scr, *s_page[PAGES], *s_nav, *s_status, *s_mode, *s_profile, *s_room, *s_vol, *s_vol_lbl, *s_foot;
static lv_obj_t *s_bar[METERS], *s_bar_lbl[METERS], *s_in_title, *s_top_title;
static lv_obj_t *s_meters, *s_dot[VIS_COUNT];
static lv_obj_t *s_tune_sl[TUNES], *s_tune_lbl[TUNES];
static float     s_meter_db[METERS];
static int       s_meter_hot[METERS];
static hrtf_params_t s_shown;
static bool      s_syncing;
static uint32_t  s_cur_page, s_tick;
static void    (*s_set_volume)(float db);
static void    (*s_prefs_changed)(const ui_prefs_t *prefs);

// 滑桿位置與 macOS 的音量滑桿一致 (實測)：dB = 60 * (sqrt(位置) - 1)，0% = 靜音
static float   vol_to_db(int32_t pct) { return 60.0f * (sqrtf((float)pct / 100.0f) - 1.0f); }
static int32_t vol_from_db(float db)
{
    const float x = fmaxf(fminf(db, 0.0f), -60.0f) / 60.0f + 1.0f;
    return (int32_t)lroundf(100.0f * x * x);
}

static float *field(hrtf_params_t *p, const tune_t *t) { return (float *)((char *)p + t->off); }

static void set_text(lv_obj_t *l, const char *txt)
{
    if (lv_strcmp(lv_label_get_text(l), txt) != 0) {
        lv_label_set_text(l, txt);
    }
}

static lv_obj_t *label(lv_obj_t *parent, const char *txt, const lv_font_t *font, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    return l;
}

static lv_obj_t *panel(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, lv_color_t color, int32_t radius)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, color, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

// 分段選擇器：同時只有一格選取
static lv_obj_t *segmented(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, const char *const *map,
                           const lv_font_t *font, lv_event_cb_t cb)
{
    lv_obj_t *m = lv_buttonmatrix_create(parent);
    lv_buttonmatrix_set_map(m, map);
    lv_buttonmatrix_set_button_ctrl_all(m, LV_BUTTONMATRIX_CTRL_CHECKABLE | LV_BUTTONMATRIX_CTRL_NO_REPEAT);
    lv_buttonmatrix_set_one_checked(m, true);
    lv_obj_set_pos(m, x, y);
    lv_obj_set_size(m, w, h);
    lv_obj_set_style_bg_color(m, C_TRACK, 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(m, 0, 0);
    lv_obj_set_style_radius(m, 12, 0);
    lv_obj_set_style_pad_all(m, 4, 0);
    lv_obj_set_style_pad_gap(m, 4, 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(m, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_width(m, 0, LV_PART_ITEMS);
    lv_obj_set_style_radius(m, 9, LV_PART_ITEMS);
    lv_obj_set_style_text_color(m, C_TEXT, LV_PART_ITEMS);
    lv_obj_set_style_text_font(m, font, LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(m, C_ACCENT, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_text_color(m, C_ON_ACCENT, LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_add_event_cb(m, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return m;
}

static lv_obj_t *slider(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t min, int32_t max, lv_event_cb_t cb, void *user)
{
    lv_obj_t *s = lv_slider_create(parent);
    lv_slider_set_range(s, min, max);
    lv_obj_set_pos(s, x, y);
    lv_obj_set_size(s, w, 10);
    lv_obj_set_ext_click_area(s, 20);
    lv_obj_set_style_bg_color(s, C_TRACK, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, C_ACCENT, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(s, C_TEXT, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 9, LV_PART_KNOB);
    lv_obj_set_style_shadow_width(s, 0, LV_PART_KNOB);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, user);
    return s;
}

// 下拉選單：options 以換行分隔，清單展開時蓋在頁面上方
static lv_obj_t *dropdown(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h, const char *options, uint32_t selected,
                          lv_event_cb_t cb)
{
    lv_obj_t *d = lv_dropdown_create(parent), *list = lv_dropdown_get_list(d);
    lv_dropdown_set_options(d, options);
    lv_dropdown_set_selected(d, selected);
    lv_obj_set_pos(d, x, y);
    lv_obj_set_size(d, w, h);
    lv_obj_t *const both[2] = { d, list };
    for (int i = 0; i < 2; i++) {
        lv_obj_set_style_bg_color(both[i], C_TRACK, 0);
        lv_obj_set_style_bg_opa(both[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(both[i], 0, 0);
        lv_obj_set_style_radius(both[i], 12, 0);
        lv_obj_set_style_shadow_width(both[i], 0, 0);
        lv_obj_set_style_outline_width(both[i], 0, 0);
        lv_obj_set_style_text_font(both[i], &s_f20, 0);
        lv_obj_set_style_text_color(both[i], C_TEXT, 0);
        lv_obj_set_style_pad_hor(both[i], 18, 0);
    }
    lv_obj_set_style_pad_ver(d, (h - lv_font_get_line_height(&s_f20)) / 2, 0);
    lv_obj_set_style_text_color(d, C_MUTED, LV_PART_INDICATOR);
    lv_obj_set_style_text_line_space(list, 26, 0);
    lv_obj_set_style_border_width(list, 1, 0);
    lv_obj_set_style_border_color(list, C_MUTED, 0);
    lv_obj_set_style_max_height(list, 560, 0);
    for (int i = 0; i < 2; i++) {       // 目前選項與按住的選項
        const lv_style_selector_t sel = LV_PART_SELECTED | (i ? LV_STATE_PRESSED : LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(list, C_ACCENT, sel);
        lv_obj_set_style_bg_opa(list, LV_OPA_COVER, sel);
        lv_obj_set_style_text_color(list, C_ON_ACCENT, sel);
    }
    lv_obj_add_event_cb(d, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return d;
}

// =============================================================================
// 事件
// =============================================================================
static void on_mode(lv_event_t *e)
{
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    const uint32_t mode = lv_buttonmatrix_get_selected_button(lv_event_get_target_obj(e));
    p.bypass = (mode == MODE_BYPASS);
    if (!p.bypass) {                    // BYPASS 沿用目前聲道格式，A/B 比較時 USB 不必重新連線
        p.layout = (uint8_t)mode;
    }
    hrtf_engine_set_params(&p);
}

static void on_profile(lv_event_t *e)
{
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    p.profile = (uint8_t)lv_dropdown_get_selected(lv_event_get_target_obj(e));
    hrtf_engine_set_params(&p);
}

static void on_room(lv_event_t *e)
{
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    p.room = (uint8_t)lv_buttonmatrix_get_selected_button(lv_event_get_target_obj(e));
    hrtf_engine_set_params(&p);
}

static void on_volume(lv_event_t *e)
{
    if (s_syncing) return;
    if (s_set_volume) {
        s_set_volume(vol_to_db(lv_slider_get_value(lv_event_get_target_obj(e))));
    }
}

static void on_tune(lv_event_t *e)
{
    if (s_syncing) return;
    const tune_t *t = lv_event_get_user_data(e);
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    *field(&p, t) = (float)lv_slider_get_value(lv_event_get_target_obj(e)) * t->scale;
    hrtf_engine_set_params(&p);
}

static void on_reset(lv_event_t *e)
{
    (void)e;
    hrtf_params_t p, d;
    hrtf_engine_get_params(&p);
    hrtf_params_default(&d);
    for (size_t i = 0; i < TUNES; i++) {
        *field(&p, &s_tune[i]) = *field(&d, &s_tune[i]);
    }
    p.room = d.room;
    hrtf_engine_set_params(&p);
}

void ui_screen_show_page(uint32_t page)
{
    s_cur_page = page < PAGES ? page : PAGE_MAIN;
    lv_buttonmatrix_set_button_ctrl(s_nav, s_cur_page, LV_BUTTONMATRIX_CTRL_CHECKED);
    for (uint32_t i = 0; i < PAGES; i++) {
        if (i == s_cur_page) lv_obj_remove_flag(s_page[i], LV_OBJ_FLAG_HIDDEN);
        else                 lv_obj_add_flag(s_page[i], LV_OBJ_FLAG_HIDDEN);
    }
}

static void on_nav(lv_event_t *e)
{
    ui_screen_show_page(lv_buttonmatrix_get_selected_button(lv_event_get_target_obj(e)));
}

// 換語言或配色：整個畫面以新設定重建。延後到事件結束後執行，避免刪除正在處理事件的元件
static void build(void);
static void rebuild(void *arg)
{
    (void)arg;
    const uint32_t page = s_cur_page;
    lv_obj_clean(s_scr);
    build();
    ui_screen_show_page(page);
}

static void change_prefs(ui_prefs_t next)
{
    if (next.lang == s_prefs.lang && next.theme == s_prefs.theme) {
        return;
    }
    s_prefs = next;
    if (s_prefs_changed) {
        s_prefs_changed(&s_prefs);
    }
    lv_async_call(rebuild, NULL);
}

static void on_language(lv_event_t *e)
{
    ui_prefs_t next = s_prefs;
    next.lang = (uint8_t)lv_dropdown_get_selected(lv_event_get_target_obj(e));
    change_prefs(next);
}

static void on_theme(lv_event_t *e)
{
    ui_prefs_t next = s_prefs;
    next.theme = (uint8_t)lv_dropdown_get_selected(lv_event_get_target_obj(e));
    change_prefs(next);
}

// ---- 首頁卡片的視覺化：左右滑動切換，點一下也會換到下一種 ----
static void show_vis(uint32_t mode)
{
    s_prefs.vis = (uint8_t)mode;
    if (mode == VIS_METERS) lv_obj_remove_flag(s_meters, LV_OBJ_FLAG_HIDDEN);
    else                    lv_obj_add_flag(s_meters, LV_OBJ_FLAG_HIDDEN);
    ui_vis_show(mode);
    for (uint32_t i = 0; i < VIS_COUNT; i++) {
        lv_obj_set_style_bg_color(s_dot[i], i == mode ? C_ACCENT : C_TRACK, 0);
    }
}

static void step_vis(uint32_t step)
{
    show_vis((s_prefs.vis + step) % VIS_COUNT);
    if (s_prefs_changed) {
        s_prefs_changed(&s_prefs);
    }
}

static void on_card(lv_event_t *e)
{
    static lv_point_t from;
    static int32_t dx, dy;
    static bool done;
    const lv_event_code_t code = lv_event_get_code(e);
    lv_point_t p;
    if (code == LV_EVENT_PRESSED) {
        lv_indev_get_point(lv_indev_active(), &from);
        dx = dy = 0;
        done = false;
    } else if (code == LV_EVENT_PRESSING) {
        lv_indev_get_point(lv_indev_active(), &p);
        dx = LV_MAX(dx, LV_ABS(p.x - from.x));
        dy = LV_MAX(dy, LV_ABS(p.y - from.y));
        if (!done && LV_ABS(p.x - from.x) >= 40 && dx > dy) {   // 每次滑動只換一種
            done = true;
            step_vis(p.x < from.x ? 1U : VIS_COUNT - 1U);       // 往左滑 = 下一種
        }
    } else if (code == LV_EVENT_RELEASED && !done && dx < 16 && dy < 16) {
        step_vis(1U);
    }
}

// =============================================================================
// 建立畫面
// =============================================================================
// 依格式顯示 6、8 或 12 條輸入電平；天花板聲道自成一組
static void layout_meters(uint8_t layout)
{
    static const uint8_t pitches[HRTF_LAYOUT_COUNT] = { 56, 41, 28 };
    const int32_t pitch = pitches[layout], n_in = (int32_t)hrtf_layout_channels(layout);
    const bool has_top = layout == HRTF_LAYOUT_714;
    char t[48];
    lv_snprintf(t, sizeof(t), TR(T_INPUT), hrtf_layout_name(layout));
    lv_label_set_text(s_in_title, t);
    if (has_top) lv_obj_remove_flag(s_top_title, LV_OBJ_FLAG_HIDDEN);
    else         lv_obj_add_flag(s_top_title, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < (int)METERS; i++) {
        const bool in = i < (int)AUDIO_IN_CHANNELS, hide = in && i >= n_in;
        const int32_t x = !in ? 362 + (i - (int)AUDIO_IN_CHANNELS) * 41 : 18 + i * pitch + (i >= AUDIO_CH_TFL ? 6 : 0);
        lv_obj_set_width(s_bar[i], (in && has_top) ? 20 : 28);
        lv_obj_set_pos(s_bar[i], x, 40);
        lv_obj_align_to(s_bar_lbl[i], s_bar[i], LV_ALIGN_OUT_BOTTOM_MID, 0, 9);
        if (hide) {
            lv_obj_add_flag(s_bar[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(s_bar_lbl[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_remove_flag(s_bar[i], LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(s_bar_lbl[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static lv_color_t meter_color(int i) { return i >= (int)AUDIO_IN_CHANNELS ? C_OUT : (i >= AUDIO_CH_TFL ? C_TOP : C_ACCENT); }

// 將連續編號的文字以換行串接，作為下拉選單的選項
static const char *join_texts(char *buf, size_t size, uint32_t first, uint32_t count)
{
    int n = 0;
    for (uint32_t i = 0; i < count; i++) {
        n += lv_snprintf(buf + n, size - (size_t)n, "%s%s", i ? "\n" : "", TR(first + i));
    }
    return buf;
}

static void build_main(lv_obj_t *pg)
{
    static const char *const names[METERS] = { "FL", "FR", "FC", "LFE", "SL", "SR", "BL", "BR", "FL", "FR", "BL", "BR", "L", "R" };
    static const char *mode_map[HRTF_LAYOUT_COUNT + 2];
    for (uint32_t i = 0; i < HRTF_LAYOUT_COUNT; i++) {
        mode_map[i] = hrtf_layout_name(i);
    }
    mode_map[MODE_BYPASS]     = TR(T_BYPASS);
    mode_map[MODE_BYPASS + 1] = "";
    char profiles[256];
    const int32_t cw = W - 2 * PAD;

    lv_obj_t *box = panel(pg, PAD, 0, cw, CARD_H, C_CARD, 16), *card = s_meters = panel(box, 0, 0, cw, CARD_H, C_CARD, 16);
    lv_obj_remove_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(box, on_card, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(box, on_card, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(box, on_card, LV_EVENT_RELEASED, NULL);
    s_in_title = label(card, "", &s_f14, C_MUTED);
    lv_obj_set_pos(s_in_title, 18, 12);
    s_top_title = label(card, TR(T_TOP), &s_f14, C_TOP);
    lv_obj_set_pos(s_top_title, 248, 12);
    lv_obj_set_pos(label(card, TR(T_OUTPUT), &s_f14, C_OUT), 366, 12);
    for (int i = 0; i < (int)METERS; i++) {
        lv_obj_t *b = lv_bar_create(card);
        lv_obj_set_size(b, 28, METER_H);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_bar_set_range(b, METER_MIN, 0);
        lv_bar_set_value(b, METER_MIN, LV_ANIM_OFF);
        lv_obj_set_style_radius(b, 6, LV_PART_MAIN);
        lv_obj_set_style_radius(b, 6, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(b, C_TRACK, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, meter_color(i), LV_PART_INDICATOR);
        s_bar[i] = b;
        s_meter_db[i] = METER_MIN;
        s_meter_hot[i] = 0;
        s_bar_lbl[i] = label(card, names[i], &s_f14, i < AUDIO_CH_TFL ? C_TEXT : meter_color(i));
    }

    const ui_vis_style_t vis = {
        .track = C_TRACK, .text = C_TEXT, .muted = C_MUTED, .accent = C_ACCENT, .out = C_OUT, .top = C_TOP, .font = &s_f14,
        .titles = { [VIS_SPECTRUM] = TR(T_VIS_SPECTRUM), [VIS_WAVE] = TR(T_VIS_WAVE), [VIS_FIELD] = TR(T_VIS_FIELD), [VIS_PHASE] = TR(T_VIS_PHASE) },
    };
    ui_vis_create(box, &vis);
    for (int32_t i = 0; i < (int32_t)VIS_COUNT; i++) {
        s_dot[i] = panel(box, cw / 2 - 3 + (i - (int32_t)VIS_COUNT / 2) * 16, CARD_H - 14, 6, 6, C_TRACK, 3);
        lv_obj_remove_flag(s_dot[i], LV_OBJ_FLAG_CLICKABLE);
    }
    show_vis(s_prefs.vis);

    s_mode = segmented(pg, PAD, CARD_H + 16, cw, 68, mode_map, &s_f20, on_mode);

    lv_obj_set_pos(label(pg, TR(T_PROFILE), &s_f14, C_MUTED), PAD + 4, 400);
    s_profile = dropdown(pg, PAD, 422, cw, 54, join_texts(profiles, sizeof(profiles), T_PROFILE_0, HRTF_PROFILE_COUNT), 0, on_profile);

    lv_obj_set_pos(label(pg, TR(T_VOLUME), &s_f14, C_MUTED), PAD + 4, 508);
    s_vol_lbl = label(pg, "100%", &s_f20, C_TEXT);
    lv_obj_align(s_vol_lbl, LV_ALIGN_TOP_RIGHT, -(PAD + 4), 502);
    s_vol = slider(pg, PAD + 14, 552, cw - 28, 0, 100, on_volume, NULL);

    s_foot = label(pg, "", &s_f14, C_MUTED);
    lv_obj_set_width(s_foot, cw);
    lv_obj_set_style_text_align(s_foot, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_foot, PAD, 616);
}

static void build_tune(lv_obj_t *pg)
{
    static const char *room_map[HRTF_ROOM_COUNT + 1];
    for (uint32_t i = 0; i < HRTF_ROOM_COUNT; i++) {
        room_map[i] = TR(T_ROOM_0 + i);
    }
    room_map[HRTF_ROOM_COUNT] = "";
    const int32_t cw = W - 2 * PAD, row = 63, top = 88;
    lv_obj_set_pos(label(pg, TR(T_ROOM), &s_f14, C_MUTED), PAD + 4, 0);
    s_room = segmented(pg, PAD, 22, cw, 54, room_map, &s_f16, on_room);
    lv_obj_t *card = panel(pg, PAD, top, cw, row * (int32_t)TUNES + 8, C_CARD, 16);
    for (size_t i = 0; i < TUNES; i++) {
        const int32_t y = 12 + (int32_t)i * row;
        lv_obj_set_pos(label(card, TR(s_tune[i].name), &s_f16, C_TEXT), 18, y);
        s_tune_lbl[i] = label(card, "", &s_f16, C_ACCENT);
        lv_obj_align(s_tune_lbl[i], LV_ALIGN_TOP_RIGHT, -18, y);
        s_tune_sl[i] = slider(card, 30, y + 31, cw - 60, s_tune[i].min, s_tune[i].max, on_tune, (void *)&s_tune[i]);
        if (s_tune[i].fmt == F_DB) {        // dB 類以 0 為中心向兩側延伸
            lv_bar_set_mode(s_tune_sl[i], LV_BAR_MODE_SYMMETRICAL);
        }
    }
    lv_obj_t *btn = lv_button_create(pg);
    lv_obj_set_pos(btn, PAD, top + row * (int32_t)TUNES + 20);
    lv_obj_set_size(btn, cw, 52);
    lv_obj_set_style_bg_color(btn, C_TRACK, 0);
    lv_obj_set_style_shadow_width(btn, 0, 0);
    lv_obj_set_style_radius(btn, 12, 0);
    lv_obj_add_event_cb(btn, on_reset, LV_EVENT_CLICKED, NULL);
    lv_obj_center(label(btn, TR(T_RESET), &s_f16, C_TEXT));
}

static void build_settings(lv_obj_t *pg)
{
    const int32_t cw = W - 2 * PAD;
    char opts[256];
    int n = 0;
    for (uint32_t i = 0; i < LANG_COUNT; i++) {         // 語言以各自的文字顯示名稱
        n += lv_snprintf(opts + n, sizeof(opts) - (size_t)n, "%s%s", i ? "\n" : "", ui_text(i, T_LANG_NAME));
    }
    lv_obj_set_pos(label(pg, TR(T_LANGUAGE), &s_f14, C_MUTED), PAD + 4, 0);
    dropdown(pg, PAD, 22, cw, 54, opts, s_prefs.lang, on_language);

    lv_obj_set_pos(label(pg, TR(T_COLOR), &s_f14, C_MUTED), PAD + 4, 104);
    dropdown(pg, PAD, 126, cw, 54, join_texts(opts, sizeof(opts), T_THEME_0, THEMES), s_prefs.theme, on_theme);
}

static void build(void)
{
    static const char *nav_map[PAGES + 1];
    lv_obj_t *scr = s_scr;
    s_th = &s_themes[s_prefs.theme];
    nav_map[PAGE_MAIN]     = TR(T_MAIN);
    nav_map[PAGE_TUNE]     = TR(T_TUNE);
    nav_map[PAGE_SETTINGS] = LV_SYMBOL_SETTINGS;
    nav_map[PAGES]         = "";
    lv_obj_set_style_bg_color(scr, C_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_set_pos(label(scr, "HRTF DAC", &lv_font_montserrat_28, C_TEXT), PAD + 4, 13);
    s_status = label(scr, "", &s_f16, C_MUTED);
    lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -(PAD + 4), 21);

    for (int i = 0; i < PAGES; i++) {
        s_page[i] = panel(scr, 0, HEADER_H, W, H - HEADER_H - NAV_H, C_BG, 0);
    }
    build_main(s_page[PAGE_MAIN]);
    build_tune(s_page[PAGE_TUNE]);
    build_settings(s_page[PAGE_SETTINGS]);
    s_nav = segmented(scr, PAD, H - NAV_H + 2, W - 2 * PAD, NAV_H - 12, nav_map, &s_f20, on_nav);
    lv_buttonmatrix_set_button_width(s_nav, PAGE_MAIN, 5);
    lv_buttonmatrix_set_button_width(s_nav, PAGE_TUNE, 5);
    lv_buttonmatrix_set_button_width(s_nav, PAGE_SETTINGS, 2);
    s_shown.head_cm = -1.0f;        // 強制第一次同步
    s_tick = 0;
}

void ui_screen_create(lv_obj_t *scr, const ui_prefs_t *prefs)
{
    s_f14 = lv_font_montserrat_14;
    s_f16 = lv_font_montserrat_16;
    s_f20 = lv_font_montserrat_20;
    s_f14.fallback = &ui_font_extra_14;
    s_f16.fallback = &ui_font_extra_16;
    s_f20.fallback = &ui_font_extra_20;
    s_prefs = *prefs;
    if (s_prefs.lang >= LANG_COUNT) s_prefs.lang = LANG_EN;
    if (s_prefs.theme >= THEMES)    s_prefs.theme = 0;
    if (s_prefs.vis >= VIS_COUNT)   s_prefs.vis = VIS_METERS;
    s_scr = scr;
    build();
    ui_screen_show_page(PAGE_MAIN);
}

// =============================================================================
// 更新
// =============================================================================
static void sync_params(void)
{
    hrtf_params_t p;
    char t[32];
    hrtf_engine_get_params(&p);
    const bool first = s_shown.head_cm < 0.0f;
    s_syncing = true;
    if (first || p.bypass != s_shown.bypass || p.layout != s_shown.layout) {
        const uint32_t mode = p.bypass ? (uint32_t)MODE_BYPASS : p.layout;
        lv_buttonmatrix_set_button_ctrl(s_mode, mode, LV_BUTTONMATRIX_CTRL_CHECKED);
    }
    if (first || p.bypass != s_shown.bypass) {              // BYPASS 時輸入電平停止，標籤變暗
        lv_obj_set_style_text_opa(s_in_title, p.bypass ? LV_OPA_40 : LV_OPA_COVER, 0);
        lv_obj_set_style_text_opa(s_top_title, p.bypass ? LV_OPA_40 : LV_OPA_COVER, 0);
        for (int i = 0; i < (int)AUDIO_IN_CHANNELS; i++) {
            lv_obj_set_style_text_opa(s_bar_lbl[i], p.bypass ? LV_OPA_40 : LV_OPA_COVER, 0);
        }
    }
    if (first || p.layout != s_shown.layout)   layout_meters(p.layout);
    if (first || p.profile != s_shown.profile) lv_dropdown_set_selected(s_profile, p.profile);
    if (first || p.room != s_shown.room)       lv_buttonmatrix_set_button_ctrl(s_room, p.room, LV_BUTTONMATRIX_CTRL_CHECKED);
    for (size_t i = 0; i < TUNES; i++) {
        const float v = *field(&p, &s_tune[i]);
        if (!first && v == *field(&s_shown, &s_tune[i])) {
            continue;
        }
        lv_slider_set_value(s_tune_sl[i], (int32_t)lroundf(v / s_tune[i].scale), LV_ANIM_OFF);
        const int x10 = (int)lroundf(fabsf(v) * 10.0f);
        switch (s_tune[i].fmt) {
            case F_PCT: lv_snprintf(t, sizeof(t), "%d%%", (int)lroundf(v * 100.0f)); break;
            case F_CM:  lv_snprintf(t, sizeof(t), "%d.%d cm", x10 / 10, x10 % 10); break;
            case F_DB:  lv_snprintf(t, sizeof(t), "%s%d.%d dB", x10 == 0 ? "" : (v < 0 ? "-" : "+"), x10 / 10, x10 % 10); break;
        }
        set_text(s_tune_lbl[i], t);
    }
    s_syncing = false;
    s_shown = p;
}

static void sync_volume(float db)
{
    char t[24];
    const int32_t vol = vol_from_db(db);
    if (!lv_obj_has_state(s_vol, LV_STATE_PRESSED) && lv_slider_get_value(s_vol) != vol) {      // 拖動中不搶滑桿
        lv_slider_set_value(s_vol, vol, LV_ANIM_OFF);
    }
    if (vol <= 0) lv_snprintf(t, sizeof(t), "%s", TR(T_MUTE));
    else          lv_snprintf(t, sizeof(t), "%d%%", (int)vol);
    set_text(s_vol_lbl, t);
}

void ui_screen_set_volume_handler(void (*set)(float db)) { s_set_volume = set; }
void ui_screen_set_prefs_handler(void (*changed)(const ui_prefs_t *prefs)) { s_prefs_changed = changed; }

void ui_screen_update(const ui_model_t *m)
{
    char t[128];
    sync_params();
    sync_volume(m->host_mute ? -60.0f : m->volume_db);

    for (int i = 0; i < (int)METERS; i++) {
        const float pk = (i < (int)AUDIO_IN_CHANNELS) ? (s_shown.bypass ? 0.0f : m->in_peak[i]) : m->out_peak[i - (int)AUDIO_IN_CHANNELS];
        const float db = (pk > 1.0e-3f) ? 20.0f * log10f(pk) : (float)METER_MIN;
        const float fall = s_meter_db[i] - 1.2f;            // 約 36 dB/s 回落
        s_meter_db[i] = fmaxf(fmaxf(db, fall), (float)METER_MIN);
        lv_bar_set_value(s_bar[i], (int32_t)lroundf(s_meter_db[i]), LV_ANIM_OFF);
        const int hot = s_meter_db[i] > -1.0f ? 2 : (s_meter_db[i] > -6.0f ? 1 : 0);
        if (hot != s_meter_hot[i]) {
            s_meter_hot[i] = hot;
            lv_obj_set_style_bg_color(s_bar[i], hot == 2 ? C_HOT : (hot == 1 ? C_WARN : meter_color(i)), LV_PART_INDICATOR);
        }
    }

    if (s_cur_page == PAGE_MAIN) {
        const ui_vis_data_t v = {
            .rate = m->rate, .layout = s_shown.layout, .bypass = s_shown.bypass,
            .in_db = s_meter_db, .out_db = s_meter_db + AUDIO_IN_CHANNELS, .floor_db = METER_MIN,
        };
        ui_vis_update(&v);
    }

    lv_color_t col = C_MUTED;
    if (m->switching) {
        lv_snprintf(t, sizeof(t), TR(T_SWITCHING), hrtf_layout_name(s_shown.layout));
        col = C_WARN;
    } else if (!m->usb_mounted) {
        lv_snprintf(t, sizeof(t), "%s", TR(T_NO_USB));
    } else if (!m->usb_high_speed) {
        lv_snprintf(t, sizeof(t), "%s", TR(T_NEED_HS));
        col = C_WARN;
    } else if (m->host_mute) {
        lv_snprintf(t, sizeof(t), "%s", TR(T_MUTED_PC));
        col = C_WARN;
    } else {
        lv_snprintf(t, sizeof(t), "%s kHz  %s", m->rate == AUDIO_RATE_48K ? "48" : "44.1", TR(m->playing ? T_PLAYING : T_READY));
        col = m->playing ? C_ACCENT : C_MUTED;
    }
    if (lv_strcmp(lv_label_get_text(s_status), t) != 0) {
        lv_label_set_text(s_status, t);
        lv_obj_set_style_text_color(s_status, col, 0);
        lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -(PAD + 4), 21);
    }

    static float lim, load;
    lim = fminf(lim, m->limiter_db);
    load = fmaxf(load, m->load_pct);
    if (s_tick++ % 15U == 0U) {                               // 文字每 0.5 秒更新，避免閃動
        const int lx = (int)lroundf(-lim * 10.0f);
        int n = lv_snprintf(t, sizeof(t), "DSP %d%%   %u taps   ", (int)lroundf(load), (unsigned)m->taps);
        n += lv_snprintf(t + n, sizeof(t) - (size_t)n, TR(T_DRIFT), (int)lroundf(m->drift_ppm));
        n += lv_snprintf(t + n, sizeof(t) - (size_t)n, "   ");
        if (lx >= 1) lv_snprintf(t + n, sizeof(t) - (size_t)n, TR(T_LIMITER), lx / 10, lx % 10);
        else         lv_snprintf(t + n, sizeof(t) - (size_t)n, TR(T_DROPOUTS), (unsigned)m->underruns);
        set_text(s_foot, t);
        lim = 0.0f;
        load = 0.0f;
    }
}
