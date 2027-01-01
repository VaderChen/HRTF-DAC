// 於電腦上渲染儀表板畫面，並以模擬觸控檢查操作 (不需要硬體)。參數：輸出目錄、語言、配色、方向 (0 = 直式、1 = 橫式)
// 輸出 XRGB8888 原始檔 (直式 480x800、橫式 800x480)：main、main71、main714、tune、tune_cinema、tune_hall、tune_off、settings、選擇泡泡 pick_*、立體聲直通 stereo、stereo_convert、
// AirPlay (airplay、wifi_setup、wifi_failed、wifi_connecting、wifi_connected、wifi_noradio) 與四種視覺化 vis1 ~ vis4
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hrtf_engine.h"
#include "lvgl.h"
#include "room_tuning.h"
#include "ui_vis.h"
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
static uint8_t    s_lang;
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

static uint32_t count_text(lv_obj_t *o, const char *text)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return 0;
    uint32_t n = lv_obj_check_type(o, &lv_label_class) && strcmp(lv_label_get_text(o), text) == 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) n += count_text(lv_obj_get_child(o, (int32_t)i), text);
    return n;
}
static lv_obj_t *find_part(lv_obj_t *o, const char *text)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_label_class) && strncmp(lv_label_get_text(o), text, strlen(text)) == 0) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *f = find_part(lv_obj_get_child(o, (int32_t)i), text);
        if (f) return f;
    }
    return NULL;
}
static bool shows(const char *text) { return find_text(lv_screen_active(), text) != NULL; }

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

static lv_obj_t *find_rooms(lv_obj_t *o)        // 房間的按鈕列：第一個選項為 Off 的按鈕矩陣
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return NULL;
    if (lv_obj_check_type(o, &lv_buttonmatrix_class) && strcmp(lv_buttonmatrix_get_button_text(o, 0), ui_text(s_lang, T_ROOM_0)) == 0) return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *f = find_rooms(lv_obj_get_child(o, (int32_t)i));
        if (f) return f;
    }
    return NULL;
}
static void tap_room(uint32_t r, const ui_model_t *m)
{
    lv_obj_t *b = find_rooms(lv_screen_active());
    CHECK(b != NULL);
    if (!b) return;
    lv_area_t a;
    lv_obj_get_coords(b, &a);
    touch(a.x1 + lv_area_get_width(&a) * (int32_t)(2U * r + 1U) / (2 * HRTF_ROOM_COUNT), (a.y1 + a.y2) / 2, 0, m);
}

