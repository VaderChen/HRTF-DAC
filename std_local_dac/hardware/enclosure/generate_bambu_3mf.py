#!/usr/bin/env python3
"""
拓竹 Bambu Studio (.3mf) 外殼生成器 — std_local_dac 專用
=========================================================
不依賴 OpenSCAD 或任何外部 CAD 套件，使用精確非均勻正交網格演算法 (Exact Orthogonal Grid)
生成 100% 封閉水密 (Watertight 2-Manifold)、零破面、零重疊三角形的雙件式外殼：
  - Object 1: Base (底座：含 Nano ESP32 USB-C 開孔、PCM5102A 3.5mm 開孔、內部導軌與四角 M3 螺絲柱)
  - Object 2: Lid  (頂蓋：倒扣平貼熱床免支撐，含 0.96" OLED 視窗、定位卡緣與 OLED M2 固定柱)

直接將產出的 std_local_dac_enclosure_bambu.3mf 拖入拓竹 Bambu Studio 即可切片列印！
"""

from __future__ import annotations

import zipfile
from pathlib import Path
import numpy as np

# 外殼尺寸 (單位: mm)
W = 74.0
D = 56.0
H_BASE = 22.0
H_LID = 2.4
WALL = 2.4
FLOOR = 2.4
LIP_H = 3.2
TOL = 0.3


def build_manifold_mesh(
    add_boxes: list[tuple[float, float, float, float, float, float]],
    sub_boxes: list[tuple[float, float, float, float, float, float]],
) -> tuple[list[tuple[float, float, float]], list[tuple[int, int, int]]]:
    """
    透過所有方塊的精確座標分割點建立非均勻 3D 網格，
    並僅在「實體 ↔ 空氣」交界面輸出朝外法向量的三角形，數學上保證 100% 水密無破面。
    """
    xs_set, ys_set, zs_set = set(), set(), set()
    for b in add_boxes + sub_boxes:
        xs_set.update([round(b[0], 4), round(b[1], 4)])
        ys_set.update([round(b[2], 4), round(b[3], 4)])
        zs_set.update([round(b[4], 4), round(b[5], 4)])

    xs = np.array(sorted(xs_set), dtype=np.float64)
    ys = np.array(sorted(ys_set), dtype=np.float64)
    zs = np.array(sorted(zs_set), dtype=np.float64)

    nx, ny, nz = len(xs) - 1, len(ys) - 1, len(zs) - 1
    cx = 0.5 * (xs[:-1] + xs[1:])
    cy = 0.5 * (ys[:-1] + ys[1:])
    cz = 0.5 * (zs[:-1] + zs[1:])

    # 建立 3D 布林體素陣列
    grid = np.zeros((nx, ny, nz), dtype=bool)
    for x0, x1, y0, y1, z0, z1 in add_boxes:
        mx = (cx >= x0) & (cx <= x1)
        my = (cy >= y0) & (cy <= y1)
        mz = (cz >= z0) & (cz <= z1)
        grid[np.ix_(mx, my, mz)] = True

    for x0, x1, y0, y1, z0, z1 in sub_boxes:
        mx = (cx >= x0) & (cx <= x1)
        my = (cy >= y0) & (cy <= y1)
        mz = (cz >= z0) & (cz <= z1)
        grid[np.ix_(mx, my, mz)] = False

    # 頂點去重映射與三角形收集
    vert_map: dict[tuple[int, int, int], int] = {}
    verts: list[tuple[float, float, float]] = []
    tris: list[tuple[int, int, int]] = []

    def vid(ix: int, iy: int, iz: int) -> int:
        key = (ix, iy, iz)
        v = vert_map.get(key)
        if v is None:
            v = len(verts)
            vert_map[key] = v
            verts.append((float(xs[ix]), float(ys[iy]), float(zs[iz])))
        return v

    def add_quad(p0: tuple[int, int, int], p1: tuple[int, int, int],
                 p2: tuple[int, int, int], p3: tuple[int, int, int]) -> None:
        v0, v1, v2, v3 = vid(*p0), vid(*p1), vid(*p2), vid(*p3)
        tris.append((v0, v1, v2))
        tris.append((v0, v2, v3))

    # 掃描 6 個方向的實體交界面 (右手定則確保法向量朝外)
    for ix in range(nx):
        for iy in range(ny):
            for iz in range(nz):
                if not grid[ix, iy, iz]:
                    continue
                # -X face (normal -X)
                if ix == 0 or not grid[ix - 1, iy, iz]:
                    add_quad((ix, iy, iz), (ix, iy, iz + 1), (ix, iy + 1, iz + 1), (ix, iy + 1, iz))
                # +X face (normal +X)
                if ix == nx - 1 or not grid[ix + 1, iy, iz]:
                    add_quad((ix + 1, iy, iz), (ix + 1, iy + 1, iz), (ix + 1, iy + 1, iz + 1), (ix + 1, iy, iz + 1))
                # -Y face (normal -Y)
                if iy == 0 or not grid[ix, iy - 1, iz]:
                    add_quad((ix, iy, iz), (ix + 1, iy, iz), (ix + 1, iy, iz + 1), (ix, iy, iz + 1))
                # +Y face (normal +Y)
                if iy == ny - 1 or not grid[ix, iy + 1, iz]:
                    add_quad((ix, iy + 1, iz), (ix, iy + 1, iz + 1), (ix + 1, iy + 1, iz + 1), (ix + 1, iy + 1, iz))
                # -Z face (normal -Z)
                if iz == 0 or not grid[ix, iy, iz - 1]:
                    add_quad((ix, iy, iz), (ix, iy + 1, iz), (ix + 1, iy + 1, iz), (ix + 1, iy, iz))
                # +Z face (normal +Z)
                if iz == nz - 1 or not grid[ix, iy, iz + 1]:
                    add_quad((ix, iy, iz + 1), (ix + 1, iy, iz + 1), (ix + 1, iy + 1, iz + 1), (ix, iy + 1, iz + 1))

    return verts, tris


