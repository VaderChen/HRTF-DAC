#!/usr/bin/env python3
"""產生 P4 儀表板的補充字型 main/ui_font.c (每種字級只含 main/ui_text.c 中以該字級顯示的非 ASCII 字元)。

ASCII 與圖示使用 LVGL 內建的 Montserrat，其餘字元由此字型補上：
拉丁重音字母取自 Montserrat Medium，中日韓文字取自思源黑體 (皆為 SIL OFL 1.1，見 p4_local_dac/licenses)。
字型檔位於 LVGL 元件內，需先編譯過一次 p4_local_dac。

用法：python3 tools/generate_ui_font.py      (需要 Pillow)
"""
import re
import unicodedata
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

P4 = Path(__file__).resolve().parent.parent / "p4_local_dac"
FONTS = P4 / "managed_components/lvgl__lvgl/scripts/built_in_font"
SIZES = {14: 15, 16: 17, 20: 21}        # LVGL 字級 -> 中日韓文字的像素大小 (略大，與拉丁字母視覺等高)
# 各項目在 ui_screen.c / ui_vis.c / ui_wifi_card.c 中使用的字級 (可同時列在多種字級)；改用其他字級時需同步修改
USED = {
    14: "T_INPUT T_TOP T_OUTPUT T_MODE T_PROFILE T_VOLUME T_VIS_SPECTRUM T_VIS_WAVE T_VIS_FIELD T_VIS_PHASE T_VIS_CASSETTE T_VIS_VINYL T_LANGUAGE T_COLOR T_ROTATION T_BRIGHTNESS T_OUT_RATE T_BOOST T_SYNC "
        "T_ROOM T_STEREO T_BYPASS T_DRIFT T_LIMITER T_DROPOUTS",
    16: "T_ROOM_# T_AMBIENCE T_HEAD T_HEIGHT T_WIDTH T_CENTER T_SURROUND T_LFE T_BASS T_TREBLE T_RESET "
        "T_SWITCHING T_STEREO T_NO_USB T_NO_WIFI T_NEED_HS T_MUTED_PC T_MUTE "
        "T_WIFI_SCAN T_WIFI_FAILED T_WIFI_CHOOSE T_WIFI_RESTART",
    20: "T_LANG_NAME T_BYPASS T_STEREO T_AUTO T_RATE_X2 T_RATE_X4 T_ORIGINAL T_SYNC_# T_MUTE T_MAIN T_TUNE T_ROT_STD T_THEME_# T_PROFILE_# "
        "T_WIFI_SETUP T_WIFI_NETWORK T_WIFI_PASSWORD T_WIFI_CONNECTING T_WIFI_CONNECTED T_WIFI_NO_RADIO",
}
EXTRA = {16: "→"}        # 直接寫在 ui_screen.c 的字元


def read_texts():
    src = (P4 / "main/ui_text.c").read_text(encoding="utf-8")
    rows = re.findall(r"\[(T_[A-Z_0-9 +]+)\]\s*=\s*\{(.*?)\},\n", src)
    table = {k.strip(): re.findall(r'"((?:[^"\\]|\\.)*)"', v) for k, v in rows}
    count = len(table["T_LANG_NAME"])
    for key, row in table.items():
        assert len(row) == count and all(row), f"{key}: 每種語言都要有文字"
        fmt = [re.findall(r"%[-+0-9.]*[a-z]", t) for t in row]
        assert all(f == fmt[0] for f in fmt), f"{key}: 各語言的格式符號必須相同"
        assert all(unicodedata.normalize("NFC", t) == t for t in row), f"{key}: 請使用合成字元 (NFC)"
    return table


