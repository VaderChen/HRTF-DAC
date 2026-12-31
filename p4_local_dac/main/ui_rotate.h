#pragma once

#include <stdint.h>

// 畫面方向：0 = 標準 (直式)，1、2、3 = 畫面順時針轉 90、180、270 度 (1 與 3 為橫式)
#define UI_ROTATIONS    4U
#define UI_PANEL_W      480
#define UI_SCAN_US  16704               // 面板掃描一次的時間：(480 + 96) x (800 + 70) 點 / 30 MHz
#define UI_PANEL_H      800

// 面板的觸控座標 -> 旋轉後的畫面座標 (與顯示驅動的旋轉互為反函數)
static inline void ui_rotate_touch(uint8_t rot, uint16_t *x, uint16_t *y)
{
    const uint16_t px = *x < UI_PANEL_W ? *x : UI_PANEL_W - 1, py = *y < UI_PANEL_H ? *y : UI_PANEL_H - 1;
    switch (rot) {
        case 1:  *x = py;                  *y = UI_PANEL_W - 1 - px; break;
        case 2:  *x = UI_PANEL_W - 1 - px; *y = UI_PANEL_H - 1 - py; break;
        case 3:  *x = UI_PANEL_H - 1 - py; *y = px;                  break;
        default: *x = px;                  *y = py;                  break;
    }
}
