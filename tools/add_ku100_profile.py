#!/usr/bin/env python3
"""
把 Neumann KU100 假人頭的 HRTF 加到 brir_data.bin 的最後，成為第 6 個 Profile (HRTF_PROFILE_KU100)

輸入 : SADIE II 資料庫 D1 (KU100) 的 48 kHz / 24-bit SOFA 檔，Apache License 2.0，Copyright 2018, University of York
       https://zenodo.org/records/12092466  (D1_HRIR_SOFA.zip 內的 D1_48K_24bit_256tap_FIR_SOFA.sofa)
       以及 generate_brir_p4.py 產生的 brir_data.bin
輸出 : 同一個 brir_data.bin。原有 Profile 的資料原樣保留；已經加過 KU100 時，先移除舊的再加入

處理方式與 Natural 相同 (擴散場均衡、最小相位 + 到達時間、一半的音色校正)，差別只在量測資料：
  - 直達音、早期反射與天花板聲道都用 KU100，房間尺寸、殘響時間與音量和 Natural 一樣
  - 左右耳取平均後鏡像，確保左右嚴格對稱
  - 到達時間依低頻實測的雙耳時間差修正，再整體縮放到與 Natural 相同的頭圍 (KU100 的頭較大)，
    「頭圍」設定在兩者之間才有相同的意義

用法 (需要 numpy 與 h5py):
  python3 tools/add_ku100_profile.py --sofa <D1_48K_24bit_256tap_FIR_SOFA.sofa> --bin p4_local_dac/main/brir_data.bin
"""
import argparse
import math
import struct
from pathlib import Path

import h5py
import numpy as np

import generate_brir_p4 as g

NAME = "KU100"
BASE_PROFILES = len(g.PROFILES) + 1       # generate_brir_p4.py 產生的 Profile 數量
NATURAL = [n for n, _, _ in g.PROFILES].index("Natural")
BASE_SETS = 2                                               # 以及早期反射組數
ALPHA = 0.5                                                 # 音色校正強度，同 Natural
AZ_STEP = 5                                                 # 使用的方位角間隔 (度)


