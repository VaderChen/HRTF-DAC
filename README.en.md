# HRTF-DAC

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

Turn an **Arduino Nano ESP32 (ESP32-S3)** into a driverless **5.1-channel USB Audio Class 2.0 (UAC2) sound card (44.1 kHz / 16-bit)** with real-time on-chip **10 × up-to-224-tap multi-profile HRTF binaural convolution + 4×4 Householder FDN room reverb** accelerated by `esp-dsp` (default Ultra-HD tier dynamically harnesses **>90% Core 1 DSP compute**, while preserving the classic 128-tap mode). Includes both a **local PCM5102A DAC + 128×64 I2C OLED dashboard** build and a **dual-board lossless Wi-Fi UDP audio** extension.

<p align="center">
  <a href="assets/p4_demo.mp4"><img src="assets/p4_demo.webp" alt="Screen recording of the ESP32-P4 version: 7.1.4 content and five visualizations" width="360"></a>
  <br><sub>Recorded from the ESP32-P4 device while it plays 7.1.4 content: level meters, spectrum, waveform, sound field and stereo phase (screen in Traditional Chinese). <a href="assets/p4_demo.mp4">Watch the full video</a> (25 s, no sound)</sub>
</p>

<p align="center">
  <img src="assets/macos_51_setup.jpg" alt="macOS Audio MIDI Setup recognizing ESP32 5.1 HRTF Audio as 5.1 Surround" width="540">
</p>

<p align="center">
  <img src="std_local_dac/hardware/wiring_diagram.svg" alt="std_local_dac Wiring Diagram" width="820">
  <br><sub>ESP32-S3 wiring</sub>
</p>

<p align="center">
  <img src="p4_local_dac/hardware/wiring_diagram.svg" alt="p4_local_dac Wiring Diagram" width="820">
  <br><sub>ESP32-P4 wiring (labels in Traditional Chinese)</sub>
</p>

<p align="center">
  <img src="p4_local_dac/hardware/dac_solder_jumpers.jpg" alt="GY-PCM5102A solder jumpers" width="820">
  <br><sub>GY-PCM5102A back-side jumpers (ESP32-P4 wiring): solder the two pads under each colored block. 1, 2, 4: middle to GND (the pad nearest the six holes). 3: middle to 3.3V (the pad farthest from them). Never join all three. The printed H/L can be reversed, so find GND with a meter first.</sub>
</p>

## Choose a Version

This repository holds two independent firmware versions. Build the one that matches your board:

| | ESP32-S3 (`std_local_dac`) | ESP32-P4 (`p4_local_dac`) |
| :--- | :--- | :--- |
| Board | Arduino Nano ESP32 | Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 |
| USB input | 5.1, 16-bit / 44.1 kHz | 5.1 / 7.1 / 7.1.4 (experimental), switchable, 24-bit / 44.1 and 48 kHz; stereo (no HRTF) 24 and 32-bit / 44.1 to 384 kHz |
| DAC output | Same rate as the input | Same rate as the input, or fixed at 44.1 to 384 kHz |
| AirPlay | No | Stereo, over the on-board Wi-Fi (not yet verified on hardware; you must supply one Apple interop file yourself, see the P4 README) |
| HRTF filters | Up to 224 taps, 5 models | 1536 taps (early reflections included), 6 profiles |
| Display | 128×64 OLED (optional) | 4.3" touchscreen (on board) |
| DAC | PCM5102A, or direct PDM output without a DAC | PCM5102A |
| Toolchain | PlatformIO or ESP-IDF | ESP-IDF 6.1 or later |

```bash
./build.sh                    # Interactive menu: pick a version and an action
./build.sh s3 flash           # Build and flash the ESP32-S3 version (add sh1106, pdm or sh1106_pdm)
./build.sh p4 flash           # Build and flash the ESP32-P4 version
```

`build.sh` runs on macOS and Linux. The rest of this page covers the ESP32-S3 version. For the ESP32-P4 version, see [p4_local_dac/README.md](p4_local_dac/README.md) (Traditional Chinese) and its [wiring diagram](p4_local_dac/hardware/wiring_diagram.svg).

## ESP32-P4 Screens

<p align="center">
  <img src="p4_local_dac/hardware/features.en.png" alt="Choosing a mode, choosing a profile, tuning the sound, choosing a theme" width="900">
  <br><sub>Left to right: choosing a mode, choosing a profile, tuning the sound, choosing a theme</sub>
</p>

