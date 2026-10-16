#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/check_lv_font_cjk.py — 逐位核對烘焙出來嘅 LVGL8 fmt_txt 字庫（純離線，唔使上板）。

點解要呢支：字庫係「編碼正確先至畫啱字」嘅嘢，編譯通過≠渲染正確。LVGL 讀錯一位
  ⇒ 畫面畫錯字／花屏，而枱架睇落只係「個字好似怪怪」。本腳本用 LVGL 自己嘅查表算式
  （`lv_font_fmt_txt.c:209` `get_glyph_dsc_id`）喺 PC 復現一次，唔係自己諗一套：
  · `rcp = letter - range_start`，`rcp > range_length` ⇒ miss
  · SPARSE_TINY ⇒ `unicode_list`（uint16，**升序**）二分，命中idx ⇒ `glyph_id_start + idx`
    （呢個就係「glyph id 必須連續」嘅由來 ⇒ 字集一旦唔升序，全部字都會錯位）
  · `bitmap_index`＋`box_w*box_h/2`（4bpp，奇數向上取整）必須喺 bitmap 陣列之內
覆核面：
  1. unicode_list 嚴升序＋全部 = ord(c)-32
  2. glyph id 連續（dsc 長度 = list_length + 1，id0 係 reserved）
  3. 每粒 glyph 嘅 bitmap 區間唔准超出成個陣（越界＝花屏，唔係「缺字」）
  4. 指定句子逐字查：有冇命中、命中之後 box_w/adv_w 係咪非零
用法：
    py -3 tools/check_lv_font_cjk.py src/lv_font_cjk_16.c "26°C 多雲 · 15:30 專案會議"
"""
import re
import sys

GLYPH_RE = re.compile(
    r"\{\.bitmap_index = (\d+), \.adv_w = (\d+), \.box_w = (\d+), "
    r"\.box_h = (\d+), \.ofs_x = (-?\d+), \.ofs_y = (-?\d+)\}")
UNI_RE = re.compile(r"0x([0-9A-Fa-f]{4})")
RANGE_RE = re.compile(r"\.range_start = (\d+), \.range_length = (\d+), "
                      r"\.glyph_id_start = (\d+)")
BMP_RE = re.compile(r"static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap\[\] = \{(.*?)\n\};",
                    re.S)


def parse(path):
    src = open(path, encoding="utf-8").read()
    cmap = RANGE_RE.search(src)
    if not cmap:
        sys.exit(f"FAIL {path}: 冇搵到 cmap 行")
    range_start, range_length, gid_start = (int(x) for x in cmap.groups())

    ulist_block = src[src.index("unicode_list_0[] = {"):]
    ulist_block = ulist_block[:ulist_block.index("};")]
    offsets = [int(h, 16) for h in UNI_RE.findall(ulist_block)]

    dsc_block = src[src.index("glyph_dsc[] = {"):]
    dsc_block = dsc_block[:dsc_block.index("};")]
    dscs = [tuple(int(x) for x in m.groups()) for m in GLYPH_RE.finditer(dsc_block)]

    bmp_block = BMP_RE.search(src)
    bmp_bytes = len(re.findall(r"0x[0-9A-Fa-f]{2}", bmp_block.group(1)))
    return range_start, range_length, gid_start, offsets, dscs, bmp_bytes


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    sample = sys.argv[2] if len(sys.argv) > 2 else "26°C 多雲 · 15:30 專案會議 目的地"
    bad_total = 0
    for path in sys.argv[1:2]:
        rs, rl, g0, offs, dscs, bmp_bytes = parse(path)
        errs = []
        # 1. 嚴升序（LVGL 用二分搜尋，未排序 ⇒ 查表無限定邊個字會出嚟）
        if any(b <= a for a, b in zip(offs, offs[1:])):
            errs.append("unicode_list 唔係嚴升序 ⇒ 二分搜尋會錯位")
        # 2. dsc 順序 ＝ id0 reserved + 每個 offset 一粒
        if len(dscs) != len(offs) + 1:
            errs.append(f"dsc 數量 {len(dscs)} != list_length+1 {len(offs)+1}")
        # 3. 跨度必須食得落 uint16
        if rl > 0xFFFF:
            errs.append(f"range_length {rl} > uint16")
        # 4. 每粒 glyph 嘅 bitmap 區間唔准越界
        for i, (bi, adv, bw, bh, _ox, _oy) in enumerate(dscs):
            if i == 0:
                continue
            need = (bw * bh + 1) // 2 if (bw and bh) else 0
            if bi + need > bmp_bytes:
                errs.append(f"glyph id={i} bitmap_index={bi}+{need} > {bmp_bytes}")
                break
        # 5. 非空字形要有 advance
        empty_adv = [i for i, (_bi, adv, bw, bh, _ox, _oy) in enumerate(dscs)
                     if i and (bw * bh) and adv == 0]
        if empty_adv:
            errs.append(f"有盒但 adv_w=0 嘅 id: {empty_adv[:5]}")

        hits = misses = 0
        miss_chars = []
        for ch in sample:
            if ch == "\n":
                continue
            rcp = ord(ch) - rs
            ok = 0 <= rcp <= rl
            if ok:
                lo, hi = 0, len(offs) - 1
                found = -1
                while lo <= hi:                    # 照 `_lv_utils_bsearch` 嘅語義自己行一次
                    mid = (lo + hi) // 2
                    if offs[mid] == rcp:
                        found = mid
                        break
                    if offs[mid] < rcp:
                        lo = mid + 1
                    else:
                        hi = mid - 1
                if found < 0:
                    ok = False
                else:
                    gi = g0 + found
                    _bi, _adv, bw, bh, _ox, _oy = dscs[gi]
                    ok = (bw * bh) > 0 or ch == " "
            hits += 1 if ok else 0
            misses += 0 if ok else 1
            if not ok:
                miss_chars.append(ch)

        cjk = [c for c in sample if ord(c) > 0x2E80]
        cjk_hit = sum(1 for c in cjk if c not in miss_chars)
        print(f"{path}: 字形={len(offs)} bitmap={bmp_bytes}B "
              f"range=0x{rs:X}..0x{rs + rl:X} dsc={'OK' if not errs else 'FAIL'}")
        print(f"  樣本句 {len(sample)} 字 ⇒ 命中 {hits}／未命中 {misses}"
              f"；其中 CJK {cjk_hit}/{len(cjk)}")
        if miss_chars:
            print("  未命中（會食空心方框）: " + " ".join(
                "%s(U+%04X)" % (c, ord(c)) for c in sorted(set(miss_chars))))
        for e in errs:
            print("  !! " + e)
        bad_total += len(errs)
    return 1 if bad_total else 0


if __name__ == "__main__":
    sys.exit(main())
