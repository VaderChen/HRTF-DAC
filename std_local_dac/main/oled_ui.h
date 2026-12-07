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
    const char *mode_tag;                  // 4 字元模型短標籤 ("KDF+" / "SPHR" / "KRAW")，NULL 則顯示 "HRTF"
    bool        bypass_mode;               // false = HRTF 3D, true = BYPASS
    bool        muted;                     // 主機靜音狀態
    uint8_t     volume_pct;                // 音量 (0~100)
    uint8_t     cpu_load_pct;              // Core 1 DSP 負載百分比 (0~100)
    uint32_t    sample_rate_hz;            // 目前取樣率 (44100 或 48000)
    float       peaks[AUDIO_IN_CHANNELS];  // 6 聲道輸入線性峰值 (0.0~1.0)
} oled_status_t;

// 偵測並初始化 128x64 OLED：探測 0x3C / 0x3D，若無回應再以 SDA/SCL 交換腳位重試。
// 已就緒時直接回傳 ESP_OK，可由 UI 任務定期重複呼叫以支援開機後才接上 / 重新接線。
// 未找到回傳 ESP_ERR_NOT_FOUND (僅在首次失敗或接線狀態改變時印出診斷日誌)
esp_err_t oled_ui_init(void);

// OLED 是否已初始化並正常回應
bool oled_ui_is_ready(void);

// CDC 指令 'i'：OLED 正常時掃描匯流排；未就緒時額外偵測 A4/A5 外部上拉並以正常 / 交換腳位雙向掃描，
// 印出最可能的接線問題
void oled_ui_scan_i2c(void);

// CDC 指令 'o'：忽略 ACK 的盲寫測試 (正常 / 交換腳位 x 0x3C / 0x3D)，
// 測試後螢幕停留的 "TEST n ADDR xx" 文字即為可用設定；全黑代表模組多半已損壞
void oled_ui_blind_test(void);

// 根據最新音訊與系統狀態繪製 128x64 畫面並透過 I2C 更新至 OLED
void oled_ui_render(const oled_status_t *st);

#ifdef __cplusplus
}
#endif
