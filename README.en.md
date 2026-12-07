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

- **Driverless UAC2 5.1 + CDC Composite:** Plug-and-play on Windows 10/11 and macOS as a **6-channel 5.1 surround device (FL, FR, FC, LFE, SL, SR) at 44.1 kHz / 48 kHz (dynamically switchable) / 16-bit PCM**, alongside a **USB CDC virtual serial console**.
  > **Sample Rate Hardware Note:** ESP32-S3 only provides USB 1.1 Full-Speed (12 Mbps, 1023 bytes/ms max isochronous packet), capping reliable 6-channel 5.1 streaming at **48 kHz / 16-bit**. To exceed **48 kHz (e.g., 96 kHz / 192 kHz 5.1)**, a chip with native **USB 2.0 High-Speed (480 Mbps)** such as **ESP32-P4** is recommended.
- **Dual-Core FreeRTOS Architecture:**
  - **Core 0:** TinyUSB UAC2 reception, CDC interactive CLI, 15 FPS OLED rendering (or Wi-Fi UDP TX), feeding audio frames through a C11 atomic lock-free SPSC ring buffer.
  - **Core 1:** Dedicated real-time DSP running 10 × 128-tap `dsps_fir_f32` (ESP32-S3 `_aes3` SIMD/FPU accelerated) FIR filters, `-3 dB` LFE downmix, soft-clipping saturation protection, and I2S DMA output.
- **128×64 I2C OLED Dashboard:** Displays mode (`HRTF3D` / `BYPASS` / `MUTE`), volume, Core 1 DSP load, and 6-channel real-time horizontal VU meters with peak-hold indicators (gracefully runs headless if no OLED is attached).
- **Bambu Studio 3D-Printable Enclosure:** Ready-to-slice, support-free, 100% watertight [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf) plus parametric [enclosure.scad](std_local_dac/hardware/enclosure/enclosure.scad).
- **Lossless Wi-Fi Audio (`ext_wifi_lossless` — 🚧 WIP / Untested on Hardware):** 1.43–1.54 Mbps uncompressed stereo PCM (44.1 / 48 kHz auto-synced) over unicast UDP (`WIFI_PS_NONE` + WMM Voice QoS), paired with a PI-controlled software ASRC on the receiver. *Note: Build-verified, but not yet tested on dual physical boards.*

## Hardware Wiring (`std_local_dac`)

See [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md) for full details:

| Arduino Nano ESP32 | ESP32-S3 GPIO | Target Module | Pin | Notes |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | Tie PCM5102A **`SCK` to `GND`** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S Stereo |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 400 kHz, addr `0x3C` |

## Build & Flash

Supports **ESP-IDF (v5.x / v6.x)** or **PlatformIO**:

```bash
# Build & flash to Arduino Nano ESP32 via PlatformIO (DFU)
cd std_local_dac
pio run -t upload

# Or using native ESP-IDF
idf.py set-target esp32s3
idf.py build flash
```

### USB CDC Interactive Commands (115200 bps)
- `h`: Show command help
- `b`: Toggle **HRTF 3D** vs. **Standard 5.1 Downmix Bypass** (instant A/B comparison)
- `t`: Run built-in 5.1 channel + PCM5102A sine sweep self-test
- `m`: Print live 6-channel peak levels (dBFS)
- `l`: Cycle LFE gain (`-6 dB` / `-3 dB` / `0 dB`)
- `r`: Reset Overrun / Underrun counters

## Importing MIT KEMAR HRIR Coefficients

Built-in synthetic ITD/ILD placeholder HRIRs are included for immediate testing. To export real MIT KEMAR Compact WAV files (`elev0/`):

```bash
python3 tools/kemar_to_header.py \
  --kemar-dir /path/to/compact/elev0 \
  --out std_local_dac/main/hrir_coeffs.h
```

## License

Released under the [MIT License](LICENSE).
