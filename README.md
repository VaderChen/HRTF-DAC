# HRTF-DAC

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

將 **Arduino Nano ESP32 (ESP32-S3)** 模擬為免驅動 **5.1 聲道 USB 音效卡 (UAC2, 44.1 kHz / 16-bit)**，於晶片內部透過 `esp-dsp` 硬體向量指令即時執行 **10 組最高 224-tap 高解析度多模型 HRTF 卷積 + 4×4 Householder FDN 空間殘響**（預設 Ultra-HD 模式動態發揮 >90% Core 1 算力，同時保留 128-tap 經典模式），將 5.1 環繞音訊混音為具備自然頭外 3D 空間感的 2 聲道立體聲，並支援**本地 PCM5102A DAC + 128×64 I2C OLED 儀表板**與**雙板 Wi-Fi 無損傳輸**兩種模式。

<p align="center">
  <a href="assets/p4_demo.mp4"><img src="assets/p4_demo.webp" alt="ESP32-P4 版螢幕實錄：7.1.4 內容與五種視覺化" width="360"></a>
  <br><sub>ESP32-P4 版的實機螢幕錄影：播放 7.1.4 內容，依序顯示電平表、頻譜、波形、聲場、立體聲相位。<a href="assets/p4_demo.mp4">觀看完整影片</a>（25 秒，無聲）</sub>
</p>

<p align="center">
  <img src="assets/macos_51_setup.jpg" alt="macOS 音訊 MIDI 設定辨識為 ESP32 5.1 HRTF Audio 5.1 環繞音效" width="540">
</p>

<p align="center">
  <img src="std_local_dac/hardware/wiring_diagram.svg" alt="std_local_dac Wiring Diagram" width="820">
  <br><sub>ESP32-S3 版接線圖</sub>
</p>

<p align="center">
  <img src="p4_local_dac/hardware/wiring_diagram.svg" alt="p4_local_dac Wiring Diagram" width="820">
  <br><sub>ESP32-P4 版接線圖</sub>
</p>

<p align="center">
  <img src="p4_local_dac/hardware/dac_solder_jumpers.jpg" alt="GY-PCM5102A solder jumpers" width="820">
  <br><sub>GY-PCM5102A 背面焊點（ESP32-P4 版接線）：色塊是要用焊錫連起來的兩點，三點不要全部連起來。靠六個孔的一側是 GND，另一側是 3.3V；板上 H／L 印字可能相反，焊之前先用電表確認</sub>
</p>

## 選擇版本

同一個專案有兩個獨立的韌體版本，依手上的開發板擇一編譯：

| | ESP32-S3 版（`std_local_dac`） | ESP32-P4 版（`p4_local_dac`） |
| :--- | :--- | :--- |
| 開發板 | Arduino Nano ESP32 | Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 |
| USB 輸入 | 5.1，16-bit / 44.1 kHz | 5.1 / 7.1 / 7.1.4（試驗）可切換，24-bit / 44.1、48 kHz；立體聲（無 HRTF）24、32-bit / 44.1～384 kHz |
| DAC 輸出 | 與輸入相同 | 與輸入相同，或固定為 44.1～384 kHz |
| AirPlay | 無 | 立體聲（經板載 Wi-Fi，尚未實機驗證；需自行準備一個 Apple 相容檔案，見 P4 說明） |
| HRTF 濾波 | 最高 224 taps，5 種模型 | 1536 taps（含早期反射），6 種 Profile |
| 螢幕 | 128×64 OLED（選配） | 4.3 吋觸控螢幕（板載） |
| DAC | PCM5102A，或不接 DAC 直接 PDM 輸出 | PCM5102A |
| 編譯工具 | PlatformIO 或 ESP-IDF | ESP-IDF 6.1 以上 |

