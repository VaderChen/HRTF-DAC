#include "oled_ui.h"
#include "app_config.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_log.h"

static const char *TAG = "OLED_UI";

#define OLED_W      128
#define OLED_H      64
#define OLED_PAGES  (OLED_H / 8)

// 連續 flush 失敗次數達此值即判定 OLED 已斷線，交由 UI 任務重新偵測
#define OLED_FLUSH_FAIL_LIMIT   3

static i2c_master_bus_handle_t s_i2c_bus = NULL;
static i2c_master_dev_handle_t s_oled_dev = NULL;
static SemaphoreHandle_t s_lock = NULL;      // 保護 I2C 匯流排 (UI 任務 render 與 CDC 'i' 掃描互斥)
static bool    s_oled_ready = false;
static uint8_t s_oled_addr  = 0;
static bool    s_pins_swapped = false;        // true = 偵測到 SDA/SCL 接反並已自動交換
static uint8_t s_flush_fail_cnt = 0;

// 最近一次腳位外部上拉偵測結果 (OLED 模組板載上拉 + 已上電 -> true)
static bool    s_sda_pullup = false;
static bool    s_scl_pullup = false;
static bool    s_diag_logged = false;
static bool    s_last_sda_pullup = false;
static bool    s_last_scl_pullup = false;

// 1 KB 單色幀緩衝區 (8 pages x 128 columns)
static uint8_t s_fb[OLED_PAGES][OLED_W];

// VU 表平滑衰減與峰值保持 (Peak Hold) 狀態
static float s_vu_smooth[AUDIO_IN_CHANNELS] = {0};
static float s_vu_hold[AUDIO_IN_CHANNELS]   = {0};
static uint8_t s_vu_hold_cnt[AUDIO_IN_CHANNELS] = {0};

// =============================================================================
// 精簡 5x7 ASCII 點陣字型 (僅涵蓋狀態列與 6 聲道標籤所需字元，極省 Flash)
// =============================================================================
typedef struct {
    char c;
    uint8_t col[5];
} glyph_5x7_t;

static const glyph_5x7_t s_font[] = {
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00}},
    {'%', {0x23, 0x13, 0x08, 0x64, 0x62}},
    {'+', {0x08, 0x08, 0x3E, 0x08, 0x08}},
    {':', {0x00, 0x36, 0x36, 0x00, 0x00}},
    {'-', {0x08, 0x08, 0x08, 0x08, 0x08}},
    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}},
    {'1', {0x00, 0x42, 0x7F, 0x40, 0x00}},
    {'2', {0x42, 0x61, 0x51, 0x49, 0x46}},
    {'3', {0x21, 0x41, 0x45, 0x4B, 0x31}},
    {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}},
    {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
    {'6', {0x3C, 0x4A, 0x49, 0x49, 0x30}},
    {'7', {0x01, 0x71, 0x09, 0x05, 0x03}},
    {'8', {0x36, 0x49, 0x49, 0x49, 0x36}},
    {'9', {0x06, 0x49, 0x49, 0x29, 0x1E}},
    {'A', {0x7E, 0x11, 0x11, 0x11, 0x7E}},
    {'B', {0x7F, 0x49, 0x49, 0x49, 0x36}},
    {'C', {0x3E, 0x41, 0x41, 0x41, 0x22}},
    {'D', {0x7F, 0x41, 0x41, 0x22, 0x1C}},
    {'E', {0x7F, 0x49, 0x49, 0x49, 0x41}},
    {'F', {0x7F, 0x09, 0x09, 0x09, 0x01}},
    {'G', {0x3E, 0x41, 0x49, 0x49, 0x7A}},
    {'H', {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'K', {0x7F, 0x08, 0x14, 0x22, 0x41}},
    {'L', {0x7F, 0x40, 0x40, 0x40, 0x40}},
    {'M', {0x7F, 0x02, 0x0C, 0x02, 0x7F}},
    {'P', {0x7F, 0x09, 0x09, 0x09, 0x06}},
    {'R', {0x7F, 0x09, 0x19, 0x29, 0x46}},
    {'S', {0x46, 0x49, 0x49, 0x49, 0x31}},
    {'T', {0x01, 0x01, 0x7F, 0x01, 0x01}},
    {'U', {0x3F, 0x40, 0x40, 0x40, 0x3F}},
    {'V', {0x1F, 0x20, 0x40, 0x20, 0x1F}},
    {'W', {0x3F, 0x40, 0x38, 0x40, 0x3F}},
    {'Y', {0x07, 0x08, 0x70, 0x08, 0x07}},
};

static const uint8_t *find_glyph(char c)
{
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    for (size_t i = 0; i < sizeof(s_font) / sizeof(s_font[0]); i++) {
        if (s_font[i].c == c) {
            return s_font[i].col;
        }
    }
    return s_font[0].col; // fallback space
}

static inline void fb_set_pixel(int x, int y)
{
    if (x < 0 || x >= OLED_W || y < 0 || y >= OLED_H) return;
    s_fb[y >> 3][x] |= (uint8_t)(1U << (y & 7));
}

static void fb_draw_hline(int x0, int x1, int y)
{
    for (int x = x0; x <= x1; x++) fb_set_pixel(x, y);
}

static void fb_draw_rect(int x, int y, int w, int h)
{
    fb_draw_hline(x, x + w - 1, y);
    fb_draw_hline(x, x + w - 1, y + h - 1);
    for (int yy = y; yy < y + h; yy++) {
        fb_set_pixel(x, yy);
        fb_set_pixel(x + w - 1, yy);
    }
}

static void fb_fill_rect(int x, int y, int w, int h)
{
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) {
            fb_set_pixel(xx, yy);
        }
    }
}

