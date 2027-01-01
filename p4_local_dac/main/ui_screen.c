#include "ui_screen.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "hrtf_engine.h"
#include "rate_conv.h"
#include "room_tuning.h"
#include "ui_decor.h"
#include "ui_font.h"
#include "ui_picker.h"
#include "ui_rotate.h"
#include "ui_vis.h"
#include "ui_wifi_card.h"

// ---- 配色 ----
typedef struct {
    uint32_t bg, card, track, text, muted, accent, on_accent, out, top, warn, hot, ready, fault;
} theme_t;

// 每種配色取自一家公開的設計系統，主色、輸出色、天花板色依色相關係挑選。
// 文字對比、三種聲道色彼此的色差 (含紅綠色覺障礙) 由 test_host/check_themes.py 檢查，修改後請重新執行
static const theme_t s_themes[] = {
    { 0xF2F2F7, 0xFFFFFF, 0xE5E5EA, 0x161616, 0x6C6C70, 0x1E6EF4, 0xFFFFFF, 0x008932, 0xB02FC2, 0xB28600, 0xE9152D, 0x008932, 0xE9152D },   // 明亮：Apple，藍、綠、紫
    { 0xDCEDC8, 0xF1F8E9, 0xC8E6C9, 0x3E2723, 0x6D4C41, 0x2E7D32, 0xFFFFFF, 0x5D4037, 0x01579B, 0xE65100, 0xB71C1C, 0x388E3C, 0xB71C1C },   // 自然：Material，葉綠、土褐、天藍
    { 0x061727, 0x012749, 0x003A6D, 0xF2F4F8, 0xA2A9B0, 0x4589FF, 0x001141, 0x08BDBA, 0xD4BBFF, 0xF1C21B, 0xFA4D56, 0x6FDC8C, 0xFA4D56 },   // 深邃：IBM Carbon，藍的鄰近色
    { 0x272525, 0x3C3838, 0x565151, 0xF7F3F2, 0xCAC5C4, 0xFFCCBC, 0x3E2723, 0x4DB6AC, 0xBE95FF, 0xD2A106, 0xEF5350, 0x81C784, 0xEF5350 },   // 舒適：Carbon 暖灰與 Material，蜜桃與藍綠互補
    { 0x1C0F30, 0x31135E, 0x491D8B, 0xF6F2FF, 0xD4BBFF, 0xFF7EB6, 0x2A0A18, 0x33B1FF, 0x42BE65, 0xFDDC69, 0xFF832B, 0x6FDC8C, 0xFA4D56 },   // 霓虹：IBM Carbon，粉紅、藍、綠三分色
    { 0x0D1117, 0x151B23, 0x293038, 0xF0F6FC, 0x9198A1, 0x46C144, 0x010409, 0xA3D3FF, 0xB687F7, 0xEDB431, 0xEB3342, 0x46C144, 0xEB3342 },   // 極客：GitHub Primer，終端機綠
};
#define THEMES      (sizeof(s_themes) / sizeof(s_themes[0]))
_Static_assert(THEMES == T_THEME_LAST - T_THEME_0 + 1, "every theme needs a name in ui_text.c");
static const theme_t *s_th = &s_themes[UI_THEME_DEFAULT];

static lv_color_t theme_color(uint32_t hex) { return ui_decor_snap(lv_color_hex(hex)); }
#define C_BG        theme_color(s_th->bg)
#define C_CARD      theme_color(s_th->card)
#define C_TRACK     theme_color(s_th->track)
#define C_TEXT      theme_color(s_th->text)
#define C_MUTED     theme_color(s_th->muted)
#define C_ACCENT    theme_color(s_th->accent)
#define C_ON_ACCENT theme_color(s_th->on_accent)
#define C_OUT       theme_color(s_th->out)     // 輸出 L、R，與輸入聲道區分
#define C_TOP       theme_color(s_th->top)     // 天花板聲道
#define C_WARN      theme_color(s_th->warn)
#define C_HOT       theme_color(s_th->hot)
#define C_READY     theme_color(s_th->ready)   // 右上角的燈號：綠燈可以播放，紅燈還不行
#define C_FAULT     theme_color(s_th->fault)

// ---- 語言與字型：內建 Montserrat，缺字時改用 ui_font_extra ----
static ui_prefs_t s_prefs;
static lv_font_t  s_f14, s_f16, s_f20;
static lv_font_t  s_f14_mono;       // 同 s_f14，但數字與正負號等寬：持續更新的數字不會推動旁邊的文字
#define TR(id)      ui_text(s_prefs.lang, (id))

#define PAD         16
#define METER_MIN   (-60)

// ---- 版面：直式與橫式的元件相同，只有位置不同。標題列與 nav 以外的 y 由頁面頂端起算 ----
typedef struct {
    int16_t w, h;               // 畫面尺寸
    int16_t title_y;
    box_t   nav, page;
    box_t   card, mode, profile, volume, media, foot;      // Main
    uint8_t mode_side;          // 泡泡在 mode、profile 的哪一側
    box_t   room, tune, reset;  // Tune
    int16_t tune_cols, tune_row, tune_top;          // 滑桿的欄數、列距與第一列的位置
    box_t   pref;               // 設定：第一個按鈕
    int16_t pref_dx, pref_dy;   // 下一個按鈕的位移
    box_t   bright, rate, boost, sync;  // 設定：亮度、輸出取樣率、數位增益、USB 時脈配合
} page_layout_t;

static const page_layout_t s_layouts[2] = {
    {   // 直式 480x800：導覽列在下方，由上而下單欄
        .w = 480, .h = 800, .title_y = 13,
        .nav = { 16, 738, 448, 52 }, .page = { 0, 56, 480, 680 },
        .card = { 16, 0, 448, 300 }, .mode = { 16, 318, 216, 126 }, .profile = { 248, 318, 216, 126 }, .mode_side = PICK_ABOVE,
        .volume = { 16, 462, 448, 54 }, .media = { 16, 556, 448, 56 }, .foot = { 16, 628, 448, 44 },
        .room = { 16, 22, 448, 54 }, .tune = { 16, 86, 448, 530 }, .reset = { 16, 626, 448, 46 },
        .tune_cols = 1, .tune_row = 57, .tune_top = 14,
        .pref = { 16, 0, 448, 84 }, .pref_dx = 0, .pref_dy = 98, .bright = { 16, 294, 448, 84 }, .rate = { 16, 392, 448, 84 }, .boost = { 16, 490, 448, 84 },
        .sync = { 16, 588, 448, 84 },
    },
    {   // 橫式 800x480：導覽列移到標題列，左右兩欄
        .w = 800, .h = 480, .title_y = 17,
        .nav = { 206, 8, 330, 48 }, .page = { 0, 64, 800, 416 },
        .card = { 16, 0, 448, 400 }, .mode = { 480, 0, 304, 84 }, .profile = { 480, 100, 304, 84 }, .mode_side = PICK_LEFT,
        .volume = { 480, 204, 304, 54 }, .media = { 480, 294, 304, 50 }, .foot = { 480, 358, 304, 44 },
        .room = { 16, 22, 520, 54 }, .reset = { 552, 22, 232, 54 }, .tune = { 16, 92, 768, 308 },
        .tune_cols = 2, .tune_row = 58, .tune_top = 14,
        .pref = { 16, 0, 245, 84 }, .pref_dx = 261, .pref_dy = 0, .bright = { 16, 100, 768, 84 }, .boost = { 16, 200, 768, 84 },
        .rate = { 16, 300, 424, 84 }, .sync = { 456, 300, 328, 84 },        // 取樣率的選單最高，上方要留足夠的空間
    },
};
static const page_layout_t *s_pl = &s_layouts[0];
enum { MODE_BYPASS = HRTF_LAYOUT_714 + 1, MODE_STEREO, MODE_AIRPLAY, MODES };     // 模式：前三項為多聲道格式，順序同 hrtf_layout_t
#define RATES       RC_OUT_SETTINGS     // 自動、來源的 2 倍與 4 倍，以及各種取樣率
#define METERS      (AUDIO_IN_CHANNELS + AUDIO_OUT_CHANNELS)

// ---- Tune 頁的滑桿：內部以整數步進，scale 換算為實際值 ----
typedef struct {
    ui_text_id_t name;
    size_t      off;                // hrtf_params_t 欄位
    float       scale;
    int32_t     min, max;
    enum { F_PCT, F_CM, F_DB, F_ROOM } fmt;     // F_ROOM：殘響時間與百分比
    bool        stereo;             // 立體聲模式也能調整
} tune_t;

