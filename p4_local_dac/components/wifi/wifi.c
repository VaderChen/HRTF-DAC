#include "wifi.h"

#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "portal.h"
#include "settings.h"

static const char *TAG = "wifi";

#define EV_GOT_IP   BIT0
#define EV_LOST     BIT1
#define EV_SAVED    BIT2
#define EV_WAKE     BIT3            // 啟用、停用，或 C6 失去回應

#define SETUP_AFTER_US   30000000LL     // 連不上這麼久才開啟設定基地台
#define RETRY_MS         3000U
#define RETRY_SETUP_MS   20000U         // 設定基地台開啟時放慢重試：連線嘗試會中斷手機與基地台的連線

static EventGroupHandle_t s_ev;
static esp_netif_t       *s_sta;
static portMUX_TYPE       s_mux = portMUX_INITIALIZER_UNLOCKED;
static wifi_info_t        s_info;
static _Atomic bool       s_active, s_dead;
static char               s_new_ssid[33], s_new_pass[65];      // 網頁送來、尚未儲存的帳密

static void set_state(wifi_state_t st)
{
    taskENTER_CRITICAL(&s_mux);
    s_info.state = st;
    taskEXIT_CRITICAL(&s_mux);
}

void wifi_get_info(wifi_info_t *info)
{
    taskENTER_CRITICAL(&s_mux);
    *info = s_info;
    taskEXIT_CRITICAL(&s_mux);
}

bool wifi_is_connected(void)
{
    return s_ev && (xEventGroupGetBits(s_ev) & EV_GOT_IP) != 0;
}

int wifi_rssi(void)
{
    int rssi = 0;
    return wifi_is_connected() && esp_wifi_sta_get_rssi(&rssi) == ESP_OK ? rssi : 0;
}

static void on_radio_lost(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)base; (void)id; (void)data;
    atomic_store(&s_dead, true);
    xEventGroupClearBits(s_ev, EV_GOT_IP);
    xEventGroupSetBits(s_ev, EV_WAKE);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = data;
        taskENTER_CRITICAL(&s_mux);
        esp_ip4addr_ntoa(&e->ip_info.ip, s_info.ip, sizeof(s_info.ip));
        s_info.failed = false;
        taskEXIT_CRITICAL(&s_mux);
        xEventGroupClearBits(s_ev, EV_LOST);
        xEventGroupSetBits(s_ev, EV_GOT_IP);
    } else if ((base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) || (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP)) {
        if (base == WIFI_EVENT) {
            ESP_LOGW(TAG, "disconnected, reason %d", ((const wifi_event_sta_disconnected_t *)data)->reason);
        }
        xEventGroupClearBits(s_ev, EV_GOT_IP);
        xEventGroupSetBits(s_ev, EV_LOST);
    }
}

static void on_portal_save(const char *ssid, const char *pass)
{
    taskENTER_CRITICAL(&s_mux);
    strlcpy(s_new_ssid, ssid, sizeof(s_new_ssid));
    strlcpy(s_new_pass, pass, sizeof(s_new_pass));
    taskEXIT_CRITICAL(&s_mux);
    xEventGroupSetBits(s_ev, EV_SAVED);
}

// C6 重置後使用自己的位址；改用本晶片的位址，與 AirPlay 對外宣告的裝置識別一致
static void set_macs(void)
{
    uint8_t base[6], ap[6];
    if (esp_read_mac(base, ESP_MAC_BASE) != ESP_OK || esp_wifi_set_mac(WIFI_IF_STA, base) != ESP_OK ||
        esp_derive_local_mac(ap, base) != ESP_OK || esp_wifi_set_mac(WIFI_IF_AP, ap) != ESP_OK) {
        ESP_LOGW(TAG, "radio keeps its own MAC address");
    }
}

static bool radio_start(void)
{
    if (esp_hosted_init() != ESP_OK || esp_hosted_connect_to_slave() != ESP_OK) {
        ESP_LOGE(TAG, "ESP32-C6 does not answer");
        return false;
    }
    esp_hosted_coprocessor_fwver_t v = { 0 };
    if (esp_hosted_get_coprocessor_fwversion(&v) == ESP_OK) {
        snprintf(s_info.radio, sizeof(s_info.radio), "%u.%u.%u", (unsigned)v.major1, (unsigned)v.minor1, (unsigned)v.patch1);
    } else {
        strlcpy(s_info.radio, "unknown", sizeof(s_info.radio));     // 較舊的韌體不支援查詢
    }
    ESP_LOGI(TAG, "ESP32-C6 firmware %s (this side %u.%u.%u)", s_info.radio, (unsigned)ESP_HOSTED_VERSION_MAJOR_1,
             (unsigned)ESP_HOSTED_VERSION_MINOR_1, (unsigned)ESP_HOSTED_VERSION_PATCH_1);

    const wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    err = err == ESP_OK ? esp_wifi_set_storage(WIFI_STORAGE_RAM) : err;
    err = err == ESP_OK ? esp_wifi_set_mode(WIFI_MODE_APSTA) : err;     // 設定位址時兩個介面都要存在
    if (err == ESP_OK) {
        set_macs();
        err = esp_wifi_set_mode(WIFI_MODE_STA);
    }
    err = err == ESP_OK ? esp_wifi_start() : err;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi start: %s", esp_err_to_name(err));
        return false;
    }
    esp_wifi_set_ps(WIFI_PS_NONE);          // 省電模式會讓封包延遲到下一個信標
    return true;
}

