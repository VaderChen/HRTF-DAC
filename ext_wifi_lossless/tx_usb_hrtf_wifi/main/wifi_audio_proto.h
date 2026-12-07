#pragma once

#include <stdint.h>

// =============================================================================
// Wi-Fi 無損立體聲 UDP 封包協定 (TX 與 RX 雙端共用)
// -----------------------------------------------------------------------------
// - 音訊格式：44.1 kHz / 48 kHz (自動連動切換) / 16-bit / 2ch 交錯 PCM (100% 無損)
// - 每包幀數：256 stereo frames = 1024 bytes 音訊負載 (~5.33~5.80 ms / packet)
// - 封包總長：16 bytes 標頭 + 1024 bytes 負載 = 1040 bytes (< 1460B MTU，零分片)
// =============================================================================

#define WIFI_AUDIO_UDP_PORT         5004    // TX -> RX 單播音訊資料埠
#define WIFI_AUDIO_CTRL_PORT        5005    // RX -> TX 心跳註冊埠

#define WIFI_AUDIO_MAGIC            0x48525446UL  // "HRTF"
#define WIFI_CTRL_HELLO_MAGIC       0x48454C4FUL  // "HELO"

#define WIFI_AUDIO_PKT_FRAMES       256U
#define WIFI_AUDIO_PKT_PCM_SAMPLES  (WIFI_AUDIO_PKT_FRAMES * 2U)

#define WIFI_AUDIO_FLAG_MUTED       (1U << 0)

typedef struct __attribute__((packed)) {
    uint32_t magic;                                 // 固定 WIFI_AUDIO_MAGIC
    uint32_t seq;                                   // 遞增封包序號
    uint32_t sample_rate_hz;                        // 目前取樣率 (44100 或 48000，供 RX 同步切換)
    uint16_t n_frames;                              // 本封包有效立體聲幀數 (預設 256)
    uint16_t flags;                                 // 旗標 (bit0: 靜音)
    int16_t  pcm[WIFI_AUDIO_PKT_PCM_SAMPLES];       // 256 幀交錯立體聲 PCM (1024 bytes)
} wifi_audio_packet_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;                                 // 固定 WIFI_CTRL_HELLO_MAGIC
    uint16_t audio_port;                            // RX 監聽音訊資料的 UDP 埠號 (5004)
    uint16_t reserved;
} wifi_ctrl_hello_t;
