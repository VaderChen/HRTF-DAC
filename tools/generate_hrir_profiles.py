#!/usr/bin/env python3
"""
五模型高解析度 208-tap / 128-tap HRIR 係數產生器 (ESP32-S3 esp-dsp 硬體加速格式)
================================================================================
由 MIT Media Lab KEMAR 512-sample 無響室原始母帶 (full.zip, 710 方向全球面測量)、
MIT 官方 diffuse.zip (128-sample) 以及 Brown & Duda 物理球面繞射模型，產生五組可於
執行期即時無爆音切換的 5.1 環繞 (FL, FR, FC, SL, SR) HRIR 係數表：

  Profile 0 — KEMAR_ULTRA_STD (Ultra 預設推薦：MIT 512-tap 母帶全球面擴散場均衡 - DB-061 標準耳廓)
    - 來源：MIT full.zip 全部 14 個仰角 (-40°~+90°) 共 710 組 L 耳 (DB-061 標準尺寸耳廓) 512-sample 母帶。
    - 演算法：以立體角權重 cos(elev) 計算真實全球面擴散場功率頻譜 (True Spherical Diffuse-Field EQ)，
      透過 Tikhonov 正則化最小相位反摺積完全消除 2.7 kHz 假人耳道共振與測量喇叭中頻染色，
      並擷取完整 208 taps (4.72 ms) 涵蓋耳廓凹口、耳甲腔反射與肩部／軀幹繞射尾音。

  Profile 1 — KEMAR_ULTRA_LRG (MIT 512-tap 母帶全球面擴散場均衡 - DB-065 大耳廓人體工學模型)
    - 來源：MIT full.zip 全部 710 組 R 耳 (DB-065 大尺寸耳廓) 512-sample 母帶。
    - 特色：針對耳廓較大或偏好更深耳甲腔前後定位凹口 (~7.2 kHz) 的聆聽者，提供明顯更強的頭外前後縱深感。

  Profile 2 — SPHERICAL_HIFI (208-tap Brown & Duda 物理球面繞射頭模型 + 多重耳廓凹口 + 軀幹反射)
    - 半徑 a = 8.75 cm 剛性球體繞射傳遞函數 + Woodworth 分數延遲 ITD + 肩部與胸腔雙重微反射。
    - 完全無假人麥克風測量波紋，頻響極致滑順耐聽，適合音樂欣賞與長時間聆聽。

  Profile 3 — KEMAR_DF_PLUS (保留經典：MIT diffuse.zip 128-tap + 低頻球面繞射補償，零填充至 208 taps)
  Profile 4 — KEMAR_DF_RAW  (保留經典：MIT diffuse.zip 128-tap 原始無響室係數，零填充至 208 taps)

重要硬體格式說明 (ESP32-S3 esp-dsp `dsps_fir_f32_aes3`)：
  esp-dsp 的 `dsps_fir_f32_ansi` 與 `dsps_fir_f32_aes3` 內部以「由最舊樣本往最新樣本」正向掃描環形延遲線，
  亦即 y[n] = sum_{k=0}^{N-1} coeffs[N - 1 - k] * x[n - k]。
  因此本產生器將因果脈衝響應 h[0 .. MAX_TAPS-1] 以時間反轉順序儲存：
      coeffs[i] = h[MAX_TAPS - 1 - i]   (i = 0 .. MAX_TAPS-1)
  如此一來：
    1. 實機卷積具備 100% 正確的物理因果到達時間差 (ITD 近側耳先到、遠側耳後到，無時間反轉前振鈴)。
    2. 任意 4 的倍數長度 N <= MAX_TAPS (如 128, 176, 192, 196, 200, 208)，只需取子陣列起點
       `&coeffs[MAX_TAPS - N]`，即天然滿足 16-byte 對齊且精確對應因果前 N 點 h[0 .. N-1]！
"""

from __future__ import annotations

import argparse
import math
import wave
from pathlib import Path
import numpy as np

