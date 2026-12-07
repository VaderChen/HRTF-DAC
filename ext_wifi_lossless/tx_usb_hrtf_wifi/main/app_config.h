#pragma once

#include <stdint.h>

// =============================================================================
// 1. 音訊串流規格 (44.1 kHz / 16-bit / 5.1 6聲道輸入 -> 2.0 無損立體聲 Wi-Fi 發射)
// =============================================================================
#define AUDIO_SAMPLE_RATE           44100U
#define AUDIO_BIT_DEPTH             16U
#define AUDIO_BYTES_PER_SAMPLE      2U

#define AUDIO_IN_CHANNELS           6U
#define AUDIO_CH_FL                 0
#define AUDIO_CH_FR                 1
#define AUDIO_CH_FC                 2
#define AUDIO_CH_LFE                3
#define AUDIO_CH_SL                 4
#define AUDIO_CH_SR                 5

#define AUDIO_OUT_CHANNELS          2U

// =============================================================================
// 2. HRTF DSP 參數設定
// =============================================================================
#define HRTF_DIR_CHANNELS           5U
#define HRTF_FIR_TAPS               128U
#define DSP_BLOCK_FRAMES            64U     // 每次 DSP 處理 64 幀 (4 次 = 256 幀湊滿一包 UDP)

#define HRTF_LFE_GAIN               0.70794578f
#define HRTF_MASTER_HEADROOM_GAIN   0.50f

// =============================================================================
// 3. 無鎖環形緩衝區設定 (Core 0 USB -> Core 1 DSP)
// =============================================================================
#define RING_BUF_CAPACITY_FRAMES    2048U   // ~46.4 ms
#define RING_BUF_PREFILL_FRAMES     256U    // ~5.8 ms (一包 UDP 大小即開播，壓低端到端延遲)

// =============================================================================
// 4. Wi-Fi SoftAP 點對點無損傳輸設定 (TX 建立專屬熱點，RX 直連)
// =============================================================================
#define WIFI_AP_SSID                "ESP32_HRTF_51"
#define WIFI_AP_PASSWORD            "hrtf51lossless"
#define WIFI_AP_CHANNEL             6       // 固定頻道減少干擾
#define WIFI_AP_MAX_CONN            2

// =============================================================================
// 5. FreeRTOS 雙核心任務配置
//    Core 0: TinyUSB UAC2 + Wi-Fi 驅動 + LwIP + UDP 發送任務
//    Core 1: 專責 HRTF DSP 運算 (零無線中斷干擾)
// =============================================================================
#define DSP_TASK_CORE               1
#define DSP_TASK_PRIORITY           6
#define DSP_TASK_STACK_SIZE         8192

#define WIFI_TX_TASK_CORE           0
#define WIFI_TX_TASK_PRIORITY       5
#define WIFI_TX_TASK_STACK_SIZE     4096