def verify_watertight(tris: list[tuple[int, int, int]]) -> None:
    """驗證每條有向邊都有完全對應的反向邊，確保 100% 封閉流形 (Bambu Studio 零錯誤)。"""
    edges: dict[tuple[int, int], int] = {}
    for a, b, c in tris:
        for u, v in ((a, b), (b, c), (c, a)):
            edges[(u, v)] = edges.get((u, v), 0) + 1
    for (u, v), cnt in edges.items():
        if cnt != 1 or edges.get((v, u), 0) != 1:
            raise RuntimeError(f"Non-manifold edge detected: ({u}, {v}) count={cnt}")


def make_base_geometry():
    add = [
        # 主外殼盒體
        (0.0, W, 0.0, D, 0.0, H_BASE),
    ]
    sub = [
        # 挖空內部空間
        (WALL, W - WALL, WALL, D - WALL, FLOOR, H_BASE),
        # 左側 USB-C 開孔 (Nano ESP32)
        (0.0, WALL, 10.5, 21.5, 4.4, 11.2),
        # 右側 3.5mm 耳機孔 (PCM5102A)
        (W - WALL, W, 35.0, 45.0, 4.4, 12.6),
        # 後側兩道散熱微縫
        (16.0, 32.0, D - WALL, D, 13.0, 15.0),
        (42.0, 58.0, D - WALL, D, 13.0, 15.0),
    ]

    # 先取得空殼後再加入內部結構？
    # 因為我們演算法是先全部 add 再全部 sub，為讓內部導軌與螺絲柱不被內腔 sub 挖掉，
    # 我們分兩階段：或者直接改寫為精確的「加牆壁 + 地板 + 導軌 + 螺絲柱」!
    add_exact = [
        # 底板
        (0.0, W, 0.0, D, 0.0, FLOOR),
        # 四面外牆
        (0.0, WALL, 0.0, D, FLOOR, H_BASE),              # 左牆
        (W - WALL, W, 0.0, D, FLOOR, H_BASE),            # 右牆
        (WALL, W - WALL, 0.0, WALL, FLOOR, H_BASE),      # 前牆
        (WALL, W - WALL, D - WALL, D, FLOOR, H_BASE),    # 後牆
        # Nano ESP32 內部雙導軌與尾端擋塊
        (WALL, WALL + 46.0, 6.5, 8.5, FLOOR, FLOOR + 2.4),
        (WALL, WALL + 46.0, 23.5, 25.5, FLOOR, FLOOR + 2.4),
        (WALL + 46.0, WALL + 48.0, 6.5, 25.5, FLOOR, FLOOR + 4.0),
        # PCM5102A DAC 內部雙導軌
        (W - WALL - 33.0, W - WALL, 31.0, 33.0, FLOOR, FLOOR + 2.4),
        (W - WALL - 33.0, W - WALL, 47.0, 49.0, FLOOR, FLOOR + 2.4),
    ]

    # 四角 M3 螺絲柱 (高 H_BASE - LIP_H = 18.8mm)
    boss_z1 = H_BASE - LIP_H
    boss_holes = []
    for bx in (WALL, W - WALL - 6.0):
        for by in (WALL, D - WALL - 6.0):
            add_exact.append((bx, bx + 6.0, by, by + 6.0, FLOOR, boss_z1))
            # 2.8 x 2.8 mm 方形自攻螺絲導孔 (列印精度比圓孔更穩，適合 M3 螺絲)
            boss_holes.append((bx + 1.6, bx + 4.4, by + 1.6, by + 4.4, FLOOR + 2.0, boss_z1))

    sub_exact = [
        # 左側 USB-C 開孔
        (0.0, WALL, 10.5, 21.5, 4.4, 11.2),
        # 右側 3.5mm 耳機孔
        (W - WALL, W, 35.0, 45.0, 4.4, 12.6),
        # 後側兩道散熱微縫
        (16.0, 32.0, D - WALL, D, 13.0, 15.0),
        (42.0, 58.0, D - WALL, D, 13.0, 15.0),
    ] + boss_holes

    return build_manifold_mesh(add_exact, sub_exact)


