#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
§99-B 光毯外接矩形**數量級預測器**（純 host，唔使烧板）

做乜用：
  `HUD_MERGED_FLUSH` 嘅收益、同埋「canvas 由 466×466 收到幾多」呢一刀值唔值，
  全部取決於光毯實際geometry 外接矩形。固件已經將實數落成 `[FSD86] bb=`／`bbw=`，
  但等用家烧板再睇要成日插線；呢度用**同一條公式**喺 host 上先計一次，目的兩個：
    ① 畀用家一個「预期值」：實車 `bb=` 如果同呢度差超過幾個 px，即公式抄錯／
       同步漂移 ⇒ 即刻捉到，唔使靠肉眼睇屏。
    ② 喺改代碼之前就知道「收細 canvas 有冇著數」，唔使試錯。

⚠ 呢個**唔係 golden test**：公式係由 `src/NaviUI.cpp` 嘅 `updateFsdGeometry()`
  手工抄過嚟（同步點：`xCenter/yBottom/yTop/height/halfW/maxHeadingRad/曲率分母 260（§132）＋
  舵角範圍 360（§138）/
  FSD_SAMPLES 24（§182，舊 §130＝12）`、箭嘴 `back=42 spread=30 tip 內縮 6 ＋ 每格 8 子格連續回溯（§153）＋ 搜索下限 SAMPLES//4（§182）`、餘裕 `FSD_BB_PAD`＝5 px（§182＝§129 嘅 3 ＋ 邊線羽化 taps 2）。
  改其中一处一定要改另一处，否则呢個預測器就會講大話——所以每行都標咺嚟自邊度。
  真正嘅判詞永远係固件印嘅 `bb=`／`bbw=`，唔係呢度。

用法：
  python3 tools/fsd_bbox_sim.py            # 掃一輪舵角，列 bb 同面積佔用
  python3 tools/fsd_bbox_sim.py --worst    # 只印最壞（面積最大）嗰格