```bash
./build.sh                    # 互動選單，選擇版本與動作
./build.sh s3 flash           # 編譯並燒錄 ESP32-S3 版（可加 sh1106、pdm、sh1106_pdm）
./build.sh p4 flash           # 編譯並燒錄 ESP32-P4 版
```

`build.sh` 適用於 macOS 與 Linux。以下內容以 ESP32-S3 版為主，ESP32-P4 版請見 [p4_local_dac/README.md](p4_local_dac/README.md) 與[接線圖](p4_local_dac/hardware/wiring_diagram.svg)。

## ESP32-P4 版操作畫面

<p align="center">
  <img src="p4_local_dac/hardware/features.png" alt="選擇模式、選擇演算法、調整音效、選擇配色" width="900">
  <br><sub>由左至右：選擇模式、選擇演算法、調整音效、選擇配色</sub>
</p>

- **按鈕與泡泡選單：** 點按鈕開啟選單，左右滑動按鈕可直接切換到下一項。
- **聲道數與燈號：** 右上角顯示目前實際有聲音的聲道數；綠燈表示可以播放，紅燈時會顯示原因。
- **播放控制：** 上一首、播放／暫停、下一首。USB 等同電腦的媒體鍵，圖示依播放狀態切換。
- **音效調整：** 房間、殘響、頭圍、前方高度、寬度、各聲道音量與高低音，調整後立即聽到；每個房間各自記住調整過的值。
- **外觀：** 七種視覺化、六種配色、八種語言，畫面可轉四個方向，亮度可調。

<p align="center">
  <img src="p4_local_dac/hardware/landscape.png" alt="橫式畫面：主頁與調整頁" width="900">
  <br><sub>橫式的主頁與調整頁</sub>
</p>

以上操作畫面由電腦產生，使用與韌體相同的畫面程式。各項功能的說明見 [p4_local_dac/README.md](p4_local_dac/README.md)。

## 專案結構

```text
.
├── build.sh                            # 編譯入口：選擇 ESP32-S3 或 ESP32-P4 版
├── std_local_dac/                      # 【ESP32-S3 版】【區塊一】純本地 DAC 驗證版 (單板 + OLED + 外殼)
│   ├── main/                           # UAC2 5.1 + CDC 複合裝置、HRTF DSP、I2S DAC、OLED 5.1 VU 表
│   ├── test_host/                      # 本機 C 單元測試 (Ring Buffer、ITD/ILD、飽和防溢位)
│   └── hardware/
│       ├── wiring_diagram.svg / .md    # 硬體向量配線圖與接線手冊
│       └── enclosure/                  # 拓竹 Bambu Studio .3mf 外殼 + OpenSCAD 參數原始檔
├── p4_local_dac/                       # 【ESP32-P4 版】5.1 / 7.1、1536-tap BRIR、4.3 吋觸控螢幕
├── ext_wifi_lossless/                  # 【區塊二】雙板 Wi-Fi 無損無線傳輸版 (🚧 開發中／尚未實機測試)
│   ├── tx_usb_hrtf_wifi/               # 發射端 (TX)：ESP32-S3 UAC2 5.1 -> HRTF -> 單播無損 UDP
│   └── rx_wifi_dac/                    # 接收端 (RX)：ESP32/S3 -> Jitter Buffer + ASRC -> PCM5102A
└── tools/
    ├── generate_brir_p4.py             # ESP32-P4 版 BRIR 資料產生器
    ├── add_ku100_profile.py            # 把 KU100 (SADIE II) 加入 ESP32-P4 版 BRIR 資料
    ├── generate_halfband_p4.py         # ESP32-P4 版取樣率轉換濾波器產生器
    ├── generate_hrir_profiles.py       # MIT 512-tap 母帶全球面 DF-EQ / 球面繞射 -> 5 組 224-tap HRIR 產生器
    └── kemar_to_header.py              # 舊版單一模型 KEMAR WAV 轉換腳本
```

## 核心技術規格