static void fb_draw_str(int x, int y, const char *str)
{
    while (*str && x <= OLED_W - 5) {
        const uint8_t *g = find_glyph(*str++);
        for (int col = 0; col < 5; col++) {
            uint8_t bits = g[col];
            for (int row = 0; row < 7; row++) {
                if (bits & (1U << row)) {
                    fb_set_pixel(x + col, y + row);
                }
            }
        }
        x += 6;
    }
}

// =============================================================================
// I2C 底層命令與畫面傳輸
// =============================================================================
static esp_err_t oled_send_cmd(uint8_t cmd)
{
    uint8_t pkt[2] = { 0x00, cmd };
    return i2c_master_transmit(s_oled_dev, pkt, sizeof(pkt), 50);
}

static esp_err_t oled_flush(void)
{
    uint8_t page_buf[1 + OLED_W];
    page_buf[0] = 0x40; // Co=0, D/C#=1 (資料寫入模式)

    for (uint8_t page = 0; page < OLED_PAGES; page++) {
        // 設定頁位址與起始欄位 (SH1106 需向右偏移 2 像素)
        uint8_t col_start = OLED_DRIVER_SH1106 ? 2 : 0;
        uint8_t cmds[4] = {
            0x00,
            (uint8_t)(0xB0 | page),
            (uint8_t)(0x00 | (col_start & 0x0F)),
            (uint8_t)(0x10 | (col_start >> 4))
        };
        esp_err_t err = i2c_master_transmit(s_oled_dev, cmds, sizeof(cmds), 50);
        if (err != ESP_OK) return err;

        memcpy(&page_buf[1], s_fb[page], OLED_W);
        err = i2c_master_transmit(s_oled_dev, page_buf, sizeof(page_buf), 50);
        if (err != ESP_OK) return err;
    }
    return ESP_OK;
}

// 標準 SSD1306 / SH1106 128x64 初始化序列
static const uint8_t s_init_seq[] = {
    0xAE,       // Display OFF
    0xD5, 0x80, // Clock Divide Ratio
    0xA8, 0x3F, // Multiplex Ratio = 64
    0xD3, 0x00, // Display Offset = 0
    0x40,       // Start Line = 0
    0x8D, 0x14, // Enable Charge Pump (SSD1306)
    0x20, 0x02, // Page Addressing Mode (同時相容 SSD1306 與 SH1106)
    0xA1,       // Segment Re-map (左右正常)
    0xC8,       // COM Output Scan Direction (上下正常)
    0xDA, 0x12, // COM Pins Hardware Config (128x64)
    0x81, 0xFF, // Max Contrast
    0xD9, 0xF1, // Pre-charge Period
    0xDB, 0x40, // VCOMH Deselect Level
    0xA4,       // Entire Display ON (resume RAM)
    0xA6,       // Normal Display (non-inverted)
    0xAF,       // Display ON
};

static esp_err_t oled_send_init_seq(void)
{
    for (size_t i = 0; i < sizeof(s_init_seq); i++) {
        esp_err_t err = oled_send_cmd(s_init_seq[i]);
        if (err != ESP_OK) {
            return err;
        }
    }
    return ESP_OK;
}

