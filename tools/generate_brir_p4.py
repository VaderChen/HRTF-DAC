#!/usr/bin/env python3
"""
ESP32-P4 版 (p4_local_dac) 雙耳房間脈衝響應 (BRIR) 資料產生器

輸入 : MIT KEMAR full.zip 解壓縮目錄 (elev-40 .. elev90，512-sample / 44.1 kHz 單聲道 WAV)
       https://sound.media.mit.edu/resources/KEMAR.html
輸出 : p4_local_dac/main/brir_data.bin  (20-bit 區塊浮點，格式見 brir_data.h)

與 S3 版 (generate_hrir_profiles.py) 的差異：
  1. 直達音拆成「最小相位 HRIR + 每耳到達時間 (TOA)」，由裝置端重組，因此可即時調整頭圍 (ITD 縮放)。
  2. 擴散場均衡以真正的球面立體角加權 (每個仰角環除以該環的方位角數量)。
  3. 低頻 (<200 Hz) 直接以物理極限 0 dB 取代喇叭滾降區，不再需要執行期 IIR 低頻擱架。擴散場均衡以全頻段 0 dB 為基準，
     因此低頻與中頻等量；19 kHz 以上量測資料不可用，維持 19 kHz 的數值。
  4. 可選的音色校正：左右耳套用同一條增益曲線，保留 ILD / ITD，只壓低整體頻譜染色。
  5. 另外收錄 S3 版的三種 224-tap 算法 (直達音濾波)，與 P4 版 Profile 共用房間模型，供實機切換比較。
  6. 早期反射由鏡像聲源法計算，每一道反射都用「它自己入射方向」的 KEMAR 實測 HRTF 濾波，再逐聲道修正反射與直達音相加的染色。
  7. 天花板聲道 (7.1.4) 有自己的直達音與前 10.7 ms 的反射。
  8. Over-Ear (耳罩式耳機專用)：聲音會再經過聆聽者自己的耳廓，因此不直接使用 KEMAR 的耳廓細節，並另存一組早期反射
       - 以「正前方」為基準：前方音色維持平坦，側、後、高處只加上「與正前方的頻譜差異」，分得出前後與高低
       - 反射只留 ITD 與平滑的 ILD
       - 前方直達音在 7 kHz 做凹陷 (這個頻帶愈強，聲音聽起來愈高)
       - 反射改為 200 Hz 高通、部分散射，直達 / 殘響比與殘響時間重新設定
  9. 左右喇叭合成的中間聲音另作音色修正 (執行期 center_eq.c，這裡只計算參數)，S3 的三種算法除外。

用法:
  python3 tools/generate_brir_p4.py --kemar-dir <full 解壓目錄> --out p4_local_dac/main/brir_data.bin
"""
import argparse
import math
import re
import struct
import wave
from pathlib import Path

import numpy as np

import generate_hrir_profiles as s3      # S3 版的算法

FS_SRC = 44100
RATES = (44100, 48000)
N_FFT = 8192

DIRECT_TAPS = 384           # 直達音最小相位 HRIR 長度
ER_TAPS = 1536              # 早期反射長度 (12 x 128 樣本分割)
BFP_BLOCK = 16          # 區塊浮點每個區塊的取樣數 (見 brir_data.h)
HF_HOLD = 19000.0           # KEMAR 量測資料可用的最高頻率
DIRECT_PREDELAY = 32.0      # 直達音基準延遲 (樣本)，需大於分數延遲濾波器半長 + 最大提前量

# 聲道順序與引擎一致 (方位角順時針為正 = 右方)。5.1 使用前 5 個；7.1 以側環繞 / 後環繞取代 SL、SR
# 第三欄為喇叭與左右牆的最小距離 (m)：側環繞太貼牆會產生明顯的梳狀濾波
CHANNELS = [("FL", -30.0, 0.1), ("FR", 30.0, 0.1), ("FC", 0.0, 0.1), ("SL", -110.0, 0.1), ("SR", 110.0, 0.1),
            ("SL7", -90.0, 0.6), ("SR7", 90.0, 0.6), ("BL7", -135.0, 0.6), ("BR7", 135.0, 0.6)]
N_REF = 5       # 響度與房間能量以 5.1 的五個聲道為基準，兩種模式音量一致

# (名稱, 耳廓, 音色校正強度 0=完全保留實測頻譜 .. 1=雙耳能量和完全平坦)
PROFILES = [
    ("Natural", "L", 0.50),
    ("Music", "L", 0.90),
    ("Measured", "L", 0.00),
    ("LargeEar", "R", 0.50),
]

# 耳罩式耳機用：前方喇叭 ±22 度 (30 度在耳機上容易聽成在兩側)，天花板反射減弱 (低頻, 高頻)，避免把聲音往上拉
OVER_EAR_NAME = "Over-Ear"          # 排在 S3 算法之後
OVER_EAR_CHANNELS = [(n, math.copysign(22.0, a) if n in ("FL", "FR") else a, w) for n, a, w in CHANNELS]
OVER_EAR_CEILING = (0.38, 0.24)

# 天花板聲道：(名稱, 方位角, 與牆的最小距離)，仰角取 KEMAR 有量測的 40 度 (7.1.4 建議 30 ~ 55 度)
TOPS = [("TFL", -45.0, 0.3), ("TFR", 45.0, 0.3), ("TBL", -135.0, 0.3), ("TBR", 135.0, 0.3)]
TOP_EL = 40.0
TOP_ER_TAPS = 512
ER_SHAPE, TOP_ER_SHAPE = (ER_TAPS, 384), (TOP_ER_TAPS, 128)      # (長度, 結尾淡出)，單位為輸出樣本

OVER_EAR_DIP = (7000.0, 3.0, -6.0)      # 前方三聲道直達音的凹陷：頻率、Q、dB
OVER_EAR_ER_HP = 200.0                  # 反射與殘響的高通
FC_ER_GAIN = 0.7                        # 執行期中央聲道的反射固定乘以這個倍率
OVER_EAR_FC_ER = 1 / FC_ER_GAIN         # 這裡補回：太乾的正前方聲音會縮回頭內
# 房間：(RT60, 反射 / 直達 dB, 晚期殘響 / 直達 dB)，五個聲道的平均能量比
# 文獻：正前方聲音的直達 / 殘響比到 11 dB 左右就不再明確位於頭外；人聲偏好較乾
OVER_EAR_ROOMS = {"Studio": (0.25, -9.5, -14.0), "Cinema": (0.32, -7.5, -10.5), "Hall": (0.90, -6.5, -7.0)}

# S3 版的 224-tap 算法 (接在 PROFILES 之後，順序與 hrtf_profile_t 一致)；128-tap 的 DF+ / DF Raw 不收錄
S3_NAMES = ["HD Std", "HD Large", "Spherical"]
S3_COEFFS = Path(__file__).resolve().parent.parent / "std_local_dac/main/hrir_coeffs.h"
S3_LEAD = 8                 # 時間對齊後保留的前置樣本 (S3 濾波器不是最小相位，主峰前仍有少量能量)
# S3 執行期的低頻擱架 (alpha, boost)，直接併入濾波器
S3_SHELF = {0: (0.0204, 1.10), 1: (0.0204, 1.10)}

