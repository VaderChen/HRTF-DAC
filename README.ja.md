# HRTF-DAC

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

**Arduino Nano ESP32 (ESP32-S3)** をドライバ不要の **5.1ch USB オーディオデバイス (UAC2, 44.1 kHz / 16-bit)** として動作させ、`esp-dsp` のハードウェア最適化により **10 本の 128-tap HRTF 畳み込み** をリアルタイム実行し、3D 立体音響の 2ch ステレオへダウンミックスするファームウェアです。**ローカル PCM5102A DAC + 128×64 I2C OLED メーター版** と **2 台構成の Wi-Fi ロスレス伝送版** の両方を収録しています。

<p align="center">
  <img src="assets/macos_51_setup.jpg" alt="macOS Audio MIDI 設定で ESP32 5.1 HRTF Audio が 5.1 サラウンドとして認識された画面" width="540">
</p>

<p align="center">
  <img src="std_local_dac/hardware/wiring_diagram.svg" alt="std_local_dac Wiring Diagram" width="820">
</p>

## ディレクトリ構成

```text
.
├── std_local_dac/                      # 【フェーズ1】ローカル DAC 検証版 (単体 + OLED + ケース)
│   ├── main/                           # UAC2 5.1 + CDC 複合デバイス、HRTF DSP、I2S DAC、OLED VU メーター
│   ├── test_host/                      # ホスト側 C ユニットテスト (Ring Buffer・ITD/ILD・クリップ保護)
│   └── hardware/
│       ├── wiring_diagram.svg / .md    # ベクター配線図および接続ガイド
│       └── enclosure/                  # Bambu Studio 用 .3mf ケース + OpenSCAD パラメトリック設計
├── ext_wifi_lossless/                  # 【フェーズ2】Wi-Fi ロスレス無線伝送版 (🚧 開発中・実機未テスト)
│   ├── tx_usb_hrtf_wifi/               # 送信側 (TX): ESP32-S3 UAC2 5.1 -> HRTF -> ユニキャスト UDP
│   └── rx_wifi_dac/                    # 受信側 (RX): ESP32/S3 -> Jitter Buffer + ASRC -> PCM5102A
└── tools/
    └── kemar_to_header.py              # MIT KEMAR WAV -> 128-tap hrir_coeffs.h 変換スクリプト
```

## 主な特徴

- **ドライバ不要の UAC2 5.1 + CDC 複合デバイス:** Windows 10/11 および macOS に接続するだけで **6 チャンネル 5.1 サラウンド（FL, FR, FC, LFE, SL, SR / 44.1 kHz / 16-bit PCM）** として認識され、同時に **USB CDC デバッグシリアルポート** も利用できます。
  > **サンプリングレート上限について：** ESP32-S3 は USB 1.1 Full-Speed（12 Mbps、Isochronous 上限 1023 bytes/ms）のみ搭載しているため、6ch 5.1 の実用上限は **48 kHz / 16-bit** です。**48 kHz を超えるサンプリングレート（96 kHz / 192 kHz 5.1 など）** へ拡張する場合は、ネイティブ **USB 2.0 High-Speed（480 Mbps）** を備えた **ESP32-P4** などのチップの使用を推奨します。
  > **現状：** `usb_device_uac` コンポーネントはホストに 44.1 kHz の単一レートのみを通知するため、48 kHz 切替コードはまだ有効ではありません。PI 制御と 4 点 cubic Hermite ステレオリサンプリングによる双方向クロックドリフト補償（±5000 ppm）を実装済みで、I2S/PDM 出力と USB ホスト間のクロック差を自動で吸収します。
- **FreeRTOS デュアルコア分担:**
  - **Core 0:** TinyUSB UAC2 受信、CDC 対話コマンド、OLED 15 FPS 描画（または Wi-Fi UDP 送信）を担当し、C11 Atomic ロックフリー・リングバッファ経由でフレームを受け渡し。
  - **Core 1:** 10 × 128-tap `dsps_fir_f32`（ESP32-S3 `_aes3` 最適化）HRTF 畳み込み、LFE `-3 dB` ミックス、ソフトクリッピング保護、I2S DMA 出力を専任処理。
