#include "control.h"

#include <math.h>
#include <stdatomic.h>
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
#include "audio_task.h"
#include "hrtf_engine.h"
#include "usb_audio.h"

static const char *TAG = "ctrl";

#define NVS_NS          "hrtf"
#define NVS_KEY         "params"
#define NVS_KEY_UI      "ui"        // 由低位元組起：語言、配色、首頁視覺化
#define SETTINGS_VER    2U
#define SAVE_DELAY_US   3000000     // 最後一次調整 3 秒後才寫入，避免拖動滑桿時反覆抹寫
#define SAVE_FORCE_US   30000000    // 寫入 Flash 會暫停 CPU：播放中先等待，最長延後 30 秒

typedef struct {
    uint32_t      version;
    hrtf_params_t p;
} settings_t;

static hrtf_params_t s_saved;
static _Atomic uint32_t s_ui;
static uint32_t      s_ui_saved;

void control_get_ui_prefs(uint8_t *lang, uint8_t *theme, uint8_t *vis)
{
    const uint32_t v = atomic_load(&s_ui);
    *lang = (uint8_t)v;
    *theme = (uint8_t)(v >> 8);
    *vis = (uint8_t)(v >> 16);
}

void control_set_ui_prefs(uint8_t lang, uint8_t theme, uint8_t vis)
{
    atomic_store(&s_ui, (uint32_t)vis << 16 | (uint32_t)theme << 8 | lang);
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
        if (nvs_get_blob(h, NVS_KEY, &s, &len) == ESP_OK && len == sizeof(s) && s.version == SETTINGS_VER) {
            p = s.p;
            p.bypass = false;               // A/B 比較用的暫時狀態，開機一律回到 HRTF
            p.volume_db = 0.0f;             // 音量與電腦共用，由電腦記住
        }
        uint32_t ui;
        if (nvs_get_u32(h, NVS_KEY_UI, &ui) == ESP_OK) {
            atomic_store(&s_ui, ui);
            s_ui_saved = ui;
        }
        nvs_close(h);
    }
    hrtf_params_clamp(&p);
    hrtf_engine_set_params(&p);
    s_saved = p;
}

static void save_settings(const hrtf_params_t *p)
{
    settings_t s;
    memset(&s, 0, sizeof(s));
    s.version = SETTINGS_VER;
    s.p = *p;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, NVS_KEY, &s, sizeof(s)) == ESP_OK && nvs_commit(h) == ESP_OK) {
            ESP_LOGI(TAG, "settings saved");
        }
        nvs_close(h);
    }
}

static void save_ui(uint32_t v)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_u32(h, NVS_KEY_UI, v) == ESP_OK && nvs_commit(h) == ESP_OK) {
            ESP_LOGI(TAG, "display settings saved");
        }
        nvs_close(h);
    }
}

static bool params_equal(const hrtf_params_t *a, const hrtf_params_t *b)
{
    return a->layout == b->layout && a->profile == b->profile && a->room == b->room && a->bypass == b->bypass && a->ambience == b->ambience &&
           a->head_cm == b->head_cm && a->width == b->width && a->center_db == b->center_db &&
           a->surround_db == b->surround_db && a->lfe_db == b->lfe_db && a->bass_db == b->bass_db &&
           a->treble_db == b->treble_db && a->volume_db == b->volume_db;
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
        " h help   i status   t self-test   0 defaults   R reboot\r\n"
        " m 5.1/7.1/7.1.4/bypass   p input peaks   b bypass on/off   v next profile   n next room   +/- volume\r\n");
    out(" e/E ambience   k/K head size   w/W width   c/C center   s/S surround\r\n"
        " l/L LFE   d/D bass   x/X treble      (lower case = down, upper case = up)\r\n");
}

