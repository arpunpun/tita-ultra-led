#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""CyberStarfield **場幾何 host 端口**（§159）——逐字抄 `src/CyberStarfield.cpp` 嘅
逐粒推進＋光柵化＋self-erase 三段，落喺 466×466 抽象 framebuffer 數「屏上有冇嘢／
退場有冇渣」。

點解要呢粒端口（唔係多此一舉，係本批**實測逼出嚟**嘅）：
  * `hud_simulator_v2.CsGPMirror` 只鏡像**全域物理段**（G／flow／sf／shear／色），
    池裡每一粒（x_q8/y_q8/dq/憑證）構造上唔喺佢範圍 ⇒ 「G 數啱但屏上冇粒」呢類失效
    佢永遠答唔到。本批寫 §159 期間就中過**三槍**，三槍全部屬呢類：
      ① `cs_respawn` 入場平面寫反（sgn=+1 由**底邊**入場）⇒ 每粒活一幀即重生 ⇒ 屏上零粒；
      ② 多開一條 `if (y_q8 < ln_cap_q8 || y_q8 > -ln_cap_q8)`「縮短軌道」閘，拿**絕對 y**
         同**相對位移上限**比（量綱打架）⇒ 等如「y<73 px 就重生」＝全場永遠活唔到；
      ③ `cs_respawn` 清咗 `p.psgn = 0;`（註解仲當佢係「本粒未畫過」旗標，其實 psgn 係**舊筆
         方向憑證**）⇒ 粒離帶嗰幀必然仲拖住一筆（實測 rr=27 場景 400 幀內 1 次 coincidence），
         下一幀擦除食住 sgn=0：`cs_stroke` 每一格都落返同一行 ⇒ 成條丝淨擦到一行，其餘
         ln−1 格永久變餘渣（實測 residual 0→80 px），而 `cs_foot_y`／`cs_active_band` 都食
         同一份假憑證 ⇒ 連「要擦邊三行」都計錯＝§152 收斂紅線破。
    三槍嘅共性：串口 lvl=/rows=/sf= 照樣有數 ⇒「冇行」級失效，只有數像素先捉到。
  * 故呢粒端口係**判詞機器**，唔係第二份口徑：所有常數 import 自 `hud_simulator_v2`
    （嗰邊由 `cs_mirror_vs_firmware()` 逐格對帳 `src/CyberStarfield.h`）⇒ 真相仍然一份，
    呢度只多一個「讀法」。⚠ 唔准喺本檔寫死任何 CS_* 數值／唔准自己推物理（郁 G 一律叫 mirror）。
  * ⚠ `--anti` 把上面三槍重新插返入 port，逐槍要響 ⇒ 判詞機器唔准當圖章機。槍③ 要有牙
    必須食**長丝場景**（0 G 全場圆點 ln ≤ CS_DOT_LEN，粒未到出口平面早已離帶結清 ⇒
    coincidence 構造上 0 次，插錯都照過＝假綠；實測 0 G 得 0 次、rr=27 得 1 次）。

口徑同固件逐位對齊嘅四處（呢四處一有改動，本檔要跟住改，否則判詞失效）：
  1. 整數除／移位：C 向零截斷 vs Python `//` 向負無窮 ⇒ 一律 `cdiv`（負 shear 嗰條
     `>> 8` 喺 gcc 係**算術右移**＝floor，故嗰度照抄 `>>`，兩邊唔准混）。
  2. 雙閘落筆：`(uint32)x < 466`／`y ∈ [y_first, y_last]`／`cs_in_band` 平方比較／
     「黑像素先寫」＋「只認得上幀自己寫嘅色」。
  3. self-erase 閉環：擦除食**憑證**（phx/phy/pln/plw/pli/plut/pshear/psgn），
     收口判據食**鉗到面板內**嘅 `cs_foot_y`；上幀一筆未結清 ⇒ 本幀唔准畫新筆。
  4. 重生只換**位置／深度**（x_q8/y_q8/dq/ln/visible），憑證同 `pdrawn` 一概唔郁
     （固件 :144 嗰段註解就係為呢條立例；本檔 `_new()` 因此**唔准**出現 psgn／pdrawn）。

⚠ 本檔**未鏡像**嘅一件事（誠實登記，唔准當已證）：`_paint` 一律用全帶 `y_first=0..465`
  ＝`present()` 嗰條路；`composite()` 食 LVGL 嘅分片（20~24 行一刀），跨刀嘅舊筆要靠
  本幀下一刀或下一幀 `present()` 先收口 ⇒ 「延遲結清」呢條路 port 構造上睇唔到，
  涉及佢嘅結論一律屬**未證**（見 §10 紅線 8 嗰節懸案）。

