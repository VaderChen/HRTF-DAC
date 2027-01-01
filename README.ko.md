# HRTF-DAC

[繁體中文](README.md) · [English](README.en.md) · [日本語](README.ja.md) · [한국어](README.ko.md)

**Arduino Nano ESP32 (ESP32-S3)** 를 드라이버 설치가 필요 없는 **5.1채널 USB 오디오 장치(UAC2, 44.1 kHz / 16-bit)** 로 에뮬레이션하고, `esp-dsp` 하드웨어 가속을 통해 **최대 224-tap × 10개 멀티 프로파일 HRTF 컨볼루션 + 4×4 Householder FDN 공간 잔향**을 실시간 연산하여(기본 Ultra-HD 모드에서 Core 1 연산력의 **90% 이상**을 활용하며 기존 128-tap 클래식 모드도 유지) 자연스러운 두외 3D 입체 음향 2채널 스테레오로 믹싱하는 프로젝트입니다. **로컬 PCM5102A DAC + 128×64 I2C OLED 대시보드 버전**과 **듀얼 보드 Wi-Fi 무손실 전송 버전**을 모두 포함합니다.

<p align="center">
  <a href="assets/p4_demo.mp4"><img src="assets/p4_demo.webp" alt="ESP32-P4 버전 화면 녹화: 7.1.4 콘텐츠와 다섯 가지 시각화" width="360"></a>
  <br><sub>ESP32-P4 버전의 실제 기기 화면 녹화: 7.1.4 콘텐츠를 재생하며 레벨 미터, 스펙트럼, 파형, 음장, 스테레오 위상을 차례로 표시합니다(화면은 번체 중국어). <a href="assets/p4_demo.mp4">전체 영상 보기</a>(25초, 소리 없음)</sub>
</p>

<p align="center">
  <img src="assets/macos_51_setup.jpg" alt="macOS 오디오 MIDI 설정에서 ESP32 5.1 HRTF Audio가 5.1 서라운드로 인식된 화면" width="540">
</p>

<p align="center">
  <img src="std_local_dac/hardware/wiring_diagram.svg" alt="std_local_dac Wiring Diagram" width="820">
  <br><sub>ESP32-S3 버전 배선도</sub>
</p>

<p align="center">
  <img src="p4_local_dac/hardware/wiring_diagram.svg" alt="p4_local_dac Wiring Diagram" width="820">
  <br><sub>ESP32-P4 버전 배선도 (번체 중국어 표기)</sub>
</p>

<p align="center">
  <img src="p4_local_dac/hardware/dac_solder_jumpers.jpg" alt="GY-PCM5102A solder jumpers" width="820">
  <br><sub>GY-PCM5102A 뒷면 납땜 점퍼 (ESP32-P4 버전 배선): 색칠된 부분의 두 패드를 납땜으로 연결합니다. 1, 2, 4는 가운데와 GND(구멍 6개에 가까운 쪽), 3은 가운데와 3.3V(먼 쪽)입니다. 세 패드를 모두 연결하지 마세요. 기판의 H/L 인쇄가 반대일 수 있으니 먼저 테스터로 GND를 확인하세요</sub>
</p>

## 버전 선택

이 저장소에는 서로 독립된 두 가지 펌웨어가 있습니다. 가지고 있는 보드에 맞는 버전을 빌드하세요:

| | ESP32-S3 버전 (`std_local_dac`) | ESP32-P4 버전 (`p4_local_dac`) |
| :--- | :--- | :--- |
| 보드 | Arduino Nano ESP32 | Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3 |
| USB 입력 | 5.1, 16-bit / 44.1 kHz | 5.1 / 7.1 / 7.1.4(실험적) 전환, 24-bit / 44.1, 48 kHz. 스테레오(HRTF 없음)는 24, 32-bit / 44.1~384 kHz |
| DAC 출력 | 입력과 동일 | 입력과 동일하거나 44.1~384 kHz로 고정 |
| AirPlay | 없음 | 스테레오 (온보드 Wi-Fi, 실제 하드웨어에서는 미확인. Apple 호환 파일 1개는 직접 준비해야 함, P4 README 참조) |
| HRTF 필터 | 최대 224 taps, 5개 모델 | 1536 taps(초기 반사 포함), 6개 프로파일 |
| 화면 | 128×64 OLED (선택) | 4.3인치 터치스크린 (보드 내장) |
| DAC | PCM5102A 또는 DAC 없이 PDM 직접 출력 | PCM5102A |
| 빌드 도구 | PlatformIO 또는 ESP-IDF | ESP-IDF 6.1 이상 |

