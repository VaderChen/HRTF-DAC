#include "control.h"

#include <math.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "tusb.h"
#include "airplay.h"
#include "audio_input.h"
#include "audio_task.h"
#include "hrtf_engine.h"
#include "rate_conv.h"
#include "room_tuning.h"
#include "ui.h"
#include "ui_rotate.h"
#include "ui_text.h"
#include "usb_audio.h"

static const char *TAG = "ctrl";

#define NVS_NS          "hrtf"
#define NVS_KEY         "params"
#define NVS_KEY_UI      "ui"        // 由低位元組起：語言、配色、首頁視覺化、畫面方向
#define NVS_KEY_BRIGHT  "bright"    // 背光百分比
#define NVS_KEY_RATE    "outrate"   // 輸出取樣率，編號見 rate_to_nvs()
#define NVS_KEY_BOOST   "boost"     // 數位增益的編號
#define NVS_KEY_SYNC    "usbsync"   // usb_sync_t
#define SETTINGS_VER    9U          // 第 2 版沒有 height_db；第 3 版以前 7、8 號分別是舊的 Over-Ear 與 Over-Ear+；第 4 版以前沒有 rooms；
                                    // 第 5 版以前沒有立體聲模式，3 號是 AirPlay；第 6 版以前立體聲模式沒有自己的寬度與音調 (rooms 少一組)；
                                    // 第 8 版以前的 Profile 順序不同，也多了幾種 (見 control_load_settings)
#define SAVE_DELAY_US   3000000     // 最後一次調整 3 秒後才寫入，避免拖動滑桿時反覆抹寫
#define SAVE_FORCE_US   30000000    // 寫入 Flash 會暫停 CPU：播放中先等待，最長延後 30 秒

typedef struct {
    uint32_t      version;
    hrtf_params_t p;
    room_tuning_t rooms[ROOM_TUNING_SETS];
} settings_t;

static hrtf_params_t s_saved;
static room_tuning_t s_saved_rooms[ROOM_TUNING_SETS];
static _Atomic uint32_t s_ui = UI_THEME_DEFAULT << 8;
static uint32_t      s_ui_saved;
static _Atomic uint8_t s_bright = UI_BRIGHT_DEFAULT;
static uint8_t       s_bright_saved = UI_BRIGHT_DEFAULT;
static _Atomic uint8_t s_out_rate;
static uint8_t       s_out_rate_saved;
static _Atomic uint8_t s_boost;
static uint8_t       s_boost_saved;
static uint8_t       s_sync_saved;
_Static_assert(UI_SYNCS == USB_SYNC_COUNT, "the settings page lists every usb_sync_t");
static float         s_core_load[2];

void control_get_ui_prefs(uint8_t *lang, uint8_t *theme, uint8_t *vis, uint8_t *rot)
{
    const uint32_t v = atomic_load(&s_ui);
    *lang = (uint8_t)v;
    *theme = (uint8_t)(v >> 8);
    *vis = (uint8_t)(v >> 16);
    *rot = (uint8_t)(v >> 24) % UI_ROTATIONS;
}

void control_set_ui_prefs(uint8_t lang, uint8_t theme, uint8_t vis, uint8_t rot)
{
    atomic_store(&s_ui, (uint32_t)rot << 24 | (uint32_t)vis << 16 | (uint32_t)theme << 8 | lang);
}

uint8_t control_get_brightness(void) { return atomic_load(&s_bright); }

void control_set_brightness(uint8_t pct)
{
    atomic_store(&s_bright, pct < UI_BRIGHT_MIN ? UI_BRIGHT_MIN : pct > 100U ? 100U : pct);
}

uint8_t control_get_output_rate(void) { return atomic_load(&s_out_rate); }

void control_set_output_rate(uint8_t i)
{
    i = i < RC_OUT_SETTINGS ? i : 0U;
    atomic_store(&s_out_rate, i);
    audio_task_set_output_rate(i);
}

// 存檔的編號沿用舊版：0 = 自動，1 ~ 8 = rc_rates[]；後來加入的 2 倍、4 倍接在最後 (9、10)
static uint8_t rate_to_nvs(uint8_t i)
{
    return (uint8_t)(i == 0U ? 0U : i < RC_OUT_FIXED ? RC_RATES + i : i - RC_OUT_FIXED + 1U);
}

static uint8_t rate_from_nvs(uint8_t v)
{
    return (uint8_t)(v == 0U || v >= RC_OUT_SETTINGS ? 0U : v <= RC_RATES ? v + RC_OUT_FIXED - 1U : v - RC_RATES);
}

