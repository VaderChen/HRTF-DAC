#include "portal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dns_server.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "lwip/ip4_addr.h"
#include "portal_text.h"
#include "wifi.h"

static const char *TAG = "portal";

static httpd_handle_t s_http;
static portal_save_t  s_on_save;

static const char HEAD[] =
    "<!doctype html><html lang=zh-Hant><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
    "<title>HRTF DAC Wi-Fi</title><style>"
    "body{font:17px/1.6 system-ui,sans-serif;max-width:26rem;margin:0 auto;padding:1.5rem;background:#10161a;color:#e8eef0}"
    "h1{font-size:1.4rem}small{display:block;color:#93a4ab;font-size:.8em}label{display:block;margin:1rem 0 .3rem}"
    "input,select,button{width:100%;box-sizing:border-box;font:inherit;padding:.7rem;border-radius:.5rem;border:1px solid #4a5a62;background:#1a2329;color:inherit}"
    "button{margin-top:1.5rem;background:#2dd4bf;color:#06201c;border:0;font-weight:600}.e{color:#ffb4a8}</style>";

static esp_err_t send_networks(httpd_req_t *r)
{
    static wifi_ap_record_t ap[20];             // 網頁伺服器只有一個任務
    uint16_t n = sizeof(ap) / sizeof(ap[0]);
    if (esp_wifi_scan_start(NULL, true) != ESP_OK || esp_wifi_scan_get_ap_records(&n, ap) != ESP_OK) {
        n = 0;
    }
    for (uint16_t i = 0; i < n; i++) {
        const char *ssid = (const char *)ap[i].ssid;
        bool seen = ssid[0] == '\0';
        for (uint16_t k = 0; k < i && !seen; k++) {
            seen = strcmp(ssid, (const char *)ap[k].ssid) == 0;
        }
        if (!seen) {
            char esc[33 * 6], line[sizeof(esc) * 2 + 32];
            portal_html_escape(ssid, esc, sizeof(esc));
            snprintf(line, sizeof(line), "<option value=\"%s\">%s</option>", esc, esc);
            if (httpd_resp_sendstr_chunk(r, line) != ESP_OK) {
                return ESP_FAIL;
            }
        }
    }
    return ESP_OK;
}

static esp_err_t on_page(httpd_req_t *r)
{
    wifi_info_t w;
    wifi_get_info(&w);
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_set_hdr(r, "Cache-Control", "no-store");
    if (httpd_resp_sendstr_chunk(r, HEAD) != ESP_OK ||
        httpd_resp_sendstr_chunk(r, "<h1>連接家中 Wi-Fi<small>Connect HRTF DAC to your Wi-Fi</small></h1>") != ESP_OK ||
        httpd_resp_sendstr_chunk(r, w.failed ? "<p class=e>上次連線失敗，請確認密碼與訊號。<small>Could not connect. Check the password and signal.</small></p>" : "<p>只支援 2.4 GHz 網路。<small>2.4 GHz networks only.</small></p>") != ESP_OK ||
        httpd_resp_sendstr_chunk(r, "<form method=post action=/save><label for=s>Wi-Fi 名稱 / Network</label><select id=s name=ssid>") != ESP_OK ||
        send_networks(r) != ESP_OK ||
        httpd_resp_sendstr_chunk(r, "</select><label for=o>清單中沒有時，自行輸入名稱 / Or type its name</label><input id=o name=other maxlength=32 autocapitalize=none>"
                                    "<label for=p>密碼 / Password</label><input id=p name=pass type=password maxlength=64 autocomplete=off>"
                                    "<button>儲存並連線 / Connect</button></form>") != ESP_OK) {
        return ESP_FAIL;
    }
    return httpd_resp_sendstr_chunk(r, NULL);
}

static esp_err_t on_save(httpd_req_t *r)
{
    char body[512], ssid[33], other[33], pass[65];
    size_t n = 0;
    if (r->content_len >= sizeof(body)) {
        return httpd_resp_send_err(r, HTTPD_400_BAD_REQUEST, "too long");
    }
    while (n < r->content_len) {
        const int m = httpd_req_recv(r, body + n, r->content_len - n);
        if (m <= 0) {
            return ESP_FAIL;
        }
        n += (size_t)m;
    }
    body[n] = '\0';
    const bool have_other = portal_form_get(body, "other", other, sizeof(other)) && other[0] != '\0';
    const bool ok = (have_other || portal_form_get(body, "ssid", ssid, sizeof(ssid))) && portal_form_get(body, "pass", pass, sizeof(pass)) &&
                    portal_wifi_valid(have_other ? other : ssid, pass);
    httpd_resp_set_type(r, "text/html; charset=utf-8");
    httpd_resp_sendstr_chunk(r, HEAD);
    httpd_resp_sendstr_chunk(r, ok ? "<h1>正在連線<small>Connecting</small></h1><p>結果會顯示在板子的螢幕上。連線成功後，這個設定用的 Wi-Fi 會自動關閉。<small>See the result on the device. This setup network closes once it is connected.</small></p>"
                                   : "<h1 class=e>名稱或密碼格式不正確<small>Invalid name or password</small></h1><p>密碼至少 8 個字元；沒有密碼的網路請留空。<small>At least 8 characters. Leave it empty for an open network.</small></p><p><a href=/ style='color:#2dd4bf'>返回 / Back</a></p>");
    httpd_resp_sendstr_chunk(r, NULL);
    if (ok) {
        s_on_save(have_other ? other : ssid, pass);
    }
    memset(body, 0, sizeof(body));
    memset(pass, 0, sizeof(pass));
    return ESP_OK;
}

// 手機檢查網路時會開啟各種網址，一律導向設定頁，手機便會自動跳出
static esp_err_t on_other(httpd_req_t *r, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(r, "302 Found");
    httpd_resp_set_hdr(r, "Location", "http://192.168.4.1/");
    return httpd_resp_send(r, NULL, 0);
}

esp_err_t portal_start(portal_save_t cb)
{
    if (s_http) {
        return ESP_OK;
    }
    s_on_save = cb;
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.task_caps = MALLOC_CAP_RTCRAM;      // LP RAM，原因同 wifi.c
    cfg.core_id = 0;
    cfg.lru_purge_enable = true;
    esp_err_t err = httpd_start(&s_http, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "web server: %s", esp_err_to_name(err));
        s_http = NULL;
        return err;
    }
    const httpd_uri_t page = { .uri = "/", .method = HTTP_GET, .handler = on_page };
    const httpd_uri_t save = { .uri = "/save", .method = HTTP_POST, .handler = on_save };
    httpd_register_uri_handler(s_http, &page);
    httpd_register_uri_handler(s_http, &save);
    httpd_register_err_handler(s_http, HTTPD_404_NOT_FOUND, on_other);
    ip4_addr_t ip;
    IP4_ADDR(&ip, 192, 168, 4, 1);
    err = dns_server_start(ip.addr);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "captive DNS: %s (open http://192.168.4.1 by hand)", esp_err_to_name(err));
    }
    return ESP_OK;
}

void portal_stop(void)
{
    if (s_http) {
        dns_server_stop();
        httpd_stop(s_http);
        s_http = NULL;
    }
}
