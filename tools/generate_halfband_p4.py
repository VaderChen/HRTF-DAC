#!/usr/bin/env python3
"""產生 p4_local_dac/main/rate_conv_coef.h：×2 升頻 / 降頻用的半頻帶濾波器係數。

半頻帶濾波器除了中央的 0.5，每隔一個係數為零，且左右對稱，因此只存一半的非零係數 (已乘 2，總和為 1)。
  H1：原始頻寬的第一級，通帶到 0.4535 fs (44.1 kHz 時為 20 kHz)，阻帶 -130 dB
  H2、H3：訊號已經升頻過，鏡像離通帶很遠，可以短很多
用法：python3 tools/generate_halfband_p4.py   (需要 numpy、scipy)
"""
import os
import numpy as np
from scipy.signal import remez

SPECS = (("H1", 88, 20 / 88.2), ("H2", 16, 20 / 88.2 / 2), ("H3", 8, 22 / 88.2 / 4))   # 名稱、非零係數個數、通帶 (對輸出取樣率)


def half_band(nonzero, fp):
    g = remez(nonzero, [0, 2 * fp], [1], fs=1.0, maxiter=400, grid_density=64)          # 半速率的單頻帶設計
    g = 0.5 * (g + g[::-1])
    return g / g.sum()


def response(g):
    n = 2 * len(g) - 1
    h = np.zeros(n)
    h[::2] = g / 2
    h[n // 2] = 0.5
    f = np.arange(1 << 16) / (1 << 17)
    return f, np.abs(np.fft.rfft(h, 1 << 17))[: 1 << 16]


out = ["#pragma once", "", "// 由 tools/generate_halfband_p4.py 產生，請勿手動修改", ""]
for name, k, fp in SPECS:
    g = half_band(k, fp).astype(np.float32).astype(float)
    f, h = response(g)
    ripple, stop = 20 * np.log10(np.abs(h[f <= fp] - 1).max() + 1), 20 * np.log10(h[f >= 0.5 - fp].max())
    print(f"{name}: {2 * k - 1} taps, ripple {ripple:.5f} dB, stop {stop:.1f} dB")
    out.append(f"// {2 * k - 1} taps：通帶漣波 {ripple:.5f} dB，阻帶 {stop:.0f} dB")
    out.append(f"static const float s_{name.lower()}[{k // 2}] = {{")
    c = [f"{v:.9e}f" for v in g[: k // 2]]
    out += ["    " + ", ".join(c[i : i + 6]) + "," for i in range(0, len(c), 6)]
    out += ["};", ""]
path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "p4_local_dac", "main", "rate_conv_coef.h")
open(path, "w").write("\n".join(out[:-1]) + "\n")