# ---------------------------------------------------------------------------
# KU100 量測資料
# ---------------------------------------------------------------------------
class Ku100Set:
    """擴散場均衡的 KU100 HRTF，介面同 generate_brir_p4.HrtfSet"""

    def __init__(self, path: Path):
        with h5py.File(path, "r") as h:
            text = lambda k: h.attrs[k].decode() if isinstance(h.attrs[k], bytes) else str(h.attrs[k])
            assert text("SOFAConventions") == "SimpleFreeFieldHRIR" and text("DatabaseName") == "SADIE II" and text("ListenerShortName") == "D1", \
                "不是 SADIE II D1 (KU100) 的 HRIR"
            assert "Apache License, Version 2.0" in text("License")
            fs, pos, irs = float(h["Data.SamplingRate"][0]), h["SourcePosition"][:], h["Data.IR"][:]
            assert h["ReceiverPosition"][0, 1, 0] > 0 and not h["Data.Delay"][:].any()          # 第 0 個接收點是左耳
        self.freqs = f = np.fft.rfftfreq(g.N_FFT, 1.0 / g.FS_SRC)
        dtft = np.exp(-2j * np.pi * np.arange(irs.shape[2])[:, None] * f / fs)                  # 直接換到 44.1 kHz 的頻率格點

        self.els = np.unique(np.round(pos[:, 1], 1))
        self.az = np.arange(0, 360, AZ_STEP)
        # [仰角][方位角 (右為正)]：左耳與鏡像右耳的振幅取對數平均
        mags, toas, self.asym = [], [], []
        edges = np.radians(np.concatenate([[-90], (self.els[1:] + self.els[:-1]) / 2, [90]]))
        area = np.diff(np.sin(edges))
        for el in self.els:
            ring = np.flatnonzero(np.abs(pos[:, 1] - el) < 0.06)
            def pick(a):                                                                        # SOFA 的方位角以左為正
                d = np.abs((pos[ring, 0] + a + 180) % 360 - 180)
                assert len(ring) == 1 or d.min() < 0.05, (el, a)
                return ring[int(np.argmin(d))]
            H = np.array([[irs[pick(a), 0] @ dtft, irs[pick(-a), 1] @ dtft] for a in self.az])
            m = np.abs(H)
            toas.append([np.mean([g.toa_samples(np.fft.irfft(x, g.N_FFT)[:512], np.fft.irfft(g.min_phase(np.abs(x)), g.N_FFT)[:512]) for x in p]) for p in H])
            mags.append(np.exp(np.log(np.maximum(m, 1e-5)).mean(axis=1)))
            self.asym.append(20 * np.log10(np.maximum(m[:, 0], 1e-5) / np.maximum(m[:, 1], 1e-5)))
        mags, self.toa = np.array(mags), np.array(toas)
        self._irs, self._pos, self._dtft = irs, pos, dtft
        self.head = 1.0                                                                         # 雙耳時間差的縮放倍率

        # 以下與 HrtfSet 相同：球面加權的擴散場均衡、13 kHz 以上改用 1/3 八度平滑、19 kHz 以上維持定值、低頻接到 0 dB
        df = np.sqrt(g.smooth_oct(f, np.tensordot(area, (mags ** 2).mean(axis=1), 1) / area.sum(), 6.0))
        inv = 1.0 / np.maximum(df, 1e-3)
        hold = int(np.searchsorted(f, g.HF_HOLD))
        hf_w = np.clip((f - 13000.0) / 3000.0, 0, 1)
        lf_w = np.clip((np.log2(np.maximum(f, 1.0)) - math.log2(120.0)) / math.log2(300.0 / 120.0), 0, 1)
        lf_w = 0.5 - 0.5 * np.cos(np.pi * lf_w)
        self.log = np.zeros_like(mags)
        for i, j in np.ndindex(mags.shape[:2]):
            m = mags[i, j] * inv
            fine = np.sqrt(g.smooth_oct(f, m ** 2, 3.0))
            x = (1 - hf_w) * np.log(np.maximum(m, 1e-5)) + hf_w * np.log(np.maximum(fine, 1e-5))
            x[hold:] = x[hold]
            self.log[i, j] = lf_w * x

    def ear(self, az_deg: float, el_deg: float, ear: str):
        """回傳 (振幅頻譜, TOA)。az 右為正；仰角與方位角之間對 log 振幅與 TOA 雙線性內插"""
        a = (az_deg if ear == "L" else -az_deg) % 360.0 / AZ_STEP
        j, n = int(a), len(self.az)
        v = a - j
        e = float(np.clip(el_deg, self.els[0], self.els[-1]))
        i = min(int(np.searchsorted(self.els, e, side="right")) - 1, len(self.els) - 2)
        u = (e - self.els[i]) / (self.els[i + 1] - self.els[i])
        w = [(i, j % n, (1 - u) * (1 - v)), (i, (j + 1) % n, (1 - u) * v), (i + 1, j % n, u * (1 - v)), (i + 1, (j + 1) % n, u * v)]
        return np.exp(sum(k * self.log[p, q] for p, q, k in w if k)), self.head * sum(k * self.toa[p, q] for p, q, k in w if k)

    def low_itd(self, az_deg: float, el_deg: float) -> float:
        """200 ~ 1000 Hz 實測的雙耳時間差 (秒，左耳較晚為正)，左右兩側取平均；仰角之間線性內插"""
        def at(el, a):
            ring = np.flatnonzero(np.abs(self._pos[:, 1] - el) < 0.06)
            k = ring[int(np.argmin(np.abs((self._pos[ring, 0] + a + 180) % 360 - 180)))]
            H = self._irs[k] @ self._dtft
            return g.low_itd(H[0] * np.conj(H[1]), self.freqs)
        i = min(int(np.searchsorted(self.els, el_deg, side="right")) - 1, len(self.els) - 2)
        u = (el_deg - self.els[i]) / (self.els[i + 1] - self.els[i])
        return self.head * sum(k * 0.5 * (at(e, az_deg) - at(e, -az_deg)) for e, k in ((self.els[i], 1 - u), (self.els[i + 1], u)) if k)


def build_direct(hs: Ku100Set, channels, el_deg: float):
    """直達音。最小相位濾波器本身帶有一部分時間差，扣除後低頻時間差才與實測一致 (同 Over-Ear 的作法)"""
    irs, toa = g.build_direct(hs, ALPHA, channels=channels, el_deg=el_deg)
    for c, (_, az, _) in enumerate(channels):
        H = np.fft.rfft(irs[c], g.N_FFT, axis=-1)
        itd = hs.low_itd(az, el_deg) - g.low_itd(H[0] * np.conj(H[1]), hs.freqs)
        toa[c] = 0.5 * itd, -0.5 * itd
    return irs, toa


# ---------------------------------------------------------------------------
# brir_data.bin 的拆解與組合 (格式見 generate_brir_p4.py 的輸出段與 brir_data.h)
# ---------------------------------------------------------------------------
def unpack_bfp(row: bytes) -> np.ndarray:
    """g.pack_bfp 的反運算 (一條)"""
    b = np.frombuffer(row, np.uint8).reshape(-1, 41)
    w = b[:, 1:].reshape(len(b), -1, 5).astype(np.int64) @ (1 << np.arange(0, 40, 8))
    m = np.stack([w & 0xFFFFF, w >> 20], axis=-1).reshape(len(b), -1)
    return ((m ^ 0x80000) - 0x80000).reshape(-1) * np.repeat(2.0 ** b[:, 0].astype(np.int8), g.BFP_BLOCK)


