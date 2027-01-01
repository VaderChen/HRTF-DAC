#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "app_config.h"
#include "lvgl.h"
#include "ui_text.h"
#include "wifi.h"

// 純 LVGL 畫面，不依賴硬體：韌體與主機端渲染測試共用
typedef struct {
    bool     usb_mounted, usb_high_speed, playing, host_mute, switching;
    bool     can_control;   // 目前的來源接受播放控制
    bool     air_playing;   // AirPlay 的手機告知正在播放；USB 沒有這項資訊，由畫面依收到的聲音判斷
    bool     airplay;       // 聲音來源是 AirPlay；此時 wifi 有效，usb_* 與 switching 無意義
    wifi_info_t wifi;
    uint32_t rate, out_rate;    // 來源與輸出的取樣率
    uint32_t scope_rate;    // hrtf_engine_read_scope() 的取樣率
    uint8_t  rate_setting, boost_setting, sync_setting;     // 同 ui_prefs_t，單鍵指令也能改變
    float    volume_db;     // 目前來源的音量 (<= 0 dB)
    float    in_peak[AUDIO_IN_CHANNELS], out_peak[AUDIO_OUT_CHANNELS];  // 線性峰值
    float    limiter_db, load_pct, drift_ppm;
    uint32_t taps, underruns;
} ui_model_t;

typedef struct {
    uint8_t lang;           // ui_lang_t
    uint8_t theme;          // 配色編號
    uint8_t vis;            // ui_vis_mode_t：首頁的視覺化
    uint8_t rot;            // 畫面方向，見 ui_rotate.h
    uint8_t bright;         // 背光百分比，UI_BRIGHT_MIN ~ 100
    uint8_t out_rate;       // 輸出取樣率：0 = 自動 (與來源相同)，其餘為 rc_rates[out_rate - 1]
    uint8_t boost;          // 數位增益：0 = 原始，1 = +3 dB，2 = +6 dB
    uint8_t sync;           // USB 時脈配合：0 = 每 1 ms，1 = 每 4 ms，2 = 取消
} ui_prefs_t;

// 依 scr 所在顯示器的尺寸採用直式或橫式版面。換方向後以新的 scr 再呼叫一次，會停留在原本的頁面
void ui_screen_create(lv_obj_t *scr, const ui_prefs_t *prefs);
void ui_screen_set_prefs_handler(void (*changed)(const ui_prefs_t *prefs));    // 使用者改變任一項設定時呼叫；換方向時由呼叫端負責重建畫面
void ui_screen_set_volume_handler(void (*set)(float db));  // 拖動 VOLUME 滑桿時呼叫
void ui_screen_set_media_handler(void (*press)(media_key_t key));  // 按下上一首、播放／暫停、下一首時呼叫
void ui_screen_update(const ui_model_t *m);     // 約每 33 ms 呼叫一次
void ui_screen_show_page(uint32_t page);        // 0 = Main, 1 = Tune, 2 = 設定