```bash
./build.sh                    # 대화형 메뉴에서 버전과 동작 선택
./build.sh s3 flash           # ESP32-S3 버전 빌드 및 플래싱 (sh1106, pdm, sh1106_pdm 추가 가능)
./build.sh p4 flash           # ESP32-P4 버전 빌드 및 플래싱
```

`build.sh`는 macOS와 Linux에서 동작합니다. 아래 내용은 주로 ESP32-S3 버전에 대한 설명입니다. ESP32-P4 버전은 [p4_local_dac/README.md](p4_local_dac/README.md)(번체 중국어)와 [배선도](p4_local_dac/hardware/wiring_diagram.svg)를 참고하세요.

## ESP32-P4 버전 조작 화면

<p align="center">
  <img src="p4_local_dac/hardware/features.ko.png" alt="모드 선택, 프로파일 선택, 소리 조정, 색상 테마 선택" width="900">
  <br><sub>왼쪽부터: 모드 선택, 프로파일 선택, 소리 조정, 색상 테마 선택</sub>
</p>

- **버튼과 말풍선 메뉴:** 버튼을 누르면 메뉴가 열리고, 좌우로 밀면 다음 항목으로 바로 바뀝니다.
- **채널 수와 표시등:** 오른쪽 위에 현재 실제로 소리가 나는 채널 수를 표시합니다. 초록색은 재생 가능, 빨간색이면 그 이유를 표시합니다.
- **재생 제어:** 이전 곡, 재생/일시정지, 다음 곡. USB에서는 컴퓨터의 미디어 키로 동작하며, 아이콘은 재생 상태에 따라 바뀝니다.
- **소리 조정:** 방, 울림, 머리 둘레, 전면 높이, 스테레오 폭, 채널별 음량, 저음과 고음. 변경 사항은 바로 소리에 반영되며, 방마다 조정한 값을 따로 기억합니다.
- **화면 모양:** 다섯 가지 시각화, 여섯 가지 색상 테마, 8개 언어, 네 방향 화면 회전, 밝기 조절.

<p align="center">
  <img src="p4_local_dac/hardware/landscape.ko.png" alt="가로 화면: 메인과 조정" width="900">
  <br><sub>가로 방향의 메인 화면과 조정 화면</sub>
</p>

조작 화면 이미지는 펌웨어와 같은 화면 프로그램으로 컴퓨터에서 생성했습니다. 자세한 내용은 [p4_local_dac/README.md](p4_local_dac/README.md)(번체 중국어)를 참고하세요.

## 프로젝트 구조

```text
.
├── build.sh                            # 빌드 진입점: ESP32-S3 또는 ESP32-P4 버전 선택
├── std_local_dac/                      # [ESP32-S3 버전] [1단계] 로컬 DAC 검증 버전 (단일 보드 + OLED + 케이스)
│   ├── main/                           # UAC2 5.1 + CDC 복합 장치, HRTF DSP, I2S DAC, OLED VU 미터
│   ├── test_host/                      # 호스트 C 단위 테스트 (링 버퍼, ITD/ILD, 클리핑 보호)
│   └── hardware/
│       ├── wiring_diagram.svg / .md    # 벡터 배선도 및 연결 가이드
│       └── enclosure/                  # Bambu Studio 전용 .3mf 케이스 + OpenSCAD 원본
├── p4_local_dac/                       # [ESP32-P4 버전] 5.1 / 7.1, 1536-tap BRIR, 4.3인치 터치스크린
├── ext_wifi_lossless/                  # [2단계] Wi-Fi 무손실 무선 전송 버전 (🚧 개발 중 / 실기 미테스트)
│   ├── tx_usb_hrtf_wifi/               # 송신기(TX): ESP32-S3 UAC2 5.1 -> HRTF -> 유니캐스트 UDP
│   └── rx_wifi_dac/                    # 수신기(RX): ESP32/S3 -> Jitter Buffer + ASRC -> PCM5102A
└── tools/
    ├── generate_brir_p4.py             # ESP32-P4 버전 BRIR 데이터 생성기
    ├── add_ku100_profile.py            # KU100 (SADIE II)을 ESP32-P4 BRIR 데이터에 추가
    ├── generate_halfband_p4.py         # ESP32-P4 버전 샘플레이트 변환 필터 생성기
    ├── generate_hrir_profiles.py       # MIT 512-tap 마스터 전구면 DF-EQ / 구체 회절 -> 5종 224-tap HRIR 생성기
    └── kemar_to_header.py              # 구버전 단일 모델 KEMAR WAV 변환 스크립트
```

