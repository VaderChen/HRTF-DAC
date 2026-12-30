// ESP32-P4-WIFI6-Touch-LCD-4.3 + GY-PCM5102：USB 5.1 / 7.1 或 AirPlay 立體聲 -> 雙耳 HRTF -> 32-bit I2S
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "audio_input.h"
#include "audio_task.h"
#include "control.h"
#include "hrtf_engine.h"
#include "ui.h"

static const char *TAG = "main";

extern const uint8_t brir_start[] asm("_binary_brir_data_bin_start");
extern const uint8_t brir_end[]   asm("_binary_brir_data_bin_end");

static ring_t s_ring;

void app_main(void)
{
    control_load_settings();

    const int64_t t0 = esp_timer_get_time();
    if (!hrtf_engine_init(brir_start, (size_t)(brir_end - brir_start), AUDIO_RATE_DEFAULT)) {
        ESP_LOGE(TAG, "HRTF engine init failed (BRIR data or memory)");
        abort();
    }
    ESP_LOGI(TAG, "HRTF engine ready in %d ms, internal RAM free %u", (int)((esp_timer_get_time() - t0) / 1000),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    audio_task_start(&s_ring);
    hrtf_params_t p;
    hrtf_engine_get_params(&p);
    audio_input_start(&s_ring, p.layout);
    control_start();
    ui_start();             // 畫面最後啟動：即使螢幕初始化失敗，聲音仍可運作
}
