#include "ui_screen.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include "hrtf_engine.h"

#define C_BG        lv_color_hex(0x0E1116)
#define C_CARD      lv_color_hex(0x1A2029)
#define C_TRACK     lv_color_hex(0x2C3542)
#define C_TEXT      lv_color_hex(0xE8ECF1)
#define C_MUTED     lv_color_hex(0x93A0B1)
#define C_ACCENT    lv_color_hex(0x35C2B0)
#define C_OUT       lv_color_hex(0x5AA2FF)     // 輸出 L、R，與輸入聲道區分
#define C_ON_ACCENT lv_color_hex(0x07211E)
#define C_WARN      lv_color_hex(0xF2B134)
#define C_HOT       lv_color_hex(0xF0645A)

#define W           480
#define H           800
#define PAD         16
#define HEADER_H    56
#define NAV_H       64
#define METER_MIN   (-60)
enum { MODE_51 = 0, MODE_71, MODE_BYPASS };
#define METERS      (AUDIO_IN_CHANNELS + AUDIO_OUT_CHANNELS)

// ---- Tune 頁的滑桿：內部以整數步進，scale 換算為實際值 ----
typedef struct {
    const char *name;
    size_t      off;                // hrtf_params_t 欄位
    float       scale;
    int32_t     min, max;
    enum { F_PCT, F_CM, F_DB } fmt;
} tune_t;

static const tune_t s_tune[] = {
    { "Room ambience", offsetof(hrtf_params_t, ambience),    0.05f,   0,  30, F_PCT },
    { "Head size",     offsetof(hrtf_params_t, head_cm),     0.50f, 104, 126, F_CM  },
    { "Stereo width",  offsetof(hrtf_params_t, width),       0.05f,  10,  30, F_PCT },
    { "Center",        offsetof(hrtf_params_t, center_db),   0.50f, -24,  12, F_DB  },
    { "Surround",      offsetof(hrtf_params_t, surround_db), 0.50f, -24,  12, F_DB  },
    { "Subwoofer",     offsetof(hrtf_params_t, lfe_db),      0.50f, -24,  20, F_DB  },
    { "Bass",          offsetof(hrtf_params_t, bass_db),     0.50f, -12,  12, F_DB  },
    { "Treble",        offsetof(hrtf_params_t, treble_db),   0.50f, -12,  12, F_DB  },
};
#define TUNES (sizeof(s_tune) / sizeof(s_tune[0]))

static lv_obj_t *s_page[2], *s_nav, *s_status, *s_mode, *s_profile, *s_room, *s_vol, *s_vol_lbl, *s_foot;
static lv_obj_t *s_bar[METERS], *s_bar_lbl[METERS], *s_in_title;
static lv_obj_t *s_tune_sl[TUNES], *s_tune_lbl[TUNES];
static float     s_meter_db[METERS];
static int       s_meter_hot[METERS];
static hrtf_params_t s_shown;
static bool      s_syncing;
static void    (*s_set_volume)(float db);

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
        p.layout = (mode == MODE_71) ? HRTF_LAYOUT_71 : HRTF_LAYOUT_51;
    }
    hrtf_engine_set_params(&p);
}

static void on_profile(lv_event_t *e)
{
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    p.profile = (uint8_t)lv_buttonmatrix_get_selected_button(lv_event_get_target_obj(e));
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
    lv_buttonmatrix_set_button_ctrl(s_nav, page, LV_BUTTONMATRIX_CTRL_CHECKED);
    lv_obj_add_flag(s_page[page ^ 1U], LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_page[page], LV_OBJ_FLAG_HIDDEN);
}

static void on_nav(lv_event_t *e)
{
    ui_screen_show_page(lv_buttonmatrix_get_selected_button(lv_event_get_target_obj(e)) == 1 ? 1U : 0U);
}