FS = 44100.0
MAX_TAPS = 224
CLASSIC_TAPS = 128
N_FFT = 4096
FULL_CROP_START = 24  # 保留最早近耳到達點 (sample ~29) 前方 5 點因果緩衝，擷取 24..247 (5.08 ms)

# 5 個方向聲道順序 (與 hrtf_engine.c 的 HRTF_DIR_CHANNELS 嚴格一致：FL, FR, FC, SL, SR)
# 1. diffuse.zip 立體聲檔名 (ch0=L, ch1=R，僅測右半球 0..180°，左側由鏡像對調取得)
DIFFUSE_CHANNELS = [
    ("fl", -30.0,  "H0e030a.wav", True),
    ("fr", +30.0,  "H0e030a.wav", False),
    ("fc",   0.0,  "H0e000a.wav", False),
    ("sl", -110.0, "H0e110a.wav", True),
    ("sr", +110.0, "H0e110a.wav", False),
]

# 2. full.zip 單聲道母帶：
#    - L0e<az>a.wav 為左耳 DB-061 標準耳廓：az=330° 為左前(近耳)，az=030° 為右前(遠耳)；
#      為確保雙耳絕對對稱，右耳響應由對應鏡像方位角的同一顆 DB-061 耳廓取得！
FULL_STD_L_CHANNELS = [
    # (ch_key, left_ear_wav, right_ear_wav)
    ("fl", "L0e330a.wav", "L0e030a.wav"),  # FL -30°: 左耳=近耳(330°), 右耳=遠耳(030°)
    ("fr", "L0e030a.wav", "L0e330a.wav"),  # FR +30°: 左耳=遠耳(030°), 右耳=近耳(330°)
    ("fc", "L0e000a.wav", "L0e000a.wav"),  # FC   0°: 正前方雙耳嚴格對稱
    ("sl", "L0e250a.wav", "L0e110a.wav"),  # SL -110°: 左耳=近耳(250°), 右耳=遠耳(110°)
    ("sr", "L0e110a.wav", "L0e250a.wav"),  # SR +110°: 左耳=遠耳(110°), 右耳=近耳(250°)
]

#    - R0e<az>a.wav 為右耳 DB-065 大尺寸耳廓：az=030° 為右前(近耳)，az=330° 為左前(遠耳)；
#      同樣由同一顆 DB-065 耳廓鏡像配對雙耳，消除左右假人耳型不對稱造成的音像偏移！
FULL_LRG_R_CHANNELS = [
    # (ch_key, left_ear_wav, right_ear_wav)
    ("fl", "R0e030a.wav", "R0e330a.wav"),  # FL -30°: 左耳=近耳(同 R 耳 +30°), 右耳=遠耳(同 R 耳 -30°)
    ("fr", "R0e330a.wav", "R0e030a.wav"),  # FR +30°: 左耳=遠耳, 右耳=近耳
    ("fc", "R0e000a.wav", "R0e000a.wav"),  # FC   0°: 正前方雙耳嚴格對稱
    ("sl", "R0e110a.wav", "R0e250a.wav"),  # SL -110°: 左耳=近耳(同 R 耳 +110°), 右耳=遠耳(同 R 耳 -110°)
    ("sr", "R0e250a.wav", "R0e110a.wav"),  # SR +110°: 左耳=遠耳, 右耳=近耳
]


def read_mono_wav(path: Path) -> np.ndarray:
    """讀取 MIT KEMAR full.zip 16-bit 512-sample 單聲道母帶 WAV。"""
    with wave.open(str(path), "rb") as wf:
        assert wf.getnchannels() == 1 and wf.getsampwidth() == 2
        assert wf.getframerate() == int(FS)
        n = wf.getnframes()
        return np.frombuffer(wf.readframes(n), dtype=np.int16).astype(np.float64) / 32768.0


