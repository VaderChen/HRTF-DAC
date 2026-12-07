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

- **USB 複合裝置（免驅動）：** Windows 10/11 與 macOS 隨插即用辨識為 **6 聲道 5.1 環繞（FL, FR, FC, LFE, SL, SR）44.1 kHz / 16-bit PCM**，並同步提供 **USB CDC 虛擬除錯序列埠**。
  > **取樣率硬體限制說明：** ESP32-S3 僅具備 USB 1.1 Full-Speed（12 Mbps，單一 Isochronous 端點上限 1023 bytes/ms），6 聲道 5.1 實務最高可穩定支援至 **48 kHz / 16-bit**。若需提升至 **48 kHz 以上（如 96 kHz / 192 kHz 5.1）**，建議改用 **ESP32-P4** 等具備原生 **USB 2.0 High-Speed（480 Mbps）** 的晶片。
  > **目前狀態：** `usb_device_uac` 元件只向主機回報 44.1 kHz 單一取樣率，48 kHz 切換程式尚未生效。已內建以 PI 控制器搭配 4 點 cubic Hermite 立體聲重取樣的雙向時脈漂移補償（±5000 ppm），自動吸收 I2S/PDM 與 USB 主機之間的時脈偏差。
- **FreeRTOS 雙核心分工：**
  - **Core 0：** TinyUSB UAC2 接收、CDC 互動指令、OLED 15 FPS 更新（或階段二 Wi-Fi UDP 傳輸），透過 C11 Atomic 無鎖環形緩衝區傳遞音訊幀。
  - **Core 1：** 專責 10 組 128-tap `dsps_fir_f32`（ESP32-S3 `_aes3` 硬體加速）多模型 HRTF 卷積（內建 **MIT KEMAR 擴散場均衡 + 低頻繞射補償 `KDF+`**、**Brown-Duda 物理球面繞射 `SPHR`**、**原始 KEMAR `KRAW`** 三種演算法）、**雙耳去相關早期房間反射外化網路**（消除頭內效應）、**120 Hz 二階 Butterworth 重低音低通濾波**、音場寬度與高頻音色傾斜微調、軟限幅防溢位、時脈漂移重取樣與 I2S DMA 輸出。
- **128×64 I2C OLED 即時儀表板：** 頂部顯示目前 HRTF 模型（`KDF+` / `SPHR` / `KRAW` / `BYPS` / `MUTE`）、取樣率、音量與 Core 1 負載；下方顯示 6 聲道即時水平 VU 表與峰值保持指標（未接螢幕時自動無螢幕運行）。
- **拓竹 3D 列印外殼：** 提供免支撐、100% 封閉水密的 [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf)，直接拖入 Bambu Studio 即可切片。
- **雙板 Wi-Fi 無損傳輸（`ext_wifi_lossless` — 🚧 開發中／尚未實機測試）：** 1.43–1.54 Mbps 未壓縮立體聲 PCM（支援 44.1 kHz / 48 kHz 自動同步）單播 UDP（關閉省電模式 + WMM Voice 優先權），接收端內建 PI 控制器 + 軟體 ASRC 時脈漂移補償。*註：目前已通過編譯驗證，尚未於雙板實機上完成無線音訊測試。*

## 硬體接線（`std_local_dac`）

詳見 [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md)：

| Arduino Nano ESP32 | ESP32-S3 GPIO | 連接模組 | 腳位 | 說明 |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | PCM5102A 的 **`SCK` 必接 `GND`** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S Stereo |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 100 kHz，位址 `0x3C` |

**不接 PCM5102A（Nano 直接輸出）**：以 `*_pdm` 環境編譯，`D2`（左）/ `D3`（右）直接輸出 PDM 訊號，各接一組 RC 低通濾波（1 kΩ 串聯 + 10 nF 對地），再經 1 µF 隔直電容接到主動喇叭或擴大機的 Line-in。ESP32-S3 沒有內建 DAC，音質與音量都不如 PCM5102A，不建議直接推耳機。

## 快速編譯與燒錄

支援 **ESP-IDF (v5.x / v6.x)** 或 **PlatformIO**：

```bash
# 使用 PlatformIO 編譯並透過 DFU 燒錄至 Arduino Nano ESP32
cd std_local_dac
pio run -t upload                                    # PCM5102A + 0.96" SSD1306 OLED (預設)
pio run -e arduino_nano_esp32_sh1106 -t upload       # PCM5102A + 1.3" SH1106 OLED
pio run -e arduino_nano_esp32_pdm -t upload          # 不接 DAC，D2/D3 直接 PDM 輸出 + SSD1306
pio run -e arduino_nano_esp32_sh1106_pdm -t upload   # 不接 DAC，D2/D3 直接 PDM 輸出 + SH1106

# 或使用原生 ESP-IDF (SH1106 請加 -DOLED_DRIVER=SH1106，不接 DAC 請加 -DAUDIO_OUTPUT=PDM)
idf.py set-target esp32s3
idf.py build flash
```

