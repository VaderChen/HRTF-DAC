# HRTF-DAC

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

**Arduino Nano ESP32 (ESP32-S3)** 를 드라이버 설치가 필요 없는 **5.1채널 USB 오디오 장치(UAC2, 44.1 kHz / 16-bit)** 로 에뮬레이션하고, `esp-dsp` 하드웨어 가속을 통해 **10개의 128-tap HRTF 컨볼루션**을 실시간으로 연산하여 3D 입체 음향 2채널 스테레오로 믹싱하는 프로젝트입니다. **로컬 PCM5102A DAC + 128×64 I2C OLED 대시보드 버전**과 **듀얼 보드 Wi-Fi 무손실 전송 버전**을 모두 포함합니다.

<p align="center">
  <img src="assets/macos_51_setup.jpg" alt="macOS 오디오 MIDI 설정에서 ESP32 5.1 HRTF Audio가 5.1 서라운드로 인식된 화면" width="540">
</p>

<p align="center">
  <img src="std_local_dac/hardware/wiring_diagram.svg" alt="std_local_dac Wiring Diagram" width="820">
</p>

## 프로젝트 구조

```text
.
├── std_local_dac/                      # [1단계] 로컬 DAC 검증 버전 (단일 보드 + OLED + 케이스)
│   ├── main/                           # UAC2 5.1 + CDC 복합 장치, HRTF DSP, I2S DAC, OLED VU 미터
│   ├── test_host/                      # 호스트 C 단위 테스트 (링 버퍼, ITD/ILD, 클리핑 보호)
│   └── hardware/
│       ├── wiring_diagram.svg / .md    # 벡터 배선도 및 연결 가이드
│       └── enclosure/                  # Bambu Studio 전용 .3mf 케이스 + OpenSCAD 원본
├── ext_wifi_lossless/                  # [2단계] Wi-Fi 무손실 무선 전송 버전 (🚧 개발 중 / 실기 미테스트)
│   ├── tx_usb_hrtf_wifi/               # 송신기(TX): ESP32-S3 UAC2 5.1 -> HRTF -> 유니캐스트 UDP
│   └── rx_wifi_dac/                    # 수신기(RX): ESP32/S3 -> Jitter Buffer + ASRC -> PCM5102A
└── tools/
    └── kemar_to_header.py              # MIT KEMAR WAV -> 128-tap hrir_coeffs.h 변환 스크립트
```

## 주요 기능

- **무드라이버 UAC2 5.1 + CDC 복합 장치:** Windows 10/11 및 macOS에 연결하면 **6채널 5.1 서라운드(FL, FR, FC, LFE, SL, SR / 44.1 kHz / 16-bit PCM)** 사운드 카드로 즉시 인식되며 **USB CDC 디버그 시리얼 포트**도 함께 제공합니다.
  > **샘플레이트 하드웨어 제한 안내:** ESP32-S3는 USB 1.1 Full-Speed(12 Mbps, Isochronous 최대 1023 bytes/ms)만 지원하므로 6채널 5.1의 실용 상한은 **48 kHz / 16-bit**입니다. **48 kHz 이상(예: 96 kHz / 192 kHz 5.1)** 으로 확장하려면 네이티브 **USB 2.0 High-Speed(480 Mbps)** 를 지원하는 **ESP32-P4** 등의 칩 사용을 권장합니다.
  > **현재 상태:** `usb_device_uac` 컴포넌트가 호스트에 44.1 kHz 단일 샘플레이트만 보고하므로 48 kHz 전환 코드는 아직 동작하지 않습니다. PI 제어 기반 4점 cubic Hermite 스테레오 리샘플링 양방향 클록 드리프트 보정(±5000 ppm)이 내장되어 I2S/PDM 출력과 USB 호스트 간의 클록 편차를 자동으로 흡수합니다.
