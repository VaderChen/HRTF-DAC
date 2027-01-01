#include "ui.h"

#include "bsp/esp-bsp.h"
#include "bsp/touch.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "airplay.h"
#include "audio_input.h"
#include "audio_task.h"
#include "control.h"
#include "hrtf_engine.h"
#include "ui_rotate.h"
#include "ui_screen.h"
#include "usb_audio.h"

static const char *TAG = "ui";

#define DRAW_BUF_PIXELS (UI_PANEL_W * 20)       // 內部記憶體 19.2 KB (需為連續的一塊)，各方向相同
_Static_assert(DRAW_BUF_PIXELS % UI_PANEL_H == 0, "whole rows in every orientation");

_Static_assert(UI_PANEL_W == BSP_LCD_H_RES && UI_PANEL_H == BSP_LCD_V_RES, "panel size");

static esp_lcd_panel_handle_t    s_panel;
static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_touch_handle_t    s_tp;
static lv_display_t             *s_disp;
static lv_indev_t               *s_touch;
static uint8_t                   s_rot;         // 目前的方向；與設定不同時由 rotate_task 轉換
static bool                      s_rotating;
static volatile uint32_t         s_scans, s_scan_us;    // 面板的掃描次數與最近一次的時間 (µs)
static uint32_t                  s_uneven;
static bool                      s_drew;

// 每掃描完一次：告知顯示驅動可換下一張，並記錄時間
static bool IRAM_ATTR on_scan(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *e, void *disp)
{
    (void)panel;
    (void)e;
    s_scan_us = (uint32_t)esp_timer_get_time();
    s_scans++;
    return esp_lv_adapter_display_notify_frame_buf_complete_from_isr(disp);
}

static bool IRAM_ATTR on_copied(esp_lcd_panel_handle_t panel, esp_lcd_dpi_panel_event_data_t *e, void *disp)
{
    (void)panel;
    (void)e;
    return esp_lv_adapter_display_notify_color_trans_done_from_isr(disp);
}

// on = false：移除顯示器之前先停止回呼
static esp_err_t watch_scans(bool on)
{
    const esp_lcd_dpi_panel_event_callbacks_t cbs = { .on_color_trans_done = on ? on_copied : NULL, .on_frame_buf_complete = on ? on_scan : NULL };
    return esp_lcd_dpi_panel_register_event_callbacks(s_panel, &cbs, s_disp);
}

static void on_touch(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *strength, uint8_t *points, uint8_t max)
{
    (void)tp;
    (void)strength;
    for (uint8_t i = 0; i < *points && i < max; i++) {
        ui_rotate_touch(s_rot, &x[i], &y[i]);
    }
}

static void on_render(lv_event_t *e)
{
    (void)e;
    s_drew = true;
}

static void get_prefs(ui_prefs_t *p)
{
    control_get_ui_prefs(&p->lang, &p->theme, &p->vis, &p->rot);
    p->bright = control_get_brightness();
    p->out_rate = control_get_output_rate();
    p->boost = control_get_boost();
    p->sync = usb_audio_get_sync_setting();
}

// 以 rot 方向註冊顯示器與觸控，並建立畫面。呼叫時 LVGL 任務必須未啟動或已暫停
static bool open_display(uint8_t rot)
{
    const bool wide = rot & 1U;
    const esp_lv_adapter_display_config_t cfg = {
        .panel = s_panel,
        .panel_io = s_io,
        .profile = {
            .interface = ESP_LV_ADAPTER_PANEL_IF_MIPI_DSI,
            .rotation = (esp_lv_adapter_rotation_t)(rot * 90U),
            .hor_res = UI_PANEL_W,
            .ver_res = UI_PANEL_H,
            .buffer_height = DRAW_BUF_PIXELS / (wide ? UI_PANEL_H : UI_PANEL_W),
        },
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL,
    };
    ESP_ERROR_CHECK(esp_lv_adapter_set_default_display_idf_callback_registration_enabled(false));
    s_disp = esp_lv_adapter_register_display(&cfg);
    if (!s_disp) {
        return false;
    }
    if (watch_scans(true) != ESP_OK) {
        return false;
    }
    s_rot = rot;
    if (s_tp) {
        const esp_lv_adapter_touch_config_t touch = ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(s_disp, s_tp);
        s_touch = esp_lv_adapter_register_touch(&touch);
    }
    if (bsp_display_lock(1000) != ESP_OK) {
        return false;
    }
    ui_prefs_t prefs;
    get_prefs(&prefs);
    ui_screen_create(lv_display_get_screen_active(s_disp), &prefs);
    lv_display_add_event_cb(s_disp, on_render, LV_EVENT_RENDER_START, NULL);
    bsp_display_unlock();
    return true;
}

// 顯示驅動的方向在註冊時決定，因此換方向 = 移除後重新註冊；面板與聲音不中斷。
// 固定在註冊面板中斷的同一核心執行，移除中斷回呼時才不會與中斷同時進行
static void rotate_task(void *arg)
{
    (void)arg;
    ui_prefs_t p;
    get_prefs(&p);
    ESP_ERROR_CHECK(esp_lv_adapter_pause(-1));
    vTaskDelay(pdMS_TO_TICKS(3U * UI_SCAN_US / 1000U));             // 等最後一張換上
    ESP_ERROR_CHECK(watch_scans(false));
    if (esp_lv_adapter_unregister_display(s_disp) == ESP_OK) {      // 同時刪除整個畫面
        if (s_touch) {
            esp_lv_adapter_unregister_touch(s_touch);
            s_touch = NULL;
        }
        ESP_LOGI(TAG, "rotate %u -> %u", s_rot * 90U, p.rot * 90U);
        ESP_ERROR_CHECK(open_display(p.rot) ? ESP_OK : ESP_FAIL);   // 失敗時重新開機；新方向尚未存入，會以原方向啟動
    } else {
        ESP_LOGE(TAG, "display busy, rotation unchanged");
        ESP_ERROR_CHECK(watch_scans(true));
        control_set_ui_prefs(p.lang, p.theme, p.vis, s_rot);
    }
    s_rotating = false;
    esp_lv_adapter_resume();
    vTaskDelete(NULL);
}