## 주요 기능

- **무드라이버 UAC2 5.1 + CDC 복합 장치:** Windows 10/11 및 macOS에 연결하면 **6채널 5.1 서라운드(FL, FR, FC, LFE, SL, SR / 44.1 kHz / 16-bit PCM)** 사운드 카드로 즉시 인식되며 **USB CDC 디버그 시리얼 포트**도 함께 제공합니다.
  > **샘플레이트 하드웨어 제한 안내:** ESP32-S3는 USB 1.1 Full-Speed(12 Mbps, Isochronous 최대 1023 bytes/ms)만 지원하므로 6채널 5.1의 실용 상한은 **48 kHz / 16-bit**입니다. **48 kHz 이상(예: 96 kHz / 192 kHz 5.1)** 으로 확장하려면 네이티브 **USB 2.0 High-Speed(480 Mbps)** 를 지원하는 **ESP32-P4** 등의 칩 사용을 권장합니다.
  > **현재 상태:** `usb_device_uac` 컴포넌트가 호스트에 44.1 kHz 단일 샘플레이트만 보고하므로 48 kHz 전환 코드는 아직 동작하지 않습니다. PI 제어 기반 **6점 5차 Lagrange(Ultra 모드, >96 dB SNR) / 4점 cubic Hermite(Classic 유지 모드)** 스테레오 리샘플링 양방향 클록 드리프트 보정(±5000 ppm)이 내장되어 I2S/PDM 출력과 USB 호스트 간의 클록 편차를 자동으로 흡수합니다.
- **FreeRTOS 듀얼 코어 분산 처리(Core 1 >90% Ultra-HD 연산 + 클래식 모드 유지):**
  - **Core 0:** TinyUSB UAC2 수신, CDC 대화형 명령, OLED 15 FPS 갱신(또는 Wi-Fi UDP 송신)을 담당하며 C11 Atomic 락프리 링 버퍼로 오디오 프레임을 전달합니다.
  - **Core 1:** 최대 **224-tap(5.08 ms)** × 10개 `dsps_fir_f32`(ESP32-S3 `_aes3` SIMD 가속) 5종 프로파일 HRTF 컨볼루션(MIT 512-sample 마스터 710방향 전구면 확산 음장 등화 기반 **DB-061 표준 귓바퀴 `K-HD`** 및 **DB-065 대형 귓바퀴 `KLRG`**, **224-tap Brown-Duda 구체 회절+몸통 반사 `SPHR`**, 기존 128-tap **`KDF+`** 및 **`KRAW`** 유지), **8탭 비대칭 초기 반사 + 4×4 Householder 유니터리 FDN 확산 룸 잔향**(두내 정위 해소), **120 Hz 4차 Linkwitz-Riley(24 dB/oct) 서브우퍼 LPF**, **150 Hz 저역 위상 고정형 음장 폭 제어**, 고역 톤 틸트, 소프트 클리핑 보호, 6점 Lagrange 리샘플링을 전담합니다. 폐루프 연산 거버너가 기본 Core 1 부하를 **91.2%–95.2%** 구간에 자동 고정(과부하 방지 가드로 끊김 제로)하며, `n` 명령어로 기존 ~62% 부하의 128-tap Classic 파이프라인으로도 즉시 전환할 수 있습니다.
- **128×64 I2C OLED 실시간 대시보드:** 현재 HRTF 모델(`K-HD` / `KLRG` / `SPHR` / `KDF+` / `KRAW` / `BYPS` / `MUTE`), 샘플레이트, 볼륨, Core 1 CPU 부하 및 피크 홀드 기능이 포함된 6채널 수평 VU 미터를 표시합니다(OLED 미연결 시에도 자동으로 정상 동작).
- **Bambu Studio 3D 프린팅 케이스:** 서포트 없이 바로 출력 가능한 100% 수밀 [std_local_dac_enclosure_bambu.3mf](std_local_dac/hardware/enclosure/std_local_dac_enclosure_bambu.3mf) 파일과 OpenSCAD 원본을 제공합니다.
- **Wi-Fi 무손실 전송(`ext_wifi_lossless` — 🚧 개발 중 / 실기 미테스트):** 1.43–1.54 Mbps 무압축 스테레오 PCM(44.1 / 48 kHz 자동 동기화)을 유니캐스트 UDP로 저지연 전송하며, 수신단의 PI 제어 소프트웨어 ASRC로 클럭 드리프트를 보정합니다. *참고: 빌드 검증은 완료되었으나 듀얼 보드 실기 테스트는 아직 진행되지 않았습니다.*

