// 於電腦上渲染儀表板畫面，並以模擬觸控檢查操作 (不需要硬體)。參數：輸出目錄、語言、配色、方向 (0 = 直式、1 = 橫式)
// 輸出 XRGB8888 原始檔 (直式 480x800、橫式 800x480)：main、main71、main714、tune、settings、選擇泡泡 pick_*、
// AirPlay (airplay、wifi_setup、wifi_failed、wifi_connecting、wifi_connected、wifi_noradio) 與四種視覺化 vis1 ~ vis4
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hrtf_engine.h"
#include "lvgl.h"
#include "ui_screen.h"

static uint32_t s_fb[480 * 800];
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *px) { (void)a; (void)px; lv_display_flush_ready(d); }
static uint32_t s_ms;
static uint32_t tick(void) { return s_ms; }

static int s_ok, s_bad;
#define CHECK(c) do { if (c) s_ok++; else { s_bad++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)

static void run(int frames, const ui_model_t *m)
{
    while (frames--) { ui_screen_update(m); s_ms += 33; lv_timer_handler(); }
}

// --- 模擬觸控 ---
static lv_point_t s_finger;
static bool       s_down;
static void read_touch(lv_indev_t *i, lv_indev_data_t *d) { (void)i; d->point = s_finger; d->state = s_down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED; }

static void touch(int32_t x, int32_t y, int32_t dx, const ui_model_t *m)       // 按下、水平移動 dx、放開
{
    s_down = true;
    for (int i = 0; i <= 3; i++) { s_finger = (lv_point_t){ x + dx * i / 3, y }; run(1, m); }
    s_down = false;
    run(2, m);
}

static lv_obj_t *find_text(lv_obj_t *o, const char *text)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_label_class) && strcmp(lv_label_get_text(o), text) == 0) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *f = find_text(lv_obj_get_child(o, (int32_t)i), text);
        if (f) return f;
    }
    return NULL;
}

// 右上角的狀態文字
static lv_obj_t *status_label(void)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(lv_screen_active()); i++) {
        lv_obj_t *o = lv_obj_get_child(lv_screen_active(), (int32_t)i);
        if (lv_obj_check_type(o, &lv_label_class) && strstr(lv_label_get_text(o), " kHz / ")) return o;
    }
    return NULL;
}
static bool status_has(const char *text)
{
    const lv_obj_t *o = status_label();
    return o && strstr(lv_label_get_text(o), text);
}
static int32_t status_gap(void)     // 狀態文字與標題的距離，兩者之間還要放下 22 px 的燈號
{
    lv_area_t a, b;
    lv_obj_update_layout(lv_screen_active());
    lv_obj_get_coords(find_text(lv_screen_active(), "HRTF DAC"), &a);
    lv_obj_get_coords(status_label(), &b);
    return b.x1 - a.x2;
}

static bool bubble_open(void) { return lv_obj_get_child_count(lv_layer_top()) != 0; }

static void swipe_text(const char *text, int32_t dx, const ui_model_t *m)      // 泡泡開啟時只找泡泡內的文字
{
    lv_obj_t *l = find_text(bubble_open() ? lv_layer_top() : lv_screen_active(), text);
    CHECK(l != NULL);
    if (!l) { printf("  找不到 %s\n", text); return; }
    lv_area_t a;
    lv_obj_get_coords(l, &a);
    touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, dx, m);
}
static void tap_text(const char *text, const ui_model_t *m) { swipe_text(text, 0, m); }