**免按鈕燒錄**：`pio run -t upload` 會先以 1200 bps 開關一次 CDC 序列埠，韌體自動重開機進入 Arduino DFU 後再燒錄（`std_local_dac/scripts/dfu_auto.py`）。若韌體當掉或序列埠不見，**按一下 RST，趁板載藍燈亮起（約 0.9 秒）時再按一下**即可進入 DFU；最後手段是將 `B1` 短接 `GND` 後按 RST 進入 ESP32-S3 ROM 下載模式，以 esptool 寫入 app 分區 `0x10000`。

### USB CDC 互動調音與除錯指令（115200 bps）
- **HRTF 演算法與聽感即時調校：**
  - `v`：切換 HRTF 演算法模型（`0: KEMAR-DF+ 擴散場均衡+低頻補償` → `1: Spherical Hi-Fi 物理球面繞射` → `2: KEMAR-DF Raw`）
  - `b`：即時切換 **HRTF 3D** / **傳統 5.1 降混 Bypass**（A/B 盲測）
  - `e`：切換空間外化／早期房間反射（`Off` / `Studio -16dB` / `Cinema -12dB` / `Hall -8.5dB`，消除頭內效應）
  - `w`：切換雙耳音場寬度／Crossfeed（`75% Narrow` / `100% Natural` / `125% Wide` / `150% Ultra`）
  - `c`：切換中置人聲（FC）增益（`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`）
  - `s`：切換後環繞（SL/SR）增益（`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`）
  - `l`：切換重低音（SW，含 120 Hz 低通濾波）增益（`Off` / `-6 dB` / `-3 dB` / `0 dB` / `+3 dB`）
  - `k`：切換高頻音色傾斜（`Neutral 0dB` / `Warm -3dB` / `Airy +3dB`，可補償 PDM RC 濾波高頻或柔化亮聲耳機）
  - `x`：顯示目前所有 HRTF 演算法與調音參數狀態
  - `0`：一鍵還原所有 HRTF 參數至預設最佳值
- **硬體與系統診斷：**
  - `h`：顯示指令選單
  - `t`：播放內建 5.1 聲道自檢掃描音
  - `m`：列印 6 聲道即時峰值電平（dBFS）
  - `i`：OLED 狀態 + I2C 掃描（未點亮時自動診斷 A4/A5 接線）
  - `o`：OLED 盲寫測試（忽略 ACK，檢查模組是否仍能顯示）
  - `u`：USB 音訊接收、實際輸入/輸出 fps 與時脈漂移補償（`corr ppm` / `lvl_f`）狀態
  - `p`：（僅 PDM 版）切換 PDM 抖動 A（開）/ B（關），用耳朵比較底噪
  - `r`：重置 Overrun / Underrun 計數器
  - `d`：重新開機進入 Arduino DFU 燒錄模式（等同 1200 bps touch / 藍燈亮時再按一次 RST）

### 5.1 聲道測試音源
建議使用 Fraunhofer IIS 提供的 [AAC Multichannel Test Files](https://www2.iis.fraunhofer.de/AAC/multichannel.html)（例如 `ChID-BLITS-EBU-Narration.mp4`，HE-AAC 5.1 / 44.1 kHz，各聲道會依序唸出自己的位置）。下載後放在 `audio/`（已列入 `.gitignore`，不隨專案上傳），將系統輸出切換為 **ESP32 5.1 HRTF Audio** 後播放：

```bash
afplay audio/ChID-BLITS-EBU-Narration.mp4
```

OLED 的 `FL FR FC SW SL SR` VU 表應依朗讀順序逐一跳動。

## 內建多模型 HRIR 與自訂匯入工具

韌體已預設內建由 MIT Media Lab 官方 **Diffuse-Field Equalized KEMAR (`diffuse.zip`)** 與 **Brown-Duda 物理球面繞射模型**產生的三組 128-tap HRIR（由 `tools/generate_hrir_profiles.py` 產生，無須額外匯入即可獲得自然原音與準確 3D 定位）。若需重新生成或匯入自訂 KEMAR WAV 目錄：

```bash
python3 tools/generate_hrir_profiles.py \
  --kemar-dir /path/to/diffuse/elev0 \
  --out std_local_dac/main/hrir_coeffs.h
```

## 授權條款

本專案採用 [MIT License](LICENSE) 開源授權。