# level = (反射 / 直達, 晚期殘響 / 直達) dB，五個聲道平均
# 房間：尺寸 (寬x, 深y, 高z)、聆聽者位置、喇叭距離、六個表面的 (低頻, 高頻) 反射係數、RT60
# 聆聽者略為偏離中軸，避免左右完全對稱造成中置聲道雙耳訊號相同 (頭內效應)
ROOMS = [
    dict(name="Studio", size=(4.8, 6.0, 2.8), ear=(2.28, 2.45, 1.2), dist=2.0, rt60=0.20, level=(-8.6, -24.8),
         walls=dict(x0=(0.74, 0.55), x1=(0.76, 0.57), y0=(0.70, 0.45), y1=(0.72, 0.52), z0=(0.68, 0.38), z1=(0.66, 0.42))),
    dict(name="Cinema", size=(6.2, 8.4, 3.1), ear=(2.92, 3.40, 1.2), dist=2.9, rt60=0.36, level=(-4.7, -15.3),
         walls=dict(x0=(0.84, 0.68), x1=(0.82, 0.66), y0=(0.78, 0.58), y1=(0.82, 0.64), z0=(0.70, 0.42), z1=(0.74, 0.54))),
    dict(name="Hall", size=(13.0, 19.0, 7.5), ear=(6.20, 8.00, 1.3), dist=4.5, rt60=1.00, level=(-7.3, -14.3),
         walls=dict(x0=(0.90, 0.80), x1=(0.90, 0.80), y0=(0.88, 0.76), y1=(0.88, 0.76), z0=(0.80, 0.58), z1=(0.90, 0.80))),
]


# ---------------------------------------------------------------------------
# KEMAR 讀取與頻譜工具
# ---------------------------------------------------------------------------
def read_wav(path: Path) -> np.ndarray:
    with wave.open(str(path), "rb") as wf:
        assert wf.getnchannels() == 1 and wf.getsampwidth() == 2 and wf.getframerate() == FS_SRC
        return np.frombuffer(wf.readframes(wf.getnframes()), dtype="<i2").astype(np.float64) / 32768.0


def load_kemar(root: Path) -> dict:
    """{耳廓: {仰角: (方位角陣列 (度), HRIR 矩陣)}}；方位角依該耳檔名原始定義"""
    out = {}
    for ear in ("L", "R"):
        elevs = {}
        for d in sorted(p for p in root.iterdir() if p.is_dir() and p.name.startswith("elev")):
            el = int(d.name[4:])
            az, irs = [], []
            for f in sorted(d.glob(f"{ear}{el}e*a.wav")):
                az.append(float(f.name.split("e")[1][:3]))
                irs.append(read_wav(f))
            order = np.argsort(az)
            elevs[el] = (np.array(az)[order], np.array(irs)[order])
        assert len(elevs) == 14, f"KEMAR 仰角數量不符: {len(elevs)}"
        out[ear] = elevs
    return out


def smooth_oct(freqs: np.ndarray, power: np.ndarray, frac: float) -> np.ndarray:
    """1/frac 八度功率平滑 (累積和，O(N))"""
    c = np.concatenate([[0.0], np.cumsum(power)])
    r = 2.0 ** (0.5 / frac)
    lo = np.clip(np.searchsorted(freqs, freqs / r), 0, len(freqs) - 1)
    hi = np.clip(np.searchsorted(freqs, freqs * r), lo + 1, len(freqs))
    return (c[hi] - c[lo]) / (hi - lo)