static void setup_open(void)
{
    wifi_config_t c = { .ap = { .channel = 1, .max_connection = 2, .authmode = WIFI_AUTH_WPA2_PSK } };
    strlcpy((char *)c.ap.ssid, s_info.ap_ssid, sizeof(c.ap.ssid));
    c.ap.ssid_len = (uint8_t)strlen(s_info.ap_ssid);
    strlcpy((char *)c.ap.password, s_info.ap_pass, sizeof(c.ap.password));
    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_APSTA);
    err = err == ESP_OK ? esp_wifi_set_config(WIFI_IF_AP, &c) : err;
    err = err == ESP_OK ? portal_start(on_portal_save) : err;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "setup access point: %s", esp_err_to_name(err));
        return;
    }
    set_state(WIFI_ST_SETUP);
    ESP_LOGI(TAG, "setup: join \"%s\", password %s, then open http://192.168.4.1", s_info.ap_ssid, s_info.ap_pass);
}

static void setup_close(void)
{
    portal_stop();
    esp_wifi_set_mode(WIFI_MODE_STA);
}

static void connect(const char *ssid, const char *pass)
{
    wifi_config_t c = { .sta = { .scan_method = WIFI_ALL_CHANNEL_SCAN, .sort_method = WIFI_CONNECT_AP_BY_SIGNAL } };
    memcpy(c.sta.ssid, ssid, strnlen(ssid, sizeof(c.sta.ssid)));
    memcpy(c.sta.password, pass, strnlen(pass, sizeof(c.sta.password)));
    c.sta.threshold.authmode = pass[0] ? WIFI_AUTH_WPA_PSK : WIFI_AUTH_OPEN;
    xEventGroupClearBits(s_ev, EV_LOST);
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &c);
    err = err == ESP_OK ? esp_wifi_connect() : err;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "connect: %s", esp_err_to_name(err));
        xEventGroupSetBits(s_ev, EV_LOST);
    }
    memset(&c, 0, sizeof(c));
}

static void wifi_task(void *arg)
{
    (void)arg;
    char ssid[SETTINGS_SSID_CAP] = "", pass[SETTINGS_PASS_CAP] = "";
    bool have = settings_get_wifi(ssid, pass) == ESP_OK, setup = false, was_up = false, save = false, on = false;
    int64_t down_since = 0;
    if (have) {
        strlcpy(s_info.ssid, ssid, sizeof(s_info.ssid));
    }
    set_state(WIFI_ST_STARTING);
    if (!radio_start()) {
        atomic_store(&s_dead, true);
    }
    for (;;) {
        if (atomic_load(&s_dead)) {                     // 重新開機才能恢復
            ESP_LOGE(TAG, "radio lost, restart the board to use AirPlay");
            set_state(WIFI_ST_NO_RADIO);
            vTaskDeleteWithCaps(NULL);
        }
        const bool want = atomic_load(&s_active);
        if (want != on) {
            on = want;
            was_up = false;
            if (on) {
                down_since = esp_timer_get_time();
                taskENTER_CRITICAL(&s_mux);
                s_info.failed = false;
                taskEXIT_CRITICAL(&s_mux);
                if (have) {
                    set_state(WIFI_ST_CONNECTING);
                    connect(ssid, pass);
                }
            } else {
                if (setup) {
                    setup_close();
                    setup = false;
                }
                set_state(WIFI_ST_OFF);
                xEventGroupClearBits(s_ev, EV_GOT_IP);
                esp_wifi_disconnect();
            }
        }
        if (!on) {
            xEventGroupWaitBits(s_ev, EV_WAKE, pdTRUE, pdFALSE, portMAX_DELAY);
            xEventGroupClearBits(s_ev, EV_SAVED);
            continue;
        }
        const EventBits_t ev = xEventGroupWaitBits(s_ev, EV_SAVED | EV_WAKE, pdTRUE, pdFALSE, pdMS_TO_TICKS(500));
        if (ev & EV_WAKE) {
            continue;
        }
        if (ev & EV_SAVED) {
            taskENTER_CRITICAL(&s_mux);
            strlcpy(ssid, s_new_ssid, sizeof(ssid));
            strlcpy(pass, s_new_pass, sizeof(pass));
            memset(s_new_pass, 0, sizeof(s_new_pass));
            strlcpy(s_info.ssid, ssid, sizeof(s_info.ssid));
            s_info.failed = false;
            taskEXIT_CRITICAL(&s_mux);
            have = save = true;
            set_state(WIFI_ST_CONNECTING);
            vTaskDelay(pdMS_TO_TICKS(1000));            // 先讓網頁回應送達手機
            esp_wifi_disconnect();
            vTaskDelay(pdMS_TO_TICKS(200));
            connect(ssid, pass);
            continue;
        }
        const EventBits_t now = xEventGroupGetBits(s_ev);
        if (now & EV_GOT_IP) {
            if (!was_up) {
                was_up = true;
                if (save && settings_set_wifi(ssid, pass) == ESP_OK) {      // 確認能連線才存，打錯密碼不會蓋掉原本可用的
                    save = false;
                }
                if (setup) {
                    setup_close();
                    setup = false;
                }
                set_state(WIFI_ST_CONNECTED);
                ESP_LOGI(TAG, "connected, IP %s", s_info.ip);
            }
            continue;
        }
        if (was_up) {
            was_up = false;
            down_since = esp_timer_get_time();
            set_state(WIFI_ST_CONNECTING);
        }
        if (!setup && (!have || esp_timer_get_time() - down_since > SETUP_AFTER_US)) {
            setup_open();
            setup = true;
        }
        if (have && (now & EV_LOST)) {
            taskENTER_CRITICAL(&s_mux);
            s_info.failed = true;
            s_info.state = setup ? WIFI_ST_SETUP : WIFI_ST_CONNECTING;
            taskEXIT_CRITICAL(&s_mux);
            const EventBits_t b = xEventGroupWaitBits(s_ev, EV_SAVED | EV_WAKE, pdFALSE, pdFALSE, pdMS_TO_TICKS(setup ? RETRY_SETUP_MS : RETRY_MS));
            wifi_sta_list_t phones = { 0 };
            if (!(b & (EV_SAVED | EV_WAKE)) && !(setup && esp_wifi_ap_get_sta_list(&phones) == ESP_OK && phones.num > 0)) {     // 有手機正在設定時不打擾
                connect(ssid, pass);
            }
        }
    }
}

