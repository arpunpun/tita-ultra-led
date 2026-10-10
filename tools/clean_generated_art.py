#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
tools/clean_generated_art.py — 把 AI 生成嘅方圖清成「AMOLED 可用」嘅 HUD 素材。

點解要呢一步（AI 圖直接焗進韌體一定會出事）：
  1. AI 輸出通常帶**淺灰外框**＋右下角水印 ⇒ 圓幕上會見到一圈灰邊／水印字。
     → 用「邊角取色」判定背景色，把與其同色嘅外框逐邊削掉（只削外圍連續邊帶，
       唔動內部暗色）。
  2. 生成圖嘅「黑」其實係**深藍灰**（例如 #0A0E14）。LVGL 素材係 RGB565
     TRUE_COLOR，呢啲非零暗值會被 `png_to_lvgl565.py` 嘅無損 crop 當成「有內容」
     ⇒ 成幅 466×466 都削唔到邊（白費 flash），而且喺 AMOLED 上會見到一层
     霧灰（面板黑＝熄燈，任何非零值都係亮著）。
     → 黑點鉗位（crush）：亮度 < 閾值嘅像素一律壓成純黑 (0,0,0)。
  3. 圓幕有效區係直徑 = 邊長嘅圓 ⇒ 支援 `--circle-mask` 把圓外四角強制純黑
     （四角本来睇唔到，但鉗成純黑先至真係唔食電／唔會露白邊）。

用法：
    python3 tools/clean_generated_art.py vibe_images/hud_farewell_xxx.png \
        --out assets/farewell_neon.png --size 466 --crush 26 --circle-mask
"""
import argparse, sys

try:
    from PIL import Image
except ImportError:
    sys.exit("需要 Pillow：pip3 install --user --break-system-packages pillow")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("png")
    ap.add_argument("--out", required=True)
    ap.add_argument("--size", type=int, default=466, help="輸出邊長（圓幕＝466）")
    ap.add_argument("--crush", type=int, default=26,
                    help="黑點閾值（0-255，用 max(R,G,B) 判定）；低於此值→純黑")
    ap.add_argument("--border-tol", type=int, default=26,
                    help="外框同邊角底色嘅容差；差咗少於此值視為外框並削走")
    ap.add_argument("--inset", type=int, default=0,
                    help="先按百分比內縮再削框（AI 圖外框常帶**漸變陰影**，只靠容差削唔乾淨，"
                         "會留低四條白色弧邊；內縮 4~6%% 先至真正離框）")
    ap.add_argument("--circle-mask", action="store_true", help="圓外四角強制純黑")
    a = ap.parse_args()

    im = Image.open(a.png).convert("RGB")
    w, h = im.size
    px = im.load()

    # 0) 內縮：AI 嘅淺色外框內側通常還有一圈柔和陰影（唔係純底色），
    #    只靠 `--border-tol` 逐邊削會留低四條弧狀白邊 ⇒ 先按百分比硬切一圈。
    if a.inset:
        dx = int(w * a.inset / 100.0)
        dy = int(h * a.inset / 100.0)
        im = im.crop((dx, dy, w - dx, h - dy))
        w, h = im.size
        px = im.load()
        print("內縮 %d%% → %dx%d" % (a.inset, w, h))

    # 1) 削外框：以四角平均色做底色，逐邊掃「成行/成列都接近底色」就削咗佢。
    #    ⚠ 只有**淺色**底色（AI 嘅白／灰外框）先值得逐邊削：底色本身已經係暗色時
    #    呢個迴圈會把素材自己嘅黑背景一路食入去（實測 922→526×631＝切走半幅畫），
    #    所以暗底色一律跳過，改由 `--inset` 負責離框。
    corners = [px[2, 2], px[w - 3, 2], px[2, h - 3], px[w - 3, h - 3]]
    bg = tuple(sum(c[i] for c in corners) // 4 for i in range(3))

    def near_bg(p):
        return all(abs(p[i] - bg[i]) <= a.border_tol for i in range(3))

    x0, y0, x1, y1 = 0, 0, w - 1, h - 1
    if max(bg) >= 40:
        while y0 < h - 1 and all(near_bg(px[x, y0]) for x in range(0, w, max(1, w // 64))):
            y0 += 1
        while y1 > y0 and all(near_bg(px[x, y1]) for x in range(y0, y1 + 1, max(1, (y1 - y0) // 64))):
            y1 -= 1
        while x0 < w - 1 and all(near_bg(px[x0, y]) for y in range(y0, y1 + 1, max(1, (y1 - y0) // 64))):
            x0 += 1
        while x1 > x0 and all(near_bg(px[x1, y]) for y in range(y0, y1 + 1, max(1, (y1 - y0) // 64))):
            x1 -= 1
        im = im.crop((x0, y0, x1 + 1, y1 + 1))
        print("削外框：底色 %s（淺色）→ %dx%d" % (bg, im.size[0], im.size[1]))
    else:
        print("削外框：底色 %s 已係暗色 ⇒ 跳過（交俾 --inset／黑點鉗位）" % (bg,))

    # 2) 縮到目標邊長
    if im.size != (a.size, a.size):
        im = im.resize((a.size, a.size), Image.LANCZOS)
    w, h = im.size
    px = im.load()

    # 3) 黑點鉗位（AI 圖嘅「黑」係深藍灰 ⇒ 唔鉗會變 AMOLED 霧灰＋crop 削唔到邊）
    crushed = 0
    for y in range(h):
        for x in range(w):
            r, g, b = px[x, y]
            if max(r, g, b) < a.crush:
                if (r, g, b) != (0, 0, 0):
                    crushed += 1
                px[x, y] = (0, 0, 0)
    print("黑點鉗位：crush<%d ⇒ 壓黑 %d px（佔 %.1f%%）" % (a.crush, crushed, 100.0 * crushed / (w * h)))

    # 4) 圓幕遮罩：圓外四角強制純黑
    if a.circle_mask:
        cx = cy = (w - 1) / 2.0
        rr = (w / 2.0) ** 2
        masked = 0
        for y in range(h):
            for x in range(w):
                if (x - cx) ** 2 + (y - cy) ** 2 > rr:
                    if px[x, y] != (0, 0, 0):
                        masked += 1
                    px[x, y] = (0, 0, 0)
        print("圓幕遮罩：圓外壓黑 %d px" % masked)

    im.save(a.out)
    print("輸出：%s（%dx%d）→ 接落：python3 tools/png_to_lvgl565.py %s --name <dsc> --no-crop ..."
          % (a.out, w, h, a.out))


if __name__ == "__main__":
    main()
