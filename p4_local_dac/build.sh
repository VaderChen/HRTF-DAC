#!/bin/bash
# ESP32-P4 HRTF DAC 編譯與燒錄 (使用 PlatformIO 內附的 ESP-IDF 6.1)
#   ./build.sh            編譯
#   ./build.sh flash      編譯並燒錄 (USB TO UART 埠)
#   ./build.sh monitor    看序列埠訊息，按 h 列出指令，Ctrl+] 離開
#   ./build.sh restore    還原 Waveshare 原廠韌體
set -e
cd "$(dirname "$0")"
# 已載入 ESP-IDF 環境 (. export.sh) 時直接使用，否則改用 PlatformIO 內附的 ESP-IDF
if [ -n "$IDF_PATH" ] && command -v idf.py >/dev/null; then
    IDF="idf.py"
else
    export IDF_PATH="${IDF_PATH:-$HOME/.platformio/packages/framework-espidf}"
    IDF_PYTHON_ENV_PATH="${IDF_PYTHON_ENV_PATH:-$(ls -d "$HOME"/.espressif/python_env/idf6*_env 2>/dev/null | tail -1)}"
    if [ ! -d "$IDF_PATH" ] || [ ! -d "$IDF_PYTHON_ENV_PATH" ]; then
        echo "找不到 ESP-IDF 6.x。請先安裝 ESP-IDF 6.0.1 以上並執行 '. \$IDF_PATH/export.sh'，再重新執行本腳本。" >&2
        exit 1
    fi
    export IDF_PYTHON_ENV_PATH
    export ESP_IDF_VERSION=6.1
    export ESP_ROM_ELF_DIR="$HOME/.platformio/packages/tool-esp-rom-elfs/"
    export IDF_PYTHON_CHECK_CONSTRAINTS=no
    export PATH="$HOME/.platformio/packages/toolchain-riscv32-esp/bin:$IDF_PYTHON_ENV_PATH/bin:$PATH"
    IDF="python $IDF_PATH/tools/idf.py"
fi

PORT="${PORT:-$(ls /dev/cu.* 2>/dev/null | grep -E 'usbmodem|usbserial|wchusb' | head -1)}"
case "${1:-build}" in
    build)   $IDF build ;;
    flash)   $IDF -p "$PORT" -b 460800 flash ;;
    monitor) $IDF -p "$PORT" monitor ;;
    restore) python -m esptool --chip esp32p4 -p "$PORT" -b 460800 write-flash 0 factory_backup/waveshare_factory_16MB.bin ;;
    *)       $IDF -p "$PORT" "$@" ;;
esac
