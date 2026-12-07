#include "oled_ui.h"
#include "app_config.h"

#include <stdio.h>
#include <string.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c_master.h"
#include "esp_log.h"

static const char *TAG = "OLED_UI";

#define OLED_W      128
#define OLED_H      64
#define OLED_PAGES  (OLED_H / 8)

static i2c_master_bus_handle_t s_i2c_bus = NULL;
static i2c_master_dev_handle_t s_oled_dev = NULL;
static bool    s_oled_ready = false;
static uint8_t s_oled_addr  = 0;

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

esp_err_t oled_ui_init(void)
{
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port   = OLED_I2C_PORT,
        .scl_io_num = OLED_I2C_SCL_PIN,
        .sda_io_num = OLED_I2C_SDA_PIN,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "I2C bus init failed (%s), OLED disabled", esp_err_to_name(err));
        return err;
    }

    // 等待 OLED 模組上電完成內部復位 (避免剛通電時 NACK)
    vTaskDelay(pdMS_TO_TICKS(120));

    // 自動探測常見 I2C 位址 0x3C 與 0x3D
    // 注意：部分市售 SSD1306/SH1106 副廠模組的 ACK 腳位未拉低或對 0-byte probe 不回應，
    // 如同 Arduino Adafruit_SSD1306 的做法，即使 probe 未收到 ACK 仍強制以 0x3C + disable_ack_check 驅動！
    static const uint8_t candidate_addrs[2] = { OLED_I2C_ADDR, (OLED_I2C_ADDR == 0x3C) ? 0x3D : 0x3C };
    uint8_t found_addr = 0;
    bool ack_detected = false;
    for (size_t i = 0; i < 2; i++) {
        if (i2c_master_probe(s_i2c_bus, candidate_addrs[i], 150) == ESP_OK) {
            found_addr = candidate_addrs[i];
            ack_detected = true;
            break;
        }
    }

    if (!ack_detected) {
        found_addr = OLED_I2C_ADDR;
        ESP_LOGW(TAG, "No I2C ACK at 0x3C/0x3D; forcing blind-write mode (disable_ack_check=1) at 0x%02X",
                 found_addr);
    }
    s_oled_addr = found_addr;

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = s_oled_addr,
        .scl_speed_hz    = OLED_I2C_FREQ_HZ,
        .flags = {
            .disable_ack_check = ack_detected ? 0 : 1,
        },
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_oled_dev));

    // 標準 SSD1306 / SH1106 128x64 初始化序列
    static const uint8_t init_seq[] = {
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
    for (size_t i = 0; i < sizeof(init_seq); i++) {
        oled_send_cmd(init_seq[i]);
    }

    // 繪製初始開機測試外框與標題，上電即刻可見畫面
    memset(s_fb, 0, sizeof(s_fb));
    fb_draw_rect(0, 0, OLED_W, OLED_H);
    fb_draw_str(16, 18, "ESP32 5.1 HRTF");
    fb_draw_str(30, 36, "DAC READY");
    s_oled_ready = true;
    oled_flush();

    ESP_LOGI(TAG, "128x64 OLED initialized at 0x%02X (100kHz, SDA=GPIO%d/A4, SCL=GPIO%d/A5)",
             s_oled_addr, OLED_I2C_SDA_PIN, OLED_I2C_SCL_PIN);
    return ESP_OK;
}

void oled_ui_scan_i2c(void)
{
    if (!s_i2c_bus) {
        ESP_LOGW(TAG, "I2C bus not initialized!");
        return;
    }
    ESP_LOGI(TAG, "Scanning I2C bus (SDA=GPIO%d/A4, SCL=GPIO%d/A5)...",
             OLED_I2C_SDA_PIN, OLED_I2C_SCL_PIN);
    int found = 0;
    for (uint8_t addr = 0x03; addr <= 0x77; addr++) {
        if (i2c_master_probe(s_i2c_bus, addr, 50) == ESP_OK) {
            ESP_LOGI(TAG, "  -> Found I2C device at 0x%02X", addr);
            found++;
        }
    }
    if (found == 0) {
        ESP_LOGW(TAG, "  -> No I2C devices found! Please check 3.3V/GND/A4(SDA)/A5(SCL) wiring.");
    } else {
        ESP_LOGI(TAG, "Scan done: %d device(s) found. OLED active=%d (addr=0x%02X)",
                 found, (int)s_oled_ready, s_oled_addr);
    }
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
    if (!s_oled_ready || !st) return;

    memset(s_fb, 0, sizeof(s_fb));

    // --- 頂部狀態列 (y = 0..7) ---
    const char *mode_str = st->muted ? "MUTE" : (st->bypass_mode ? "BYPS" : "HRTF");
    const char *sr_str   = (st->sample_rate_hz >= 48000U) ? "48K" : "44K";
    char header[24];
    snprintf(header, sizeof(header), "%-4s %3s V:%3u C:%2u%%",
             mode_str, sr_str, (unsigned)st->volume_pct, (unsigned)st->cpu_load_pct);
    fb_draw_str(0, 0, header);

    // 分隔線 (y = 9)
    fb_draw_hline(0, OLED_W - 1, 9);

    // --- 6 聲道即時水平 VU 表 (y = 11, 20, 29, 38, 47, 56) ---
    static const char *labels[AUDIO_IN_CHANNELS] = {
        "FL ", "FR ", "FC ", "LFE", "SL ", "SR "
    };

    const int bar_x = 20;
    const int bar_w = 106; // x = 20..125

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

    oled_flush();
}
