#pragma once

#include <stdint.h>
#include "driver/gpio.h"
#include "sdkconfig.h"

// =============================================================================
// 1. 音訊規格 (必須與 TX 端完全一致：44.1 kHz / 16-bit / 2ch Stereo)
// =============================================================================
#define AUDIO_SAMPLE_RATE           44100U
#define AUDIO_OUT_CHANNELS          2U

// =============================================================================
// 2. Wi-Fi 連線設定 (直連發射端 TX 的 SoftAP)
// =============================================================================
#define WIFI_TARGET_SSID            "ESP32_HRTF_51"
#define WIFI_TARGET_PASSWORD        "hrtf51lossless"
#define WIFI_TX_HOST_IP             "192.168.4.1"   // ESP-IDF SoftAP 預設閘道 IP

// =============================================================================
// 3. Jitter Buffer 與 ASRC 時脈漂移補償設定
//    4096 stereo frames @ 44.1kHz ≈ 92.8 ms (佔用 16 KB SRAM)
//    目標水位 1024 frames ≈ 23.2 ms (約 4 包 UDP)，兼顧抗干擾與影音同步低延遲
// =============================================================================
#define JB_CAPACITY_FRAMES          4096U
#define JB_TARGET_FILL_FRAMES       1024U
#define I2S_PLAY_BLOCK_FRAMES       64U     // 每次輸出 64 stereo frames (~1.45 ms)

// =============================================================================
// 4. I2S -> PCM5102A DAC 腳位設定 (自動依目標晶片切換)
// =============================================================================
#if CONFIG_IDF_TARGET_ESP32S3
// Arduino Nano ESP32: D2=GPIO5 (BCLK), D3=GPIO6 (LRC), D4=GPIO7 (DIN)
#define I2S_PIN_BCLK                GPIO_NUM_5
#define I2S_PIN_LRC                 GPIO_NUM_6
#define I2S_PIN_DOUT                GPIO_NUM_7
#else
// 傳統 ESP32 DevKit 建議腳位
#define I2S_PIN_BCLK                GPIO_NUM_26
#define I2S_PIN_LRC                 GPIO_NUM_25
#define I2S_PIN_DOUT                GPIO_NUM_22
#endif
#define I2S_PIN_MCLK                GPIO_NUM_NC

// =============================================================================
// 5. FreeRTOS 雙核心任務配置
//    Core 0: Wi-Fi STA + UDP 封包接收 + 心跳註冊
//    Core 1: ASRC 微調重取樣 + I2S DMA 播放
// =============================================================================
#define RX_NET_TASK_CORE            0
#define RX_NET_TASK_PRIORITY        5
#define RX_NET_TASK_STACK_SIZE      4096

#define RX_PLAY_TASK_CORE           1
#define RX_PLAY_TASK_PRIORITY       6
#define RX_PLAY_TASK_STACK_SIZE     6144