def read_diffuse_stereo_wav(path: Path, n_taps: int = CLASSIC_TAPS) -> tuple[np.ndarray, np.ndarray]:
    """讀取 MIT KEMAR diffuse.zip 16-bit 128-sample 立體聲 WAV。"""
    with wave.open(str(path), "rb") as wf:
        assert wf.getnchannels() == 2 and wf.getsampwidth() == 2
        assert wf.getframerate() == int(FS)
        n = wf.getnframes()
        raw = np.frombuffer(wf.readframes(n), dtype=np.int16).astype(np.float64) / 32768.0
    left = raw[0::2]
    right = raw[1::2]
    if len(left) < n_taps:
        left = np.pad(left, (0, n_taps - len(left)))
        right = np.pad(right, (0, n_taps - len(right)))
    return left[:n_taps].copy(), right[:n_taps].copy()


def apply_tail_taper(h: np.ndarray, active_len: int, n_fade: int = 12) -> np.ndarray:
    """對有效區段末端做半餘弦平滑淡出，並確保 active_len 之後嚴格為 0。"""
    out = np.zeros(len(h), dtype=np.float64)
    seg = h[:active_len].copy()
    fade = np.cos(np.linspace(0.0, math.pi / 2.0, n_fade))
    seg[-n_fade:] *= fade
    out[:active_len] = seg
    return out


def mag_to_min_phase_spec(mag: np.ndarray) -> np.ndarray:
    """利用倒頻譜 (Cepstrum / Hilbert transform) 將實數振幅頻譜轉為最小相位複數頻譜，不破壞原始 ITD。"""
    safe_mag = np.maximum(mag, 1e-6)
    full_log = np.concatenate([np.log(safe_mag), np.log(safe_mag[-2:0:-1])])
    cep = np.fft.ifft(full_log).real
    win = np.zeros(len(full_log), dtype=np.float64)
    half = len(full_log) // 2
    win[0] = 1.0
    win[1:half] = 2.0
    win[half] = 1.0
    return np.exp(np.fft.fft(cep * win))[:half + 1]


def smooth_fractional_octave(freqs: np.ndarray, power_spec: np.ndarray, oct_frac: float = 6.0) -> np.ndarray:
    """1/6 八度音程平滑化擴散場功率譜：消除單一角度狹窄干涉凹口，保留宏觀耳道共振與喇叭頻響趨勢。"""
    out = power_spec.copy()
    ratio = 2.0 ** (0.5 / oct_frac)
    for i, f in enumerate(freqs):
        if f < 40.0:
            continue
        lo = f / ratio
        hi = f * ratio
        idx_lo = int(np.searchsorted(freqs, lo))
        idx_hi = int(np.searchsorted(freqs, hi)) + 1
        out[i] = float(np.mean(power_spec[max(1, idx_lo):min(len(freqs), idx_hi)]))
    return out


