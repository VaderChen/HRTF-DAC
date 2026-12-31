#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "ui_vis.h"

// 會轉動的視覺化：錄音帶與黑膠唱片。播放時轉動，停止時慢慢停下。mode 為 VIS_CASSETTE 或 VIS_VINYL
void ui_deck_create(uint32_t mode, lv_obj_t *page, const ui_vis_style_t *style, int32_t x, int32_t y, int32_t w, int32_t h);
void ui_deck_show(uint32_t mode);                   // 畫出整張圖；第一次顯示時才配置記憶體與繪製底圖
void ui_deck_update(uint32_t mode, bool playing);