// =============================================================================
// 建立畫面
// =============================================================================
// 5.1 顯示 6 條、7.1 顯示 8 條輸入電平
static void layout_meters(bool is_71)
{
    const int32_t pitch = is_71 ? 41 : 56;
    lv_label_set_text(s_in_title, is_71 ? "7.1 INPUT" : "5.1 INPUT");
    for (int i = 0; i < (int)METERS; i++) {
        const bool in = i < (int)AUDIO_IN_CHANNELS, hide = in && !is_71 && i >= AUDIO_CH_BL;
        const int32_t x = in ? 18 + i * pitch : 362 + (i - (int)AUDIO_IN_CHANNELS) * 41;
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

static lv_color_t meter_color(int i) { return i < (int)AUDIO_IN_CHANNELS ? C_ACCENT : C_OUT; }

static void build_main(lv_obj_t *pg)
{
    static const char *const names[METERS] = { "FL", "FR", "FC", "LFE", "SL", "SR", "BL", "BR", "L", "R" };
    static const char *const mode_map[]    = { "5.1", "7.1", "BYPASS", "" };
    static const char *const profile_map[] = { "Natural", "Music", "Measured", "Large Ear", "\n",    // 順序同 hrtf_profile_t
                                               "HD Std", "HD Large", "Spherical", "Over-Ear", "" };
    const int32_t cw = W - 2 * PAD;

    lv_obj_t *card = panel(pg, PAD, 0, cw, 236, C_CARD, 16);
    s_in_title = label(card, "", &lv_font_montserrat_14, C_MUTED);
    lv_obj_set_pos(s_in_title, 18, 12);
    lv_obj_set_pos(label(card, "OUTPUT", &lv_font_montserrat_14, C_OUT), 366, 12);
    for (int i = 0; i < (int)METERS; i++) {
        lv_obj_t *b = lv_bar_create(card);
        lv_obj_set_size(b, 28, 156);
        lv_bar_set_range(b, METER_MIN, 0);
        lv_bar_set_value(b, METER_MIN, LV_ANIM_OFF);
        lv_obj_set_style_radius(b, 6, LV_PART_MAIN);
        lv_obj_set_style_radius(b, 6, LV_PART_INDICATOR);
        lv_obj_set_style_bg_color(b, C_TRACK, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(b, meter_color(i), LV_PART_INDICATOR);
        s_bar[i] = b;
        s_meter_db[i] = METER_MIN;
        s_bar_lbl[i] = label(card, names[i], &lv_font_montserrat_14, i < (int)AUDIO_IN_CHANNELS ? C_TEXT : C_OUT);
    }

    s_mode = segmented(pg, PAD, 252, cw, 68, mode_map, &lv_font_montserrat_28, on_mode);

    lv_obj_set_pos(label(pg, "PROFILE", &lv_font_montserrat_14, C_MUTED), PAD + 4, 336);
    s_profile = segmented(pg, PAD, 358, cw, 120, profile_map, &lv_font_montserrat_16, on_profile);

    lv_obj_set_pos(label(pg, "VOLUME", &lv_font_montserrat_14, C_MUTED), PAD + 4, 508);
    s_vol_lbl = label(pg, "100%", &lv_font_montserrat_20, C_TEXT);
    lv_obj_align(s_vol_lbl, LV_ALIGN_TOP_RIGHT, -(PAD + 4), 502);
    s_vol = slider(pg, PAD + 14, 552, cw - 28, 0, 100, on_volume, NULL);

    s_foot = label(pg, "", &lv_font_montserrat_14, C_MUTED);
    lv_obj_set_width(s_foot, cw);
    lv_obj_set_style_text_align(s_foot, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_foot, PAD, 616);
}

static void build_tune(lv_obj_t *pg)
{
    static const char *const room_map[] = { "Off", "Studio", "Cinema", "Hall", "" };
    const int32_t cw = W - 2 * PAD, row = 63, top = 88;
    lv_obj_set_pos(label(pg, "ROOM", &lv_font_montserrat_14, C_MUTED), PAD + 4, 0);
    s_room = segmented(pg, PAD, 22, cw, 54, room_map, &lv_font_montserrat_16, on_room);
    lv_obj_t *card = panel(pg, PAD, top, cw, row * (int32_t)TUNES + 8, C_CARD, 16);
    for (size_t i = 0; i < TUNES; i++) {
        const int32_t y = 12 + (int32_t)i * row;
        lv_obj_set_pos(label(card, s_tune[i].name, &lv_font_montserrat_16, C_TEXT), 18, y);
        s_tune_lbl[i] = label(card, "", &lv_font_montserrat_16, C_ACCENT);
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
    lv_obj_center(label(btn, "Reset tuning", &lv_font_montserrat_16, C_TEXT));
}

void ui_screen_create(lv_obj_t *scr)
{
    static const char *const nav_map[] = { "Main", "Tune", "" };
    lv_obj_set_style_bg_color(scr, C_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_set_pos(label(scr, "HRTF DAC", &lv_font_montserrat_28, C_TEXT), PAD + 4, 13);
    s_status = label(scr, "", &lv_font_montserrat_16, C_MUTED);
    lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -(PAD + 4), 21);

    for (int i = 0; i < 2; i++) {
        s_page[i] = panel(scr, 0, HEADER_H, W, H - HEADER_H - NAV_H, C_BG, 0);
    }
    build_main(s_page[0]);
    build_tune(s_page[1]);
    s_nav = segmented(scr, PAD, H - NAV_H + 2, W - 2 * PAD, NAV_H - 12, nav_map, &lv_font_montserrat_20, on_nav);
    ui_screen_show_page(0);
    s_shown.head_cm = -1.0f;        // 強制第一次同步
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
        const uint32_t mode = p.bypass ? MODE_BYPASS : (p.layout == HRTF_LAYOUT_71 ? MODE_71 : MODE_51);
        lv_buttonmatrix_set_button_ctrl(s_mode, mode, LV_BUTTONMATRIX_CTRL_CHECKED);
    }
    if (first || p.bypass != s_shown.bypass) {              // BYPASS 時輸入電平停止，標籤變暗
        lv_obj_set_style_text_opa(s_in_title, p.bypass ? LV_OPA_40 : LV_OPA_COVER, 0);
        for (int i = 0; i < (int)AUDIO_IN_CHANNELS; i++) {
            lv_obj_set_style_text_opa(s_bar_lbl[i], p.bypass ? LV_OPA_40 : LV_OPA_COVER, 0);
        }
    }
    if (first || p.layout != s_shown.layout)   layout_meters(p.layout == HRTF_LAYOUT_71);
    if (first || p.profile != s_shown.profile) lv_buttonmatrix_set_button_ctrl(s_profile, p.profile, LV_BUTTONMATRIX_CTRL_CHECKED);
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
    char t[16];
    const int32_t vol = vol_from_db(db);
    if (!lv_obj_has_state(s_vol, LV_STATE_PRESSED) && lv_slider_get_value(s_vol) != vol) {      // 拖動中不搶滑桿
        lv_slider_set_value(s_vol, vol, LV_ANIM_OFF);
    }
    if (vol <= 0) lv_snprintf(t, sizeof(t), "Mute");
    else          lv_snprintf(t, sizeof(t), "%d%%", (int)vol);
    set_text(s_vol_lbl, t);
}

void ui_screen_set_volume_handler(void (*set)(float db)) { s_set_volume = set; }

void ui_screen_update(const ui_model_t *m)
{
    char t[96];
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

    lv_color_t col = C_MUTED;
    if (m->switching) {
        lv_snprintf(t, sizeof(t), "Switching to %s...", hrtf_layout_name(s_shown.layout));
        col = C_WARN;
    } else if (!m->usb_mounted) {
        lv_snprintf(t, sizeof(t), "USB not connected");
    } else if (!m->usb_high_speed) {
        lv_snprintf(t, sizeof(t), "Needs USB 2.0 HS port");
        col = C_WARN;
    } else if (m->host_mute) {
        lv_snprintf(t, sizeof(t), "Muted by computer");
        col = C_WARN;
    } else {
        lv_snprintf(t, sizeof(t), "%s kHz  %s", m->rate == AUDIO_RATE_48K ? "48" : "44.1", m->playing ? "Playing" : "Ready");
        col = m->playing ? C_ACCENT : C_MUTED;
    }
    if (lv_strcmp(lv_label_get_text(s_status), t) != 0) {
        lv_label_set_text(s_status, t);
        lv_obj_set_style_text_color(s_status, col, 0);
        lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -(PAD + 4), 21);
    }

    static uint32_t tick;
    static float lim, load;
    lim = fminf(lim, m->limiter_db);
    load = fmaxf(load, m->load_pct);
    if (tick++ % 15U == 0U) {                               // 文字每 0.5 秒更新，避免閃動
        const int lx = (int)lroundf(-lim * 10.0f);
        int n = lv_snprintf(t, sizeof(t), "DSP %d%%   %u taps   drift %d ppm   ",
                            (int)lroundf(load), (unsigned)m->taps, (int)lroundf(m->drift_ppm));
        if (lx >= 1) lv_snprintf(t + n, sizeof(t) - (size_t)n, "limiter -%d.%d dB", lx / 10, lx % 10);
        else         lv_snprintf(t + n, sizeof(t) - (size_t)n, "dropouts %u", (unsigned)m->underruns);
        set_text(s_foot, t);
        lim = 0.0f;
        load = 0.0f;
    }
}
