#pragma once

#include "esp_err.h"

// 設定網頁 http://192.168.4.1：只在設定基地台開啟期間提供
typedef void (*portal_save_t)(const char *ssid, const char *pass);     // 由網頁伺服器任務呼叫

esp_err_t portal_start(portal_save_t on_save);
void      portal_stop(void);
