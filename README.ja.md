# HRTF-DAC

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

**Arduino Nano ESP32 (ESP32-S3)** をドライバ不要の **5.1ch USB オーディオデバイス (UAC2, 44.1 kHz / 16-bit)** として動作させ、`esp-dsp` のハードウェア最適化により **最大 224-tap × 10 本のマルチプロファイル HRTF 畳み込み + 4×4 Householder FDN 空間残響** をリアルタイム実行し（標準の Ultra-HD モードで Core 1 演算能力の **90% 以上**を引き出しつつ、従来の 128-tap クラシックモードも保持）、自然な頭外 3D 立体音響の 2ch ステレオへダウンミックスするファームウェアです。**ローカル PCM5102A DAC + 128×64 I2C OLED メーター版** と **2 台構成の Wi-Fi ロスレス伝送版** の両方を収録しています。

<p align="center">
  <a href="assets/p4_demo.mp4"><img src="assets/p4_demo.webp" alt="ESP32-P4 版の画面録画：7.1.4 コンテンツと 5 種類のビジュアライザー" width="360"></a>
  <br><sub>ESP32-P4 版の実機画面の録画：7.1.4 コンテンツを再生し、レベルメーター、スペクトラム、波形、音場、ステレオ位相を順に表示（画面は繁体字中国語）。<a href="assets/p4_demo.mp4">動画を見る</a>（25 秒、音声なし）</sub>
</p>

<p align="center">
  <img src="assets/macos_51_setup.jpg" alt="macOS Audio MIDI 設定で ESP32 5.1 HRTF Audio が 5.1 サラウンドとして認識された画面" width="540">
</p>

<p align="center">
  <img src="std_local_dac/hardware/wiring_diagram.svg" alt="std_local_dac Wiring Diagram" width="820">
  <br><sub>ESP32-S3 版の配線図</sub>
</p>

<p align="center">
  <img src="p4_local_dac/hardware/wiring_diagram.svg" alt="p4_local_dac Wiring Diagram" width="820">
  <br><sub>ESP32-P4 版の配線図（表記は繁体字中国語）</sub>
</p>

<p align="center">
  <img src="p4_local_dac/hardware/dac_solder_jumpers.jpg" alt="GY-PCM5102A solder jumpers" width="820">
  <br><sub>GY-PCM5102A 裏面のはんだジャンパー（ESP32-P4 版の配線）：色付き部分の 2 点をはんだでつなぎます。1・2・4 は中央と GND（6 つの穴に近い側）、3 は中央と 3.3V（遠い側）。3 点すべてはつながないでください。基板の H／L 印字は逆の場合があるので、先にテスターで GND を確認してください</sub>
</p>

## バージョンの選択

このリポジトリには独立した 2 つのファームウェアがあります。お持ちのボードに合わせてビルドしてください：

| | ESP32-S3 版（`std_local_dac`） | ESP32-P4 版（`p4_local_dac`） |
| :--- | :--- | :--- |
| ボード | Arduino Nano ESP32 | Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 |
| USB 入力 | 5.1、16-bit / 44.1 kHz | 5.1 / 7.1 / 7.1.4（試験的）切り替え、24-bit / 44.1・48 kHz。ステレオ（HRTF なし）は 24・32-bit / 44.1～384 kHz |
| DAC 出力 | 入力と同じ | 入力と同じ、または 44.1～384 kHz に固定 |
| AirPlay | なし | ステレオ（オンボード Wi-Fi 経由、実機では未確認。Apple 互換用ファイル 1 個は各自で用意、P4 の README 参照） |
| HRTF フィルタ | 最大 224 taps、5 モデル | 1536 taps（初期反射を含む）、6 プロファイル |
| 画面 | 128×64 OLED（任意） | 4.3 インチタッチスクリーン（ボード搭載） |
| DAC | PCM5102A、または DAC なしの PDM 直接出力 | PCM5102A |
| ビルド環境 | PlatformIO または ESP-IDF | ESP-IDF 6.1 以降 |

```bash
./build.sh                    # 対話メニューでバージョンと動作を選択
./build.sh s3 flash           # ESP32-S3 版をビルドして書き込み（sh1106、pdm、sh1106_pdm を追加可能）
./build.sh p4 flash           # ESP32-P4 版をビルドして書き込み
```

`build.sh` は macOS と Linux で動作します。以下は主に ESP32-S3 版の説明です。ESP32-P4 版は [p4_local_dac/README.md](p4_local_dac/README.md)（繁体字中国語）と[配線図](p4_local_dac/hardware/wiring_diagram.svg)を参照してください。