def build_true_diffuse_field_eq_kernel(full_root: Path, ear_prefix: str) -> np.ndarray:
    """
    掃描 MIT full.zip 全部 14 個仰角 (-40° ~ +90°) 共 710 個方向的 512-sample 母帶，
    以球面立體角權重 cos(elev) 計算真實擴散場均方根頻譜，並設計最小相位正則化反濾波核：
      - 220 Hz ~ 13.5 kHz：精確反轉假人 2.7 kHz 耳道共振 (+14 dB) 與測量系統頻響不均。
      - < 220 Hz：平滑限制 FIR 反轉增益上限 (+5.5 dB)，避免 208-tap 截斷產生低頻振鈴
        (超低頻 <180 Hz 交由 hrtf_engine.c 內部無截斷 IIR 低頻繞射擱架精確補平至 0 dB)。
      - > 13.5 kHz：Tikhonov 高頻阻尼正則化，保留自然空氣感且絕不放大超高頻測量底噪。
    """
    freqs = np.fft.rfftfreq(N_FFT, 1.0 / FS)
    pow_acc = np.zeros(len(freqs), dtype=np.float64)
    w_sum = 0.0

    elev_dirs = sorted([p for p in full_root.iterdir() if p.is_dir() and p.name.startswith("elev")])
    assert len(elev_dirs) >= 14, f"Expected 14 elevation dirs in {full_root}"

    for d in elev_dirs:
        elev_deg = float(d.name.replace("elev", ""))
        w = max(0.05, math.cos(math.radians(elev_deg)))
        for wav_p in sorted(d.glob(f"{ear_prefix}*a.wav")):
            h = read_mono_wav(wav_p)
            H = np.fft.rfft(h, N_FFT)
            pow_acc += w * (np.abs(H) ** 2)
            w_sum += w

    df_pow_smooth = smooth_fractional_octave(freqs, pow_acc / w_sum, oct_frac=6.0)
    df_rms = np.sqrt(df_pow_smooth)

    # 以 400~1200 Hz 平均能量作為 0 dB 基準
    ref_mask = (freqs >= 400.0) & (freqs <= 1200.0)
    ref_level = float(np.mean(df_rms[ref_mask]))
    norm_df = df_rms / ref_level

    # Tikhonov 正則化下限：
    #   - 208-tap (4.72 ms) 視窗具備優異中低頻解析度，可於 FIR 內直接還原至 ~95 Hz (-4.5 dB @ 80Hz)，
    #     僅在 <140 Hz 平滑限制最大反轉倍率以防尾端截斷振鈴 (極低頻 <140 Hz 再由引擎 IIR 擱架補至 0 dB)。
    #   - 極高頻 (>12.5 kHz)：平滑拉高正則化項，防止 >15 kHz 喇叭滾降區過度放大雜訊
    lf_blend = np.clip((160.0 - freqs) / 130.0, 0.0, 1.0) ** 2
    hf_blend = np.clip((freqs - 12500.0) / 5500.0, 0.0, 1.0) ** 2

    reg_floor = 0.14 + 0.16 * lf_blend + 0.65 * hf_blend
    inv_mag = 1.0 / np.sqrt(norm_df ** 2 + reg_floor ** 2)

    # 正規化使 500~1000 Hz 處增益約為 1.0
    inv_mag /= float(np.mean(inv_mag[(freqs >= 500.0) & (freqs <= 1000.0)]))
    return mag_to_min_phase_spec(inv_mag)


def build_ultra_kemar_profile(
    full_root: Path,
    ear_prefix: str,
    ch_map: list[tuple[str, str, str]],
) -> dict[str, tuple[np.ndarray, np.ndarray]]:
    """由 512-sample 母帶套用全球面擴散場最小相位均衡，並擷取 208-tap (samples 24..231) 完整響應。"""
    eq_spec = build_true_diffuse_field_eq_kernel(full_root, ear_prefix)
    e0_dir = full_root / "elev0"
    out: dict[str, tuple[np.ndarray, np.ndarray]] = {}

    for ch_key, l_wav, r_wav in ch_map:
        pair_res = []
        for wname in (l_wav, r_wav):
            h512 = read_mono_wav(e0_dir / wname)
            H = np.fft.rfft(h512, N_FFT)
            h_eq = np.fft.irfft(H * eq_spec, N_FFT)
            cropped = h_eq[FULL_CROP_START:FULL_CROP_START + MAX_TAPS].copy()
            # 前 3 點微淡入 + 尾端 14 點半餘弦淡出，保證絕對零截斷毛刺
            cropped[:3] *= np.linspace(0.0, 1.0, 3)
            cropped = apply_tail_taper(cropped, MAX_TAPS, n_fade=14)
            pair_res.append(cropped)
        out[ch_key] = (pair_res[0], pair_res[1])
    return out


def design_classic_bass_comp_kernel(fc_ref_128: np.ndarray) -> np.ndarray:
    """保留既有 Profile 3 (KEMAR-DF+ Classic 128-tap) 的最小相位低頻補償核。"""
    n_fft_c = 2048
    H0 = np.fft.rfft(fc_ref_128, n_fft_c)
    freqs = np.fft.rfftfreq(n_fft_c, 1.0 / FS)
    mag0 = np.abs(H0)
    ref_mag = float(np.mean(mag0[(freqs >= 350.0) & (freqs <= 1200.0)]))
    weight = np.clip((300.0 - freqs) / 220.0, 0.0, 1.0) ** 2
    needed_gain = np.clip(ref_mag / np.maximum(mag0, ref_mag * 0.35), 1.0, 2.66)
    comp_mag = 1.0 + weight * (needed_gain - 1.0)
    return mag_to_min_phase_spec(comp_mag)


