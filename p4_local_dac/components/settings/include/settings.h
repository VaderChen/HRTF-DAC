#pragma once

#include <stddef.h>
#include "esp_err.h"

// AirPlay 名稱、音量與 Wi-Fi 帳密，存於 NVS (與 HRTF 設定分開)。
// ap2_core 依這些函式名稱取用；寫入 Flash 的函式只能由堆疊在內部記憶體的任務呼叫
#define SETTINGS_DEFAULT_NAME "HRTF DAC"
#define SETTINGS_SSID_CAP     33
#define SETTINGS_PASS_CAP     65

esp_err_t settings_init(void);

esp_err_t settings_get_device_name(char *name, size_t len);
esp_err_t settings_set_device_name(const char *name);

esp_err_t settings_get_volume(float *db);       // -30 ~ 0 dB，-144 = 靜音
esp_err_t settings_set_volume(float db);        // 只改記憶體
esp_err_t settings_persist_volume(void);        // 停止播放時才寫入

esp_err_t settings_get_wifi(char ssid[SETTINGS_SSID_CAP], char pass[SETTINGS_PASS_CAP]);
esp_err_t settings_set_wifi(const char *ssid, const char *pass);
