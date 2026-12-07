#!/usr/bin/env python3
"""
多模型 128-tap HRIR 係數產生器 (MIT KEMAR Diffuse-Field + 低頻補償 + 物理球面繞射頭模型)
========================================================================================
產生三組可於執行期即時切換的 5.1 環繞 (FL, FR, FC, SL, SR) 128-tap HRIR 係數表：

  Profile 0 — KEMAR_DF_PLUS (預設推薦：MIT KEMAR 擴散場均衡 + 低頻球面繞射補償)
    - 來源：MIT Media Lab (Bill Gardner & Keith Martin, 1994) 官方 diffuse.zip (已去除假人耳道共振)。
    - 改良：修正 1994 年測量用 Optimus Pro 7 小喇叭在 250 Hz 以下的 -8.4 dB 低頻滾降，
      以最小相位低頻擱架補償還原真實人頭在低頻 (<250 Hz) 的 0 dB 繞射全通特性，使人聲與低頻渾厚自然，
      同時 100% 保留中高頻耳廓 (Pinna) 前後空間定位凹口與真實耳間時間差 (ITD)。

  Profile 1 — SPHERICAL_HIFI (Brown & Duda 物理球面繞射頭模型 + 耳廓前後頻譜線索)
    - 以半徑 a = 8.75 cm 剛性球體繞射傳遞函數 (Brown & Duda, IEEE TSA 1998) 搭配 Woodworth 分數延遲 ITD、
      肩部微反射與前後方耳廓凹口 (前方微開闊、後方 ±110° 於 4.2 kHz / 8.8 kHz 衰減) 合成。
    - 完全無假人麥克風測量波紋，頻響最平順耐聽，極適合音樂欣賞與長時間聆聽。

  Profile 2 — KEMAR_DF_RAW (原始 MIT KEMAR Diffuse-Field 實測係數)
    - 保留 MIT diffuse.zip 原始 128-sample 係數，僅做全域能量對齊與尾端 8-tap 微淡出，供嚴格對照比較。

使用方式：
  python3 tools/generate_hrir_profiles.py \
      --kemar-dir /tmp/kemar_diffuse/extracted/elev0 \
      --out std_local_dac/main/hrir_coeffs.h
"""

from __future__ import annotations

import argparse
import math
import wave
from pathlib import Path
import numpy as np

FS = 44100.0
TAPS = 128
N_FFT = 2048

# 5 個方向聲道順序 (必須與 hrtf_engine.c 的 HRTF_DIR_CHANNELS 順序一致：FL, FR, FC, SL, SR)
# MIT KEMAR 方位角定義：0°正前, +30°右前, +110°右後；WAV 內 ch0 = 左耳, ch1 = 右耳
CHANNELS = [
    ("fl", -30.0,  "H0e030a.wav", True),   # 左前 -30°：由 +30° 左右耳鏡像對調
    ("fr", +30.0,  "H0e030a.wav", False),  # 右前 +30°
    ("fc",   0.0,  "H0e000a.wav", False),  # 正中   0°
    ("sl", -110.0, "H0e110a.wav", True),   # 左後 -110°：由 +110° 左右耳鏡像對調
    ("sr", +110.0, "H0e110a.wav", False),  # 右後 +110°
]


def read_kemar_wav(path: Path) -> tuple[np.ndarray, np.ndarray]:
    """讀取 MIT KEMAR 16-bit 立體聲 WAV，回傳 (left_ear, right_ear) float64。"""
    with wave.open(str(path), "rb") as wf:
        assert wf.getnchannels() == 2 and wf.getsampwidth() == 2
        assert wf.getframerate() == int(FS)
        n = wf.getnframes()
        raw = np.frombuffer(wf.readframes(n), dtype=np.int16).astype(np.float64) / 32768.0
    left = raw[0::2]
    right = raw[1::2]
    if len(left) < TAPS:
        left = np.pad(left, (0, TAPS - len(left)))
        right = np.pad(right, (0, TAPS - len(right)))
    return left[:TAPS].copy(), right[:TAPS].copy()


def apply_tail_taper(h: np.ndarray, n_fade: int = 8) -> np.ndarray:
    """尾端半餘弦平滑收尾，防止 128-tap 截斷邊界高頻毛刺。"""
    out = h.copy()
    fade = np.cos(np.linspace(0.0, math.pi / 2.0, n_fade))
    out[-n_fade:] *= fade
    return out


