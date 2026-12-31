#pragma once

#include <stdint.h>

// 4.3" 480x800 觸控儀表板 (LVGL)
void ui_start(void);

// 開機後，停留時間不是兩次掃描的畫面數 (換頁、換配色時會增加，平時應不變)
uint32_t ui_get_uneven_frames(void);
