# HRTF-DAC

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

Turn an **Arduino Nano ESP32 (ESP32-S3)** into a driverless **5.1-channel USB Audio Class 2.0 (UAC2) sound card (44.1 kHz / 16-bit)** with real-time on-chip **10 × 128-tap HRTF binaural convolution** accelerated by `esp-dsp`. Includes both a **local PCM5102A DAC + 128×64 I2C OLED dashboard** build and a **dual-board lossless Wi-Fi UDP audio** extension.

<p align="center">
  <img src="assets/macos_51_setup.jpg" alt="macOS Audio MIDI Setup recognizing ESP32 5.1 HRTF Audio as 5.1 Surround" width="540">
</p>

<p align="center">
  <img src="std_local_dac/hardware/wiring_diagram.svg" alt="std_local_dac Wiring Diagram" width="820">
</p>

## Repository Layout

```text
.
├── std_local_dac/                      # [Phase 1] Standalone Local DAC + OLED + 3D Enclosure
│   ├── main/                           # UAC2 5.1 + CDC composite, HRTF DSP, I2S DAC, OLED VU meter
│   ├── test_host/                      # Host C unit tests (ring buffer, ITD/ILD, saturation)
│   └── hardware/
│       ├── wiring_diagram.svg / .md    # Vector wiring diagram & hardware checklist
│       └── enclosure/                  # Bambu Studio .3mf enclosure + parametric OpenSCAD source
├── ext_wifi_lossless/                  # [Phase 2] Lossless Wi-Fi Audio (🚧 WIP / Untested on Hardware)
│   ├── tx_usb_hrtf_wifi/               # TX (ESP32-S3): USB 5.1 -> HRTF -> Lossless UDP stream
│   └── rx_wifi_dac/                    # RX (ESP32/S3): Jitter Buffer + ASRC -> PCM5102A DAC
└── tools/
    └── kemar_to_header.py              # MIT KEMAR WAV -> 128-tap hrir_coeffs.h converter
```

## Key Features

- **Driverless UAC2 5.1 + CDC Composite:** Plug-and-play on Windows 10/11 and macOS as a **6-channel 5.1 surround device (FL, FR, FC, LFE, SL, SR) at 44.1 kHz / 16-bit PCM**, alongside a **USB CDC virtual serial console**.
  > **Sample Rate Hardware Note:** ESP32-S3 only provides USB 1.1 Full-Speed (12 Mbps, 1023 bytes/ms max isochronous packet), capping reliable 6-channel 5.1 streaming at **48 kHz / 16-bit**. To exceed **48 kHz (e.g., 96 kHz / 192 kHz 5.1)**, a chip with native **USB 2.0 High-Speed (480 Mbps)** such as **ESP32-P4** is recommended.
  > **Current status:** the `usb_device_uac` component advertises a single 44.1 kHz rate to the host, so the 48 kHz switching code is not active yet. Bidirectional clock-drift compensation (PI-controlled 4-point cubic Hermite stereo resampling, ±5000 ppm) is built in to absorb clock mismatch between I2S/PDM output and the USB host.
- **Dual-Core FreeRTOS Architecture:**
  - **Core 0:** TinyUSB UAC2 reception, CDC interactive CLI, 15 FPS OLED rendering (or Wi-Fi UDP TX), feeding audio frames through a C11 atomic lock-free SPSC ring buffer.
  - **Core 1:** Dedicated real-time DSP running 10 × 128-tap `dsps_fir_f32` (ESP32-S3 `_aes3` accelerated) multi-profile HRTF convolution (**MIT KEMAR Diffuse-Field + Bass Compensation `KDF+`**, **Brown-Duda Spherical Head Model `SPHR`**, and **Raw KEMAR-DF `KRAW`**), **binaural decorrelated early-reflection room externalizer**, **120 Hz 2nd-order Butterworth subwoofer LPF**, spatial width & high-frequency tone tilt controls, soft-clipping protection, clock-drift resampling, and I2S DMA output.
- **128×64 I2C OLED Dashboard:** Displays active HRTF profile (`KDF+` / `SPHR` / `KRAW` / `BYPS` / `MUTE`), sample rate, volume, Core 1 DSP load, and 6-channel real-time horizontal VU meters with peak-hold indicators (gracefully runs headless if no OLED is attached).
- **Bambu Studio 3D-Printable Enclosure:** Ready-to-slice, support-free, 100% watertight [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf) plus parametric [enclosure.scad](std_local_dac/hardware/enclosure/enclosure.scad).
- **Lossless Wi-Fi Audio (`ext_wifi_lossless` — 🚧 WIP / Untested on Hardware):** 1.43–1.54 Mbps uncompressed stereo PCM (44.1 / 48 kHz auto-synced) over unicast UDP (`WIFI_PS_NONE` + WMM Voice QoS), paired with a PI-controlled software ASRC on the receiver. *Note: Build-verified, but not yet tested on dual physical boards.*

## Hardware Wiring (`std_local_dac`)

See [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md) for full details:

| Arduino Nano ESP32 | ESP32-S3 GPIO | Target Module | Pin | Notes |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | Tie PCM5102A **`SCK` to `GND`** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S Stereo |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 100 kHz, addr `0x3C` |