def synthesize_spherical_ultra_pair(az_deg: float, n_taps: int = MAX_TAPS) -> tuple[np.ndarray, np.ndarray]:
    """
    208-tap Brown & Duda 物理球面繞射模型 + Woodworth 分數延遲 ITD + 耳廓前後凹口 + 肩部／軀幹雙重微反射。
    前 128 taps 完整相容 Classic 模式，128..208 taps 延伸自然軀幹繞射殘響收尾。
    """
    head_radius = 0.0875
    c_sound = 343.0
    f0 = c_sound / (2.0 * math.pi * head_radius)

    rad = math.radians(az_deg)
    cos_right = math.sin(rad)
    cos_left = -math.sin(rad)
    freqs = np.fft.rfftfreq(N_FFT, 1.0 / FS)
    is_rear = abs(az_deg) > 90.0

    def ear_response(cos_incidence: float) -> np.ndarray:
        alpha = max(0.12, min(1.95, 1.05 + 0.95 * cos_incidence))
        jw = 1j * freqs / (1.8 * f0)
        H_raw = (1.0 + alpha * jw) / (1.0 + jw)
        H_ref0 = (1.0 + 1.05 * jw) / (1.0 + jw)
        mag = np.abs(H_raw) / np.abs(H_ref0)

        if is_rear:
            rear_shelf = 1.0 - 0.30 * (1.0 / (1.0 + (3200.0 / np.maximum(freqs, 1.0)) ** 2))
            notch1 = 1.0 - 0.42 * np.exp(-0.5 * ((freqs - 4300.0) / 700.0) ** 2)
            notch2 = 1.0 - 0.35 * np.exp(-0.5 * ((freqs - 9200.0) / 1400.0) ** 2)
            mag *= rear_shelf * notch1 * notch2
        else:
            pinna_front = 1.0 - 0.18 * np.exp(-0.5 * ((freqs - 8400.0) / 1100.0) ** 2)
            mag *= pinna_front

        H_min = mag_to_min_phase_spec(mag)

        theta = math.acos(max(-1.0, min(1.0, cos_incidence)))
        if theta <= math.pi / 2.0:
            delay_sec = -(head_radius / c_sound) * math.cos(theta)
        else:
            delay_sec = (head_radius / c_sound) * (theta - math.pi / 2.0)

        delay_samples = 12.0 + delay_sec * FS
        phase_shift = np.exp(-1j * 2.0 * math.pi * freqs * (delay_samples / FS))

        # 肩部一次反射 (+24 samples ≈ 0.54 ms) + 軀幹二次漫射 (+68 samples ≈ 1.54 ms)
        shoulder_lp = 1.0 / (1.0 + 1j * freqs / 2500.0)
        torso_lp = 1.0 / (1.0 + 1j * freqs / 1400.0)
        shoulder = 0.13 * shoulder_lp * np.exp(-1j * 2.0 * math.pi * freqs * ((delay_samples + 24.0) / FS))
        torso = -0.055 * torso_lp * np.exp(-1j * 2.0 * math.pi * freqs * ((delay_samples + 68.0) / FS))

        h = np.fft.irfft(H_min * (phase_shift + shoulder + torso), N_FFT)[:n_taps]
        return apply_tail_taper(h, n_taps, n_fade=14)

    return ear_response(cos_left), ear_response(cos_right)


def normalize_profile(
    pairs: dict[str, tuple[np.ndarray, np.ndarray]],
    target_fc_rms_gain: float = 0.82,
) -> dict[str, tuple[np.ndarray, np.ndarray]]:
    """以正前方 FC (0°) 總能量對齊五組模型，確保即時切換模型時整體音量完全一致。"""
    fc_l, _ = pairs["fc"]
    fc_power = float(np.sqrt(np.sum(fc_l ** 2)))
    scale = target_fc_rms_gain / max(fc_power, 1e-9)

    peak = max(max(np.max(np.abs(l)), np.max(np.abs(r))) for l, r in pairs.values()) * scale
    if peak > 0.98:
        scale *= 0.98 / peak

    return {k: (l * scale, r * scale) for k, (l, r) in pairs.items()}


