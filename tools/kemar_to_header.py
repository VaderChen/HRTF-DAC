#!/usr/bin/env python3
"""
MIT KEMAR Compact HRTF WAV -> ESP32-S3 C Header (hrir_coeffs.h) 轉換工具
======================================================================
用途：
  讀取 MIT KEMAR Compact 資料庫 (44.1 kHz, 16-bit 立體聲 WAV，通常位於 elev0/ 資料夾)，
  擷取標準 ITU-R BS.775 5.1 環繞聲道對應方位角：
    - FL : -30°  (H0e330a.wav，或自動由 H0e030a.wav 左右耳鏡像)
    - FR : +30°  (H0e030a.wav)
    - FC :   0°  (H0e000a.wav)
    - SL : -110° (H0e250a.wav，或自動由 H0e110a.wav 左右耳鏡像)
    - SR : +110° (H0e110a.wav)

關鍵音訊工程處理：
  1. 保留真實耳間時間差 (ITD)：同一個方位角的左右耳共用相同的裁切起點 (Common Onset)，
     絕不各自獨立對齊峰值，確保空間定位準確。
  2. 半餘弦尾端淡出 (Half-Cosine Taper)：對第 120~127 tap 平滑淡出，消除截斷高頻振鈴。
  3. 全域增益正規化：以全體 10 組濾波器的最大能量做統一縮放，完整保留耳間音量差 (ILD)。

使用方式：
  python3 tools/kemar_to_header.py --kemar-dir ./compact/elev0 --out ./main/hrir_coeffs.h
"""

from __future__ import annotations

import argparse
import os
import wave
from pathlib import Path
import numpy as np

TAPS = 128
EXPECTED_SR = 44100
PRE_ONSET_SAMPLES = 4     # 起始點前保留 4 個取樣點，避免截掉前導邊緣
FADE_OUT_SAMPLES = 8      # 尾端 8 taps 套用半餘弦淡出
ONSET_THRESHOLD_RATIO = 0.05  # 以單耳最大峰值 5% 作為起始點偵測門檻

# ITU-R BS.775 5.1 聲道方位角對應表 (MIT KEMAR 定義：0°正前, 90°正右, 180°正後, 270°正左)
CHANNEL_SPECS = [
    # (名稱, 目標方位角描述, 優先檔名, 鏡像備用檔名)
    ("fl", "-30 deg (Front Left)",   "H0e330a.wav", "H0e030a.wav"),
    ("fr", "+30 deg (Front Right)",  "H0e030a.wav", None),
    ("fc", "  0 deg (Front Center)", "H0e000a.wav", None),
    ("sl", "-110 deg (Surround L)",  "H0e250a.wav", "H0e110a.wav"),
    ("sr", "+110 deg (Surround R)",  "H0e110a.wav", None),
]


def find_case_insensitive(directory: Path, filename: str) -> Path | None:
    """在資料夾中不分大小寫尋找 WAV 檔案 (KEMAR 常見 .wav 或 .WAV)。"""
    target = filename.lower()
    for entry in directory.iterdir():
        if entry.is_file() and entry.name.lower() == target:
            return entry
    return None


def read_stereo_wav_float(wav_path: Path) -> tuple[int, np.ndarray, np.ndarray]:
    """使用標準庫 wave 讀取 16-bit 立體聲 WAV，回傳 (sr, left_f32, right_f32)。"""
    with wave.open(str(wav_path), "rb") as wf:
        n_channels = wf.getnchannels()
        sampwidth = wf.getsampwidth()
        sr = wf.getframerate()
        n_frames = wf.getnframes()

        if n_channels != 2 or sampwidth != 2:
            raise ValueError(
                f"{wav_path.name} 格式不符：需為 16-bit 立體聲 WAV，"
                f"實際為 {n_channels}ch / {sampwidth * 8}-bit"
            )

        raw = wf.readframes(n_frames)
        data = np.frombuffer(raw, dtype=np.int16).astype(np.float64) / 32768.0
        left = data[0::2]
        right = data[1::2]
        return sr, left, right


def crop_hrir_pair(left: np.ndarray, right: np.ndarray, taps: int) -> tuple[np.ndarray, np.ndarray]:
    """
    以雙耳共同起始點 (Common Onset) 裁切為指定長度 taps，保留完整 ITD，
    並在尾端加上半餘弦淡出窗防止截斷振鈴。
    """
    peak = max(np.max(np.abs(left)), np.max(np.abs(right)), 1e-12)
    thresh = peak * ONSET_THRESHOLD_RATIO

    idx_l = np.argmax(np.abs(left) >= thresh)
    idx_r = np.argmax(np.abs(right) >= thresh)
    common_onset = max(0, int(min(idx_l, idx_r)) - PRE_ONSET_SAMPLES)

    def slice_and_pad(sig: np.ndarray) -> np.ndarray:
        seg = sig[common_onset:common_onset + taps]
        if len(seg) < taps:
            seg = np.pad(seg, (0, taps - len(seg)), mode="constant")
        return seg.copy()

    l_crop = slice_and_pad(left)
    r_crop = slice_and_pad(right)

    # 尾端半餘弦淡出 (Half-Cosine Taper)
    if FADE_OUT_SAMPLES > 0:
        t = np.linspace(0.0, np.pi / 2.0, FADE_OUT_SAMPLES)
        fade = np.cos(t)
        l_crop[-FADE_OUT_SAMPLES:] *= fade
        r_crop[-FADE_OUT_SAMPLES:] *= fade

    return l_crop, r_crop


