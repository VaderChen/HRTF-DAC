#pragma once

// TinyUSB 組態：ESP32-P4 USB 2.0 High-Speed (RHPORT1，板上標示「USB」的 Type-C)
// 複合裝置 = UAC2 揚聲器 (5.1 / 7.1 / 7.1.4：24-bit、44.1 與 48 kHz；立體聲：24 或 32-bit、44.1 ~ 384 kHz) + CDC 指令列 + HID 媒體鍵
#include "sdkconfig.h"

#ifndef CFG_TUSB_MCU
#define CFG_TUSB_MCU                OPT_MCU_ESP32P4
#endif
#define CFG_TUSB_OS                 OPT_OS_FREERTOS
#define CFG_TUSB_OS_INC_PATH        freertos/
#define CFG_TUSB_RHPORT1_MODE       (OPT_MODE_DEVICE | OPT_MODE_HIGH_SPEED)
#define CFG_TUD_ENABLED             1
#define CFG_TUD_MAX_SPEED           OPT_MODE_HIGH_SPEED
#define CFG_TUD_ENDPOINT0_SIZE      64

#ifndef CFG_TUSB_MEM_SECTION
#define CFG_TUSB_MEM_SECTION
#endif
#ifndef CFG_TUSB_MEM_ALIGN
#define CFG_TUSB_MEM_ALIGN          __attribute__((aligned(4)))
#endif

#define CFG_TUD_AUDIO               1
#define CFG_TUD_CDC                 1
#define CFG_TUD_MSC                 0
#define CFG_TUD_HID                 1       // 上一首、播放／暫停、下一首
#define CFG_TUD_HID_EP_BUFSIZE      8
#define CFG_TUD_MIDI                0
#define CFG_TUD_VENDOR              0

// --- UAC2：2、6、8 或 12 聲道，每個樣本 32-bit slot ---
#define UAC_MAX_CHANNELS            12
#define UAC_BYTES_PER_SAMPLE        4
// 每 125 us 一個封包：48 kHz 標稱 6 幀、384 kHz 標稱 48 幀，各預留 1 幀
#define UAC_EP_SIZE(ch, fs)         (((fs) / 8000 + 1) * (ch) * UAC_BYTES_PER_SAMPLE)
#define UAC_EP_SIZE_MULTI(ch)       UAC_EP_SIZE(ch, 48000)
#define UAC_EP_SIZE_STEREO          UAC_EP_SIZE(2, 384000)

// 各格式的描述符長度不同，由 usb_descriptors.c 於連線前設定 (TinyUSB 僅在執行期讀取此值)
#include <stdint.h>
extern uint16_t g_uac_desc_len;
#define CFG_TUD_AUDIO_FUNC_1_DESC_LEN       g_uac_desc_len
#define CFG_TUD_AUDIO_FUNC_1_CTRL_BUF_SZ    128     // 立體聲的取樣率清單：2 + 8 x 12 位元組
#define CFG_TUD_AUDIO_ENABLE_EP_OUT         1
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP    1       // 告訴電腦每個微幀要送多少樣本：以板子的時脈為準
#define CFG_TUD_AUDIO_ENABLE_INTERRUPT_EP   1       // 在板子上調音量時通知電腦
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX  (UAC_EP_SIZE_STEREO > UAC_EP_SIZE_MULTI(UAC_MAX_CHANNELS) ? UAC_EP_SIZE_STEREO : UAC_EP_SIZE_MULTI(UAC_MAX_CHANNELS))
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ (CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX * 8)

#define CFG_TUD_CDC_RX_BUFSIZE      512
#define CFG_TUD_CDC_TX_BUFSIZE      4096
#define CFG_TUD_CDC_EP_BUFSIZE      512
