#include "wifi_tx.h"
#include "app_config.h"

#include <string.h>
#include <errno.h>
#include <stdatomic.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

#include "esp_wifi.h"
#include "esp_idf_version.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs_flash.h"

#include "lwip/sockets.h"
#include "lwip/netdb.h"

static const char *TAG = "WIFI_TX";

#define TX_QUEUE_DEPTH          12      // 12 包 × 5.8ms ≈ 70ms 緩衝佇列
#define PEER_TIMEOUT_US         5000000LL

static QueueHandle_t s_tx_queue = NULL;
static _Atomic bool     s_peer_active = false;
static _Atomic uint32_t s_sent_pkts   = 0;
static _Atomic uint32_t s_drop_pkts   = 0;

static void wifi_ap_event_handler(void *arg, esp_event_base_t event_base,
                                  int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STACONNECTED) {
        wifi_event_ap_staconnected_t *ev = (wifi_event_ap_staconnected_t *)event_data;
        ESP_LOGI(TAG, "RX station connected (AID=%d), waiting for UDP HELLO...", ev->aid);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        wifi_event_ap_stadisconnected_t *ev = (wifi_event_ap_stadisconnected_t *)event_data;
        ESP_LOGW(TAG, "RX station disconnected (AID=%d)", ev->aid);
        atomic_store(&s_peer_active, false);
    }
}

static void wifi_tx_task(void *pvParameters)
{
    (void)pvParameters;

    // 1. 建立 UDP 發送端 Socket (單播至 RX 音訊埠)
    int tx_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (tx_sock < 0) {
        ESP_LOGE(TAG, "Failed to create TX UDP socket: errno %d", errno);
        vTaskDelete(NULL);
        return;
    }

    // 設定 DSCP / TOS 為 Voice (EF, 0xB8) 讓 802.11e WMM 給予最高無線優先權
    int tos = 0xB8;
    setsockopt(tx_sock, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));

    // 2. 建立控制埠 Socket (接收 RX 的 HELLO 心跳以取得單播 IP)
    int ctrl_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    struct sockaddr_in ctrl_addr = {
        .sin_family      = AF_INET,
        .sin_port        = htons(WIFI_AUDIO_CTRL_PORT),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    bind(ctrl_sock, (struct sockaddr *)&ctrl_addr, sizeof(ctrl_addr));

    // 設為非阻塞，讓主迴圈能同時處理音訊封包發送與心跳檢查
    int flags = fcntl(ctrl_sock, F_GETFL, 0);
    fcntl(ctrl_sock, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_in rx_dest_addr = {0};
    rx_dest_addr.sin_family = AF_INET;
    int64_t last_hello_us = 0;

    wifi_audio_packet_t pkt;
    uint32_t seq = 0;

    ESP_LOGI(TAG, "Wi-Fi UDP TX task running on Core %d (SoftAP SSID: %s)",
             xPortGetCoreID(), WIFI_AP_SSID);

    while (1) {
        // 檢查是否收到 RX 的 HELLO 註冊心跳
        wifi_ctrl_hello_t hello;
        struct sockaddr_in src_addr;
        socklen_t src_len = sizeof(src_addr);
        ssize_t rlen = recvfrom(ctrl_sock, &hello, sizeof(hello), 0,
                                (struct sockaddr *)&src_addr, &src_len);
        if (rlen == sizeof(hello) && hello.magic == WIFI_CTRL_HELLO_MAGIC) {
            bool was_active = atomic_load(&s_peer_active);
            rx_dest_addr.sin_addr = src_addr.sin_addr;
            rx_dest_addr.sin_port = htons(hello.audio_port ? hello.audio_port : WIFI_AUDIO_UDP_PORT);
            last_hello_us = esp_timer_get_time();
            atomic_store(&s_peer_active, true);
            if (!was_active) {
                ESP_LOGI(TAG, "RX registered at %s:%u -> Unicast lossless stream ON!",
                         inet_ntoa(rx_dest_addr.sin_addr), ntohs(rx_dest_addr.sin_port));
            }
        }

        // 若超過 5 秒未收到 RX 心跳，暫停發送避免堆積 ARP/TX 緩衝區
        if (atomic_load(&s_peer_active) &&
            (esp_timer_get_time() - last_hello_us) > PEER_TIMEOUT_US) {
            atomic_store(&s_peer_active, false);
            ESP_LOGW(TAG, "RX heartbeat timeout, pausing UDP stream");
        }

        // 等待 Core 1 送來的 256-frame 音訊封包 (最多等 20ms 以便定期輪詢心跳)
        if (xQueueReceive(s_tx_queue, &pkt, pdMS_TO_TICKS(20)) == pdTRUE) {
            if (!atomic_load(&s_peer_active)) {
                continue;
            }
            pkt.magic = WIFI_AUDIO_MAGIC;
            pkt.seq   = seq++;

            ssize_t err = sendto(tx_sock, &pkt, sizeof(pkt), 0,
                                 (struct sockaddr *)&rx_dest_addr, sizeof(rx_dest_addr));
            if (err == sizeof(pkt)) {
                atomic_fetch_add(&s_sent_pkts, 1);
            } else {
                atomic_fetch_add(&s_drop_pkts, 1);
            }
        }
    }
}

esp_err_t wifi_tx_init(void)
{
    // 1. 初始化 NVS (Wi-Fi 校準資料需要)
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_ap_event_handler, NULL, NULL));

    wifi_config_t ap_cfg = {
        .ap = {
            .ssid           = WIFI_AP_SSID,
            .ssid_len       = strlen(WIFI_AP_SSID),
            .channel        = WIFI_AP_CHANNEL,
            .password       = WIFI_AP_PASSWORD,
            .max_connection = WIFI_AP_MAX_CONN,
            .authmode       = WIFI_AUTH_WPA2_PSK,
            .pmf_cfg = {
                .required = false,
            },
        },
    };

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    // 關鍵低延遲設定：強制關閉 Wi-Fi 省電模式並使用 20MHz 穩定頻寬
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    ESP_ERROR_CHECK(esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW20));
#else
    ESP_ERROR_CHECK(esp_wifi_set_bandwidth(WIFI_IF_AP, WIFI_BW_HT20));
