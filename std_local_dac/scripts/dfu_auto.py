# PlatformIO 燒錄前置腳本：免按鈕自動進入 Arduino DFU
#
# PlatformIO 的 arduino_nano_esp32 (upload_protocol = dfu) 只會直接執行 dfu-util，
# 不會像 Arduino IDE 一樣先通知執行中的韌體切到 DFU。本腳本在燒錄前：
#   1. 板子已在 DFU 模式 (2341:0070) → 直接燒錄
#   2. 找到本韌體的 CDC 序列埠 (303A:4051) → 以 1200 bps 開關一次 (Arduino 慣例)，
#      韌體寫入 DFU token 後重開機進入 Arduino DFU recovery，等 DFU 裝置出現再燒錄
#   3. 都找不到 → 提示手動方式 (按 RST 後趁藍燈亮再按一次，或 B1 短接 GND 再按 RST)
# 詳見 main.c「進入 Arduino DFU 燒錄模式」。

import subprocess
import time

Import("env")  # noqa: F821  (PlatformIO / SCons 內建)

CDC_VID, CDC_PID = 0x303A, 0x4051
DFU_ID = "2341:0070"
DFU_WAIT_S = 20


def _dfu_present(dfu_util):
    try:
        out = subprocess.run([dfu_util, "-l"], capture_output=True, text=True, timeout=10).stdout
    except Exception:
        return False
    return ("[%s]" % DFU_ID) in out.lower()


def _find_cdc_port():
    try:
        from serial.tools import list_ports
    except ImportError:
        return None
    for p in list_ports.comports():
        if p.vid == CDC_VID and p.pid == CDC_PID:
            return p.device
    return None


def _before_upload(target, source, env):
    dfu_util = env.subst("$UPLOADER")
    if _dfu_present(dfu_util):
        print("dfu_auto: Arduino DFU device already present")
        return

    port = _find_cdc_port()
    if port is None:
        print("dfu_auto: no DFU device and no %04X:%04X CDC port found." % (CDC_VID, CDC_PID))
        print("dfu_auto: press RST, then press it again while the blue LED is lit (or short B1 to GND and press RST), then retry.")
        return

    print("dfu_auto: 1200 bps touch on %s -> reboot into Arduino DFU" % port)
    env.TouchSerialPort(port, 1200)

    deadline = time.time() + DFU_WAIT_S
    while time.time() < deadline:
        if _dfu_present(dfu_util):
            print("dfu_auto: Arduino DFU device ready")
            return
        time.sleep(0.5)
    print("dfu_auto: DFU device did not appear within %d s (firmware without PSRAM token support?)" % DFU_WAIT_S)


if env.subst("$UPLOAD_PROTOCOL") == "dfu":  # noqa: F821
    env.AddPreAction("upload", _before_upload)  # noqa: F821