## 5종 HRTF 프로파일 및 3단계 DSP 연산 티어 (실기 측정 데이터)

재생 중에도 팝 노이즈 없이 **5종 HRIR 프로파일(`v` 키)** 과 **3단계 DSP 연산 티어(`n` 키)** 를 실시간 전환할 수 있으며, ESP32-S3 Core 1 연산력의 **90% 이상**을 끌어내면서도 기존 128-tap 클래식 파이프라인을 그대로 유지합니다:

### 1. 내장 5종 HRTF 알고리즘 프로파일 (`v` 키 전환)

| OLED 태그 | 프로파일 이름 | 음향 소스 및 특징 | 최대 탭 수 |
| :---: | :--- | :--- | :---: |
| **`K-HD`** | **KEMAR Ultra-HD Std** *(기본값)* | MIT 512-sample 무향실 마스터(`full.zip` 전 14개 고도각·710방향) 입체각 가중 전구면 확산 음장 등화, **DB-061 표준 귓바퀴** + 어깨/몸통 회절 반사 + 저역 회절 보정 | 224 taps (5.08 ms) |
| **`KLRG`** | **KEMAR Ultra-HD Large** | 동일 710방향 전구면 DF-EQ 기반 **DB-065 대형 인체공학 귓바퀴** (~7.2 kHz 귓바퀴 노치로 전후방 및 두외 깊이감 강화) | 224 taps (5.08 ms) |
| **`SPHR`** | **Spherical Hi-Fi Ultra** | Brown & Duda 강체 구 회절 + Woodworth 분수 지연 ITD + 귓바퀴 노치 + 어깨/흉부 이중 미세 반사 (측정 리플 제로, 음악 감상에 최적) | 224 taps (5.08 ms) |
| **`KDF+`** | **KEMAR-DF+ Classic** *(유지)* | 기존 MIT `diffuse.zip` 128-tap 확산 음장 등화 + `<190 Hz` 저역 보정 | 128 taps (2.90 ms) |
| **`KRAW`** | **KEMAR-DF Raw Classic** *(유지)* | 기존 MIT `diffuse.zip` 128-tap 무보정 무향실 레퍼런스 | 128 taps (2.90 ms) |

### 2. 3단계 DSP 모드 및 Arduino Nano ESP32 (240 MHz) 실기 측정치 (`n` 키 전환)

> 측정 조건: 44.1 kHz 5.1채널 연속 스트리밍(64프레임 실시간 예산 상한 **`1451.2 µs`**, 모든 실시간 전환 중 **`OVR:0 / UDR:0`**).

| DSP 모드 (`n`) | 활성 FIR 탭 수 | 공간 잔향 및 서브우퍼 크로스오버 파이프라인 | 드리프트 리샘플러 | 실측 블록 시간 | Core 1 실측 부하 |
| :--- | :---: | :--- | :--- | :---: | :---: |
| **`Ultra-HD`** *(기본값)* | 폐루프 자동 고정 **204–208 taps** | 8탭 측벽 초기 반사 + **4×4 Householder 유니터리 FDN 확산 잔향** + 120 Hz **LR4 (24 dB/oct)** + 150 Hz 저역 위상 고정 폭 | **6점 5차 Lagrange** (>96 dB SNR) | **1329–1353 µs** | **91.6% – 93.2%** |
| **`Extreme`** | 목표 224t (과부하 가드 **212 taps**) | 전체 Ultra-HD 공간 음향 파이프라인 (실시간 과부하 보호 가드 포함) | **6점 5차 Lagrange** (>96 dB SNR) | **~1363 µs** | **~93.9%** |
| **`Classic`** *(기존 유지)* | 고정 **128 taps** | 기존 경량 4탭 초기 반사 + 120 Hz 2차 Butterworth (12 dB/oct) + 전대역 M/S 폭 | **4점 Cubic Hermite** | **~950 µs** | **~65.5%** |

## 하드웨어 배선 (ESP32-S3 버전, `std_local_dac`)

자세한 내용은 [wiring_diagram.md](std_local_dac/hardware/wiring_diagram.md)를 참고하세요:

