#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"
#include "lvgl.h"
#include "ui_text.h"

// 純 LVGL 畫面，不依賴硬體：韌體與主機端渲染測試共用
typedef struct {
    bool     usb_mounted, usb_high_speed, playing, host_mute, switching;
    uint32_t rate;
    float    volume_db;     // 與電腦共用的音量 (<= 0 dB)
    float    in_peak[AUDIO_IN_CHANNELS], out_peak[AUDIO_OUT_CHANNELS];  // 線性峰值
    float    limiter_db, load_pct, drift_ppm;
    uint32_t taps, underruns;
} ui_model_t;

typedef struct {
    uint8_t lang;           // ui_lang_t
    uint8_t theme;          // 配色編號
    uint8_t vis;            // ui_vis_mode_t：首頁的視覺化
} ui_prefs_t;

void ui_screen_create(lv_obj_t *scr, const ui_prefs_t *prefs);
void ui_screen_set_prefs_handler(void (*changed)(const ui_prefs_t *prefs));    // 換語言、配色或視覺化時呼叫
void ui_screen_set_volume_handler(void (*set)(float db));  // 拖動 VOLUME 滑桿時呼叫
void ui_screen_update(const ui_model_t *m);     // 約每 33 ms 呼叫一次
void ui_screen_show_page(uint32_t page);        // 0 = Main, 1 = Tune, 2 = 設定
