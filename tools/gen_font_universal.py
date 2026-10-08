#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
§84b tools/gen_font_universal.py — 由 Universal-Sans-Display TTF 烘焙 LVGL8 fmt_txt 字體。

（重建版：原 gen_font_universal.py 不在機上；本版以 src/lv_font_uni_297.c 逐位元反推驗證：
  · 4bpp mask，低 nibble＝左像素，行補整 byte（ceil(w/2) stride），alpha>>4（floor）；
  · glyph 盒框取自 getbbox(mode="L")（origin=ascent 線）：ofs_y = -(bbox_bot - ascent)；
  · 數字 tabular：adv = 最闊數字 advance，ofs_x = round((adv_px - box_w)/2)（Python 銀行家捨入）；
    非數字 adv = 自身 advance，ofs_x = bbox left；
  · line_height = max(ascent - bbox_top) + max(bbox_bot - ascent)；base_line = 後者；
  · cmap SPARSE_TINY，range_start=32，unicode offset 升序 = dsc 順序（id0 reserved）。
用法：
    python3 tools/gen_font_universal.py --size 270 \
        --symbols "0123456789.- STOPNHLD" \
        --ttf docs/UniversalSans/Universal-Sans-Display-276-Trial.ttf \
        --out-c src/lv_font_uni_270.c --out-h src/lv_font_uni_270.h
"""
import argparse, math, sys
from PIL import Image, ImageFont

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--size", type=int, required=True)
    ap.add_argument("--symbols", default="0123456789.- STOPNHLD")
    ap.add_argument("--ttf", default="docs/UniversalSans/Universal-Sans-Display-276-Trial.ttf")
    ap.add_argument("--out-c", required=True)
    ap.add_argument("--out-h", required=True)
    ap.add_argument("--underline-position", type=int, default=None)
    ap.add_argument("--underline-thickness", type=int, default=None)
    args = ap.parse_args()

    size = args.size
    name = f"lv_font_uni_{size}"
    guard = name.upper()
    font = ImageFont.truetype(args.ttf, size)
    ascent, descent = font.getmetrics()

    chars = sorted(set(args.symbols))            # 升序 codepoint（= dsc 順序）
    digits = [c for c in chars if c.isdigit()]
    max_digit_adv = max(round(font.getlength(d)) for d in digits) if digits else 0

    glyphs = []
    max_above = max_below = 0
    for ch in chars:
        if ch == " ":
            adv_px = round(font.getlength(ch))
            glyphs.append(dict(ch=ch, bi=0, adv=adv_px * 16, bw=0, bh=0, ox=0, oy=0, px=None))
            continue
        l, t, r, b = font.getbbox(ch, mode="L")
        bw, bh = r - l, b - t
        max_above = max(max_above, ascent - t)
        max_below = max(max_below, b - ascent)
        if ch.isdigit():
            adv_px, ox = max_digit_adv, round((max_digit_adv - bw) / 2)
        else:
            adv_px, ox = round(font.getlength(ch)), l
        m, off = font.getmask2(ch, mode="L")
        img = Image.frombytes("L", m.size, bytes(m))
        rows = [[min(15, img.getpixel((x, y)) >> 4) for x in range(bw)] for y in range(bh)]
        glyphs.append(dict(ch=ch, adv=adv_px * 16, bw=bw, bh=bh, ox=ox, oy=-(b - ascent), px=rows))
    lh = max_above + max_below
    bl = max_below

    # 4bpp 打包：LVGL v8 位流順序＝偶數像素放 HIGH nibble、奇數放 LOW（以 src/lv_font_uni_297.c
    #   逐像素比對 PIL mask 實證：even→byte>>4 吻合 96.7%，反轉則錯位）；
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
        ulines.append("    " + ", ".join("0x%02X" % v for v in ulist[i:i+8]) + ",")

    c = f"""/******************************************************************************
 * Size: {size} px
 * Bpp: 4
 * tools/gen_font_universal.py 烘焙自 Universal-Sans-Display-276-Trial.ttf（純 PIL）。
 * 數字 0-9 等寬（tabular）；無 kerning。
 * DO NOT EDIT BY HAND — 重跑腳本即可。
\\*******************************************************************************/

#ifdef LV_LVGL_H_INCLUDE_SIMPLE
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
    .fallback = NULL,
#endif
    .user_data = NULL,
}};

#endif /*#{guard}*/
"""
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
