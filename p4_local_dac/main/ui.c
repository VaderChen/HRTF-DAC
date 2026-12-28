#include "ui.h"

#include "bsp/esp-bsp.h"
#include "esp_log.h"
#include "audio_task.h"
#include "control.h"
#include "hrtf_engine.h"
#include "ui_screen.h"
#include "usb_audio.h"

static const char *TAG = "ui";

static void on_timer(lv_timer_t *t)
{
    (void)t;
    audio_status_t a;
    usb_audio_status_t u;
    hrtf_meters_t m;
    audio_task_get_status(&a, false);
    usb_audio_get_status(&u);
    hrtf_engine_read_meters(&m);

    ui_model_t v = {
        .usb_mounted = u.mounted, .usb_high_speed = u.high_speed, .playing = a.playing, .host_mute = u.mute, .switching = u.switching,
        .rate = a.rate, .volume_db = u.volume_db, .limiter_db = m.limiter_db, .load_pct = a.load_avg, .drift_ppm = a.drift_ppm,
        .taps = m.active_taps, .underruns = a.underruns + a.dma_late,
    };
    memcpy(v.in_peak, m.in_peak, sizeof(v.in_peak));
    memcpy(v.out_peak, m.out_peak, sizeof(v.out_peak));
    ui_screen_update(&v);
}

static void on_prefs(const ui_prefs_t *p) { control_set_ui_prefs(p->lang, p->theme, p->vis); }

void ui_start(void)
{
    bsp_display_cfg_t cfg = {
        .lv_adapter_cfg  = ESP_LV_ADAPTER_DEFAULT_CONFIG(),
        .rotation        = ESP_LV_ADAPTER_ROTATE_0,
        .tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_TRIPLE_PARTIAL,
    };
    cfg.lv_adapter_cfg.task_core_id  = UI_TASK_CORE;
    cfg.lv_adapter_cfg.task_priority = UI_TASK_PRIORITY;
    if (!bsp_display_start_with_config(&cfg)) {
        ESP_LOGE(TAG, "display init failed, audio keeps running");
        return;
    }
    if (bsp_display_lock(1000) == ESP_OK) {
        ui_prefs_t prefs;
        control_get_ui_prefs(&prefs.lang, &prefs.theme, &prefs.vis);
        ui_screen_create(lv_screen_active(), &prefs);
        ui_screen_set_prefs_handler(on_prefs);
        ui_screen_set_volume_handler(usb_audio_set_volume);
        lv_timer_create(on_timer, 33, NULL);
        bsp_display_unlock();
    }
    bsp_display_brightness_set(80);
    ESP_LOGI(TAG, "dashboard ready");
}
