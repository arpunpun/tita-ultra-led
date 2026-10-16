#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/gen_font_universal.py — 由 TTF 烘焙 LVGL8 fmt_txt 字體（純 PIL，無外部工具）。

編碼規則（輸出格式）：
  · 4bpp mask，整 glyph **連續位流**：行內唔補 byte；偶數像素放 HIGH nibble、
    奇數像素放 LOW nibble；glyph 起點 byte 對齊、尾補半 byte。
  · alpha >> 4（floor）後 clamp 到 0..15。
  · glyph 盒框取自 getbbox(mode="L")（origin=ascent 線）：ofs_y = -(bbox_bot - ascent)。
  · 數字 tabular：adv = 最闊數字 advance，ofs_x = round((adv_px - box_w)/2)（Python 銀行家捨入）；
    非數字 adv = 自身 advance，ofs_x = bbox left；adv_w 一律 ×16 儲存。
  · line_height = max(ascent - bbox_top) + max(bbox_bot - ascent)；base_line = 後者。
  · cmap SPARSE_TINY，range_start=32，unicode offset 升序 = dsc 順序（id0 reserved）。
  · 無 kerning（跳數會晃）。
用法：
    python3 tools/gen_font_universal.py --size 270 \
        --symbols "0123456789.- STOPNHLD" \
        --ttf docs/UniversalSans/Universal-Sans-Display-276-Trial.ttf \
        --out-c src/lv_font_uni_270.c --out-h src/lv_font_uni_270.h

§S7 CJK 支（同一個打包器，多三個欄位而已）：
    py -3 tools/gen_font_universal.py --size 16 --name lv_font_cjk_16 \
        --symbols-file tools/cjk_chars.txt \
        --ttf C:/Windows/Fonts/NotoSansTC-VF.ttf \
        --out-c src/lv_font_cjk_16.c --out-h src/lv_font_cjk_16.h --check-notdef
  · `--symbols-file`：逐行讀（`#` 開頭行係註解），全部字元去重後**升序**排 ⇒ SPARSE_TINY
    要求 unicode offset 升序 ＝ glyph id 連續，呢條係 LVGL `lv_font_fmt_txt.c:232` 嘅前提。
  · `--name`：輸出符號名（默認 `lv_font_uni_<size>`，ASCII 數字庫沿用）。
  · `unicode_list` 一律印 **uint16**（`0x%04X`）：CJK 偏移（0x9FFF−0x20＝40927）>255，
    再用 8-bit 會俾 `%02X` 無聲截位 ⇒ 畫面畫錯字（睇落好似字庫壞咗，實係編碼）。
  · `--check-notdef`：逐個同 U+0378（Unicode **未指派**碼位，FreeType 必定落 .notdef）嘅
    bitmap 比對；一模一樣即代表呢個字喺字體入面**冇** ⇒ 列入報告並剔除。
    冇呢層核對，「字庫覆蓋 98.96%」會係一個講咗就算嘅數。