## ESP32-P4 版の操作画面

<p align="center">
  <img src="p4_local_dac/hardware/features.ja.png" alt="モードの選択、プロファイルの選択、音の調整、配色の選択" width="900">
  <br><sub>左から：モードの選択、プロファイルの選択、音の調整、配色の選択</sub>
</p>

- **ボタンと吹き出しメニュー：** ボタンをタップするとメニューが開き、左右にスワイプすると次の項目へ直接切り替わります。
- **チャンネル数とランプ：** 右上に、実際に音が出ているチャンネル数を表示します。緑は再生可能、赤のときは理由を表示します。
- **再生コントロール：** 前の曲、再生／一時停止、次の曲。USB ではパソコンのメディアキーとして働き、アイコンは再生状態に合わせて変わります。
- **音の調整：** 部屋、響き、頭囲、前方の高さ、ステレオ幅、各チャンネルの音量、低音と高音。変更はすぐに音へ反映され、部屋ごとに値を記憶します。
- **外観：** 5 種類のビジュアライザー、6 種類の配色、8 言語、4 方向の画面回転、明るさ調整。

<p align="center">
  <img src="p4_local_dac/hardware/landscape.ja.png" alt="横向き画面：メインと調整" width="900">
  <br><sub>横向きのメイン画面と調整画面</sub>
</p>

操作画面の画像は、ファームウェアと同じ画面プログラムを使ってパソコンで生成したものです。詳細は [p4_local_dac/README.md](p4_local_dac/README.md)（繁体字中国語）を参照してください。

## ディレクトリ構成

```text
.
├── build.sh                            # ビルド入口：ESP32-S3 版または ESP32-P4 版を選択
├── std_local_dac/                      # 【ESP32-S3 版】【フェーズ1】ローカル DAC 検証版 (単体 + OLED + ケース)
│   ├── main/                           # UAC2 5.1 + CDC 複合デバイス、HRTF DSP、I2S DAC、OLED VU メーター
│   ├── test_host/                      # ホスト側 C ユニットテスト (Ring Buffer・ITD/ILD・クリップ保護)
│   └── hardware/
│       ├── wiring_diagram.svg / .md    # ベクター配線図および接続ガイド
│       └── enclosure/                  # Bambu Studio 用 .3mf ケース + OpenSCAD パラメトリック設計
├── p4_local_dac/                       # 【ESP32-P4 版】5.1 / 7.1、1536-tap BRIR、4.3 インチタッチスクリーン
├── ext_wifi_lossless/                  # 【フェーズ2】Wi-Fi ロスレス無線伝送版 (🚧 開発中・実機未テスト)
│   ├── tx_usb_hrtf_wifi/               # 送信側 (TX): ESP32-S3 UAC2 5.1 -> HRTF -> ユニキャスト UDP
│   └── rx_wifi_dac/                    # 受信側 (RX): ESP32/S3 -> Jitter Buffer + ASRC -> PCM5102A
└── tools/
    ├── generate_brir_p4.py             # ESP32-P4 版の BRIR データ生成ツール
    ├── add_ku100_profile.py            # KU100 (SADIE II) を ESP32-P4 版の BRIR データに追加
    ├── generate_halfband_p4.py         # ESP32-P4 版のサンプリングレート変換フィルタ生成ツール
    ├── generate_hrir_profiles.py       # MIT 512-tap マスター全球面 DF-EQ / 球体回折 -> 5 種 224-tap HRIR 生成ツール
    └── kemar_to_header.py              # 旧版単一モデル KEMAR WAV 変換スクリプト
```

## 主な特徴

- **ドライバ不要の UAC2 5.1 + CDC 複合デバイス:** Windows 10/11 および macOS に接続するだけで **6 チャンネル 5.1 サラウンド（FL, FR, FC, LFE, SL, SR / 44.1 kHz / 16-bit PCM）** として認識され、同時に **USB CDC デバッグシリアルポート** も利用できます。
  > **サンプリングレート上限について：** ESP32-S3 は USB 1.1 Full-Speed（12 Mbps、Isochronous 上限 1023 bytes/ms）のみ搭載しているため、6ch 5.1 の実用上限は **48 kHz / 16-bit** です。**48 kHz を超えるサンプリングレート（96 kHz / 192 kHz 5.1 など）** へ拡張する場合は、ネイティブ **USB 2.0 High-Speed（480 Mbps）** を備えた **ESP32-P4** などのチップの使用を推奨します。
  > **現状：** `usb_device_uac` コンポーネントはホストに 44.1 kHz の単一レートのみを通知するため、48 kHz 切替コードはまだ有効ではありません。PI 制御と **6 点 5 次 Lagrange（Ultra モード、>96 dB SNR）／4 点 cubic Hermite（Classic 保持モード）** ステレオリサンプリングによる双方向クロックドリフト補償（±5000 ppm）を実装済みで、I2S/PDM 出力と USB ホスト間のクロック差を自動で吸収します。