def design_min_phase_bass_comp_kernel(fc_ref: np.ndarray) -> np.ndarray:
    """
    針對 MIT KEMAR diffuse H0e000a (0°) 在 280 Hz 以下的測量喇叭低頻衰減，
    計算一組平滑的最小相位低頻補償濾波核 (N_FFT 點)，使 <250 Hz 回復至 0 dB 物理全通。
    """
    H0 = np.fft.rfft(fc_ref, N_FFT)
    freqs = np.fft.rfftfreq(N_FFT, 1.0 / FS)
    mag0 = np.abs(H0)

    # 以 350~1200 Hz 的平均能量作為 0 dB 中頻基準
    mid_mask = (freqs >= 350.0) & (freqs <= 1200.0)
    ref_mag = float(np.mean(mag0[mid_mask]))

    # 僅在 < 300 Hz 進行平滑補償，最多補 +8.5 dB，300 Hz 以上完全維持 1.0 (0 dB 不動原始耳廓頻譜!)
    weight = np.clip((300.0 - freqs) / 220.0, 0.0, 1.0) ** 2
    needed_gain = np.clip(ref_mag / np.maximum(mag0, ref_mag * 0.35), 1.0, 2.66)
    comp_mag = 1.0 + weight * (needed_gain - 1.0)

    # 由對數振幅透過 Hilbert / Cepstrum 轉換為最小相位頻率響應 (不改變原始 ITD 到達時間!)
    full_log_mag = np.concatenate([np.log(comp_mag), np.log(comp_mag[-2:0:-1])])
    cep = np.fft.ifft(full_log_mag).real
    win = np.zeros(N_FFT)
    win[0] = 1.0
    win[1:N_FFT // 2] = 2.0
    win[N_FFT // 2] = 1.0
    min_phase_spec = np.exp(np.fft.fft(cep * win))[:N_FFT // 2 + 1]
    return min_phase_spec


def compensate_kemar_bass(h: np.ndarray, comp_spec: np.ndarray) -> np.ndarray:
    """在頻域套用最小相位低頻補償並取回前 128 taps。"""
    H = np.fft.rfft(h, N_FFT)
    h_comp = np.fft.irfft(H * comp_spec, N_FFT)[:TAPS]
    return apply_tail_taper(h_comp, n_fade=10)


def synthesize_spherical_hrir_pair(az_deg: float) -> tuple[np.ndarray, np.ndarray]:
    """
    Brown & Duda (1998) 物理球面繞射模型 + Woodworth 分數 ITD + 前後耳廓頻譜凹口 + 肩部微反射。
    az_deg: 負值為左方 (-30°, -110°)，正值為右方 (+30°, +110°)，0° 為正前方。
    """
    head_radius = 0.0875   # 平均人頭半徑 8.75 cm
    c_sound = 343.0        # 音速 m/s
    f0 = c_sound / (2.0 * math.pi * head_radius)  # ~623.9 Hz 特徵繞射頻率

    rad = math.radians(az_deg)
    # 計算音源與左耳 (-90°)、右耳 (+90°) 的夾角 psi (0 = 正對該耳, pi = 完全背對該耳)
    # 音源單位向量 (x=右, y=前)：(sin(az), cos(az))；右耳方向 (+1, 0)，左耳方向 (-1, 0)
    cos_right = math.sin(rad)
    cos_left = -math.sin(rad)

    freqs = np.fft.rfftfreq(N_FFT, 1.0 / FS)
    is_rear = abs(az_deg) > 90.0

    def ear_response(cos_incidence: float) -> np.ndarray:
        # Brown & Duda 一階球面頭影極零點參數：alpha_min = 0.1, alpha in [0.1, 2.0]
        # cos_incidence = +1 (正對近側耳) -> alpha = 2.0 (+6 dB 高頻繞射增壓)
        # cos_incidence =  0 (正前方/正後方) -> alpha = 1.05
        # cos_incidence = -1 (對側遠耳頭影區) -> alpha = 0.10 (-20 dB 高頻頭影衰減)
        alpha = 1.05 + 0.95 * cos_incidence
        alpha = max(0.12, min(1.95, alpha))

        # 一階最小相位頭影擱架濾波器 H_head(jw) = (1 + j*alpha*w/(2*w0)) / (1 + j*w/(2*w0))
        # 注意為使正前方 (0°, cos=0) 呈現平坦擴散場均衡音色，除以 0° 的基準振幅做 Diffuse-Field 校準！
        jw = 1j * freqs / (1.8 * f0)
        H_raw = (1.0 + alpha * jw) / (1.0 + jw)
        H_ref0 = (1.0 + 1.05 * jw) / (1.0 + jw)
        mag = np.abs(H_raw) / np.abs(H_ref0)

        # 耳廓 (Pinna) 前後方向辨識線索：
        # 後方聲源 (±110°) 因外耳輪遮蔽，在 3.5~5.5 kHz 與 >9 kHz 會有自然能量衰減與耳甲腔凹口
        if is_rear:
            rear_shelf = 1.0 - 0.30 * (1.0 / (1.0 + (3200.0 / np.maximum(freqs, 1.0)) ** 2))
            notch1 = 1.0 - 0.42 * np.exp(-0.5 * ((freqs - 4300.0) / 700.0) ** 2)
            notch2 = 1.0 - 0.35 * np.exp(-0.5 * ((freqs - 9200.0) / 1400.0) ** 2)
            mag *= rear_shelf * notch1 * notch2
        else:
            # 前方聲源保留開闊明亮感，僅於 8.4 kHz 帶極輕微自然耳廓特徵凹口
            pinna_front = 1.0 - 0.18 * np.exp(-0.5 * ((freqs - 8400.0) / 1100.0) ** 2)
            mag *= pinna_front

        # 轉為最小相位頻譜
        full_log = np.concatenate([np.log(np.maximum(mag, 1e-4)), np.log(np.maximum(mag[-2:0:-1], 1e-4))])
        cep = np.fft.ifft(full_log).real
        win = np.zeros(N_FFT)
        win[0] = 1.0
        win[1:N_FFT // 2] = 2.0
        win[N_FFT // 2] = 1.0
        H_min = np.exp(np.fft.fft(cep * win))[:N_FFT // 2 + 1]

        # Woodworth 球面繞射精確到達延遲 (以中心基準 12.0 samples 為原點)
        # 近側耳提早，遠側耳繞行圓弧延遲
        theta = math.acos(max(-1.0, min(1.0, cos_incidence)))  # 0..pi
        if theta <= math.pi / 2.0:
            delay_sec = -(head_radius / c_sound) * math.cos(theta)
        else:
            delay_sec = (head_radius / c_sound) * (theta - math.pi / 2.0)

        delay_samples = 12.0 + delay_sec * FS
        phase_shift = np.exp(-1j * 2.0 * math.pi * freqs * (delay_samples / FS))

        # 微弱軀幹／肩部反射 (~0.55 ms 後, -17 dB, 2.5 kHz 低通) 增加實體厚度感
        shoulder_lp = 1.0 / (1.0 + 1j * freqs / 2500.0)
        shoulder = 0.13 * shoulder_lp * np.exp(-1j * 2.0 * math.pi * freqs * ((delay_samples + 24.0) / FS))

        h = np.fft.irfft(H_min * (phase_shift + shoulder), N_FFT)[:TAPS]
        return apply_tail_taper(h, n_fade=12)

    return ear_response(cos_left), ear_response(cos_right)


def normalize_profile(pairs: dict[str, tuple[np.ndarray, np.ndarray]], target_fc_rms_gain: float = 0.82) -> dict[str, tuple[np.ndarray, np.ndarray]]:
    """
    以正前方 FC (0°) 的總頻率功率增益 (Parseval sum of squares) 對齊目標能量，
    讓三組不同 HRTF 模型在切換時「整體響度完全一致」，方便耳朵公平 A/B 比較音色與空間感！
    """
    fc_l, _ = pairs["fc"]
    fc_power = float(np.sqrt(np.sum(fc_l ** 2)))
    scale = target_fc_rms_gain / max(fc_power, 1e-9)

    # 安全檢查：避免任何單一 tap 超過 0.98
    peak = max(max(np.max(np.abs(l)), np.max(np.abs(r))) for l, r in pairs.values()) * scale
    if peak > 0.98:
        scale *= 0.98 / peak

    return {k: (l * scale, r * scale) for k, (l, r) in pairs.items()}


def format_profile_arrays(prefix: str, comment: str, pairs: dict[str, tuple[np.ndarray, np.ndarray]]) -> str:
    lines = [f"// --- {comment} ---"]
    for ch_key, _, _, _ in CHANNELS:
        l_arr, r_arr = pairs[ch_key]
        for ear_suffix, arr in (("l", l_arr), ("r", r_arr)):
            lines.append(f"static float __attribute__((aligned(16))) {prefix}_{ch_key}_{ear_suffix}[HRTF_FIR_TAPS] = {{")
            for i in range(0, TAPS, 8):
                vals = ", ".join(f"{v: .7f}f" for v in arr[i:i + 8])
                comma = "," if (i + 8) < TAPS else ""
                lines.append(f"    {vals}{comma}")
            lines.append("};")
    lines.append("")
    return "\n".join(lines)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--kemar-dir", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()

    # 1. 讀取原始 MIT KEMAR Diffuse-Field 係數 (Profile 2: Raw DF)
    kemar_raw: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    for ch_key, _, fname, mirror in CHANNELS:
        l, r = read_kemar_wav(args.kemar_dir / fname)
        if mirror:
            l, r = r, l
        kemar_raw[ch_key] = (apply_tail_taper(l, 8), apply_tail_taper(r, 8))

    # 2. 建立低頻繞射補償版 MIT KEMAR DF+ (Profile 0: 預設推薦)
    comp_spec = design_min_phase_bass_comp_kernel(kemar_raw["fc"][0])
    kemar_plus: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    for ch_key, (l, r) in kemar_raw.items():
        kemar_plus[ch_key] = (compensate_kemar_bass(l, comp_spec), compensate_kemar_bass(r, comp_spec))

    # 3. 建立物理球面繞射 + 耳廓凹口模型 (Profile 1: Spherical Hi-Fi)
    spherical: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    for ch_key, az, _, _ in CHANNELS:
        spherical[ch_key] = synthesize_spherical_hrir_pair(az)

    # 統一響度正規化 (三組模型切換時音量一致)
    p0 = normalize_profile(kemar_plus, target_fc_rms_gain=0.82)
    p1 = normalize_profile(spherical,  target_fc_rms_gain=0.82)
    p2 = normalize_profile(kemar_raw,  target_fc_rms_gain=0.82)

    # 印出三組模型正前方 FC 的 80Hz / 1kHz / 4kHz 增益對照驗證
    for label, prof in [("P0 KEMAR-DF+", p0), ("P1 Spherical", p1), ("P2 KEMAR-Raw", p2)]:
        H = np.fft.rfft(prof["fc"][0], N_FFT)
        f = np.fft.rfftfreq(N_FFT, 1.0 / FS)
        g80  = 20 * np.log10(abs(H[int(np.argmin(np.abs(f - 80)))]))
        g1k  = 20 * np.log10(abs(H[int(np.argmin(np.abs(f - 1000)))]))
        g4k  = 20 * np.log10(abs(H[int(np.argmin(np.abs(f - 4000)))]))
        print(f"[{label}] FC 0deg: 80Hz={g80:+.1f}dB | 1kHz={g1k:+.1f}dB | 4kHz={g4k:+.1f}dB")

    header = [
        "#pragma once\n",
        "// =============================================================================",
        "// 多模型 128-tap HRIR 係數庫 (44.1 kHz, 16-byte aligned for ESP32-S3 esp-dsp)",
        "// 由 tools/generate_hrir_profiles.py 產生：",
        "//   Profile 0: MIT KEMAR Diffuse-Field + 低頻球面繞射補償 (KEMAR-DF+, 預設推薦)",
        "//   Profile 1: Brown & Duda 物理球面繞射 + 耳廓凹口解析模型 (Spherical Hi-Fi)",
        "//   Profile 2: MIT KEMAR Diffuse-Field 原始無響室係數 (KEMAR-DF Raw)",
        "// MIT KEMAR HRIR Dataset Copyright (c) 1994 MIT Media Laboratory",
        "//   (Measured by Bill Gardner and Keith Martin)",
        "// =============================================================================\n",
        '#include "app_config.h"\n',
        "#define HRTF_PROFILE_COUNT 3U\n",
        format_profile_arrays("hrir_p0", "Profile 0: MIT KEMAR Diffuse-Field + Bass Compensation", p0),
        format_profile_arrays("hrir_p1", "Profile 1: Brown-Duda Spherical Head + Pinna Model", p1),
        format_profile_arrays("hrir_p2", "Profile 2: MIT KEMAR Diffuse-Field Raw", p2),
        "// 向後相容別名 (供單一模型舊版程式如 ext_wifi_lossless 直接連結預設最佳 Profile 0)",
        "#define hrir_fl_l hrir_p0_fl_l",
        "#define hrir_fl_r hrir_p0_fl_r",
        "#define hrir_fr_l hrir_p0_fr_l",
        "#define hrir_fr_r hrir_p0_fr_r",
        "#define hrir_fc_l hrir_p0_fc_l",
        "#define hrir_fc_r hrir_p0_fc_r",
        "#define hrir_sl_l hrir_p0_sl_l",
        "#define hrir_sl_r hrir_p0_sl_r",
        "#define hrir_sr_l hrir_p0_sr_l",
        "#define hrir_sr_r hrir_p0_sr_r\n",
    ]

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(header), encoding="utf-8")
    print(f"Saved 3-profile HRIR header -> {args.out} ({args.out.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