- **FreeRTOS 듀얼 코어 분산 처리:**
  - **Core 0:** TinyUSB UAC2 수신, CDC 대화형 명령, OLED 15 FPS 갱신(또는 Wi-Fi UDP 송신)을 담당하며 C11 Atomic 락프리 링 버퍼로 오디오 프레임을 전달합니다.
  - **Core 1:** 10 × 128-tap `dsps_fir_f32`(ESP32-S3 `_aes3` 가속) 멀티 프로파일 HRTF 컨볼루션(**MIT KEMAR 확산 음장 등화 + 저역 보정 `KDF+`**, **Brown-Duda 구체 두부 회절 모델 `SPHR`**, **원본 KEMAR-DF `KRAW`**), **양귀 비상관 초기 반사 공간 외재화**(두내 정위 해소), **120 Hz 2차 Butterworth 서브우퍼 LPF**, 음장 폭·고역 톤 틸트 조정, 소프트 클리핑 보호, 클록 드리프트 보정 및 I2S DMA 출력을 전담합니다.
- **128×64 I2C OLED 실시간 대시보드:** 현재 HRTF 모델(`KDF+` / `SPHR` / `KRAW` / `BYPS` / `MUTE`), 샘플레이트, 볼륨, Core 1 CPU 부하 및 피크 홀드 기능이 포함된 6채널 수평 VU 미터를 표시합니다(OLED 미연결 시에도 자동으로 정상 동작).
- **Bambu Studio 3D 프린팅 케이스:** 서포트 없이 바로 출력 가능한 100% 수밀 [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf) 파일과 OpenSCAD 원본을 제공합니다.
- **Wi-Fi 무손실 전송(`ext_wifi_lossless` — 🚧 개발 중 / 실기 미테스트):** 1.43–1.54 Mbps 무압축 스테레오 PCM(44.1 / 48 kHz 자동 동기화)을 유니캐스트 UDP로 저지연 전송하며, 수신단의 PI 제어 소프트웨어 ASRC로 클럭 드리프트를 보정합니다. *참고: 빌드 검증은 완료되었으나 듀얼 보드 실기 테스트는 아직 진행되지 않았습니다.*

## 하드웨어 배선 (`std_local_dac`)

자세한 내용은 [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md)를 참고하세요:

| Arduino Nano ESP32 | ESP32-S3 GPIO | 연결 모듈 | 핀 | 비고 |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | PCM5102A의 **`SCK`는 반드시 `GND`에 연결** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S 스테레오 |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 100 kHz, 주소 `0x3C` |

**PCM5102A 없이 (Nano에서 직접 출력)**: `*_pdm` 환경으로 빌드하면 `D2`(왼쪽) / `D3`(오른쪽)에서 PDM 신호를 직접 출력합니다. 각각 RC 로우패스 필터(직렬 1 kΩ + GND로 10 nF)를 거친 뒤 1 µF DC 차단 커패시터를 통해 액티브 스피커나 앰프의 라인 입력에 연결하세요. ESP32-S3에는 내장 DAC가 없어 음질과 음량 모두 PCM5102A보다 낮으며, 헤드폰 직접 구동은 권장하지 않습니다.

## 빌드 및 플래싱

**ESP-IDF (v5.x / v6.x)** 또는 **PlatformIO**를 지원합니다:

```bash
# PlatformIO로 빌드 및 Arduino Nano ESP32 플래싱 (DFU)
cd std_local_dac
pio run -t upload                                    # PCM5102A + 0.96" SSD1306 OLED (기본값)
pio run -e arduino_nano_esp32_sh1106 -t upload       # PCM5102A + 1.3" SH1106 OLED
pio run -e arduino_nano_esp32_pdm -t upload          # DAC 없음, D2/D3 직접 PDM 출력 + SSD1306
pio run -e arduino_nano_esp32_sh1106_pdm -t upload   # DAC 없음, D2/D3 직접 PDM 출력 + SH1106

# 네이티브 ESP-IDF 사용 시 (SH1106은 -DOLED_DRIVER=SH1106, DAC 없이 사용 시 -DAUDIO_OUTPUT=PDM 추가)
idf.py set-target esp32s3
idf.py build flash
```

**버튼 없이 업로드**: `pio run -t upload`는 먼저 CDC 시리얼 포트를 1200 bps로 열었다 닫아 펌웨어를 Arduino DFU로 재부팅시킨 뒤 업로드합니다(`std_local_dac/scripts/dfu_auto.py`). 펌웨어가 멈추거나 포트가 보이지 않으면 **RST를 한 번 누른 뒤 보드의 파란 LED가 켜져 있는 동안(약 0.9초) 한 번 더** 눌러 DFU로 진입합니다. 최후의 수단으로 `B1`을 `GND`에 단락하고 RST를 눌러 ESP32-S3 ROM 다운로드 모드에서 esptool로 app 파티션 `0x10000`에 기록합니다.