int wifi_start(void)
{
    static const char set[] = "abcdefghjkmnpqrstuvwxyz23456789";    // 不含容易看錯的字元
    uint8_t mac[6] = { 0 };
    esp_read_mac(mac, ESP_MAC_BASE);
    snprintf(s_info.ap_ssid, sizeof(s_info.ap_ssid), "HRTF-DAC-%02X%02X", mac[4], mac[5]);
    for (size_t i = 0; i < 10U; i++) {
        s_info.ap_pass[i] = set[esp_random() % (sizeof(set) - 1U)];
    }
    s_ev = xEventGroupCreate();
    esp_err_t err = s_ev ? esp_netif_init() : ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        err = esp_event_loop_create_default();
        err = err == ESP_ERR_INVALID_STATE ? ESP_OK : err;      // 已經建立
    }
    err = err == ESP_OK ? esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL) : err;
    err = err == ESP_OK ? esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, NULL) : err;
    err = err == ESP_OK ? esp_event_handler_register(ESP_HOSTED_EVENT, ESP_HOSTED_EVENT_TRANSPORT_FAILURE, on_radio_lost, NULL) : err;
    if (err != ESP_OK) {
        return err;
    }
    s_sta = esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();
    char name[64];
    settings_get_device_name(name, sizeof(name));
    wifi_set_hostname(name);
    // 會寫 flash，堆疊不能放 PSRAM；放 LP RAM，把可供 DMA 的內部記憶體留給 SDIO
    return xTaskCreatePinnedToCoreWithCaps(wifi_task, "wifi_mgr", 6144, NULL, 3, NULL, 0, MALLOC_CAP_RTCRAM) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

void wifi_set_active(bool on)
{
    if (atomic_exchange(&s_active, on) != on) {
        xEventGroupSetBits(s_ev, EV_WAKE);
    }
}

// =============================================================================
// ap2_core 使用
// =============================================================================
void wifi_get_mac_str(char *out, size_t len)
{
    uint8_t m[6] = { 0 };
    esp_read_mac(m, ESP_MAC_BASE);
    snprintf(out, len, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

void wifi_sanitize_hostname(const char *name, char *out, size_t out_len)
{
    size_t n = 0;
    const size_t cap = out_len > WIFI_HOSTNAME_MAX_LEN ? WIFI_HOSTNAME_MAX_LEN : (out_len ? out_len - 1U : 0U);
    for (; name && *name && n < cap; name++) {
        const unsigned char c = (unsigned char)*name;
        if (c < 0x80U && isalnum(c)) {
            out[n++] = (char)tolower(c);
        } else if (n > 0U && out[n - 1U] != '-') {
            out[n++] = '-';
        }
    }
    while (n > 0U && out[n - 1U] == '-') {
        n--;
    }
    if (out_len > 0U) {
        out[n] = '\0';
        if (n == 0U) {
            strlcpy(out, "hrtf-dac", out_len);      // 名稱全是中文時
        }
    }
}

void wifi_set_hostname(const char *device_name)
{
    char host[WIFI_HOSTNAME_MAX_LEN + 1];
    wifi_sanitize_hostname(device_name, host, sizeof(host));
    if (s_sta) {
        esp_netif_set_hostname(s_sta, host);
    }
}