uint8_t control_get_boost(void) { return atomic_load(&s_boost); }

void control_set_boost(uint8_t i)
{
    i = i < UI_BOOSTS ? i : 0U;
    atomic_store(&s_boost, i);
    hrtf_engine_set_boost(3.0f * (float)i);
}

static bool last_run_crashed(void)
{
    switch (esp_reset_reason()) {
        case ESP_RST_PANIC: case ESP_RST_INT_WDT: case ESP_RST_TASK_WDT: case ESP_RST_WDT: case ESP_RST_BROWNOUT: return true;
        default: return false;
    }
}

void control_load_settings(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    hrtf_params_t p;
    hrtf_params_default(&p);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        settings_t s;
        size_t len = sizeof(s);
        memset(&s, 0, sizeof(s));           // 舊版較短，缺少的欄位為 0
        if (nvs_get_blob(h, NVS_KEY, &s, &len) == ESP_OK &&
            ((len == sizeof(s) && s.version >= 7U && s.version <= SETTINGS_VER) || (len == offsetof(settings_t, rooms) + HRTF_ROOM_COUNT * sizeof(room_tuning_t) && (s.version == 6U || s.version == 5U)) || (len == offsetof(settings_t, rooms) && (s.version == 4U || s.version == 3U)) ||
             (len == offsetof(settings_t, p.height_db) && s.version == 2U))) {
            p = s.p;
            if (s.version >= 5U) {
                if (s.version < 7U) {
                    room_tuning_default(ROOM_TUNING_STEREO, &s.rooms[ROOM_TUNING_STEREO]);
                }
                room_tuning_import(s.rooms);
            }
            if (s.version < 9U) {               // 舊的編號；移除的 HD Std、Spherical 改用 Natural，HD Large 改用同一副耳廓的 Large Ear
                static const uint8_t v7[] = { HRTF_PROFILE_NATURAL, HRTF_PROFILE_MUSIC, HRTF_PROFILE_ORIGINAL, HRTF_PROFILE_LARGE_EAR, HRTF_PROFILE_NATURAL,
                                              HRTF_PROFILE_LARGE_EAR, HRTF_PROFILE_NATURAL, HRTF_PROFILE_OVER_EAR, HRTF_PROFILE_OVER_EAR };
                static const uint8_t v8[] = { HRTF_PROFILE_NATURAL, HRTF_PROFILE_MUSIC, HRTF_PROFILE_ORIGINAL, HRTF_PROFILE_LARGE_EAR, HRTF_PROFILE_NATURAL,
                                              HRTF_PROFILE_NATURAL, HRTF_PROFILE_OVER_EAR, HRTF_PROFILE_KU100 };
                const uint8_t *const map = s.version == 8U ? v8 : v7;
                p.profile = p.profile < (s.version == 8U ? sizeof(v8) : sizeof(v7)) ? map[p.profile] : HRTF_PROFILE_NATURAL;
            }
            if (s.version < 6U && p.layout == 3U) {
                p.layout = HRTF_LAYOUT_AIRPLAY;
            }
            if (s.version == 6U && p.layout == HRTF_LAYOUT_STEREO) {    // 當時存的是房間的值
                p.layout = HRTF_LAYOUT_51;
                room_tuning_set_layout(&p, HRTF_LAYOUT_STEREO);
            }
            p.bypass = false;               // A/B 比較用的暫時狀態，開機一律回到 HRTF
            p.volume_db = 0.0f;             // 音量與電腦共用，由電腦記住
            if (p.layout == HRTF_LAYOUT_AIRPLAY && last_run_crashed()) {
                p.layout = HRTF_LAYOUT_51;  // 開機就啟動 AirPlay 時若當機，先回到 USB，避免反覆重新開機
            }
        }
        uint32_t ui;
        if (nvs_get_u32(h, NVS_KEY_UI, &ui) == ESP_OK) {
            atomic_store(&s_ui, ui);
            s_ui_saved = ui;
        }
        uint8_t bright;
        if (nvs_get_u8(h, NVS_KEY_BRIGHT, &bright) == ESP_OK) {
            control_set_brightness(bright);
            s_bright_saved = control_get_brightness();
        }
        uint8_t rate;
        if (nvs_get_u8(h, NVS_KEY_RATE, &rate) == ESP_OK) {
            control_set_output_rate(rate_from_nvs(rate));
            s_out_rate_saved = control_get_output_rate();
        }
        uint8_t boost;
        if (nvs_get_u8(h, NVS_KEY_BOOST, &boost) == ESP_OK) {
            control_set_boost(boost);
            s_boost_saved = control_get_boost();
        }
        uint8_t sync;
        if (nvs_get_u8(h, NVS_KEY_SYNC, &sync) == ESP_OK) {
            usb_audio_set_sync_setting(sync);
            s_sync_saved = usb_audio_get_sync_setting();
        }
        nvs_close(h);
    }
    hrtf_params_clamp(&p);
    hrtf_engine_set_params(&p);
    s_saved = p;
    room_tuning_export(s_saved_rooms);
}

