#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// =============================================================================
// TinyUSB 自訂組態：ESP32-S3 複合裝置 (UAC2 5.1 聲道揚聲器 + CDC 除錯序列埠)
// =============================================================================

#define CFG_TUSB_MCU                OPT_MCU_ESP32S3
#define CFG_TUSB_OS                 OPT_OS_FREERTOS
#define CFG_TUSB_RHPORT0_MODE       OPT_MODE_DEVICE

// 裝置端點 0 緩衝區大小
#define CFG_TUD_ENDPOINT0_SIZE      64

// 啟用類別驅動：1 組 UAC2 音訊 + 1 組 CDC 虛擬序列埠
#define CFG_TUD_AUDIO               1
#define CFG_TUD_CDC                 1
#define CFG_TUD_MSC                 0
#define CFG_TUD_HID                 0
#define CFG_TUD_MIDI                0
#define CFG_TUD_VENDOR              0

// =============================================================================
// UAC2 5.1 聲道揚聲器設定 (44.1 kHz / 16-bit / 6 聲道)
// 每 1ms USB Full-Speed 訊框資料量：
//   44.1 * 6ch * 2B = 529.2 bytes/ms -> 最大 46 frames = 552 bytes/ms (< 1023B FS上限)
// =============================================================================
#define CFG_TUD_AUDIO_FUNC_1_SAMPLE_RATE              44100
#define CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX            6
#define CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX    2

// 端點最大封包大小 (預留 +1 frame 非同步/自適應餘裕：46 * 6 * 2 = 552 bytes)
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX \
    TUD_AUDIO_EP_SIZE(CFG_TUD_AUDIO_FUNC_1_SAMPLE_RATE, \
                      CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX, \
                      CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX)

// TinyUSB 內部 Software FIFO 大小 (建議至少 4~8 個 USB 訊框)
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ         (CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX * 8)

// 啟用接收端點 (Host -> ESP32-S3 Speaker)，停用麥克風端點以保留頻寬
#define CFG_TUD_AUDIO_ENABLE_EP_OUT                   1
#define CFG_TUD_AUDIO_ENABLE_EP_IN                    0
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP              0

// UAC2 控制緩衝區大小
#define CFG_TUD_AUDIO_FUNC_1_CTRL_BUF_SZ              64

// 描述符長度宣告（必須與 usb_descriptors.c 中實際長度完全一致）
#define CFG_TUD_AUDIO_FUNC_1_DESC_LEN                 152

// =============================================================================
// CDC 除錯序列埠緩衝區設定
// =============================================================================
#define CFG_TUD_CDC_RX_BUFSIZE      256
#define CFG_TUD_CDC_TX_BUFSIZE      1024
#define CFG_TUD_CDC_EP_BUFSIZE      64

#ifdef __cplusplus
}
#endif