def min_phase(mag: np.ndarray) -> np.ndarray:
    """實數振幅頻譜 (rfft 格式) -> 最小相位複數頻譜"""
    n = (len(mag) - 1) * 2
    logm = np.log(np.maximum(mag, 1e-5))
    cep = np.fft.irfft(logm, n)
    win = np.zeros(n)
    win[0] = win[n // 2] = 1.0
    win[1:n // 2] = 2.0
    return np.exp(np.fft.rfft(cep * win))


def toa_samples(h: np.ndarray, h_min: np.ndarray) -> float:
    """實測 HRIR 與其最小相位版本的互相關峰值 (拋物線內插) = 該耳到達時間"""
    up = 8
    n = 2048
    H, M = np.fft.rfft(h, n), np.fft.rfft(h_min, n)
    f = np.fft.rfftfreq(n, 1.0 / FS_SRC)
    band = (f > 200) & (f < 6000)
    X = np.zeros(n * up // 2 + 1, dtype=complex)
    X[:len(H)] = H * np.conj(M) * band
    x = np.fft.irfft(X, n * up)[: 256 * up]
    i = int(np.argmax(x))
    if 0 < i < len(x) - 1:
        a, b, c = x[i - 1], x[i], x[i + 1]
        return (i + 0.5 * (a - c) / (a - 2 * b + c)) / up
    return i / up


class HrtfSet:
    """單一耳廓的擴散場均衡 HRTF；右耳由鏡像方位角取得，確保左右嚴格對稱"""

    def __init__(self, elevs: dict, pinna: str):
        self.pinna = pinna
        self.freqs = np.fft.rfftfreq(N_FFT, 1.0 / FS_SRC)
        f = self.freqs

        # 1. 球面立體角加權擴散場平均 (每環權重 = 該環球面帶面積 / 環上量測點數)
        acc, wsum = np.zeros(len(f)), 0.0
        self.grid = {}
        for el, (az, irs) in elevs.items():
            lo = max(-90.0, el - 5.0) if el > -40 else -90.0   # -40 度以下沒有量測，併入最低環
            hi = min(90.0, el + 5.0)
            area = math.sin(math.radians(hi)) - math.sin(math.radians(lo))
            mags = np.abs(np.fft.rfft(irs, N_FFT, axis=1))
            acc += area * np.mean(mags ** 2, axis=0)
            wsum += area
            self.grid[el] = dict(az=az, mag=mags, irs=irs)
        df = np.sqrt(smooth_oct(f, acc / wsum, 6.0))

        # 2. 擴散場反濾波：所有方向的平均能量在每個頻率都是 0 dB，因此低頻可以直接接到 0 dB。
        #    量測資料到 HF_HOLD 仍有約 30 dB 訊噪比；以上為取樣濾波器的衰減區，改為維持 HF_HOLD 的數值
        inv = 1.0 / np.maximum(df, 1e-3)
        hold = int(np.searchsorted(f, HF_HOLD))
        hf_w = np.clip((f - 13000.0) / 3000.0, 0, 1)            # 13 kHz 以上逐漸改用 1/3 八度平滑，避免量測雜訊

        # 3. 低頻以 0 dB 取代 (頭部遠小於波長，實測值只反映喇叭滾降)
        self.lf_w = np.clip((np.log2(np.maximum(f, 1.0)) - math.log2(120.0)) / math.log2(300.0 / 120.0), 0, 1)
        self.lf_w = 0.5 - 0.5 * np.cos(np.pi * self.lf_w)
        for el, g in self.grid.items():
            mag = g["mag"] * inv
            fine = np.array([np.sqrt(smooth_oct(f, m ** 2, 3.0)) for m in mag])
            mag = np.exp((1 - hf_w) * np.log(np.maximum(mag, 1e-5)) + hf_w * np.log(np.maximum(fine, 1e-5)))
            mag[:, hold:] = mag[:, hold:hold + 1]
            g["eq"] = np.exp(self.lf_w * np.log(np.maximum(mag, 1e-5)))
            toa = []
            for h, m in zip(g["irs"], g["mag"]):
                toa.append(toa_samples(h, np.fft.irfft(min_phase(m), N_FFT)[:512]))
            g["toa"] = np.array(toa)
            del g["irs"], g["mag"]

    def ear(self, az_deg: float, el_deg: float, ear: str):
        """回傳 (振幅頻譜, TOA)。az 為聽者座標 (右為正)；於相鄰方位角之間對 log 振幅與 TOA 線性內插"""
        # L 耳檔案：az=330 為左前 (近耳)；R 耳檔案：az=30 為右前 (近耳)
        a = az_deg if ear == self.pinna else -az_deg
        a %= 360.0
        el = int(np.clip(round(el_deg / 10.0) * 10, -40, 90))
        g = self.grid[el]
        n = len(g["az"])
        i1 = int(np.searchsorted(g["az"], a, side="right")) % n
        i0 = (i1 - 1) % n
        span = (g["az"][i1] - g["az"][i0]) % 360.0
        t = ((a - g["az"][i0]) % 360.0) / span if span > 0 else 0.0
        mag = np.exp((1 - t) * np.log(g["eq"][i0]) + t * np.log(g["eq"][i1]))
        return mag, (1 - t) * g["toa"][i0] + t * g["toa"][i1]

    def diffuse_coherence(self) -> np.ndarray:
        """擴散場雙耳相干度 (供晚期殘響雙耳去相關設計參考)"""
        num, pl, pr = 0.0, 0.0, 0.0
        for el, g in self.grid.items():
            w = math.cos(math.radians(el)) + 0.02
            for a in np.arange(0, 360, 10.0):
                ml, tl = self.ear(a, el, "L")
                mr, tr = self.ear(a, el, "R")
                ph = np.exp(-2j * np.pi * self.freqs * (tl - tr) / FS_SRC)
                num = num + w * ml * mr * ph
                pl, pr = pl + w * ml ** 2, pr + w * mr ** 2
        return smooth_oct(self.freqs, np.maximum(np.real(num / np.sqrt(pl * pr)), 0), 3.0)


class HeadOnlySet:
    """去掉耳廓細節的 HRTF：雙耳能量和完全平坦，只保留 ITD 與一個八度平滑的 ILD"""

    def __init__(self, base: HrtfSet):
        self.base, self.freqs, self.cache = base, base.freqs, {}

    def ear(self, az_deg: float, el_deg: float, ear: str):
        key = (round(az_deg, 2), round(el_deg, 1))
        if key not in self.cache:
            (ml, tl), (mr, tr) = (self.base.ear(az_deg, el_deg, e) for e in "LR")
            r = smooth_oct(self.freqs, ml ** 2, 1.0) / smooth_oct(self.freqs, mr ** 2, 1.0)
            self.cache[key] = {"L": (np.sqrt(2 * r / (1 + r)), tl), "R": (np.sqrt(2 / (1 + r)), tr)}
        return self.cache[key][ear]


class FrontRefSet:
    """以正前方為基準的 HRTF：前方 (±30 度) 雙耳能量和平坦；其他方向加上「KEMAR 該方向與正前方的頻譜差異」。
    耳罩式耳機的聲音已經過聆聽者自己的耳廓，再加上 KEMAR 的正前方頻譜只會重複染色；方向之間的差異才是需要補的線索"""
    # 數值以 Baumgartner 2014 矢狀面定位模型挑選：後方要聽得出在後方，但不往上飄
    STRENGTH = {"ear": 1.0, "top": 0.75}
    LIMIT = {"ear": (-8.0, 6.0), "top": (-6.0, 8.0)}         # dB
    UP_CUT = 0.3                                             # 耳朵高度的喇叭，「在上方」頻帶的增益減少的比例
    SMOOTH = 6.0                                             # 1/6 八度，接近聽覺頻寬；更寬會讓聲音縮回頭內

    def __init__(self, base: HrtfSet):
        self.base, self.freqs, self.cache = base, base.freqs, {}
        p = 0.0
        for az in range(-30, 31, 10):
            p = p + sum(base.ear(az, 0.0, e)[0] ** 2 for e in "LR")
        self.ref = smooth_oct(self.freqs, p / 14.0, self.SMOOTH)
        f = np.maximum(self.freqs, 1.0)
        self.up_band = 1 / (1 + (5200.0 / f) ** 12) / (1 + (f / 11000.0) ** 12)    # 聽起來「在上方」的頻帶
        self.weight = np.clip(np.log2(f / 250.0), 0, 1) * np.clip((16000.0 - f) / 4000.0, 0, 1)

    def ear(self, az_deg: float, el_deg: float, ear: str):
        key = (round(az_deg, 2), round(el_deg, 1))
        if key not in self.cache:
            f = self.freqs
            (ml, tl), (mr, tr) = (self.base.ear(az_deg, el_deg, e) for e in "LR")
            pl, pr = smooth_oct(f, ml ** 2, self.SMOOTH), smooth_oct(f, mr ** 2, self.SMOOTH)
            r = pl / pr
            kind = "top" if el_deg > 15 else "ear"
            d = self.STRENGTH[kind] * 10 * np.log10(np.maximum(0.5 * (pl + pr) / self.ref, 1e-4))
            lo, hi = self.LIMIT[kind]
            d = np.where(d > 0, hi * np.tanh(d / hi), lo * np.tanh(d / lo))            # 平順地限制在範圍內
            if kind == "ear":
                d = np.where(d > 0, d * (1 - self.UP_CUT * self.up_band), d)    # 減少「在上方」的線索
                front = np.clip((abs((az_deg + 180) % 360 - 180) - 30.0) / 40.0, 0, 1)  # 30 度以內平坦，70 度以上完整
                d = d * (0.5 - 0.5 * math.cos(math.pi * front))
            g = 10 ** (d * self.weight / 20)
            # 每個方向響度相同
            w = np.where((f >= 100) & (f <= 10000), 1 / np.maximum(f, 1.0), 0)
            g = g / math.sqrt(np.sum(g ** 2 * w) / np.sum(w))
            self.cache[key] = {"L": (g * np.sqrt(2 * r / (1 + r)), tl), "R": (g * np.sqrt(2 / (1 + r)), tr)}
        return self.cache[key][ear]


# ---------------------------------------------------------------------------
# 直達音
# ---------------------------------------------------------------------------
def low_itd(spec: np.ndarray, f: np.ndarray) -> float:
    """200 ~ 1000 Hz 的雙耳時間差 (秒，左耳較晚為正)；spec = L · conj(R)"""
    b = (f >= 200) & (f < 1000)
    t = np.linspace(-1.2e-3, 1.2e-3, 9601)
    return float(t[np.argmax(np.real(np.exp(2j * np.pi * t[:, None] * f[b]) * spec[b]).sum(axis=1))])


def raw_itd(elevs: dict, az_deg: float, el_deg: float) -> float:
    """KEMAR 左耳檔案與其鏡像直接量得的低頻時間差，方位角之間線性內插"""
    az, irs = elevs[int(el_deg)]
    f, n = np.fft.rfftfreq(N_FFT, 1.0 / FS_SRC), len(az)
    def at(i):
        return low_itd(np.fft.rfft(irs[i % n], N_FFT) * np.conj(np.fft.rfft(irs[-i % n], N_FFT)), f)
    x = (az_deg % 360.0) / (360.0 / n)                                  # 每環的方位角等距且從 0 開始
    i = int(math.floor(x))
    return (1 - (x - i)) * at(i) + (x - i) * at(i + 1)


def peak_mag(f: np.ndarray, hz: float, q: float, db: float) -> np.ndarray:
    """峰值濾波器的振幅"""
    A, x = 10 ** (db / 40), 1j * np.maximum(f, 1.0) / hz
    return np.abs((x * x + x * A / q + 1) / (x * x + x / (A * q) + 1))


def build_direct(hs, alpha: float, taps: int = DIRECT_TAPS, channels=CHANNELS, el_deg: float = 0.0, raw=None, dip=None):
    """回傳 (irs[ch][ear][taps] @44.1k 最小相位, toa[ch][ear] 秒，已扣除雙耳平均)"""
    f = hs.freqs
    fade = np.ones(taps)
    n_fade = 64
    fade[-n_fade:] = 0.5 + 0.5 * np.cos(np.linspace(0, np.pi, n_fade))
    irs = np.zeros((len(channels), 2, taps))
    toa = np.zeros((len(channels), 2))
    for c, (_, az, _) in enumerate(channels):
        ml, tl = hs.ear(az, el_deg, "L")
        mr, tr = hs.ear(az, el_deg, "R")
        # 音色校正：雙耳共用同一增益，ILD / ITD 不變
        e = np.sqrt(smooth_oct(f, 0.5 * (ml ** 2 + mr ** 2), 3.0))
        g = np.maximum(e, 0.5) ** -alpha                        # 凹陷最多補 6 dB：耳廓凹陷是方向線索，不能填平
        if dip and abs(az) <= 30:
            g = g * peak_mag(f, *dip)
        if raw is not None:                     # 最小相位濾波器本身已帶有一部分時間差，扣除後低頻時間差才與實測一致
            itd = (raw_itd(raw, az, el_deg) - low_itd(min_phase(ml * g) * np.conj(min_phase(mr * g)), f)) * FS_SRC
            tl, tr = 0.5 * itd, -0.5 * itd
        for ear, m in enumerate((ml, mr)):
            h = np.fft.irfft(min_phase(m * g), N_FFT)[:taps]
            irs[c, ear] = h * fade
        mean = 0.5 * (tl + tr)
        toa[c] = np.array([tl - mean, tr - mean]) / FS_SRC
    return irs, toa


# ---------------------------------------------------------------------------
# S3 版的 224-tap 算法
# ---------------------------------------------------------------------------
def s3_header_ir(profile: int, ch: str, ear: str) -> np.ndarray:
    """讀回 S3 韌體使用中的係數 (檔案內為時間反轉)"""
    m = re.search(rf"hrir_p{profile}_{ch}_{ear}\[[^\]]*\]\s*=\s*\{{([^}}]*)\}}", S3_COEFFS.read_text(encoding="utf-8"))
    return np.array([float(x) for x in re.findall(r"-?\d+\.\d+", m.group(1))])[::-1]


def build_s3(root: Path):
    """回傳與 build_direct 相同格式的三組 (irs, toa)；濾波器頻譜與相位維持 S3 原樣，只把 ITD 抽出來供頭圍調整"""
    raw = [dict() for _ in S3_NAMES]
    for name, az, _ in CHANNELS:
        a = int(round(az))
        # 左右耳都取自同一耳廓：左耳 = 聲源在 az，右耳 = 鏡像 -az (R 耳檔案的方位角相反)
        raw[0][name] = f"L0e{a % 360:03d}a.wav", f"L0e{-a % 360:03d}a.wav"
        raw[1][name] = f"R0e{-a % 360:03d}a.wav", f"R0e{a % 360:03d}a.wav"
        raw[2][name] = s3.synthesize_spherical_ultra_pair(az)
    for p, ear in ((0, "L"), (1, "R")):
        raw[p] = s3.build_ultra_kemar_profile(root, ear, [(k, v[0], v[1]) for k, v in raw[p].items()])

    out, worst = [], []
    for p, prof in enumerate(raw):
        irs, toa = np.zeros((len(CHANNELS), 2, DIRECT_TAPS)), np.zeros((len(CHANNELS), 2))
        scale = np.linalg.norm(s3_header_ir(p, "fc", "l")) / np.linalg.norm(prof["FC"][0])
        w = 0.0
        for c, (name, _, _) in enumerate(CHANNELS):
            for e in range(2):
                h = np.zeros(DIRECT_TAPS + 64)
                src = prof[name][e]
                h[:len(src)] = src
                if name.lower() in ("fl", "fr", "fc", "sl", "sr"):      # 與 S3 韌體係數逐點比對
                    ref = s3_header_ir(p, name.lower(), "lr"[e])
                    w = max(w, np.linalg.norm(h[:len(ref)] * scale - ref) / np.linalg.norm(ref))
                if p in S3_SHELF:
                    alpha, boost = S3_SHELF[p]
                    lp, y = 0.0, np.empty_like(h)
                    for i, v in enumerate(h):
                        lp += alpha * (v - lp)
                        y[i] = v + boost * lp
                    h = y
                H = np.fft.rfft(h, N_FFT)
                t = toa_samples(h, np.fft.irfft(min_phase(np.abs(H)), N_FFT)[:512])
                H = H * np.exp(2j * np.pi * np.fft.rfftfreq(N_FFT) * (t - S3_LEAD))
                x = np.fft.irfft(H, N_FFT)[:DIRECT_TAPS]
                x[-32:] *= 0.5 + 0.5 * np.cos(np.linspace(0, np.pi, 32))
                irs[c, e], toa[c, e] = x, t
            toa[c] = (toa[c] - toa[c].mean()) / FS_SRC
        worst.append(20 * math.log10(max(w, 1e-9)))
        out.append((irs, toa))
    print("[S3] 與 S3 韌體係數的最差誤差 (dB): " + " ".join(f"{n}={v:.0f}" for n, v in zip(S3_NAMES, worst)))
    assert max(worst) < -60, "S3 算法與韌體係數不一致"
    return out


# ---------------------------------------------------------------------------
# 鏡像聲源早期反射
# ---------------------------------------------------------------------------
def wall_gain(f: np.ndarray, lo_hi) -> np.ndarray:
    """表面反射係數：低頻 lo -> 高頻 hi 的平滑過渡 (中心 ~2 kHz)"""
    lo, hi = lo_hi
    s = 1.0 / (1.0 + (np.maximum(f, 1.0) / 2000.0) ** 1.5)
    return hi + (lo - hi) * s


def scattered(rng, nb: int, floor: bool):
    """一道鏡面反射拆成鏡面 + 散射成分 (總能量不變)。散射的反射比純鏡面的染色少、較容易聽成在頭外；
    地板反射面光滑，維持鏡面"""
    if floor:
        return [(1.0, 0.0, 0.0, 0.0)]
    n, spec, spread, late = (2, 0.6, 20.0, 0.0012) if nb == 1 else (3, 0.0, 35.0, 0.0025)
    out = [(math.sqrt(spec), 0.0, 0.0, 0.0)] if spec else []
    for k in range(n):
        out.append((math.sqrt((1 - spec) / n) * rng.choice((-1.0, 1.0)), rng.uniform(0.15, 1.0) * late,
                    rng.uniform(-spread, spread), rng.uniform(-spread, spread) * 0.7))
    return out


def build_er(hs, room: dict, taps_sec: float, seed: int, channels=CHANNELS, el_deg: float = 0.0, hp_hz: float = 130.0,
             scatter: bool = False):
    """回傳 er[ch][ear][N_FFT] @44.1k，時間 0 = 直達音到達時刻 (含 DIRECT_PREDELAY)"""
    f = hs.freqs
    c0 = 343.0
    rng = np.random.default_rng(seed)
    Lx, Ly, Lz = room["size"]
    ex, ey, ez = room["ear"]
    W = {k: wall_gain(f, v) for k, v in room["walls"].items()}
    hp = 1.0 / np.sqrt(1.0 + (hp_hz / np.maximum(f, 1.0)) ** 4)     # 低頻反射會讓低音混濁，預設 130 Hz 以下移除
    ce, se = math.cos(math.radians(el_deg)), math.sin(math.radians(el_deg))
    win_end = taps_sec
    out = np.zeros((len(channels), 2, N_FFT))
    order = 1 + int(math.ceil((win_end * c0 + room["dist"]) / (2 * min(Lx, Ly, Lz)))) + 1
    minph_cache = {}

    for ci, (_, az, wall) in enumerate(channels):
        r0 = min(room["dist"], (min(ex, Lx - ex) - wall) / max(ce * abs(math.sin(math.radians(az))), 1e-6))
        if se > 0:
            r0 = min(r0, (Lz - 0.1 - ez) / se)
        sx = ex + r0 * ce * math.sin(math.radians(az))
        sy = ey + r0 * ce * math.cos(math.radians(az))
        sz = ez + r0 * se
        assert 0.09 < sx < Lx - 0.09 and 0.09 < sy < Ly - 0.09, (room["name"], az, sx, sy)
        aim = np.array([ex - sx, ey - sy, ez - sz]) / r0
        spec = np.zeros((2, len(f)), dtype=complex)
        for nx in range(-order, order + 1):
            for px in (0, 1):
                X = 2 * nx * Lx + (sx if px == 0 else -sx)
                if abs(X - ex) > win_end * c0 + r0:
                    continue
                bx0, bx1 = abs(nx - px), abs(nx)
                for ny in range(-order, order + 1):
                    for py in (0, 1):
                        Y = 2 * ny * Ly + (sy if py == 0 else -sy)
                        if abs(Y - ey) > win_end * c0 + r0:
                            continue
                        by0, by1 = abs(ny - py), abs(ny)
                        for nz in range(-order, order + 1):
                            for pz in (0, 1):
                                Z = 2 * nz * Lz + (sz if pz == 0 else -sz)
                                bz0, bz1 = abs(nz - pz), abs(nz)
                                nb = bx0 + bx1 + by0 + by1 + bz0 + bz1
                                if nb == 0:
                                    continue
                                d = np.array([X - ex, Y - ey, Z - ez])
                                r = float(np.linalg.norm(d))
                                t = (r - r0) / c0
                                if t >= win_end or t <= 0:
                                    continue
                                # 高階反射加入時間擾動，模擬散射並避免規則顫動回音
                                if nb >= 2:
                                    t *= 1.0 + 0.035 * rng.uniform(-1, 1)
                                sign = 1.0 if nb < 3 else rng.choice((-1.0, 1.0))
                                g = (W["x0"] ** bx0 * W["x1"] ** bx1 * W["y0"] ** by0 *
                                     W["y1"] ** by1 * W["z0"] ** bz0 * W["z1"] ** bz1)
                                # 喇叭指向性：離軸角越大高頻越弱 (鏡像聲源的朝向同樣鏡射)
                                ax = aim * np.array([-1 if px else 1, -1 if py else 1, -1 if pz else 1])
                                cosang = float(np.dot(ax, -d / r))
                                off = 0.5 - 0.5 * cosang
                                g = g / (1.0 + off * (f / 3500.0) ** 1.2)
                                g = g * hp * (r0 / r)
                                azi = math.degrees(math.atan2(d[0], d[1]))
                                ele = math.degrees(math.asin(d[2] / r))
                                parts = [(1.0, 0.0, 0.0, 0.0)]          # (振幅, 延遲秒, 方位偏移, 仰角偏移)
                                if scatter:
                                    parts = scattered(rng, nb, bz0 > 0 and nb == 1)
                                for amp, dt, daz, dele in parts:
                                    key = (round((azi + daz) / 5.0) * 5, int(np.clip(round((ele + dele) / 10.0) * 10, -40, 90)))
                                    if key not in minph_cache:
                                        ml, tl = hs.ear(key[0], key[1], "L")
                                        mr, tr = hs.ear(key[0], key[1], "R")
                                        m = 0.5 * (tl + tr)
                                        minph_cache[key] = (min_phase(ml), tl - m, min_phase(mr), tr - m)
                                    hl, dl, hr, dr = minph_cache[key]
                                    base = (t + dt) * FS_SRC + DIRECT_PREDELAY
                                    gg = sign * amp * g
                                    spec[0] += gg * hl * np.exp(-2j * np.pi * f * (base + dl) / FS_SRC)
                                    spec[1] += gg * hr * np.exp(-2j * np.pi * f * (base + dr) / FS_SRC)
        out[ci, 0] = np.fft.irfft(spec[0], N_FFT)
        out[ci, 1] = np.fft.irfft(spec[1], N_FFT)
    return out


# ---------------------------------------------------------------------------
# 取樣率轉換與響度
# ---------------------------------------------------------------------------
def resample_ir(h: np.ndarray, fs_out: int, taps: int) -> np.ndarray:
    """頻域帶限重取樣；頻率響應不變，因此不需要再依取樣率調整增益"""
    n_in = h.shape[-1]
    if fs_out == FS_SRC:
        y = h
    else:
        n = 1 << int(math.ceil(math.log2(n_in * 2)))
        while (n * fs_out) % FS_SRC:           # 取 147/160 的整數倍長度，避免時間軸誤差
            n += 1
            n += (-n) % 147
        n_out = n * fs_out // FS_SRC
        H = np.fft.rfft(h, n, axis=-1)
        Y = np.zeros(h.shape[:-1] + (n_out // 2 + 1,), dtype=complex)
        k = min(H.shape[-1], Y.shape[-1])
        Y[..., :k] = H[..., :k]
        y = np.fft.irfft(Y, n_out, axis=-1)
    y = y[..., :taps]
    if y.shape[-1] < taps:
        y = np.pad(y, [(0, 0)] * (y.ndim - 1) + [(0, taps - y.shape[-1])])
    return y


def pink_power(h: np.ndarray, fs: int) -> float:
    """粉紅噪音加權平均功率 (100 Hz - 10 kHz)，兩耳平均"""
    f = np.fft.rfftfreq(N_FFT, 1.0 / fs)
    H = np.abs(np.fft.rfft(h, N_FFT, axis=-1)) ** 2
    band = (f >= 100) & (f <= 10000)
    w = np.where(band, 1.0 / np.maximum(f, 1.0), 0.0)
    return float(np.sum(H.mean(axis=0) * w) / np.sum(w))


def resample_direct(h: np.ndarray, fs_out: int) -> np.ndarray:
    """直達音 [ch][ear][taps]。最小相位 IR 從第 0 個取樣就開始，帶限重取樣的前緣會被切掉一點 (0 ~ 0.5 dB，兩耳不同)，
    因此逐條把音量補回與 44.1 kHz 相同"""
    y = resample_ir(h, fs_out, DIRECT_TAPS)
    if fs_out != FS_SRC:
        for i in np.ndindex(h.shape[:-1]):
            y[i] *= math.sqrt(pink_power(h[i][None], FS_SRC) / pink_power(y[i][None], fs_out))
    return y


def pack_bfp(x: np.ndarray) -> list:
    """區塊浮點：每 16 個取樣共用一個指數 (int8)，尾數各 20 bit。回傳每一列的位元組。"""
    y = x.astype("<f4").astype(np.float64).reshape(len(x), -1, BFP_BLOCK)
    peak = np.maximum(np.abs(y).max(axis=2, keepdims=True), 2.0 ** -100)
    exp = np.ceil(np.log2(peak * (1 + 2.0 ** -19))) - 19                # 尾數 = 取樣 / 2^exp，不超過 2^19 - 1
    m = np.round(y / 2.0 ** exp).astype(np.int64)
    assert np.abs(m).max() < 2 ** 19 and exp.min() >= -128 and exp.max() <= 127
    err = ((m * 2.0 ** exp - y) ** 2).sum((1, 2)) / (y ** 2).sum((1, 2))
    print(f"20-bit 區塊浮點：{len(x)} 條，最大誤差 {10 * math.log10(err.max()):.1f} dB")
    a, b = m[..., 0::2] & 0xFFFFF, m[..., 1::2] & 0xFFFFF
    w = a | (b << 20)                                                   # 兩個取樣佔 5 個位元組，小端序
    raw = np.stack([(w >> s) & 0xFF for s in range(0, 40, 8)], axis=-1).reshape(*w.shape[:2], -1)
    rows = np.concatenate([exp.astype(np.int64) & 0xFF, raw], axis=2).astype(np.uint8)
    return [r.tobytes() for r in rows]


def full_spectra(direct, toa, f):
    """直達音 (含到達時間) 的頻譜 [ch][ear]"""
    ph = np.exp(-2j * np.pi * f * (DIRECT_PREDELAY + toa[..., None] * FS_SRC) / FS_SRC)
    return np.fft.rfft(direct, N_FFT, axis=-1) * ph


def tune_low(d, r, f):
    """低頻只有少數幾道反射，和直達音反相時整段會凹下去，光調音量補不回來。
    以 1/6 八度節點上的增益與一條平滑的相位曲線 (兩耳相同) 修正反射，讓 80 ~ 1200 Hz 的總和接近「直達音加上平滑反射量」。
    d、r：直達音與反射的頻譜 [ear][f]，回傳複數增益 [f]"""
    n = int(np.searchsorted(f, 1700.0))
    x = np.log2(np.maximum(f[:n], 1.0))
    cf = np.log2(80.0) + np.arange(0, 24) / 6                               # 檢查用的 1/3 八度頻帶中心
    W = (np.abs(x - cf[:, None]) < 1 / 6).astype(float)
    W /= W.sum(1, keepdims=True)
    kg, kp = np.log2(70.0) + np.arange(0, 27) / 6, np.log2([60.0, 150.0, 300.0, 550.0, 1100.0])
    G = np.array([np.interp(x, kg, e) for e in np.eye(len(kg))])
    G[-1] *= np.clip((np.log2(1650.0) - x) * 6, 0, 1)                       # 1.6 kHz 以上交還給 tune_room
    Q = np.array([np.interp(x, kp, e) for e in np.eye(len(kp))])[:-1]       # 最後一點固定為 0
    dl, rl = d[:, :n], r[:, :n]
    D, A = np.abs(dl) ** 2 @ W.T, np.abs(rl) ** 2 @ W.T
    wide = np.exp(-0.5 * ((cf - cf[:, None]) / 0.8) ** 2)
    ratio = lambda a, b: 10 * np.log10(1 + (wide @ a) / (wide @ b))
    want = np.concatenate([ratio(A.sum(0), D.sum(0)), ratio(A[0], D[0]), ratio(A[1], D[1])])
    ear_w = np.repeat([1.0, 0.4, 0.4], len(cf))

    def curve(v):
        return 10 ** (v[:len(kg)] @ G / 20) * np.exp(1j * (v[len(kg):] @ Q))

    def residual(v):
        T = np.abs(dl + rl * curve(v)) ** 2 @ W.T
        t = 10 * np.log10(np.concatenate([T.sum(0) / D.sum(0), T[0] / D[0], T[1] / D[1]]))
        g = v[:len(kg)]
        return np.concatenate([(t - want) * ear_w, 0.08 * g, 0.12 * np.diff(g), 0.5 * np.maximum(g - 4, 0), 0.15 * np.diff(v[len(kg):])])

    best = None
    for th in np.linspace(-np.pi, np.pi, 12, endpoint=False):
        v, lam = np.concatenate([np.zeros(len(kg)), np.full(len(kp) - 1, th)]), 1.0
        e = residual(v)
        for _ in range(40):
            J = np.array([(residual(v + 1e-3 * u) - e) / 1e-3 for u in np.eye(len(v))]).T
            step = np.linalg.solve(J.T @ J + lam * np.eye(len(v)), -J.T @ e)
            new = residual(v + step)
            if new @ new < e @ e:
                v, e, lam = v + step, new, lam * 0.4
            else:
                lam *= 4
        if best is None or e @ e < best[0]:
            best = (e @ e, v)
    out = np.ones(len(f), dtype=complex)
    out[:n] = curve(best[1])
    return out


def tune_room(er, direct, toa, fs_f, taps: int, n_fade: int, target_db=None, fc_gain: float = 1.0):
    """反射：總量調到目標比例 (None = 不變)，並逐聲道修正 1/3 八度的染色 (1.6 kHz 以下見 tune_low)。
    反射與直達音相加後 T(g) = D + g·C + g²·A，每個頻率找出讓 T 最接近「直達音加上平滑反射量」的 g。
    taps、n_fade：輸出時 (48 kHz) 的長度與淡出，計算時先套用，結果才與實際播放一致"""
    f = fs_f
    d = full_spectra(direct, toa, f)
    n = min(len(er), N_REF)
    if target_db is not None:
        er = er * math.sqrt(10 ** (target_db / 10) * np.sum(direct[:n] ** 2) / np.sum(er[:n] ** 2))
    t = np.arange(N_FFT) * RATES[-1] / FS_SRC - (taps - n_fade)
    fade = np.where(t < n_fade, np.cos(np.pi / 2 * np.clip(t / n_fade, 0, 1)), 0.0)
    out, grid = np.zeros_like(er), 10 ** (np.linspace(-6, 5, 56) / 20)
    for c in range(len(er)):
        k = fc_gain if len(er) > 4 and c == 2 else 1.0                      # 執行期中央聲道反射的倍率
        r = k * np.fft.rfft(er[c], N_FFT, axis=-1)
        low = tune_low(d[c], np.fft.rfft(k * er[c] * fade, N_FFT, axis=-1), f)
        D = smooth_oct(f, (np.abs(d[c]) ** 2).sum(0), 3.0)
        A = smooth_oct(f, (np.abs(r) ** 2).sum(0), 3.0)
        C = smooth_oct(f, 2 * np.real(np.conj(d[c]) * r).sum(0), 3.0)
        want = 10 * np.log10(1 + smooth_oct(f, A, 0.5) / smooth_oct(f, D, 0.5))
        T = 10 * np.log10(np.maximum((D + grid[:, None] * C + grid[:, None] ** 2 * A) / D, 1e-3))
        cost = np.abs(T - want) + 0.08 * np.abs(20 * np.log10(grid))[:, None]
        g = np.exp(smooth_oct(f, np.log(grid[np.argmin(cost, axis=0)]) + 10, 4.0) - 10)
        g = 1 + (g - 1) * np.clip((9000.0 - f) / 3000.0, 0, 1) * np.clip((f - 1200.0) / 400.0, 0, 1)
        out[c] = np.fft.irfft(r * g * low / k, N_FFT, axis=-1)
        out[c, :, -N_FFT // 4:] = 0                                         # 相位曲線繞到結尾的少量能量
    return out


def fit_center(direct, toa, er, f):
    """左右喇叭同時播放相同內容時，相對於單一喇叭的音色差，用一個低頻擱架與一個峰值濾波器補償 (見 center_eq.h)"""
    h = full_spectra(direct, toa, f)[:2]
    if er is not None:
        h = h + np.fft.rfft(er[:2], N_FFT, axis=-1)
    cf = 80 * 2 ** (np.arange(0, 22) / 3)
    band = lambda p: np.array([10 * np.log10(p[(f >= c * 2 ** (-1 / 6)) & (f < c * 2 ** (1 / 6))].mean()) for c in cf])
    err = band((np.abs(h[0] + h[1]) ** 2).sum(0) / 2) - band((np.abs(h) ** 2).sum((0, 1)) / 2)
    rng, best = np.random.default_rng(1), None
    x = 1j * cf
    def corr(p):
        lo_hz, lo_db, hz, q, db = p
        G = 10 ** (db / 20)
        y = x / hz
        bp = (y / (q * math.sqrt(G))) / (y * y + y / (q * math.sqrt(G)) + 1)
        return 20 * np.log10(np.abs(1 + (10 ** (lo_db / 20) - 1) / (1 + x / lo_hz) + (G - 1) * bp))
    lo, hi = np.array([250, -4.0, 1200, 0.7, 0.0]), np.array([1200, 0.0, 3600, 2.5, 6.0])
    centre, width = (lo + hi) / 2, (hi - lo) / 2
    for step in range(12):
        for p in np.clip(centre + width * rng.uniform(-1, 1, (1500, 5)), lo, hi):
            v = err + corr(p)
            cost = np.sqrt(np.mean(v ** 2)) + 0.01 * (abs(p[1]) + abs(p[4]))
            if best is None or cost < best[0]:
                best = (cost, p)
        centre, width = best[1], width * 0.6
    v = err + corr(best[1])
    print(f"[中間聲音] 相對單一喇叭的誤差 {np.sqrt(np.mean(err ** 2)):.2f} -> {np.sqrt(np.mean(v ** 2)):.2f} dB；"
          "低頻 {:.0f} Hz {:+.1f} dB，峰值 {:.0f} Hz Q {:.2f} {:+.1f} dB".format(*best[1]))
    return best[1]


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--kemar-dir", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()

    kemar = load_kemar(args.kemar_dir)
    sets = {p: HrtfSet(kemar[p], p) for p in ("L", "R")}

    direct, toas, top_direct, top_toas = [], [], [], []
    head_only, front_ref = HeadOnlySet(sets["L"]), FrontRefSet(sets["L"])
    raw = kemar["L"]
    built = [build_direct(sets[pinna], alpha) for _, pinna, alpha in PROFILES] + build_s3(args.kemar_dir)
    built.append(build_direct(front_ref, 0.0, channels=OVER_EAR_CHANNELS, raw=raw, dip=OVER_EAR_DIP))
    names = [n for n, _, _ in PROFILES] + S3_NAMES + [OVER_EAR_NAME]
    er_set = [int(n == OVER_EAR_NAME) for n in names]       # 每個 Profile 使用哪一組早期反射
    # 天花板聲道：KEMAR 系列用各自的耳廓；S3 算法沒有高度資料，以 P4 版的濾波器代替；Over-Ear 以正前方為基準
    tops = [(sets[pinna], min(alpha, 0.5)) for _, pinna, alpha in PROFILES]
    tops += [(sets["L"], 0.5), (sets["R"], 0.5), (sets["L"], 0.5), (front_ref, 0.0)]
    for name, (irs, toa), (hs, alpha) in zip(names, built, tops):
        # 響度正規化：五個聲道的平均雙耳功率 = 1
        p = np.mean([pink_power(irs[c], FS_SRC) for c in range(N_REF)])
        irs /= math.sqrt(p)
        direct.append(irs)
        toas.append(toa)
        t_irs, t_toa = build_direct(hs, alpha, channels=TOPS, el_deg=TOP_EL, raw=raw)
        top_direct.append(t_irs / math.sqrt(np.mean([pink_power(x, FS_SRC) for x in t_irs])))
        top_toas.append(t_toa)
        itd = np.concatenate([toa[:, 1] - toa[:, 0], t_toa[:, 1] - t_toa[:, 0]]) * 1e6
        print(f"[profile {name:9s}] ITD(us) " + " ".join(f"{n}={v:+.0f}" for (n, *_), v in zip(CHANNELS + TOPS, itd)))
    over = names.index(OVER_EAR_NAME)

    ers, top_ers, room_info = [], [], []
    def soft_ceiling(room):
        lo, hi = room["walls"]["z1"]
        return dict(room, walls=dict(room["walls"], z1=(lo * OVER_EAR_CEILING[0], hi * OVER_EAR_CEILING[1])))
    er_jobs = [(0, sets["L"], i, room, CHANNELS) for i, room in enumerate(ROOMS)]
    er_jobs += [(1, head_only, i, soft_ceiling(room), OVER_EAR_CHANNELS) for i, room in enumerate(ROOMS)]
    for kind, hs, i, room, channels in er_jobs:
        opt = dict(hp_hz=OVER_EAR_ER_HP, scatter=True) if kind == 1 else {}
        # 多算 12 ms 供衰減斜率與晚期能量估計，輸出時再截斷
        er = build_er(hs, room, (ER_TAPS - 40) / max(RATES) + 0.012, seed=20 + i, channels=channels, **opt)
        top_er = build_er(hs, room, (TOP_ER_TAPS - 40) / min(RATES), seed=40 + i, channels=TOPS, el_deg=TOP_EL, **opt)
        if kind == 1:
            rt60, t_er, t_late = OVER_EAR_ROOMS[room["name"]]
            er = tune_room(er, direct[over], toas[over], hs.freqs, *ER_SHAPE, t_er)
            top_er = tune_room(top_er, top_direct[over], top_toas[over], hs.freqs, *TOP_ER_SHAPE, t_er)
            er[2] *= OVER_EAR_FC_ER
        else:                                           # 各 Profile 的低頻相同，以 Natural 為準
            rt60, (t_er, t_late) = room["rt60"], room["level"]
            k = 10 ** (t_er / 20) / math.sqrt(np.mean([pink_power(x[:, :4096], FS_SRC) for x in er[:N_REF]]))
            er = tune_room(er * k, direct[0], toas[0], hs.freqs, *ER_SHAPE, fc_gain=FC_ER_GAIN)
            top_er = tune_room(top_er * k, top_direct[0], top_toas[0], hs.freqs, *TOP_ER_SHAPE)
        e = [pink_power(er[c, :, :4096], FS_SRC) for c in range(len(CHANNELS))]
        print(f"[room {room['name']:7s}] 早期反射 / 直達 (dB): " +
              " ".join(f"{n}={10 * math.log10(v):+.1f}" for (n, *_), v in zip(CHANNELS, e)))
        ers.append(er)
        top_ers.append(top_er)
        # 晚期殘響起始能量密度 (每秒，已外插回 t=0，直達音能量 = 1)：由 16-26 ms 反射能量推算
        def density(t0, t1):
            a, b = int(DIRECT_PREDELAY + t0 * FS_SRC), int(DIRECT_PREDELAY + t1 * FS_SRC)
            return float(np.mean([np.sum(er[c, e2, a:b] ** 2) for c in range(N_REF) for e2 in range(2)]) / (t1 - t0))
        d1, d2 = density(0.012, 0.022), density(0.026, 0.036)
        slope = 6.0 * 0.014 / math.log10(d1 / d2) if d1 > d2 else float("inf")
        rt = rt60
        rho0 = density(0.016, 0.026) * 10 ** (6.0 * 0.021 / rt)
        tail = 10 ** (-6.0 * 0.028 / rt) * rt / 13.8155                # 28 ms 之後的能量 = rho0 x tail
        print(f"    晚期殘響設定與反射銜接差 {t_late - 10 * math.log10(rho0 * tail):+.1f} dB")
        rho0 = 10 ** (t_late / 10) / tail
        e_er = float(np.mean(e[:N_REF]))
        e_late = rho0 * tail
        room_info.append((rt, rho0, e_er, e_late, OVER_EAR_ER_HP if kind == 1 else 0.0))
        print(f"    鏡像聲源衰減 RT60 估計 {slope:.2f} s (設定 {rt} s)，晚期殘響 / 直達 {10 * math.log10(e_late):+.1f} dB")

    center = np.zeros((len(names), 5))
    center[:, 0], center[:, 2], center[:, 3] = 500.0, 2000.0, 1.0       # 增益 0 dB = 停用
    for i in [*range(len(PROFILES)), over]:                             # S3 算法維持原樣
        center[i] = fit_center(direct[i], toas[i], ers[er_set[i] * len(ROOMS)], sets["L"].freqs)

    coh = sets["L"].diffuse_coherence()
    f = sets["L"].freqs
    print("擴散場雙耳相干度: " + " ".join(f"{hz}Hz={coh[np.argmin(abs(f - hz))]:.2f}" for hz in (100, 200, 400, 700, 1000, 2000, 4000)))

    # ---- 輸出 ----
    hdr = struct.pack("<4sIIIIIIIIII", b"BRR4", len(RATES), len(names), len(ROOMS), len(CHANNELS),
                      DIRECT_TAPS, ER_TAPS, int(DIRECT_PREDELAY), max(er_set) + 1, len(TOPS), TOP_ER_TAPS)
    blob = [hdr, np.array(RATES, "<u4").tobytes(),
            np.array(er_set, "<u4").tobytes(),                         # [profile] 早期反射組別
            np.array(room_info, "<f4").tobytes(),                      # [set][room](rt60, rho0, e_er, e_late, hp_hz)
            np.array(center, "<f4").tobytes()]                         # [profile](lo_hz, lo_db, hi_hz, hi_q, hi_db)
    # 天花板聲道的編號接在一般聲道之後
    blob.append(np.concatenate([toas, top_toas], axis=1).astype("<f4").tobytes())       # [profile][ch][ear] 秒
    direct = np.concatenate([direct, top_direct], axis=1)
    # 直達音左右鏡像 (FL 左耳 = FR 右耳…)，相同的脈衝響應只存一份，另附索引表
    rows = [pack_bfp(np.stack([resample_direct(x, fs) for x in direct]).reshape(-1, DIRECT_TAPS)) for fs in RATES]
    unique, index = {}, []
    for key in zip(*rows):
        index.append(unique.setdefault(key, len(unique)))
    blob.append(struct.pack("<I", len(unique)))
    blob.append(np.array(index, "<u2").tobytes())                      # [profile][ch][ear] -> 第幾條
    for r in range(len(RATES)):
        blob.append(b"".join(key[r] for key in unique))                # [條][taps]
    print(f"直達音 {len(index)} 條，去除重複後 {len(unique)} 條")
    for group, (taps, n_fade) in ((ers, ER_SHAPE), (top_ers, TOP_ER_SHAPE)):     # 先一般聲道，再天花板聲道
        for fs in RATES:
            rs = []
            for er in group:
                x = resample_ir(er[:, :, :4096], fs, taps)
                # 直達音基準延遲以「樣本」計，44.1k 與 48k 的反射起點差異 (<0.05 ms) 可忽略
                fade = np.ones(taps)
                fade[-n_fade:] = np.cos(np.linspace(0, np.pi / 2, n_fade))      # 與晚期殘響等功率交接
                rs.append(x * fade)
            blob.append(b"".join(pack_bfp(np.stack(rs).reshape(-1, taps))))     # [set][room][ch][ear][taps]
    data = b"".join(blob)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(data)
    print(f"寫入 {args.out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