"""
import argparse, sys
from PIL import Image, ImageFont

NOTDEF_PROBE = "ȸ"   # Unicode 未指派碼位 ⇒ FreeType 必定回傳 .notdef（空心方框）


def load_symbols(args):
    """`--symbols` 同 `--symbols-file` 可併用；去重＋**升序**（SPARSE_TINY 嘅前提）。"""
    chars = set(args.symbols)
    for path in args.symbols_file:
        with open(path, encoding="utf-8") as fh:
            for line in fh:
                if line.lstrip().startswith("#"):
                    continue          # 字集檔頭嗰行係產出說明，唔係字
                chars |= set(line.rstrip("\n"))
    chars.discard("\0")
    return sorted(chars)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", type=int, required=True)
    ap.add_argument("--symbols", default="0123456789.- STOPNHLD")
    ap.add_argument("--symbols-file", action="append", default=[],
                    help="字集檔（可重複；# 開頭行當註解剝走）")
    ap.add_argument("--name", default=None,
                    help="輸出符號名（默認 lv_font_uni_<size>）")
    ap.add_argument("--check-notdef", action="store_true",
                    help="剔除「字體冇呢粒字形」嘅字（bitmap 同 .notdef 逐位相同）")
    ap.add_argument("--gate-macro", default=None,
                    help="整粒 TU 用本倉功能旗標包起來（例如 HUD_NAV_ANCS）")
    ap.add_argument("--gate-include", default="HudFeatures.h",
                    help="搭配 --gate-macro 嘅標頭")
    ap.add_argument("--ttf", default="docs/UniversalSans/Universal-Sans-Display-276-Trial.ttf")
    ap.add_argument("--out-c", required=True)
    ap.add_argument("--out-h", required=True)
    ap.add_argument("--underline-position", type=int, default=None)
    ap.add_argument("--underline-thickness", type=int, default=None)
    args = ap.parse_args()

    size = args.size
    name = args.name or f"lv_font_uni_{size}"
    guard = name.upper()
    font = ImageFont.truetype(args.ttf, size)
    ascent, descent = font.getmetrics()

    chars = load_symbols(args)                    # 升序 codepoint（= dsc 順序）
    # range_start 寫死 32 ⇒ offset 必須非負；而 `unicode_list` 係 uint16 ⇒ 跨度要喺 0xFFFF 之內
    if min(ord(c) for c in chars) < 32:
        sys.exit("ERR: 有 codepoint < 0x20 ⇒ cmap offset 會變負數")
    if max(ord(c) for c in chars) - 32 + 1 > 0xFFFF:
        sys.exit("ERR: unicode 跨度 > uint16 ⇒ 要拆多條 cmap，本腳本未支援")

    notdef_ref = None
    if args.check_notdef:
        nm, _ = font.getmask2(NOTDEF_PROBE, mode="L")
        notdef_ref = (nm.size, bytes(nm))

    digits = [c for c in chars if c.isdigit()]
    max_digit_adv = max(round(font.getlength(d)) for d in digits) if digits else 0

    glyphs = []
    dropped = []
    max_above = max_below = 0
    for ch in chars:
        if ch == " ":
            adv_px = round(font.getlength(ch))
            glyphs.append(dict(ch=ch, bi=0, adv=adv_px * 16, bw=0, bh=0, ox=0, oy=0, px=None))
            continue
        l, t, r, b = font.getbbox(ch, mode="L")
        bw, bh = r - l, b - t
        m, off = font.getmask2(ch, mode="L")
        if notdef_ref is not None and (m.size, bytes(m)) == notdef_ref:
            dropped.append(ch)            # 冇呢粒字 ⇒ 唔准燒一個方框當「有」
            continue
        max_above = max(max_above, ascent - t)
        max_below = max(max_below, b - ascent)
        if ch.isdigit():
            adv_px, ox = max_digit_adv, round((max_digit_adv - bw) / 2)
        else:
            adv_px, ox = round(font.getlength(ch)), l
        img = Image.frombytes("L", m.size, bytes(m))
        rows = [[min(15, img.getpixel((x, y)) >> 4) for x in range(bw)] for y in range(bh)]
        glyphs.append(dict(ch=ch, adv=adv_px * 16, bw=bw, bh=bh, ox=ox, oy=-(b - ascent), px=rows))
    if dropped:
        print("WARN 剔除（字體冇呢啲字形）: %s" % "".join(dropped), file=sys.stderr)
    if max_above == 0:
        sys.exit("ERR: 成個字集都冇字形 ⇒ --ttf 指定咗冇 CJK 嘅字體？")
    lh = max_above + max_below
    bl = max_below

    # 4bpp 打包：LVGL v8 位流順序＝偶數像素放 HIGH nibble、奇數放 LOW nibble；
    #   整 glyph 連續位流（行唔補 byte），glyph 起點 byte 對齊、尾補半 byte。
    bmp = bytearray()
    for g in glyphs:
        g["bi"] = len(bmp)
        if not g["px"]:
            continue
        pend = None
        for y in range(g["bh"]):
            for x in range(g["bw"]):
                v = g["px"][y][x] & 0xF
                if pend is None:
                    pend = v << 4
                else:
                    bmp.append(pend | v)
                    pend = None
        if pend is not None:
            bmp.append(pend)

    upos = args.underline_position if args.underline_position is not None else round(-30 * size / 297)
    uthk = args.underline_thickness if args.underline_thickness is not None else round(21 * size / 297)

    dsc_lines, ulist = [], []
    for g in glyphs:
        ulist.append(ord(g["ch"]) - 32)
    # reserved id0
    out = []
    out.append("    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0} /* id = 0 reserved */,")
    for g in glyphs:
        out.append('    /* U+%04X "%s" */' % (ord(g["ch"]), g["ch"] if g["ch"] != " " else " "))
        out.append("    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, .box_h = %d, .ofs_x = %d, .ofs_y = %d}," %
                   (g["bi"], g["adv"], g["bw"], g["bh"], g["ox"], g["oy"]))
    bmp_lines = ["    " + " ".join("0x%02X," % b for b in bmp[i:i+16]) for i in range(0, len(bmp), 16)]
    ulines = []
    for i in range(0, len(ulist), 8):
        # %04X：CJK offset（最遠 40927）>255，用 %02X 會**無聲截位** ⇒ 畫面畫錯字
        ulines.append("    " + ", ".join("0x%04X" % v for v in ulist[i:i+8]) + ",")

    opts = "python3 tools/gen_font_universal.py " + " ".join(sys.argv[1:])
    gate_open = ""
    gate_close = ""
    if args.gate_macro:
        # 出廠映像唔准食呢幾十 KB：整粒 TU 用功能旗標包起來 ⇒ 未開功能的 env 連符號都唔存在
        #   （同 `HUD_NAV_ANCS` 嗰套「零符號」口徑；只靠 linker GC 係「希望慳到」，唔係證據）。
        gate_open = f'#include "{args.gate_include}"\n#if {args.gate_macro}\n'
        gate_close = f"#endif  /* {args.gate_macro} */\n"

    c = f"""/******************************************************************************
 * Size: {size} px
 * Bpp: 4
 * Opts: {opts}
 * Source: {args.ttf}（純 PIL 烘焙，本機無 lv_font_conv）
 * 字集 {len(glyphs)} 粒；數字 tabular；無 kerning。
 * DO NOT EDIT BY HAND — 改字集請改 tools/build_cjk_set.py 再重跑本腳本。
\\*******************************************************************************/

