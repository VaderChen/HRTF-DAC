#pragma once

#include <stdint.h>

// =============================================================================
// ESP32-P4-WIFI6-Touch-LCD-4.3 + GY-PCM5102 專案設定
// =============================================================================

// --- 音訊格式：USB 5.1 / 7.1 / 7.1.4 (44.1、48 kHz) -> 雙耳立體聲；USB 立體聲 (44.1 ~ 384 kHz) -> 直通 ---
#define AUDIO_RATE_44K1             44100U
#define AUDIO_RATE_48K              48000U
#define AUDIO_RATE_DEFAULT          AUDIO_RATE_48K
#define AUDIO_OUT_CHANNELS          2U
// 內部固定 12 聲道 (格式沒有的聲道為零)；USB 封包的聲道順序由 usb_audio.c 轉換成此順序
#define AUDIO_IN_CHANNELS           12U
#define AUDIO_CH_FL                 0
#define AUDIO_CH_FR                 1
#define AUDIO_CH_FC                 2
#define AUDIO_CH_LFE                3
#define AUDIO_CH_SL                 4       // 5.1：環繞 (110 度)；7.1：側環繞 (90 度)
#define AUDIO_CH_SR                 5
#define AUDIO_CH_BL                 6       // 7.1：後環繞 (135 度)
#define AUDIO_CH_BR                 7
#define AUDIO_CH_TFL                8       // 7.1.4：天花板前左、前右、後左、後右
#define AUDIO_CH_TFR                9
#define AUDIO_CH_TBL                10
#define AUDIO_CH_TBR                11

// --- 播放控制：由電腦或手機執行，板子只送出指令 ---
typedef enum { MEDIA_PREV, MEDIA_PLAY_PAUSE, MEDIA_NEXT, MEDIA_KEYS } media_key_t;

// --- DSP 區塊：128 樣本 (48 kHz 為 2.67 ms) ---
#define DSP_BLOCK_FRAMES            128U
#define HRTF_EAR_CHANNELS           7U      // 耳朵高度：FL, FR, FC, SL, SR, BL, BR (LFE 走獨立低通)
#define HRTF_TOP_CHANNELS           4U      // 天花板：TFL, TFR, TBL, TBR
#define HRTF_DIR_CHANNELS           (HRTF_EAR_CHANNELS + HRTF_TOP_CHANNELS)
#define HRTF_DATA_CHANNELS          9U      // BRIR 資料：前 5 個為 5.1，另加 7.1 的 SL, SR, BL, BR；天花板接在後面
#define HRTF_IR_TAPS                1536U   // BRIR 長度 (直達 + 早期反射)，之後由 FDN 接手
#define HRTF_IR_PARTS               (HRTF_IR_TAPS / DSP_BLOCK_FRAMES)
// 7.1.4：側 / 後聲道縮短為 8 段，空出的 4 段給天花板聲道，記憶體與運算量維持和 7.1 相同
#define HRTF_TOP_PARTS              4U
#define HRTF_SURR_PARTS_714         (HRTF_IR_PARTS - HRTF_TOP_PARTS)
#define HRTF_TOP_TAPS               (HRTF_TOP_PARTS * DSP_BLOCK_FRAMES)

// --- USB -> DSP 環形緩衝區 ---
#define RING_BUF_WORDS              6144U   // 12 聲道 512 幀 (10.7 ms)，或立體聲 3072 幀 (384 kHz 為 8 ms)
#define RING_BUF_PREFILL_FRAMES     320U    // 起播預填與時脈追蹤的目標水位：6.7 ms (立體聲見 audio_task.c)

// --- GY-PCM5102 接線 (40-pin 排針同一排的連續腳位) ---
//   Pin  8 = GPIO2 -> BCK      Pin 12 = GPIO3 -> LCK (背面標 RCK)
//   Pin 14 = GPIO4 -> DIN      Pin 10 = GND   -> GND (SCK 也接 GND)
//   Pin  1 = 5V    -> VIN
//   GPIO7~13、26、27、39~44、53 已被觸控、音訊晶片、螢幕與 SD 卡使用，請勿改用
#define I2S_PIN_BCLK                2
#define I2S_PIN_LRC                 3
#define I2S_PIN_DOUT                4
#define I2S_DMA_DESC_NUM            4       // 48 kHz：4 x 128 幀 = 10.7 ms；更高的輸出取樣率見 audio_task.c
#define I2S_DMA_FRAME_NUM           128

// --- FreeRTOS 任務配置：Core 1 專責 DSP，Core 0 處理 USB / 畫面 / 指令 ---
#define DSP_TASK_CORE               1
#define DSP_TASK_PRIORITY           20
#define DSP_TASK_STACK_SIZE         8192
#define USB_TASK_CORE               0
#define USB_TASK_PRIORITY           15
#define USB_TASK_STACK_SIZE         4096
#define CTRL_TASK_CORE              0       // BRIR 重建、設定儲存、CDC 指令
#define CTRL_TASK_PRIORITY          3
#define CTRL_TASK_STACK_SIZE        12288
#define UI_TASK_CORE                0
#define UI_TASK_PRIORITY            4
#define ROTATE_TASK_STACK_SIZE      8192    // 換方向時重建畫面，完成後釋放