class Blob:
    def __init__(self, data: bytes):
        magic, *h = struct.unpack_from("<4s10I", data)
        assert magic == b"BRR4"
        self.n_rates, self.n_prof, self.n_rooms, self.n_ch, self.d_taps, self.er_taps, self.predelay, self.n_sets, self.n_top, self.top_taps = h
        self.pos, self.data = 44, data
        n_all = self.n_ch + self.n_top
        packed = lambda taps: taps // g.BFP_BLOCK * 41
        self.rates = self.take(4 * self.n_rates)
        self.er_set = [self.take(4) for _ in range(self.n_prof)]
        self.rooms = [self.take(20 * self.n_rooms) for _ in range(self.n_sets)]
        self.center = [self.take(20) for _ in range(self.n_prof)]
        self.toa = [self.take(8 * n_all) for _ in range(self.n_prof)]
        n_direct = struct.unpack("<I", self.take(4))[0]
        self.index = [list(struct.unpack(f"<{2 * n_all}H", self.take(4 * n_all))) for _ in range(self.n_prof)]
        self.direct = [[self.take(packed(self.d_taps)) for _ in range(n_direct)] for _ in range(self.n_rates)]
        self.er = [[self.take(self.n_rooms * self.n_ch * 2 * packed(self.er_taps)) for _ in range(self.n_sets)] for _ in range(self.n_rates)]
        self.er_top = [[self.take(self.n_rooms * self.n_top * 2 * packed(self.top_taps)) for _ in range(self.n_sets)] for _ in range(self.n_rates)]
        assert self.pos == len(data), "檔案長度不符"

    def take(self, n: int) -> bytes:
        self.pos += n
        return self.data[self.pos - n:self.pos]

    def low_itd(self, prof: int, f: np.ndarray) -> np.ndarray:
        """某個 Profile 各聲道直達音 (含到達時間) 的低頻雙耳時間差 (秒)，取 44.1 kHz 的資料"""
        out = []
        for c, toa in enumerate(np.frombuffer(self.toa[prof], "<f4").reshape(-1, 2)):
            H = [np.fft.rfft(unpack_bfp(self.direct[0][self.index[prof][2 * c + e]]), g.N_FFT) for e in (0, 1)]
            out.append(g.low_itd(H[0] * np.conj(H[1]) * np.exp(-2j * np.pi * f * (toa[0] - toa[1])), f))
        return np.array(out)

    def truncate(self, n_prof: int, n_sets: int) -> None:
        """只保留前 n_prof 個 Profile 與前 n_sets 組反射"""
        self.n_prof, self.n_sets = n_prof, n_sets
        for k in ("er_set", "center", "toa", "index"):
            del getattr(self, k)[n_prof:]
        del self.rooms[n_sets:]
        n = max(max(i) for i in self.index) + 1
        for r in range(self.n_rates):
            del self.direct[r][n:], self.er[r][n_sets:], self.er_top[r][n_sets:]
        assert max(struct.unpack("<I", x)[0] for x in self.er_set) < n_sets

    def pack(self) -> bytes:
        hdr = struct.pack("<4s10I", b"BRR4", self.n_rates, self.n_prof, self.n_rooms, self.n_ch, self.d_taps, self.er_taps,
                          self.predelay, self.n_sets, self.n_top, self.top_taps)
        join = b"".join
        return join([hdr, self.rates, *self.er_set, *self.rooms, *self.center, *self.toa, struct.pack("<I", len(self.direct[0])),
                     *(np.array(i, "<u2").tobytes() for i in self.index), *map(join, self.direct), *map(join, self.er), *map(join, self.er_top)])


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--sofa", type=Path, required=True)
    ap.add_argument("--bin", type=Path, required=True)
    args = ap.parse_args()

    old = args.bin.read_bytes()
    blob = Blob(old)
    assert blob.pack() == old
    assert (blob.n_prof, blob.n_sets) in ((BASE_PROFILES, BASE_SETS), (BASE_PROFILES + 1, BASE_SETS + 1)), "不是預期的 brir_data.bin"
    assert (blob.n_ch, blob.n_top, blob.d_taps, blob.er_taps, blob.top_taps) == (len(g.CHANNELS), len(g.TOPS), g.DIRECT_TAPS, g.ER_TAPS, g.TOP_ER_TAPS)
    assert blob.rates == np.array(g.RATES, "<u4").tobytes() and blob.predelay == int(g.DIRECT_PREDELAY)
    blob.truncate(BASE_PROFILES, BASE_SETS)

    hs = Ku100Set(args.sofa)
    f = hs.freqs
    asym = np.array(hs.asym)[:, :, (f > 200) & (f < 8000)]
    print(f"左右耳差異 (200 Hz ~ 8 kHz) RMS {np.sqrt(np.mean(asym ** 2)):.1f} dB")

    # 頭圍：所有聲道的低頻時間差，以最小平方對齊 Natural
    ref = blob.low_itd(NATURAL, f)
    own = np.array([hs.low_itd(az, el) for el, chs in ((0.0, g.CHANNELS), (g.TOP_EL, g.TOPS)) for _, az, _ in chs])
    hs.head = float(own @ ref / (own @ own))
    print(f"雙耳時間差縮放 {hs.head:.3f}，對齊後與 Natural 最大相差 {np.abs(own * hs.head - ref).max() * 1e6:.0f} us")

    # 直達音：響度正規化與 generate_brir_p4.py 相同
    direct, toa = build_direct(hs, g.CHANNELS, 0.0)
    direct /= math.sqrt(np.mean([g.pink_power(direct[c], g.FS_SRC) for c in range(g.N_REF)]))
    top, top_toa = build_direct(hs, g.TOPS, g.TOP_EL)
    top /= math.sqrt(np.mean([g.pink_power(x, g.FS_SRC) for x in top]))
    all_toa = np.concatenate([toa, top_toa])
    print(f"[profile {NAME}] 到達時間差 (us) " + " ".join(f"{n}={v:+.0f}" for (n, *_), v in zip(g.CHANNELS + g.TOPS, (all_toa[:, 1] - all_toa[:, 0]) * 1e6)))

    # 早期反射：房間、亂數種子與音量和第 0 組 (Natural 等) 相同，只換成 KU100 的濾波
    ers, tops, info = [], [], []
    for i, room in enumerate(g.ROOMS):
        t_er, t_late = room["level"]
        er = g.build_er(hs, room, (g.ER_TAPS - 40) / max(g.RATES) + 0.012, seed=20 + i)
        top_er = g.build_er(hs, room, (g.TOP_ER_TAPS - 40) / min(g.RATES), seed=40 + i, channels=g.TOPS, el_deg=g.TOP_EL)
        k = 10 ** (t_er / 20) / math.sqrt(np.mean([g.pink_power(x[:, :4096], g.FS_SRC) for x in er[:g.N_REF]]))
        er = g.tune_room(er * k, direct, toa, f, *g.ER_SHAPE, fc_gain=g.FC_ER_GAIN)
        top_er = g.tune_room(top_er * k, top, top_toa, f, *g.TOP_ER_SHAPE)
        e = [g.pink_power(er[c, :, :4096], g.FS_SRC) for c in range(len(g.CHANNELS))]
        print(f"[room {room['name']:7s}] 早期反射 / 直達 (dB): " + " ".join(f"{n}={10 * math.log10(v):+.1f}" for (n, *_), v in zip(g.CHANNELS, e)))
        tail = 10 ** (-6.0 * 0.028 / room["rt60"]) * room["rt60"] / 13.8155
        rho0 = 10 ** (t_late / 10) / tail
        info.append((room["rt60"], rho0, float(np.mean(e[:g.N_REF])), rho0 * tail, 0.0))
        ers.append(er)
        tops.append(top_er)

    # 加到最後
    blob.er_set.append(struct.pack("<I", blob.n_sets))
    blob.rooms.append(np.array(info, "<f4").tobytes())
    blob.center.append(np.array(g.fit_center(direct, toa, ers[0], f), "<f4").tobytes())
    blob.toa.append(all_toa.astype("<f4").tobytes())
    rows = [g.pack_bfp(g.resample_direct(np.concatenate([direct, top]), fs).reshape(-1, g.DIRECT_TAPS)) for fs in g.RATES]
    unique, index, first = {}, [], len(blob.direct[0])
    for key in zip(*rows):
        index.append(first + unique.setdefault(key, len(unique)))
    blob.index.append(index)
    for r, fs in enumerate(g.RATES):
        blob.direct[r] += [key[r] for key in unique]
        for dst, group, (taps, n_fade) in ((blob.er, ers, g.ER_SHAPE), (blob.er_top, tops, g.TOP_ER_SHAPE)):
            fade = np.ones(taps)
            fade[-n_fade:] = np.cos(np.linspace(0, np.pi / 2, n_fade))
            x = np.stack([g.resample_ir(er[:, :, :4096], fs, taps) * fade for er in group])
            dst[r].append(b"".join(g.pack_bfp(x.reshape(-1, taps))))
    blob.n_prof, blob.n_sets = blob.n_prof + 1, blob.n_sets + 1

    data = blob.pack()
    args.bin.write_bytes(data)
    print(f"寫入 {args.bin} ({len(old)} -> {len(data)} bytes)")


if __name__ == "__main__":
    main()