static void save_settings(const hrtf_params_t *p, const room_tuning_t rooms[ROOM_TUNING_SETS])
{
    settings_t s;
    memset(&s, 0, sizeof(s));
    s.version = SETTINGS_VER;
    s.p = *p;
    memcpy(s.rooms, rooms, sizeof(s.rooms));
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, NVS_KEY, &s, sizeof(s)) == ESP_OK && nvs_commit(h) == ESP_OK) {
            ESP_LOGI(TAG, "settings saved");
        }
        nvs_close(h);
    }
}

static void save_ui(uint32_t v, uint8_t bright, uint8_t rate, uint8_t boost, uint8_t sync)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_u32(h, NVS_KEY_UI, v) == ESP_OK && nvs_set_u8(h, NVS_KEY_BRIGHT, bright) == ESP_OK &&
            nvs_set_u8(h, NVS_KEY_RATE, rate_to_nvs(rate)) == ESP_OK && nvs_set_u8(h, NVS_KEY_BOOST, boost) == ESP_OK &&
            nvs_set_u8(h, NVS_KEY_SYNC, sync) == ESP_OK && nvs_commit(h) == ESP_OK) {
            ESP_LOGI(TAG, "display and output settings saved");
        }
        nvs_close(h);
    }
}

static bool params_equal(const hrtf_params_t *a, const hrtf_params_t *b)
{
    return a->layout == b->layout && a->profile == b->profile && a->room == b->room && a->bypass == b->bypass && a->ambience == b->ambience &&
           a->head_cm == b->head_cm && a->width == b->width && a->center_db == b->center_db &&
           a->surround_db == b->surround_db && a->lfe_db == b->lfe_db && a->bass_db == b->bass_db &&
           a->treble_db == b->treble_db && a->volume_db == b->volume_db && a->height_db == b->height_db;
}

// =============================================================================
// 指令列：UART0 (USB TO UART 埠) 與 USB CDC (USB 埠) 內容相同
// =============================================================================
static vprintf_like_t s_uart_vprintf;

static void cdc_write(const char *s, size_t n)
{
    if (tud_cdc_connected() && tud_cdc_write_available() >= n) {
        tud_cdc_write(s, n);
        tud_cdc_write_flush();
    }
}