def format_c_array(name: str, arr: np.ndarray, comment: str) -> str:
    """將 1D numpy 陣列格式化為 16-byte 對齊的 C float 陣列。"""
    lines = [
        f"// {comment}",
        f"static float __attribute__((aligned(16))) {name}[HRTF_FIR_TAPS] = {{"
    ]
    per_line = 8
    for i in range(0, len(arr), per_line):
        chunk = arr[i:i + per_line]
        vals = ", ".join(f"{v: .7f}f" for v in chunk)
        comma = "," if (i + per_line) < len(arr) else ""
        lines.append(f"    {vals}{comma}")
    lines.append("};\n")
    return "\n".join(lines)


def main() -> None:
    parser = argparse.ArgumentParser(description="將 MIT KEMAR WAV 轉換為 ESP32-S3 hrir_coeffs.h")
    parser.add_argument(
        "--kemar-dir",
        type=Path,
        required=True,
        help="MIT KEMAR elev0 WAV 檔案所在目錄 (例如 ./compact/elev0)"
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=Path("main/hrir_coeffs.h"),
        help="輸出 C 標頭檔路徑 (預設: main/hrir_coeffs.h)"
    )
    parser.add_argument(
        "--target-gain",
        type=float,
        default=0.90,
        help="正規化後全體濾波器最大單一峰值係數 (預設: 0.90)"
    )
    args = parser.parse_args()

    if not args.kemar_dir.is_dir():
        raise FileNotFoundError(f"找不到目錄：{args.kemar_dir}")

    hrirs: dict[str, tuple[np.ndarray, np.ndarray, str]] = {}

    for ch_key, desc, primary_file, mirror_file in CHANNEL_SPECS:
        wav_path = find_case_insensitive(args.kemar_dir, primary_file)
        mirrored = False

        if wav_path is None and mirror_file is not None:
            wav_path = find_case_insensitive(args.kemar_dir, mirror_file)
            mirrored = True

        if wav_path is None:
            raise FileNotFoundError(
                f"在 {args.kemar_dir} 中找不到 {primary_file}"
                + (f" 或備用鏡像檔 {mirror_file}" if mirror_file else "")
            )

        sr, left, right = read_stereo_wav_float(wav_path)
        if sr != EXPECTED_SR:
            raise ValueError(f"{wav_path.name} 取樣率為 {sr} Hz，本專案鎖定 {EXPECTED_SR} Hz")

        if mirrored:
            # MIT KEMAR Compact 採對稱設計：負方位角將左右耳對調即可
            left, right = right, left

        l_crop, r_crop = crop_hrir_pair(left, right, TAPS)
        src_note = f"{wav_path.name} ({'L/R mirrored' if mirrored else 'direct'})"
        hrirs[ch_key] = (l_crop, r_crop, f"{desc} <- {src_note}")
        print(f"[OK] {ch_key.upper():2s} | {src_note}")

    # 全域統一正規化：確保所有聲道間的相對 ILD (耳間音量差) 維持原貌
    global_max = max(
        max(np.max(np.abs(l)), np.max(np.abs(r)))
        for (l, r, _) in hrirs.values()
    )
    norm_scale = (args.target_gain / global_max) if global_max > 0 else 1.0
    print(f"\nGlobal peak = {global_max:.6f}, applying uniform scale = {norm_scale:.6f}")

    # 輸出 C 標頭檔
    args.out.parent.mkdir(parents=True, exist_ok=True)
    header_parts = [
        "#pragma once\n",
        "// =============================================================================",
        "// MIT KEMAR HRIR 128-tap 係數表 (44.1 kHz, 由 tools/kemar_to_header.py 自動產生)",
        "// 所有陣列皆 16-byte 對齊，適用於 ESP32-S3 esp-dsp (dsps_fir_f32_aes3)",
        "// =============================================================================\n",
        '#include "app_config.h"\n',
    ]

    for ch_key, _, _, _ in CHANNEL_SPECS:
        l_arr, r_arr, note = hrirs[ch_key]
        header_parts.append(format_c_array(f"hrir_{ch_key}_l", l_arr * norm_scale, f"{note} [Left Ear]"))
        header_parts.append(format_c_array(f"hrir_{ch_key}_r", r_arr * norm_scale, f"{note} [Right Ear]"))

    args.out.write_text("\n".join(header_parts), encoding="utf-8")
    print(f"成功匯出 10 組 {TAPS}-tap HRIR 至：{args.out.resolve()}")


if __name__ == "__main__":
    main()