def format_espdsp_reversed_arrays(
    prefix: str,
    comment: str,
    pairs: dict[str, tuple[np.ndarray, np.ndarray]],
    n_taps: int,
    size_macro: str,
) -> str:
    """
    將因果 HRIR h[0 .. n_taps-1] 轉為 esp-dsp 硬體 FIR 要求的時間反轉順序：
        coeffs[i] = h[n_taps - 1 - i]
    """
    lines = [f"// --- {comment} (stored reversed [h[N-1]..h[0]] for esp-dsp dsps_fir_f32_aes3) ---"]
    for ch_key, _, _, _ in DIFFUSE_CHANNELS:
        l_arr, r_arr = pairs[ch_key]
        for ear_suffix, arr in (("l", l_arr), ("r", r_arr)):
            causal = np.zeros(n_taps, dtype=np.float64)
            copy_len = min(len(arr), n_taps)
            causal[:copy_len] = arr[:copy_len]
            rev = causal[::-1]  # esp-dsp order: rev[0]=h[N-1], ..., rev[N-1]=h[0]

            lines.append(f"static float __attribute__((aligned(16))) {prefix}_{ch_key}_{ear_suffix}[{size_macro}] = {{")
            for i in range(0, n_taps, 8):
                vals = ", ".join(f"{v: .7f}f" for v in rev[i:i + 8])
                comma = "," if (i + 8) < n_taps else ""
                lines.append(f"    {vals}{comma}")
            lines.append("};")
    lines.append("")
    return "\n".join(lines)