### USB CDC 실시간 튜닝 및 디버그 명령어 (115200 bps)
- **HRTF 알고리즘 및 공간 음향 실시간 튜닝:**
  - `v`: HRTF 알고리즘 모델 전환 (`0: KEMAR-DF+ 확산 음장+저역 보정` → `1: Spherical Hi-Fi 구체 회절` → `2: KEMAR-DF Raw`)
  - `b`: **HRTF 3D** / **표준 5.1 다운믹스 Bypass** 실시간 전환 (A/B 비교)
  - `e`: 공간 외재화 / 초기 룸 반사 전환 (`Off` / `Studio -16dB` / `Cinema -12dB` / `Hall -8.5dB`, 두내 정위 완화)
  - `w`: 공간 폭 / 크로스피드 전환 (`75% Narrow` / `100% Natural` / `125% Wide` / `150% Ultra`)
  - `c`: 센터 대사(`FC`) 게인 전환 (`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`)
  - `s`: 리어 서라운드(`SL/SR`) 게인 전환 (`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`)
  - `l`: 서브우퍼(`SW`, 120 Hz LPF 내장) 게인 전환 (`Off` / `-6 dB` / `-3 dB` / `0 dB` / `+3 dB`)
  - `k`: 고역 톤 틸트 전환 (`Neutral 0dB` / `Warm -3dB` / `Airy +3dB`)
  - `x`: 현재 모든 HRTF 및 튜닝 파라미터 상태 출력
  - `0`: 모든 HRTF 파라미터를 권장 기본값으로 초기화
- **하드웨어 및 시스템 진단:**
  - `h`: 명령어 도움말 표시
  - `t`: 내장 5.1채널 자체 테스트음 재생
  - `m`: 6채널 실시간 피크 레벨(dBFS) 출력
  - `i`: OLED 상태 + I2C 스캔 (점등되지 않으면 A4/A5 배선 자동 진단)
  - `o`: OLED 블라인드 쓰기 테스트 (ACK를 무시하고 모듈이 표시 가능한지 확인)
  - `u`: USB 오디오 수신 상태, 실측 입출력 fps, 클록 드리프트 보정(`corr ppm` / `lvl_f`) 출력
  - `p`: (PDM 빌드 전용) PDM 디더 A(켜짐) / B(꺼짐) 전환, 귀로 노이즈 비교
  - `r`: Overrun / Underrun 카운터 초기화
  - `d`: Arduino DFU 업로드 모드로 재부팅(1200 bps 터치 / 파란 LED가 켜졌을 때 RST 한 번 더 누르기와 동일)

### 5.1 채널 테스트 음원
Fraunhofer IIS의 [AAC Multichannel Test Files](https://www2.iis.fraunhofer.de/AAC/multichannel.html)(예: `ChID-BLITS-EBU-Narration.mp4`, HE-AAC 5.1 / 44.1 kHz, 각 채널이 자신의 위치를 읽어 줍니다)을 권장합니다. 다운로드한 파일은 `audio/`에 두세요(`.gitignore`에 등록되어 저장소에 포함되지 않습니다). 시스템 출력을 **ESP32 5.1 HRTF Audio**로 전환한 뒤 재생합니다:

```bash
afplay audio/ChID-BLITS-EBU-Narration.mp4
```

OLED의 `FL FR FC SW SL SR` VU 미터가 읽는 순서대로 움직입니다.

## 내장 멀티 프로파일 HRIR 및 재생성 도구

MIT Media Lab 공식 **확산 음장 등화 KEMAR(`diffuse.zip`)** 데이터셋과 **Brown-Duda 물리 구체 두부 회절 모델**로 생성한 3종의 128-tap HRIR이 기본 내장되어 있습니다(`tools/generate_hrir_profiles.py`로 생성). 사용자 정의 KEMAR `elev0/` 디렉터리에서 다시 생성하려면:

```bash
python3 tools/generate_hrir_profiles.py \
  --kemar-dir /path/to/diffuse/elev0 \
  --out std_local_dac/main/hrir_coeffs.h
```

## 라이선스

본 프로젝트는 [MIT License](LICENSE)로 배포됩니다.