#endif

    // 建立 Core 1 -> Core 0 封包傳遞佇列
    s_tx_queue = xQueueCreate(TX_QUEUE_DEPTH, sizeof(wifi_audio_packet_t));
    if (!s_tx_queue) {
        return ESP_ERR_NO_MEM;
    }

    BaseType_t ok = xTaskCreatePinnedToCore(
        wifi_tx_task,
        "wifi_tx_task",
        WIFI_TX_TASK_STACK_SIZE,
        NULL,
        WIFI_TX_TASK_PRIORITY,
        NULL,
        WIFI_TX_TASK_CORE
    );
    return (ok == pdPASS) ? ESP_OK : ESP_FAIL;
}

bool wifi_tx_submit_packet(const int16_t *stereo_pcm, uint16_t n_frames, uint32_t sample_rate_hz, bool muted)
{
    if (!s_tx_queue || n_frames > WIFI_AUDIO_PKT_FRAMES) {
        return false;
    }

    wifi_audio_packet_t pkt;
    pkt.magic          = WIFI_AUDIO_MAGIC;
    pkt.seq            = 0; // 由 Core 0 發送端統一填入遞增序號
    pkt.sample_rate_hz = sample_rate_hz;
    pkt.n_frames       = n_frames;
    pkt.flags          = muted ? WIFI_AUDIO_FLAG_MUTED : 0;
    memcpy(pkt.pcm, stereo_pcm, n_frames * AUDIO_OUT_CHANNELS * sizeof(int16_t));

    // 非阻塞送入佇列，絕不卡住 Core 1 即時 DSP
    if (xQueueSend(s_tx_queue, &pkt, 0) != pdTRUE) {
        atomic_fetch_add(&s_drop_pkts, 1);
        return false;
    }
    return true;
}

bool wifi_tx_is_peer_connected(void)
{
    return atomic_load(&s_peer_active);
}

void wifi_tx_get_stats(uint32_t *sent_pkts, uint32_t *dropped_pkts)
{
    if (sent_pkts)    *sent_pkts    = atomic_load(&s_sent_pkts);
    if (dropped_pkts) *dropped_pkts = atomic_load(&s_drop_pkts);
}
