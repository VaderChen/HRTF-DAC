#!/usr/bin/env python3
"""
ESP32-P4 版 (p4_local_dac) 雙耳房間脈衝響應 (BRIR) 資料產生器

輸入 : MIT KEMAR full.zip 解壓縮目錄 (elev-40 .. elev90，512-sample / 44.1 kHz 單聲道 WAV)
       https://sound.media.mit.edu/resources/KEMAR.html
輸出 : p4_local_dac/main/brir_data.bin  (float32 little-endian，格式見 brir_data.h)

與 S3 版 (generate_hrir_profiles.py) 的差異：
  1. 直達音拆成「最小相位 HRIR + 每耳到達時間 (TOA)」，由裝置端重組，因此可即時調整頭圍 (ITD 縮放)。
  2. 擴散場均衡以真正的球面立體角加權 (每個仰角環除以該環的方位角數量)。
  3. 低頻 (<200 Hz) 直接以物理極限 0 dB 取代喇叭滾降區，不再需要執行期 IIR 低頻擱架。
  4. 可選的音色校正：左右耳套用同一條增益曲線，保留 ILD / ITD，只壓低整體頻譜染色。
  5. 另外收錄 S3 版的三種 224-tap 算法 (直達音濾波)，與 P4 版 Profile 共用房間模型，供實機切換比較。
  6. 早期反射由鏡像聲源法計算，每一道反射都用「它自己入射方向」的 KEMAR 實測 HRTF 濾波。
  7. Over-Ear (耳罩式耳機)：聲音會再經過聆聽者自己的耳廓，因此去掉 KEMAR 的耳廓細節，只留 ITD 與平滑的 ILD，
     直達音與早期反射都使用這種 HRTF，並另存一組早期反射。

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

# S3 版的 224-tap 算法 (接在 PROFILES 之後，順序與 hrtf_profile_t 一致)；128-tap 的 DF+ / DF Raw 不收錄
S3_NAMES = ["HD Std", "HD Large", "Spherical"]
S3_COEFFS = Path(__file__).resolve().parent.parent / "std_local_dac/main/hrir_coeffs.h"
S3_LEAD = 8                 # 時間對齊後保留的前置樣本 (S3 濾波器不是最小相位，主峰前仍有少量能量)
# S3 執行期的低頻擱架 (alpha, boost)，直接併入濾波器
S3_SHELF = {0: (0.0204, 1.10), 1: (0.0204, 1.10)}

# 房間：尺寸 (寬x, 深y, 高z)、聆聽者位置、喇叭距離、六個表面的 (低頻, 高頻) 反射係數、RT60
# 聆聽者略為偏離中軸，避免左右完全對稱造成中置聲道雙耳訊號相同 (頭內效應)
ROOMS = [
    dict(name="Studio", size=(4.8, 6.0, 2.8), ear=(2.28, 2.45, 1.2), dist=2.0, rt60=0.20,
         walls=dict(x0=(0.74, 0.55), x1=(0.76, 0.57), y0=(0.70, 0.45), y1=(0.72, 0.52), z0=(0.68, 0.38), z1=(0.66, 0.42))),
    dict(name="Cinema", size=(6.2, 8.4, 3.1), ear=(2.92, 3.40, 1.2), dist=2.9, rt60=0.36,
         walls=dict(x0=(0.84, 0.68), x1=(0.82, 0.66), y0=(0.78, 0.58), y1=(0.82, 0.64), z0=(0.70, 0.42), z1=(0.74, 0.54))),
    dict(name="Hall", size=(13.0, 19.0, 7.5), ear=(6.20, 8.00, 1.3), dist=4.5, rt60=1.00,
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
        df /= np.mean(df[(f >= 400) & (f <= 1200)])

        # 2. 擴散場反濾波：高頻 >14 kHz 正則化，避免放大量測底噪
        reg = 0.10 + 0.55 * np.clip((f - 14000.0) / 5000.0, 0, 1) ** 2
        inv = df / (df ** 2 + reg ** 2)
        inv /= np.mean(inv[(f >= 500) & (f <= 1000)])

        # 3. 低頻以 0 dB 取代 (頭部遠小於波長，實測值只反映喇叭滾降)
        self.lf_w = np.clip((np.log2(np.maximum(f, 1.0)) - math.log2(120.0)) / math.log2(300.0 / 120.0), 0, 1)
        self.lf_w = 0.5 - 0.5 * np.cos(np.pi * self.lf_w)
        for el, g in self.grid.items():
            mag = g["mag"] * inv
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


# ---------------------------------------------------------------------------
# 直達音
# ---------------------------------------------------------------------------
def build_direct(hs, alpha: float, taps: int = DIRECT_TAPS, channels=CHANNELS):
    """回傳 (irs[ch][ear][taps] @44.1k 最小相位, toa[ch][ear] 秒，已扣除雙耳平均)"""
    f = hs.freqs
    fade = np.ones(taps)
    n_fade = 64
    fade[-n_fade:] = 0.5 + 0.5 * np.cos(np.linspace(0, np.pi, n_fade))
    irs = np.zeros((len(channels), 2, taps))
    toa = np.zeros((len(channels), 2))
    for c, (_, az, _) in enumerate(channels):
        ml, tl = hs.ear(az, 0.0, "L")
        mr, tr = hs.ear(az, 0.0, "R")
        # 音色校正：雙耳共用同一增益，ILD / ITD 不變 (低頻與高頻端逐漸停用)
        e = np.sqrt(smooth_oct(f, 0.5 * (ml ** 2 + mr ** 2), 3.0))
        w = np.clip((16000.0 - f) / 3000.0, 0, 1)
        g = np.maximum(e, 0.18) ** (-alpha * w)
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


def build_er(hs, room: dict, taps_sec: float, seed: int, channels=CHANNELS):
    """回傳 er[ch][ear][N_FFT] @44.1k，時間 0 = 直達音到達時刻 (含 DIRECT_PREDELAY)"""
    f = hs.freqs
    c0 = 343.0
    rng = np.random.default_rng(seed)
    Lx, Ly, Lz = room["size"]
    ex, ey, ez = room["ear"]
    W = {k: wall_gain(f, v) for k, v in room["walls"].items()}
    hp = 1.0 / np.sqrt(1.0 + (130.0 / np.maximum(f, 1.0)) ** 4)     # 低頻反射會讓低音混濁，130 Hz 以下移除
    win_end = taps_sec
    out = np.zeros((len(channels), 2, N_FFT))
    order = 1 + int(math.ceil((win_end * c0 + room["dist"]) / (2 * min(Lx, Ly, Lz)))) + 1
    minph_cache = {}

    for ci, (_, az, wall) in enumerate(channels):
        r0 = min(room["dist"], (min(ex, Lx - ex) - wall) / max(abs(math.sin(math.radians(az))), 1e-6))
        sx = ex + r0 * math.sin(math.radians(az))
        sy = ey + r0 * math.cos(math.radians(az))
        sz = ez
        assert 0.09 < sx < Lx - 0.09 and 0.09 < sy < Ly - 0.09, (room["name"], az, sx, sy)
        aim = np.array([ex - sx, ey - sy, 0.0]) / r0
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
                                key = (round(azi / 5.0) * 5, int(np.clip(round(ele / 10.0) * 10, -40, 90)))
                                if key not in minph_cache:
                                    ml, tl = hs.ear(key[0], key[1], "L")
                                    mr, tr = hs.ear(key[0], key[1], "R")
                                    m = 0.5 * (tl + tr)
                                    minph_cache[key] = (min_phase(ml), tl - m, min_phase(mr), tr - m)
                                hl, dl, hr, dr = minph_cache[key]
                                base = t * FS_SRC + DIRECT_PREDELAY
                                gg = sign * g
                                spec[0] += gg * hl * np.exp(-2j * np.pi * f * (base + dl) / FS_SRC)
                                spec[1] += gg * hr * np.exp(-2j * np.pi * f * (base + dr) / FS_SRC)
        out[ci, 0] = np.fft.irfft(spec[0], N_FFT)
        out[ci, 1] = np.fft.irfft(spec[1], N_FFT)
    return out


# ---------------------------------------------------------------------------
# 取樣率轉換與響度
# ---------------------------------------------------------------------------
def resample_ir(h: np.ndarray, fs_out: int, taps: int) -> np.ndarray:
    """頻域帶限重取樣；IR 增益保持 DC 響應不變"""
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


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--kemar-dir", type=Path, required=True)
    ap.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()

    kemar = load_kemar(args.kemar_dir)
    sets = {p: HrtfSet(kemar[p], p) for p in ("L", "R")}

    direct, toas = [], []
    head_only = HeadOnlySet(sets["L"])
    built = [build_direct(sets[pinna], alpha) for _, pinna, alpha in PROFILES] + build_s3(args.kemar_dir)
    built.append(build_direct(head_only, 0.0, channels=OVER_EAR_CHANNELS))
    names = [n for n, _, _ in PROFILES] + S3_NAMES + [OVER_EAR_NAME]
    er_set = [int(n == OVER_EAR_NAME) for n in names]                  # 每個 Profile 使用哪一組早期反射
    for name, (irs, toa) in zip(names, built):
        # 響度正規化：五個聲道的平均雙耳功率 = 1
        p = np.mean([pink_power(irs[c], FS_SRC) for c in range(N_REF)])
        irs /= math.sqrt(p)
        direct.append(irs)
        toas.append(toa)
        itd = (toa[:, 1] - toa[:, 0]) * 1e6
        print(f"[profile {name:9s}] ITD(us) " + " ".join(f"{n}={v:+.0f}" for (n, *_), v in zip(CHANNELS, itd)))

    ers, room_info = [], []
    def soft_ceiling(room):
        lo, hi = room["walls"]["z1"]
        return dict(room, walls=dict(room["walls"], z1=(lo * OVER_EAR_CEILING[0], hi * OVER_EAR_CEILING[1])))
    er_jobs = [(sets["L"], i, room, CHANNELS) for i, room in enumerate(ROOMS)]
    er_jobs += [(head_only, i, soft_ceiling(room), OVER_EAR_CHANNELS) for i, room in enumerate(ROOMS)]
    for hs, i, room, channels in er_jobs:
        # 多算 12 ms 供衰減斜率與晚期能量估計，輸出時再截斷
        er = build_er(hs, room, (ER_TAPS - 40) / max(RATES) + 0.012, seed=20 + i, channels=channels)
        e = [pink_power(er[c, :, :4096], FS_SRC) for c in range(len(CHANNELS))]
        print(f"[room {room['name']:7s}] 早期反射 / 直達 (dB): " +
              " ".join(f"{n}={10 * math.log10(v):+.1f}" for (n, *_), v in zip(CHANNELS, e)))
        ers.append(er)
        # 晚期殘響起始能量密度 (每秒，已外插回 t=0，直達音能量 = 1)：由 16-26 ms 反射能量推算
        def density(t0, t1):
            a, b = int(DIRECT_PREDELAY + t0 * FS_SRC), int(DIRECT_PREDELAY + t1 * FS_SRC)
            return float(np.mean([np.sum(er[c, e2, a:b] ** 2) for c in range(N_REF) for e2 in range(2)]) / (t1 - t0))
        d1, d2 = density(0.012, 0.022), density(0.026, 0.036)
        slope = 6.0 * 0.014 / math.log10(d1 / d2) if d1 > d2 else float("inf")
        rho0 = density(0.016, 0.026) * 10 ** (6.0 * 0.021 / room["rt60"])
        e_er = float(np.mean(e[:N_REF]))
        e_late = rho0 * 10 ** (-6.0 * 0.028 / room["rt60"]) * room["rt60"] / 13.8155
        room_info.append((room["rt60"], rho0, e_er, e_late))
        print(f"    鏡像聲源衰減 RT60 估計 {slope:.2f} s (設定 {room['rt60']} s)，晚期殘響 / 直達 {10 * math.log10(e_late):+.1f} dB")

    coh = sets["L"].diffuse_coherence()
    f = sets["L"].freqs
    print("擴散場雙耳相干度: " + " ".join(f"{hz}Hz={coh[np.argmin(abs(f - hz))]:.2f}" for hz in (100, 200, 400, 700, 1000, 2000, 4000)))

    # ---- 輸出 ----
    hdr = struct.pack("<4sIIIIIIII", b"BRR2", len(RATES), len(names), len(ROOMS), len(CHANNELS),
                      DIRECT_TAPS, ER_TAPS, int(DIRECT_PREDELAY), max(er_set) + 1)
    blob = [hdr, np.array(RATES, "<u4").tobytes(),
            np.array(er_set, "<u4").tobytes(),                         # [profile] 早期反射組別
            np.array(room_info, "<f4").tobytes()]                      # [set][room](rt60, rho0, e_er, e_late)
    blob.append(np.array(toas, "<f4").tobytes())                       # [profile][ch][ear] 秒
    for fs in RATES:
        d = np.stack([resample_ir(x, fs, DIRECT_TAPS) * (FS_SRC / fs) for x in direct])
        blob.append(d.astype("<f4").tobytes())                         # [profile][ch][ear][taps]
    for fs in RATES:
        rs = []
        for er in ers:
            x = resample_ir(er[:, :, :4096], fs, ER_TAPS) * (FS_SRC / fs)
            # 直達音基準延遲以「樣本」計，44.1k 與 48k 的反射起點差異 (<0.05 ms) 可忽略
            n_fade = 384
            fade = np.ones(ER_TAPS)
            fade[-n_fade:] = np.cos(np.linspace(0, np.pi / 2, n_fade))  # 與晚期殘響等功率交接
            rs.append(x * fade)
        blob.append(np.stack(rs).astype("<f4").tobytes())              # [set][room][ch][ear][taps]
    data = b"".join(blob)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(data)
    print(f"寫入 {args.out} ({len(data)} bytes)")


if __name__ == "__main__":
    main()