{gate_open}#ifdef LV_LVGL_H_INCLUDE_SIMPLE
#include "lvgl.h"
#else
#include "lvgl.h"
#endif

#ifndef {guard}
#define {guard} 1
#endif

#if {guard}

/*-----------------
 *    BITMAPS
 *----------------*/

static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {{
{chr(10).join(bmp_lines)}
}};

/*---------------------
 *    GLYPH DATA
 *-------------------*/

static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {{
{chr(10).join(out)}
}};

/*---------------------
 *  CHARACTER MAPPING
 *-------------------*/

static const uint16_t unicode_list_0[] = {{
{chr(10).join(ulines)}
}};

/*Collect the unicode lists and glyph_id offsets*/
static const lv_font_fmt_txt_cmap_t cmaps[] =
{{
    {{
        .range_start = 32, .range_length = {max(ulist) + 1 if ulist else 0}, .glyph_id_start = 1,
        .unicode_list = unicode_list_0, .glyph_id_ofs_list = NULL, .list_length = {len(ulist)}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY
    }}
}};

/*--------------------
 *  ALL CUSTOM DATA
 *--------------------*/

#if LVGL_VERSION_MAJOR == 8
/*Store all the custom data of the font*/
static lv_font_fmt_txt_glyph_cache_t cache;
#endif

#if LVGL_VERSION_MAJOR >= 8
static const lv_font_fmt_txt_dsc_t font_dsc = {{
#else
static lv_font_fmt_txt_dsc_t font_dsc = {{
#endif
    .glyph_bitmap = glyph_bitmap,
    .glyph_dsc = glyph_dsc,
    .cmaps = cmaps,
    .kern_dsc = NULL,          /* 等寬數字：不要 kerning（跳數會晃）*/
    .kern_scale = 0,
    .cmap_num = 1,
    .bpp = 4,
    .kern_classes = 0,
    .bitmap_format = 0,
#if LVGL_VERSION_MAJOR == 8
    .cache = &cache
#endif
}};

/*-----------------
 *  PUBLIC FONT
 *----------------*/
#if LVGL_VERSION_MAJOR >= 8
const lv_font_t {name} = {{
#else
lv_font_t {name} = {{
#endif
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,    /*Function pointer to get glyph's data*/
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,    /*Function pointer to get glyph's bitmap*/
    .line_height = {lh},          /*The max height of the glyph*/
    .base_line = {bl},             /*The max depth of the glyph under baseline*/
#if !(LVGL_VERSION_MAJOR == 6 && LVGL_VERSION_MINOR == 0)
    .subpx = LV_FONT_SUBPX_NONE,
#endif
#if LV_VERSION_CHECK(7, 4, 0) || LVGL_VERSION_MAJOR >= 8
    .underline_position = {upos},
    .underline_thickness = {uthk},
#endif
    .dsc = &font_dsc,          /*The custom font data. Will be accessed by `get_glyph_bitmap/dsc` */
#if LV_VERSION_CHECK(8, 2, 0) || LVGL_VERSION_MAJOR >= 9
    .fallback = NULL,          /* 本庫自帶 ASCII＋符號 ⇒ 混排唔靠鏈（一份字體一份真相）*/
#endif
    .user_data = NULL,
}};

#endif /*#{guard}*/
{gate_close}"""
    open(args.out_c, "w", encoding="utf-8").write(c)
    open(args.out_h, "w", encoding="utf-8").write(f"""#pragma once
#ifdef __cplusplus
extern "C" {{
#endif

#ifndef {guard}
#define {guard} 1
#endif

#if {guard}

#include "lvgl.h"

LV_FONT_DECLARE({name});

#endif /* {guard} */

#ifdef __cplusplus
}}
#endif
""")
    print(f"OK: {args.out_c} bitmap={len(bmp)}B glyphs={len(glyphs)} lh={lh} bl={bl} "
          f"digit_adv={max_digit_adv*16} range_len={max(ulist)+1}")

if __name__ == "__main__":
    main()