def make_lid_geometry():
    # 頂蓋已翻面貼平 Z=0，免支撐列印
    lip_in = WALL + TOL
    add = [
        # 頂蓋主板
        (0.0, W, 0.0, D, 0.0, H_LID),
        # 四邊定位卡緣 (避開四角螺絲柱)
        (lip_in + 6.5, W - lip_in - 6.5, lip_in, lip_in + 1.8, H_LID, H_LID + LIP_H),
        (lip_in + 6.5, W - lip_in - 6.5, D - lip_in - 1.8, D - lip_in, H_LID, H_LID + LIP_H),
        (lip_in, lip_in + 1.8, lip_in + 6.5, D - lip_in - 6.5, H_LID, H_LID + LIP_H),
        (W - lip_in - 1.8, W - lip_in, lip_in + 6.5, D - lip_in - 6.5, H_LID, H_LID + LIP_H),
    ]

    sub = [
        # 0.96" OLED 置中顯示視窗 (25.0 x 14.5 mm)
        (W / 2 - 12.5, W / 2 + 12.5, D / 2 - 7.25, D / 2 + 7.25, 0.0, H_LID),
    ]

    # 0.96" OLED 四角 M2 固定柱 (間距 23.0 x 23.5 mm)
    for dx in (-11.5, 11.5):
        for dy in (-11.75, 11.75):
            cx, cy = W / 2 + dx, D / 2 + dy
            add.append((cx - 2.2, cx + 2.2, cy - 2.2, cy + 2.2, H_LID, H_LID + 3.0))
            sub.append((cx - 0.9, cx + 0.9, cy - 0.9, cy + 0.9, H_LID + 0.6, H_LID + 3.0))

    # 四角 M3 貫穿鎖孔 (3.3 x 3.3 mm)
    for bx in (WALL + 3.0, W - WALL - 3.0):
        for by in (WALL + 3.0, D - WALL - 3.0):
            sub.append((bx - 1.65, bx + 1.65, by - 1.65, by + 1.65, 0.0, H_LID))

    return build_manifold_mesh(add, sub)


