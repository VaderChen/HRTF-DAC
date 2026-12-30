#pragma once

#include <stdbool.h>
#include <stddef.h>

// 設定網頁的文字處理，不含系統呼叫，可在電腦上測試

// 從 application/x-www-form-urlencoded 內容取出欄位並解碼；找不到、格式錯誤或放不下時回傳 false
bool portal_form_get(const char *body, const char *key, char *out, size_t cap);
// 轉成可安全放進 HTML 的文字；放不下時截斷在完整字元
void portal_html_escape(const char *in, char *out, size_t cap);
// Wi-Fi 名稱 1~32 位元組；密碼為空 (開放網路) 或 8~63 字元或 64 位十六進位
bool portal_wifi_valid(const char *ssid, const char *pass);