- **Buttons and pop-up menus:** tap a button to open its menu, or swipe the button to step to the next option.
- **Channel count and status light:** the top right shows how many channels carry sound right now. Green means ready to play; when the light is red, the reason is shown.
- **Playback control:** previous track, play/pause and next track. Over USB they act as the computer's media keys, and the icon follows the playback state.
- **Sound tuning:** room, ambience, head size, front height, width, channel levels, bass and treble. You hear each change immediately, and each room remembers its own values.
- **Appearance:** seven visualizations, six themes, eight languages, four screen orientations and adjustable brightness.

<p align="center">
  <img src="p4_local_dac/hardware/landscape.en.png" alt="Landscape layout: main page and tuning page" width="900">
  <br><sub>Main and tuning pages in landscape</sub>
</p>

These menu and landscape images were rendered on a computer with the same UI code as the firmware. See [p4_local_dac/README.md](p4_local_dac/README.md) (Traditional Chinese) for details.

## Repository Layout

```text
.
├── build.sh                            # Build entry point: choose ESP32-S3 or ESP32-P4
├── std_local_dac/                      # [ESP32-S3] [Phase 1] Standalone Local DAC + OLED + 3D Enclosure
│   ├── main/                           # UAC2 5.1 + CDC composite, HRTF DSP, I2S DAC, OLED VU meter
│   ├── test_host/                      # Host C unit tests (ring buffer, ITD/ILD, saturation)
│   └── hardware/
│       ├── wiring_diagram.svg / .md    # Vector wiring diagram & hardware checklist
│       └── enclosure/                  # Bambu Studio .3mf enclosure + parametric OpenSCAD source
├── p4_local_dac/                       # [ESP32-P4] 5.1 / 7.1, 1536-tap BRIR, 4.3" touchscreen
├── ext_wifi_lossless/                  # [Phase 2] Lossless Wi-Fi Audio (🚧 WIP / Untested on Hardware)
│   ├── tx_usb_hrtf_wifi/               # TX (ESP32-S3): USB 5.1 -> HRTF -> Lossless UDP stream
│   └── rx_wifi_dac/                    # RX (ESP32/S3): Jitter Buffer + ASRC -> PCM5102A DAC
└── tools/
    ├── generate_brir_p4.py             # BRIR data generator for the ESP32-P4 version
    ├── add_ku100_profile.py            # Adds the KU100 (SADIE II) to the ESP32-P4 BRIR data
    ├── generate_halfband_p4.py         # Sample rate converter filter generator for the ESP32-P4 version
    ├── generate_hrir_profiles.py       # MIT 512-tap Master True DF-EQ / Spherical -> 5-profile 224-tap HRIR generator
    └── kemar_to_header.py              # Legacy single-profile KEMAR WAV converter
```

## Key Features

- **Driverless UAC2 5.1 + CDC Composite:** Plug-and-play on Windows 10/11 and macOS as a **6-channel 5.1 surround device (FL, FR, FC, LFE, SL, SR) at 44.1 kHz / 16-bit PCM**, alongside a **USB CDC virtual serial console**.
  > **Sample Rate Hardware Note:** ESP32-S3 only provides USB 1.1 Full-Speed (12 Mbps, 1023 bytes/ms max isochronous packet), capping reliable 6-channel 5.1 streaming at **48 kHz / 16-bit**. To exceed **48 kHz (e.g., 96 kHz / 192 kHz 5.1)**, a chip with native **USB 2.0 High-Speed (480 Mbps)** such as **ESP32-P4** is recommended.
  > **Current status:** the `usb_device_uac` component advertises a single 44.1 kHz rate to the host, so the 48 kHz switching code is not active yet. Bidirectional clock-drift compensation — PI-controlled **6-point 5th-order Lagrange (Ultra tier, >96 dB SNR) / 4-point cubic Hermite (preserved Classic tier)** stereo resampling (±5000 ppm) — is built in to absorb clock mismatch between I2S/PDM output and the USB host.
