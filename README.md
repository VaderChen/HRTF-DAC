# HRTF-DAC

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

將 **Arduino Nano ESP32 (ESP32-S3)** 模擬為免驅動 **5.1 聲道 USB 音效卡 (UAC2, 44.1 kHz / 16-bit)**，於晶片內部透過 `esp-dsp` 硬體向量指令即時執行 **10 組 128-tap HRTF 卷積**，將 5.1 環繞音訊混音為具備 3D 空間感的 2 聲道立體聲，並支援**本地 PCM5102A DAC + 128×64 I2C OLED 儀表板**與**雙板 Wi-Fi 無損傳輸**兩種模式。

<p align="center">
  <img src="assets/macos_51_setup.jpg" alt="macOS 音訊 MIDI 設定辨識為 ESP32 5.1 HRTF Audio 5.1 環繞音效" width="540">
</p>

<p align="center">
  <img src="std_local_dac/hardware/wiring_diagram.svg" alt="std_local_dac Wiring Diagram" width="820">
</p>

## 專案結構

```text
.
├── std_local_dac/                      # 【區塊一】純本地 DAC 驗證版 (單板 + OLED + 外殼)
│   ├── main/                           # UAC2 5.1 + CDC 複合裝置、HRTF DSP、I2S DAC、OLED 5.1 VU 表
│   ├── test_host/                      # 本機 C 單元測試 (Ring Buffer、ITD/ILD、飽和防溢位)
│   └── hardware/
│       ├── wiring_diagram.svg / .md    # 硬體向量配線圖與接線手冊
│       └── enclosure/                  # 拓竹 Bambu Studio .3mf 外殼 + OpenSCAD 參數原始檔
├── ext_wifi_lossless/                  # 【區塊二】雙板 Wi-Fi 無損無線傳輸版 (🚧 開發中／尚未實機測試)
│   ├── tx_usb_hrtf_wifi/               # 發射端 (TX)：ESP32-S3 UAC2 5.1 -> HRTF -> 單播無損 UDP
│   └── rx_wifi_dac/                    # 接收端 (RX)：ESP32/S3 -> Jitter Buffer + ASRC -> PCM5102A
└── tools/
    └── kemar_to_header.py              # MIT KEMAR WAV -> 128-tap hrir_coeffs.h 轉換腳本
```

## 核心技術規格

- **USB 複合裝置（免驅動）：** Windows 10/11 與 macOS 隨插即用辨識為 **6 聲道 5.1 環繞（FL, FR, FC, LFE, SL, SR）44.1 kHz / 48 kHz（可動態切換）16-bit PCM**，並同步提供 **USB CDC 虛擬除錯序列埠**。
  > **取樣率硬體限制說明：** ESP32-S3 僅具備 USB 1.1 Full-Speed（12 Mbps，單一 Isochronous 端點上限 1023 bytes/ms），6 聲道 5.1 實務最高可穩定支援至 **48 kHz / 16-bit**。若需提升至 **48 kHz 以上（如 96 kHz / 192 kHz 5.1）**，建議改用 **ESP32-P4** 等具備原生 **USB 2.0 High-Speed（480 Mbps）** 的晶片。
- **FreeRTOS 雙核心分工：**
  - **Core 0：** TinyUSB UAC2 接收、CDC 互動指令、OLED 15 FPS 更新（或階段二 Wi-Fi UDP 傳輸），透過 C11 Atomic 無鎖環形緩衝區傳遞音訊幀。
  - **Core 1：** 專責 10 組 128-tap `dsps_fir_f32`（ESP32-S3 `_aes3` 硬體加速）HRTF 卷積、LFE `-3 dB` 均分混音、軟限幅防溢位與 I2S DMA 輸出。
- **128×64 I2C OLED 即時儀表板：** 頂部顯示模式（`HRTF3D` / `BYPASS` / `MUTE`）、音量與 Core 1 負載；下方顯示 6 聲道即時水平 VU 表與峰值保持指標（未接螢幕時自動無螢幕運行）。
- **拓竹 3D 列印外殼：** 提供免支撐、100% 封閉水密的 [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf)，直接拖入 Bambu Studio 即可切片。
- **雙板 Wi-Fi 無損傳輸（`ext_wifi_lossless` — 🚧 開發中／尚未實機測試）：** 1.43–1.54 Mbps 未壓縮立體聲 PCM（支援 44.1 kHz / 48 kHz 自動同步）單播 UDP（關閉省電模式 + WMM Voice 優先權），接收端內建 PI 控制器 + 軟體 ASRC 時脈漂移補償。*註：目前已通過編譯驗證，尚未於雙板實機上完成無線音訊測試。*

## 硬體接線（`std_local_dac`）

詳見 [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md)：

| Arduino Nano ESP32 | ESP32-S3 GPIO | 連接模組 | 腳位 | 說明 |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | PCM5102A 的 **`SCK` 必接 `GND`** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S Stereo |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 400 kHz，位址 `0x3C` |

## 快速編譯與燒錄

支援 **ESP-IDF (v5.x / v6.x)** 或 **PlatformIO**：

```bash
# 使用 PlatformIO 編譯並透過 DFU 燒錄至 Arduino Nano ESP32
cd std_local_dac
pio run -t upload

# 或使用原生 ESP-IDF
idf.py set-target esp32s3
idf.py build flash
```

### USB CDC 互動除錯指令（115200 bps）
- `h`：顯示指令選單
- `b`：即時切換 **HRTF 3D** / **傳統 5.1 降混 Bypass**（A/B 盲測）
- `t`：播放內建 5.1 聲道 + PCM5102A 自檢掃描音
- `m`：列印 6 聲道即時峰值電平（dBFS）
- `l`：循環切換 LFE 增益（`-6 dB` / `-3 dB` / `0 dB`）
- `r`：重置 Overrun / Underrun 計數器

## 匯入 MIT KEMAR 真實 HRIR 係數

程式內建一組具 ITD/ILD 測試效果的佔位 HRIR。若要匯入標準 MIT KEMAR Compact 資料庫（`elev0/`）：

```bash
python3 tools/kemar_to_header.py \
  --kemar-dir /path/to/compact/elev0 \
  --out std_local_dac/main/hrir_coeffs.h
```

## 授權條款

本專案採用 [MIT License](LICENSE) 開源授權。
