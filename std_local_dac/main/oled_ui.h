#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

// OLED 儀表板顯示狀態快照 (由 Core 0 UI 任務定期填入)
typedef struct {
    bool     bypass_mode;                  // false = HRTF 3D, true = BYPASS
    bool     muted;                        // 主機靜音狀態
    uint8_t  volume_pct;                   // 音量 (0~100)
    uint8_t  cpu_load_pct;                 // Core 1 DSP 負載百分比 (0~100)
    uint32_t sample_rate_hz;               // 目前取樣率 (44100 或 48000)
    float    peaks[AUDIO_IN_CHANNELS];     // 6 聲道輸入線性峰值 (0.0~1.0)
} oled_status_t;

// 初始化 I2C Master 與 128x64 OLED (SSD1306 / SH1106)
// 若未偵測到 OLED 會回傳錯誤碼但不會當機，呼叫端可選擇略過畫面更新
esp_err_t oled_ui_init(void);

// 根據最新音訊與系統狀態繪製 128x64 畫面並透過 I2C 更新至 OLED
void oled_ui_render(const oled_status_t *st);

#ifdef __cplusplus
}
#endif