跑法：`py tools/cs_field_port.py`（自檢）／`--anti`（反證三槍）／`--trace`（逐格 ink 曲線）。
"""
import os
import sys

# ⚠ 唔准用 `__file__.rsplit("/")`：Windows 俾嘅係反斜線路徑，拆唔中就 fallback 去 cwd，
#   由 repo 根跑（`py tools/cs_field_port.py`）會搵唔到 `hud_simulator_v2`。
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import hud_simulator_v2 as hv    # noqa: E402  常數＋CsGPMirror＋cdiv/clampi（真相喺固件，呢度只係抄）

C = hv.CS_C
SCREEN = hv.CS_SCREEN
R_OUT2 = hv.CS_R_OUT * hv.CS_R_OUT
R_IN2 = hv.CS_R_IN * hv.CS_R_IN
N_PART = hv.CS_MAX_PARTICLES
MASK32 = 0xFFFFFFFF


def rng32(state):
    """`cs_rng32()` xorshift32 逐字抄手（uint32 域，`>>` 係**邏輯**右移）。"""
    s = state
    s ^= (s << 13) & MASK32
    s ^= s >> 17
    s ^= (s << 5) & MASK32
    return s & MASK32


def in_band(x, y):
    dx = x - C
    dy = y - C
    r2 = dx * dx + dy * dy
    return R_IN2 <= r2 <= R_OUT2


def dot_tier(dq):
    return 2 if dq >= hv.CS_DOT_T2_Q8 else (1 if dq >= hv.CS_DOT_T1_Q8 else 0)


def foot_y(hy, ln, t, sgn):
    if ln > hv.CS_DOT_LEN:
        ty = hy - sgn * (ln - 1)
        return (hy if hy < ty else ty), (hy if hy > ty else ty)
    hw = 1 if t == 0 else (2 if t == 1 else 3)
    return hy - hw, hy + hw


def x_ext(hx, ln, t, shear):
    if ln > hv.CS_DOT_LEN:
        tx = hx - cdiv_arith(shear * (ln - 1), 256)
        w = (hv.CS_LW_BASE + (hv.CS_DQ_MAX_Q8 >> 8)) if ln > 4 else 1
        return (hx if hx < tx else tx) - 1, (hx if hx > tx else tx) + w
    half = 1 if t == 0 else (2 if t == 1 else 3)
    return hx - half, hx + half


def cdiv_arith(a, b):
    """`shear * i >> 8` 嗰條：gcc 對負數做**算術**右移＝floor（同 Python `//` 一致），
    唔係 C 整數除法嘅向零截斷 ⇒ 呢度故意用 floor，兩邊唔准混（混咗斜度會差一格）。"""
    return a // b


def band_ok_stroke(hx, hy, ln, t, sgn, shear):
    lo, hi = foot_y(hy, ln, t, sgn)
    xlo, xhi = x_ext(hx, ln, t, shear)
    ty = hy - sgn * (ln - 1) if ln > hv.CS_DOT_LEN else hy
    return ((in_band(hx, hy) or in_band(hx, ty))
            and in_band(xlo, lo) and in_band(xhi, lo)
            and in_band(xlo, hi) and in_band(xhi, hi))


def stroke_col(li, i, ln):
    """`cs_stroke_col` 嘅**級數**（色值用 (palette, level) 編碼，LUT 本身唔影響幾何判詞）。"""
    k = li if i < 3 else li - cdiv_arith(i * li, ln)
    if k < 1:
        k = 1
    return hv.clampi(k, 0, hv.CS_LEVELS - 1)


def _code(palette, level):
    return palette * 16 + level + 1            # 0 ＝「黑」（面板背景），故 +1


class CsFieldPort:
    """一幀一幀行住玩：`step(mirror, dt_ms)` ⇒ 推進（抄 updateTelemetry 逐粒段）＋
    結清／繪畫（抄 cs_paint_slice 全帶路徑）。`fb` 係 dict[(y, x)] = 色碼（稀疏；
    217k 像素全陣列喺 Python 太貴，而兩條閘都只食「黑定唔黑」＋「色夾唔夾得住」）。"""

    def __init__(self):
        self.rng = 0x9E3779B9
        self.fb = {}
        self.p = []
        self.frame = 1
        self.stat_px = 0                        # =固件 s_stat_px（擦＋畫落筆總數）
        self.respawns = 0                       # 取證：本幀重生咗幾多粒
        self.band_rows = 0                      # =固件 s_band_rows（本幀推送帶高）
        self.rows_log = []                      # 逐幀推送帶高（攞 p50/p95 用）
        self.tier_log = []                      # 逐幀「屏上三帶粒數」（俾 §8.7 期望 vs 樣本一條實數）
        for _ in range(N_PART):
            self.p.append(self._boot())

    def _r(self):
        self.rng = rng32(self.rng)
        return self.rng

    def _new(self, sgn):
        dx = 0
        for tries in range(8):
            ax = self._r() % (2 * hv.CS_R_OUT + 1) - hv.CS_R_OUT
            ay = self._r() % (2 * hv.CS_R_OUT + 1) - hv.CS_R_OUT
            if ax * ax + ay * ay <= R_OUT2:
                dx = ax
                break
            if tries == 7:
                dx = 0
        return {"dx": dx,
                "x_q8": (C + dx) << 8,
                # 入場平面＝出口平面嘅對面（§159 修好嗰槍①；寫反咗＝每粒只活一幀）
                "y_q8": ((C + hv.CS_RAIL) << 8) - 1 if sgn < 0 else ((C - hv.CS_RAIL) << 8),
                "dq": hv.CS_DQ_MIN_Q8 + self._r() % (hv.CS_DQ_MAX_Q8 - hv.CS_DQ_MIN_Q8 + 1),
                # ⚠ 呢度只能有推進欄（ln/visible）＋**本粒自己**嘅 psgn 初值唔准出現在呢度：
                #   psgn 係「舊筆方向」憑證，清咗就等於用 sgn=0 擦線（成條丝擦到一行）。
                #   固件 `cs_respawn` 只寫 ln／visible；開機先至由 `_boot()` 明確清憑證。
                "ln": 0, "visible": 0}

    def _boot(self):
        """`init()` 嘅池：`cs_respawn(+1)` 再隨機撒 y、憑證全清零（固件 :219-225 逐字抄）。
        ⚠ 呢條同 `_respawn` **唔同**：開機嗰陣面板係全黑，冇舊筆要結清；行車中重生就有。"""
        q = self._new(1)
        q.update(y_q8=((C - hv.CS_RAIL + self._r() % (2 * hv.CS_RAIL)) << 8),
                 phx=0, phy=0, pln=0, plw=0, pli=0, plut=0,
                 pshear=0, phid=0, pdrawn=0)
        return q

    def _respawn(self, q, sgn):
        """`cs_respawn()`：**只換位置／深度／ln／visible／psgn**。
        ⚠ 舊筆憑證（phx/phy/pln/plw/pli/plut/pshear/phid）同 `pdrawn` 一律唔准清——
          清咗就等於「舊線唔擦」，呢粒端口最緊要嗰條 §152 閉環即時變成假測試
          （ink 收唔到零都照樣過，因為根本冇人數舊渣）。固件註解：「pdrawn 唔郁（舊筆要照憑證結清）」。"""
        fresh = self._new(sgn)
        q.update(fresh)
        self.respawns += 1

    # ---- 推進（逐字抄 updateTelemetry 嘅逐粒段）----
    def _advance(self, m, dt_ms):
        flow_mag = abs(m.vy_q8)
        sgn = -1 if m.vy_q8 < 0 else 1
        base_q8 = cdiv_arith(flow_mag * dt_ms, 1000)
        shear = m.shear_q8
        L = m.len_px
        self.respawns = 0
        for q in self.p:
            dy_q8 = cdiv_arith(base_q8 * q["dq"], 256) * sgn
            q["y_q8"] += dy_q8
            q["x_q8"] += cdiv_arith(abs(dy_q8) * shear, 256)
            yy = q["y_q8"] >> 8
            if (yy < C - hv.CS_RAIL) if sgn < 0 else (yy > C + hv.CS_RAIL):
                self._respawn(q, sgn)
                continue
            if q["x_q8"] < ((C - hv.CS_R_OUT) << 8) or q["x_q8"] > ((C + hv.CS_R_OUT) << 8):
                self._respawn(q, sgn)
                continue
            ln = cdiv_arith(L * q["dq"], 256)
            if ln > hv.CS_LEN_MAX:
                ln = hv.CS_LEN_MAX
            q["ln"] = ln
            t = dot_tier(q["dq"]) if ln <= hv.CS_DOT_LEN else 0
            q["visible"] = 1 if band_ok_stroke(q["x_q8"] >> 8, yy, ln, t, sgn, shear) else 0

    # ---- 落筆（抄 cs_paint_slice，slice＝成帶 0..465 即 present() 嗰條路）----
    def _paint(self, m):
        drawing = m.level > 0
        sgn = -1 if m.vy_q8 < 0 else 1
        y_first, y_last = 0, SCREEN - 1
        for q in self.p:
            if q["pdrawn"] and q["phid"] != self.frame:
                self._stroke(q["phx"], q["phy"], q["pln"], q["plw"], q["pli"], q["plut"],
                             q["pshear"], q["psgn"], y_first, y_last, erase=1)
                lo, hi = foot_y(q["phy"], q["pln"], q["plw"], q["psgn"])
                lo_c = hv.clampi(lo, 0, SCREEN - 1)
                hi_c = hv.clampi(hi, 0, SCREEN - 1)
                if lo_c >= y_first and hi_c <= y_last:
                    q["pdrawn"] = 0
            if not drawing or not q["visible"]:
                continue
            if q["pdrawn"] and q["phid"] != self.frame:
                continue                        # 收斂紅線：未結清唔准畫新筆
            hx, hy = q["x_q8"] >> 8, q["y_q8"] >> 8
            ln = q["ln"]
            lw = dot_tier(q["dq"]) if ln <= hv.CS_DOT_LEN else hv.CS_LW_BASE + (q["dq"] >> 8)
            li = hv.clampi(hv.CS_LI_BASE + (q["dq"] >> 6), 0, hv.CS_LEVELS - 1)
            boost = hv.CS_DOT_CORE_BOOST if (ln <= hv.CS_DOT_LEN and lw >= 2) else 0
            ceiling = (m.level - 1) - boost
            if li > ceiling:
                li = ceiling
            if li < 0:
                continue
            hot = m.hot
            self._stroke(hx, hy, ln, lw, li, hot, m.shear_q8, sgn, y_first, y_last, erase=0)
            q.update(phx=hx, phy=hy, pln=ln, plw=lw, pli=li, plut=hot,
                     pshear=m.shear_q8, psgn=sgn, phid=self.frame, pdrawn=1)

    def _put(self, x, y, col, y_first, y_last, erase):
        if not (0 <= x < SCREEN):
            return
        if y < y_first or y > y_last or not (0 <= y < SCREEN):
            return
        if not in_band(x, y):
            return
        cur = self.fb.get((y, x), 0)
        if erase:
            if cur == col:                      # 只認得上幀自己寫嘅色
                del self.fb[(y, x)]
                self.stat_px += 1
            return
        if cur == 0:                            # 黑像素先寫
            self.fb[(y, x)] = col
            self.stat_px += 1

    def _stroke(self, hx, hy, ln, lw, li, plut, shear, sgn, y_first, y_last, erase):
        pal = 1 if plut else 0
        if ln <= hv.CS_DOT_LEN:
            t = lw
            hw = 1 if t == 0 else 2
            cr = 0 if t == 0 else 1
            c_core = _code(pal, hv.clampi(li + (hv.CS_DOT_CORE_BOOST if t >= 2 else 0),
                                          0, hv.CS_LEVELS - 1))
            c_box = _code(pal, hv.clampi(li - 1, 0, hv.CS_LEVELS - 1))
            for dy in range(-hw, hw + 1):
                for dx in range(-hw, hw + 1):
                    core = (-cr <= dx <= cr and -cr <= dy <= cr)
                    self._put(hx + dx, hy + dy, c_core if core else c_box,
                              y_first, y_last, erase)
            if t < 2:
                return
            c_halo = _code(pal, hv.clampi(li - 5, 0, hv.CS_LEVELS - 1))
            for ax, ay in ((0, -3), (0, 3), (-3, 0), (3, 0)):
                self._put(hx + ax, hy + ay, c_halo, y_first, y_last, erase)
            return
        for i in range(ln):
            yy = hy - sgn * i
            xx = hx - cdiv_arith(shear * i, 256)
            col = _code(pal, stroke_col(li, i, ln))
            w = lw if (i + 4 < ln) else 1
            for d in range(w):
                self._put(xx + d, yy, col, y_first, y_last, erase)

    # ---- 推送帶聯集（抄 cs_active_band：「待擦 ∪ 待畫」，一律鉗到面板內先計）----
    #   ⚠ 呢度只攞**賬**（rows ×0.06 ms 就係星場嘅推送成本），唔影響落筆範圍：本檔 `_paint`
    #     走嘅係全帶簡化（見檔頭「未鏡像」嗰段），兩件事唔准混為一談。
    def active_band(self, m):
        sgn = -1 if m.vy_q8 < 0 else 1
        y0, y1 = SCREEN, -1
        for q in self.p:
            if q["pdrawn"] and q["phid"] != self.frame:            # 待擦：食憑證方向
                lo, hi = foot_y(q["phy"], q["pln"], q["plw"], q["psgn"])
                y0, y1 = min(y0, lo), max(y1, hi)
            if m.level > 0 and q["visible"]:                        # 待畫：食本幀全域 sgn
                t = dot_tier(q["dq"]) if q["ln"] <= hv.CS_DOT_LEN else 0
                lo, hi = foot_y(q["y_q8"] >> 8, q["ln"], t, sgn)
                y0, y1 = min(y0, lo), max(y1, hi)
        if y1 < y0:
            return 0
        return hv.clampi(y1, 0, SCREEN - 1) - hv.clampi(y0, 0, SCREEN - 1) + 1

    # ---- 對外 ----
    def step(self, m, dt_ms=33):
        self._advance(m, dt_ms)                 # 順序照固件：先算 G（caller 已 update mirror），再推進
        self.frame += 1
        self.band_rows = self.active_band(m)    # 帶聯集喺落筆**之前**計（present() 就係咁行）
        self.rows_log.append(self.band_rows)
        self._paint(m)                          # 全帶＝present() 嗰條路（composite 分片唔影響幾何結論）
        # 三帶計數只喺**本幀成功落筆**（`pdrawn=1`）之後取：`visible` 係「本幀喺軌道上」，
        # 而收斂紅線可以令佢一筆都畫唔到 ⇒ 攞憑證先至係「屏上睇到幾多粒」。
        th = [0, 0, 0]
        for q in self.p:
            if q["pdrawn"]:
                th[dot_tier(q["dq"])] += 1
        self.tier_log.append(th)

    @property
    def ink(self):
        return len(self.fb)


def run(mirror_factory, frames, speed, gear, rl=0, rr=0, dt=33, fb=None):
    """餵一程訊號：mirror 由 caller 建（G 段只有一份真相），本檔只負責「畫出嚟幾多粒」。"""
    m = mirror_factory()
    port = CsFieldPort()
    inks = []
    alive_age = [0] * N_PART
    for _ in range(frames):
        if fb is not None:
            lon_f, lat_f = fb(speed, gear, _)
            m.set_g_fallback(lon_f, lat_f)
        m.update(speed, gear, rl, rr, dt)
        port.step(m, dt)
        inks.append(port.ink)
        for i, q in enumerate(port.p):
            alive_age[i] = alive_age[i] + 1 if q["pdrawn"] else 0
    return m, port, inks, alive_age


def anti(argv):
    """反證：把本批**實際中過嘅三槍**重新插返入 port，睺 gate 會唔會響。
    ⚠ 呢度唔係測試固件，係測試**呢粒判詞機器**：佢自己唔響就等同圖章機，判詞全部作廢。
      跑法 `py tools/cs_field_port.py --anti`（三槍全部要響 ⇒ 先准宣稱 port 有鑒別力）。
    ⚠ 場景唔准一律用 0 G 巡航：槍③ 需要**長丝**先至 reachable——0 G 全場係圆點（ln ≤ CS_DOT_LEN），
      粒未到出口平面（y=531）早已離帶（y>459）而結清 ⇒ 「重生時仲有舊筆」構造上 0 次，插乫都冇反應
      （實測：0 G 400 幀 7/52 池 0 次 coincidence；改 rr=27 就有 7 次、residual 0→306 px）。
      呢個唔係 port 嘅缺陷，係**判詞機器都要有場景先至有牙**嘅一手，留低做記項。"""
    bad = []

    def check(name, ok, detail=""):
        print(f"  [{'OK ' if ok else 'NG '}] {name}" + (f"｜{detail}" if detail else ""))
        if not ok:
            bad.append(name)

    def probe(patches, frames=400, speed=60, rr=0):
        cls = type("P", (CsFieldPort,), {})      # 每槍一份 subclass，唔改模組本身
        for fn in patches:
            fn(cls)
        coin = [0]                                # 「重生時仲拖住舊筆」次數（⑤b／槍③ 嘅可達性計數）
        orig_rs = cls._respawn

        def counting(self, q, sgn):
            if q["pdrawn"]:
                coin[0] += 1
            return orig_rs(self, q, sgn)
        cls._respawn = counting                   # 包住**所有** patch 先至數到槍③
        m = hv.CsGPMirror()
        port = cls()
        inks = []
        ages = [0] * N_PART
        for _ in range(frames):
            m.update(speed, "D", 0, rr, 33)
            port.step(m, 33)
            inks.append(port.ink)
            for i, q in enumerate(port.p):
                ages[i] = ages[i] + 1 if q["pdrawn"] else 0
        for _ in range(60):                       # 翻號一下再退場，攞 residual
            m.update(40, "D", -19, 0, 33)
            port.step(m, 33)
        for _ in range(600):
            m.update(0, "P", 0, 0, 33)
            port.step(m, 33)
        return (sum(inks[100:]) / len(inks[100:]), port.respawns, max(ages),
                port.ink, coin[0])

    base = probe([])
    streak = probe([], speed=60, rr=27)
    print(f"  [基地線] 巡航 ink={base[0]:.0f} 重生={base[1]}/{N_PART} 存活={base[2]} "
          f"residual={base[3]}｜長丝(rr=27) ink={streak[0]:.0f} residual={streak[3]} "
          f"重生拖舊筆={streak[4]} 次")
    check("⑴ 基地線：巡航＋長丝兩格 residual 都要 0，而且重生唔准拖舊筆拖到漏",
          base[0] > 200 and base[1] < N_PART // 2 and base[2] > 20
          and base[3] == 0 and streak[0] > 200 and streak[3] == 0, "")

    def bug1(cls):                                # 槍①：入場平面寫反
        orig = cls._new

        def patched(self, sgn):
            q = orig(self, sgn)
            q["y_q8"] = (((C + hv.CS_RAIL) << 8) if sgn >= 0
                         else ((C - hv.CS_RAIL) << 8) - 1)
            return q
        cls._new = patched

    def bug2(cls):                                # 槍②：假 ln_cap 第三閘（量綱打架）
        orig = cls._advance

        def patched(self, m, dt_ms):
            orig(self, m, dt_ms)
            cap = hv.CS_LEN_MAX << 8
            sgn = -1 if m.vy_q8 < 0 else 1
            for q in self.p:
                if q["y_q8"] < cap or q["y_q8"] > -cap:
                    self._respawn(q, sgn)
        cls._advance = patched

    def bug3(cls):                                # 槍③：重生清掉舊筆方向憑證
        orig = cls._respawn

        def patched(self, q, sgn):
            orig(self, q, sgn)
            q["psgn"] = 0                         # 固件第一版就係咁寫嘅
        cls._respawn = patched

    for name, fn, which, sc in (
            ("槍① 入場平面寫反", bug1, "ink/重生", {}),
            ("槍② 假 ln_cap 第三閘", bug2, "ink/重生/存活", {}),
            ("槍③ 重生清 psgn 憑證", bug3, "長丝退場 residual", dict(speed=60, rr=27))):
        ink, rs, ma, leak, coin = probe([fn], **sc)
        ref = probe([], **sc)
        fired = (ink <= 200) or (rs >= N_PART // 2) or (ma <= 20) or (leak != ref[3])
        print(f"  [{name}] ink={ink:.0f} 重生={rs}/{N_PART} 存活={ma} "
              f"residual={leak}（同場景基準 {ref[3]}）重生拖舊筆={coin}")
        check(f"{name} ⇒ 判詞機器有響（應答 {which}）", fired, "")

    if bad:
        print(f"[anti] !! 有 {len(bad)} 條冇響 ⇒ port 鑑別力不足")
        return 1
    print("[anti] 三槍全部捉到 ⇒ port 有鑒別力（判詞唔係圖章）")
    return 0


def pct(vals, q):
    """p50/p95 之類嘅順序統計（只准用於**推送賬 rows**呢類有界計數；
    ⚠ 唔准攞 port 嘅 rows 當板上實數——板上仲有 LVGL 前景共用同一條推送路）。"""
    v = sorted(vals)
    if not v:
        return 0
    return v[min(len(v) - 1, (len(v) * q) // 100)]


def main(argv):
    if "--anti" in argv:
        return anti(argv)
    trace = "--trace" in argv
    bad = []

    def check(name, ok, detail=""):
        print(f"  [{'OK ' if ok else 'NG '}] {name}" + (f"｜{detail}" if detail else ""))
        if not ok:
            bad.append(name)

    print("[port] CyberStarfield 場幾何 host 端口（判詞機器，唔係第二份口徑）")
    # ① 0 G 巡航（判詞①基線）：圓點場要**睇得到嘢**＋唔准每粒每幀重生
    m, port, inks, ages = run(hv.CsGPMirror, 400, 60, "D")
    mean_ink = sum(inks[100:]) / len(inks[100:])
    check("① 0 G 巡航屏上有粒（ink 均值 > 200 px）", mean_ink > 200,
          f"ink 均值={mean_ink:.0f} 峰={max(inks)} 尾={inks[-1]}")
    check("① 無「每粒每幀重生」啞失效（重生/幀 < 池嘅一半）",
          port.respawns < N_PART // 2, f"最後幀 respawn={port.respawns}/{N_PART}")
    check("① 有粒連續活超過 20 幀（入場平面冇寫反）", max(ages) > 20,
          f"最長存活={max(ages)} 幀｜各粒={[min(a, 30) for a in ages][:12]}…")
    # ①b 三帶屏上計數（§159 判詞①「要加大」嘅形態帳）。⚠ 呢度數嘅係**屏上**，唔係**池**：
    #     帶界 192/384 嘅池 span 佔比 遠 12.5%／中 37.4%／近 50.1%，但屏上比例要再食
    #     停留時間（`dy ∝ dq` ⇒ 快嗰啲過得快），故「近帶期望 26 粒」構造上落唔到屏。
    #     本 gate 唔設佔比閘（佔比屬形態、由 dwell 決定，釘死佢＝把模型當真相），
    #     只要求**三帶都要有粒**＋印出 min/max 俾用家數屏。
    tb = port.tier_log[100:]
    mean_t = [sum(r[i] for r in tb) / len(tb) for i in range(3)]
    span = hv.CS_DQ_MAX_Q8 - hv.CS_DQ_MIN_Q8 + 1
    exp_near = (hv.CS_DQ_MAX_Q8 - hv.CS_DOT_T2_Q8 + 1) * N_PART / span
    check("①b 屏上三帶全部有粒（遠/中/近 均值 > 0）", all(v > 0 for v in mean_t),
          f"均值 遠={mean_t[0]:.1f} 中={mean_t[1]:.1f} 近={mean_t[2]:.1f}｜"
          f"近帶 min/max={min(r[2] for r in tb)}/{max(r[2] for r in tb)} 粒"
          f"｜池 span 期望 {exp_near:.1f} 粒＝{100.0 * (hv.CS_DQ_MAX_Q8 - hv.CS_DOT_T2_Q8 + 1) / span:.1f}%"
          f"（屏上佔比另食停留時間，唔准混）")

    # ② 判詞②：落煞（rl=−19 持續）⇒ 方向反轉，但**都要有嘢睇**（唔准凍屏）
    m, port, inks, ages = run(hv.CsGPMirror, 400, 40, "D", rl=-19)
    check("② 向上掃（vy<0）之後 ink 照有（成場唔准凍喺度）",
          m.flow_sgn == -1 and sum(inks[100:]) / len(inks[100:]) > 200,
          f"sgn={m.flow_sgn} vy={m.vy_q8 / 256:.1f}px/s ink={sum(inks[100:]) / len(inks[100:]):.0f}")

    # ③ 判詞③：25 km/h 淨橫向 +4 tic ⇒ 有丝＋有斜度＋有 ink
    m, port, inks, ages = run(hv.CsGPMirror, 400, 25, "D", rr=4)
    check("③ 純橫向 0.13 G ⇒ sf>0 且 shear≠0 且屏上有數",
          m.len_px > 0 and m.shear_q8 != 0 and sum(inks[100:]) / len(inks[100:]) > 200,
          f"sf={m.len_px} shear={m.shear_q8} ink={sum(inks[100:]) / len(inks[100:]):.0f}")

    # ④ 大橫 G（鉗到半速橫漂）：構造上粒會由 x 出口離場 ⇒ 重生要接得住，密度唔准塌
    m, port, inks, ages = run(hv.CsGPMirror, 800, 60, "D", rr=30)
    tail = sum(inks[400:]) / len(inks[400:])
    check("④ 持續 1.0 G 橫漂 800 幀 ⇒ ink 唔准塌到零（x 出口有重生接住）",
          tail > 200 and m.shear_q8 == -hv.CS_TILT_MAX,
          f"shear={m.shear_q8}（鉗 ±{hv.CS_TILT_MAX}）ink 後段均值={tail:.0f}")

    # ⑤ 退場收斂（§152 閉環）：D → P 行完 fade 再推 100 幀 ⇒ 面板必須**清零**
    mm = hv.CsGPMirror()
    port = CsFieldPort()
    for _ in range(200):
        mm.update(80, "D", 0, 0, 33)
        port.step(mm, 33)
    peak = port.ink
    for _ in range(300):                       # fade out（§173：CS_LEVELS/CS_FADE_STEP_PER_S = 0.5 s）
        mm.update(0, "P", 0, 0, 33)
        port.step(mm, 33)
    for _ in range(100):                       # level 已 0：present 照推，把最後一筆擦清
        mm.update(0, "P", 0, 0, 33)
        port.step(mm, 33)
    check("⑤ 退場 residual=0（self-erase 收到口；旧版呢度係條碼堆積）",
          peak > 200 and port.ink == 0, f"入場峰 ink={peak} 退場後 ink={port.ink} 落筆總數={port.stat_px}")

    # ⑤b 長丝退場＝⑤ 嘅**真正考驗**（本批第三槍正身）：rr=27 ⇒ ln≈35 px，粒由出口平面離場嗰
    #     一幀必然仲拖住一筆未結清（頭 531／尾 496 而舊筆尾已經入帶）。此時 erase 食嘅係**憑證**
    #     psgn／pshear，唔係本幀全域 ⇒ 邊個喺 `cs_respawn` 清咗憑證，邊度就每粒漏 ln−1 格。
    #     ⚠ 呢條唔可以用 ⑤ 取代：0 G 全場圆點（ln ≤ CS_DOT_LEN）構造上撞唔到 coincidence，
    #       實測 ⑤ 場景 0 次／⑤b 場景 7 次，插錯都照過＝假綠。
    m, port, inks, ages = run(hv.CsGPMirror, 400, 60, "D", rr=27)
    sf_streak, ink_streak = m.len_px, sum(inks[100:]) / len(inks[100:])
    # 可達性自證：呢格場景究竟有冇「重生時仲拖住舊筆」？0 次 ⇒ ⑤b 係假綠（⑤ 用 0 G 就係呢個下場）
    coin = [0]
    orig_rs = CsFieldPort._respawn

    def counting(self, q, sgn):
        if q["pdrawn"]:
            coin[0] += 1
        return orig_rs(self, q, sgn)
    CsFieldPort._respawn = counting
    for _ in range(400):
        m.update(60, "D", 0, 27, 33)
        port.step(m, 33)
    CsFieldPort._respawn = orig_rs
    for _ in range(60):
        m.update(40, "D", -19, 0, 33)
        port.step(m, 33)
    for _ in range(600):
        m.update(0, "P", 0, 0, 33)
        port.step(m, 33)
    check("⑤b 長丝退場 residual=0（重生只換位置／深度，唔准換記憶）",
          sf_streak > hv.CS_DOT_LEN and coin[0] > 0 and port.ink == 0,
          f"丝長 sf={sf_streak} px（>{hv.CS_DOT_LEN} 先有舊筆拖到離帶）ink 後段={ink_streak:.0f} "
          f"重生拖舊筆={coin[0]} 次 退場後 ink={port.ink}")

    # ⑥ 長程穩定（§155d 嗰條「跑到 ~1800 幀屏上亮粒歸零」家族嘅守門）：混合訊號 3000 幀
    mm = hv.CsGPMirror()
    port = CsFieldPort()
    worst, zero_frames = 1 << 30, 0
    for i in range(3000):
        spd = 30 + (i // 300) * 20 % 100
        rl = (12 if (i // 150) % 3 == 0 else (-14 if (i // 150) % 3 == 1 else 0))
        rr = (17 if (i // 210) % 2 else 0)
        mm.update(spd, "D", rl, rr, 33)
        port.step(mm, 33)
        if i > 300:
            worst = min(worst, port.ink)
            zero_frames += 1 if port.ink == 0 else 0
    check("⑥ 3000 幀混合訊號 ⇒ ink 從唔貼零、亦唔准爆（無條碼堆積）",
          worst > 50, f"ink 最小值={worst} 零幀數={zero_frames} 落筆={port.stat_px}")

    # ⑥b 接 ⑥ 之後退場：**翻號之後**先至係 self-erase 真正嘅考驗（每一次 rl 由 +12 變 −14
    #     ＝成場反號，舊筆方向只存在憑證 psgn 裡面）。本批第三槍（`cs_respawn` 清咗 psgn）
    #     喺 ①～⑥ 全部唔響：因為嗰時 ink 照有、worst 照 >50，渣係**累積**而 ⑥ 冇收口賬。
    #     ⇒ 判詞必須有「退到零」呢一條，唔准只睺「有冇嘢睇」。
    for _ in range(600):
        mm.update(0, "P", 0, 0, 33)
        port.step(mm, 33)
    check("⑥b 3000 幀翻號之後退場 ⇒ residual=0（旧筆方向只准存在憑證 psgn 內）",
          port.ink == 0, f"退場後 ink={port.ink}（>0 即每粒離帶漏 ln−1 格餘渣）")

    # ⑦ 推送賬（§159 新增嘅成本維度只有 Y 帶高：X 恆全寬 ⇒ 橫漂構造上唔入呢條賬）
    _, pc, _, _ = run(hv.CsGPMirror, 400, 60, "D")
    _, ps, _, _ = run(hv.CsGPMirror, 400, 60, "D", rr=27)
    rc, rs_ = pct(pc.rows_log[50:], 95), pct(ps.rows_log[50:], 95)
    check("⑦ 推送帶高有界（巡航／長丝兩格 p95 都要 < 全屏 466 ⇒ 星場唔准獨食成條推送）",
          0 < rc < SCREEN and 0 < rs_ < SCREEN,
          f"巡航 rows p50={pct(pc.rows_log[50:], 50)} p95={rc}｜長丝 p50={pct(ps.rows_log[50:], 50)} p95={rs_}"
          f"（×0.06 ms/行＝本檔 §131 推送模型）")

    if trace:
        print(f"[trace] ① 0 G 巡航 ink 逐 20 幀：{[v for v in inks][::20][:20]}")
    print(f"[port] 池={N_PART} 粒／{SCREEN}² 場 "
          f"常數來源=hud_simulator_v2（由 cs_mirror_vs_firmware() 對帳固件）")
    if bad:
        print(f"[port] !! {len(bad)} 條 FAIL：{bad}")
        return 1
    print("[port] 全部通過")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