// 立即畫出這一張，並安排下一張的時間。每張固定停留兩次掃描，轉動才會均勻：
// 讓「畫完」落在兩次掃描的正中間，繪圖時間前後變動 8 ms 都不會多停或少停一次
static void draw_in_step(lv_timer_t *t)
{
    static bool drew_last;
    static uint32_t last_scan;
    s_drew = false;
    lv_refr_now(s_disp);
    lv_timer_reset(lv_display_get_refr_timer(s_disp));      // 觸控造成的變動也等下一張一起畫
    const uint32_t scan = s_scans, now = (uint32_t)esp_timer_get_time();
    s_uneven += s_drew && drew_last && scan - last_scan != 2U;
    drew_last = s_drew;
    last_scan = scan;
    const int32_t early = UI_SCAN_US / 2 - (int32_t)((now - s_scan_us) % UI_SCAN_US);
    lv_timer_set_period(t, (uint32_t)(2 * UI_SCAN_US + early / 4 + 500) / 1000U);
}

static void on_timer(lv_timer_t *t)
{
    audio_status_t a;
    usb_audio_status_t u;
    hrtf_meters_t m;
    audio_task_get_status(&a, false);
    usb_audio_get_status(&u);
    hrtf_engine_read_meters(&m);

    ui_model_t v = {
        .usb_mounted = u.mounted, .usb_high_speed = u.high_speed, .playing = a.playing, .switching = u.switching,
        .airplay = audio_input_layout() == HRTF_LAYOUT_AIRPLAY, .rate = a.rate, .out_rate = a.out_rate, .scope_rate = a.scope_rate,
        .rate_setting = control_get_output_rate(), .boost_setting = control_get_boost(), .sync_setting = usb_audio_get_sync_setting(), .limiter_db = m.limiter_db, .load_pct = a.load_avg, .drift_ppm = a.drift_ppm,
        .taps = m.active_taps, .underruns = a.underruns + a.dma_late,
    };
    v.volume_db = audio_input_get_volume(&v.host_mute);
    v.can_control = audio_input_can_control();
    if (v.airplay) {
        airplay_get_wifi(&v.wifi);
        v.air_playing = airplay_streaming();
    }
    memcpy(v.in_peak, m.in_peak, sizeof(v.in_peak));
    memcpy(v.out_peak, m.out_peak, sizeof(v.out_peak));
    ui_screen_update(&v);

    ui_prefs_t p;                       // 由設定頁或單鍵指令改變
    get_prefs(&p);
    if (p.rot != s_rot && !s_rotating) {
        s_rotating = xTaskCreatePinnedToCore(rotate_task, "rotate", ROTATE_TASK_STACK_SIZE, NULL, UI_TASK_PRIORITY, NULL, UI_TASK_CORE) == pdPASS;
    }
    draw_in_step(t);
}

uint32_t ui_get_uneven_frames(void) { return s_uneven; }

static void on_prefs(const ui_prefs_t *p)
{
    control_set_ui_prefs(p->lang, p->theme, p->vis, p->rot);
    control_set_output_rate(p->out_rate);
    control_set_boost(p->boost);
    usb_audio_set_sync_setting(p->sync);
    if (p->bright != control_get_brightness()) {
        control_set_brightness(p->bright);
        bsp_display_brightness_set(control_get_brightness());
    }
}

// 等同 bsp_display_start_with_config()，但自行保存面板與觸控的控制代碼，以便換方向時重新註冊
static bool start_display(uint8_t rot)
{
    esp_lv_adapter_config_t cfg = ESP_LV_ADAPTER_DEFAULT_CONFIG();
    cfg.task_core_id  = UI_TASK_CORE;
    cfg.task_priority = UI_TASK_PRIORITY;
    cfg.stack_in_psram = true;          // 不寫 flash；內部記憶體要留給 Wi-Fi
    if (esp_lv_adapter_init(&cfg) != ESP_OK || bsp_display_brightness_init() != ESP_OK || bsp_display_new(NULL, &s_panel, &s_io) != ESP_OK) {
        return false;
    }
    const bsp_display_cfg_t touch_cfg = { 0 };
    if (bsp_touch_new(&touch_cfg, &s_tp) == ESP_OK) {
        s_tp->config.process_coordinates = on_touch;
    } else {
        ESP_LOGE(TAG, "touch init failed, display only");
        s_tp = NULL;
    }
    return open_display(rot);
}

void ui_start(void)
{
    ui_prefs_t p;
    get_prefs(&p);
    ui_screen_set_prefs_handler(on_prefs);
    ui_screen_set_volume_handler(audio_input_set_volume);
    ui_screen_set_media_handler(audio_input_media_key);
    if (!start_display(p.rot)) {
        ESP_LOGE(TAG, "display init failed, audio keeps running");
        return;
    }
    lv_timer_create(on_timer, 2 * UI_SCAN_US / 1000, NULL);
    if (esp_lv_adapter_start() != ESP_OK) {
        ESP_LOGE(TAG, "LVGL task failed, audio keeps running");
        return;
    }
    bsp_display_brightness_set(p.bright);
    ESP_LOGI(TAG, "dashboard ready");
}
