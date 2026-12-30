#pragma once

#include "lvgl.h"
#include "wifi.h"

// AirPlay 模式疊在畫面上的 Wi-Fi 卡片：設定步驟、連線結果。點一下可關閉
typedef struct {
    lv_color_t bg, text, muted, accent, hot;
    const lv_font_t *font16, *font20;
    uint32_t lang;
} ui_wifi_style_t;

void ui_wifi_card_show(void);           // 使用者選了 AirPlay：重新顯示目前狀態
void ui_wifi_card_restyle(void);        // 語言、配色或版面改變
void ui_wifi_card_update(const wifi_info_t *w, const ui_wifi_style_t *st);     // 每次更新畫面時呼叫；w 為 NULL 表示不在 AirPlay 模式