- **USB 複合裝置（免驅動）：** Windows 10/11 與 macOS 隨插即用辨識為 **6 聲道 5.1 環繞（FL, FR, FC, LFE, SL, SR）44.1 kHz / 16-bit PCM**，並同步提供 **USB CDC 虛擬除錯序列埠**。
  > **取樣率硬體限制說明：** ESP32-S3 僅具備 USB 1.1 Full-Speed（12 Mbps，單一 Isochronous 端點上限 1023 bytes/ms），6 聲道 5.1 實務最高可穩定支援至 **48 kHz / 16-bit**。若需提升至 **48 kHz 以上（如 96 kHz / 192 kHz 5.1）**，建議改用 **ESP32-P4** 等具備原生 **USB 2.0 High-Speed（480 Mbps）** 的晶片。
  > **目前狀態：** `usb_device_uac` 元件只向主機回報 44.1 kHz 單一取樣率，48 kHz 切換程式尚未生效。已內建以 PI 控制器搭配 **6 點 5 階 Lagrange（Ultra 模式，>96 dB SNR）／4 點 cubic Hermite（Classic 保留模式）** 立體聲重取樣的雙向時脈漂移補償（±5000 ppm），自動吸收 I2S/PDM 與 USB 主機之間的時脈偏差。
- **FreeRTOS 雙核心分工（Core 1 >90% 滿載算力榨取 + 經典模式保留）：**
  - **Core 0：** TinyUSB UAC2 接收、CDC 互動指令、OLED 15 FPS 更新（或階段二 Wi-Fi UDP 傳輸），透過 C11 Atomic 無鎖環形緩衝區傳遞音訊幀。
  - **Core 1：** 專責 10 組最高 **224-tap（5.08 ms）** `dsps_fir_f32`（ESP32-S3 `_aes3` SIMD 硬體加速）五模型 HRTF 卷積——內建由 MIT 512-sample 母帶 710 方向全球面擴散場均衡計算之 **DB-061 標準耳廓 `K-HD`** 與 **DB-065 大耳廓 `KLRG`**、**224-tap Brown-Duda 物理球面繞射+軀幹反射 `SPHR`**，並完整保留既有 128-tap **`KDF+`** 與 **`KRAW`** 經典模型；搭配 **8 抽頭非對稱側牆早期反射 + 4×4 Householder 正交 FDN 漫射房間殘響**（徹底消除頭內效應）、**120 Hz 四階 Linkwitz-Riley（24 dB/oct）重低音分頻**、**150 Hz 低頻相位錨定音場寬度**、高頻音色傾斜、軟限幅防溢位與 6 點 Lagrange 漂移重取樣。內建**閉迴路算力調控器**，預設將 Core 1 穩定鎖定於 **91.2%–95.2%** 黃金滿載區間（並附即時防過載退階保護，確保零斷音），亦可隨時以 `n` 指令一鍵切回 ~62% 負載的 128-tap 經典管線。
- **128×64 I2C OLED 即時儀表板：** 頂部顯示目前 HRTF 模型（`K-HD` / `KLRG` / `SPHR` / `KDF+` / `KRAW` / `BYPS` / `MUTE`）、取樣率、音量與 Core 1 負載；下方顯示 6 聲道即時水平 VU 表與峰值保持指標（未接螢幕時自動無螢幕運行）。
- **拓竹 3D 列印外殼：** 提供免支撐、100% 封閉水密的 [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf)，直接拖入 Bambu Studio 即可切片。
- **雙板 Wi-Fi 無損傳輸（`ext_wifi_lossless` — 🚧 開發中／尚未實機測試）：** 1.43–1.54 Mbps 未壓縮立體聲 PCM（支援 44.1 kHz / 48 kHz 自動同步）單播 UDP（關閉省電模式 + WMM Voice 優先權），接收端內建 PI 控制器 + 軟體 ASRC 時脈漂移補償。*註：目前已通過編譯驗證，尚未於雙板實機上完成無線音訊測試。*

