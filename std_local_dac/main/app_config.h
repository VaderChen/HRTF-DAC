#pragma once

#include <stdint.h>
#include "driver/gpio.h"

// =============================================================================
// 1. 音訊串流規格 (鎖定 44.1 kHz / 16-bit / 5.1 6聲道輸入 -> 2.0 立體聲輸出)
// =============================================================================
#define AUDIO_SAMPLE_RATE           44100U
#define AUDIO_BIT_DEPTH             16U
#define AUDIO_BYTES_PER_SAMPLE      2U

// 輸入：5.1 環繞聲道順序 (Windows / macOS UAC2 標準交錯順序)
#define AUDIO_IN_CHANNELS           6U
#define AUDIO_CH_FL                 0   // Front Left  (-30 deg)
#define AUDIO_CH_FR                 1   // Front Right (+30 deg)
#define AUDIO_CH_FC                 2   // Front Center (0 deg)
#define AUDIO_CH_LFE                3   // Low Frequency Effects (Subwoofer)
#define AUDIO_CH_SL                 4   // Surround Left  (-110 deg)
#define AUDIO_CH_SR                 5   // Surround Right (+110 deg)

// 輸出：雙耳立體聲 (Binaural Stereo)
#define AUDIO_OUT_CHANNELS          2U

// =============================================================================
// 2. HRTF DSP 參數設定
// =============================================================================
#define HRTF_DIR_CHANNELS           5U      // FL, FR, FC, SL, SR (不含 LFE)
#define HRTF_FIR_MAX_TAPS           224U    // 最大 HRIR 濾波器長度 (224 taps @ 44.1kHz ≈ 5.08ms，完整涵蓋耳廓與軀幹反射)
#define HRTF_FIR_ULTRA_TAPS         192U    // Ultra >90% 算力模式預設起始長度 (自動鎖定 91.5%~95.0% 區間，上限 224 taps)
#define HRTF_FIR_CLASSIC_TAPS       128U    // Classic 經典模式長度 (128 taps @ 44.1kHz ≈ 2.90ms)
#define HRTF_FIR_TAPS               HRTF_FIR_MAX_TAPS
#define DSP_BLOCK_FRAMES            64U     // 每次 DSP 批次處理幀數 (64 frames ≈ 1.45ms)

// LFE 重低音混音增益 (-3.0 dB ≈ 0.7079) 與整體輸出安全餘裕 (-6.0 dB = 0.50)
// 預留 headroom 可避免 6 聲道同時滿載輸入時產生嚴重削波失真
#define HRTF_LFE_GAIN               0.70794578f
#define HRTF_MASTER_HEADROOM_GAIN   0.50f

// =============================================================================
// 3. 無鎖環形緩衝區設定 (Core 0 USB -> Core 1 DSP)
//    必須為 2 的冪次 (Power of 2) 以進行高速位元遮罩運算
//    2048 frames @ 44.1kHz ≈ 46.4 ms，佔用 2048 * 6 * 2 = 24 KB 內部 SRAM
// =============================================================================
#define RING_BUF_CAPACITY_FRAMES    2048U
#define RING_BUF_PREFILL_FRAMES     512U    // 啟動播放前預先緩衝 ~11.6 ms 抗 USB 抖動

// =============================================================================
// 4. Arduino Nano ESP32 -> PCM5102A I2S DAC 腳位對應
//    重要：在 ESP-IDF 中必須使用 ESP32-S3 原生 GPIO 編號！
//    Arduino Nano ESP32 絲印腳位對照表：
//      D2 = GPIO 5  -> PCM5102A BCK  (BCLK)
//      D3 = GPIO 6  -> PCM5102A LCK  (LRC / WS)
//      D4 = GPIO 7  -> PCM5102A DIN  (DOUT)
//    (PCM5102A 的 SCK 腳位請直接接地 GND，讓 DAC 使用內部 PLL 產生主時脈)
// =============================================================================
#define I2S_PIN_BCLK                GPIO_NUM_5  // Nano D2
#define I2S_PIN_LRC                 GPIO_NUM_6  // Nano D3
#define I2S_PIN_DOUT                GPIO_NUM_7  // Nano D4
#define I2S_PIN_MCLK                GPIO_NUM_NC // PCM5102A 不需外部 MCLK