static int log_vprintf(const char *fmt, va_list ap)
{
    char buf[256];
    va_list cp;
    va_copy(cp, ap);
    const int n = vsnprintf(buf, sizeof(buf), fmt, cp);
    va_end(cp);
    if (n > 0) {
        cdc_write(buf, (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1U);
    }
    return s_uart_vprintf(fmt, ap);
}

__attribute__((format(printf, 1, 2))) static void out(const char *fmt, ...)
{
    char buf[320];
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) {
        fputs(buf, stdout);
        fflush(stdout);
        cdc_write(buf, (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1U);
    }
}

static void print_help(void)
{
    out("\r\n=== ESP32-P4 HRTF DAC ===\r\n"
        " h help   i status   t self-test   0 defaults   o rotate screen   R reboot\r\n"
        " m 5.1/7.1/7.1.4/bypass/stereo/AirPlay   f output sample rate   g digital gain   p input peaks   b bypass on/off   v next profile   n next room   +/- volume\r\n"
        " , previous track   / play or pause   . next track   y USB clock sync\r\n");
    out(" e/E ambience   k/K head size   w/W width   c/C center   s/S surround\r\n"
        " l/L LFE   d/D bass   x/X treble      u/U front height   (lower case = down, upper case = up)\r\n");
}

static void print_params(const hrtf_params_t *p)
{
    out("[%s %s] profile=%s room=%s ambience=%.0f%% head=%.1fcm width=%.0f%%\r\n",
        hrtf_layout_name(p->layout), p->bypass ? "BYPASS" : p->layout == HRTF_LAYOUT_STEREO ? "direct" : "HRTF", hrtf_profile_name(p->profile), hrtf_room_name(p->room),
        p->ambience * 100.0f, p->head_cm, p->width * 100.0f);
    out("  center=%+.1f surround=%+.1f LFE=%+.1f bass=%+.1f treble=%+.1f front height=%+.1f dB\r\n",
        p->center_db, p->surround_db, p->lfe_db, p->bass_db, p->treble_db, p->height_db);
}

// 內部記憶體中 DMA 可用的部分；另有約 38 KB 的 LP RAM 與 SPM 也屬於內部記憶體，但不能給 DMA 使用
#define DMA_RAM (MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA)

static void print_status(void)
{
    audio_status_t a;
    usb_audio_status_t u;
    hrtf_params_t p;
    audio_task_get_status(&a, true);
    usb_audio_get_status(&u);
    hrtf_engine_get_params(&p);
    print_params(&p);
    out("  USB: %s %s, %u Hz, volume %+.1f dB%s (sent %u, read %u), packets=%u bad=%u\r\n",
        u.switching ? "switching" : u.mounted ? (u.high_speed ? "High-Speed" : "Full-Speed (no audio)") : "not connected",
        u.streaming ? "streaming" : "idle", (unsigned)u.rate, u.volume_db, u.mute ? " (mute)" : "",
        (unsigned)u.vol_sent, (unsigned)u.vol_read,
        (unsigned)u.packets, (unsigned)u.bad_packets);
    usb_timing_t t;
    usb_audio_get_timing(&t);
    out("  USB timing (%s): gap 1..8+ =", usb_audio_sync_name(usb_audio_sync()));
    for (uint32_t i = 1; i <= USB_GAP_MAX; i++) out(" %u", (unsigned)t.gap[i]);
    out(" (0: %u) | late=%u empty=%u frames=%u | phase 0..7 =", (unsigned)t.gap[0], (unsigned)t.late, (unsigned)t.empty, (unsigned)t.frames);
    for (uint32_t i = 0; i < 8U; i++) out(" %u", (unsigned)t.phase[i]);
    out("\r\n");
    static const char *const multiple[RC_OUT_FIXED] = { "auto", "2x source", "4x source" };
    const uint8_t rate = control_get_output_rate();
    out("  DSP: load=%.1f%% peak=%.1f%% max_taps=%u | drift=%+.0f ppm level=%.0f underrun=%u overrun=%u\r\n"
        "  I2S: %u -> %u Hz (setting: %s%s), digital gain +%u dB%s, %s%s, late buffers=%u, longest gap=%.1f ms (limit %.1f)\r\n",
        a.load_avg, a.load_peak, (unsigned)a.max_taps, a.drift_ppm, a.level, (unsigned)a.underruns, (unsigned)a.overruns,
        (unsigned)a.rate, (unsigned)a.out_rate, rate < RC_OUT_FIXED ? multiple[rate] : "fixed", rate && p.bypass ? ", not used in bypass" : "",
        control_get_boost() * 3U, control_get_boost() && p.bypass ? " (not used in bypass)" : "",
        a.host_clock ? "source follows our clock" : "resampling to our clock", a.exact ? ", bit-exact" : "", (unsigned)a.dma_late, a.gap_max_ms, a.buffer_ms);
    char air[320];
    if (airplay_describe(air, sizeof(air))) {
        out("%s", air);
    }
    out("  CPU: core 0 %.0f%%, core 1 %.0f%% | screen: uneven frames=%u\r\n", s_core_load[0], s_core_load[1], (unsigned)ui_get_uneven_frames());
    out("  RAM: internal free=%u min=%u largest=%u, PSRAM free=%u | up %u s\r\n",
        (unsigned)heap_caps_get_free_size(DMA_RAM), (unsigned)heap_caps_get_minimum_free_size(DMA_RAM),
        (unsigned)heap_caps_get_largest_free_block(DMA_RAM),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)(esp_timer_get_time() / 1000000));
}

