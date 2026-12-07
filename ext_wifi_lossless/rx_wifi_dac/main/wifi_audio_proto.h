#pragma once

#include <stdint.h>

// =============================================================================
// Wi-Fi 無損立體聲 UDP 封包協定 (與 TX 端完全一致)
// =============================================================================

#define WIFI_AUDIO_UDP_PORT         5004    // TX -> RX 單播音訊資料埠
#define WIFI_AUDIO_CTRL_PORT        5005    // RX -> TX 心跳註冊埠

#define WIFI_AUDIO_MAGIC            0x48525446UL  // "HRTF"
#define WIFI_CTRL_HELLO_MAGIC       0x48454C4FUL  // "HELO"

#define WIFI_AUDIO_PKT_FRAMES       256U
#define WIFI_AUDIO_PKT_PCM_SAMPLES  (WIFI_AUDIO_PKT_FRAMES * 2U)

#define WIFI_AUDIO_FLAG_MUTED       (1U << 0)

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint32_t seq;
    uint16_t n_frames;
    uint16_t flags;
    int16_t  pcm[WIFI_AUDIO_PKT_PCM_SAMPLES];
} wifi_audio_packet_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t audio_port;
    uint16_t reserved;
} wifi_ctrl_hello_t;