- **FreeRTOS デュアルコア分担（Core 1 >90% フル演算モード + クラシックモード保持）:**
  - **Core 0:** TinyUSB UAC2 受信、CDC 対話コマンド、OLED 15 FPS 描画（または Wi-Fi UDP 送信）を担当し、C11 Atomic ロックフリー・リングバッファ経由でフレームを受け渡し。
  - **Core 1:** 最大 **224-tap（5.08 ms）** × 10 本の `dsps_fir_f32`（ESP32-S3 `_aes3` SIMD 最適化）5 プロファイル HRTF 畳み込み（MIT 512-sample マスター 710 方向全球面拡散音場等化による **DB-061 標準耳介 `K-HD`**・**DB-065 大型耳介 `KLRG`**、**224-tap Brown-Duda 球体回折+胴体反射 `SPHR`**、および従来の 128-tap **`KDF+`**・**`KRAW`** を保持）、**8 タップ非対称初期反射 + 4×4 Householder ユニタリ FDN 拡散残響**（頭内定位の解消）、**120 Hz 4 次 Linkwitz-Riley（24 dB/oct）サブウーファー LPF**、**150 Hz 低域位相固定型空間幅制御**、高域トーンチルト、ソフトクリップ保護、6 点 Lagrange リサンプリングを専任処理。閉ループ負荷ガバナにより標準で Core 1 負荷を **91.2%〜95.2%** に自動ロック（過負荷防止ガード付きで音切れゼロ）しつつ、`n` コマンドで従来の ~62% 負荷 Classic モードへいつでも切り替え可能です。
- **128×64 I2C OLED ダッシュボード:** 選択中の HRTF モデル（`K-HD` / `KLRG` / `SPHR` / `KDF+` / `KRAW` / `BYPS` / `MUTE`）、サンプリングレート、音量、Core 1 CPU 負荷、およびピークホールド付き 6ch リアルタイム VU メーターを表示（OLED 未接続時も自動でヘッドレス動作）。
- **Bambu Studio 対応 3D プリントケース:** サポート不要・完全水密な [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf) をそのまま Bambu Studio でスライス可能。
- **Wi-Fi ロスレス伝送 (`ext_wifi_lossless` — 🚧 開発中・実機未テスト):** 1.43–1.54 Mbps 非圧縮ステレオ PCM（44.1 / 48 kHz 自動同期）をユニキャスト UDP で低遅延送信し、受信側の PI 制御ソフトウェア ASRC でクロックドリフトを補償します。*※ ビルド検証済みですが、2 台の実機での無線テストは未実施です。*

## 5 種類の HRTF モデルと 3 段階 DSP 演算ティア（実機計測データ）

再生中でもノイズなしで **5 種類の HRIR モデル（`v` キー）** と **3 段階の DSP 演算ティア（`n` キー）** をシームレスに切り替え可能です。ESP32-S3 Core 1 の演算性能を **90% 以上**引き出しつつ、従来の 128-tap クラシックパイプラインも完全に保持しています：

### 1. 内蔵 5 プロファイル HRTF モデル（`v` キーで切替）

| OLED 表示 | モデル名 | 音響ソースと特徴 | 最大タップ数 |
| :---: | :--- | :--- | :---: |
| **`K-HD`** | **KEMAR Ultra-HD Std** *(標準)* | MIT 512-sample 無響室マスター（`full.zip` 全 14 仰角・710 方向）立体角重み付き全球面拡散音場等化、**DB-061 標準耳介** + 肩・胴体回折反射 + 低域回折補償 | 224 taps (5.08 ms) |
| **`KLRG`** | **KEMAR Ultra-HD Large** | 上記 710 方向全球面 DF-EQ の **DB-065 大型耳介モデル**（~7.2 kHz 耳甲介ノッチにより前後・頭外奥行き感を強化） | 224 taps (5.08 ms) |
| **`SPHR`** | **Spherical Hi-Fi Ultra** | Brown & Duda 剛球回折モデル + Woodworth 分数遅延 ITD + 耳介ノッチ + 肩・胸部二重微反射（測定リップルゼロで音楽再生に最適） | 224 taps (5.08 ms) |
| **`KDF+`** | **KEMAR-DF+ Classic** *(保持)* | 従来の MIT `diffuse.zip` 128-tap 拡散音場等化 + `<190 Hz` 低域補償 | 128 taps (2.90 ms) |
| **`KRAW`** | **KEMAR-DF Raw Classic** *(保持)* | 従来の MIT `diffuse.zip` 128-tap 無響室リファレンス係数 | 128 taps (2.90 ms) |