// 上次查詢以來各輸入聲道的最大峰值：確認電腦實際送出哪些聲道
static void print_input_peaks(void)
{
    static const char *const names[AUDIO_IN_CHANNELS] = { "FL", "FR", "FC", "LFE", "SL", "SR", "BL", "BR", "TFL", "TFR", "TBL", "TBR" };
    float pk[AUDIO_IN_CHANNELS];
    const uint8_t layout = audio_input_layout();
    hrtf_engine_read_input_hold(pk);
    out("input peak dBFS (%s):", hrtf_layout_name(layout));
    for (uint32_t c = 0; c < hrtf_layout_channels(layout); c++) {
        if (pk[c] > 0.0f) out(" %s=%.1f", names[c], 20.0f * log10f(pk[c]));
        else              out(" %s=silent", names[c]);
    }
    out("\r\n");
}

static void handle_key(char c)
{
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    switch (c) {
        case 'h': case '?': print_help(); return;
        case 'i': print_status(); return;
        case 't': audio_task_selftest(); out("self-test: FL FR FC LFE SL SR (BL BR) (TFL TFR TBL TBR)\r\n"); return;
        case 'p': print_input_peaks(); return;
        case 'o': {                                     // 觸控對不上時也能轉回來
            uint8_t lang, theme, vis, rot;
            control_get_ui_prefs(&lang, &theme, &vis, &rot);
            rot = (uint8_t)((rot + 1U) % UI_ROTATIONS);
            control_set_ui_prefs(lang, theme, vis, rot);
            out("screen rotation %u\r\n", rot * 90U);
            return;
        }
        case ',': case '/': case '.':
            audio_input_media_key(c == ',' ? MEDIA_PREV : c == '.' ? MEDIA_NEXT : MEDIA_PLAY_PAUSE);
            out(audio_input_can_control() ? "media key sent\r\n" : "no player to control\r\n");
            return;
        case 'y': {
            const uint8_t next = (uint8_t)((usb_audio_get_sync_setting() + 1U) % USB_SYNC_COUNT);
            usb_audio_set_sync_setting(next);
            out("USB clock sync: %s, reconnecting\r\n", usb_audio_sync_name(next));
            return;
        }
        case 'R': out("reboot\r\n"); vTaskDelay(pdMS_TO_TICKS(100)); esp_restart(); return;
        case '0': hrtf_params_default(&p); room_tuning_reset_all(); break;
        case 'b': p.bypass = !p.bypass; break;
        case 'm':                                       // 5.1 -> 7.1 -> 7.1.4 -> BYPASS -> 立體聲 -> AirPlay -> 5.1
            if (p.layout == HRTF_LAYOUT_AIRPLAY)        { p.bypass = false; room_tuning_set_layout(&p, HRTF_LAYOUT_51); }
            else if (p.layout == HRTF_LAYOUT_STEREO)    { p.bypass = false; room_tuning_set_layout(&p, HRTF_LAYOUT_AIRPLAY); }
            else if (p.bypass)                          { p.bypass = false; room_tuning_set_layout(&p, HRTF_LAYOUT_STEREO); }
            else if (p.layout < HRTF_LAYOUT_714)        { p.layout++; }
            else                                        { p.bypass = true; }
            break;
        case 'f': {
            const uint8_t next = (uint8_t)((control_get_output_rate() + 1U) % RC_OUT_SETTINGS);
            control_set_output_rate(next);
            if (next >= RC_OUT_FIXED) out("output sample rate: %u Hz\r\n", (unsigned)rc_rates[next - RC_OUT_FIXED]);
            else if (next)            out("output sample rate: %ux the source\r\n", 1U << next);
            else                      out("output sample rate: same as the source\r\n");
            return;
        }
        case 'g': {
            const uint8_t next = (uint8_t)((control_get_boost() + 1U) % UI_BOOSTS);
            control_set_boost(next);
            out("digital gain: +%u dB\r\n", next * 3U);
            return;
        }
        case 'v': p.profile = (uint8_t)((p.profile + 1U) % HRTF_PROFILE_COUNT); break;
        case 'n': room_tuning_select(&p, (p.room + 1U) % HRTF_ROOM_COUNT); break;
        case '+': case '=': case '-': {
            bool mute;
            audio_input_set_volume(audio_input_get_volume(&mute) + (c == '-' ? -2.0f : 2.0f));
            out("volume %+.1f dB\r\n", audio_input_get_volume(&mute));
            return;
        }
        case 'e': p.ambience -= 0.1f; break;
        case 'E': p.ambience += 0.1f; break;
        case 'k': p.head_cm -= 0.5f; break;
        case 'K': p.head_cm += 0.5f; break;
        case 'u': p.height_db -= 1.0f; break;
        case 'U': p.height_db += 1.0f; break;
        case 'w': p.width -= 0.05f; break;
        case 'W': p.width += 0.05f; break;
        case 'c': p.center_db -= 1.0f; break;
        case 'C': p.center_db += 1.0f; break;
        case 's': p.surround_db -= 1.0f; break;
        case 'S': p.surround_db += 1.0f; break;
        case 'l': p.lfe_db -= 1.0f; break;
        case 'L': p.lfe_db += 1.0f; break;
        case 'd': p.bass_db -= 1.0f; break;
        case 'D': p.bass_db += 1.0f; break;
        case 'x': p.treble_db -= 1.0f; break;
        case 'X': p.treble_db += 1.0f; break;
        default: return;
    }
    hrtf_params_clamp(&p);
    hrtf_engine_set_params(&p);
    print_params(&p);
}