static void shot(const char *dir, const char *name, const ui_model_t *m)
{
    run(40, m);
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
    const uint8_t rot = (uint8_t)(argc > 4 ? atoi(argv[4]) : 0);
    lv_display_t *d = lv_display_create((rot & 1) ? 800 : 480, (rot & 1) ? 480 : 800);
    lv_display_set_color_format(d, LV_COLOR_FORMAT_XRGB8888);
    lv_display_set_buffers(d, s_fb, NULL, sizeof(s_fb), LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(d, flush);
    lv_indev_t *finger = lv_indev_create();
    lv_indev_set_type(finger, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(finger, read_touch);
    hrtf_params_t p; hrtf_params_default(&p); hrtf_engine_set_params(&p);
    const ui_prefs_t prefs = { .lang = (uint8_t)(argc > 2 ? atoi(argv[2]) : 0), .theme = (uint8_t)(argc > 3 ? atoi(argv[3]) : 0), .rot = rot };
    ui_screen_create(lv_screen_active(), &prefs);
    ui_model_t m = { .usb_mounted = true, .usb_high_speed = true, .playing = true, .rate = 48000, .volume_db = -12, .in_peak = {0.4f, 0.35f, 0.6f, 0.95f, 0.08f, 0.05f, 0.12f, 0.1f, 0.2f, 0.15f, 0.06f, 0.04f},
                     .out_peak = {0.5f, 0.42f}, .limiter_db = -1.3f, .load_pct = 41, .drift_ppm = -23, .taps = 1536 };
    shot(dir, "main", &m);
    p.layout = HRTF_LAYOUT_71; p.profile = HRTF_PROFILE_OVER_EAR; m.volume_db = -17.5f; hrtf_engine_set_params(&p); shot(dir, "main71", &m);
    p.layout = HRTF_LAYOUT_714; hrtf_engine_set_params(&p); shot(dir, "main714", &m);
    p.bass_db = 2.5f; p.surround_db = -3; p.bypass = true; hrtf_engine_set_params(&p);
    ui_screen_show_page(1); shot(dir, "tune", &m);
    ui_screen_show_page(2); shot(dir, "settings", &m);
    // 設定頁的三個泡泡；開啟後點泡泡以外的地方關閉
    static const char *const prefs_shot[3] = { "pick_language", "pick_color", "pick_rotation" };
    const uint32_t titles[3] = { T_LANGUAGE, T_COLOR, T_ROTATION };
    for (int i = 0; i < 3; i++) {
        tap_text(ui_text(prefs.lang, titles[i]), &m); shot(dir, prefs_shot[i], &m); CHECK(bubble_open());
        touch(2, 2, 2, &m); CHECK(!bubble_open());
    }
    ui_screen_show_page(0);

    // 主頁：開啟泡泡後選取，或在按鈕上滑動
    const char *const mode = ui_text(prefs.lang, T_MODE), *const profile = ui_text(prefs.lang, T_PROFILE);
    tap_text(profile, &m); shot(dir, "pick_profile", &m); CHECK(bubble_open());
    tap_text(ui_text(prefs.lang, T_PROFILE_0 + 1), &m); hrtf_engine_get_params(&p); CHECK(p.profile == 1 && !bubble_open());
    swipe_text(profile, -60, &m); swipe_text(profile, -60, &m); hrtf_engine_get_params(&p); CHECK(p.profile == 1);       // 還沒停下
    run(20, &m); hrtf_engine_get_params(&p); CHECK(p.profile == 3 && !bubble_open());
    for (int i = 0; i < 4; i++) swipe_text(profile, 60, &m);
    run(20, &m); hrtf_engine_get_params(&p); CHECK(p.profile == HRTF_PROFILE_COUNT - 1);
    tap_text(mode, &m); shot(dir, "pick_mode", &m); CHECK(bubble_open());
    tap_text("5.1", &m); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_51 && !p.bypass);
    swipe_text(mode, -60, &m); run(20, &m); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_71);
    swipe_text(mode, 60, &m); swipe_text(mode, 60, &m); run(20, &m); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_AIRPLAY && !p.bypass);     // 往回繞到 AirPlay
    tap_text(mode, &m); tap_text("7.1.4", &m); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_714);
    tap_text(mode, &m); tap_text("AirPlay", &m); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_AIRPLAY && !p.bypass);
    ui_model_t a = m;
    a.airplay = true; a.playing = false; a.rate = 44100;
    memset(a.in_peak, 0, sizeof(a.in_peak)); memset(a.out_peak, 0, sizeof(a.out_peak));
    a.wifi = (wifi_info_t){ .state = WIFI_ST_SETUP, .ap_ssid = "HRTF-DAC-1A2B", .ap_pass = "k7mq2vxn4p", .ssid = "Example Home 2.4G", .ip = "192.168.1.123", .radio = "2.12.3" };
    shot(dir, "wifi_setup", &a);
    a.wifi.failed = true; shot(dir, "wifi_failed", &a);
    a.wifi.failed = false; a.wifi.state = WIFI_ST_CONNECTING; shot(dir, "wifi_connecting", &a);
    a.wifi.state = WIFI_ST_CONNECTED; shot(dir, "wifi_connected", &a);
    a.playing = true; memcpy(a.in_peak, m.in_peak, 2 * sizeof(float)); memcpy(a.out_peak, m.out_peak, sizeof(a.out_peak));
    s_ms += 9000; shot(dir, "airplay", &a);
    CHECK(lv_obj_get_child_count(lv_layer_top()) == 0);        // 自動關閉
    a.wifi.state = WIFI_ST_CONNECTING; shot(dir, "airplay_lost", &a);
    CHECK(lv_obj_get_child_count(lv_layer_top()) == 0);    // 短暫斷線時不顯示
    a.wifi.state = WIFI_ST_NO_RADIO; shot(dir, "wifi_noradio", &a);
    touch(lv_display_get_horizontal_resolution(NULL) / 2, lv_display_get_vertical_resolution(NULL) / 2, 0, &a);
    CHECK(lv_obj_get_child_count(lv_layer_top()) == 0);        // 點一下關閉
    tap_text(mode, &a); tap_text("AirPlay", &a); CHECK(lv_obj_get_child_count(lv_layer_top()) == 1);           // 再選一次重新顯示
    touch(lv_display_get_horizontal_resolution(NULL) / 2, lv_display_get_vertical_resolution(NULL) / 2, 0, &a);
    tap_text(mode, &a); tap_text(ui_text(prefs.lang, T_BYPASS), &a); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_AIRPLAY && p.bypass);     // BYPASS 沿用來源
    tap_text(mode, &a); tap_text("7.1.4", &m); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_714 && !p.bypass && lv_obj_get_child_count(lv_layer_top()) == 0);

    // 右上角的聲道數：播放時為有聲音的聲道，其餘時候為格式的聲道數
    ui_model_t c = m;
    c.playing = false; run(1, &c); CHECK(status_has("48 kHz / 12 ch"));
    c.playing = true; c.rate = 44100; run(1, &c); CHECK(status_has("44.1 kHz / 12 ch")); CHECK(status_gap() >= 32);
    memset(c.in_peak + 2, 0, sizeof(c.in_peak) - 2 * sizeof(float));
    run(890, &c); CHECK(status_has("/ 12 ch")); run(20, &c); CHECK(status_has("/ 2 ch"));                  // 安靜 30 秒的聲道不再計入
    memset(c.in_peak, 0, sizeof(c.in_peak)); run(200, &c); CHECK(status_has("/ 2 ch"));                    // 全部安靜時維持
    c.in_peak[0] = 0.1f; run(1, &c); CHECK(status_has("/ 1 ch"));                                          // 換了內容
    c.playing = false; run(1, &c); CHECK(status_has("/ 12 ch"));
    c.playing = true; memset(c.in_peak, 0, sizeof(c.in_peak)); run(1, &c); CHECK(status_has("/ 12 ch"));   // 重新開始，還沒有聲音
    c.usb_mounted = false; shot(dir, "no_usb", &c); CHECK(!status_label());

    // 電平只重畫變動的部分，結果要與整頁重畫相同
    static uint8_t partial[sizeof(s_fb)];
    ui_model_t v = m;
    int same = 0;
    for (int i = 0; i < 200; i++) {
        for (int c = 0; c < 12; c++) v.in_peak[c] = powf(10.0f, (float)((i * 37 + c * 53) % 66 - 62) / 20.0f);
        v.out_peak[0] = v.in_peak[i % 12]; v.out_peak[1] = v.in_peak[(i + 5) % 12];
        run(1, &v);
        memcpy(partial, s_fb, sizeof(s_fb));
        lv_obj_invalidate(lv_screen_active()); lv_refr_now(d);
        same += memcmp(partial, s_fb, sizeof(s_fb)) == 0;
    }
    CHECK(same == 200);

    // 泡泡開啟時重建畫面 (例如以序列埠旋轉)
    tap_text(mode, &m); CHECK(bubble_open());
    lv_obj_clean(lv_screen_active()); ui_screen_create(lv_screen_active(), &prefs); run(5, &m); CHECK(!bubble_open());
    printf("%d ok, %d failed\n", s_ok, s_bad);
    if (s_bad) return 1;

    if (!engine_start()) {
        printf("找不到 main/brir_data.bin，略過視覺化\n");
        return 0;
    }
    p.bypass = false; hrtf_engine_set_params(&p);
    ui_screen_show_page(0);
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