- **Dual-Core FreeRTOS Architecture (>90% Core 1 Ultra-HD Compute + Preserved Classic Mode):**
  - **Core 0:** TinyUSB UAC2 reception, CDC interactive CLI, 15 FPS OLED rendering (or Wi-Fi UDP TX), feeding audio frames through a C11 atomic lock-free SPSC ring buffer.
  - **Core 1:** Dedicated real-time DSP running 10 × up-to-**224-tap (5.08 ms)** `dsps_fir_f32` (ESP32-S3 `_aes3` SIMD accelerated) 5-profile HRTF convolution — **MIT 512-sample Master 710-direction True Spherical Diffuse-Field EQ for DB-061 Standard Pinna (`K-HD`)** and **DB-065 Large Pinna (`KLRG`)**, **224-tap Brown-Duda Spherical Head + Torso Model (`SPHR`)**, plus preserved 128-tap **`KDF+`** and **`KRAW`** classic profiles — paired with **8-tap asymmetric lateral early reflections + 4×4 Householder unitary FDN late diffuse room reverb**, **120 Hz 4th-order Linkwitz-Riley (24 dB/oct) subwoofer crossover**, **150 Hz bass-anchored spatial width**, high-frequency tone tilt, soft-clipping protection, and 6-point Lagrange drift resampling. A closed-loop compute governor locks Core 1 in the **91.2%–95.2%** sweet spot with automatic anti-overload protection (zero dropouts), while command `n` lets you switch live to the ~62%-load 128-tap Classic pipeline anytime.
- **128×64 I2C OLED Dashboard:** Displays active HRTF profile (`K-HD` / `KLRG` / `SPHR` / `KDF+` / `KRAW` / `BYPS` / `MUTE`), sample rate, volume, Core 1 DSP load, and 6-channel real-time horizontal VU meters with peak-hold indicators (gracefully runs headless if no OLED is attached).
- **Bambu Studio 3D-Printable Enclosure:** Ready-to-slice, support-free, 100% watertight [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf) plus parametric [enclosure.scad](std_local_dac/hardware/enclosure/enclosure.scad).
- **Lossless Wi-Fi Audio (`ext_wifi_lossless` — 🚧 WIP / Untested on Hardware):** 1.43–1.54 Mbps uncompressed stereo PCM (44.1 / 48 kHz auto-synced) over unicast UDP (`WIFI_PS_NONE` + WMM Voice QoS), paired with a PI-controlled software ASRC on the receiver. *Note: Build-verified, but not yet tested on dual physical boards.*

## 5 HRTF Profiles & 3 DSP Compute Tiers (Hardware-Verified Telemetry)

Switch seamlessly with zero clicks/pops during live playback across **5 HRIR profiles (`v` key)** and **3 DSP compute tiers (`n` key)** — pushing ESP32-S3 Core 1 past **90%** real-time compute utilization while keeping the classic 128-tap pipeline intact for instant A/B comparison:

### 1. Five Built-In HRTF Profiles (`v` to cycle)

| OLED Tag | Profile Name | Acoustic Source & Characteristics | Max FIR Length |
| :---: | :--- | :--- | :---: |
| **`K-HD`** | **KEMAR Ultra-HD Std** *(Default)* | MIT 512-sample anechoic master (`full.zip`, all 14 elevations / 710 directions) solid-angle-weighted True Spherical Diffuse-Field EQ, **DB-061 Standard Pinna** + full shoulder/torso reflections + `<145 Hz` diffraction recovery | 224 taps (5.08 ms) |
| **`KLRG`** | **KEMAR Ultra-HD Large** | Same 710-direction True Spherical DF-EQ using **DB-065 Large Anthropometric Pinna** (~7.2 kHz concha notch for stronger front/back & out-of-head depth on larger ears) | 224 taps (5.08 ms) |
| **`SPHR`** | **Spherical Hi-Fi Ultra** | Brown & Duda rigid-sphere diffraction + Woodworth fractional ITD + pinna notches + dual shoulder/torso micro-reflections (zero measurement ripple, silky smooth for music) | 224 taps (5.08 ms) |
| **`KDF+`** | **KEMAR-DF+ Classic** *(Preserved)* | Classic MIT `diffuse.zip` 128-tap diffuse-field HRIR + `<190 Hz` bass diffraction compensation | 128 taps (2.90 ms) |
| **`KRAW`** | **KEMAR-DF Raw Classic** *(Preserved)* | Classic MIT `diffuse.zip` 128-tap uncompensated anechoic reference | 128 taps (2.90 ms) |

### 2. Three DSP Modes & Real-Silicon Benchmarks on Arduino Nano ESP32 @ 240 MHz (`n` to cycle)

> Measured during continuous 44.1 kHz 5.1 streaming (`64-frame` real-time block budget = **`1451.2 µs`**, **`OVR:0 / UDR:0`** across all live switches).

