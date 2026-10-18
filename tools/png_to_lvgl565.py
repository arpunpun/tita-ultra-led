#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/png_to_lvgl565.py — PNG → LVGL 8 `lv_img_dsc_t`（TRUE_COLOR RGB565）C 檔。

點解要自己轉：塊板冇檔案系統、`lv_conf.h` 冇開 `LV_USE_PNG`／`LV_USE_LODEPNG`
（見 .pio/libdeps/…/lvgl/src/lv_conf_internal.h：LV_USE_PNG 0），所以 PNG 必須預先
焗成 C 常數數組先可以用 `lv_img_set_src(&desc)`。

無損 crop（預設開，`--no-crop` 可關）：成行／成列都係**純黑 (0,0,0)** 嘅邊框削咗睇唔到
——AMOLED 黑＝熄燈，削咗嘅區域露出下面嘅 `s_bg_layer`（都係黑）⇒ crop 只減 flash，
唔改畫面。TRUE_COLOR 冇 `.x_off/.y_off`，所以 crop 起點寫落 generated .h 嘅註解：
畫布要擺喺螢幕 (dx,dy) 時用 `lv_obj_set_pos(obj, dx+x0, dy+y0)` 還原絕對位置。

用法：
    python3 tools/png_to_lvgl565.py assets/modely_3d.png \
        --name lv_bg_modely3d --scale 0.7857 \
        --out-c src/lv_bg_modely3d.c --out-h src/lv_bg_modely3d.h