## 五組 HRTF 模型與三段 DSP 算力等級（實機量測數據）

韌體支援於播放途中透過 USB CDC 零爆音無縫熱切換 **5 組 HRIR 模型（`v` 鍵）** 與 **3 段 DSP 算力管線（`n` 鍵）**，在榨出 ESP32-S3 Core 1 **>90%** 硬體極限算力的同時，完整保留既有經典模型供 A/B 盲測比對：

### 1. 五組內建 HRTF 演算法模型（`v` 鍵循環切換）

| OLED 標籤 | 模型名稱 | 演算法來源與聲學特色 | 最高階數 |
| :---: | :--- | :--- | :---: |
| **`K-HD`** | **KEMAR Ultra-HD Std** *(預設)* | MIT 512-sample 母帶（`full.zip` 全 14 仰角 710 方向）全球面立體角加權擴散場均衡，**DB-061 標準耳廓** + 完整肩部／軀幹繞射尾音 + 低頻球面繞射補償 | 224 taps (5.08 ms) |
| **`KLRG`** | **KEMAR Ultra-HD Large** | 同上 710 方向全球面擴散場均衡，改採 **DB-065 大尺寸人體工學耳廓**（耳甲腔凹口略下移至 ~7.2 kHz，強化大耳型聆聽者之前後縱深定位） | 224 taps (5.08 ms) |
| **`SPHR`** | **Spherical Hi-Fi Ultra** | Brown & Duda 剛性球面繞射傳遞函數 + Woodworth 分數延遲 ITD + 前後耳廓凹口 + 肩部與胸腔雙重微反射（零麥克風測量波紋，音樂極致滑順） | 224 taps (5.08 ms) |
| **`KDF+`** | **KEMAR-DF+ Classic** *(保留)* | 既有 MIT `diffuse.zip` 128-tap 擴散場均衡係數 + `<190 Hz` 最小相位／IIR 低頻補償 | 128 taps (2.90 ms) |
| **`KRAW`** | **KEMAR-DF Raw Classic** *(保留)* | 既有 MIT `diffuse.zip` 128-tap 原始無響室係數（無額外低頻補償，供嚴格監聽對照） | 128 taps (2.90 ms) |

### 2. 三段 DSP 模式與 Arduino Nano ESP32 (240 MHz) 實機遙測（`n` 鍵循環切換）

> 測試條件：44.1 kHz 5.1 聲道連續串流，每 64-frame 區塊即時時間預算上限為 **`1451.2 µs`**，全程 **`OVR:0 / UDR:0`**。

| DSP 模式 (`n`) | 活躍 FIR 階數 | 空間殘響與重低音分頻管線 | 時脈漂移重取樣器 | 實測每塊耗時 | Core 1 實測算力 |
| :--- | :---: | :--- | :--- | :---: | :---: |
| **`Ultra-HD`** *(預設)* | 動態閉迴路鎖定 **204–208 taps** | 8 抽頭雙側牆早期反射 + **4×4 Householder 正交 FDN 漫射殘響** + 120 Hz **LR4 (24 dB/oct)** + 150 Hz 低頻錨定寬度 | **6 點 5 階 Lagrange** (>96 dB SNR) | **1329–1353 µs** | **91.6% – 93.2%** |
| **`Extreme`** | 目標 224t（防過載保護鎖定 **212 taps**） | 同上完整 Ultra-HD 空間聲學管線（附自動退階安全保護） | **6 點 5 階 Lagrange** (>96 dB SNR) | **~1363 µs** | **~93.9%** |
| **`Classic`** *(經典保留)* | 固定 **128 taps** | 既有輕量 4 抽頭早期反射 + 120 Hz 二階 Butterworth (12 dB/oct) + 全頻段 M/S 寬度 | **4 點 3 階 Cubic Hermite** | **~950 µs** | **~65.5%** |

