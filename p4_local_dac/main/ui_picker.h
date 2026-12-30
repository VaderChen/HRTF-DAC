#pragma once

#include "lvgl.h"

// 觸控手勢：在 PRESSED、PRESSING、RELEASED 事件中呼叫。每次滑動只回報一次；往左滑 = 下一個
typedef enum { TOUCH_NONE, TOUCH_TAP, TOUCH_NEXT, TOUCH_PREV } ui_touch_t;
ui_touch_t ui_touch(lv_event_t *e);

// 選擇按鈕：平時顯示圖示、標題與目前選項。
// 點一下浮出泡泡，尖角指向按鈕，選好或點泡泡以外的地方就收起；左右滑動直接換到相鄰的選項，停下後才呼叫 picked
typedef struct { int16_t x, y, w, h; } box_t;
typedef enum { PICK_ABOVE, PICK_BELOW, PICK_LEFT } ui_picker_side_t;       // 泡泡在按鈕的哪一側

typedef struct {
    const char *(*name)(uint32_t i);
    void (*icon)(lv_layer_t *layer, const lv_area_t *a, uint32_t i, lv_color_t color);      // 在正方形 a 內繪製
    void (*picked)(uint32_t i);         // 選了任一項 (從泡泡選時包含目前選項)；此時泡泡已關閉
    uint8_t count, cols;                // 最後一列不滿時，該列各項加寬填滿
    enum { PICK_TEXT, PICK_CENTER, PICK_ICON_LEFT, PICK_ICON_TOP } item;    // 泡泡內各項的排列；PICK_TEXT 與 PICK_CENTER (置中、沒有圓點) 只在按鈕上顯示圖示
} ui_picker_t;                          // 內容在畫面存在期間必須有效

typedef struct {
    lv_color_t text, muted, accent, on_accent;
    const lv_font_t *font14, *font20;
} ui_picker_style_t;

void      ui_picker_set_style(const ui_picker_style_t *st);         // 建立畫面前設定
lv_obj_t *ui_picker_create(lv_obj_t *parent, const box_t *b, const char *title, const ui_picker_t *p, uint32_t selected, ui_picker_side_t side);
void      ui_picker_select(lv_obj_t *button, uint32_t i);           // 只更新顯示，不呼叫 picked
void      ui_picker_enable(lv_obj_t *button, bool on);              // 停用時變暗，點按與滑動都沒有反應，仍顯示目前選項
void      ui_picker_close(void);
