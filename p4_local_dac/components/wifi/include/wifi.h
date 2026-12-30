#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// 透過板上 ESP32-C6 的 Wi-Fi，只在需要時連線。沒有帳密或連不上時，開啟設定用的基地台與網頁
typedef enum {
    WIFI_ST_OFF,            // 未使用
    WIFI_ST_STARTING,
    WIFI_ST_NO_RADIO,       // C6 沒有回應
    WIFI_ST_SETUP,          // 設定基地台開啟中
    WIFI_ST_CONNECTING,
    WIFI_ST_CONNECTED,
} wifi_state_t;

typedef struct {
    wifi_state_t state;
    char ap_ssid[24], ap_pass[12];      // 設定基地台，密碼每次開機重新產生
    char ssid[33];                      // 要連線的網路
    char ip[16];
    char radio[24];                     // C6 韌體版本
    bool failed;                        // 上一次連線失敗 (密碼錯誤或收不到訊號)
} wifi_info_t;

#define WIFI_HOSTNAME_MAX_LEN 31

int  wifi_start(void);                  // 初始化一次，回傳 esp_err_t；在背景啟動 C6
void wifi_set_active(bool on);          // true：連線並保持；false：中斷連線並關閉設定基地台。立即返回
void wifi_get_info(wifi_info_t *info);
bool wifi_is_connected(void);
int  wifi_rssi(void);                   // 未連線時為 0

// ap2_core 使用
void wifi_get_mac_str(char *mac_str, size_t len);
void wifi_sanitize_hostname(const char *name, char *out, size_t out_len);
void wifi_set_hostname(const char *device_name);