## 硬體接線（ESP32-S3 版，`std_local_dac`）

詳見 [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md)：

| Arduino Nano ESP32 | ESP32-S3 GPIO | 連接模組 | 腳位 | 說明 |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | PCM5102A 的 **`SCK` 必接 `GND`** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S Stereo |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 100 kHz，位址 `0x3C` |

**不接 PCM5102A（Nano 直接輸出）**：以 `*_pdm` 環境編譯，`D2`（左）/ `D3`（右）直接輸出 PDM 訊號，各接一組 RC 低通濾波（1 kΩ 串聯 + 10 nF 對地），再經 1 µF 隔直電容接到主動喇叭或擴大機的 Line-in。ESP32-S3 沒有內建 DAC，音質與音量都不如 PCM5102A，不建議直接推耳機。

## 快速編譯與燒錄（ESP32-S3 版）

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
- **HRTF 演算法、算力等級與聽感即時調校：**
  - `v`：切換 5 組 HRTF 演算法模型（`1: KEMAR Ultra-HD Std 標準耳廓` → `2: KEMAR Ultra-HD Large 大耳廓` → `3: Spherical Hi-Fi Ultra 球面繞射` → `4: KEMAR-DF+ Classic 保留` → `5: KEMAR-DF Raw Classic 保留`）
  - `n`：切換 DSP 音質管線模式（`Ultra-HD 動態 192~224t + 4×4 FDN + LR4 + 6點 Lagrange` → `Extreme 224t` → `Classic 經典保留 128t + 4-tap ER + 4點 Hermite`）
  - `b`：即時切換 **HRTF 3D** / **傳統 5.1 降混 Bypass**（A/B 盲測）
  - `e`：切換空間外化與 4×4 Householder FDN 房間殘響（`Off` / `Studio RT60~0.24s` / `Cinema RT60~0.48s` / `Hall RT60~0.85s`）
  - `w`：切換雙耳音場寬度／Crossfeed（`75% Narrow` / `100% Natural` / `125% Wide` / `150% Ultra`，Ultra 模式下具備 150 Hz 低頻相位錨定）
  - `c`：切換中置人聲（FC）增益（`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`）
  - `s`：切換後環繞（SL/SR）增益（`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`）
  - `l`：切換重低音（SW，含 120 Hz LR4 24 dB/oct 分頻低通）增益（`Off` / `-6 dB` / `-3 dB` / `0 dB` / `+3 dB`）
  - `k`：切換高頻音色傾斜（`Neutral 0dB` / `Warm -3dB` / `Airy +3dB`，可補償 PDM RC 濾波高頻或柔化亮聲耳機）
  - `x`：顯示目前所有 HRTF 演算法、活躍 FIR 階數與調音參數狀態
  - `0`：一鍵還原所有 HRTF 參數至預設最佳值（`Ultra-HD` + `KEMAR Ultra-HD Std`）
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

## 內建五模型 224-tap HRIR 與自訂匯入工具

韌體已預設內建由 MIT Media Lab **512-sample 無響室母帶 (`full.zip`, 710 方向全球面擴散場均衡，涵蓋 DB-061 標準耳廓與 DB-065 大耳廓)**、**Brown-Duda 224-tap 物理球面繞射模型**以及保留經典 **MIT `diffuse.zip` 128-tap** 產生的五組 HRIR（以 `esp-dsp` 硬體加速時間反轉格式儲存）。若需重新生成：

```bash
python3 tools/generate_hrir_profiles.py \
  --full-dir /path/to/kemar_full \
  --diffuse-dir /path/to/diffuse/elev0 \
  --out std_local_dac/main/hrir_coeffs.h \
  --out-wifi-128 ext_wifi_lossless/tx_usb_hrtf_wifi/main/hrir_coeffs.h
```

## 授權條款

本專案採用 [MIT License](LICENSE) 開源授權。
