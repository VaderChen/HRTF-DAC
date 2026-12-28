// 於電腦上渲染儀表板畫面 (不需要硬體)。輸出 480x800 XRGB8888 原始檔：main.raw、main71.raw、tune.raw
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "hrtf_engine.h"
#include "lvgl.h"
#include "ui_screen.h"

static uint32_t s_fb[480 * 800];
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) { (void)a; (void)px; lv_display_flush_ready(d); }
static uint32_t s_ms;
static uint32_t tick(void) { return s_ms; }

static void shot(const char *dir, const char *name, const ui_model_t *m)
{
    for (int i = 0; i < 40; i++) { ui_screen_update(m); s_ms += 33; lv_timer_handler(); }
    char p[512]; snprintf(p, sizeof(p), "%s/%s.raw", dir, name);
    FILE *f = fopen(p, "wb"); fwrite(s_fb, 1, sizeof(s_fb), f); fclose(f);
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *d = lv_display_create(480, 800);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(d, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    hrtf_params_t p; hrtf_params_default(&p); hrtf_engine_set_params(&p);
    ui_screen_create(lv_screen_active());
    ui_model_t m = { .usb_mounted = true, .usb_high_speed = true, .playing = true, .rate = 48000, .volume_db = -12, .in_peak = {0.4f, 0.35f, 0.6f, 0.95f, 0.08f, 0.05f, 0.12f, 0.1f},
                     .out_peak = {0.5f, 0.42f}, .limiter_db = -1.3f, .load_pct = 41, .drift_ppm = -23, .taps = 1536 };
    shot(dir, "main", &m);
    p.layout = HRTF_LAYOUT_71; p.profile = HRTF_PROFILE_OVER_EAR; m.volume_db = -17.5f; hrtf_engine_set_params(&p); shot(dir, "main71", &m);
    p.bass_db = 2.5f; p.surround_db = -3; p.bypass = true; hrtf_engine_set_params(&p);
    ui_screen_show_page(1); shot(dir, "tune", &m);
    return 0;
}