// =============================================================================
// I2C 匯流排建立 / 釋放與接線診斷
// =============================================================================
static void oled_bus_teardown(void)
{
    if (s_oled_dev) {
        i2c_master_bus_rm_device(s_oled_dev);
        s_oled_dev = NULL;
    }
    if (s_i2c_bus) {
        i2c_del_master_bus(s_i2c_bus);
        s_i2c_bus = NULL;
    }
    s_oled_ready = false;
}

static esp_err_t oled_bus_create(gpio_num_t sda, gpio_num_t scl)
{
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port   = OLED_I2C_PORT,
        .scl_io_num = scl,
        .sda_io_num = sda,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
}

// 以 ESP32-S3 內部下拉 (~45 kΩ) 偵測腳位上是否存在外部上拉：
//   OLED 模組板載 4.7k~10k 上拉且模組已上電 -> 讀到 High
//   未接線 / 模組未上電 / 模組本身無上拉電阻 -> 讀到 Low
// 必須在 I2C 匯流排釋放後呼叫 (不使用 gpio_config 以免舊版 IDF 每次都印 INFO 日誌)
static bool oled_line_has_ext_pullup(gpio_num_t pin)
{
    gpio_reset_pin(pin);
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    gpio_pullup_dis(pin);
    gpio_pulldown_en(pin);
    vTaskDelay(pdMS_TO_TICKS(2));
    int level = gpio_get_level(pin);
    gpio_pulldown_dis(pin);
    gpio_pullup_en(pin);
    return level != 0;
}

static void oled_sense_pullups(void)
{
    s_sda_pullup = oled_line_has_ext_pullup(OLED_I2C_SDA_PIN);
    s_scl_pullup = oled_line_has_ext_pullup(OLED_I2C_SCL_PIN);
}

// 在指定腳位建立匯流排並探測 0x3C / 0x3D；找到時保留匯流排，否則釋放
static bool oled_probe_on_pins(gpio_num_t sda, gpio_num_t scl, uint8_t *out_addr)
{
    if (oled_bus_create(sda, scl) != ESP_OK) {
        return false;
    }
    const uint8_t addrs[2] = { OLED_I2C_ADDR, (OLED_I2C_ADDR == 0x3C) ? 0x3D : 0x3C };
    for (size_t i = 0; i < 2; i++) {
        if (i2c_master_probe(s_i2c_bus, addrs[i], 50) == ESP_OK) {
            *out_addr = addrs[i];
            return true;
        }
    }
    oled_bus_teardown();
    return false;
}

// 依據上拉偵測結果推斷最可能的接線問題
static void oled_log_wiring_hint(void)
{
    if (s_sda_pullup && s_scl_pullup) {
        ESP_LOGW(TAG, "  A4 & A5 both see an external pull-up (module wired + powered), but nothing ACKs at 0x3C/0x3D.");
        ESP_LOGW(TAG, "  -> Module never ACKs (SDA-OUT not bonded), is damaged, or is SPI-only. Press 'o' for a blind-write test.");
    } else if (s_sda_pullup != s_scl_pullup) {
        ESP_LOGW(TAG, "  Only %s sees an external pull-up -> the %s wire is loose, broken, or on the wrong header pin.",
                 s_sda_pullup ? "A4" : "A5", s_sda_pullup ? "A5 (SCL)" : "A4 (SDA)");
    } else {
        ESP_LOGW(TAG, "  No external pull-up on A4/A5 -> OLED is not wired to A4/A5, or it is not powered.");
        ESP_LOGW(TAG, "  -> Wire VCC->3.3V and GND->GND by the module's labels (pin order differs: GND-VCC-SCL-SDA vs VCC-GND-SCL-SDA).");
    }
}

