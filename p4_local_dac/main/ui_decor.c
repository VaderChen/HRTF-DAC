#include "ui_decor.h"

static ui_decor_theme_t s_th;
static bool s_light;

lv_color_t ui_decor_snap(lv_color_t c)
{
    return lv_color_make((uint8_t)(((c.red * 31U + 127U) / 255U) * 255U / 31U), (uint8_t)(((c.green * 63U + 127U) / 255U) * 255U / 63U),
                         (uint8_t)(((c.blue * 31U + 127U) / 255U) * 255U / 31U));
}

lv_color_t ui_decor_shade(lv_color_t c, int32_t amount)
{
    return amount >= 0 ? lv_color_mix(lv_color_white(), c, (uint8_t)amount) : lv_color_mix(lv_color_black(), c, (uint8_t)-amount);
}

// 漸層的兩端：各色版都對齊 8 並加減相同的量。面板是 RGB565，這樣各色版在同一列換階，不會交替偏綠、偏紫
static lv_color_t step(lv_color_t c, int32_t delta)
{
    return lv_color_make((uint8_t)LV_CLAMP(0, (c.red & 0xF8) + delta, 255), (uint8_t)LV_CLAMP(0, (c.green & 0xF8) + delta, 255),
                         (uint8_t)LV_CLAMP(0, (c.blue & 0xF8) + delta, 255));
}

void ui_decor_set_theme(const ui_decor_theme_t *t)
{
    s_th = *t;
    s_light = lv_color_luminance(t->card) > 128;
}

lv_color_t ui_decor_base(ui_decor_t kind)
{
    switch (kind) {
        case DECOR_RAISED: case DECOR_TILE: return s_light ? ui_decor_snap(lv_color_mix(s_th.track, lv_color_white(), 90)) : s_th.track;
        case DECOR_ACTIVE:                  return s_th.accent;
        case DECOR_WELL: case DECOR_DIAL:   return s_light ? s_th.track : ui_decor_snap(ui_decor_shade(s_th.card, -110));
        case DECOR_BUBBLE:                  return s_light ? s_th.card : ui_decor_snap(lv_color_mix(s_th.track, s_th.card, 90));
        default:                            return s_th.card;
    }
}

lv_color_t ui_decor_rim(ui_decor_t kind)
{
    const lv_color_t base = ui_decor_base(kind);
    switch (kind) {
        case DECOR_ACTIVE: return ui_decor_shade(base, 90);
        case DECOR_WELL: case DECOR_DIAL: return s_light ? ui_decor_shade(base, -40) : lv_color_mix(s_th.text, base, 34);
        case DECOR_BUBBLE: return lv_color_mix(s_th.text, base, 78);
        default: return lv_color_mix(s_th.text, base, s_light ? 40 : 46);
    }
}

void ui_decor_shadow(lv_obj_t *o, lv_color_t color, int32_t blur, int32_t down, lv_opa_t opa, lv_style_selector_t sel)
{
    lv_obj_set_style_shadow_color(o, color, sel);
    lv_obj_set_style_shadow_width(o, blur, sel);
    lv_obj_set_style_shadow_offset_y(o, down, sel);
    lv_obj_set_style_shadow_opa(o, opa, sel);
}

// 漸層最多兩個色標，因此分成兩段
void ui_decor_line(lv_layer_t *la, int32_t x, int32_t y, int32_t len, bool vertical, lv_color_t color, lv_opa_t opa)
{
    const int32_t half = len / 2;
    for (int i = 0; i < 2; i++) {
        const int32_t at = i * half;
        const lv_area_t a = { vertical ? x : x + at, vertical ? y + at : y, vertical ? x : x + at + half - 1, vertical ? y + at + half - 1 : y };
        const lv_area_t *const c = &la->_clip_area;
        if (half < 1 || a.x1 > c->x2 || a.x2 < c->x1 || a.y1 > c->y2 || a.y2 < c->y1) {
            continue;
        }
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = color;
        d.bg_opa = LV_OPA_COVER;
        d.bg_grad.dir = vertical ? LV_GRAD_DIR_VER : LV_GRAD_DIR_HOR;
        d.bg_grad.stops_count = 2;
        d.bg_grad.stops[0] = (lv_grad_stop_t){ .color = color, .opa = i ? opa : LV_OPA_TRANSP, .frac = 0 };
        d.bg_grad.stops[1] = (lv_grad_stop_t){ .color = color, .opa = i ? LV_OPA_TRANSP : opa, .frac = 255 };
        lv_draw_rect(la, &d, &a);
    }
}

static void frame(lv_layer_t *la, const lv_area_t *a, int32_t inset, int32_t radius, lv_color_t color)
{
    lv_area_t in = *a;
    lv_area_increase(&in, -inset, -inset);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = color;
    d.border_width = 1;
    d.radius = radius == LV_RADIUS_CIRCLE ? radius : LV_MAX(radius - inset, 0);
    lv_draw_rect(la, &d, &in);
}