**Without PCM5102A (direct output from the Nano)**: build a `*_pdm` environment and `D2` (left) / `D3` (right) output a PDM signal directly. Add an RC low-pass filter on each (1 kΩ in series + 10 nF to GND), then a 1 µF DC-blocking capacitor into the line-in of powered speakers or an amplifier. The ESP32-S3 has no built-in DAC, so quality and level are below the PCM5102A; driving headphones directly is not recommended.

## Build & Flash

Supports **ESP-IDF (v5.x / v6.x)** or **PlatformIO**:

```bash
# Build & flash to Arduino Nano ESP32 via PlatformIO (DFU)
cd std_local_dac
pio run -t upload                                    # PCM5102A + 0.96" SSD1306 OLED (default)
pio run -e arduino_nano_esp32_sh1106 -t upload       # PCM5102A + 1.3" SH1106 OLED
pio run -e arduino_nano_esp32_pdm -t upload          # No DAC, direct PDM on D2/D3 + SSD1306
pio run -e arduino_nano_esp32_sh1106_pdm -t upload   # No DAC, direct PDM on D2/D3 + SH1106

# Or using native ESP-IDF (add -DOLED_DRIVER=SH1106 for SH1106, -DAUDIO_OUTPUT=PDM for no DAC)
idf.py set-target esp32s3
idf.py build flash
```

**Button-free upload**: `pio run -t upload` first opens the CDC port at 1200 bps; the firmware reboots into the Arduino DFU bootloader and the upload proceeds (`std_local_dac/scripts/dfu_auto.py`). If the firmware hangs or the port is gone, **press RST once, then press it again while the onboard blue LED is lit (~0.9 s)** to enter DFU. Last resort: short `B1` to `GND` and press RST for ESP32-S3 ROM download mode, then write the app partition at `0x10000` with esptool.

### USB CDC Interactive Tuning & Debug Commands (115200 bps)
- **Real-Time HRTF Algorithm & Psychoacoustic Tuning:**
  - `v`: Cycle HRTF algorithm profile (`0: KEMAR-DF+ Bass-Compensated` → `1: Spherical Hi-Fi Brown-Duda` → `2: KEMAR-DF Raw`)
  - `b`: Toggle **HRTF 3D** vs. **Standard 5.1 Downmix Bypass** (instant A/B comparison)
  - `e`: Cycle room externalization / early reflections (`Off` / `Studio -16dB` / `Cinema -12dB` / `Hall -8.5dB` to eliminate in-head localization)
  - `w`: Cycle spatial width / crossfeed (`75% Narrow` / `100% Natural` / `125% Wide` / `150% Ultra`)
  - `c`: Cycle Center dialogue (`FC`) level (`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`)
  - `s`: Cycle Surround (`SL/SR`) level (`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`)
  - `l`: Cycle Subwoofer (`SW`, with 120 Hz LPF) level (`Off` / `-6 dB` / `-3 dB` / `0 dB` / `+3 dB`)
  - `k`: Cycle high-frequency tone tilt (`Neutral 0dB` / `Warm -3dB` / `Airy +3dB`)
  - `x`: Print all current HRTF & spatial tuning parameters
  - `0`: Reset all HRTF parameters to recommended defaults
- **Hardware & System Diagnostics:**
  - `h`: Show command help
  - `t`: Run built-in 5.1 channel sine sweep self-test
  - `m`: Print live 6-channel peak levels (dBFS)
  - `i`: OLED status + I2C scan (diagnoses A4/A5 wiring when the OLED is not lit)
  - `o`: OLED blind-write test (ignores ACK to check whether the module can still display)
  - `u`: USB audio receive status, measured in/out fps, and clock-drift compensation (`corr ppm` / `lvl_f`)
  - `p`: (PDM builds only) Toggle PDM dither A (on) / B (off) to compare the noise floor by ear
  - `r`: Reset Overrun / Underrun counters
  - `d`: Reboot into Arduino DFU upload mode (same as 1200 bps touch / second RST press while the blue LED is lit)

### 5.1 Test Audio
Use the [AAC Multichannel Test Files](https://www2.iis.fraunhofer.de/AAC/multichannel.html) from Fraunhofer IIS (e.g. `ChID-BLITS-EBU-Narration.mp4`, HE-AAC 5.1 / 44.1 kHz, each channel announces its own position). Put the download in `audio/` (git-ignored, not part of the repository), switch the system output to **ESP32 5.1 HRTF Audio**, then play:

```bash
afplay audio/ChID-BLITS-EBU-Narration.mp4
```

The OLED `FL FR FC SW SL SR` VU meters should move one by one as each channel is announced.

## Built-in Multi-Profile HRIRs & Custom Generation

The firmware ships with three real-time switchable 128-tap HRIR profiles generated from MIT Media Lab's **Diffuse-Field Equalized KEMAR (`diffuse.zip`)** dataset and the **Brown-Duda physical spherical-head diffraction model** via `tools/generate_hrir_profiles.py`. To regenerate from a custom KEMAR `elev0/` directory:

```bash
python3 tools/generate_hrir_profiles.py \
  --kemar-dir /path/to/diffuse/elev0 \
  --out std_local_dac/main/hrir_coeffs.h
```

## License

Released under the [MIT License](LICENSE).
