#pragma once

#include <stdint.h>

// =============================================================================
// Wi-Fi 無損立體聲 UDP 封包協定 (TX 與 RX 雙端共用)
// -----------------------------------------------------------------------------
// - 音訊格式：44.1 kHz / 16-bit / 2ch 交錯 PCM (100% 無損，無壓縮)
// - 每包幀數：256 stereo frames = 1024 bytes 音訊負載 (~5.80 ms / packet)
// - 封包總長：12 bytes 標頭 + 1024 bytes 負載 = 1036 bytes (< 1460B MTU，零分片)
// - 傳輸速率：172.27 packets/sec ≈ 1.43 Mbps (僅佔 802.11n 頻寬 < 10%)
// =============================================================================

#define WIFI_AUDIO_UDP_PORT         5004    // TX -> RX 單播音訊資料埠
#define WIFI_AUDIO_CTRL_PORT        5005    // RX -> TX 心跳註冊埠 (讓 TX 取得 RX 單播 IP)

#define WIFI_AUDIO_MAGIC            0x48525446UL  // "HRTF"
#define WIFI_CTRL_HELLO_MAGIC       0x48454C4FUL  // "HELO"

#define WIFI_AUDIO_PKT_FRAMES       256U
#define WIFI_AUDIO_PKT_PCM_SAMPLES  (WIFI_AUDIO_PKT_FRAMES * 2U)   // L, R 交錯共 512 個 int16

#define WIFI_AUDIO_FLAG_MUTED       (1U << 0)

typedef struct __attribute__((packed)) {
    uint32_t magic;                                 // 固定 WIFI_AUDIO_MAGIC
    uint32_t seq;                                   // 遞增封包序號 (供 RX 偵測掉包與亂序)
    uint16_t n_frames;                              // 本封包有效立體聲幀數 (預設 256)
    uint16_t flags;                                 // 旗標 (bit0: 靜音)
    int16_t  pcm[WIFI_AUDIO_PKT_PCM_SAMPLES];       // 256 幀交錯立體聲 PCM (1024 bytes)
} wifi_audio_packet_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;                                 // 固定 WIFI_CTRL_HELLO_MAGIC
    uint16_t audio_port;                            // RX 監聽音訊資料的 UDP 埠號 (5004)
    uint16_t reserved;
} wifi_ctrl_hello_t;