// 音訊輸出方式：0 = PCM5102A 外接 I2S DAC (預設)、1 = 不接 DAC，由 Nano 直接輸出 PDM
//   PDM 版不需修改此處：以 PlatformIO 環境 arduino_nano_esp32_pdm / arduino_nano_esp32_sh1106_pdm
//   編譯即會定義為 1。ESP32-S3 沒有內建 DAC，PDM 由 I2S0 的 PCM→PDM 轉換器輸出 1-bit 高速脈衝
//   (44.1 kHz x 128 ≈ 5.6 MHz)，GPIO 外接 RC 低通濾波 (1 kΩ + 10 nF, fc ≈ 16 kHz) 即還原為類比音訊
#ifndef AUDIO_OUT_PDM
#define AUDIO_OUT_PDM               0
#endif
#define PDM_PIN_LEFT                GPIO_NUM_5  // Nano D2 -> RC 濾波 -> 左聲道
#define PDM_PIN_RIGHT               GPIO_NUM_6  // Nano D3 -> RC 濾波 -> 右聲道

// =============================================================================
// 5. Arduino Nano ESP32 -> 128x64 I2C OLED (SSD1306 / SH1106) 腳位與設定
//    Arduino Nano ESP32 絲印腳位對照表：
//      A4 (SDA) = GPIO 11
//      A5 (SCL) = GPIO 12
// =============================================================================
#define OLED_I2C_PORT               0
#define OLED_I2C_SDA_PIN            GPIO_NUM_11 // Nano A4
#define OLED_I2C_SCL_PIN            GPIO_NUM_12 // Nano A5
#define OLED_I2C_FREQ_HZ            100000U     // 100 kHz 標準模式，麵包板杜邦線最穩定
#define OLED_I2C_ADDR               0x3C        // 優先偵測 0x3C，若無則自動嘗試 0x3D
// OLED 驅動晶片：0 = SSD1306 (0.96"，預設)、1 = SH1106 (1.3"，RAM 132 欄需偏移 2 像素)
// SH1106 不需修改此處：以 PlatformIO 環境 arduino_nano_esp32_sh1106 編譯即會定義為 1
#ifndef OLED_DRIVER_SH1106
#define OLED_DRIVER_SH1106          0
#endif
#define OLED_REFRESH_MS             66U         // ~15 FPS 低負載更新
#define OLED_RETRY_MS               2000U       // 未偵測到 OLED 時每 2 秒背景重試 (可熱插拔 / 重新接線免重開機)

// =============================================================================
// 6. 連按兩下 RST 進入 Arduino DFU：偵測窗期間點亮板載 RGB LED 的藍色 (GPIO 45，低電位點亮)，
//    看到藍燈亮時再按一次 RST 即進入 DFU (同 Arduino 原廠以 LED 提示的做法)
// =============================================================================
#define DFU_LED_PIN                 GPIO_NUM_45 // Nano 板載 RGB LED 藍色 (LED_BLUE)

// =============================================================================
// 7. FreeRTOS 雙核心任務配置
// =============================================================================
#define DSP_TASK_CORE               1           // Core 1 專責 HRTF DSP 與 I2S 輸出
#define DSP_TASK_PRIORITY           6           // 高於一般系統任務
#define DSP_TASK_STACK_SIZE         8192        // 預留足夠堆疊給浮點與 I2S 驅動

#define OLED_TASK_CORE              0           // Core 0 低優先權執行 OLED，不干擾 DSP
#define OLED_TASK_PRIORITY          1           // 低於 TinyUSB (5) 與 CLI (2)
#define OLED_TASK_STACK_SIZE        4096