"""
import argparse, os, sys

try:
    from PIL import Image
except ImportError:
    sys.exit("需要 Pillow：pip3 install --user --break-system-packages pillow")


def rgb565(r, g, b):
    return ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("png")
    ap.add_argument("--name", required=True, help="lv_img_dsc_t 變數名")
    ap.add_argument("--out-c", required=True)
    ap.add_argument("--out-h", required=True)
    ap.add_argument("--no-crop", action="store_true", help="保留整幅（含純黑邊）")
    ap.add_argument("--chroma", action="store_true",
                    help="焗成 TRUE_COLOR_CHROMA_KEYED（純黑=透明，同充電環/時速圖標同一 convention）")
    ap.add_argument("--scale", type=float, default=1.0,
                    help="先縮圖（0.7857＝原 466 畫布縮做 366），再先做無損 crop")
    ap.add_argument("--black-point", type=int, default=0, metavar="N",
                    help="最大通道 ≤N/255 嘅像素焗成真正 0x0000（0＝唔做）。⚠ crop 判定"
                         "照食**原圖**⇒ 尺寸／起點逐位不變，擺位常數唔使跟住改")
    ap.add_argument("--guard", default=None, help="巨集防衛名（預設由 --name 大寫）")
    a = ap.parse_args()

    im = Image.open(a.png).convert("RGB")
    orig_wh = im.size
    if a.scale != 1.0:
        w0, h0 = im.size
        im = im.resize((int(round(w0 * a.scale)), int(round(h0 * a.scale))), Image.LANCZOS)
    w, h = im.size
    px = im.load()

    x0, y0, x1, y1 = 0, 0, w - 1, h - 1
    if not a.no_crop:
        cols = [x for x in range(w) if any(px[x, y] != (0, 0, 0) for y in range(h))]
        rows = [y for y in range(h) if any(px[x, y] != (0, 0, 0) for x in range(w))]
        if not cols or not rows:
            sys.exit("整張圖都係純黑，冇嘅可焗。")
        x0, x1, y0, y1 = min(cols), max(cols), min(rows), max(rows)
    cw, ch = x1 - x0 + 1, y1 - y0 + 1
    if cw > 2047 or ch > 2047:
        sys.exit("LVGL8 header 嘅 w/h 各 11 bit（上限 2047）：%dx%d 超限。" % (cw, ch))

    # LV_COLOR_16_SWAP==0（src/lv_conf.h:5）⇒ 逐 byte 寫 little-endian（低 byte 先）。
    data = bytearray()
    bp_n = 0
    for y in range(y0, y1 + 1):
        for x in range(x0, x1 + 1):
            rgb = px[x, y]
            v = rgb565(*rgb)
            if a.black_point and max(rgb) <= a.black_point:
                v = 0
                bp_n += 1
            data.append(v & 0xFF)
            data.append(v >> 8)
    guard = (a.guard or a.name).upper()

    with open(a.out_c, "w") as f:
        f.write("/" + "*" * 78 + "\\\n")
        f.write(" * LVGL 8 影像常數：%s（%dx%d RGB565 TRUE_COLOR）\n" % (a.name, cw, ch))
        f.write(" * 來源：%s（原图 %dx%d，scale=%s ⇒ 畫布 %dx%d）\n"
                % (os.path.basename(a.png), orig_wh[0], orig_wh[1],
                   ("%g" % a.scale), w, h))
        f.write(" * 生成：python3 tools/png_to_lvgl565.py %s --name %s --scale %s%s "
                "--out-c %s --out-h %s\n"
                % (a.png, a.name, ("%g" % a.scale),
                   ("" if not a.black_point else " --black-point %d" % a.black_point),
                   a.out_c, a.out_h))
        f.write(" * DO NOT EDIT BY HAND — 改圖請改 assets/ 再重跑腳本。\n")
        f.write("\\" + "*" * 78 + "/\n\n")
        f.write('#ifdef LV_LVGL_H_INCLUDE_SIMPLE\n#include "lvgl.h"\n#else\n#include "lvgl.h"\n#endif\n\n')
        f.write("#ifndef %s\n#define %s 1\n#endif\n\n" % (guard, guard))
        f.write("#if %s\n\n" % guard)
        f.write("static const uint8_t %s_map[] = {\n" % a.name)
        for i in range(0, len(data), 12):
            f.write("    " + ",".join("0x%02x" % b for b in data[i:i + 12]) + ",\n")
        f.write("};\n\n")
        f.write("const lv_img_dsc_t %s = {\n" % a.name)
        f.write("    .header.cf = LV_IMG_CF_%s,\n"
                % ("TRUE_COLOR_CHROMA_KEYED" if a.chroma else "TRUE_COLOR"))
        f.write("    .header.always_zero = 0,\n")
        f.write("    .header.reserved = 0,\n")
        f.write("    .header.w = %d,\n" % cw)
        f.write("    .header.h = %d,\n" % ch)
        f.write("    .data_size = sizeof(%s_map),\n" % a.name)
        f.write("    .data = %s_map,\n" % a.name)
        f.write("};\n\n#endif /* %s */\n" % guard)

    with open(a.out_h, "w") as f:
        f.write("/* 由 tools/png_to_lvgl565.py 生成（%s）。DO NOT EDIT BY HAND. */\n" % a.name)
        f.write("#pragma once\n#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n")
        f.write("#ifndef %s\n#define %s 1\n#endif\n\n" % (guard, guard))
        f.write("#if %s\n\n#include \"lvgl.h\"\n\nLV_IMG_DECLARE(%s);\n\n" % (guard, a.name))
        f.write("/* 無損 crop：數組覆蓋「縮後畫布」x=%d..%d, y=%d..%d ⇒ 若畫布本身要擺喺\n"
                 "   螢幕 (dx,dy)，則 lv_obj_set_pos(obj, dx+%d, dy+%d)（尺寸 %dx%d，%d bytes flash）。 */\n"
                 % (x0, x1, y0, y1, x0, y0, cw, ch, len(data)))
        f.write("#endif /* %s */\n\n#ifdef __cplusplus\n}\n#endif\n" % guard)

    print("%s: %dx%d px / %d bytes RGB565  (縮後畫布 %dx%d；crop 起點 x=%d y=%d；"
          "省低 %d bytes%s)" % (a.out_c, cw, ch, len(data), w, h, x0, y0, w * h * 2 - len(data),
                                ("" if not a.black_point
                                 else "；黑點 ≤%d/255 歸零 %d px（%.1f%%）"
                                      % (a.black_point, bp_n, 100.0 * bp_n / (cw * ch)))))


if __name__ == "__main__":
    main()
