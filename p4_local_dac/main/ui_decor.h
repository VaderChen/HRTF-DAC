#pragma once

#include "lvgl.h"

// 元件的材質：底色、外框與內框線、受光邊與陰影。所有線條畫在元件範圍內，不影響子元件的位置
typedef enum {
    DECOR_PANEL,        // 卡片：雙層框線
    DECOR_RAISED,       // 凸起的按鈕
    DECOR_TILE,         // 凸起的大按鈕，底部有主色光線
    DECOR_ACTIVE,       // 選取中：主色與光暈
    DECOR_WELL,         // 內凹
    DECOR_DIAL,         // 圓形內凹，左上有一段主色弧線
    DECOR_BUBBLE,       // 浮在畫面上的面板
} ui_decor_t;

typedef struct { lv_color_t card, track, text, accent; } ui_decor_theme_t;

void       ui_decor_set_theme(const ui_decor_theme_t *t);       // 建立畫面前設定
void       ui_decor(lv_obj_t *o, ui_decor_t kind, int32_t radius);
lv_color_t ui_decor_snap(lv_color_t c);                         // 面板 (RGB565) 能顯示的最接近顏色；直接捨去低位元會使深灰偏綠
lv_color_t ui_decor_base(ui_decor_t kind);                      // 該材質的底色
lv_color_t ui_decor_rim(ui_decor_t kind);                       // 該材質的外框線
lv_color_t ui_decor_shade(lv_color_t c, int32_t amount);        // 正值變亮、負值變暗 (-255 ~ 255)
void       ui_decor_shadow(lv_obj_t *o, lv_color_t color, int32_t blur, int32_t down, lv_opa_t opa, lv_style_selector_t sel);
void       ui_decor_line(lv_layer_t *la, int32_t x, int32_t y, int32_t len, bool vertical, lv_color_t color, lv_opa_t opa);     // 1 px 細線，兩端淡出
