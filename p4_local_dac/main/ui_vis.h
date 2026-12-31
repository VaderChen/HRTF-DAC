#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"
#include "lvgl.h"

// 首頁上方卡片的視覺化。電平表由 ui_screen.c 以 LVGL 元件繪製，其餘在 ui_vis.c 與 ui_deck.c
typedef enum { VIS_METERS = 0, VIS_SPECTRUM, VIS_WAVE, VIS_FIELD, VIS_PHASE, VIS_CASSETTE, VIS_VINYL, VIS_COUNT } ui_vis_mode_t;

typedef struct {
    lv_color_t       card, track, text, muted, accent, out, top;
    const lv_font_t *font;
    const char      *titles[VIS_COUNT];     // VIS_METERS 不使用
    int32_t          plot_h;                // 圖形區高度 (212 ~ 312)，與電平表相同
} ui_vis_style_t;

typedef struct {
    uint32_t     rate;
    uint8_t      layout;
    bool         bypass;
    bool         playing;                   // 來源正在播放：錄音帶與唱片轉動
    const float *in_db, *out_db;            // 已含回落的電平 (dB)
    float        floor_db;                  // 電平的最小值
} ui_vis_data_t;

void ui_vis_create(lv_obj_t *card, const ui_vis_style_t *style);    // 建立於 card 內，占滿整張卡片
void ui_vis_show(uint32_t mode);            // VIS_METERS 時全部隱藏
void ui_vis_update(const ui_vis_data_t *d);
