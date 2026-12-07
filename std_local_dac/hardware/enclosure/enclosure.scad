// =============================================================================
// std_local_dac 桌面 3D 列印外殼 (參數化 OpenSCAD 原始檔)
// -----------------------------------------------------------------------------
// 適用模組：
//   - Arduino Nano ESP32 (45.0 x 18.0 mm, 左側 USB-C 開孔)
//   - GY-PCM5102A DAC    (32.0 x 17.0 mm, 右側 3.5mm 耳機孔)
//   - 0.96" I2C OLED     (27.3 x 27.8 mm, 頂蓋置中 25.0 x 14.5 mm 視窗)
// 列印建議 (拓竹 Bambu Studio)：
//   - 0.20mm 層高、PLA / PETG、15% 填充、無需支撐 (頂蓋已翻面貼平熱床)
// =============================================================================

$fn = 32;

// 外殼總尺寸 (mm)
W = 74.0;
D = 56.0;
H_BASE = 22.0;
H_LID  = 2.4;
WALL   = 2.4;
FLOOR  = 2.4;
LIP_H  = 3.2;
TOL    = 0.3;

// --- 底座 (Base) ---
module enclosure_base() {
    difference() {
        union() {
            // 外殼本體
            cube([W, D, H_BASE]);
        }
        // 挖空內部空間
        translate([WALL, WALL, FLOOR])
            cube([W - 2*WALL, D - 2*WALL, H_BASE]);

        // 左側 USB-C 開孔 (Nano ESP32)
        translate([-1, 10.5, 4.4])
            cube([WALL + 2, 11.0, 6.8]);

        // 右側 3.5mm 耳機孔 (PCM5102A)
        translate([W - WALL - 1, 35.0, 4.4])
            cube([WALL + 2, 10.0, 8.2]);

        // 後側散熱微縫 (兩條 16 x 2 mm)
        translate([16, D - WALL - 1, 13.0]) cube([16, WALL + 2, 2.0]);
        translate([42, D - WALL - 1, 13.0]) cube([16, WALL + 2, 2.0]);
    }

    // 內部 Arduino Nano ESP32 支撐導軌 (高度 2.4 mm，總高 4.8 mm)
    translate([WALL, 6.5, FLOOR])  cube([46.0, 2.0, 2.4]);
    translate([WALL, 23.5, FLOOR]) cube([46.0, 2.0, 2.4]);
    translate([WALL + 46.0, 6.5, FLOOR]) cube([2.0, 19.0, 4.0]); // 尾端限位擋塊

    // 內部 PCM5102A DAC 支撐導軌
    translate([W - WALL - 33.0, 31.0, FLOOR]) cube([33.0, 2.0, 2.4]);
    translate([W - WALL - 33.0, 47.0, FLOOR]) cube([33.0, 2.0, 2.4]);

    // 四角 M3 鎖孔柱 (自攻或 M3 螺絲)
    for (cx = [WALL, W - WALL - 6.0])
        for (cy = [WALL, D - WALL - 6.0])
            difference() {
                translate([cx, cy, FLOOR]) cube([6.0, 6.0, H_BASE - FLOOR - LIP_H]);
                translate([cx + 3.0, cy + 3.0, FLOOR + 2.0])
                    cylinder(h = H_BASE, d = 2.8);
            }
}

// --- 頂蓋 (Lid, 預設倒扣貼平 Z=0 免支撐列印) ---
module enclosure_lid() {
    difference() {
        union() {
            // 頂板
            cube([W, D, H_LID]);

            // 內嵌定位卡緣 (四周內縮 WALL + TOL，避開四角螺絲柱)
            translate([WALL + TOL + 6.5, WALL + TOL, H_LID])
                cube([W - 2*(WALL + TOL + 6.5), 1.8, LIP_H]);
            translate([WALL + TOL + 6.5, D - WALL - TOL - 1.8, H_LID])
                cube([W - 2*(WALL + TOL + 6.5), 1.8, LIP_H]);
            translate([WALL + TOL, WALL + TOL + 6.5, H_LID])
                cube([1.8, D - 2*(WALL + TOL + 6.5), LIP_H]);
            translate([W - WALL - TOL - 1.8, WALL + TOL + 6.5, H_LID])
                cube([1.8, D - 2*(WALL + TOL + 6.5), LIP_H]);

            // 0.96" OLED 四角 M2 固定柱 (間距 23.0 x 23.5 mm，置中)
            for (dx = [-11.5, 11.5])
                for (dy = [-11.75, 11.75])
                    translate([W/2 + dx - 2.2, D/2 + dy - 2.2, H_LID])
                        cube([4.4, 4.4, 3.0]);
        }

        // 0.96" OLED 螢幕顯示視窗 (25.0 x 14.5 mm 置中)
        translate([W/2 - 12.5, D/2 - 7.25, -1])
            cube([25.0, 14.5, H_LID + 2]);

        // OLED M2 螺絲導孔
        for (dx = [-11.5, 11.5])
            for (dy = [-11.75, 11.75])
                translate([W/2 + dx, D/2 + dy, H_LID + 0.6])
                    cylinder(h = 4.0, d = 1.9);

        // 四角 M3 貫穿鎖孔
        for (cx = [WALL + 3.0, W - WALL - 3.0])
            for (cy = [WALL + 3.0, D - WALL - 3.0])
                translate([cx, cy, -1])
                    cylinder(h = H_LID + 2, d = 3.3);
    }
}

// 並排擺放於列印平台 (直接匯出即可無支撐列印)
enclosure_base();
translate([W + 8.0, 0, 0])
    enclosure_lid();