// 完整偵測 + SSD1306/SH1106 初始化流程 (呼叫端需持有 s_lock)
static esp_err_t oled_attach_locked(void)
{
    oled_bus_teardown();
    oled_sense_pullups();

    uint8_t addr = 0;
    bool swapped = false;
    if (!oled_probe_on_pins(OLED_I2C_SDA_PIN, OLED_I2C_SCL_PIN, &addr)) {
        // SDA/SCL 杜邦線接反是最常見的錯誤：交換腳位再探測一次，找到就直接沿用
        if (!oled_probe_on_pins(OLED_I2C_SCL_PIN, OLED_I2C_SDA_PIN, &addr)) {
            return ESP_ERR_NOT_FOUND;
        }
        swapped = true;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = addr,
        .scl_speed_hz    = OLED_I2C_FREQ_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_oled_dev);
    if (err != ESP_OK) {
        oled_bus_teardown();
        return err;
    }

    err = oled_send_init_seq();
    if (err != ESP_OK) {
        oled_bus_teardown();
        return err;
    }

    s_oled_addr      = addr;
    s_pins_swapped   = swapped;
    s_flush_fail_cnt = 0;

    // 繪製初始開機測試外框與標題，上電即刻可見畫面
    memset(s_fb, 0, sizeof(s_fb));
    fb_draw_rect(0, 0, OLED_W, OLED_H);
    fb_draw_str(16, 18, "ESP32 5.1 HRTF");
    fb_draw_str(30, 36, "DAC READY");
    err = oled_flush();
    if (err != ESP_OK) {
        oled_bus_teardown();
        return err;
    }
    s_oled_ready = true;
    return ESP_OK;
}

esp_err_t oled_ui_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
        if (s_lock == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_oled_ready) {
        xSemaphoreGive(s_lock);
        return ESP_OK;
    }

    esp_err_t err = oled_attach_locked();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "128x64 OLED initialized at 0x%02X (%u kHz, SDA=GPIO%d, SCL=GPIO%d)",
                 s_oled_addr, (unsigned)(OLED_I2C_FREQ_HZ / 1000U),
                 s_pins_swapped ? OLED_I2C_SCL_PIN : OLED_I2C_SDA_PIN,
                 s_pins_swapped ? OLED_I2C_SDA_PIN : OLED_I2C_SCL_PIN);
        if (s_pins_swapped) {
            ESP_LOGW(TAG, "OLED SDA/SCL wires are swapped (SDA on A5, SCL on A4); auto-corrected in firmware.");
        }
        s_diag_logged = false;
    } else if (!s_diag_logged ||
               s_sda_pullup != s_last_sda_pullup ||
               s_scl_pullup != s_last_scl_pullup) {
        // 僅在首次失敗或接線狀態改變時印出，避免背景重試每 2 秒洗版
        ESP_LOGW(TAG, "OLED not found at 0x3C/0x3D on A4/A5 (%s); retrying every %u ms. Press 'i' for details.",
                 esp_err_to_name(err), (unsigned)OLED_RETRY_MS);
        oled_log_wiring_hint();
        s_diag_logged     = true;
        s_last_sda_pullup = s_sda_pullup;
        s_last_scl_pullup = s_scl_pullup;
    }
    xSemaphoreGive(s_lock);
    return err;
}

bool oled_ui_is_ready(void)
{
    return s_oled_ready;
}

static int oled_scan_bus_locked(void)
{
    int found = 0;
    for (uint8_t addr = 0x08; addr <= 0x77; addr++) {
        if (i2c_master_probe(s_i2c_bus, addr, 20) == ESP_OK) {
            ESP_LOGI(TAG, "    -> Found I2C device at 0x%02X", addr);
            found++;
        }
    }
    return found;
}

