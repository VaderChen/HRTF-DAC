# `std_local_dac` 硬體配線手冊

![std_local_dac Wiring Diagram](./wiring_diagram.svg)

---

## 1. 完整腳位對照表（Arduino Nano ESP32 ⇄ 外設）

> **重要提醒：** 在 ESP-IDF 程式碼（[app_config.h](../main/app_config.h)）中必須使用 **ESP32-S3 原生 GPIO 編號**，下表已同時列出開發板絲印名稱與對應 GPIO。

| Arduino Nano ESP32 絲印 | ESP32-S3 GPIO | 目標模組 | 目標腳位 | 訊號功能 | 建議線色 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **`3.3V`** | Power | PCM5102A + OLED | `VIN`/`VCC` | 3.3V 電源供應 | 紅 |
| **`GND`** | GND | PCM5102A + OLED | `GND` + **`SCK`** | 共地（**SCK 必接地**） | 黑 |
| **`D2`** | `GPIO 5` | PCM5102A DAC | `BCK` | I2S 位元時脈 (BCLK) | 橘 |
| **`D3`** | `GPIO 6` | PCM5102A DAC | `LCK` | I2S 左右聲道時脈 (WS/LRC) | 綠 |
| **`D4`** | `GPIO 7` | PCM5102A DAC | `DIN` | I2S 音訊資料 (DOUT) | 藍 |
| **`A4`** | `GPIO 11` | 128×64 OLED | `SDA` | I2C 資料線 (400 kHz) | 紫 |
| **`A5`** | `GPIO 12` | 128×64 OLED | `SCL` | I2C 時脈線 (400 kHz) | 青 |

---

## 2. 常見避坑檢查清單

1. **PCM5102A `SCK` 腳位務必接 `GND`：**
   本專案不輸出外部 MCLK，需將 `SCK` 接地讓 PCM5102A 啟用內部 PLL 從 `BCK` 自動倍頻產生主時脈，若懸空會完全無聲。
2. **紫色 GY-PCM5102A 模組背面 4 組焊點檢查：**
   - `H1L` (`FLT` 濾波模式) → 接 **`L`** (Normal latency)
   - `H2L` (`DEMP` 去加重) → 接 **`L`** (Off)
   - `H3L` (`XSMT` 軟靜音) → 接 **`H`** (3.3V，Unmute！若誤接 L 會靜音)
   - `H4L` (`FMT` 音訊格式) → 接 **`L`** (Standard Philips I2S)
3. **降低 USB 底噪建議：**
   - 在 PCM5102A 的 `VIN` 與 `GND` 腳位旁並聯一顆 **100 µF 電解電容 + 0.1 µF 陶瓷電容**。
   - OLED 螢幕的電源與接地線盡量直接拉回 Nano ESP32 的 `3.3V` / `GND`，避免與 PCM5102A 共用細長串聯地線產生 15Hz 螢幕更新電流底噪。
4. **OLED 驅動晶片差異：**
   - 0.96 吋常見為 **SSD1306**（預設 `OLED_DRIVER_SH1106 = 0`）。
   - 若您的 1.3 吋模組為 **SH1106**（畫面右側出現 2 像素雜訊條），將 `main/app_config.h` 的 `OLED_DRIVER_SH1106` 改為 `1` 即可。