### 2. 3 段階 DSP モードと Arduino Nano ESP32 (240 MHz) 実機計測値（`n` キーで切替）

> 計測条件：44.1 kHz 5.1ch 連続再生（64 フレームあたりのリアルタイム上限 **`1451.2 µs`**、全切替で **`OVR:0 / UDR:0`**）。

| DSP モード (`n`) | 有効 FIR タップ数 | 空間残響・サブウーファー処理パイプライン | ドリフト補償補間 | 実測ブロック処理時間 | Core 1 実測負荷 |
| :--- | :---: | :--- | :--- | :---: | :---: |
| **`Ultra-HD`** *(標準)* | 閉ループ自動ロック **204–208 taps** | 8 タップ側壁初期反射 + **4×4 Householder ユニタリ FDN 拡散残響** + 120 Hz **LR4 (24 dB/oct)** + 150 Hz 低域位相固定幅 | **6 点 5 次 Lagrange** (>96 dB SNR) | **1329–1353 µs** | **91.6% – 93.2%** |
| **`Extreme`** | 目標 224t（過負荷保護 **212 taps**） | 上記フル Ultra-HD 空間パイプライン（自動ステップダウン安全保護付き） | **6 点 5 次 Lagrange** (>96 dB SNR) | **~1363 µs** | **~93.9%** |
| **`Classic`** *(従来保持)* | 固定 **128 taps** | 従来の軽量 4 タップ初期反射 + 120 Hz 2 次 Butterworth (12 dB/oct) + 全帯域 M/S 幅 | **4 点 Cubic Hermite** | **~950 µs** | **~65.5%** |

## ハードウェア配線（ESP32-S3 版、`std_local_dac`）

詳細は [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md) を参照してください：

| Arduino Nano ESP32 | ESP32-S3 GPIO | 接続モジュール | ピン | 備考 |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | PCM5102A の **`SCK` は必ず `GND` へ接続** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S ステレオ |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 100 kHz、アドレス `0x3C` |

**PCM5102A なし（Nano から直接出力）**：`*_pdm` 環境でビルドすると、`D2`（左）/ `D3`（右）から PDM 信号を直接出力します。それぞれに RC ローパスフィルタ（直列 1 kΩ + GND へ 10 nF）を入れ、1 µF の DC カットコンデンサを経由してアクティブスピーカーやアンプのライン入力に接続してください。ESP32-S3 には DAC が内蔵されていないため、音質・音量とも PCM5102A に劣ります。ヘッドホンの直接駆動は推奨しません。

## ビルドと書き込み（ESP32-S3 版）

**ESP-IDF (v5.x / v6.x)** または **PlatformIO** に対応しています：

```bash
# PlatformIO でビルドして Arduino Nano ESP32 へ書き込み (DFU)
cd std_local_dac
pio run -t upload                                    # PCM5102A + 0.96" SSD1306 OLED (デフォルト)
pio run -e arduino_nano_esp32_sh1106 -t upload       # PCM5102A + 1.3" SH1106 OLED
pio run -e arduino_nano_esp32_pdm -t upload          # DAC なし、D2/D3 から直接 PDM 出力 + SSD1306
pio run -e arduino_nano_esp32_sh1106_pdm -t upload   # DAC なし、D2/D3 から直接 PDM 出力 + SH1106

# ネイティブ ESP-IDF を使用する場合 (SH1106 は -DOLED_DRIVER=SH1106、DAC なしは -DAUDIO_OUTPUT=PDM を追加)
idf.py set-target esp32s3
idf.py build flash
```

**ボタン不要の書き込み**：`pio run -t upload` はまず CDC シリアルポートを 1200 bps で開閉し、ファームウェアが Arduino DFU に再起動してから書き込みます（`std_local_dac/scripts/dfu_auto.py`）。ファームウェアがハングしたりポートが見えない場合は、**RST を 1 回押し、オンボードの青色 LED が点灯している間（約 0.9 秒）にもう一度押す**と DFU に入ります。最終手段は `B1` を `GND` に短絡して RST を押し、ESP32-S3 ROM ダウンロードモードで esptool により app パーティション `0x10000` に書き込みます。