def glyph(font, ch):
    pad = 8
    im = Image.new("L", (64, 64), 0)
    ImageDraw.Draw(im).text((pad, 40), ch, font=font, fill=255, anchor="ls")
    box = im.getbbox()
    assert box, f"字型缺少 {ch!r}"
    px = [min(15, (v + 8) // 17) for v in im.crop(box).getdata()]
    px += [0] * (len(px) % 2)
    data = [(px[i] << 4) | px[i + 1] for i in range(0, len(px), 2)]
    return data, round(font.getlength(ch) * 16), box[2] - box[0], box[3] - box[1], box[0] - pad, 40 - box[3]


def main():
    table = read_texts()
    sizes_of = {}
    for size, keys in USED.items():
        for k in keys.split():
            sizes_of.setdefault(k, []).append(size)
    chars = {s: set(EXTRA.get(s, "")) for s in SIZES}
    for key, row in table.items():
        name = re.sub(r"_\d+( \+ \d+)?$", "_#", key)
        assert name in sizes_of, f"{key}: 請在 USED 指定字級"
        for size in sizes_of[name]:
            chars[size] |= {c for t in row for c in t if ord(c) > 0x7E}
    out = ["// 由 tools/generate_ui_font.py 產生，請勿手動修改",
           "// 字形取自 Montserrat Medium 與思源黑體 Normal (SIL OFL 1.1，見 p4_local_dac/licenses)",
           '#include "ui_font.h"', ""]
    total = 0
    for size, cjk_px in SIZES.items():
        have = sorted(chars[size])
        first = ord(have[0])
        codes = [f"0x{ord(c) - first:X}" for c in have]
        out.append(f"static const uint16_t s_codes_{size}[] = {{")
        out += ["    " + ", ".join(codes[i:i + 20]) + "," for i in range(0, len(codes), 20)]
        out += ["};", f"static const lv_font_fmt_txt_cmap_t s_cmap_{size}[] = {{ {{",
                f"    .range_start = {first}, .range_length = {ord(have[-1]) - first + 1}, .glyph_id_start = 1,",
                f"    .unicode_list = s_codes_{size}, .glyph_id_ofs_list = NULL, .list_length = {len(have)}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY,",
                "} };"]
        latin = ImageFont.truetype(str(FONTS / "Montserrat-Medium.ttf"), size)
        cjk = ImageFont.truetype(str(FONTS / "SourceHanSansSC-Normal.otf"), cjk_px)
        bitmap, dsc = [], ["    { 0 },"]
        for c in have:
            data, adv, w, h, ox, oy = glyph(latin if ord(c) < 0x250 else cjk, c)
            dsc.append(f"    {{ {len(bitmap)}, {adv}, {w}, {h}, {ox}, {oy} }},")
            bitmap += data
        total += len(bitmap) + 8 * len(dsc) + 2 * len(have)
        out.append(f"static const uint8_t s_bitmap_{size}[] = {{")
        out += ["    " + ",".join(str(b) for b in bitmap[i:i + 48]) + "," for i in range(0, len(bitmap), 48)]
        out += ["};", f"static const lv_font_fmt_txt_glyph_dsc_t s_glyph_{size}[] = {{", *dsc, "};",
                f"static const lv_font_fmt_txt_dsc_t s_dsc_{size} = {{",
                f"    .glyph_bitmap = s_bitmap_{size}, .glyph_dsc = s_glyph_{size}, .cmaps = s_cmap_{size}, .cmap_num = 1, .bpp = 4,",
                "};", f"const lv_font_t ui_font_extra_{size} = {{",
                "    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt, .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,",
                f"    .line_height = {cjk_px + 4}, .base_line = 4, .subpx = LV_FONT_SUBPX_NONE, .dsc = &s_dsc_{size},", "};", ""]
    (P4 / "main/ui_font.c").write_text("\n".join(out), encoding="utf-8")
    print(f"{len(table)} 個項目、{len(table['T_LANG_NAME'])} 種語言、"
          f"字元數 {' / '.join(f'{s} 級 {len(c)}' for s, c in chars.items())}，字型共 {total / 1024:.0f} KB")


if __name__ == "__main__":
    main()
