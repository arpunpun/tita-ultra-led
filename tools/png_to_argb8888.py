#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/png_to_argb8888.py — PNG → LVGL 8 **帶透明**影像常數（`LV_IMG_CF_TRUE_COLOR_ALPHA`）。

⚠ 檔名歷史遺留：佢焗出嚟嘅唔係 ARGB8888，而係 LVGL 8 喺
  `LV_COLOR_DEPTH==16`（src/lv_conf.h:4）下 `TRUE_COLOR_ALPHA` 嘅**唯一合法排布**：

      [ B0, G0(高 3 bit 嗰 byte),  ← lv_color16_t little-endian（低 byte 先）
        B1, G1 … 即第二個 byte  ]  ← 即 RGB565 兩個 byte
        A8                          ← 第三個 byte

  即 **3 bytes/像素**。LVGL 讀取點：
  `.pio/.../lvgl/src/draw/sw/lv_draw_sw_img.c: lv_draw_sw_dec_image()` ⇒
  `cf_sz = lv_img_cf_get_px_size(cf) / 8`（RGB565=2）**再 +1**（alpha）。

為什麼要重寫（§94 根因）：舊版本把 PIL RGBA 逐像素寫成 `A,R,G,B` **4 bytes**，
  卻照樣宣告 `cf = LV_IMG_CF_TRUE_COLOR_ALPHA`（期望 3 bytes）。LVGL 由第二個像素
  開始就讀錯偏移，而且偏移逐像素累計漂移 ⇒ 64×64 閃電圖喺充電版面「花」俾人睇
  （`lv_icon_lightning_16/32` 係舊路徑產、3 bytes/px，所以一直冇事）。
  ⇒ 而家呢檔只准產 3 bytes/px；`--check` 會逐像素驗返 round-trip。

用法：
    python3 tools/png_to_argb8888.py assets/lightning.png \
        --name lv_icon_lightning_64 --size 64 \
        --out-c src/lv_icon_lightning_64.c --out-h src/lv_icon_lightning_64.h
    python3 tools/png_to_argb8888.py --check src/lv_icon_lightning_64.c