| DSP Mode (`n`) | Active FIR Taps | Room Acoustics & Subwoofer Crossover Pipeline | Drift Resampler | Measured Block Time | Core 1 Utilization |
| :--- | :---: | :--- | :--- | :---: | :---: |
| **`Ultra-HD`** *(Default)* | Closed-loop locked at **204–208 taps** | 8-tap lateral early reflections + **4×4 Householder unitary FDN diffuse reverb** + 120 Hz **LR4 (24 dB/oct)** + 150 Hz bass-anchored width | **6-point 5th-order Lagrange** (>96 dB SNR) | **1329–1353 µs** | **91.6% – 93.2%** |
| **`Extreme`** | Target 224t (auto-guarded at **212 taps**) | Full Ultra-HD spatial pipeline with real-time anti-overload safety step-down | **6-point 5th-order Lagrange** (>96 dB SNR) | **~1363 µs** | **~93.9%** |
| **`Classic`** *(Preserved)* | Fixed **128 taps** | Classic 4-tap early reflections + 120 Hz 2nd-order Butterworth (12 dB/oct) + full-band M/S width | **4-point Cubic Hermite** | **~950 µs** | **~65.5%** |

## Hardware Wiring (ESP32-S3, `std_local_dac`)

See [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md) for full details:

| Arduino Nano ESP32 | ESP32-S3 GPIO | Target Module | Pin | Notes |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | Tie PCM5102A **`SCK` to `GND`** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S Stereo |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 100 kHz, addr `0x3C` |

**Without PCM5102A (direct output from the Nano)**: build a `*_pdm` environment and `D2` (left) / `D3` (right) output a PDM signal directly. Add an RC low-pass filter on each (1 kΩ in series + 10 nF to GND), then a 1 µF DC-blocking capacitor into the line-in of powered speakers or an amplifier. The ESP32-S3 has no built-in DAC, so quality and level are below the PCM5102A; driving headphones directly is not recommended.

## Build & Flash (ESP32-S3)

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
- **Real-Time HRTF Algorithm, Compute Tier & Psychoacoustic Tuning:**
  - `v`: Cycle 5 HRTF algorithm profiles (`1: KEMAR Ultra-HD Std DB-061` → `2: KEMAR Ultra-HD Large DB-065` → `3: Spherical Hi-Fi Ultra` → `4: KEMAR-DF+ Classic` → `5: KEMAR-DF Raw Classic`)
  - `n`: Cycle DSP pipeline mode (`Ultra-HD Adaptive 192~224t + 4×4 FDN + LR4 + 6pt-Lagrange` → `Extreme 224t` → `Classic Preserved 128t + 4-tap ER + 4pt-Hermite`)
  - `b`: Toggle **HRTF 3D** vs. **Standard 5.1 Downmix Bypass** (instant A/B comparison)
  - `e`: Cycle room externalization & 4×4 Householder FDN reverb (`Off` / `Studio RT60~0.24s` / `Cinema RT60~0.48s` / `Hall RT60~0.85s`)
  - `w`: Cycle spatial width / crossfeed (`75% Narrow` / `100% Natural` / `125% Wide` / `150% Ultra`, 150 Hz bass-anchored in Ultra tier)
  - `c`: Cycle Center dialogue (`FC`) level (`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`)
  - `s`: Cycle Surround (`SL/SR`) level (`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`)
  - `l`: Cycle Subwoofer (`SW`, 120 Hz LR4 24 dB/oct crossover) level (`Off` / `-6 dB` / `-3 dB` / `0 dB` / `+3 dB`)
  - `k`: Cycle high-frequency tone tilt (`Neutral 0dB` / `Warm -3dB` / `Airy +3dB`)
  - `x`: Print all current HRTF profiles, active FIR taps, and tuning parameters
  - `0`: Reset all HRTF parameters to recommended defaults (`Ultra-HD` + `KEMAR Ultra-HD Std`)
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

## Built-in 5-Profile 224-tap HRIRs & Custom Generation

The firmware ships with five real-time switchable 224-tap / 128-tap HRIR profiles generated from MIT Media Lab's **512-sample anechoic master KEMAR (`full.zip`, 710-direction True Spherical Diffuse-Field EQ for both DB-061 Standard and DB-065 Large Pinnae)**, the **224-tap Brown-Duda spherical-head + torso diffraction model**, and the preserved **128-tap MIT `diffuse.zip`** profiles (formatted in `esp-dsp` time-reversed SIMD order). To regenerate:

```bash
python3 tools/generate_hrir_profiles.py \
  --full-dir /path/to/kemar_full \
  --diffuse-dir /path/to/diffuse/elev0 \
  --out std_local_dac/main/hrir_coeffs.h \
  --out-wifi-128 ext_wifi_lossless/tx_usb_hrtf_wifi/main/hrir_coeffs.h
```

## License

Released under the [MIT License](LICENSE).