"""

import argparse
import math

# --- 同步點：src/NaviUI.cpp updateFsdGeometry() -------------------------------
SCREEN = 466
X_CENTER = 233.0
Y_BOTTOM = 466.0
Y_TOP = 0.0
HEIGHT = 466.0
HALF_W = 80.0                       # 寬度 160 px（66→80 加寬光毯）
MAX_HEADING_RAD = math.radians(55.0)  # 40→55
# §132 實用滿舵角＝曲線分母（斜率 55°/260°）；§138 起 clamp 拆做 STEER_CEIL。
#   判詞（同式逐 1° 差分）：±360 分母下 mid 帶緣 0.156–0.196 px/°、−360..−250 成 110°
#   淨係郁 11.7 px ⇒「大舵冇角度變化」；分母 260 ⇒ 0.215–0.271 px/°，總位移 63.9 px 冇變。
#   §132 連帶嘅 ±260 clamp 把 260..355 釘成死區（用家實測「270..360 冇郁」＝0.000 px/°），
#   §138 改成：斜率照 260、範圍放返 360 ⇒ 260..360 攞返 0.153 px/°（淨移 15.3 px、
#   逐档單調），360 處彎度 76.2°（maxHeading 55° 嘅語義改做「260° 處彎度」）。
ANGLE_DENOM_DEG = 260.0             # NaviUI.cpp `FSD_PRACTICAL_LOCK_DEG`（§132 斜率；行號會漂移，用 #define 名做錨）
STEER_CEIL_DEG = 360.0              # NaviUI.cpp `FSD_STEER_CEIL_DEG`（§138 clamp）
SAMPLES = 24                        # §182（舊 12；§130 舊 20）——段數屬幾何彈藥：邊界折角 = halfW·Δθ
PAD = 5                             # §182（= §129 嘅 3 ＋ 邊線羽化 taps 2）：改呢格一定要同改固件 `FSD_BB_PAD`
ARROW_TIP_IN = 6.0                  # §153（舊 14）：圓端帽向外延伸 ~3px，真顶点近乎黐錨點
ARROW_BACK = 42.0
ARROW_SPREAD = 30.0
ARROW_R_LIMIT = 226.0
FULL_PX = SCREEN * SCREEN
# 同步點：src/main.cpp（HUD_MERGED_BUS_BYTES_PER_US／HUD_MERGED_ROW_XACT_US）
BUS_BYTES_PER_US = 20               # 保守：434 KB 全屏 ⇒ 估 ~43 ms（實測 27–170 ms）
ROW_XACT_US = 15                    # 一行 = CS＋cmd/addr＋DMA poll（未實測）


def geometry_bbox(angle_deg: float, is_r: bool):
    """回傳 (x1, y1, x2, y2)（含 PAD、已 clamp 到 0..465），同 naviui_fsd_geom_bbox() 同口徑。"""
    angle = max(-STEER_CEIL_DEG, min(STEER_CEIL_DEG, float(angle_deg)))  # §138 衛生閘 360
    k = (angle / ANGLE_DENOM_DEG) * MAX_HEADING_RAD                    # §132 斜率 55°/260°

    pts_l, pts_r, pts_c = [], [], []
    for i in range(SAMPLES + 1):
        t = i / float(SAMPLES)
        if abs(k) < 0.001:
            cx, cy = X_CENTER, (Y_TOP + t * HEIGHT) if is_r else (Y_BOTTOM - t * HEIGHT)
            nx, ny = -1.0, 0.0
        else:
            dx = (1.0 - math.cos(k * t)) / k * HEIGHT
            dy = math.sin(k * t) / k * HEIGHT
            cx = X_CENTER + dx
            cy = (Y_TOP + dy) if is_r else (Y_BOTTOM - dy)
            tx = math.sin(k * t)
            ty = math.cos(k * t) if is_r else -math.cos(k * t)
            if is_r:
                nx, ny = -ty, tx
            else:
                nx, ny = ty, -tx
        pts_c.append((round(cx), round(cy)))
        pts_l.append((round(cx + HALF_W * nx), round(cy + HALF_W * ny)))
        pts_r.append((round(cx - HALF_W * nx), round(cy - HALF_W * ny)))

    pts = pts_l + pts_r

    # 箭嘴（§153）：同固件一樣由遠端**連續**回溯（每格細分 8 子格）到三點全返入
    #   r<=226 嗰個位置；揾唔到就冇箭嘴（唔計入 bb）。舊口徑整格 idx 倒搜 ⇒
    #   回溯量一格（~38.8px）一格跳，正正係用家報「箭頭跟角度跳動」嘅根源。
    arrow_ok = False
    SUB = 8
    ARROW_MIN_IDX = SAMPLES // 4          # §182 常量歸一：語義＝弧長 25%（舊寫死 3 ＝ 12 樣嘅 25%）
    for idx in range(SAMPLES, ARROW_MIN_IDX - 1, -1):
        ux = pts_c[idx][0] - pts_c[idx - 1][0]
        uy = pts_c[idx][1] - pts_c[idx - 1][1]
        ulen = math.hypot(ux, uy)
        if ulen < 0.5:
            ux, uy, ulen = 0.0, (1.0 if is_r else -1.0), 1.0
        ux /= ulen
        uy /= ulen
        vx, vy = -uy, ux
        for st in range(SUB):
            if idx == ARROW_MIN_IDX and st > 0:
                break
            f = st / float(SUB)
            ancx = pts_c[idx][0] + (pts_c[idx - 1][0] - pts_c[idx][0]) * f
            ancy = pts_c[idx][1] + (pts_c[idx - 1][1] - pts_c[idx][1]) * f
            tipx = ancx - ux * ARROW_TIP_IN
            tipy = ancy - uy * ARROW_TIP_IN
            cand = [(round(tipx), round(tipy)),
                    (round(tipx - ux * ARROW_BACK + vx * ARROW_SPREAD),
                     round(tipy - uy * ARROW_BACK + vy * ARROW_SPREAD)),
                    (round(tipx - ux * ARROW_BACK - vx * ARROW_SPREAD),
                     round(tipy - uy * ARROW_BACK - vy * ARROW_SPREAD))]
            if all(math.hypot(p[0] - 233.0, p[1] - 233.0) <= ARROW_R_LIMIT for p in cand):
                pts += cand
                arrow_ok = True
                break
        if arrow_ok:
            break

    xs = [p[0] for p in pts]
    ys = [p[1] for p in pts]
    x1, x2 = max(0, min(xs) - PAD), min(465, max(xs) + PAD)
    y1, y2 = max(0, min(ys) - PAD), min(465, max(ys) + PAD)
    return (x1, y1, x2, y2), arrow_ok


def push_path(w_px: int, h_px: int, area: int):
    """同 main.cpp mf_push_bbox() 嘅成本模型逐項對齊（改嗰邊要改呢邊）。"""
    est_full = FULL_PX * 2 // BUS_BYTES_PER_US
    est_bbox = h_px * ROW_XACT_US + area * 2 // BUS_BYTES_PER_US
    if w_px == SCREEN:
        return "A 全寬一筆", est_full
    if est_bbox >= est_full:
        return "B 索性全屏", est_full
    return "C 逐行 bbox", est_bbox


def report(angles, show_all=True):
    rows = []
    for is_r in (False, True):
        for a in angles:
            bb, arrow = geometry_bbox(a, is_r)
            w_px = bb[2] - bb[0] + 1
            h_px = bb[3] - bb[1] + 1
            area = w_px * h_px
            rows.append((('R' if is_r else 'D'), a, bb, w_px, h_px, area, arrow))
    if not show_all:
        rows = [max(rows, key=lambda r: r[5])]

    print(f"{'檔':<3}{'舵角':>7}  {'bbox (x1,y1,x2,y2)':<24}{'寬':>5}{'高':>5}"
          f"{'面積':>9}{'佔全屏':>8}  {'推法':<12}{'估µs':>7}{'箭嘴':>5}")
    print("-" * 92)
    for gear, a, bb, w_px, h_px, area, arrow in rows:
        pct = 100.0 * area / FULL_PX
        # 推法判據同 main.cpp `mf_push_bbox()` 嘅成本模型一致（改嗰邊要改呢邊）
        path, est = push_path(w_px, h_px, area)
        print(f"{gear:<3}{a:>7.0f}  {str(bb):<24}{w_px:>5}{h_px:>5}"
              f"{area:>9}{pct:>7.1f}%  {path:<12}{est:>7}{'有' if arrow else '冇':>5}")

    worst = max(rows, key=lambda r: r[5])
    best = min(rows, key=lambda r: r[5])
    print("-" * 84)
    print(f"最壞 {worst[0]} {worst[1]:.0f}° → {worst[5]} px（{100.0 * worst[5] / FULL_PX:.1f}% 全屏）")
    print(f"最斜 {best[0]} {best[1]:.0f}° → {best[5]} px（{100.0 * best[5] / FULL_PX:.1f}% 全屏）")
    print("判讀一（收細 canvas）：canvas 要按「最壞」收，唔係按最斜角嘅一幀 ⇒ 若最壞接近")
    print("  100%，『收細 canvas』呢一刀冇預期收益，要改打『唔好成日弄污全幅物件』。")
    print("判讀二（§99 合併推送值唔值）：以 bytes 流量計（PSRAM 同 QSPI 都係 ~20 MB/s 級）")
    print("  合併 = 抄檔 2U ＋ 推送 2B；全刷 = 推送 2F（U=本幀各區面積總和、B=外接矩形、F=全屏）")
    print("  ⇒ 單區（U≈B）時「慳」iff B < F/2，即上表『佔全屏』< 50%。超過就賠抄檔。")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--worst", action="store_true", help="只印面積最大嗰格")
    ap.add_argument("--angles", default="0,5,10,30,60,90,120,180,240,300,360",
                    help="逗号分隔嘅舵角（正負都會跑）")
    args = ap.parse_args()
    angles = [abs(float(x)) for x in args.angles.split(",") if x.strip()]
    report(angles, show_all=not args.worst)


if __name__ == "__main__":
    main()