static const tune_t s_tune[] = {
    { T_AMBIENCE, offsetof(hrtf_params_t, ambience),    0.05f,   0,  30, F_ROOM, false },
    { T_HEAD,     offsetof(hrtf_params_t, head_cm),     0.50f, 104, 126, F_CM, false },
    { T_HEIGHT,   offsetof(hrtf_params_t, height_db),   0.50f, -12,  12, F_DB, false },
    { T_WIDTH,    offsetof(hrtf_params_t, width),       0.05f,  10,  30, F_PCT, true },
    { T_CENTER,   offsetof(hrtf_params_t, center_db),   0.50f, -24,  12, F_DB, false },
    { T_SURROUND, offsetof(hrtf_params_t, surround_db), 0.50f, -24,  12, F_DB, false },
    { T_LFE,      offsetof(hrtf_params_t, lfe_db),      0.50f, -24,  20, F_DB, false },
    { T_BASS,     offsetof(hrtf_params_t, bass_db),     0.50f, -12,  12, F_DB, true },
    { T_TREBLE,   offsetof(hrtf_params_t, treble_db),   0.50f, -12,  12, F_DB, true },
};
#define TUNES (sizeof(s_tune) / sizeof(s_tune[0]))

enum { PAGE_MAIN = 0, PAGE_TUNE, PAGE_SETTINGS, PAGES };
static lv_obj_t *s_scr, *s_page[PAGES], *s_nav, *s_status, *s_led, *s_mode, *s_profile, *s_room, *s_vol, *s_vol_lbl, *s_foot, *s_bright_lbl, *s_rate, *s_boost, *s_sync, *s_media[MEDIA_KEYS], *s_media_icon;
static lv_obj_t *s_bar[METERS], *s_bar_lbl[METERS], *s_in_title, *s_top_title;
static lv_obj_t *s_meters, *s_dot[VIS_COUNT];
static lv_obj_t *s_tune_sl[TUNES], *s_tune_lbl[TUNES], *s_tune_tick[TUNES], *s_tune_name[TUNES], *s_room_title, *s_reset;
static float     s_meter_db[METERS];
static uint8_t   s_meter_hot[METERS];
static int16_t   s_meter_top[METERS];   // 電平頂端在凹槽內的 y
static hrtf_params_t s_shown;
static bool      s_syncing;
static uint32_t  s_cur_page, s_tick;
static void    (*s_set_volume)(float db);
static void    (*s_press_media)(media_key_t key);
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

static bool mono_glyph(const lv_font_t *f, lv_font_glyph_dsc_t *g, uint32_t c, uint32_t next)
{
    (void)next;                     // 不用字距微調，寬度才與相鄰的字無關
    if (!lv_font_get_glyph_dsc_fmt_txt(f, g, c, 0)) {
        return false;
    }
    if ((c >= '0' && c <= '9') || c == '+' || c == '-') {
        const int32_t w = (int32_t)(uintptr_t)f->user_data;
        g->ofs_x = (int16_t)(g->ofs_x + (w - g->adv_w) / 2);
        g->adv_w = (uint16_t)w;
    }
    return true;
}