### USB CDC リアルタイム音質調整・デバッグコマンド (115200 bps)
- **HRTF アルゴリズム・演算ティア・空間音響チューニング：**
  - `v`：5 種類の HRTF モデル切替（`1: KEMAR Ultra-HD Std 標準耳介` → `2: KEMAR Ultra-HD Large 大型耳介` → `3: Spherical Hi-Fi Ultra` → `4: KEMAR-DF+ Classic 保持` → `5: KEMAR-DF Raw Classic 保持`）
  - `n`：DSP パイプラインモード切替（`Ultra-HD 自動ロック 192~224t + 4×4 FDN + LR4 + 6点 Lagrange` → `Extreme 224t` → `Classic 従来保持 128t + 4-tap ER + 4点 Hermite`）
  - `b`：**HRTF 3D** / **標準 5.1 ダウンミックス Bypass** をリアルタイム切替（A/B 比較）
  - `e`：空間外在化＆4×4 Householder FDN 残響切替（`Off` / `Studio RT60~0.24s` / `Cinema RT60~0.48s` / `Hall RT60~0.85s`）
  - `w`：音場幅／クロスフィード切替（`75% Narrow` / `100% Natural` / `125% Wide` / `150% Ultra`、Ultra 時は 150 Hz 低域位相固定）
  - `c`：センター音声（FC）ゲイン切替（`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`）
  - `s`：リアサラウンド（SL/SR）ゲイン切替（`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`）
  - `l`：サブウーファー（SW、120 Hz LR4 24 dB/oct LPF 内蔵）ゲイン切替（`Off` / `-6 dB` / `-3 dB` / `0 dB` / `+3 dB`）
  - `k`：高域トーンチルト切替（`Neutral 0dB` / `Warm -3dB` / `Airy +3dB`）
  - `x`：現在の全 HRTF パラメータおよび有効 FIR タップ数を表示
  - `0`：全 HRTF パラメータを推奨初期値（`Ultra-HD` + `KEMAR Ultra-HD Std`）にリセット
- **ハードウェア・システム診断：**
  - `h`：コマンド一覧を表示
  - `t`：内蔵 5.1ch セルフテスト音を再生
  - `m`：6 チャンネルのリアルタイムピークレベル（dBFS）を表示
  - `i`：OLED 状態 + I2C スキャン（点灯しない場合は A4/A5 の配線を自動診断）
  - `o`：OLED ブラインド書き込みテスト（ACK を無視してモジュールが表示できるか確認）
  - `u`：USB オーディオ受信状態、実測入出力 fps、クロックドリフト補償（`corr ppm` / `lvl_f`）を表示
  - `p`：（PDM 版のみ）PDM ディザ A（オン）/ B（オフ）を切り替え、ノイズを聴き比べ
  - `r`：Overrun / Underrun カウンタをリセット
  - `d`：Arduino DFU 書き込みモードで再起動（1200 bps タッチ / 青色 LED 点灯中に RST をもう一度押すのと同じ）

### 5.1ch テスト音源
Fraunhofer IIS の [AAC Multichannel Test Files](https://www2.iis.fraunhofer.de/AAC/multichannel.html)（例：`ChID-BLITS-EBU-Narration.mp4`、HE-AAC 5.1 / 44.1 kHz、各チャンネルが自身の位置を読み上げます）を推奨します。ダウンロードしたファイルは `audio/` に置いてください（`.gitignore` 済みでリポジトリには含めません）。システム出力を **ESP32 5.1 HRTF Audio** に切り替えて再生します：

```bash
afplay audio/ChID-BLITS-EBU-Narration.mp4
```

OLED の `FL FR FC SW SL SR` VU メーターが読み上げ順に振れます。

## 内蔵 5 プロファイル 224-tap HRIR と再生成ツール

MIT Media Lab **512-sample 無響室マスター KEMAR (`full.zip`、710 方向全球面拡散音場等化、DB-061 標準耳介および DB-065 大型耳介)**、**224-tap Brown-Duda 球体頭部＋胴体回折モデル**、および従来の **MIT `diffuse.zip` 128-tap** から生成した 5 種類の HRIR を標準搭載しています（`esp-dsp` 時間反転 SIMD 形式）。再生成する場合：

```bash
python3 tools/generate_hrir_profiles.py \
  --full-dir /path/to/kemar_full \
  --diffuse-dir /path/to/diffuse/elev0 \
  --out std_local_dac/main/hrir_coeffs.h \
  --out-wifi-128 ext_wifi_lossless/tx_usb_hrtf_wifi/main/hrir_coeffs.h
```

## ライセンス

[MIT License](LICENSE) の下で公開されています。
