#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include "sdkconfig.h"
#include "uac_config.h"
#include "uac_descriptors.h"

// =============================================================================
// TinyUSB 自訂組態：ESP32-S3 複合裝置 (UAC2 5.1 聲道揚聲器 + CDC 除錯序列埠)
// =============================================================================
#ifndef CFG_TUSB_MCU
#define CFG_TUSB_MCU                OPT_MCU_ESP32S3
#endif
#define CFG_TUSB_OS                 OPT_OS_FREERTOS
#define CFG_TUSB_OS_INC_PATH        freertos/
#define CFG_TUSB_RHPORT0_MODE       (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#define CFG_TUD_ENABLED             1
#define CFG_TUD_ENDPOINT0_SIZE      64

#ifndef CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_SECTION
#endif
#ifndef CFG_TUSB_MEM_ALIGN
#define CFG_TUSB_MEM_ALIGN          __attribute__((aligned(4)))
#endif

// 啟用類別驅動：1 組 UAC2 音訊 + 1 組 CDC 虛擬序列埠
#define CFG_TUD_AUDIO               1
#define CFG_TUD_CDC                 1
#define CFG_TUD_MSC                 0
#define CFG_TUD_HID                 0
#define CFG_TUD_MIDI                0
#define CFG_TUD_VENDOR              0

// =============================================================================
// UAC2 5.1 聲道揚聲器設定 (支援 44.1 kHz / 48 kHz 動態切換, 16-bit, 6 聲道)
// =============================================================================
#define CFG_TUD_AUDIO_FUNC_1_DESC_LEN                 152
#define CFG_TUD_AUDIO_FUNC_1_N_FORMATS                1
#define CFG_TUD_AUDIO_FUNC_1_N_AS_INT                 1
#define CFG_TUD_AUDIO_FUNC_1_MAX_SAMPLE_RATE          48000
#define CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX            6
#define CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_TX            0

#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_RX  2
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_RX          16
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_N_BYTES_PER_SAMPLE_TX  2
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_RESOLUTION_TX          16
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_FRAME_SZ_RX            (2 * 6)
#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_FRAME_SZ_TX            0

// SPK OUT EP: 以最高 48kHz 計算 (48 + 2) * 12 = 600 bytes/ms (< 1023B USB Full-Speed 上限)
// 注意：usb_device_uac.c 會無條件編譯 feedback 與 tx_done 回呼，故保留 EP_IN / FEEDBACK 巨集開啟
#define CFG_TUD_AUDIO_ENABLE_EP_OUT                   1
#define CFG_TUD_AUDIO_ENABLE_EP_IN                    1
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP              1
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_FORMAT_CORRECTION 1

#define CFG_TUD_AUDIO_FUNC_1_FORMAT_1_EP_SZ_OUT       ((48000 / 1000 + 2) * 12)
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX            CFG_TUD_AUDIO_FUNC_1_FORMAT_1_EP_SZ_OUT
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ         (CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX * 8)

// 停用麥克風端點，保留最小佔位大小供 usb_device_uac.c 結構編譯通過
#define CFG_TUD_AUDIO_FUNC_1_EP_IN_SZ_MAX             4
#define CFG_TUD_AUDIO_FUNC_1_EP_IN_SW_BUF_SZ          4

#define CFG_TUD_AUDIO_FUNC_1_CTRL_BUF_SZ              64

// =============================================================================
// CDC 除錯序列埠緩衝區設定
// =============================================================================
#define CFG_TUD_CDC_RX_BUFSIZE      256
#define CFG_TUD_CDC_TX_BUFSIZE      1024
#define CFG_TUD_CDC_EP_BUFSIZE      64

#ifdef __cplusplus
}
#endif