void oled_ui_scan_i2c(void)
{
    if (s_lock == NULL) {
        ESP_LOGW(TAG, "OLED task not started yet, try again in a second.");
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (s_oled_ready) {
        ESP_LOGI(TAG, "OLED active at 0x%02X (SDA=GPIO%d, SCL=GPIO%d%s). Scanning bus...",
                 s_oled_addr,
                 s_pins_swapped ? OLED_I2C_SCL_PIN : OLED_I2C_SDA_PIN,
                 s_pins_swapped ? OLED_I2C_SDA_PIN : OLED_I2C_SCL_PIN,
                 s_pins_swapped ? ", wires swapped" : "");
        int found = oled_scan_bus_locked();
        ESP_LOGI(TAG, "Scan done: %d device(s) found.", found);
        xSemaphoreGive(s_lock);
        return;
    }

    // OLED 未就緒：執行完整接線診斷 (上拉偵測 + 正常 / 交換腳位雙向掃描)
    oled_bus_teardown();
    oled_sense_pullups();
    ESP_LOGI(TAG, "OLED not active. Wiring diagnosis:");
    ESP_LOGI(TAG, "  A4 (GPIO%d) external pull-up: %s", OLED_I2C_SDA_PIN, s_sda_pullup ? "YES" : "no");
    ESP_LOGI(TAG, "  A5 (GPIO%d) external pull-up: %s", OLED_I2C_SCL_PIN, s_scl_pullup ? "YES" : "no");

    int total = 0;
    for (int pass = 0; pass < 2; pass++) {
        gpio_num_t sda = pass ? OLED_I2C_SCL_PIN : OLED_I2C_SDA_PIN;
        gpio_num_t scl = pass ? OLED_I2C_SDA_PIN : OLED_I2C_SCL_PIN;
        ESP_LOGI(TAG, "  Scanning SDA=GPIO%d SCL=GPIO%d%s ...", sda, scl, pass ? " (swapped)" : "");
        if (oled_bus_create(sda, scl) != ESP_OK) {
            ESP_LOGW(TAG, "    I2C bus create failed");
            continue;
        }
        total += oled_scan_bus_locked();
        oled_bus_teardown();
    }

    if (total == 0) {
        ESP_LOGW(TAG, "  No I2C device found in either pin order.");
        oled_log_wiring_hint();
    } else {
        ESP_LOGI(TAG, "  %d device(s) found; the OLED task re-detects 0x3C/0x3D every %u ms.",
                 total, (unsigned)OLED_RETRY_MS);
    }
    xSemaphoreGive(s_lock);
}

// CDC 指令 'o'：忽略 ACK 的盲寫測試 (分辨「不回 ACK 但能顯示」的模組 與 已損壞模組)
//   依序以 正常 / 交換腳位 x 0x3C / 0x3D 共 4 種組合寫入初始化序列與測試畫面。
//   只有實際能通訊的組合會改變螢幕內容，因此測試結束後螢幕停留的文字即為可用設定。
void oled_ui_blind_test(void)
{
    if (s_lock == NULL) {
        ESP_LOGW(TAG, "OLED task not started yet, try again in a second.");
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (s_oled_ready) {
        ESP_LOGI(TAG, "OLED already active at 0x%02X (ACK OK); blind test not needed.", s_oled_addr);
        xSemaphoreGive(s_lock);
        return;
    }

    static const uint8_t addrs[2] = { 0x3C, 0x3D };
    int step = 0;
    ESP_LOGI(TAG, "Blind-write test (ACK ignored), 4 configs. Watch the OLED:");
    for (int pass = 0; pass < 2; pass++) {
        gpio_num_t sda = pass ? OLED_I2C_SCL_PIN : OLED_I2C_SDA_PIN;
        gpio_num_t scl = pass ? OLED_I2C_SDA_PIN : OLED_I2C_SCL_PIN;
        for (size_t a = 0; a < 2; a++) {
            step++;
            oled_bus_teardown();
            if (oled_bus_create(sda, scl) != ESP_OK) {
                ESP_LOGW(TAG, "  [%d/4] I2C bus create failed", step);
                continue;
            }
            i2c_device_config_t dev_cfg = {
                .dev_addr_length = I2C_ADDR_BIT_LEN_7,
                .device_address  = addrs[a],
                .scl_speed_hz    = OLED_I2C_FREQ_HZ,
                .flags.disable_ack_check = 1,
            };
            if (i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_oled_dev) != ESP_OK) {
                ESP_LOGW(TAG, "  [%d/4] add device failed", step);
                oled_bus_teardown();
                continue;
            }

            char line1[32];
            char line2[32];
            snprintf(line1, sizeof(line1), "TEST %d ADDR %02X", step, addrs[a]);
            snprintf(line2, sizeof(line2), "SDA %s SCL %s", pass ? "A5" : "A4", pass ? "A4" : "A5");

            memset(s_fb, 0, sizeof(s_fb));
            fb_draw_rect(0, 0, OLED_W, OLED_H);
            fb_draw_str(10, 10, line1);
            fb_draw_str(10, 24, line2);
            fb_fill_rect(10, 40, OLED_W - 20, 14);

            esp_err_t e1 = oled_send_init_seq();
            esp_err_t e2 = oled_flush();
            ESP_LOGI(TAG, "  [%d/4] SDA=GPIO%d SCL=GPIO%d addr 0x%02X -> screen should read \"%s\" (%s)",
                     step, sda, scl, addrs[a], line1,
                     (e1 == ESP_OK && e2 == ESP_OK) ? "sent" : esp_err_to_name(e1 != ESP_OK ? e1 : e2));
            oled_bus_teardown();
            vTaskDelay(pdMS_TO_TICKS(1500));
        }
    }
    ESP_LOGI(TAG, "Blind test done. If the OLED now shows \"TEST n ...\", that config works without ACK.");
    ESP_LOGI(TAG, "If it stays dark, the module (or its panel) is most likely damaged.");
    xSemaphoreGive(s_lock);
}

// 將線性峰值 (0.0~1.0) 映射到 0.0~1.0 的對數 VU 顯示比例 (-48 dBFS ~ 0 dBFS)
static float peak_to_vu_norm(float peak)
{
    if (peak <= 1e-4f) return 0.0f;
    float db = 20.0f * log10f(peak);
    float norm = (db + 48.0f) / 48.0f;
    if (norm < 0.0f) norm = 0.0f;
    if (norm > 1.0f) norm = 1.0f;
    return norm;
}

void oled_ui_render(const oled_status_t *st)
{
    if (!st || s_lock == NULL) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_oled_ready) {
        xSemaphoreGive(s_lock);
        return;
    }

    memset(s_fb, 0, sizeof(s_fb));

    // --- 頂部狀態列 (y = 0..7) ---
    const char *hrtf_tag = (st->mode_tag && st->mode_tag[0]) ? st->mode_tag : "HRTF";
    const char *mode_str = st->muted ? "MUTE" : (st->bypass_mode ? "BYPS" : hrtf_tag);
    const char *sr_str   = (st->sample_rate_hz >= 48000U) ? "48K" : "44K";
    char header[24];
    snprintf(header, sizeof(header), "%-4s %3s V:%3u C:%2u%%",
             mode_str, sr_str, (unsigned)st->volume_pct, (unsigned)st->cpu_load_pct);
    fb_draw_str(0, 0, header);

    // 分隔線 (y = 9)
    fb_draw_hline(0, OLED_W - 1, 9);

    // --- 6 聲道即時水平 VU 表 (y = 11, 20, 29, 38, 47, 56) ---
    static const char *labels[AUDIO_IN_CHANNELS] = {
        "FL", "FR", "FC", "SW", "SL", "SR"   // SW = Subwoofer (LFE)
    };

    const int bar_x = 14;
    const int bar_w = 112; // x = 14..125 (2 字元標籤寬 11px + 3px 間距)

    for (uint32_t c = 0; c < AUDIO_IN_CHANNELS; c++) {
        int y = 11 + (int)c * 9;
        fb_draw_str(0, y, labels[c]);
        fb_draw_rect(bar_x, y, bar_w, 7);

        // 平滑 VU 衰減 (快起慢落)
        float target = peak_to_vu_norm(st->peaks[c]);
        if (target >= s_vu_smooth[c]) {
            s_vu_smooth[c] = target;
        } else {
            s_vu_smooth[c] *= 0.80f;
        }

        // 峰值保持指標 (Peak Hold)
        if (target >= s_vu_hold[c]) {
            s_vu_hold[c] = target;
            s_vu_hold_cnt[c] = 12; // 保持 ~0.8 秒後緩慢回落
        } else if (s_vu_hold_cnt[c] > 0) {
            s_vu_hold_cnt[c]--;
        } else {
            s_vu_hold[c] *= 0.90f;
        }

        int inner_w = bar_w - 4;
        int fill_w = (int)(s_vu_smooth[c] * (float)inner_w);
        if (fill_w > 0) {
            fb_fill_rect(bar_x + 2, y + 2, fill_w, 3);
        }

        int hold_x = bar_x + 2 + (int)(s_vu_hold[c] * (float)(inner_w - 1));
        if (s_vu_hold[c] > 0.02f) {
            fb_fill_rect(hold_x, y + 1, 2, 5);
        }
    }

    if (oled_flush() == ESP_OK) {
        s_flush_fail_cnt = 0;
    } else if (++s_flush_fail_cnt >= OLED_FLUSH_FAIL_LIMIT) {
        // OLED 被拔除或接觸不良：釋放匯流排，交由 UI 任務背景重新偵測
        ESP_LOGW(TAG, "OLED stopped responding (I2C NACK x%d); re-detecting in background.",
                 OLED_FLUSH_FAIL_LIMIT);
        oled_bus_teardown();
        s_diag_logged = false;
    }
    xSemaphoreGive(s_lock);
}