static void make_mono(lv_font_t *f, const lv_font_t *from)
{
    int32_t w = 0;
    for (const char *c = "0123456789+-"; *c; c++) {
        w = LV_MAX(w, lv_font_get_glyph_width(from, (uint32_t)*c, 0));
    }
    *f = *from;
    f->user_data = (void *)(uintptr_t)w;
    f->get_glyph_dsc = mono_glyph;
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
static lv_obj_t *segmented(lv_obj_t *parent, const box_t *b, const char *const *map, const lv_font_t *font, lv_event_cb_t cb)
{
    lv_obj_t *m = lv_buttonmatrix_create(parent);
    lv_buttonmatrix_set_map(m, map);
    lv_buttonmatrix_set_button_ctrl_all(m, LV_BUTTONMATRIX_CTRL_CHECKABLE | LV_BUTTONMATRIX_CTRL_NO_REPEAT);
    lv_buttonmatrix_set_one_checked(m, true);
    lv_obj_set_pos(m, b->x, b->y);
    lv_obj_set_size(m, b->w, b->h);
    lv_obj_set_style_border_width(m, 0, 0);
    ui_decor(m, DECOR_WELL, 14);
    lv_obj_set_style_pad_all(m, 4, 0);
    lv_obj_set_style_pad_gap(m, 4, 0);
    lv_obj_set_style_bg_opa(m, LV_OPA_TRANSP, LV_PART_ITEMS);
    lv_obj_set_style_shadow_width(m, 0, LV_PART_ITEMS);
    lv_obj_set_style_border_width(m, 0, LV_PART_ITEMS);
    lv_obj_set_style_radius(m, 10, LV_PART_ITEMS);
    lv_obj_set_style_text_color(m, C_TEXT, LV_PART_ITEMS);
    lv_obj_set_style_text_font(m, font, LV_PART_ITEMS);
    const lv_style_selector_t on = LV_PART_ITEMS | LV_STATE_CHECKED;
    lv_obj_set_style_bg_opa(m, LV_OPA_COVER, on);
    lv_obj_set_style_bg_color(m, ui_decor_shade(C_ACCENT, 34), on);
    lv_obj_set_style_bg_grad_color(m, ui_decor_shade(C_ACCENT, -34), on);
    lv_obj_set_style_bg_grad_dir(m, LV_GRAD_DIR_VER, on);
    lv_obj_set_style_border_width(m, 1, on);
    lv_obj_set_style_border_color(m, ui_decor_rim(DECOR_ACTIVE), on);
    ui_decor_shadow(m, C_ACCENT, 12, 0, LV_OPA_40, on);
    lv_obj_set_style_text_color(m, C_ON_ACCENT, on);
    lv_obj_add_event_cb(m, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return m;
}

// 滑桿下方的刻度：TICKS_ALL 為每 10%，否則只標出兩端與預設值 (千分比)，存放在物件的 user_data
#define TICKS_ALL 1001U
static void on_draw_ticks(lv_event_t *e)
{
    const uint32_t mark = (uint32_t)(uintptr_t)lv_obj_get_user_data(lv_event_get_target_obj(e)), n = mark == TICKS_ALL ? 11U : 3U;
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t at = mark == TICKS_ALL ? i * 100U : i == 0U ? 0U : i == 1U ? mark : 1000U;
        const bool major = mark == TICKS_ALL ? i % 5U == 0U : i == 1U;
        const int32_t x = a.x1 + (lv_area_get_width(&a) - 2) * (int32_t)at / 1000;
        const lv_area_t t = { x, a.y1, x + 1, a.y1 + (major ? 6 : 3) };
        d.bg_color = lv_color_mix(C_MUTED, C_CARD, major ? LV_OPA_80 : LV_OPA_40);
        lv_draw_rect(lv_event_get_layer(e), &d, &t);
    }
}

static lv_obj_t *ticks(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, uint32_t mark)
{
    lv_obj_t *o = panel(parent, x, y, w, 7, C_CARD, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(o, (void *)(uintptr_t)mark);
    lv_obj_add_event_cb(o, on_draw_ticks, LV_EVENT_DRAW_MAIN, NULL);
    return o;
}

static lv_obj_t *slider(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t min, int32_t max, lv_event_cb_t cb, void *user)
{
    lv_obj_t *s = lv_slider_create(parent);
    lv_slider_set_range(s, min, max);
    lv_obj_set_pos(s, x, y);
    lv_obj_set_size(s, w, 10);
    lv_obj_set_ext_click_area(s, 20);
    lv_obj_set_style_bg_color(s, ui_decor_base(DECOR_WELL), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_color(s, ui_decor_rim(DECOR_WELL), LV_PART_MAIN);
    lv_obj_set_style_border_width(s, 1, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s, ui_decor_shade(C_ACCENT, 40), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(s, ui_decor_shade(C_ACCENT, -50), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_dir(s, LV_GRAD_DIR_VER, LV_PART_INDICATOR);
    // 圓鈕：外圈、主色圓心與陰影
    const lv_color_t knob = lv_color_hex(0xEEF2F6);
    lv_obj_set_style_bg_color(s, C_ACCENT, LV_PART_KNOB);
    lv_obj_set_style_border_color(s, knob, LV_PART_KNOB);
    lv_obj_set_style_border_width(s, 9, LV_PART_KNOB);
    lv_obj_set_style_border_opa(s, LV_OPA_COVER, LV_PART_KNOB);
    lv_obj_set_style_outline_color(s, ui_decor_shade(knob, -90), LV_PART_KNOB);
    lv_obj_set_style_outline_width(s, 1, LV_PART_KNOB);
    lv_obj_set_style_pad_all(s, 9, LV_PART_KNOB);
    ui_decor_shadow(s, lv_color_black(), 12, 4, LV_OPA_60, LV_PART_KNOB);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, user);
    return s;
}

// =============================================================================
// 事件
// =============================================================================
static void pick_mode(uint32_t mode)
{
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    p.bypass = (mode == MODE_BYPASS);
    if (mode == MODE_AIRPLAY) {
        room_tuning_set_layout(&p, HRTF_LAYOUT_AIRPLAY);
        ui_wifi_card_show();            // 已經在 AirPlay 時再選一次，可重新顯示 Wi-Fi 狀態
    } else if (mode == MODE_STEREO) {
        room_tuning_set_layout(&p, HRTF_LAYOUT_STEREO);
    } else if (!p.bypass) {             // BYPASS 沿用目前的來源與聲道格式，A/B 比較時不必重新連線
        room_tuning_set_layout(&p, mode);
    }
    hrtf_engine_set_params(&p);
}

static void pick_profile(uint32_t i)
{
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    p.profile = (uint8_t)i;
    hrtf_engine_set_params(&p);
}

static void on_room(lv_event_t *e)
{
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    room_tuning_select(&p, lv_buttonmatrix_get_selected_button(lv_event_get_target_obj(e)));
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
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    room_tuning_reset(&p);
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

// 換語言或配色：整個畫面以新設定重建 (換方向由 ui.c 重建)。延後到事件結束後執行，避免刪除正在處理事件的元件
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
    const bool restyle = next.lang != s_prefs.lang || next.theme != s_prefs.theme;
    if (!restyle && next.rot == s_prefs.rot) {
        return;
    }
    s_prefs = next;
    if (s_prefs_changed) {
        s_prefs_changed(&s_prefs);
    }
    if (restyle) {
        lv_async_call(rebuild, NULL);
    }
}

static void pick_language(uint32_t i)
{
    ui_prefs_t next = s_prefs;
    next.lang = (uint8_t)i;
    change_prefs(next);
}

static void pick_theme(uint32_t i)
{
    ui_prefs_t next = s_prefs;
    next.theme = (uint8_t)i;
    change_prefs(next);
}

static void pick_rotation(uint32_t i)
{
    ui_prefs_t next = s_prefs;
    next.rot = (uint8_t)i;
    change_prefs(next);
}

static void show_brightness(void)
{
    char t[8];
    lv_snprintf(t, sizeof(t), "%u%%", s_prefs.bright);
    set_text(s_bright_lbl, t);
}

static void on_brightness(lv_event_t *e)        // 拖動時立即生效
{
    const uint8_t v = (uint8_t)lv_slider_get_value(lv_event_get_target_obj(e));
    if (v == s_prefs.bright) return;
    s_prefs.bright = v;
    show_brightness();
    if (s_prefs_changed) {
        s_prefs_changed(&s_prefs);
    }
}

// ---- 各選擇按鈕的選項與圖示 ----
static const char *layout_name(uint32_t l)   { return l == HRTF_LAYOUT_STEREO ? TR(T_STEREO) : hrtf_layout_name(l); }
static const char *mode_name(uint32_t i)     { return i == MODE_BYPASS ? TR(T_BYPASS) : layout_name(i == MODE_STEREO ? HRTF_LAYOUT_STEREO : i == MODE_AIRPLAY ? HRTF_LAYOUT_AIRPLAY : i); }
static const char *rate_name(uint32_t i)
{
    static const char *const khz[RC_RATES] = { "44.1 kHz", "48 kHz", "88.2 kHz", "96 kHz", "176.4 kHz", "192 kHz", "352.8 kHz", "384 kHz" };
    return i >= RC_OUT_FIXED ? khz[i - RC_OUT_FIXED] : TR(i == 0U ? T_AUTO : i == 1U ? T_RATE_X2 : T_RATE_X4);
}
static const char *boost_name(uint32_t i)    { return i == 0 ? TR(T_ORIGINAL) : i == 1 ? "+3 dB" : "+6 dB"; }
static const char *sync_name(uint32_t i)     { return TR(T_SYNC_0 + i); }
static const char *profile_name(uint32_t i)  { return TR(T_PROFILE_0 + i); }
static const char *language_name(uint32_t i) { return ui_text(i, T_LANG_NAME); }        // 以各自的文字顯示
static const char *theme_name(uint32_t i)    { return TR(T_THEME_0 + i); }
static void pick_boost(uint32_t i)
{
    s_prefs.boost = (uint8_t)i;
    if (s_prefs_changed) {
        s_prefs_changed(&s_prefs);
    }
}

static void pick_sync(uint32_t i)
{
    s_prefs.sync = (uint8_t)i;
    if (s_prefs_changed) {
        s_prefs_changed(&s_prefs);
    }
}

static void pick_rate(uint32_t i)
{
    s_prefs.out_rate = (uint8_t)i;
    if (s_prefs_changed) {
        s_prefs_changed(&s_prefs);
    }
}

static const char *rotation_name(uint32_t i)
{
    static const char *const deg[UI_ROTATIONS] = { NULL, "90°", "180°", "270°" };
    return i ? deg[i] : TR(T_ROT_STD);
}

static void draw_box(lv_layer_t *layer, int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius, lv_color_t color, int32_t border)
{
    const lv_area_t a = { x, y, x + w - 1, y + h - 1 };
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = radius;
    d.bg_color = d.border_color = color;
    d.bg_opa = border ? LV_OPA_TRANSP : LV_OPA_COVER;
    d.border_width = border;
    lv_draw_rect(layer, &d, &a);
}

static void draw_text(lv_layer_t *layer, const lv_area_t *a, const char *t, const lv_font_t *font, lv_color_t color)
{
    lv_area_t line = *a;
    line.y1 += (lv_area_get_height(a) - lv_font_get_line_height(font)) / 2;
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = t;
    d.font = font;
    d.color = color;
    d.align = LV_TEXT_ALIGN_CENTER;
    lv_draw_label(layer, &d, &line);
}

// 由上往下看的喇叭位置；7.1.4 的天花板聲道在內圈
static void mode_icon(lv_layer_t *layer, const lv_area_t *a, uint32_t mode, lv_color_t color)
{
    static const int16_t angles[3][7] = { { 0, 35, 325, 110, 250, -1, -1 }, { 0, 40, 320, 90, 270, 140, 220 }, { 40, 320, -1 } };
    const int32_t size = lv_area_get_width(a), cx = a->x1 + size / 2, cy = a->y1 + size / 2, dot = size / 6, r = (size - dot) / 2;
    if (mode == MODE_AIRPLAY) {
        draw_text(layer, a, LV_SYMBOL_WIFI, &lv_font_montserrat_28, color);
        return;
    }
    if (mode == MODE_BYPASS) {          // 兩個聲道直接通過
        draw_box(layer, a->x1 + 3, cy - size / 6 - 2, size - 6, 4, 2, color, 0);
        draw_box(layer, a->x1 + 3, cy + size / 6 - 2, size - 6, 4, 2, color, 0);
        return;
    }
    const int16_t *const deg = angles[mode == MODE_STEREO ? 2 : mode != HRTF_LAYOUT_51];
    draw_box(layer, cx - r, cy - r, 2 * r, 2 * r, LV_RADIUS_CIRCLE, lv_color_mix(color, C_CARD, lv_color_eq(color, C_ON_ACCENT) ? LV_OPA_30 : LV_OPA_40), 1);
    for (int i = 0; i < 7 && deg[i] >= 0; i++) {
        draw_box(layer, cx + r * lv_trigo_sin(deg[i]) / 32768 - dot / 2, cy - r * lv_trigo_cos(deg[i]) / 32768 - dot / 2, dot, dot, LV_RADIUS_CIRCLE, color, 0);
    }
    if (mode == HRTF_LAYOUT_714) {
        for (int i = 0; i < 4; i++) {
            const int32_t d = size / 9;
            draw_box(layer, cx + (i & 1 ? 1 : -1) * size / 7 - d / 2, cy + (i & 2 ? 1 : -1) * size / 7 - d / 2, d, d, LV_RADIUS_CIRCLE,
                     lv_color_eq(color, C_ON_ACCENT) ? color : C_TOP, 0);
        }
    } else {
        draw_box(layer, cx - size / 8, cy - size / 8, size / 4, size / 4, LV_RADIUS_CIRCLE, color, 2);
    }
}

static void profile_icon(lv_layer_t *layer, const lv_area_t *a, uint32_t i, lv_color_t color)      // 耳機
{
    (void)i;
    const int32_t size = lv_area_get_width(a), r = size * 9 / 20, w = size / 5, h = size * 2 / 5, y = a->y1 + size / 2;
    lv_draw_arc_dsc_t d;
    lv_draw_arc_dsc_init(&d);
    d.color = color;
    d.width = 4;
    d.center.x = a->x1 + size / 2;
    d.center.y = y + 1;
    d.radius = (uint16_t)r;
    d.start_angle = 180;
    d.end_angle = 360;
    lv_draw_arc(layer, &d);
    draw_box(layer, a->x1 + size / 2 - r, y, w, h, 4, color, 0);
    draw_box(layer, a->x1 + size / 2 + r - w, y, w, h, 4, color, 0);
}

static void language_icon(lv_layer_t *layer, const lv_area_t *a, uint32_t i, lv_color_t color)
{
    (void)i;
    draw_text(layer, a, "Aa", &lv_font_montserrat_20, color);
}

static void theme_icon(lv_layer_t *layer, const lv_area_t *a, uint32_t i, lv_color_t color)         // 該配色的背景、主色與輸出色
{
    const int32_t size = lv_area_get_width(a), in = size - 4, d = in / 2;
    draw_box(layer, a->x1, a->y1, size, size, LV_RADIUS_CIRCLE, color, 2);
    draw_box(layer, a->x1 + 2, a->y1 + 2, in, in, LV_RADIUS_CIRCLE, theme_color(s_themes[i].bg), 0);
    draw_box(layer, a->x1 + size / 2 - d * 3 / 4, a->y1 + (size - d) / 2, d, d, LV_RADIUS_CIRCLE, theme_color(s_themes[i].out), 0);
    draw_box(layer, a->x1 + size / 2 - d / 4, a->y1 + (size - d) / 2, d, d, LV_RADIUS_CIRCLE, theme_color(s_themes[i].accent), 0);
}

static void rotation_icon(lv_layer_t *layer, const lv_area_t *a, uint32_t i, lv_color_t color)      // 粗邊是畫面的上緣
{
    const int32_t size = lv_area_get_width(a), l = size * 9 / 10, s = size * 6 / 10, t = size / 6;
    const int32_t w = i & 1 ? l : s, h = i & 1 ? s : l, x = a->x1 + (size - w) / 2, y = a->y1 + (size - h) / 2;
    draw_box(layer, x, y, w, h, 4, color, 2);
    draw_box(layer, i == 1 ? x + w - t : x, i == 2 ? y + h - t : y, i & 1 ? t : w, i & 1 ? h : t, 3, color, 0);
}

static void rate_icon(lv_layer_t *layer, const lv_area_t *a, uint32_t i, lv_color_t color)          // 取樣後的波形
{
    static const int8_t h[7] = { 4, 9, 6, 0, -6, -9, -4 };
    (void)i;
    const int32_t size = lv_area_get_width(a), w = size / 10, cy = a->y1 + size / 2;
    for (int32_t k = 0; k < 7; k++) {
        const int32_t x = a->x1 + (size - w) * k / 6, y = cy - size * h[k] / 22;
        draw_box(layer, x, LV_MIN(y, cy) - w / 2, w, LV_ABS(y - cy) + w, w / 2, color, 0);
    }
}

static void boost_icon(lv_layer_t *layer, const lv_area_t *a, uint32_t i, lv_color_t color)         // 由低到高的三條，選到幾級就填滿幾條
{
    const int32_t size = lv_area_get_width(a), w = size / 4, gap = (size - 3 * w) / 2;
    for (int32_t k = 0; k < 3; k++) {
        const int32_t h = size * (k + 2) / 5 + size / 5;
        draw_box(layer, a->x1 + k * (w + gap), a->y1 + size - h, w, h, 3, color, (uint32_t)k <= i ? 0 : 2);
    }
}

static void sync_icon(lv_layer_t *layer, const lv_area_t *a, uint32_t i, lv_color_t color)          // 上下兩端的時脈：配合得越頻繁，連線越多；取消時沒有連線
{
    const int32_t size = lv_area_get_width(a), bar = size / 5, w = size / 10, links = i == 0 ? 4 : i == 1 ? 2 : 0;
    draw_box(layer, a->x1, a->y1, size, bar, bar / 2, color, 0);
    draw_box(layer, a->x1, a->y1 + size - bar, size, bar, bar / 2, color, 0);
    for (int32_t k = 0; k < links; k++) {
        draw_box(layer, a->x1 + size * (2 * k + 1) / (2 * links) - w / 2, a->y1 + bar + 2, w, size - 2 * bar - 4, 1, color, 0);
    }
}

static const ui_picker_t s_pick_mode     = { mode_name, mode_icon, pick_mode, MODES, 3, PICK_ICON_TOP };
static const ui_picker_t s_pick_profile  = { profile_name, profile_icon, pick_profile, HRTF_PROFILE_COUNT, 2, PICK_TEXT };
static const ui_picker_t s_pick_language = { language_name, language_icon, pick_language, LANG_COUNT, 2, PICK_TEXT };
static const ui_picker_t s_pick_theme    = { theme_name, theme_icon, pick_theme, THEMES, 2, PICK_ICON_LEFT };
static const ui_picker_t s_pick_rotation = { rotation_name, rotation_icon, pick_rotation, UI_ROTATIONS, 2, PICK_ICON_LEFT };
static const ui_picker_t s_pick_rate     = { rate_name, rate_icon, pick_rate, RATES, 3, PICK_CENTER };
static const ui_picker_t s_pick_boost    = { boost_name, boost_icon, pick_boost, UI_BOOSTS, 3, PICK_CENTER };
static const ui_picker_t s_pick_sync     = { sync_name, sync_icon, pick_sync, UI_SYNCS, 1, PICK_CENTER };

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
    const ui_touch_t touch = ui_touch(e);
    if (touch != TOUCH_NONE) {
        step_vis(touch == TOUCH_PREV ? VIS_COUNT - 1U : 1U);
    }
}

// =============================================================================
// 建立畫面
// =============================================================================
// 依格式顯示 2、6、8 或 12 條輸入電平；天花板聲道自成一組
static void layout_meters(uint8_t layout)
{
    static const uint8_t pitches[HRTF_LAYOUT_COUNT] = { 56, 41, 28, 84, 84 }, lefts[HRTF_LAYOUT_COUNT] = { 18, 18, 18, 116, 116 };
    const int32_t pitch = pitches[layout], left = lefts[layout], n_in = (int32_t)hrtf_layout_channels(layout);
    const bool has_top = layout == HRTF_LAYOUT_714;
    char t[48];
    lv_snprintf(t, sizeof(t), TR(T_INPUT), layout_name(layout));
    lv_label_set_text(s_in_title, t);
    if (has_top) lv_obj_remove_flag(s_top_title, LV_OBJ_FLAG_HIDDEN);
    else         lv_obj_add_flag(s_top_title, LV_OBJ_FLAG_HIDDEN);
    for (int i = 0; i < (int)METERS; i++) {
        const bool in = i < (int)AUDIO_IN_CHANNELS, hide = in && i >= n_in;
        const int32_t x = !in ? 362 + (i - (int)AUDIO_IN_CHANNELS) * 41 : left + i * pitch + (i >= AUDIO_CH_TFL ? 6 : 0);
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

// 電平卡片的底圖：標題下的細線、每 12 dB 的刻度線、輸入與輸出之間的分隔
static void on_draw_meters(lv_event_t *e)
{
    lv_layer_t *la = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const int32_t h = lv_area_get_height(&a) - 88;
    const lv_color_t line = lv_color_mix(C_TEXT, C_CARD, 70);
    ui_decor_line(la, a.x1 + 18, a.y1 + 33, 320, false, line, LV_OPA_80);
    ui_decor_line(la, a.x1 + 362, a.y1 + 33, 69, false, C_OUT, LV_OPA_60);
    for (int32_t db = -12; db > METER_MIN; db -= 12) {
        ui_decor_line(la, a.x1 + 10, a.y1 + 40 + h * db / METER_MIN, 428, false, line, LV_OPA_50);
    }
    ui_decor_line(la, a.x1 + 350, a.y1 + 36, h + 34, true, line, LV_OPA_80);
}

static lv_color_t meter_color(int i) { return i >= (int)AUDIO_IN_CHANNELS ? C_OUT : (i >= AUDIO_CH_TFL ? C_TOP : C_ACCENT); }

// 電平柱：凹槽、漸層與頂端的亮線。漸層固定在凹槽上、只露出電平以下的部分，因此電平變動時只需重畫變動的那一段。
// 物件本身的底色不透明，LVGL 就不會重畫後面的卡片與陰影
#define METER_R     6
static void on_draw_bar(lv_event_t *e)
{
    const int i = (int)(uintptr_t)lv_event_get_user_data(e);
    lv_layer_t *la = lv_event_get_layer(e);
    const lv_area_t clip = la->_clip_area;
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const int32_t top = a.y1 + s_meter_top[i];
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = METER_R;
    if (clip.y1 < top + METER_R) {              // 只重畫柱身時，凹槽會被完全蓋住
        d.bg_color = ui_decor_base(DECOR_WELL);
        d.border_color = ui_decor_rim(DECOR_WELL);
        d.border_width = 1;
        lv_draw_rect(la, &d, &a);
        d.border_width = 0;
    }
    if (top > a.y2 - 2) {
        return;
    }
    const lv_color_t c = s_meter_hot[i] == 2 ? C_HOT : (s_meter_hot[i] == 1 ? C_WARN : meter_color(i));
    const bool light = lv_color_luminance(C_CARD) > 128;
    d.bg_grad.dir = LV_GRAD_DIR_VER;
    d.bg_grad.stops_count = 2;
    d.bg_grad.stops[0] = (lv_grad_stop_t){ .color = ui_decor_shade(c, light ? 70 : 40), .opa = LV_OPA_COVER, .frac = 0 };
    d.bg_grad.stops[1] = (lv_grad_stop_t){ .color = ui_decor_shade(c, light ? -20 : -80), .opa = LV_OPA_COVER, .frac = 255 };
    la->_clip_area.y1 = LV_MAX(clip.y1, top);
    if (la->_clip_area.y1 <= clip.y2) {
        lv_draw_rect(la, &d, &a);
    }
    la->_clip_area = clip;
    if (s_meter_top[i] >= METER_R && top < a.y2 - METER_R) {
        const lv_area_t cap = { a.x1, top, a.x2, top + 1 };
        lv_draw_rect_dsc_init(&d);
        d.bg_color = ui_decor_shade(c, light ? -60 : 130);
        lv_draw_rect(la, &d, &cap);
    }
}

static void set_meter(int i, float db, uint8_t hot)
{
    const int32_t top = (int32_t)lroundf((float)lv_obj_get_height(s_bar[i]) * db / (float)METER_MIN), was = s_meter_top[i];
    if (hot != s_meter_hot[i]) {
        s_meter_hot[i] = hot;
        lv_obj_invalidate(s_bar[i]);
    }
    if (top == was) {
        return;
    }
    s_meter_top[i] = (int16_t)top;
    lv_area_t a;
    lv_obj_get_coords(s_bar[i], &a);
    a.y2 = LV_MIN(a.y1 + LV_MAX(top, was) + 1, a.y2);
    a.y1 += LV_MIN(top, was);
    lv_obj_invalidate_area(s_bar[i], &a);
}

// 是否正在播放，決定中間按鈕的圖示。單位為畫面更新次數 (33 ms)
static struct {
    bool     shown, real;       // 顯示的狀態、依來源判斷的狀態
    uint16_t expect;            // 按下按鈕後先顯示預期的狀態，等來源跟上；到 0 仍未跟上時改回實際狀態
    uint16_t grace;             // 換首期間的無聲不算停止
    uint16_t sound, quiet;      // 連續有聲、無聲的次數
} s_play;

static void show_play(bool on)
{
    s_play.shown = on;
    set_text(s_media_icon, on ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
}

static void update_play(const ui_model_t *m)
{
    enum { START = 8, STOP = 45 };              // 0.25 秒、1.5 秒
    bool sound = false;
    for (uint32_t c = 0; m->playing && c < AUDIO_IN_CHANNELS; c++) {
        sound |= m->in_peak[c] > 0.0f;          // 暫停時電腦送出的是完全的零，再小的聲音都算播放中
    }
    s_play.sound = sound ? (uint16_t)LV_MIN(s_play.sound + 1, START) : 0U;
    s_play.quiet = sound || s_play.grace > 0U ? 0U : (uint16_t)LV_MIN(s_play.quiet + 1, STOP);
    s_play.grace -= s_play.grace > 0U;
    if (!m->can_control)    s_play.real = false;
    else if (m->airplay)    s_play.real = m->air_playing;
    else if (s_play.real)   s_play.real = s_play.quiet < STOP;
    else                    s_play.real = s_play.sound >= START;

    if (s_play.expect > 0U && s_play.real != s_play.shown && m->can_control) {
        s_play.expect--;
        return;
    }
    s_play.expect = 0;
    show_play(s_play.real);
}

static void on_media(lv_event_t *e)
{
    const media_key_t key = (media_key_t)(uintptr_t)lv_event_get_user_data(e);
    if (key == MEDIA_PLAY_PAUSE) {
        show_play(!s_play.shown);
        s_play.expect = s_play.shown ? 150U : 90U;      // 開始播放可能要先載入，等 5 秒；暫停等 3 秒
        s_play.quiet = 0;
        s_play.grace = 0;
    } else {
        s_play.grace = 90;
    }
    if (s_press_media) {
        s_press_media(key);
    }
}

// 上一首、播放／暫停、下一首
static void build_media(lv_obj_t *pg)
{
    static const char *const icon[MEDIA_KEYS] = { LV_SYMBOL_PREV, LV_SYMBOL_PLAY, LV_SYMBOL_NEXT };
    const box_t *const b = &s_pl->media;
    const int32_t gap = 12, side = (b->w - 2 * gap) * 3 / 10, mid = b->w - 2 * gap - 2 * side;
    for (uint32_t i = 0; i < MEDIA_KEYS; i++) {
        lv_obj_t *o = s_media[i] = lv_button_create(pg);
        lv_obj_set_pos(o, b->x + (i > 0U ? side + gap : 0) + (i > 1U ? mid + gap : 0), b->y);
        lv_obj_set_size(o, i == MEDIA_PLAY_PAUSE ? mid : side, b->h);
        ui_decor(o, DECOR_RAISED, 14);
        lv_obj_set_style_opa(o, LV_OPA_40, LV_STATE_DISABLED);
        lv_obj_add_event_cb(o, on_media, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
        lv_obj_t *l = label(o, icon[i], i == MEDIA_PLAY_PAUSE ? &lv_font_montserrat_28 : &s_f20, i == MEDIA_PLAY_PAUSE ? C_ACCENT : C_TEXT);
        lv_obj_center(l);
        if (i == MEDIA_PLAY_PAUSE) {
            s_media_icon = l;
        }
        lv_obj_add_state(o, LV_STATE_DISABLED);         // 由 ui_screen_update() 啟用
    }
    show_play(s_play.shown);
}

static void build_main(lv_obj_t *pg)
{
    static const char *const names[METERS] = { "FL", "FR", "FC", "LFE", "SL", "SR", "BL", "BR", "FL", "FR", "BL", "BR", "L", "R" };
    const box_t *const cb = &s_pl->card, *const vb = &s_pl->volume, *const fb = &s_pl->foot;
    const int32_t cw = cb->w, meter_h = cb->h - 88;

    lv_obj_t *box = panel(pg, cb->x, cb->y, cw, cb->h, C_CARD, 16), *card = s_meters = panel(box, 0, 0, cw, cb->h, C_CARD, 16);
    ui_decor(box, DECOR_PANEL, 18);
    lv_obj_set_style_bg_opa(card, LV_OPA_TRANSP, 0);
    lv_obj_add_event_cb(card, on_draw_meters, LV_EVENT_DRAW_MAIN, NULL);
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
        lv_obj_t *b = panel(card, 0, 40, 28, meter_h, C_CARD, 0);
        lv_obj_remove_flag(b, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(b, on_draw_bar, LV_EVENT_DRAW_MAIN_END, (void *)(uintptr_t)i);
        s_meter_top[i] = (int16_t)meter_h;
        s_bar[i] = b;
        s_meter_db[i] = METER_MIN;
        s_meter_hot[i] = 0;
        s_bar_lbl[i] = label(card, names[i], &s_f14, i < AUDIO_CH_TFL ? C_TEXT : meter_color(i));
    }

    const ui_vis_style_t vis = {
        .card = C_CARD, .track = C_TRACK, .text = C_TEXT, .muted = C_MUTED, .accent = C_ACCENT, .out = C_OUT, .top = C_TOP, .font = &s_f14, .plot_h = meter_h,
        .titles = { [VIS_SPECTRUM] = TR(T_VIS_SPECTRUM), [VIS_WAVE] = TR(T_VIS_WAVE), [VIS_FIELD] = TR(T_VIS_FIELD), [VIS_PHASE] = TR(T_VIS_PHASE),
                    [VIS_CASSETTE] = TR(T_VIS_CASSETTE), [VIS_VINYL] = TR(T_VIS_VINYL) },
    };
    ui_vis_create(box, &vis);
    for (int32_t i = 0; i < (int32_t)VIS_COUNT; i++) {
        s_dot[i] = panel(box, cw / 2 - 3 + (i - (int32_t)VIS_COUNT / 2) * 16, cb->h - 14, 6, 6, C_TRACK, 3);
        lv_obj_remove_flag(s_dot[i], LV_OBJ_FLAG_CLICKABLE);
    }
    show_vis(s_prefs.vis);

    s_mode = ui_picker_create(pg, &s_pl->mode, TR(T_MODE), &s_pick_mode, 0, s_pl->mode_side);
    s_profile = ui_picker_create(pg, &s_pl->profile, TR(T_PROFILE), &s_pick_profile, 0, s_pl->mode_side);

    lv_obj_set_pos(label(pg, TR(T_VOLUME), &s_f14, C_MUTED), vb->x + 4, vb->y);
    s_vol_lbl = label(pg, "100%", &s_f20, C_TEXT);
    lv_obj_align(s_vol_lbl, LV_ALIGN_TOP_RIGHT, -(PAD + 4), vb->y - 6);
    ticks(pg, vb->x + 14, vb->y + 72, vb->w - 28, TICKS_ALL);
    s_vol = slider(pg, vb->x + 14, vb->y + 44, vb->w - 28, 0, 100, on_volume, NULL);

    build_media(pg);

    s_foot = label(pg, "", &s_f14_mono, C_MUTED);
    lv_obj_set_style_text_line_space(s_foot, 6, 0);
    lv_obj_set_width(s_foot, fb->w);
    lv_obj_set_style_text_align(s_foot, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_foot, fb->x, fb->y);
}

static void on_draw_tune(lv_event_t *e)         // 各列與兩欄之間的細線
{
    lv_layer_t *la = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const int32_t w = lv_area_get_width(&a), rows = ((int32_t)TUNES + s_pl->tune_cols - 1) / s_pl->tune_cols;
    const lv_color_t line = lv_color_mix(C_TEXT, C_CARD, 50);
    for (int32_t i = 1; i < rows; i++) {
        ui_decor_line(la, a.x1 + 14, a.y1 + s_pl->tune_top + i * s_pl->tune_row - 6, w - 28, false, line, LV_OPA_80);
    }
    if (s_pl->tune_cols > 1) {
        ui_decor_line(la, a.x1 + w / 2, a.y1 + 14, lv_area_get_height(&a) - 28, true, line, LV_OPA_80);
    }
}

static void build_tune(lv_obj_t *pg)
{
    static const char *room_map[HRTF_ROOM_COUNT + 1];
    for (uint32_t i = 0; i < HRTF_ROOM_COUNT; i++) {
        room_map[i] = TR(T_ROOM_0 + i);
    }
    room_map[HRTF_ROOM_COUNT] = "";
    const box_t *const tb = &s_pl->tune, *const rb = &s_pl->reset;
    const int32_t cols = s_pl->tune_cols, rows = ((int32_t)TUNES + cols - 1) / cols, cw = tb->w / cols;
    s_room_title = label(pg, TR(T_ROOM), &s_f14, C_MUTED);
    lv_obj_set_pos(s_room_title, s_pl->room.x + 4, s_pl->room.y - 22);
    s_room = segmented(pg, &s_pl->room, room_map, &s_f16, on_room);
    lv_obj_t *card = panel(pg, tb->x, tb->y, tb->w, tb->h, C_CARD, 16);
    ui_decor(card, DECOR_PANEL, 18);
    lv_obj_add_event_cb(card, on_draw_tune, LV_EVENT_DRAW_MAIN_END, NULL);
    for (size_t i = 0; i < TUNES; i++) {
        const int32_t x = (int32_t)i / rows * cw, y = s_pl->tune_top + (int32_t)i % rows * s_pl->tune_row;
        s_tune_name[i] = label(card, TR(s_tune[i].name), &s_f16, C_TEXT);
        lv_obj_set_pos(s_tune_name[i], x + 18, y);
        s_tune_lbl[i] = label(card, "", &s_f16, C_ACCENT);
        lv_obj_align(s_tune_lbl[i], LV_ALIGN_TOP_RIGHT, x + cw - tb->w - 18, y);
        s_tune_tick[i] = ticks(card, x + 30, y + 46, cw - 60, 0);         // 預設值的位置依房間而定，由 mark_defaults() 填入
        s_tune_sl[i] = slider(card, x + 30, y + 31, cw - 60, s_tune[i].min, s_tune[i].max, on_tune, (void *)&s_tune[i]);
        if (s_tune[i].fmt == F_DB) {        // dB 類以 0 為中心向兩側延伸
            lv_bar_set_mode(s_tune_sl[i], LV_BAR_MODE_SYMMETRICAL);
        }
    }
    lv_obj_t *btn = s_reset = lv_button_create(pg);
    lv_obj_set_pos(btn, rb->x, rb->y);
    lv_obj_set_size(btn, rb->w, rb->h);
    ui_decor(btn, DECOR_RAISED, 14);
    lv_obj_set_style_color_filter_opa(btn, LV_OPA_TRANSP, LV_STATE_DISABLED);      // 停用時只變暗，不要預設主題的灰色
    lv_obj_set_style_recolor_opa(btn, LV_OPA_TRANSP, LV_STATE_DISABLED);
    lv_obj_add_event_cb(btn, on_reset, LV_EVENT_CLICKED, NULL);
    lv_obj_center(label(btn, TR(T_RESET), &s_f16, C_TEXT));
}

static void on_draw_sun(lv_event_t *e)
{
    lv_layer_t *la = lv_event_get_layer(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    const int32_t size = lv_area_get_width(&a), cx = a.x1 + size / 2, cy = a.y1 + size / 2, core = size * 3 / 8;
    draw_box(la, cx - core / 2, cy - core / 2, core, core, LV_RADIUS_CIRCLE, C_ACCENT, 0);
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = C_ACCENT;
    d.width = 3;
    d.round_start = d.round_end = 1;
    for (int32_t deg = 0; deg < 360; deg += 45) {
        const int32_t s = lv_trigo_sin((int16_t)deg), c = lv_trigo_cos((int16_t)deg), r0 = size * 11 / 32, r1 = size * 15 / 32;
        d.p1 = (lv_point_precise_t){ cx + r0 * s / 32768, cy - r0 * c / 32768 };
        d.p2 = (lv_point_precise_t){ cx + r1 * s / 32768, cy - r1 * c / 32768 };
        lv_draw_line(la, &d);
    }
}

static void build_brightness(lv_obj_t *pg)      // 圖示與標題的位置同 ui_picker 的按鈕
{
    const box_t *const b = &s_pl->bright;
    const int32_t x = 88, w = b->w - x - 30;
    lv_obj_t *o = panel(pg, b->x, b->y, b->w, b->h, C_CARD, 16);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    ui_decor(o, DECOR_PANEL, 16);
    lv_obj_t *dial = panel(o, 14, (b->h - 52) / 2, 52, 52, C_CARD, LV_RADIUS_CIRCLE);
    lv_obj_remove_flag(dial, LV_OBJ_FLAG_CLICKABLE);
    ui_decor(dial, DECOR_DIAL, LV_RADIUS_CIRCLE);
    lv_obj_t *sun = panel(o, 24, (b->h - 32) / 2, 32, 32, C_CARD, 0);
    lv_obj_set_style_bg_opa(sun, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(sun, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(sun, on_draw_sun, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_set_pos(label(o, TR(T_BRIGHTNESS), &s_f14, C_MUTED), 78, 14);
    s_bright_lbl = label(o, "", &s_f20, C_TEXT);
    lv_obj_align(s_bright_lbl, LV_ALIGN_TOP_RIGHT, -16, 10);
    ticks(o, x, 69, w, 1000U * (UI_BRIGHT_DEFAULT - UI_BRIGHT_MIN) / (100U - UI_BRIGHT_MIN));
    lv_slider_set_value(slider(o, x, 50, w, UI_BRIGHT_MIN, 100, on_brightness, NULL), s_prefs.bright, LV_ANIM_OFF);
    show_brightness();
}

static void build_settings(lv_obj_t *pg)
{
    const box_t *const p = &s_pl->pref;
    const int16_t dx = s_pl->pref_dx, dy = s_pl->pref_dy;
    const box_t color = { p->x + dx, p->y + dy, p->w, p->h }, rotation = { p->x + 2 * dx, p->y + 2 * dy, p->w, p->h };
    ui_picker_create(pg, p, TR(T_LANGUAGE), &s_pick_language, s_prefs.lang, PICK_BELOW);
    ui_picker_create(pg, &color, TR(T_COLOR), &s_pick_theme, s_prefs.theme, PICK_BELOW);
    ui_picker_create(pg, &rotation, TR(T_ROTATION), &s_pick_rotation, s_prefs.rot, PICK_BELOW);
    build_brightness(pg);
    s_rate = ui_picker_create(pg, &s_pl->rate, TR(T_OUT_RATE), &s_pick_rate, s_prefs.out_rate, PICK_ABOVE);
    s_boost = ui_picker_create(pg, &s_pl->boost, TR(T_BOOST), &s_pick_boost, s_prefs.boost, PICK_ABOVE);
    s_sync = ui_picker_create(pg, &s_pl->sync, TR(T_SYNC), &s_pick_sync, s_prefs.sync, PICK_ABOVE);
}

static void build(void)
{
    static const char *nav_map[PAGES + 1];
    lv_obj_t *scr = s_scr;
    lv_display_t *disp = lv_obj_get_display(scr);
    s_pl = &s_layouts[lv_display_get_horizontal_resolution(disp) > lv_display_get_vertical_resolution(disp)];
    s_th = &s_themes[s_prefs.theme];
    nav_map[PAGE_MAIN]     = TR(T_MAIN);
    nav_map[PAGE_TUNE]     = TR(T_TUNE);
    nav_map[PAGE_SETTINGS] = LV_SYMBOL_SETTINGS;
    nav_map[PAGES]         = "";
    ui_picker_close();
    ui_decor_set_theme(&(ui_decor_theme_t){ .card = C_CARD, .track = C_TRACK, .text = C_TEXT, .accent = C_ACCENT });
    const ui_picker_style_t pick = {
        .text = C_TEXT, .muted = C_MUTED, .accent = C_ACCENT, .on_accent = C_ON_ACCENT, .font14 = &s_f14, .font20 = &s_f20,
    };
    ui_picker_set_style(&pick);
    lv_obj_set_style_bg_color(scr, C_BG, 0);
    lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
    lv_obj_remove_flag(scr, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_set_pos(label(scr, "HRTF DAC", &lv_font_montserrat_28, C_TEXT), PAD + 4, s_pl->title_y);
    s_status = label(scr, "", &s_f16, C_TEXT);
    s_led = panel(scr, 0, 0, 12, 12, C_FAULT, LV_RADIUS_CIRCLE);

    for (int i = 0; i < PAGES; i++) {
        s_page[i] = panel(scr, s_pl->page.x, s_pl->page.y, s_pl->page.w, s_pl->page.h, C_BG, 0);
    }
    build_main(s_page[PAGE_MAIN]);
    build_tune(s_page[PAGE_TUNE]);
    build_settings(s_page[PAGE_SETTINGS]);
    s_nav = segmented(scr, &s_pl->nav, nav_map, &s_f20, on_nav);
    lv_buttonmatrix_set_button_width(s_nav, PAGE_MAIN, 5);
    lv_buttonmatrix_set_button_width(s_nav, PAGE_TUNE, 5);
    lv_buttonmatrix_set_button_width(s_nav, PAGE_SETTINGS, 2);
    ui_wifi_card_restyle();
    s_shown.head_cm = -1.0f;        // 強制第一次同步
    s_tick = 0;
}

void ui_screen_create(lv_obj_t *scr, const ui_prefs_t *prefs)
{
    s_f14 = lv_font_montserrat_14;
    s_f16 = lv_font_montserrat_16;
    s_f20 = lv_font_montserrat_20;
    s_f14.fallback = &ui_font_extra_14;
    make_mono(&s_f14_mono, &s_f14);
    s_f16.fallback = &ui_font_extra_16;
    s_f20.fallback = &ui_font_extra_20;
    s_prefs = *prefs;
    if (s_prefs.lang >= LANG_COUNT) s_prefs.lang = LANG_EN;
    if (s_prefs.theme >= THEMES)    s_prefs.theme = 0;
    if (s_prefs.vis >= VIS_COUNT)   s_prefs.vis = VIS_METERS;
    if (s_prefs.rot >= UI_ROTATIONS) s_prefs.rot = 0;
    if (s_prefs.out_rate >= RATES)   s_prefs.out_rate = 0;
    if (s_prefs.boost >= UI_BOOSTS)  s_prefs.boost = 0;
    if (s_prefs.sync >= UI_SYNCS)    s_prefs.sync = 0;
    s_prefs.bright = (uint8_t)LV_CLAMP(UI_BRIGHT_MIN, s_prefs.bright, 100U);
    s_scr = scr;
    build();
    ui_screen_show_page(s_cur_page);
}

// =============================================================================
// 更新
// =============================================================================
static void mark_defaults(const hrtf_params_t *p)       // 各滑桿在目前房間的預設值
{
    hrtf_params_t d = *p;
    room_tuning_reset(&d);
    for (size_t i = 0; i < TUNES; i++) {
        const tune_t *t = &s_tune[i];
        const uint32_t at = (uint32_t)lroundf(1000.0f * (*field(&d, t) / t->scale - (float)t->min) / (float)(t->max - t->min));
        lv_obj_set_user_data(s_tune_tick[i], (void *)(uintptr_t)at);
        lv_obj_invalidate(s_tune_tick[i]);
    }
}

static void set_enabled(lv_obj_t *o, bool on)        // 停用的物件不會收到觸控事件
{
    lv_obj_set_state(o, LV_STATE_DISABLED, !on);
    lv_obj_set_style_opa(o, on ? LV_OPA_COVER : LV_OPA_40, 0);
}

// 直通不做任何處理；立體聲模式沒有 HRTF 與房間，只有寬度、低音與高音有作用
static void enable_tuning(const hrtf_params_t *p)
{
    const bool stereo = p->layout == HRTF_LAYOUT_STEREO;
    set_enabled(s_room, !p->bypass && !stereo);
    lv_obj_set_style_opa(s_room_title, !p->bypass && !stereo ? LV_OPA_COVER : LV_OPA_40, 0);
    set_enabled(s_reset, !p->bypass);
    for (size_t i = 0; i < TUNES; i++) {
        const bool used = !p->bypass && (!stereo || s_tune[i].stereo);
        lv_obj_set_style_opa(s_tune_name[i], used ? LV_OPA_COVER : LV_OPA_40, 0);
        lv_obj_set_style_opa(s_tune_lbl[i], used ? LV_OPA_COVER : LV_OPA_40, 0);
        set_enabled(s_tune_sl[i], used && !(s_tune[i].fmt == F_ROOM && p->room == HRTF_ROOM_OFF));      // 沒有房間時調整殘響沒有作用
    }
}

static void sync_params(void)
{
    hrtf_params_t p;
    char t[32];
    hrtf_engine_get_params(&p);
    const bool first = s_shown.head_cm < 0.0f;
    s_syncing = true;
    if (first || p.bypass != s_shown.bypass || p.layout != s_shown.layout) {
        ui_picker_select(s_mode, p.bypass ? (uint32_t)MODE_BYPASS : p.layout == HRTF_LAYOUT_AIRPLAY ? (uint32_t)MODE_AIRPLAY :
                                 p.layout == HRTF_LAYOUT_STEREO ? (uint32_t)MODE_STEREO : p.layout);
        ui_picker_enable(s_profile, !p.bypass && p.layout != HRTF_LAYOUT_STEREO);       // 直通與立體聲不使用演算法
        ui_picker_enable(s_rate, !p.bypass);                                            // 直通一律照來源的取樣率輸出，也不加數位增益
        ui_picker_enable(s_boost, !p.bypass);
    }
    if (first || p.bypass != s_shown.bypass) {              // BYPASS 時輸入電平停止，標籤變暗
        lv_obj_set_style_text_opa(s_in_title, p.bypass ? LV_OPA_40 : LV_OPA_COVER, 0);
        lv_obj_set_style_text_opa(s_top_title, p.bypass ? LV_OPA_40 : LV_OPA_COVER, 0);
        for (int i = 0; i < (int)AUDIO_IN_CHANNELS; i++) {
            lv_obj_set_style_text_opa(s_bar_lbl[i], p.bypass ? LV_OPA_40 : LV_OPA_COVER, 0);
        }
    }
    if (first || p.layout != s_shown.layout)   layout_meters(p.layout);
    if (first || p.profile != s_shown.profile) ui_picker_select(s_profile, p.profile);
    const bool room = first || p.room != s_shown.room;
    if (room) {
        lv_buttonmatrix_set_button_ctrl(s_room, p.room, LV_BUTTONMATRIX_CTRL_CHECKED);
    }
    if (room || p.layout != s_shown.layout) mark_defaults(&p);
    if (room || p.layout != s_shown.layout || p.bypass != s_shown.bypass) enable_tuning(&p);
    for (size_t i = 0; i < TUNES; i++) {
        const float v = *field(&p, &s_tune[i]);
        if (!first && v == *field(&s_shown, &s_tune[i]) && !(s_tune[i].fmt == F_ROOM && (room || p.profile != s_shown.profile))) {
            continue;
        }
        lv_slider_set_value(s_tune_sl[i], (int32_t)lroundf(v / s_tune[i].scale), LV_ANIM_OFF);
        const int x10 = (int)lroundf(fabsf(v) * 10.0f);
        switch (s_tune[i].fmt) {
            case F_PCT: lv_snprintf(t, sizeof(t), "%d%%", (int)lroundf(v * 100.0f)); break;
            case F_ROOM: {
                const int pct = (int)lroundf(v * 100.0f), rt = (int)lroundf(hrtf_room_rt60(p.profile, p.room) * 100.0f);
                const bool on = p.room != HRTF_ROOM_OFF;
                if (!on)                lv_snprintf(t, sizeof(t), "%s", TR(T_ROOM_0));
                else if (rt && pct)     lv_snprintf(t, sizeof(t), "%d.%02d s / %d%%", rt / 100, rt % 100, pct);
                else                    lv_snprintf(t, sizeof(t), "%d%%", pct);
                break;
            }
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

void ui_screen_set_media_handler(void (*press)(media_key_t key)) { s_press_media = press; }
void ui_screen_set_volume_handler(void (*set)(float db)) { s_set_volume = set; }
void ui_screen_set_prefs_handler(void (*changed)(const ui_prefs_t *prefs)) { s_prefs_changed = changed; }

// 來源的聲道數。電腦一律送出整個格式 (例如 7.1 固定 8 聲道)，因此播放時計算實際有聲音的聲道；
// 還沒有聲音時為格式的聲道數。重低音與環繞常有安靜的段落，保留 30 秒；全部安靜 1 秒後再有聲音，視為換了內容而重新計算
static uint32_t source_channels(const ui_model_t *m, uint32_t total)
{
    enum { HOLD = 900, GAP = 30 };              // x 33 ms
    static uint16_t hold[AUDIO_IN_CHANNELS], quiet;
    static uint8_t  seen, last_total;
    if (!m->playing || total != last_total) {
        memset(hold, 0, sizeof(hold));
        seen = 0;
        last_total = (uint8_t)total;
    }
    bool sound = false;
    for (uint32_t c = 0; c < total; c++) {
        sound |= m->in_peak[c] > 1.0e-4f;       // -80 dBFS
    }
    if (!m->playing || !sound) {
        quiet = (uint16_t)LV_MIN(quiet + 1, GAP);
        return seen ? seen : total;
    }
    if (quiet == GAP) {
        memset(hold, 0, sizeof(hold));
    }
    quiet = 0;
    seen = 0;
    for (uint32_t c = 0; c < total; c++) {
        hold[c] = m->in_peak[c] > 1.0e-4f ? HOLD : (uint16_t)(hold[c] - (hold[c] != 0U));
        seen += hold[c] != 0U;
    }
    return seen;
}

static void khz(char out[12], uint32_t hz)         // 44100 -> 44.1、48000 -> 48
{
    if (hz % 1000U) lv_snprintf(out, 12, "%u.%u", (unsigned)(hz / 1000U), (unsigned)(hz / 100U % 10U));
    else            lv_snprintf(out, 12, "%u", (unsigned)(hz / 1000U));
}

void ui_screen_update(const ui_model_t *m)
{
    char t[128];
    if (m->rate_setting != s_prefs.out_rate && m->rate_setting < RATES) {
        s_prefs.out_rate = m->rate_setting;
        ui_picker_select(s_rate, s_prefs.out_rate);
    }
    if (m->boost_setting != s_prefs.boost && m->boost_setting < UI_BOOSTS) {
        s_prefs.boost = m->boost_setting;
        ui_picker_select(s_boost, s_prefs.boost);
    }
    if (m->sync_setting != s_prefs.sync && m->sync_setting < UI_SYNCS) {
        s_prefs.sync = m->sync_setting;
        ui_picker_select(s_sync, s_prefs.sync);
    }
    sync_params();
    sync_volume(m->host_mute ? -60.0f : m->volume_db);

    for (int i = 0; i < (int)METERS; i++) {
        const float pk = (i < (int)AUDIO_IN_CHANNELS) ? (s_shown.bypass ? 0.0f : m->in_peak[i]) : m->out_peak[i - (int)AUDIO_IN_CHANNELS];
        const float db = (pk > 1.0e-3f) ? 20.0f * log10f(pk) : (float)METER_MIN;
        const float fall = s_meter_db[i] - 1.2f;            // 約 36 dB/s 回落
        s_meter_db[i] = fmaxf(fmaxf(db, fall), (float)METER_MIN);
        set_meter(i, fminf(s_meter_db[i], 0.0f), s_meter_db[i] > -1.0f ? 2U : (s_meter_db[i] > -6.0f ? 1U : 0U));
    }

    if (lv_obj_has_state(s_media[0], LV_STATE_DISABLED) == m->can_control) {
        for (uint32_t i = 0; i < MEDIA_KEYS; i++) {
            lv_obj_set_state(s_media[i], LV_STATE_DISABLED, !m->can_control);
        }
    }

    update_play(m);

    if (s_cur_page == PAGE_MAIN) {
        const ui_vis_data_t v = {
            .rate = m->scope_rate, .layout = s_shown.layout, .bypass = s_shown.bypass,
            .playing = m->can_control ? s_play.shown : s_play.sound > 0U,       // 沒有可控制的來源時只能依聲音判斷
            .in_db = s_meter_db, .out_db = s_meter_db + AUDIO_IN_CHANNELS, .floor_db = METER_MIN,
        };
        ui_vis_update(&v);
    }

    const ui_wifi_style_t card = {
        .bg = C_CARD, .text = C_TEXT, .muted = C_MUTED, .accent = C_ACCENT, .hot = C_HOT, .font16 = &s_f16, .font20 = &s_f20, .lang = s_prefs.lang,
    };
    ui_wifi_card_update(m->airplay ? &m->wifi : NULL, &card);

    // 綠燈時右邊是取樣率與聲道數，紅燈時是還不能播放的原因
    const uint32_t ch = source_channels(m, hrtf_layout_channels(s_shown.layout));
    bool ready = false;
    if (!m->airplay && m->switching) {
        lv_snprintf(t, sizeof(t), TR(T_SWITCHING), layout_name(s_shown.layout));
    } else if (m->airplay ? m->wifi.state != WIFI_ST_CONNECTED : !m->usb_mounted) {
        lv_snprintf(t, sizeof(t), "%s", TR(m->airplay ? T_NO_WIFI : T_NO_USB));
    } else if (!m->airplay && !m->usb_high_speed) {
        lv_snprintf(t, sizeof(t), "%s", TR(T_NEED_HS));
    } else if (m->host_mute) {
        lv_snprintf(t, sizeof(t), "%s", TR(m->airplay ? T_MUTE : T_MUTED_PC));
    } else {
        char in[12], out[12];
        khz(in, m->rate);
        khz(out, m->out_rate);
        if (m->rate == m->out_rate) lv_snprintf(t, sizeof(t), "%s kHz / %u ch", in, (unsigned)ch);
        else                        lv_snprintf(t, sizeof(t), "%s → %s kHz / %u ch", in, out, (unsigned)ch);
        ready = true;
    }
    if (lv_strcmp(lv_label_get_text(s_status), t) != 0) {
        const lv_color_t col = ready ? C_READY : C_FAULT;
        lv_label_set_text(s_status, t);
        lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -(PAD + 4), s_pl->title_y + 8);
        lv_obj_align_to(s_led, s_status, LV_ALIGN_OUT_LEFT_MID, -10, 0);
        lv_obj_set_style_bg_color(s_led, col, 0);
        ui_decor_shadow(s_led, col, 12, 0, LV_OPA_60, 0);
    }

    static float lim, load;
    lim = fminf(lim, m->limiter_db);
    load = fmaxf(load, m->load_pct);
    if (s_tick++ % 15U == 0U) {                               // 文字每 0.5 秒更新，避免閃動
        const int lx = LV_CLAMP(0, (int)lroundf(-lim * 10.0f), 99);
        const int ppm = LV_CLAMP(-999, (int)lroundf(m->drift_ppm), 999);
        // 各項的字數固定，超出時停在最大值；配合等寬數字，文字不會左右移動
        int n = lv_snprintf(t, sizeof(t), "DSP %02d%%   ", (int)lroundf(load));
        if (m->taps) n += lv_snprintf(t + n, sizeof(t) - (size_t)n, "%u taps   ", (unsigned)m->taps);
        else         n += lv_snprintf(t + n, sizeof(t) - (size_t)n, "%s   ", s_shown.layout == HRTF_LAYOUT_STEREO ? TR(T_STEREO) : TR(T_BYPASS));
        n += lv_snprintf(t + n, sizeof(t) - (size_t)n, TR(T_LIMITER), lx / 10, lx % 10);
        n += lv_snprintf(t + n, sizeof(t) - (size_t)n, "\n");
        n += lv_snprintf(t + n, sizeof(t) - (size_t)n, TR(T_DRIFT), ppm);
        n += lv_snprintf(t + n, sizeof(t) - (size_t)n, "   ");
        lv_snprintf(t + n, sizeof(t) - (size_t)n, TR(T_DROPOUTS), (unsigned)LV_MIN(m->underruns, 99U));
        set_text(s_foot, t);
        lim = 0.0f;
        load = 0.0f;
    }
}