def main() -> None:
    ap = argparse.ArgumentParser()
    ap.add_argument("--full-dir", type=Path, required=True, help="Path to extracted MIT KEMAR full.zip root")
    ap.add_argument("--diffuse-dir", type=Path, required=True, help="Path to extracted MIT KEMAR diffuse.zip elev0")
    ap.add_argument("--out", type=Path, required=True, help="Output 5-profile 208-tap header for std_local_dac")
    ap.add_argument("--out-wifi-128", type=Path, default=None, help="Optional 128-tap reversed header for ext_wifi_lossless")
    args = ap.parse_args()

    # 1. Profile 0: KEMAR Ultra-HD Standard Pinna (DB-061, 208-tap True Spherical DF-EQ)
    p0_raw = build_ultra_kemar_profile(args.full_dir, "L", FULL_STD_L_CHANNELS)

    # 2. Profile 1: KEMAR Ultra-HD Large Pinna (DB-065, 208-tap True Spherical DF-EQ)
    p1_raw = build_ultra_kemar_profile(args.full_dir, "R", FULL_LRG_R_CHANNELS)

    # 3. Profile 2: Spherical Hi-Fi Ultra 208-tap (Brown-Duda + Pinna + Shoulder/Torso)
    p2_raw: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    for ch_key, az, _, _ in DIFFUSE_CHANNELS:
        p2_raw[ch_key] = synthesize_spherical_ultra_pair(az, MAX_TAPS)

    # 4. Profile 4 (Classic Raw 128-tap) & Profile 3 (Classic KEMAR-DF+ 128-tap), zero-padded to 208 causal taps
    classic_raw_128: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    for ch_key, _, fname, mirror in DIFFUSE_CHANNELS:
        l, r = read_diffuse_stereo_wav(args.diffuse_dir / fname, CLASSIC_TAPS)
        if mirror:
            l, r = r, l
        classic_raw_128[ch_key] = (apply_tail_taper(l, CLASSIC_TAPS, 8), apply_tail_taper(r, CLASSIC_TAPS, 8))

    comp_spec_128 = design_classic_bass_comp_kernel(classic_raw_128["fc"][0])
    p3_raw: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    p4_raw: dict[str, tuple[np.ndarray, np.ndarray]] = {}
    for ch_key, (l128, r128) in classic_raw_128.items():
        hl = np.fft.irfft(np.fft.rfft(l128, 2048) * comp_spec_128, 2048)[:CLASSIC_TAPS]
        hr = np.fft.irfft(np.fft.rfft(r128, 2048) * comp_spec_128, 2048)[:CLASSIC_TAPS]
        hl = apply_tail_taper(hl, CLASSIC_TAPS, 10)
        hr = apply_tail_taper(hr, CLASSIC_TAPS, 10)

        p3_raw[ch_key] = (np.pad(hl, (0, MAX_TAPS - CLASSIC_TAPS)), np.pad(hr, (0, MAX_TAPS - CLASSIC_TAPS)))
        p4_raw[ch_key] = (np.pad(l128, (0, MAX_TAPS - CLASSIC_TAPS)), np.pad(r128, (0, MAX_TAPS - CLASSIC_TAPS)))

    # 統一響度正規化
    p0 = normalize_profile(p0_raw, target_fc_rms_gain=0.82)
    p1 = normalize_profile(p1_raw, target_fc_rms_gain=0.82)
    p2 = normalize_profile(p2_raw, target_fc_rms_gain=0.82)
    p3 = normalize_profile(p3_raw, target_fc_rms_gain=0.82)
    p4 = normalize_profile(p4_raw, target_fc_rms_gain=0.82)

    # 驗證並印出五組模型的頻響與雙耳到達時間差 (ITD)
    f = np.fft.rfftfreq(N_FFT, 1.0 / FS)
    for label, prof in [
        ("P0 KEMAR-Ultra-Std (DB-061 208t)", p0),
        ("P1 KEMAR-Ultra-Lrg (DB-065 208t)", p1),
        ("P2 Spherical-Ultra (208t)       ", p2),
        ("P3 KEMAR-DF+ Classic (128t)     ", p3),
        ("P4 KEMAR-Raw Classic (128t)     ", p4),
    ]:
        H = np.fft.rfft(prof["fc"][0], N_FFT)
        pts = [80, 200, 1000, 2700, 4000, 8000]
        spec_s = " | ".join(f"{hz:4d}Hz:{20*np.log10(abs(H[int(np.argmin(np.abs(f-hz)))])+1e-9):+5.1f}dB" for hz in pts)
        fl_l, fl_r = prof["fl"]
        on_l = int(np.argmax(np.abs(fl_l) > 0.2 * np.max(np.abs(fl_l))))
        on_r = int(np.argmax(np.abs(fl_r) > 0.2 * np.max(np.abs(fl_r))))
        tail_max = max(float(np.max(np.abs(fl_l[-4:]))), float(np.max(np.abs(fl_r[-4:]))))
        print(f"[{label}] FC: {spec_s} || FL onset L={on_l:2d} R={on_r:2d} (ITD={on_r-on_l:+d} samp) tail={tail_max:.5f}")

    header = [
        "#pragma once\n",
        "// =============================================================================",
        "// 五模型 208-tap 高解析度 HRIR 係數庫 (44.1 kHz, 16-byte aligned, esp-dsp 時間反轉格式)",
        "// 由 tools/generate_hrir_profiles.py 產生：",
        "//   Profile 0: KEMAR Ultra-HD Std (MIT 512-tap 母帶 710 方向全球面 DF-EQ, DB-061 標準耳廓, 208-tap)",
        "//   Profile 1: KEMAR Ultra-HD Lrg (MIT 512-tap 母帶 710 方向全球面 DF-EQ, DB-065 大耳廓, 208-tap)",
        "//   Profile 2: Spherical Hi-Fi Ultra (Brown-Duda 球面繞射 + 耳廓凹口 + 軀幹反射, 208-tap)",
        "//   Profile 3: KEMAR-DF+ Classic (保留經典 128-tap MIT diffuse.zip + 低頻繞射補償)",
        "//   Profile 4: KEMAR-Raw Classic (保留經典 128-tap MIT diffuse.zip 原始無響室係數)",
        "//",
        "// 儲存順序：coeffs[i] = h[HRTF_FIR_MAX_TAPS - 1 - i]，對任意 4 的倍數長度 N <= 208，",
        "// 傳入 `&coeffs[HRTF_FIR_MAX_TAPS - N]` 即可獲得 16-byte 對齊之精確因果前 N 點脈衝響應。",
        "// MIT KEMAR HRIR Dataset Copyright (c) 1994 MIT Media Laboratory (Bill Gardner & Keith Martin)",
        "// =============================================================================\n",
        '#include "app_config.h"\n',
        "#ifndef HRTF_FIR_MAX_TAPS",
        "#define HRTF_FIR_MAX_TAPS HRTF_FIR_TAPS",
        "#endif\n",
        "#define HRTF_PROFILE_COUNT 5U\n",
        format_espdsp_reversed_arrays("hrir_p0", "Profile 0: KEMAR Ultra-HD DB-061 Standard Pinna (208-tap)", p0, MAX_TAPS, "HRTF_FIR_MAX_TAPS"),
        format_espdsp_reversed_arrays("hrir_p1", "Profile 1: KEMAR Ultra-HD DB-065 Large Pinna (208-tap)", p1, MAX_TAPS, "HRTF_FIR_MAX_TAPS"),
        format_espdsp_reversed_arrays("hrir_p2", "Profile 2: Brown-Duda Spherical Hi-Fi Ultra (208-tap)", p2, MAX_TAPS, "HRTF_FIR_MAX_TAPS"),
        format_espdsp_reversed_arrays("hrir_p3", "Profile 3: Classic MIT KEMAR-DF+ (128-tap padded to 208)", p3, MAX_TAPS, "HRTF_FIR_MAX_TAPS"),
        format_espdsp_reversed_arrays("hrir_p4", "Profile 4: Classic MIT KEMAR-DF Raw (128-tap padded to 208)", p4, MAX_TAPS, "HRTF_FIR_MAX_TAPS"),
        "// 單一模型別名 (自動對齊因果前 HRTF_FIR_TAPS 點)",
        "#define hrir_fl_l (&hrir_p0_fl_l[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])",
        "#define hrir_fl_r (&hrir_p0_fl_r[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])",
        "#define hrir_fr_l (&hrir_p0_fr_l[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])",
        "#define hrir_fr_r (&hrir_p0_fr_r[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])",
        "#define hrir_fc_l (&hrir_p0_fc_l[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])",
        "#define hrir_fc_r (&hrir_p0_fc_r[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])",
        "#define hrir_sl_l (&hrir_p0_sl_l[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])",
        "#define hrir_sl_r (&hrir_p0_sl_r[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])",
        "#define hrir_sr_l (&hrir_p0_sr_l[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])",
        "#define hrir_sr_r (&hrir_p0_sr_r[HRTF_FIR_MAX_TAPS - HRTF_FIR_TAPS])\n",
    ]

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(header), encoding="utf-8")
    print(f"Saved 5-profile 208-tap HRIR header -> {args.out} ({args.out.stat().st_size} bytes)")

    if args.out_wifi_128 is not None:
        # 同步為 ext_wifi_lossless 輸出 128-tap esp-dsp 時間反轉修正版 (採用最新 KEMAR Ultra Std 前 128-tap!)
        p0_128 = {k: (apply_tail_taper(l[:CLASSIC_TAPS], CLASSIC_TAPS, 10),
                      apply_tail_taper(r[:CLASSIC_TAPS], CLASSIC_TAPS, 10)) for k, (l, r) in p0.items()}
        wifi_hdr = [
            "#pragma once\n",
            "// 128-tap esp-dsp 時間反轉修正版 HRIR 係數 (KEMAR Ultra-HD DB-061 Standard Pinna)",
            '#include "app_config.h"\n',
            format_espdsp_reversed_arrays("hrir_p0", "KEMAR Ultra-HD DB-061 128-tap", p0_128, CLASSIC_TAPS, "HRTF_FIR_TAPS"),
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
        args.out_wifi_128.parent.mkdir(parents=True, exist_ok=True)
        args.out_wifi_128.write_text("\n".join(wifi_hdr), encoding="utf-8")
        print(f"Saved 128-tap Wi-Fi HRIR header -> {args.out_wifi_128} ({args.out_wifi_128.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