| Arduino Nano ESP32 | ESP32-S3 GPIO | 연결 모듈 | 핀 | 비고 |
| :--- | :--- | :--- | :--- | :--- |
| `3.3V` / `GND` | Power | PCM5102A + OLED | `VCC` / `GND` | PCM5102A의 **`SCK`는 반드시 `GND`에 연결** |
| `D2` / `D3` / `D4` | `GPIO 5` / `6` / `7` | PCM5102A DAC | `BCK` / `LCK` / `DIN` | 44.1 kHz / 16-bit I2S 스테레오 |
| `A4` / `A5` | `GPIO 11` / `12` | 128×64 OLED | `SDA` / `SCL` | I2C 100 kHz, 주소 `0x3C` |

**PCM5102A 없이 (Nano에서 직접 출력)**: `*_pdm` 환경으로 빌드하면 `D2`(왼쪽) / `D3`(오른쪽)에서 PDM 신호를 직접 출력합니다. 각각 RC 로우패스 필터(직렬 1 kΩ + GND로 10 nF)를 거친 뒤 1 µF DC 차단 커패시터를 통해 액티브 스피커나 앰프의 라인 입력에 연결하세요. ESP32-S3에는 내장 DAC가 없어 음질과 음량 모두 PCM5102A보다 낮으며, 헤드폰 직접 구동은 권장하지 않습니다.

## 빌드 및 플래싱 (ESP32-S3 버전)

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
- **HRTF 알고리즘, 연산 티어 및 공간 음향 실시간 튜닝:**
  - `v`: 5종 HRTF 알고리즘 모델 전환 (`1: KEMAR Ultra-HD Std 표준 귓바퀴` → `2: KEMAR Ultra-HD Large 대형 귓바퀴` → `3: Spherical Hi-Fi Ultra` → `4: KEMAR-DF+ Classic 유지` → `5: KEMAR-DF Raw Classic 유지`)
  - `n`: DSP 파이프라인 모드 전환 (`Ultra-HD 자동 고정 192~224t + 4×4 FDN + LR4 + 6점 Lagrange` → `Extreme 224t` → `Classic 기존 유지 128t + 4-tap ER + 4점 Hermite`)
  - `b`: **HRTF 3D** / **표준 5.1 다운믹스 Bypass** 실시간 전환 (A/B 비교)
  - `e`: 공간 외재화 및 4×4 Householder FDN 잔향 전환 (`Off` / `Studio RT60~0.24s` / `Cinema RT60~0.48s` / `Hall RT60~0.85s`)
  - `w`: 공간 폭 / 크로스피드 전환 (`75% Narrow` / `100% Natural` / `125% Wide` / `150% Ultra`, Ultra 모드 시 150 Hz 저역 위상 고정)
  - `c`: 센터 대사(`FC`) 게인 전환 (`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`)
  - `s`: 리어 서라운드(`SL/SR`) 게인 전환 (`-3 dB` / `0 dB` / `+3 dB` / `+6 dB`)
  - `l`: 서브우퍼(`SW`, 120 Hz LR4 24 dB/oct LPF 내장) 게인 전환 (`Off` / `-6 dB` / `-3 dB` / `0 dB` / `+3 dB`)
  - `k`: 고역 톤 틸트 전환 (`Neutral 0dB` / `Warm -3dB` / `Airy +3dB`)
  - `x`: 현재 모든 HRTF 파라미터 및 활성 FIR 탭 수 출력
  - `0`: 모든 HRTF 파라미터를 권장 기본값(`Ultra-HD` + `KEMAR Ultra-HD Std`)으로 초기화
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

## 내장 5종 프로파일 224-tap HRIR 및 재생성 도구

MIT Media Lab **512-sample 무향실 마스터 KEMAR(`full.zip`, 710방향 전구면 확산 음장 등화, DB-061 표준 및 DB-065 대형 귓바퀴)**, **224-tap Brown-Duda 물리 구체 두부+몸통 회절 모델**, 그리고 기존 **MIT `diffuse.zip` 128-tap**으로 생성한 5종의 HRIR이 기본 내장되어 있습니다(`esp-dsp` 시간 반전 SIMD 포맷). 다시 생성하려면:

```bash
python3 tools/generate_hrir_profiles.py \
  --full-dir /path/to/kemar_full \
  --diffuse-dir /path/to/diffuse/elev0 \
  --out std_local_dac/main/hrir_coeffs.h \
  --out-wifi-128 ext_wifi_lossless/tx_usb_hrtf_wifi/main/hrir_coeffs.h
```

## 라이선스

본 프로젝트는 [MIT License](LICENSE)로 배포됩니다.
