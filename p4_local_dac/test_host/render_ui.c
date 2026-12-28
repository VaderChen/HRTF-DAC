// 於電腦上渲染儀表板畫面 (不需要硬體)。輸出 480x800 XRGB8888 原始檔：main.raw、main71.raw、main714.raw、tune.raw、settings.raw 與四種視覺化 vis1.raw ~ vis4.raw，以及第 2 個參數 (語言) 與第 3 個參數 (配色) 指定的版本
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

// 讓引擎處理一段合成的多聲道聲音，視覺化才有內容 (需在 p4_local_dac 目錄執行，以讀取 main/brir_data.bin)
static bool engine_start(void)
{
    FILE *f = fopen("main/brir_data.bin", "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); const long len = ftell(f); rewind(f);
    uint8_t *blob = malloc((size_t)len);
    const bool ok = fread(blob, 1, (size_t)len, f) == (size_t)len && hrtf_engine_init(blob, (size_t)len, 48000);
    fclose(f);
    return ok;
}

static void engine_feed(int blocks)
{
    static int32_t in[DSP_BLOCK_FRAMES][AUDIO_IN_CHANNELS];
    static float l[DSP_BLOCK_FRAMES], r[DSP_BLOCK_FRAMES], lp[AUDIO_IN_CHANNELS];
    static uint32_t t;
    while (blocks--) {
        for (uint32_t n = 0; n < DSP_BLOCK_FRAMES; n++, t++) {
            const float s = (float)t / 48000.0f, beat = expf(-6.0f * fmodf(s, 0.5f));
            for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
                const float white = (float)rand() / (float)RAND_MAX - 0.5f, f0 = 220.0f * (1.0f + 0.25f * (float)(c % 4U));
                lp[c] += 0.08f * (white - lp[c]);
                float x = 0.60f * lp[c] + 0.35f * white * beat;
                for (int h = 1; h < 6; h++) x += 0.10f / (float)h * sinf(6.2831853f * f0 * (float)h * s + (float)c);
                if (c == AUDIO_CH_LFE) x = 0.2f * beat * sinf(6.2831853f * 50.0f * s);
                in[n][c] = (int32_t)(1.6e9f * x * (c < 4U ? 1.0f : 0.35f));
            }
        }
        hrtf_engine_service();
        hrtf_engine_process((const int32_t (*)[AUDIO_IN_CHANNELS])in, l, r);
    }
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
    const ui_prefs_t prefs = { .lang = (uint8_t)(argc > 2 ? atoi(argv[2]) : 0), .theme = (uint8_t)(argc > 3 ? atoi(argv[3]) : 0) };
    ui_screen_create(lv_screen_active(), &prefs);
    ui_model_t m = { .usb_mounted = true, .usb_high_speed = true, .playing = true, .rate = 48000, .volume_db = -12, .in_peak = {0.4f, 0.35f, 0.6f, 0.95f, 0.08f, 0.05f, 0.12f, 0.1f, 0.2f, 0.15f, 0.06f, 0.04f},
                     .out_peak = {0.5f, 0.42f}, .limiter_db = -1.3f, .load_pct = 41, .drift_ppm = -23, .taps = 1536 };
    shot(dir, "main", &m);
    p.layout = HRTF_LAYOUT_71; p.profile = HRTF_PROFILE_OVER_EAR; m.volume_db = -17.5f; hrtf_engine_set_params(&p); shot(dir, "main71", &m);
    p.layout = HRTF_LAYOUT_714; hrtf_engine_set_params(&p); shot(dir, "main714", &m);
    p.bass_db = 2.5f; p.surround_db = -3; p.bypass = true; hrtf_engine_set_params(&p);
    ui_screen_show_page(1); shot(dir, "tune", &m);
    ui_screen_show_page(2); shot(dir, "settings", &m);
    if (!engine_start()) {
        printf("找不到 main/brir_data.bin，略過視覺化\n");
        return 0;
    }
    p.bypass = false; hrtf_engine_set_params(&p);
    for (uint8_t v = 1; v < 5; v++) {
        ui_prefs_t pv = prefs;
        pv.vis = v;
        lv_obj_clean(lv_screen_active());
        ui_screen_create(lv_screen_active(), &pv);
        for (int i = 0; i < 63; i++) { engine_feed(12); ui_screen_update(&m); s_ms += 33; lv_timer_handler(); }
        char q[512]; snprintf(q, sizeof(q), "%s/vis%u.raw", dir, v);
        FILE *f = fopen(q, "wb"); fwrite(s_fb, 1, sizeof(s_fb), f); fclose(f);
    }
    return 0;
}