static void print_params(const hrtf_params_t *p)
{
    out("[%s %s] profile=%s room=%s ambience=%.0f%% head=%.1fcm width=%.0f%%\r\n",
        hrtf_layout_name(p->layout), p->bypass ? "BYPASS" : "HRTF", hrtf_profile_name(p->profile), hrtf_room_name(p->room),
        p->ambience * 100.0f, p->head_cm, p->width * 100.0f);
    out("  center=%+.1f surround=%+.1f LFE=%+.1f bass=%+.1f treble=%+.1f dB\r\n",
        p->center_db, p->surround_db, p->lfe_db, p->bass_db, p->treble_db);
}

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
    out("  DSP: load=%.1f%% peak=%.1f%% max_taps=%u | drift=%+.0f ppm level=%.0f underrun=%u overrun=%u\r\n"
        "  I2S: late buffers=%u, longest gap=%.1f ms (limit 10.7)\r\n",
        a.load_avg, a.load_peak, (unsigned)a.max_taps, a.drift_ppm, a.level, (unsigned)a.underruns, (unsigned)a.overruns,
        (unsigned)a.dma_late, a.gap_max_ms);
    out("  RAM: internal free=%u largest=%u, PSRAM free=%u | up %u s\r\n",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL), (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)(esp_timer_get_time() / 1000000));
}

// 上次查詢以來各輸入聲道的最大峰值：確認電腦實際送出哪些聲道
static void print_input_peaks(void)
{
    static const char *const names[AUDIO_IN_CHANNELS] = { "FL", "FR", "FC", "LFE", "SL", "SR", "BL", "BR", "TFL", "TFR", "TBL", "TBR" };
    float pk[AUDIO_IN_CHANNELS];
    const uint8_t layout = usb_audio_layout();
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
        case 'R': out("reboot\r\n"); vTaskDelay(pdMS_TO_TICKS(100)); esp_restart(); return;
        case '0': hrtf_params_default(&p); break;
        case 'b': p.bypass = !p.bypass; break;
        case 'm':                                       // 5.1 -> 7.1 -> 7.1.4 -> BYPASS -> 5.1
            if (p.bypass)                           { p.bypass = false; p.layout = HRTF_LAYOUT_51; }
            else if (p.layout + 1U < HRTF_LAYOUT_COUNT) { p.layout++; }
            else                                    { p.bypass = true; }
            break;
        case 'v': p.profile = (uint8_t)((p.profile + 1U) % HRTF_PROFILE_COUNT); break;
        case 'n': p.room = (uint8_t)((p.room + 1U) % HRTF_ROOM_COUNT); break;
        case '+': case '=': case '-': {
            usb_audio_status_t u;
            usb_audio_get_status(&u);
            usb_audio_set_volume(u.volume_db + (c == '-' ? -2.0f : 2.0f));
            usb_audio_get_status(&u);
            out("volume %+.1f dB\r\n", u.volume_db);
            return;
        }
        case 'e': p.ambience -= 0.1f; break;
        case 'E': p.ambience += 0.1f; break;
        case 'k': p.head_cm -= 0.5f; break;
        case 'K': p.head_cm += 0.5f; break;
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

static void control_task(void *arg)
{
    (void)arg;
    const uart_port_t uart = (uart_port_t)CONFIG_ESP_CONSOLE_UART_NUM;
    const bool uart_ok = uart_driver_install(uart, 256, 0, 0, NULL, 0) == ESP_OK;
    s_uart_vprintf = esp_log_set_vprintf(log_vprintf);
    hrtf_params_t last = s_saved;
    uint32_t last_ui = s_ui_saved;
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
        usb_audio_poll_layout(p.layout);
        const uint32_t ui = atomic_load(&s_ui);
        if (!params_equal(&p, &last) || ui != last_ui) {
            last = p;
            last_ui = ui;
            changed = esp_timer_get_time();
        }
        const int64_t age = changed ? esp_timer_get_time() - changed : 0;
        if (age > SAVE_FORCE_US || (age > SAVE_DELAY_US && !usb_audio_streaming())) {
            changed = 0;
            if (!params_equal(&p, &s_saved)) {
                save_settings(&p);
                s_saved = p;
            }
            if (ui != s_ui_saved) {
                save_ui(ui);
                s_ui_saved = ui;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void control_start(void)
{
    xTaskCreatePinnedToCore(control_task, "ctrl", CTRL_TASK_STACK_SIZE, NULL, CTRL_TASK_PRIORITY, NULL, CTRL_TASK_CORE);
}
