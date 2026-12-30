#include "ui_picker.h"
#include "ui_decor.h"

#define EDGE        16          // 泡泡與畫面邊緣的距離
#define TAIL        14          // 尖角的高度，寬度為兩倍；底邊與泡泡重疊 1 px
#define BUBBLE_W    448
#define BUBBLE_PAD  12
#define GAP         8
#define ROW_H       54
#define ROW_TOP_H   104         // 圖示在上的項目
#define HEAD_H      28          // 泡泡的標題列
#define RADIUS      20
#define DOT         5
#define DOT_PITCH   11
#define SETTLE_MS   500         // 滑動停下這麼久才生效：經過的選項不必逐一切換

typedef struct {
    const ui_picker_t *p;
    lv_obj_t *icon, *value, *dots;
    const char *title;
    lv_timer_t *settle;             // 滑動後等待生效
    uint8_t   selected, side;
} button_t;

static ui_picker_style_t s_st;
static lv_obj_t *s_overlay, *s_owner;       // 目前開啟的泡泡與所屬按鈕

static lv_obj_t *box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static lv_obj_t *text(lv_obj_t *parent, const char *t, const lv_font_t *font, lv_color_t color, int32_t x, int32_t y, int32_t w)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_size(l, w, lv_font_get_line_height(font));
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_label_set_text(l, t);
    return l;
}

// 圖示物件：編號存在 user_data，顏色取自文字顏色
static void on_draw_icon(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    const ui_picker_t *p = lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    p->icon(lv_event_get_layer(e), &a, (uint32_t)(uintptr_t)lv_obj_get_user_data(o), lv_obj_get_style_text_color(o, 0));
}

static lv_obj_t *icon(lv_obj_t *parent, const ui_picker_t *p, uint32_t i, lv_color_t color, int32_t x, int32_t y, int32_t size)
{
    lv_obj_t *o = box(parent, x, y, size, size);
    lv_obj_set_user_data(o, (void *)(uintptr_t)i);
    lv_obj_set_style_text_color(o, color, 0);
    lv_obj_add_event_cb(o, on_draw_icon, LV_EVENT_DRAW_MAIN, (void *)p);
    return o;
}

ui_touch_t ui_touch(lv_event_t *e)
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
        if (!done && LV_ABS(p.x - from.x) >= 40 && dx > dy) {
            done = true;
            return p.x < from.x ? TOUCH_NEXT : TOUCH_PREV;
        }
    } else if (code == LV_EVENT_RELEASED && !done && dx < 16 && dy < 16) {
        return TOUCH_TAP;
    }
    return TOUCH_NONE;
}

static void animate(lv_obj_t *o, lv_anim_exec_xcb_t cb, int32_t from)
{
    lv_anim_t an;
    lv_anim_init(&an);
    lv_anim_set_var(&an, o);
    lv_anim_set_exec_cb(&an, cb);
    lv_anim_set_values(&an, from, 0);
    lv_anim_set_duration(&an, 160);
    lv_anim_set_path_cb(&an, lv_anim_path_ease_out);
    lv_anim_start(&an);
}

// =============================================================================
// 泡泡
// =============================================================================
static void on_overlay(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) != s_overlay) {
        return;
    }
    if (lv_event_get_code(e) == LV_EVENT_DELETE) {      // 旋轉時整個顯示器會重建，泡泡一併刪除
        s_overlay = s_owner = NULL;
    } else {
        ui_picker_close();
    }
}

static void on_item(lv_event_t *e)
{
    lv_obj_t *const owner = s_owner;
    const uint32_t i = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    button_t *const u = lv_obj_get_user_data(owner);
    const ui_picker_t *const p = u->p;
    lv_timer_pause(u->settle);
    ui_picker_select(owner, i);
    ui_picker_close();
    p->picked(i);
}

