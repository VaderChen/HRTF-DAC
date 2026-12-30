#!/usr/bin/env python3
"""檢查 main/ui_screen.c 的配色：文字對比 (WCAG)、聲道色彼此的色差，以及紅綠色覺障礙下的色差。

用法：python3 p4_local_dac/test_host/check_themes.py
"""
import math
import re
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "main/ui_screen.c"
FIELDS = "bg card track text muted accent on_accent out top warn hot ready fault".split()
# Machado 等人 (2009) 的紅色盲、綠色盲模擬，作用於線性 RGB
CVD = [[(.152286, 1.052583, -.204868), (.114503, .786281, .099216), (-.003882, -.048116, 1.051998)],
       [(.367322, .860646, -.227968), (.280085, .672501, .047413), (-.011820, .042940, .968881)]]
CONTRAST = [("text", "bg card track", 7), ("muted", "bg card", 4.5), ("muted", "track", 4), ("accent out top on_accent", None, 4.5), ("warn hot", "card", 3), ("ready fault", "bg", 3)]
IDENTITY = [("accent", "out"), ("accent", "top"), ("out", "top")]


def rgb(v):
    c = [(v >> s & 255) / 255 for s in (16, 8, 0)]
    return [x / 12.92 if x <= .04045 else ((x + .055) / 1.055) ** 2.4 for x in c]


def contrast(a, b):
    lum = sorted(sum(x * k for x, k in zip(rgb(v), (.2126, .7152, .0722))) for v in (a, b))
    return (lum[1] + .05) / (lum[0] + .05)


def oklab(c):
    r, g, b = c
    l, m, s = (max(x, 0) ** (1 / 3) for x in (.4122214708 * r + .5363325363 * g + .0514459929 * b,
                                              .2119034982 * r + .6806995451 * g + .1073969566 * b,
                                              .0883024619 * r + .2817188376 * g + .6299787005 * b))
    return (.2104542553 * l + .7936177850 * m - .0040720468 * s, 1.9779984951 * l - 2.4285922050 * m + .4505937099 * s,
            .0259040371 * l + .7825200627 * m - .8057 * s)


def diff(a, b, sim=None):
    def lab(v):
        c = rgb(v)
        return oklab([min(max(sum(x * y for x, y in zip(row, c)), 0), 1) for row in sim] if sim else c)
    return 100 * math.dist(lab(a), lab(b))


def main():
    block = re.search(r"s_themes\[\] = \{\n(.*?)\n\};", SRC.read_text(encoding="utf-8"), re.S).group(1)
    bad = 0
    for row in block.splitlines():
        t = dict(zip(FIELDS, (int(x, 16) for x in re.findall(r"0x[0-9A-F]{6}", row))))
        assert len(t) == len(FIELDS), row
        checks = []
        for fgs, bgs, low in CONTRAST:
            for fg in fgs.split():
                for bg in bgs.split() if bgs else ["accent" if fg == "on_accent" else "card"]:
                    checks.append((f"對比 {fg}/{bg}", contrast(t[fg], t[bg]), low))
        for a, b in IDENTITY:
            checks += [(f"色差 {a}-{b}", diff(t[a], t[b]), 15), (f"色覺障礙 {a}-{b}", min(diff(t[a], t[b], m) for m in CVD), 8)]
        for s in ("warn", "hot"):
            checks += [(f"色差 {s}-{k}", diff(t[s], t[k]), 15) for k in ("accent", "out", "top")]
        checks += [("色差 ready-fault", diff(t["ready"], t["fault"]), 15), ("色覺障礙 ready-fault", min(diff(t["ready"], t["fault"], m) for m in CVD), 6)]     # 旁邊的文字也會說明狀態
        checks.append(("色差 warn-hot", diff(t["warn"], t["hot"]), 12))
        failed = [f"{n} {v:.1f} < {low}" for n, v, low in checks if v < low]
        bad += len(failed)
        text = min(v for n, v, _ in checks if n.startswith("對比 text"))
        print(row.split("//")[1].strip(), f"| 文字對比至少 {text:.1f} |", "; ".join(failed) or f"{len(checks)} 項通過")
    return bad > 0


if __name__ == "__main__":
    sys.exit(main())