// 每秒計算一次兩個核心的使用率
static void measure_cores(void)
{
    static uint32_t idle0[2];
    static int64_t t0;
    const int64_t t = esp_timer_get_time();
    if (t - t0 < 1000000) {
        return;
    }
    for (int c = 0; c < 2; c++) {
        const uint32_t idle = (uint32_t)ulTaskGetIdleRunTimeCounterForCore(c);
        s_core_load[c] = fmaxf(100.0f * (1.0f - (float)(idle - idle0[c]) / (float)(t - t0)), 0.0f);
        idle0[c] = idle;
    }
    t0 = t;
}

static void control_task(void *arg)
{
    (void)arg;
    const uart_port_t uart = (uart_port_t)CONFIG_ESP_CONSOLE_UART_NUM;
    const bool uart_ok = uart_driver_install(uart, 256, 0, 0, NULL, 0) == ESP_OK;
    s_uart_vprintf = esp_log_set_vprintf(log_vprintf);
    hrtf_params_t last = s_saved;
    uint32_t last_ui = s_ui_saved;
    uint8_t last_bright = s_bright_saved, last_rate = s_out_rate_saved, last_boost = s_boost_saved, last_sync = s_sync_saved;
    int64_t changed = 0;

    for (;;) {
        uint8_t c;
        while (uart_ok && uart_read_bytes(uart, &c, 1, 0) == 1) {
            handle_key((char)c);
        }
        while (tud_cdc_available() && tud_cdc_read(&c, 1) == 1) {
            handle_key((char)c);
        }

        for (int i = 0; hrtf_engine_service() && i < 40; i++) {     // 換組期間加快輪詢，約 30 ms 完成
            vTaskDelay(pdMS_TO_TICKS(3));
        }

        hrtf_params_t p;
        hrtf_engine_get_params(&p);
        audio_input_poll(p.layout);
        measure_cores();
        const uint32_t ui = atomic_load(&s_ui);
        const uint8_t bright = control_get_brightness(), rate = control_get_output_rate(), boost = control_get_boost(), sync = usb_audio_get_sync_setting();
        if (!params_equal(&p, &last) || ui != last_ui || bright != last_bright || rate != last_rate || boost != last_boost || sync != last_sync) {
            last = p;
            last_ui = ui;
            last_bright = bright;
            last_rate = rate;
            last_boost = boost;
            last_sync = sync;
            changed = esp_timer_get_time();
        }
        const int64_t age = changed ? esp_timer_get_time() - changed : 0;
        if (age > SAVE_FORCE_US || (age > SAVE_DELAY_US && !audio_input_streaming())) {
            changed = 0;
            room_tuning_t rooms[ROOM_TUNING_SETS];
            room_tuning_export(rooms);          // 改了某個房間又換回原來的房間時，只有這張表不同
            if (!params_equal(&p, &s_saved) || memcmp(rooms, s_saved_rooms, sizeof(rooms)) != 0) {
                save_settings(&p, rooms);
                s_saved = p;
                memcpy(s_saved_rooms, rooms, sizeof(rooms));
            }
            if (ui != s_ui_saved || bright != s_bright_saved || rate != s_out_rate_saved || boost != s_boost_saved || sync != s_sync_saved) {
                save_ui(ui, bright, rate, boost, sync);
                s_ui_saved = ui;
                s_bright_saved = bright;
                s_out_rate_saved = rate;
                s_boost_saved = boost;
                s_sync_saved = sync;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void control_start(void)
{
    xTaskCreatePinnedToCore(control_task, "ctrl", CTRL_TASK_STACK_SIZE, NULL, CTRL_TASK_PRIORITY, NULL, CTRL_TASK_CORE);
}