static void on_draw_tail(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    const uint32_t side = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    const int32_t mx = (a.x1 + a.x2) / 2, my = (a.y1 + a.y2) / 2;
    lv_draw_triangle_dsc_t d;
    lv_draw_triangle_dsc_init(&d);
    d.color = ui_decor_base(DECOR_BUBBLE);
    d.opa = LV_OPA_COVER;
    const lv_point_precise_t up[3] = { { mx, a.y1 }, { a.x1, a.y2 }, { a.x2, a.y2 } }, down[3] = { { a.x1, a.y1 }, { a.x2, a.y1 }, { mx, a.y2 } },
                             right[3] = { { a.x1, a.y1 }, { a.x2, my }, { a.x1, a.y2 } };
    lv_memcpy(d.p, side == PICK_BELOW ? up : side == PICK_ABOVE ? down : right, sizeof(d.p));
    lv_draw_triangle(lv_event_get_layer(e), &d);

    // 兩條斜邊接續泡泡的外框；第一、二點或第二、三點之間
    const int tip = side == PICK_BELOW ? 0 : side == PICK_ABOVE ? 2 : 1;
    lv_draw_line_dsc_t l;
    lv_draw_line_dsc_init(&l);
    l.color = ui_decor_rim(DECOR_BUBBLE);
    l.width = 1;
    for (int i = 1; i <= 2; i++) {
        l.p1 = d.p[tip];
        l.p2 = d.p[(tip + i) % 3];
        lv_draw_line(lv_event_get_layer(e), &l);
    }
}

// 標題右側的細線
static void on_draw_head(lv_event_t *e)
{
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target_obj(e), &a);
    ui_decor_line(lv_event_get_layer(e), a.x1, a.y1, lv_area_get_width(&a), false, s_st.accent, LV_OPA_80);
}

// 右側的圓圈：選取中的那一項為實心
static void on_draw_radio(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = lv_obj_get_style_text_color(o, 0);
    d.border_width = 2;
    lv_draw_rect(lv_event_get_layer(e), &d, &a);
    if (lv_event_get_user_data(e)) {
        d.bg_opa = LV_OPA_COVER;
        d.bg_color = d.border_color;
        lv_area_increase(&a, -4, -4);
        lv_draw_rect(lv_event_get_layer(e), &d, &a);
    }
}

static void slide(void *o, int32_t v)
{
    const uint32_t side = (uint32_t)(uintptr_t)lv_obj_get_user_data(o);
    if (side == PICK_LEFT) lv_obj_set_style_translate_x(o, v, 0);
    else                   lv_obj_set_style_translate_y(o, side == PICK_ABOVE ? v : -v, 0);
}