- **128×64 I2C OLED ダッシュボード:** モード（`HRTF3D` / `BYPASS` / `MUTE`）、音量、Core 1 CPU 負荷、およびピークホールド付き 6ch リアルタイム VU メーターを表示（OLED 未接続時も自動でヘッドレス動作）。
- **Bambu Studio 対応 3D プリントケース:** サポート不要・完全水密な [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf) をそのまま Bambu Studio でスライス可能。
- **Wi-Fi ロスレス伝送 (`ext_wifi_lossless` — 🚧 開発中・実機未テスト):** 1.43–1.54 Mbps 非圧縮ステレオ PCM（44.1 / 48 kHz 自動同期）をユニキャスト UDP で低遅延送信し、受信側の PI 制御ソフトウェア ASRC でクロックドリフトを補償します。*※ ビルド検証済みですが、2 台の実機での無線テストは未実施です。*

## ハードウェア配線（`std_local_dac`）

詳細は [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md) を参照してください：

| Arduino Nano ESP32 | ESP32-S3 GPIO | 接続モジュール | ピン | 備考 |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | PCM5102A の **`SCK` は必ず `GND` へ接続** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S ステレオ |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 100 kHz、アドレス `0x3C` |

**PCM5102A なし（Nano から直接出力）**：`*_pdm` 環境でビルドすると、`D2`（左）/ `D3`（右）から PDM 信号を直接出力します。それぞれに RC ローパスフィルタ（直列 1 kΩ + GND へ 10 nF）を入れ、1 µF の DC カットコンデンサを経由してアクティブスピーカーやアンプのライン入力に接続してください。ESP32-S3 には DAC が内蔵されていないため、音質・音量とも PCM5102A に劣ります。ヘッドホンの直接駆動は推奨しません。

## ビルドと書き込み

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

### USB CDC デバッグコマンド (115200 bps)
- `h`：コマンド一覧を表示
- `b`：**HRTF 3D** / **標準 5.1 ダウンミックス Bypass** をリアルタイム切替（A/B 比較）
- `t`：内蔵 5.1ch + PCM5102A セルフテスト音を再生
- `m`：6 チャンネルのリアルタイムピークレベル（dBFS）を表示
- `l`：LFE ゲイン切替（`-6 dB` / `-3 dB` / `0 dB`）
- `i`：OLED 状態 + I2C スキャン（点灯しない場合は A4/A5 の配線を自動診断）
- `o`：OLED ブラインド書き込みテスト（ACK を無視してモジュールが表示できるか確認）
- `u`：USB オーディオ受信状態（パケット数、DWC2 RX FIFO、リングバッファ）
- `p`：（PDM 版のみ）PDM ディザ A（オン）/ B（オフ）を切り替え、ノイズを聴き比べ
- `r`：Overrun / Underrun カウンタをリセット
- `d`：Arduino DFU 書き込みモードで再起動（1200 bps タッチ / 青色 LED 点灯中に RST をもう一度押すのと同じ）

### 5.1ch テスト音源
Fraunhofer IIS の [AAC Multichannel Test Files](https://www2.iis.fraunhofer.de/AAC/multichannel.html)（例：`ChID-BLITS-EBU-Narration.mp4`、HE-AAC 5.1 / 44.1 kHz、各チャンネルが自身の位置を読み上げます）を推奨します。ダウンロードしたファイルは `audio/` に置いてください（`.gitignore` 済みでリポジトリには含めません）。システム出力を **ESP32 5.1 HRTF Audio** に切り替えて再生します：

```bash
afplay audio/ChID-BLITS-EBU-Narration.mp4
```

OLED の `FL FR FC SW SL SR` VU メーターが読み上げ順に振れます。

## MIT KEMAR HRIR 係数のインポート

初期状態では ITD/ILD 検証用の合成 HRIR を内蔵しています。MIT KEMAR Compact データセット（`elev0/`）を取り込む場合：

```bash
python3 tools/kemar_to_header.py \
  --kemar-dir /path/to/compact/elev0 \
  --out std_local_dac/main/hrir_coeffs.h
```

## ライセンス

[MIT License](LICENSE) の下で公開されています。