// 調整頁的滑桿：名稱、數值、刻度與滑桿依序建立
static lv_obj_t *tune_slider(uint32_t id)
{
    lv_obj_t *o = find_text(lv_screen_active(), ui_text(s_lang, id));
    CHECK(o != NULL);
    o = o ? lv_obj_get_child(lv_obj_get_parent(o), lv_obj_get_index(o) + 3) : NULL;
    CHECK(o && lv_obj_check_type(o, &lv_slider_class));
    return o;
}
static void tune_drag(uint32_t id, const ui_model_t *m)     // 由中央往右拖
{
    lv_area_t a;
    lv_obj_get_coords(tune_slider(id), &a);
    touch((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2, lv_area_get_width(&a) / 4, m);
}
static bool tune_on(uint32_t id) { lv_obj_t *o = tune_slider(id); return !lv_obj_has_state(o, LV_STATE_DISABLED) && lv_obj_get_style_opa(o, 0) == LV_OPA_COVER; }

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

static ui_prefs_t s_got;       // 畫面最近一次回報的設定
static int s_calls;
static void on_prefs(const ui_prefs_t *p) { s_got = *p; s_calls++; }
static int s_keys[MEDIA_KEYS];
static void on_media(media_key_t k) { s_keys[k]++; }

// 視覺化只重畫有變動的部分：畫面必須與整個重畫完全相同
static bool same_as_full(lv_display_t *d, uint32_t vis)
{
    static uint32_t partial[480 * 800];
    lv_refr_now(d);
    memcpy(partial, s_fb, sizeof(s_fb));
    if (vis >= VIS_CASSETTE) {
        ui_vis_show(vis);           // 錄音帶與唱片：連同自己的畫布整張重畫
    }
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(d);
    return memcmp(partial, s_fb, sizeof(s_fb)) == 0;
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
    const bool engine = engine_start();
    hrtf_params_t p; hrtf_params_default(&p); hrtf_engine_set_params(&p);
    const ui_prefs_t prefs = { .lang = (uint8_t)(argc > 2 ? atoi(argv[2]) : 0), .theme = (uint8_t)(argc > 3 ? atoi(argv[3]) : 0), .rot = rot, .bright = 80 };
    ui_screen_set_prefs_handler(on_prefs);
    ui_screen_set_media_handler(on_media);
    s_lang = prefs.lang;
    ui_screen_create(lv_screen_active(), &prefs);
    ui_model_t m = { .usb_mounted = true, .usb_high_speed = true, .can_control = true, .playing = true, .rate = 48000, .out_rate = 48000, .scope_rate = 48000, .volume_db = -12, .in_peak = {0.4f, 0.35f, 0.6f, 0.95f, 0.08f, 0.05f, 0.12f, 0.1f, 0.2f, 0.15f, 0.06f, 0.04f},
                     .out_peak = {0.5f, 0.42f}, .limiter_db = -1.3f, .load_pct = 41, .drift_ppm = -23, .taps = 1536 };
    shot(dir, "main", &m);
    p.layout = HRTF_LAYOUT_71; p.profile = HRTF_PROFILE_OVER_EAR; m.volume_db = -17.5f; hrtf_engine_set_params(&p); shot(dir, "main71", &m);
    p.layout = HRTF_LAYOUT_714; hrtf_engine_set_params(&p); shot(dir, "main714", &m);
    // 播放控制：各送出一次對應的按鍵；沒有可控制的來源時不動作
    {
        #define PLAYING() (shows(LV_SYMBOL_PAUSE) && !shows(LV_SYMBOL_PLAY))
        #define PAUSED()  (shows(LV_SYMBOL_PLAY) && !shows(LV_SYMBOL_PAUSE))
        ui_model_t s = m, q = m;                                // 有聲音、完全無聲
        memset(q.in_peak, 0, sizeof(q.in_peak));
        run(10, &s); CHECK(PLAYING());
        tap_text(LV_SYMBOL_PREV, &s); CHECK(s_keys[0] == 1 && s_keys[1] == 0 && s_keys[2] == 0 && PLAYING());
        tap_text(LV_SYMBOL_NEXT, &s); CHECK(s_keys[0] == 1 && s_keys[1] == 0 && s_keys[2] == 1 && PLAYING());
        run(80, &q); CHECK(PLAYING()); run(100, &s); CHECK(PLAYING());                      // 換首時的無聲
        run(35, &q); CHECK(PLAYING()); run(5, &s); run(35, &q); CHECK(PLAYING()); run(15, &q); CHECK(PAUSED());     // 電腦端暫停
        run(4, &s); run(2, &q); CHECK(PAUSED()); run(12, &s); CHECK(PLAYING());             // 極短的聲音不算；電腦端開始播放
        s.in_peak[0] = 1.0e-6f; for (int c = 1; c < (int)AUDIO_IN_CHANNELS; c++) s.in_peak[c] = 0; run(100, &s); CHECK(PLAYING());     // 很小聲仍是播放中
        s = m; run(5, &s);

        tap_text(LV_SYMBOL_PAUSE, &s); CHECK(s_keys[MEDIA_PLAY_PAUSE] == 1 && PAUSED());    // 立即換圖示
        run(10, &s); CHECK(PAUSED()); run(300, &q); CHECK(PAUSED());
        tap_text(LV_SYMBOL_PLAY, &q); CHECK(s_keys[MEDIA_PLAY_PAUSE] == 2 && PLAYING());
        run(60, &q); CHECK(PLAYING()); run(300, &s); CHECK(PLAYING());                      // 2 秒後才有聲音
        tap_text(LV_SYMBOL_PAUSE, &s); run(10, &q); CHECK(PAUSED());
        tap_text(LV_SYMBOL_PLAY, &q); run(20, &q); CHECK(PLAYING()); run(60, &s); CHECK(PLAYING());     // 暫停後馬上再播放
        tap_text(LV_SYMBOL_PAUSE, &s); run(60, &s); CHECK(PAUSED()); run(60, &s); CHECK(PLAYING());     // 播放程式沒有反應：改回實際狀態
        run(60, &q); tap_text(LV_SYMBOL_PLAY, &q); run(100, &q); CHECK(PLAYING()); run(80, &q); CHECK(PAUSED());

        ui_model_t air = m; air.airplay = true; air.wifi.state = WIFI_ST_CONNECTED;                     // AirPlay 以手機告知的為準
        air.air_playing = true;  run(2, &air); CHECK(PLAYING());
        air.air_playing = false; run(2, &air); CHECK(PAUSED());
        tap_text(LV_SYMBOL_PLAY, &air); CHECK(PLAYING()); air.air_playing = true; run(200, &air); CHECK(PLAYING());

        shot(dir, "media_play", &m); run(60, &q); shot(dir, "media_pause", &q);
        ui_model_t off = m; off.can_control = false; run(2, &off); CHECK(PAUSED());
        memset(s_keys, 0, sizeof(s_keys));
        tap_text(LV_SYMBOL_PREV, &off); tap_text(LV_SYMBOL_PLAY, &off); tap_text(LV_SYMBOL_NEXT, &off);
        CHECK(s_keys[0] == 0 && s_keys[1] == 0 && s_keys[2] == 0 && PAUSED());
        shot(dir, "media_off", &off);
        run(20, &m); tap_text(LV_SYMBOL_NEXT, &m); CHECK(s_keys[MEDIA_NEXT] == 1 && PLAYING());
        lv_area_t b, f;
        lv_obj_get_coords(lv_obj_get_parent(find_text(lv_screen_active(), LV_SYMBOL_PAUSE)), &b); lv_obj_get_coords(find_part(lv_screen_active(), "DSP "), &f);
        CHECK(b.y2 < f.y1 && lv_area_get_height(&b) >= 48);
    }
    p.bass_db = 2.5f; p.surround_db = -3; p.bypass = false; hrtf_engine_set_params(&p);
    ui_screen_show_page(1); shot(dir, "tune", &m);

    // 房間：每個房間各有一組值，切換時滑桿跟著變；調整過的值各自記住，頭圍與前方高度共用
    const char *room[HRTF_ROOM_COUNT];
    for (uint32_t i = 0; i < HRTF_ROOM_COUNT; i++) room[i] = ui_text(prefs.lang, T_ROOM_0 + i);
    const hrtf_params_t studio = p;
    #define PICK(r) do { tap_room(r, &m); hrtf_engine_get_params(&p); CHECK(p.room == (r)); } while (0)
    PICK(HRTF_ROOM_CINEMA); shot(dir, "tune_cinema", &m);
    CHECK(p.lfe_db == 10.0f && p.surround_db == 1.5f && p.treble_db == -1.5f && p.bass_db == 0.0f);
    CHECK(shows("+10.0 dB") && shows("+1.5 dB") && shows("-1.5 dB") && (!engine || shows("0.32 s / 100%")));
    p.treble_db = 3.0f; p.head_cm = 60.0f; p.height_db = -2.0f; p.ambience = 0.5f; hrtf_engine_set_params(&p); run(2, &m);
    CHECK(!engine || shows("0.32 s / 50%"));
    PICK(HRTF_ROOM_HALL); shot(dir, "tune_hall", &m);
    CHECK(p.width == 1.15f && p.center_db == -1.5f && p.treble_db == -1.0f && p.ambience == 1.0f && p.lfe_db == HRTF_LFE_DEFAULT_DB);
    CHECK(p.head_cm == 60.0f && p.height_db == -2.0f && (!engine || shows("0.90 s / 100%")));
    PICK(HRTF_ROOM_OFF); shot(dir, "tune_off", &m); CHECK(count_text(lv_screen_active(), room[0]) == 1);       // 殘響欄顯示「關閉」
    PICK(HRTF_ROOM_CINEMA); CHECK(p.treble_db == 3.0f && p.ambience == 0.5f && p.lfe_db == 10.0f);
    room_tuning_t saved[ROOM_TUNING_SETS];
    room_tuning_export(saved); CHECK(saved[HRTF_ROOM_STUDIO].bass_db == 2.5f && saved[HRTF_ROOM_STUDIO].surround_db == -3.0f);
    tap_text(ui_text(prefs.lang, T_RESET), &m); hrtf_engine_get_params(&p);         // 只重設目前的房間
    CHECK(p.room == HRTF_ROOM_CINEMA && p.treble_db == -1.5f && p.ambience == 1.0f && p.head_cm == studio.head_cm && p.height_db == 0.0f);
    PICK(HRTF_ROOM_STUDIO); CHECK(p.bass_db == 2.5f && p.surround_db == -3.0f && p.layout == studio.layout && p.profile == studio.profile && !p.bypass);
    room_tuning_reset_all(); room_tuning_import(saved);
    PICK(HRTF_ROOM_CINEMA); CHECK(p.treble_db == 3.0f); PICK(HRTF_ROOM_STUDIO);     // 存檔後讀回
    // 直通時整頁停用，數值保留；立體聲只有寬度、低音與高音有作用，且另有自己的一組值
    {
        static const uint32_t all[9] = { T_AMBIENCE, T_HEAD, T_HEIGHT, T_CENTER, T_SURROUND, T_LFE, T_WIDTH, T_BASS, T_TREBLE };
        lv_obj_t *const reset = lv_obj_get_parent(find_text(lv_screen_active(), ui_text(prefs.lang, T_RESET)));
        for (int i = 0; i < 9; i++) CHECK(tune_on(all[i]));
        hrtf_params_t was, now;
        p.bypass = true; hrtf_engine_set_params(&p); run(3, &m);
        hrtf_engine_get_params(&was);
        for (int i = 0; i < 9; i++) { CHECK(!tune_on(all[i])); tune_drag(all[i], &m); }
        tap_room(HRTF_ROOM_HALL, &m); tap_text(ui_text(prefs.lang, T_RESET), &m); run(3, &m);
        hrtf_engine_get_params(&now); CHECK(memcmp(&was, &now, sizeof(was)) == 0 && shows("+2.5 dB") && shows("-3.0 dB"));
        CHECK(lv_obj_has_state(reset, LV_STATE_DISABLED) && lv_obj_has_state(find_rooms(lv_screen_active()), LV_STATE_DISABLED));
        shot(dir, "tune_bypass", &m);

        p.bypass = false; room_tuning_set_layout(&p, HRTF_LAYOUT_STEREO); hrtf_engine_set_params(&p); run(3, &m);
        hrtf_engine_get_params(&was); CHECK(was.bass_db == 0.0f && was.width == 1.0f && was.surround_db == -3.0f && !shows("+2.5 dB"));
        for (int i = 0; i < 9; i++) CHECK(tune_on(all[i]) == (i >= 6));
        for (int i = 0; i < 6; i++) tune_drag(all[i], &m);
        tap_room(HRTF_ROOM_HALL, &m); hrtf_engine_get_params(&now); CHECK(memcmp(&was, &now, sizeof(was)) == 0);
        tune_drag(T_BASS, &m); tune_drag(T_WIDTH, &m); hrtf_engine_get_params(&now); CHECK(now.bass_db > 1.0f && now.width > 1.1f && now.treble_db == 0.0f && now.surround_db == -3.0f);
        shot(dir, "tune_stereo", &m);
        room_tuning_set_layout(&now, HRTF_LAYOUT_714); hrtf_engine_set_params(&now); run(3, &m); hrtf_engine_get_params(&p);
        CHECK(p.bass_db == 2.5f && p.width == 1.0f && shows("+2.5 dB"));
        for (int i = 0; i < 9; i++) CHECK(tune_on(all[i]));
        room_tuning_set_layout(&p, HRTF_LAYOUT_STEREO); hrtf_engine_set_params(&p); run(3, &m); hrtf_engine_get_params(&p); CHECK(p.bass_db == now.bass_db || p.bass_db > 1.0f);
        tap_text(ui_text(prefs.lang, T_RESET), &m); hrtf_engine_get_params(&p); CHECK(p.bass_db == 0.0f && p.width == 1.0f && p.surround_db == -3.0f);
        room_tuning_set_layout(&p, HRTF_LAYOUT_714); p.room = HRTF_ROOM_OFF; hrtf_engine_set_params(&p); run(3, &m);
        CHECK(!tune_on(T_AMBIENCE) && tune_on(T_HEAD));         // 沒有房間：只有殘響停用
        p.bypass = true; hrtf_engine_set_params(&p); run(3, &m); p.bypass = false; hrtf_engine_set_params(&p); run(3, &m); CHECK(!tune_on(T_AMBIENCE) && tune_on(T_HEAD));
        p.room = HRTF_ROOM_STUDIO; p.bypass = true; hrtf_engine_set_params(&p); run(3, &m);
    }
    ui_screen_show_page(2); shot(dir, "settings", &m);
    // 亮度：拖到兩端不超出範圍，換語言後保留
    {
        lv_area_t a;
        CHECK(shows(ui_text(prefs.lang, T_BRIGHTNESS)) && shows("80%"));
        lv_obj_update_layout(lv_screen_active());
        lv_obj_get_coords(find_text(lv_screen_active(), "80%"), &a);
        const int32_t y = a.y2 + 20, right = a.x2 - 14, left = lv_display_get_horizontal_resolution(d) - 16 - (rot & 1 ? 768 : 448) + 88;
        const int calls = s_calls;
        touch(left + (right - left) * 7 / 9, y, -(right - left) / 3, &m); CHECK(s_calls > calls && s_got.bright > 40 && s_got.bright < 65 && !shows("80%"));
        shot(dir, "bright_mid", &m);
        touch(left + (right - left) * (s_got.bright - 10) / 90, y, -400, &m); CHECK(s_got.bright == UI_BRIGHT_MIN && shows("10%"));
        touch(left, y, 760, &m); CHECK(s_got.bright == 100 && shows("100%"));
        CHECK(s_got.lang == prefs.lang && s_got.theme == prefs.theme && s_got.rot == prefs.rot && s_got.vis == prefs.vis);
        ui_prefs_t low = prefs; low.bright = 0;
        lv_obj_clean(lv_screen_active()); ui_screen_create(lv_screen_active(), &low); run(3, &m); CHECK(shows("10%"));       // 停留在設定頁，並修正過低的值
        lv_obj_clean(lv_screen_active()); ui_screen_create(lv_screen_active(), &prefs); run(3, &m); CHECK(shows("80%"));
    }
    // 輸出取樣率：回報選取的編號；由單鍵指令改變時按鈕跟著更新
    {
        const char *const title = ui_text(prefs.lang, T_OUT_RATE);
        const int calls = s_calls;
        CHECK(shows(ui_text(prefs.lang, T_AUTO)));
        // 直通時停用，按鈕仍顯示設定值；離開直通後恢復
        lv_obj_t *const rate = lv_obj_get_parent(find_text(lv_screen_active(), title));
        ui_model_t fixed = m;
        fixed.rate_setting = 10; run(2, &fixed);
        hrtf_engine_get_params(&p); CHECK(p.bypass && lv_obj_has_state(rate, LV_STATE_DISABLED) && shows("384 kHz"));
        tap_text(title, &fixed); CHECK(!bubble_open()); swipe_text(title, -60, &fixed); run(20, &fixed); CHECK(s_calls == calls && shows("384 kHz"));
        shot(dir, "settings_bypass", &fixed);
        p.bypass = false; hrtf_engine_set_params(&p); run(2, &m); CHECK(!lv_obj_has_state(rate, LV_STATE_DISABLED));
        tap_text(title, &m); CHECK(bubble_open());
        tap_text("384 kHz", &m); CHECK(s_calls == calls + 1 && s_got.out_rate == 10 && s_got.lang == prefs.lang && !bubble_open());
        ui_model_t r = m;
        r.rate_setting = 10; run(2, &r); CHECK(shows("384 kHz"));
        r.rate_setting = 3; run(2, &r); CHECK(shows("44.1 kHz") && s_calls == calls + 1);
        r.rate_setting = 0; run(2, &r); CHECK(shows(ui_text(prefs.lang, T_AUTO)) && !shows("44.1 kHz"));
        // 來源的 2 倍與 4 倍排在自動之後
        for (uint32_t i = 0; i < 2; i++) {
            tap_text(title, &r); CHECK(bubble_open());
            tap_text(ui_text(prefs.lang, T_RATE_X2 + i), &r); CHECK(s_got.out_rate == 1 + i && !bubble_open());
            r.rate_setting = (uint8_t)(1 + i); run(2, &r); CHECK(shows(ui_text(prefs.lang, T_RATE_X2 + i)) && !shows(ui_text(prefs.lang, T_AUTO)));
        }
        shot(dir, "settings_rate", &r);
        r.rate_setting = 0; run(2, &r); CHECK(shows(ui_text(prefs.lang, T_AUTO)));
    }
    // 數位增益：三個選項、預設原始；標題後的備註不可碰到右側的圓點；直通時停用
    {
        const char *const title = ui_text(prefs.lang, T_BOOST), *const orig = ui_text(prefs.lang, T_ORIGINAL);
        lv_obj_t *const tl = find_text(lv_screen_active(), title), *const b = lv_obj_get_parent(tl);
        lv_point_t sz;
        lv_text_get_size(&sz, title, lv_obj_get_style_text_font(tl, 0), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        CHECK(78 + sz.x + 10 < lv_obj_get_width(b) - 16 - 40);
        if (78 + sz.x + 10 >= lv_obj_get_width(b) - 16 - 40) printf("  備註太長：%d px\n", (int)sz.x);
        lv_area_t a, page;
        lv_obj_get_coords(b, &a); lv_obj_get_coords(lv_obj_get_parent(b), &page);
        CHECK(shows(orig) && !lv_obj_has_state(b, LV_STATE_DISABLED) && a.y2 <= page.y2);
        shot(dir, "settings_main", &m);
        tap_text(title, &m); CHECK(bubble_open()); shot(dir, "pick_boost", &m);
        const int calls = s_calls;
        tap_text("+3 dB", &m); CHECK(s_calls == calls + 1 && s_got.boost == 1 && s_got.out_rate == 0 && s_got.lang == prefs.lang && !bubble_open());
        ui_model_t g = m; g.boost_setting = 2; run(2, &g); CHECK(shows("+6 dB") && !shows("+3 dB"));
        shot(dir, "settings_boost", &g);
        p.bypass = true; hrtf_engine_set_params(&p); run(2, &g); CHECK(lv_obj_has_state(b, LV_STATE_DISABLED) && shows("+6 dB"));
        tap_text(title, &g); CHECK(!bubble_open()); swipe_text(title, -60, &g); run(20, &g); CHECK(s_calls == calls + 1);
        p.bypass = false; hrtf_engine_set_params(&p); run(2, &m); CHECK(!lv_obj_has_state(b, LV_STATE_DISABLED) && shows(orig));
        swipe_text(title, -60, &m); run(20, &m); CHECK(s_got.boost == 1); run(2, &m);
    }
    // USB 時脈配合：三個選項、預設每 1 ms；直通時仍可選；與旁邊的取樣率都不可超出頁面，標題不可碰到右側的圓點
    {
        const char *const title = ui_text(prefs.lang, T_SYNC);
        static const uint32_t both[2] = { T_SYNC, T_OUT_RATE };
        static const int32_t dots[2] = { UI_SYNCS, 11 };
        for (int i = 0; i < 2; i++) {
            lv_obj_t *const tl = find_text(lv_screen_active(), ui_text(prefs.lang, both[i])), *const b = lv_obj_get_parent(tl);
            lv_point_t sz;
            lv_area_t a, page;
            lv_text_get_size(&sz, ui_text(prefs.lang, both[i]), lv_obj_get_style_text_font(tl, 0), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            lv_obj_get_coords(b, &a); lv_obj_get_coords(lv_obj_get_parent(b), &page);
            const int32_t left = lv_area_get_width(&a) - 16 - lv_obj_get_width(lv_obj_get_child(b, -1)) - (78 + sz.x);
            CHECK(a.y2 <= page.y2 && a.x2 <= page.x2 && left >= 8);
            if (left < 8) printf("  標題太長：%s 剩 %d px (%d 個圓點)\n", ui_text(prefs.lang, both[i]), (int)left, (int)dots[i]);
        }
        const int calls = s_calls;
        CHECK(shows(ui_text(prefs.lang, T_SYNC_0)));
        tap_text(title, &m); CHECK(bubble_open()); shot(dir, "pick_sync", &m);
        tap_text(ui_text(prefs.lang, T_SYNC_0 + 2), &m); CHECK(s_calls == calls + 1 && s_got.sync == 2 && s_got.boost == 0 && s_got.lang == prefs.lang && !bubble_open());
        ui_model_t y = m; y.sync_setting = 1; run(2, &y); CHECK(shows(ui_text(prefs.lang, T_SYNC_0 + 1)) && !shows(ui_text(prefs.lang, T_SYNC_0)));    // 單鍵指令
        shot(dir, "settings_sync", &y);
        p.bypass = true; hrtf_engine_set_params(&p); run(2, &y); CHECK(!lv_obj_has_state(lv_obj_get_parent(find_text(lv_screen_active(), title)), LV_STATE_DISABLED));
        p.bypass = false; hrtf_engine_set_params(&p); run(2, &m); CHECK(shows(ui_text(prefs.lang, T_SYNC_0)));
    }
    // 設定頁的六個泡泡；開啟後點泡泡以外的地方關閉
    static const char *const prefs_shot[6] = { "pick_language", "pick_color", "pick_rotation", "pick_rate", "pick_boost", "pick_sync" };
    const uint32_t titles[6] = { T_LANGUAGE, T_COLOR, T_ROTATION, T_OUT_RATE, T_BOOST, T_SYNC };
    for (int i = 0; i < 6; i++) {
        tap_text(ui_text(prefs.lang, titles[i]), &m); shot(dir, prefs_shot[i], &m); CHECK(bubble_open());
        lv_area_t a;                    // 整個泡泡都在畫面內：標題在最上方，距離泡泡的上緣 12 px
        lv_obj_get_coords(find_text(lv_layer_top(), ui_text(prefs.lang, titles[i])), &a); CHECK(a.y1 >= 12 + 8 && a.x1 >= 0);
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
    // 立體聲直通：不使用演算法，也沒有 taps；右上角顯示來源與輸出的取樣率
    {
        const char *const stereo = ui_text(prefs.lang, T_STEREO);
        lv_obj_t *const alg = lv_obj_get_parent(find_text(lv_screen_active(), profile));
        CHECK(!lv_obj_has_state(alg, LV_STATE_DISABLED));
        hrtf_engine_get_params(&p); const uint8_t alg_was = p.profile;
        // 停用的按鈕：點一下不開泡泡，滑動不換項目
#define ALG_OFF(model) do { CHECK(lv_obj_has_state(alg, LV_STATE_DISABLED) && lv_obj_get_style_opa(alg, 0) == LV_OPA_40); \
            tap_text(profile, model); CHECK(!bubble_open()); swipe_text(profile, -60, model); swipe_text(profile, 60, model); swipe_text(profile, -60, model); \
            run(20, model); hrtf_engine_get_params(&p); CHECK(p.profile == alg_was && find_part(alg, ui_text(prefs.lang, T_PROFILE_0 + alg_was))); } while (0)
        tap_text(mode, &m); tap_text(stereo, &m); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_STEREO && !p.bypass);
        ui_screen_show_page(2); run(2, &m); CHECK(!lv_obj_has_state(lv_obj_get_parent(find_text(lv_screen_active(), ui_text(prefs.lang, T_OUT_RATE))), LV_STATE_DISABLED));      // 立體聲仍可強制輸出
        ui_screen_show_page(0); run(2, &m);
        ui_model_t s = m;
        s.rate = s.out_rate = 384000; s.taps = 0; s.limiter_db = 0; memset(s.in_peak + 2, 0, sizeof(s.in_peak) - 2 * sizeof(float));
        run(20, &s); CHECK(status_has("384 kHz / 2 ch") && !status_has("→"));
        ALG_OFF(&s);
        CHECK(find_part(lv_screen_active(), "DSP ") && !strstr(lv_label_get_text(find_part(lv_screen_active(), "DSP ")), "taps"));
        shot(dir, "stereo", &s);
        s.rate = 176400; s.out_rate = 352800; run(2, &s); CHECK(status_has("176.4 → 352.8 kHz / 2 ch") && status_gap() >= 32);      // 最寬的組合
        s.rate = 44100; s.out_rate = 384000; shot(dir, "stereo_convert", &s); CHECK(status_has("44.1 → 384 kHz / 2 ch"));
        swipe_text(mode, 60, &m); run(20, &m); hrtf_engine_get_params(&p); CHECK(p.bypass && p.layout == HRTF_LAYOUT_STEREO);         // BYPASS 沿用目前的來源
        ALG_OFF(&m); shot(dir, "bypass", &m);
        tap_text(mode, &m); tap_text("7.1.4", &m); run(5, &m); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_714 && !p.bypass && !lv_obj_has_state(alg, LV_STATE_DISABLED));
        tap_text(profile, &m); CHECK(bubble_open());             // 泡泡開著時改由序列埠切換模式：泡泡要收起
        p.bypass = true; hrtf_engine_set_params(&p); run(5, &m); CHECK(!bubble_open()); ALG_OFF(&m);
        p.bypass = false; hrtf_engine_set_params(&p); run(5, &m); tap_text(profile, &m); CHECK(bubble_open()); touch(2, 2, 2, &m); CHECK(!bubble_open());
    }
    tap_text(mode, &m); tap_text("AirPlay", &m); hrtf_engine_get_params(&p); CHECK(p.layout == HRTF_LAYOUT_AIRPLAY && !p.bypass);
    ui_model_t a = m;
    a.airplay = true; a.playing = false; a.rate = a.out_rate = a.scope_rate = 44100;
    memset(a.in_peak, 0, sizeof(a.in_peak)); memset(a.out_peak, 0, sizeof(a.out_peak));
    a.wifi = (wifi_info_t){ .state = WIFI_ST_SETUP, .ap_ssid = "HRTF-DAC-1A2B", .ap_pass = "k7mq2vxn4p", .ssid = "Example Home 2.4G", .ip = "192.168.1.123", .radio = "2.12.3" };
    a.can_control = false; shot(dir, "wifi_setup", &a);
    a.wifi.failed = true; shot(dir, "wifi_failed", &a);
    a.wifi.failed = false; a.wifi.state = WIFI_ST_CONNECTING; shot(dir, "wifi_connecting", &a);
    a.wifi.state = WIFI_ST_CONNECTED; shot(dir, "wifi_connected", &a);
    a.playing = true; memcpy(a.in_peak, m.in_peak, 2 * sizeof(float)); memcpy(a.out_peak, m.out_peak, sizeof(a.out_peak));
    s_ms += 9000; a.can_control = a.air_playing = true; shot(dir, "airplay", &a);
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
    c.playing = true; c.rate = c.out_rate = 44100; run(1, &c); CHECK(status_has("44.1 kHz / 12 ch")); CHECK(status_gap() >= 32);
    memset(c.in_peak + 2, 0, sizeof(c.in_peak) - 2 * sizeof(float));
    run(890, &c); CHECK(status_has("/ 12 ch")); run(20, &c); CHECK(status_has("/ 2 ch"));                  // 安靜 30 秒的聲道不再計入
    memset(c.in_peak, 0, sizeof(c.in_peak)); run(200, &c); CHECK(status_has("/ 2 ch"));                    // 全部安靜時維持
    c.in_peak[0] = 0.1f; run(1, &c); CHECK(status_has("/ 1 ch"));                                          // 換了內容
    c.playing = false; run(1, &c); CHECK(status_has("/ 12 ch"));
    c.playing = true; memset(c.in_peak, 0, sizeof(c.in_peak)); run(1, &c); CHECK(status_has("/ 12 ch"));   // 重新開始，還沒有聲音
    c.usb_mounted = false; shot(dir, "no_usb", &c); CHECK(!status_label());

    // 底部的狀態：兩排，數字改變時每一排的寬度都不變，也不會折行
    {
        static const struct { float drift, lim, load; uint32_t drop; } f[] = {
            { 0, 0, 41, 0 }, { 11.4f, -1.1f, 11, 1 }, { -238.0f, -8.8f, 48, 88 }, { -0.4f, -0.04f, 60, 9 }, { 5000, -30, 99, 1234 }, { -5000, -9.9f, 7, 11 },
        };
        static const char *const drift[] = { "+000", "+011", "-238", "+000", "+999", "-999" }, *const drop[] = { "00", "01", "88", "09", "99", "11" };
        int32_t w0[2] = { 0 }, x0 = 0;
        ui_model_t s = m;
        for (size_t i = 0; i < sizeof(f) / sizeof(f[0]); i++) {
            s.drift_ppm = f[i].drift; s.limiter_db = f[i].lim; s.load_pct = f[i].load; s.underruns = f[i].drop;
            run(31, &s);
            lv_obj_t *o = find_part(lv_screen_active(), "DSP ");
            CHECK(o != NULL);
            if (!o) break;
            const char *t = lv_label_get_text(o), *second = strchr(t, '\n');
            char want[64];
            CHECK(second && !strchr(second + 1, '\n'));
            if (!second) break;
            snprintf(want, sizeof(want), "%s ppm", drift[i]); CHECK(strstr(second, want) != NULL);
            CHECK(strcmp(t + strlen(t) - 2, drop[i]) == 0);
            char row[2][128];
            snprintf(row[0], sizeof(row[0]), "%.*s", (int)(second - t), t); snprintf(row[1], sizeof(row[1]), "%s", second + 1);
            const lv_font_t *font = lv_obj_get_style_text_font(o, 0);
            for (int k = 0; k < 2; k++) {
                lv_point_t size;
                lv_text_get_size(&size, row[k], font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
                const int32_t w = size.x;
                if (i == 0) w0[k] = w;
                CHECK(w == w0[k] && w <= lv_obj_get_width(o));
            }
            uint32_t letters = 0;
            for (const char *c = t; *c; c++) letters += (*c & 0xC0) != 0x80;
            lv_point_t at; lv_label_get_letter_pos(o, letters - 1U, &at);
            if (i == 0) x0 = at.x;
            CHECK(at.x == x0);
        }
        shot(dir, "foot", &s);
    }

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

    if (!engine) {
        printf("找不到 main/brir_data.bin，略過視覺化\n");
        return 0;
    }
    p.bypass = false; hrtf_engine_set_params(&p);
    ui_screen_show_page(0);
    for (uint8_t v = 1; v < VIS_COUNT; v++) {
        ui_prefs_t pv = prefs;
        pv.vis = v;
        lv_obj_clean(lv_screen_active());
        ui_screen_create(lv_screen_active(), &pv);
        for (int i = 0; i < 63; i++) { engine_feed(12); ui_screen_update(&m); s_ms += 33; lv_timer_handler(); }
        char q[512]; snprintf(q, sizeof(q), "%s/vis%u.raw", dir, v);
        FILE *f = fopen(q, "wb"); fwrite(s_fb, 1, sizeof(s_fb), f); fclose(f);

        // 大小聲變化、停止再繼續，並在中途更換聲道格式與 BYPASS
        ui_model_t w = m;
        int same = 0;
        for (int i = 0; i < 400; i++) {
            const bool sound = i / 60 % 4 != 3;
            for (int c = 0; c < (int)AUDIO_IN_CHANNELS; c++) {
                w.in_peak[c] = sound && (i < 200 || c < 2) ? powf(10.0f, (-14.0f + 8.0f * sinf((float)i * 0.9f + (float)c) + 5.0f * sinf((float)i * 2.3f)) / 20.0f) : 0.0f;
            }
            for (int c = 0; c < (int)AUDIO_OUT_CHANNELS; c++) w.out_peak[c] = 0.5f * w.in_peak[c];
            if (i == 260 || i == 300 || i == 340) {
                p.layout = i == 260 ? HRTF_LAYOUT_51 : HRTF_LAYOUT_714;
                p.bypass = i == 300;
                hrtf_engine_set_params(&p);
            }
            if (sound) engine_feed(12);
            run(1, &w);
            same += same_as_full(d, v);
        }
        CHECK(same == 400);
        printf("vis%u：%d / 400 個畫面與整個重畫相同\n", v, same);

        // 錄音帶與唱片：播放時轉動，停止後慢慢停下並不再重畫；播完一面、換向後仍正確
        if (v >= VIS_CASSETTE) {
            static uint32_t before[480 * 800];
            ui_model_t q = m;
            memset(q.in_peak, 0, sizeof(q.in_peak));
            run(60, &m); memcpy(before, s_fb, sizeof(s_fb)); run(1, &m); CHECK(memcmp(before, s_fb, sizeof(s_fb)) != 0);
            run(200, &q); memcpy(before, s_fb, sizeof(s_fb)); run(30, &q); CHECK(memcmp(before, s_fb, sizeof(s_fb)) == 0);
            run(60, &m); CHECK(memcmp(before, s_fb, sizeof(s_fb)) != 0);
            const ui_vis_data_t on = { .rate = 48000, .playing = true };
            same = 0;
            for (int i = 1; i <= 40000; i++) {                  // 約 67 分鐘
                s_ms += 100;
                ui_vis_update(&on);
                same += i % 1000 == 0 && same_as_full(d, v);
            }
            CHECK(same == 40);
        }
    }
    return s_bad != 0;
}