static void add_item(lv_obj_t *bubble, const ui_picker_t *p, uint32_t i, bool on, int32_t x, int32_t y, int32_t w, int32_t h)
{
    const lv_color_t color = on ? s_st.on_accent : s_st.text;
    const int32_t line = lv_font_get_line_height(s_st.font20), ty = (h - line) / 2;
    lv_obj_t *o = box(bubble, x, y, w, h);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    ui_decor(o, on ? DECOR_ACTIVE : DECOR_RAISED, 14);
    lv_obj_add_event_cb(o, on_item, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    if (p->item == PICK_ICON_TOP) {
        lv_obj_t *well = box(o, 7, 7, w - 14, h - line - 18);       // 圖示放在較暗的凹槽裡
        lv_obj_set_style_radius(well, 9, 0);
        lv_obj_set_style_bg_color(well, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(well, on ? LV_OPA_10 : lv_color_luminance(s_st.text) > 128 ? LV_OPA_30 : LV_OPA_10, 0);
        icon(o, p, i, color, (w - 48) / 2, 7 + (h - line - 18 - 48) / 2, 48);
        lv_obj_set_style_text_align(text(o, p->name(i), s_st.font20, color, 4, h - line - 6, w - 8), LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    if (p->item == PICK_CENTER) {
        lv_obj_set_style_text_align(text(o, p->name(i), s_st.font20, color, 4, ty, w - 8), LV_TEXT_ALIGN_CENTER, 0);
        return;
    }
    const int32_t x0 = p->item == PICK_ICON_LEFT ? 54 : 16;
    if (p->item == PICK_ICON_LEFT) {
        icon(o, p, i, color, 13, (h - 30) / 2, 30);
    }
    text(o, p->name(i), s_st.font20, color, x0, ty, w - x0 - 34);
    lv_obj_t *radio = box(o, w - 28, (h - 14) / 2, 14, 14);
    lv_obj_set_style_text_color(radio, on ? color : lv_color_mix(s_st.muted, ui_decor_base(DECOR_RAISED), LV_OPA_60), 0);
    lv_obj_add_event_cb(radio, on_draw_radio, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)on);
}

static void open_bubble(lv_obj_t *button)
{
    const button_t *const b = lv_obj_get_user_data(button);
    const ui_picker_t *const p = b->p;
    lv_display_t *const disp = lv_obj_get_display(button);
    const int32_t sw = lv_display_get_horizontal_resolution(disp), sh = lv_display_get_vertical_resolution(disp);
    const int32_t rows = (p->count + p->cols - 1) / p->cols, row_h = p->item == PICK_ICON_TOP ? ROW_TOP_H : ROW_H;
    const int32_t h = rows * (row_h + GAP) - GAP + 2 * BUBBLE_PAD + HEAD_H;
    lv_area_t a;
    lv_obj_get_coords(button, &a);
    ui_picker_close();

    s_overlay = box(lv_display_get_layer_top(disp), 0, 0, sw, sh);
    s_owner = button;
    lv_obj_add_flag(s_overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_color(s_overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_overlay, LV_OPA_50, 0);
    lv_obj_add_event_cb(s_overlay, on_overlay, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(s_overlay, on_overlay, LV_EVENT_DELETE, NULL);

    lv_obj_t *ring = box(s_overlay, a.x1, a.y1, lv_area_get_width(&a), lv_area_get_height(&a));     // 標示所屬的按鈕
    lv_obj_set_style_border_color(ring, s_st.accent, 0);
    ui_decor_shadow(ring, s_st.accent, 22, 0, LV_OPA_50, 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_radius(ring, 16, 0);

    // 泡泡盡量對齊按鈕中央，並留在畫面內
    const int32_t cx = (a.x1 + a.x2) / 2, cy = (a.y1 + a.y2) / 2;
    int32_t x, y, tx, ty;               // 泡泡與尖角的位置
    if (b->side == PICK_LEFT) {
        x = a.x1 - TAIL - 4 - BUBBLE_W;
        y = LV_CLAMP(EDGE, cy - h / 2, sh - EDGE - h);
        tx = x + BUBBLE_W - 1;
        ty = LV_CLAMP(y + RADIUS, cy - TAIL, y + h - RADIUS - 2 * TAIL);
    } else {
        x = LV_CLAMP(EDGE, cx - BUBBLE_W / 2, sw - EDGE - BUBBLE_W);
        y = b->side == PICK_ABOVE ? a.y1 - 4 - TAIL - h : a.y2 + 5 + TAIL;
        tx = LV_CLAMP(x + RADIUS, cx - TAIL, x + BUBBLE_W - RADIUS - 2 * TAIL);
        ty = b->side == PICK_ABOVE ? y + h - 1 : y - TAIL + 1;
    }
    lv_obj_t *group = box(s_overlay, 0, 0, sw, sh);     // 泡泡與尖角一起移動
    lv_obj_set_user_data(group, (void *)(uintptr_t)b->side);
    lv_obj_t *bubble = box(group, x, y, BUBBLE_W, h);
    lv_obj_add_flag(bubble, LV_OBJ_FLAG_CLICKABLE);     // 點到項目之間的空隙時不關閉
    ui_decor(bubble, DECOR_BUBBLE, RADIUS);
    lv_obj_t *tail = b->side == PICK_LEFT ? box(group, tx, ty, TAIL, 2 * TAIL) : box(group, tx, ty, 2 * TAIL, TAIL);       // 蓋住泡泡該處的框線
    lv_obj_add_event_cb(tail, on_draw_tail, LV_EVENT_DRAW_MAIN, (void *)(uintptr_t)b->side);
    lv_obj_t *head = lv_label_create(bubble);
    lv_label_set_text_static(head, b->title);
    lv_obj_set_style_text_font(head, s_st.font14, 0);
    lv_obj_set_style_text_color(head, s_st.muted, 0);
    lv_obj_set_pos(head, BUBBLE_PAD + 6, BUBBLE_PAD);
    lv_obj_update_layout(head);
    const int32_t hx = BUBBLE_PAD + 6 + lv_obj_get_width(head) + 12;
    lv_obj_t *rule = box(bubble, hx, BUBBLE_PAD + lv_obj_get_height(head) / 2, BUBBLE_W - BUBBLE_PAD - 6 - hx, 1);
    lv_obj_add_event_cb(rule, on_draw_head, LV_EVENT_DRAW_MAIN, NULL);
    for (uint32_t i = 0; i < p->count; i++) {
        const int32_t row = (int32_t)i / p->cols, col = (int32_t)i % p->cols, n = LV_MIN(p->cols, p->count - row * p->cols);
        const int32_t w = (BUBBLE_W - 2 * BUBBLE_PAD - (n - 1) * GAP) / n;
        add_item(bubble, p, i, i == b->selected, BUBBLE_PAD + col * (w + GAP), BUBBLE_PAD + HEAD_H + row * (row_h + GAP), w, row_h);
    }

    animate(group, slide, 18);
}

void ui_picker_close(void)
{
    if (s_overlay) {
        lv_obj_delete(s_overlay);       // on_overlay 會清除 s_overlay
    }
}

// =============================================================================
// 按鈕
// =============================================================================
static void slide_x(void *o, int32_t v) { lv_obj_set_style_translate_x(o, v, 0); }

static void on_settle(lv_timer_t *t)
{
    const button_t *const u = lv_timer_get_user_data(t);
    lv_timer_pause(t);
    u->p->picked(u->selected);
}

static void on_button(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    button_t *const u = lv_obj_get_user_data(o);
    if (lv_event_get_code(e) == LV_EVENT_DELETE) {
        if (o == s_owner) {
            ui_picker_close();
        }
        lv_timer_delete(u->settle);
        lv_free(u);
        return;
    }
    const ui_touch_t touch = ui_touch(e);
    if (touch == TOUCH_TAP) {
        open_bubble(o);
    } else if (touch != TOUCH_NONE) {
        const uint32_t n = u->p->count;
        ui_picker_select(o, (u->selected + (touch == TOUCH_NEXT ? 1U : n - 1U)) % n);
        animate(u->icon, slide_x, touch == TOUCH_NEXT ? 28 : -28);
        animate(u->value, slide_x, touch == TOUCH_NEXT ? 28 : -28);
        lv_timer_reset(u->settle);
        lv_timer_resume(u->settle);
    }
}

// 目前是第幾項，也提示可以滑動
static void on_draw_dots(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target_obj(e);
    const button_t *const u = lv_event_get_user_data(e);
    if (lv_obj_has_state(o, LV_STATE_DISABLED)) {
        return;
    }
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.radius = LV_RADIUS_CIRCLE;
    for (uint32_t i = 0; i < u->p->count; i++) {
        const lv_area_t c = { a.x1 + (int32_t)i * DOT_PITCH, a.y1, a.x1 + (int32_t)i * DOT_PITCH + DOT - 1, a.y1 + DOT - 1 };
        d.bg_color = i == u->selected ? s_st.accent : s_st.muted;
        d.bg_opa = i == u->selected ? LV_OPA_COVER : LV_OPA_40;
        lv_draw_rect(lv_event_get_layer(e), &d, &c);
    }
}

void ui_picker_set_style(const ui_picker_style_t *st) { s_st = *st; }

lv_obj_t *ui_picker_create(lv_obj_t *parent, const box_t *b, const char *title, const ui_picker_t *p, uint32_t selected, ui_picker_side_t side)
{
    lv_obj_t *o = box(parent, b->x, b->y, b->w, b->h);
    button_t *u = lv_malloc_zeroed(sizeof(*u));
    LV_ASSERT_MALLOC(u);
    u->p = p;
    u->side = (uint8_t)side;
    lv_obj_set_user_data(o, u);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    u->title = title;
    ui_decor(o, DECOR_TILE, 16);
    lv_obj_set_style_opa(o, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_style_shadow_opa(o, LV_OPA_TRANSP, LV_STATE_DISABLED);
    lv_obj_add_event_cb(o, on_button, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(o, on_button, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(o, on_button, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(o, on_button, LV_EVENT_DELETE, NULL);
    u->settle = lv_timer_create(on_settle, SETTLE_MS, u);
    LV_ASSERT_MALLOC(u->settle);
    lv_timer_pause(u->settle);

    const int32_t h14 = lv_font_get_line_height(s_st.font14), h20 = lv_font_get_line_height(s_st.font20);
    if (b->h >= 100) {                  // 圖示在上
        const int32_t y = b->h - 14 - h20;
        ui_decor(box(o, 14, 12, 50, 50), DECOR_DIAL, LV_RADIUS_CIRCLE);
        u->icon = icon(o, p, selected, s_st.accent, 23, 21, 32);
        text(o, title, s_st.font14, s_st.muted, 16, y - h14 - 2, b->w - 32);
        u->value = text(o, "", s_st.font20, s_st.text, 16, y, b->w - 32);
    } else {                            // 圖示在左
        const int32_t y = (b->h - h14 - h20 - 4) / 2;
        ui_decor(box(o, 14, (b->h - 52) / 2, 52, 52), DECOR_DIAL, LV_RADIUS_CIRCLE);
        u->icon = icon(o, p, selected, s_st.accent, 24, (b->h - 32) / 2, 32);
        text(o, title, s_st.font14, s_st.muted, 78, y, b->w - 90);
        u->value = text(o, "", s_st.font20, s_st.text, 78, y + h14 + 4, b->w - 90);
    }
    const int32_t dw = (p->count - 1) * DOT_PITCH + DOT;
    u->dots = box(o, b->w - 16 - dw, 18, dw, DOT);
    lv_obj_add_event_cb(u->dots, on_draw_dots, LV_EVENT_DRAW_MAIN, u);
    // 自行繪製的圖示不受 opa 影響，直接用較暗的顏色
    lv_obj_set_style_text_color(u->icon, lv_color_mix(s_st.muted, ui_decor_base(DECOR_DIAL), LV_OPA_50), LV_STATE_DISABLED);
    ui_picker_select(o, selected);
    return o;
}

void ui_picker_select(lv_obj_t *button, uint32_t i)
{
    button_t *u = lv_obj_get_user_data(button);
    u->selected = (uint8_t)i;
    lv_obj_set_user_data(u->icon, (void *)(uintptr_t)i);
    lv_obj_invalidate(u->icon);
    lv_obj_invalidate(u->dots);
    lv_label_set_text(u->value, u->p->name(i));
}

void ui_picker_enable(lv_obj_t *button, bool on)
{
    if (on != lv_obj_has_state(button, LV_STATE_DISABLED)) {
        return;
    }
    if (!on && button == s_owner) {
        ui_picker_close();
    }
    lv_obj_set_state(button, LV_STATE_DISABLED, !on);       // 停用的物件不會收到觸控事件
    for (uint32_t i = 0; i < lv_obj_get_child_count(button); i++) {
        lv_obj_set_state(lv_obj_get_child(button, (int32_t)i), LV_STATE_DISABLED, !on);
    }
}
