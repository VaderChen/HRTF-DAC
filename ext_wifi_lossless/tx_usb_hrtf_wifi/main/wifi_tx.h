#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "wifi_audio_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

// 初始化 Wi-Fi SoftAP (低延遲關閉省電模式) 並啟動 Core 0 UDP 發送任務
esp_err_t wifi_tx_init(void);

// 由 Core 1 HRTF DSP 呼叫：將打包好的 256-frame 立體聲 PCM 封包送入發送佇列 (非阻塞)
bool wifi_tx_submit_packet(const int16_t *stereo_pcm, uint16_t n_frames, uint32_t sample_rate_hz, bool muted);

// 查詢目前是否有接收端 (RX) 連線並註冊成功
bool wifi_tx_is_peer_connected(void);

// 取得累計發送封包數與丟棄數 (供診斷日誌使用)
void wifi_tx_get_stats(uint32_t *sent_pkts, uint32_t *dropped_pkts);

#ifdef __cplusplus
}
#endif