static void on_draw(lv_event_t *e)
{
    const ui_decor_t kind = (ui_decor_t)(uintptr_t)lv_event_get_user_data(e);
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_layer_t *la = lv_event_get_layer(e);
    const int32_t r = lv_obj_get_style_radius(o, 0);
    const lv_area_t *const c = &la->_clip_area;
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    if (r <= 20 && c->x1 >= a.x1 + 12 && c->x2 <= a.x2 - 12 && c->y1 >= a.y1 + 12 && c->y2 <= a.y2 - 12) {      // 只重畫內部 (例如電平) 時不必畫邊緣
        return;
    }
    const lv_color_t base = ui_decor_base(kind);
    const int32_t w = lv_area_get_width(&a), m = LV_MIN(r, w / 6);
    const bool off = lv_obj_has_state(o, LV_STATE_DISABLED) && (kind == DECOR_TILE || kind == DECOR_DIAL);      // 停用的選擇按鈕：沒有主色與反光
    frame(la, &a, 0, r, ui_decor_rim(kind));
    if (kind == DECOR_WELL || kind == DECOR_DIAL) {     // 內凹：上緣在陰影裡，下緣受光
        frame(la, &a, 1, r, ui_decor_shade(base, s_light ? -22 : -70));
        if (kind == DECOR_WELL) {
            ui_decor_line(la, a.x1 + w / 6, a.y2, w * 2 / 3, false, lv_color_white(), s_light ? LV_OPA_80 : LV_OPA_30);
            return;
        }
        lv_draw_arc_dsc_t d;
        lv_draw_arc_dsc_init(&d);
        d.width = 2;
        d.center = (lv_point_t){ (a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2 };
        d.radius = (uint16_t)(w / 2);
        d.color = off ? ui_decor_rim(kind) : s_th.accent;
        d.start_angle = 180;
        d.end_angle = 270;
        lv_draw_arc(la, &d);
        d.width = 1;
        d.color = lv_color_white();
        d.opa = s_light ? LV_OPA_80 : LV_OPA_30;
        d.start_angle = 20;
        d.end_angle = 110;
        lv_draw_arc(la, &d);
        return;
    }
    if (kind == DECOR_PANEL || kind == DECOR_BUBBLE) {
        frame(la, &a, 4, r, lv_color_mix(s_th.text, base, 18));
    }
    if (off) {
        return;
    }
    ui_decor_line(la, a.x1 + m, a.y1, w - 2 * m, false, lv_color_white(), s_light ? LV_OPA_COVER : kind == DECOR_ACTIVE ? LV_OPA_80 : LV_OPA_50);
    if (kind == DECOR_TILE) {
        ui_decor_line(la, a.x1 + w / 8, a.y2 - 1, w * 3 / 4, false, s_th.accent, LV_OPA_80);
        ui_decor_line(la, a.x1 + w / 8, a.y2, w * 3 / 4, false, s_th.accent, LV_OPA_COVER);
    }
}

void ui_decor(lv_obj_t *o, ui_decor_t kind, int32_t radius)
{
    const lv_color_t base = ui_decor_base(kind);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(o, base, 0);
    const lv_opa_t dark = s_light ? LV_OPA_20 : LV_OPA_60;
    switch (kind) {
        case DECOR_RAISED: case DECOR_TILE: case DECOR_ACTIVE: {
            const bool on = kind == DECOR_ACTIVE;
            lv_obj_set_style_bg_color(o, step(base, on || s_light ? 16 : 8), 0);
            lv_obj_set_style_bg_grad_color(o, step(base, s_light && !on ? 0 : -16), 0);
            lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_VER, 0);
            const lv_color_t pressed = on ? ui_decor_shade(base, -50) : lv_color_mix(s_th.accent, base, 90);
            lv_obj_set_style_bg_color(o, pressed, LV_STATE_PRESSED);
            lv_obj_set_style_bg_grad_color(o, pressed, LV_STATE_PRESSED);
            if (on) ui_decor_shadow(o, base, 14, 0, LV_OPA_50, 0);
            else    ui_decor_shadow(o, lv_color_black(), kind == DECOR_TILE ? 18 : 10, kind == DECOR_TILE ? 6 : 3, dark, 0);
            break;
        }
        case DECOR_PANEL:  ui_decor_shadow(o, lv_color_black(), 20, 6, dark, 0); break;
        case DECOR_BUBBLE: ui_decor_shadow(o, lv_color_black(), 40, 12, s_light ? LV_OPA_50 : LV_OPA_80, 0); break;
        default: break;
    }
    lv_obj_add_event_cb(o, on_draw, LV_EVENT_DRAW_MAIN_END, (void *)(uintptr_t)kind);
}
