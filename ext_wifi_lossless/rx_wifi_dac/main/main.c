#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <inttypes.h>
#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "driver/i2s_std.h"

#include "lwip/sockets.h"
#include "lwip/netdb.h"

#include "app_config.h"
#include "wifi_audio_proto.h"
#include "jitter_buffer.h"
#include "asrc_drift.h"

static const char *TAG = "RX_MAIN";

#define WIFI_CONNECTED_BIT  BIT0
static EventGroupHandle_t s_wifi_ev = NULL;

static jitter_buffer_t s_jb;
static i2s_chan_handle_t s_i2s_tx_handle = NULL;

static _Atomic uint32_t s_rx_pkts         = 0;
static _Atomic uint32_t s_lost_pkts       = 0;
static _Atomic uint32_t s_active_sr_hz    = AUDIO_SAMPLE_RATE;
static _Atomic uint32_t s_reconfig_sr_req = 0;

// =============================================================================
// Wi-Fi STA 事件處理 (自動連線至 TX 的 SoftAP: ESP32_HRTF_51)
// =============================================================================
static void wifi_sta_event_handler(void *arg, esp_event_base_t event_base,
                                   int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        xEventGroupClearBits(s_wifi_ev, WIFI_CONNECTED_BIT);
        ESP_LOGW(TAG, "Disconnected from TX AP, retrying...");
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Connected to TX AP! Local IP: " IPSTR, IP2STR(&ev->ip_info.ip));
        xEventGroupSetBits(s_wifi_ev, WIFI_CONNECTED_BIT);
    }
}

static esp_err_t wifi_sta_init(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    s_wifi_ev = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_sta_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_sta_event_handler, NULL, NULL));

    wifi_config_t sta_cfg = {
        .sta = {
            .ssid     = WIFI_TARGET_SSID,
            .password = WIFI_TARGET_PASSWORD,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    // 關鍵低延遲設定：關閉 Wi-Fi 省電模式，避免 100~300ms Beacon 休眠抖動
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    return ESP_OK;
}

// =============================================================================
// I2S 初始化 (44.1 kHz / 16-bit Stereo -> PCM5102A DAC)
// =============================================================================
static esp_err_t i2s_dac_init(void)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num  = 8;
    chan_cfg.dma_frame_num = 128;
    chan_cfg.auto_clear    = true;

    ESP_ERROR_CHECK(i2s_new_channel(&chan_cfg, &s_i2s_tx_handle, NULL));

    i2s_std_config_t std_cfg = {
        .clk_cfg  = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_PIN_MCLK,
            .bclk = I2S_PIN_BCLK,
            .ws   = I2S_PIN_LRC,
            .dout = I2S_PIN_DOUT,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = { false, false, false },
        },
    };

    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_i2s_tx_handle, &std_cfg));
    ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_tx_handle));

    ESP_LOGI(TAG, "I2S PCM5102A ready (BCLK=GPIO%d, LRC=GPIO%d, DIN=GPIO%d)",
             I2S_PIN_BCLK, I2S_PIN_LRC, I2S_PIN_DOUT);
    return ESP_OK;
}