def mesh_to_3mf_xml(obj_id: int, name: str,
                    verts: list[tuple[float, float, float]],
                    tris: list[tuple[int, int, int]]) -> str:
    v_lines = [f'          <vertex x="{x:.4f}" y="{y:.4f}" z="{z:.4f}" />' for x, y, z in verts]
    t_lines = [f'          <triangle v1="{a}" v2="{b}" v3="{c}" />' for a, b, c in tris]
    return (
        f'    <object id="{obj_id}" name="{name}" type="model">\n'
        f'      <mesh>\n'
        f'        <vertices>\n' + "\n".join(v_lines) + "\n"
        f'        </vertices>\n'
        f'        <triangles>\n' + "\n".join(t_lines) + "\n"
        f'        </triangles>\n'
        f'      </mesh>\n'
        f'    </object>'
    )


def write_bambu_3mf(out_path: Path) -> None:
    base_v, base_t = make_base_geometry()
    verify_watertight(base_t)
    print(f"[OK] Enclosure Base: {len(base_v)} vertices, {len(base_t)} triangles (100% watertight)")

    lid_v, lid_t = make_lid_geometry()
    verify_watertight(lid_t)
    print(f"[OK] Enclosure Lid : {len(lid_v)} vertices, {len(lid_t)} triangles (100% watertight)")

    content_types_xml = """<?xml version="1.0" encoding="UTF-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
  <Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml" />
  <Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml" />
</Types>
"""

    rels_xml = """<?xml version="1.0" encoding="UTF-8"?>
<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">
  <Relationship Target="/3D/3dmodel.model" Id="rel-1" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel" />
</Relationships>
"""

    # 在拓竹熱床中央並排擺放底座與頂蓋 (單位 mm)
    # Bambu Studio 會直接讀取 <item objectid="..." transform="..." />
    model_xml = (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        '<model unit="millimeter" xml:lang="en-US" '
        'xmlns="http://schemas.microsoft.com/3dmanufacturing/core/2015/02">\n'
        '  <metadata name="Application">BambuStudio-Compatible Generator</metadata>\n'
        '  <metadata name="Title">ESP32-S3 5.1 HRTF DAC + OLED Enclosure</metadata>\n'
        '  <resources>\n'
        + mesh_to_3mf_xml(1, "std_local_dac_base", base_v, base_t) + "\n"
        + mesh_to_3mf_xml(2, "std_local_dac_lid", lid_v, lid_t) + "\n"
        '  </resources>\n'
        '  <build>\n'
        '    <item objectid="1" transform="1 0 0 0 1 0 0 0 1 40 60 0" />\n'
        '    <item objectid="2" transform="1 0 0 0 1 0 0 0 1 124 60 0" />\n'
        '  </build>\n'
        '</model>\n'
    )

    out_path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out_path, "w", compression=zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("[Content_Types].xml", content_types_xml)
        zf.writestr("_rels/.rels", rels_xml)
        zf.writestr("3D/3dmodel.model", model_xml)

    print(f"[OK] 已產出拓竹 .3mf 檔案：{out_path.resolve()} ({out_path.stat().st_size} bytes)")


if __name__ == "__main__":
    default_out = Path(__file__).parent / "std_local_dac_enclosure_bambu.3mf"
    write_bambu_3mf(default_out)
