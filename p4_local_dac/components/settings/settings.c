#include "settings.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>
#include "nvs.h"

#define NS "airplay"

static _Atomic float s_volume = -15.0f;     // 首次使用：約一半音量
static float s_saved_volume = -15.0f;

static esp_err_t get_str(const char *key, char *out, size_t cap)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        err = nvs_get_str(h, key, out, &cap);
        nvs_close(h);
    }
    return err;
}

esp_err_t settings_init(void)
{
    nvs_handle_t h;
    int32_t v;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_i32(h, "vol_db10", &v) == ESP_OK) {
            s_saved_volume = (float)v / 10.0f;
            atomic_store(&s_volume, s_saved_volume);
        }
        nvs_close(h);
    }
    return ESP_OK;
}

esp_err_t settings_get_device_name(char *name, size_t len)
{
    if (name == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (get_str("name", name, len) != ESP_OK || name[0] == '\0') {
        strlcpy(name, SETTINGS_DEFAULT_NAME, len);
    }
    return ESP_OK;
}

esp_err_t settings_set_device_name(const char *name)
{
    nvs_handle_t h;
    esp_err_t err = name && name[0] ? nvs_open(NS, NVS_READWRITE, &h) : ESP_ERR_INVALID_ARG;
    if (err == ESP_OK) {
        err = nvs_set_str(h, "name", name);
        err = err == ESP_OK ? nvs_commit(h) : err;
        nvs_close(h);
    }
    return err;
}

esp_err_t settings_get_volume(float *db)
{
    *db = atomic_load(&s_volume);
    return ESP_OK;
}

esp_err_t settings_set_volume(float db)
{
    if (!isfinite(db)) {
        return ESP_ERR_INVALID_ARG;
    }
    atomic_store(&s_volume, db);
    return ESP_OK;
}

esp_err_t settings_persist_volume(void)
{
    const float v = atomic_load(&s_volume);
    if (v == s_saved_volume) {
        return ESP_OK;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_i32(h, "vol_db10", (int32_t)lroundf(v * 10.0f));
        err = err == ESP_OK ? nvs_commit(h) : err;
        nvs_close(h);
    }
    if (err == ESP_OK) {
        s_saved_volume = v;
    }
    return err;
}

esp_err_t settings_get_wifi(char ssid[SETTINGS_SSID_CAP], char pass[SETTINGS_PASS_CAP])
{
    esp_err_t err = get_str("ssid", ssid, SETTINGS_SSID_CAP);
    if (err == ESP_OK && ssid[0] == '\0') {
        err = ESP_ERR_NOT_FOUND;
    }
    return err == ESP_OK ? get_str("pass", pass, SETTINGS_PASS_CAP) : err;
}

esp_err_t settings_set_wifi(const char *ssid, const char *pass)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_str(h, "ssid", ssid);
        err = err == ESP_OK ? nvs_set_str(h, "pass", pass) : err;
        err = err == ESP_OK ? nvs_commit(h) : err;
        nvs_close(h);
    }
    return err;
}