// =============================================================================
// Core 0: UDP 無損封包接收 + 定期發送 HELLO 心跳向 TX 註冊單播位址
// =============================================================================
static void rx_udp_task(void *pvParameters)
{
    (void)pvParameters;

    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) {
        ESP_LOGE(TAG, "Failed to create RX UDP socket: errno %d", errno);
        vTaskDelete(NULL);
        return;
    }

    // 設定接收逾時 200ms，確保在無封包時仍能定期送出 HELLO 心跳
    struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    // 加大 Socket RX 緩衝區以吸收短暫無線干擾突發
    int rcvbuf = 32768;
    setsockopt(sock, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    struct sockaddr_in bind_addr = {
        .sin_family      = AF_INET,
        .sin_port        = htons(WIFI_AUDIO_UDP_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    bind(sock, (struct sockaddr *)&bind_addr, sizeof(bind_addr));

    struct sockaddr_in tx_ctrl_addr = {
        .sin_family = AF_INET,
        .sin_port   = htons(WIFI_AUDIO_CTRL_PORT),
    };
    inet_aton(WIFI_TX_HOST_IP, &tx_ctrl_addr.sin_addr);

    wifi_ctrl_hello_t hello = {
        .magic      = WIFI_CTRL_HELLO_MAGIC,
        .audio_port = WIFI_AUDIO_UDP_PORT,
        .reserved   = 0,
    };

    static wifi_audio_packet_t pkt;
    bool     has_seq      = false;
    uint32_t expected_seq = 0;
    int64_t  last_hello   = 0;

    ESP_LOGI(TAG, "UDP RX task running on Core %d (port %u)",
             xPortGetCoreID(), (unsigned)WIFI_AUDIO_UDP_PORT);

    while (1) {
        // 每 1 秒向 TX (192.168.4.1:5005) 發送一次 HELLO 註冊心跳
        int64_t now_us = esp_timer_get_time();
        if ((xEventGroupGetBits(s_wifi_ev) & WIFI_CONNECTED_BIT) &&
            (now_us - last_hello) >= 1000000LL) {
            sendto(sock, &hello, sizeof(hello), 0,
                   (struct sockaddr *)&tx_ctrl_addr, sizeof(tx_ctrl_addr));
            last_hello = now_us;
        }

        ssize_t len = recvfrom(sock, &pkt, sizeof(pkt), 0, NULL, NULL);
        if (len != sizeof(pkt) || pkt.magic != WIFI_AUDIO_MAGIC) {
            continue;
        }

        // 檢查 TX 端是否切換了取樣率 (44.1 kHz <-> 48 kHz)
        if ((pkt.sample_rate_hz == 44100U || pkt.sample_rate_hz == 48000U) &&
            pkt.sample_rate_hz != atomic_load_explicit(&s_active_sr_hz, memory_order_relaxed)) {
            atomic_store_explicit(&s_active_sr_hz, pkt.sample_rate_hz, memory_order_relaxed);
            atomic_store_explicit(&s_reconfig_sr_req, pkt.sample_rate_hz, memory_order_release);
        }

        // 序號連續性檢查 (偵測掉包)
        if (has_seq && pkt.seq != expected_seq) {
            int32_t diff = (int32_t)(pkt.seq - expected_seq);
            if (diff > 0 && diff < 64) {
                atomic_fetch_add(&s_lost_pkts, (uint32_t)diff);
            }
        }
        has_seq = true;
        expected_seq = pkt.seq + 1U;
        atomic_fetch_add(&s_rx_pkts, 1);

        // 寫入無鎖 Jitter Buffer (若 TX 標記靜音則寫入靜音幀)
        uint32_t n = (pkt.n_frames <= WIFI_AUDIO_PKT_FRAMES) ? pkt.n_frames : WIFI_AUDIO_PKT_FRAMES;
        if (pkt.flags & WIFI_AUDIO_FLAG_MUTED) {
            static const stereo_frame_t zero_frames[WIFI_AUDIO_PKT_FRAMES] = {0};
            jb_write_frames(&s_jb, zero_frames, n);
        } else {
            jb_write_frames(&s_jb, (const stereo_frame_t *)pkt.pcm, n);
        }
    }
}

// =============================================================================
// Core 1: ASRC 時脈漂移補償 + I2S PCM5102A 即時播放任務
// =============================================================================
static void rx_play_task(void *pvParameters)
{
    (void)pvParameters;

    static int16_t out_block[I2S_PLAY_BLOCK_FRAMES * AUDIO_OUT_CHANNELS];
    static const int16_t silence[I2S_PLAY_BLOCK_FRAMES * AUDIO_OUT_CHANNELS] = {0};

    asrc_drift_t asrc;
    asrc_drift_init(&asrc);

    bool playing = false;
    int64_t last_stat_us = esp_timer_get_time();

    ESP_LOGI(TAG, "ASRC + I2S play task running on Core %d", xPortGetCoreID());

    while (1) {
        // 若收到 TX 端取樣率變更通知，動態重設 PCM5102A I2S 時脈並重新預填緩衝區
        uint32_t new_sr = atomic_exchange_explicit(&s_reconfig_sr_req, 0, memory_order_acquire);
        if (new_sr == 44100U || new_sr == 48000U) {
            i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(new_sr);
            i2s_channel_disable(s_i2s_tx_handle);
            ESP_ERROR_CHECK(i2s_channel_reconfig_std_clock(s_i2s_tx_handle, &clk_cfg));
            ESP_ERROR_CHECK(i2s_channel_enable(s_i2s_tx_handle));
            jb_init(&s_jb);
            asrc_drift_init(&asrc);
            playing = false;
            ESP_LOGI(TAG, "Synced RX I2S clock to TX sample rate -> %" PRIu32 " Hz", new_sr);
        }

        if (!playing) {
            // 啟動播放前先等 Jitter Buffer 預填至目標水位 (~23.2ms)
            if (jb_available_frames(&s_jb) >= JB_TARGET_FILL_FRAMES) {
                asrc_drift_init(&asrc);
                playing = true;
            } else {
                size_t written = 0;
                i2s_channel_write(s_i2s_tx_handle, silence, sizeof(silence),
                                  &written, portMAX_DELAY);
                continue;
            }
        }

        // 透過 ASRC 動態微調消費速度，將雙端晶振誤差鎖定在目標水位附近
        if (!asrc_drift_process(&asrc, &s_jb, out_block, I2S_PLAY_BLOCK_FRAMES)) {
            playing = false;
        }

        size_t written = 0;
        i2s_channel_write(s_i2s_tx_handle, out_block, sizeof(out_block),
                          &written, portMAX_DELAY);

        int64_t now_us = esp_timer_get_time();
        if ((now_us - last_stat_us) >= 2000000LL) {
            ESP_LOGI(TAG, "JB:%4lu/%u | Drift:%+.1f ppm | RX:%lu Lost:%lu | OVR:%lu UDR:%lu",
                     (unsigned long)jb_available_frames(&s_jb),
                     (unsigned)JB_CAPACITY_FRAMES,
                     asrc_drift_get_ppm(&asrc),
                     (unsigned long)atomic_load(&s_rx_pkts),
                     (unsigned long)atomic_load(&s_lost_pkts),
                     (unsigned long)atomic_load(&s_jb.overrun_count),
                     (unsigned long)atomic_load(&s_jb.underrun_count));
            last_stat_us = now_us;
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== Phase 2 RX: Lossless Wi-Fi UDP -> ASRC -> PCM5102A DAC ===");

    jb_init(&s_jb);
    ESP_ERROR_CHECK(i2s_dac_init());
    ESP_ERROR_CHECK(wifi_sta_init());

    xTaskCreatePinnedToCore(rx_udp_task, "rx_udp_task",
                            RX_NET_TASK_STACK_SIZE, NULL,
                            RX_NET_TASK_PRIORITY, NULL, RX_NET_TASK_CORE);

    xTaskCreatePinnedToCore(rx_play_task, "rx_play_task",
                            RX_PLAY_TASK_STACK_SIZE, NULL,
                            RX_PLAY_TASK_PRIORITY, NULL, RX_PLAY_TASK_CORE);
}