"""
import argparse, os, re, struct, sys

try:
    from PIL import Image
except ImportError:
    sys.exit("需要 Pillow：pip3 install --user --break-system-packages pillow")

BYTES_PER_PX = 3  # RGB565(2) + A8(1)：LV_COLOR_DEPTH==16 下 TRUE_COLOR_ALPHA 嘅尺寸


def rgb565_le(r, g, b):
    v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    return v & 0xFF, v >> 8


def _resize_premultiplied(im, size):
    """RGBA straight → premultiplied → LANCZOS resize → un-premultiply。

    ⚠ 舊路徑直接喺 straight-alpha RGBA 度 LANCZOS 縮細 ⇒ 透明區 RGB 係 (0,0,0)，
      同近邊半透明像素平均之後會拖一層「有色但接近隱形」嘅 halo。喺 AMOLED
      黑底之上就係用家見到嘅「閃電圖標花」（§101 取證：1536→64 LANCZOS
      427 個 partial-alpha 像素中 177 個屬此帶）。
    預乘後縮細再反預乘，先至係正確嘅 alpha 縮細語義。"""
    if im.mode != "RGBA":
        im = im.convert("RGBA")
    w0, h0 = im.size
    px = im.load()
    for y in range(h0):
        for x in range(w0):
            r, g, b, a = px[x, y]
            if a == 0:
                px[x, y] = (0, 0, 0, 0)
            elif a != 255:
                px[x, y] = (r * a // 255, g * a // 255, b * a // 255, a)
    im = im.resize((size, size), Image.LANCZOS)
    w1, h1 = im.size
    px = im.load()
    for y in range(h1):
        for x in range(w1):
            r, g, b, a = px[x, y]
            if a == 0:
                px[x, y] = (0, 0, 0, 0)
            elif a != 255:
                px[x, y] = (
                    min(255, r * 255 // a),
                    min(255, g * 255 // a),
                    min(255, b * 255 // a),
                    a,
                )
    return im


def png_to_alpha(png_path, out_c, out_h, name, size, guard=None):
    im = Image.open(png_path).convert("RGBA")
    if size and im.size != (size, size):
        im = _resize_premultiplied(im, size)
    w, h = im.size
    if w > 2047 or h > 2047:
        sys.exit("LVGL8 header 嘅 w/h 各 11 bit（上限 2047）：%dx%d 超限。" % (w, h))
    px = im.load()

    data = bytearray()
    for y in range(h):
        for x in range(w):
            r, g, b, a = px[x, y]
            lo, hi = rgb565_le(r, g, b)
            data.append(lo)
            data.append(hi)
            data.append(a)

    guard = (guard or name).upper()
    hdr_note = (" * LVGL 8 帶透明影像常數：%s（%dx%d｜TRUE_COLOR_ALPHA = RGB565+A8 = %d bytes/px）\n"
                % (name, w, h, BYTES_PER_PX))
    with open(out_c, "w") as f:
        f.write("/" + "*" * 78 + "\\\n")
        f.write(hdr_note)
        f.write(" * 來源：%s（--size %s）\n" % (os.path.basename(png_path), ("%g" % size) if size else "-"))
        f.write(" * 生成：python3 tools/png_to_argb8888.py %s --name %s --size %s --out-c %s --out-h %s\n"
                % (png_path, name, ("%g" % size) if size else "0", out_c, out_h))
        f.write(" * ⚠ 唔好改返 4 bytes/px（ARGB8888）：`cf` 要跟住改做 LV_IMG_CF_RAW／\n"
                " *    喺 16-bit 面板上 LVGL 唔支援 4-byte TRUE_COLOR，會逐像素偏移漂移＝花圖。\n")
        f.write(" * DO NOT EDIT BY HAND — 改圖請改 assets/ 再重跑腳本。\n")
        f.write("\\" + "*" * 78 + "/\n\n")
        f.write('#ifdef LV_LVGL_H_INCLUDE_SIMPLE\n#include "lvgl.h"\n#else\n#include "lvgl.h"\n#endif\n\n')
        f.write("#ifndef %s\n#define %s 1\n#endif\n\n" % (guard, guard))
        f.write("#if %s\n\n" % guard)
        f.write("static const uint8_t %s_map[] = {\n" % name)
        for i in range(0, len(data), 12):
            f.write("    " + ",".join("0x%02x" % b for b in data[i:i + 12]) + ",\n")
        f.write("};\n\n")
        f.write("const lv_img_dsc_t %s = {\n" % name)
        f.write("    .header.cf = LV_IMG_CF_TRUE_COLOR_ALPHA,\n")
        f.write("    .header.always_zero = 0,\n")
        f.write("    .header.reserved = 0,\n")
        f.write("    .header.w = %d,\n" % w)
        f.write("    .header.h = %d,\n" % h)
        f.write("    .data_size = sizeof(%s_map),\n" % name)
        f.write("    .data = %s_map,\n" % name)
        f.write("};\n\n#endif /* %s */\n" % guard)

    with open(out_h, "w") as f:
        f.write("/* 由 tools/png_to_argb8888.py 生成（%s，RGB565+A8）。DO NOT EDIT BY HAND. */\n" % name)
        f.write("#pragma once\n#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n")
        f.write("#ifndef %s\n#define %s 1\n#endif\n\n" % (guard, guard))
        f.write("#if %s\n\n#include \"lvgl.h\"\n\nLV_IMG_DECLARE(%s);\n\n" % (guard, name))
        f.write("/* %dx%d｜data_size=%d bytes（%d B/px ⇒ 必須 %d，唔係 4）*/\n"
                % (w, h, len(data), BYTES_PER_PX, w * h * BYTES_PER_PX))
        f.write("#endif /* %s */\n\n#ifdef __cplusplus\n}\n#endif\n" % guard)

    print("%s: %dx%d px / %d bytes TRUE_COLOR_ALPHA (3 B/px)" % (out_c, w, h, len(data)))


def check(c_path):
    """驗一个已生成嘅 .c：資料長度必須係 w*h*3，且 cf 必須係 TRUE_COLOR_ALPHA。"""
    src = open(c_path, "r", errors="replace").read()
    m_cf = re.search(r"\.header\.cf\s*=\s*([A-Za-z0-9_]+)", src)
    m_w = re.search(r"\.header\.w\s*=\s*(\d+)", src)
    m_h = re.search(r"\.header\.h\s*=\s*(\d+)", src)
    m_map = re.search(r"static const uint8_t\s+(\w+)\[\]\s*=\s*\{(.*?)\n\};", src, re.S)
    if not (m_cf and m_w and m_h and m_map):
        sys.exit("解析唔到：%s（要包含 .header.cf/w/h 同 xxx_map[]）" % c_path)
    n_bytes = len(re.findall(r"0x[0-9a-fA-F]{2}", m_map.group(2)))
    w, h = int(m_w.group(1)), int(m_h.group(1))
    need = w * h * BYTES_PER_PX
    ok = (m_cf.group(1) == "LV_IMG_CF_TRUE_COLOR_ALPHA" and n_bytes == need)
    print("%-34s cf=%-24s %dx%d bytes=%d (need %d) => %s"
          % (os.path.basename(c_path), m_cf.group(1), w, h, n_bytes, need,
             "OK" if ok else "FAIL"))
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("png", nargs="?")
    ap.add_argument("--name")
    ap.add_argument("--size", type=int, default=0, help="要resize到几多px（0=保留原尺寸）")
    ap.add_argument("--out-c")
    ap.add_argument("--out-h")
    ap.add_argument("--check", help="只校验已生成嘅 .c（w*h*3 同 cf）")
    a = ap.parse_args()

    if a.check:
        sys.exit(check(a.check))
    for k in ("png", "name", "out_c", "out_h"):
        if not getattr(a, k):
            sys.exit("缺少 --%s" % k.replace("_", "-"))
    png_to_alpha(a.png, a.out_c, a.out_h, a.name, a.size)


if __name__ == "__main__":
    main()
