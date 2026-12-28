#!/bin/bash
# HRTF-DAC 編譯入口：選擇開發板版本後，呼叫該版本自己的編譯工具
#
#   ./build.sh                          互動選單
#   ./build.sh s3 [動作] [變體]          Arduino Nano ESP32 (ESP32-S3)，PlatformIO
#   ./build.sh p4 [動作]                 Waveshare ESP32-P4-WIFI6-Touch-LCD-4.3，ESP-IDF 6
#
#   動作：build (預設)、flash (編譯並燒錄)、monitor (序列埠)
#   S3 變體：ssd1306 (預設)、sh1106、pdm、sh1106_pdm
#   P4 序列埠可用 PORT=/dev/... 指定
set -e
cd "$(dirname "$0")"

usage() { sed -n '4,11s/^# \{0,1\}//p' "$0"; }

target="$1"; action="${2:-build}"; variant="${3:-ssd1306}"

if [ -z "$target" ]; then
    if [ ! -t 0 ]; then usage; exit 1; fi
    echo "選擇要編譯的版本："
    echo "  1) ESP32-S3  Arduino Nano ESP32 + PCM5102A + OLED     5.1，16-bit / 44.1 kHz"
    echo "  2) ESP32-P4  Waveshare 4.3 吋觸控螢幕 + PCM5102A       5.1 / 7.1，24-bit / 44.1、48 kHz"
    read -r -p "輸入 1 或 2：" n
    case "$n" in 1) target=s3 ;; 2) target=p4 ;; *) echo "已取消"; exit 1 ;; esac
    read -r -p "動作：1) 只編譯  2) 編譯並燒錄 [1]：" n
    case "$n" in ''|1) action=build ;; 2) action=flash ;; *) echo "已取消"; exit 1 ;; esac
    if [ "$target" = s3 ]; then
        read -r -p "輸出與螢幕：1) DAC + 0.96 吋 SSD1306  2) DAC + 1.3 吋 SH1106  3) 無 DAC + SSD1306  4) 無 DAC + SH1106 [1]：" n
        case "$n" in ''|1) variant=ssd1306 ;; 2) variant=sh1106 ;; 3) variant=pdm ;; 4) variant=sh1106_pdm ;; *) echo "已取消"; exit 1 ;; esac
    fi
fi

case "$action" in build|flash|monitor) ;; *) echo "不認得的動作：$action" >&2; usage; exit 1 ;; esac

case "$target" in
    s3)
        case "$variant" in
            ssd1306) env=arduino_nano_esp32 ;;
            sh1106|pdm|sh1106_pdm) env="arduino_nano_esp32_$variant" ;;
            *) echo "不認得的 S3 變體：$variant" >&2; usage; exit 1 ;;
        esac
        pio="$(command -v pio || true)"
        [ -n "$pio" ] || pio="$HOME/.platformio/penv/bin/pio"
        [ -x "$pio" ] || { echo "找不到 PlatformIO，安裝方式：https://platformio.org/install/cli" >&2; exit 1; }
        case "$action" in
            build)   exec "$pio" run   -d std_local_dac -e "$env" ;;
            flash)   exec "$pio" run   -d std_local_dac -e "$env" -t upload ;;
            monitor) exec "$pio" device monitor -d std_local_dac -e "$env" ;;
        esac ;;
    p4)      exec ./p4_local_dac/build.sh "$action" ;;
    -h|--help|help) usage ;;
    *)       echo "不認得的版本：$target (請用 s3 或 p4)" >&2; usage; exit 1 ;;
esac
