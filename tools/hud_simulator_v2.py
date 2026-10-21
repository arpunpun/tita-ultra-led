#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HUD 枱架模擬器 V2 — 介面全面重塑（深色主题＋新分組），引擎照用 V1，外加劇本／雷達／燒錄三粒 tab。

原理（V2 唔另起爐灶，红线 8 口徑）：
  * 介面重塑＝V2 **唔 call V1 嘅 __init__ 佈局**，自砌深色主题＋13 個重新分組嘅 tab；
    但控件 helper（slider/check/spin/option/preset/push/toggle_conn/poll_stat）、
    Sender、位表派生、LedLinkProbe、§26 LED 十步、build_log_tab／build_frame_tab／
    build_config_tab 全部係 v1.App 方法原粒接駁 ⇒ 幀路徑（collect→pack_frame→
    0xA5A55A 信封）同 V1 逐 byte 相同，固件零改。
  * 新功能分區：
      ① 「姿態環劇本」— AeroGyro 時序劇本引擎＋G 值鏡像面板（§146–§152 星場年代起家，
        §172 用家直令改口徑：粒子流全刪、G force 改做規格書 mode 7 姿態環）。
      ② 「星系雷達」— BleGalaxyRadar 嘅 ~BLE 命令面＋[BG] 取證视图（§151–§153）。
      ③ 「構建／燒錄」— env 由 platformio.ini 派生，背景線程跑 pio／esptool（GUI 唔凍死）；
        燒錄前置檢查照用家 memory 嘅四條紅線逐條落：四片齊先准燒（firmware 獨吞 0x0＝
        變磚案）、自動閂返自己 Sender 交還串口、lsof／pgrep 見第三者即拒（搶枱架案）、
        --no-compress 唔帶 -z（argparse 打架案）；成敗只判 exit code 唔准 grep 輸出
        （假 21/21 案）；每次 job 開頭落一格 git HEAD ⇒ 「燒出嚟嘅係邊份樹」有數得下。
      ④ 劇本包 15 條：姿態環 5＋行車工況 4（城市衝街停/高速巡航/山路連彎/泊車入位）＋
        充電全流程＋AP 全程＋警示燈光 4（AEB/BSM/夜燈循環/胎壓突發）。
  * ⚠ 劇本引擎係**疊加語義**：每 tick 只寫劇本列明嘅欄入现有 tk 變數（其他欄持原值），
    再 push() 行 V1 唯一幀路徑 ⇒ 唔會喺工具度另砌幀路；用家隨時人手接手拉 bar，
    「幀解碼對帳」對劇本輸出同樣生效。

新增功能邊界（構造上答唔到嘅嘢，先講明，唔准當已證）：
  * G 鏡像面板係「預測板會算到嘅 Q8 G／俯仰 px／盤面翻滾角／色表」，依據係
    逐字抄 src/AeroGyro.cpp `updateTelemetry()` 嘅整數路徑（同干常數、C 截斷除法、
    EMA 微步、D 檔淡入閘、幀距鉗 8..250ms）。板嘅幀距同工具 tick 唔同步 ⇒ 鏡像
    係同干訊號衛生下嘅**參考值**，收口只准睺板上實測（[AG]／[FRAMESTAT] 取證行）。
    ⚠ §172 起規格書＝ /Users/arpunpun/Downloads/esp32_466x466_g_force_hud.html 嘅
    `drawMode7AeroGyro()`：粒子池／流速 flow／丝長 sf／剪切 shear／深度 dq 五條路徑
    全部連同 CyberStarfield 一齊刪走，呢度唔准留低第二份口徑（留低就係錯判詞）；
    mode 7 得返兩條幾何賬（橫 G→成盤旋轉、縱 G→梯級平移）＋一条色賬（|G|² 平方閘），
    而**車速構造上唔係輸入**（HTML mode 7 冇食 speed ⇒ 鏡像 update() 冇 speed 參數，
    selfcheck 閘 7a 直接釘住呢條結構）。
  * AG_LAT_SIGN／AG_ROLL_K_Q16／AG_PITCH_PX_PER_G／AG_DISP_CEIL_Q8 全部係裸 #define
    （冇 #ifndef、~CFGSET 改唔到）⇒ 要 A/B 只能重燒，本工具只反映固件出廠值。
  * 星系雷達嘅**粒子資料只能嚟自真 BLE 廣播**（noteAdvertised 由車況鏈順風車轉交，
    TeslaSerial.cpp:132）⇒ 串口層構造上注入唔到假廣播；本 tab 只控制同觀察
    ~BLE／~BLE=burst／~BLE=win=0|1 呢四條命令鏈。
  * 編譯閘：本檔**唔抄 env 清單**（抄就係 platformio.ini 以外嘅第二份真相，§170 嗰輪
    就係呢度寫死「冇一條 env 同時開兩粒」而 platformio.ini 已有 `-bgalaxy-rdiag`／
    `-charge` 兩條齊開嘅組 ⇒ 判詞變「要多燒一份」）。揀環境時嘅真實旗標一律睺
    「構建／燒錄」tab status 行——佢由 `_bf_flags_show()` 即時讀 platformio.ini。

用法（⚠ 同 V1 一樣必須用 brew python；系統 Tk 8.5 有空白窗 bug）：
    /opt/homebrew/bin/python3 tools/hud_simulator_v2.py        # 圖形介面（V1＋新 tab）
    /opt/homebrew/bin/python3 tools/hud_simulator_v2.py --selfcheck
        # 唔開 Tk、唔開串口：斷言 G 鏡像整數路徑＋劇本值域，再委托 V1 selfcheck。

回退：V2 只加唔改 — 殺咗 V2 直接跑 tools/hud_simulator.py 就係 V1，板完全無感。
"""
import glob
import inspect
import math
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time
import tkinter as tk
from pathlib import Path
from tkinter import ttk

import hud_simulator as v1
from hud_simulator import GEAR_RAW  # 檔位名→raw76 值（P=1/R=2/N=3/D=4）唯一來源

REPO_ROOT = Path(__file__).resolve().parents[1]

# ============================================================================
# 構建／燒錄（V2 新功能 ③）：一切口徑照用家嘅實測 recipe（2026-10-11～10-18 血案帳）
#   紅線：
#   1) 唔准只燒 firmware.bin 落 0x0（燒爆 bootloader ⇒ 黑屏變磚）⇒ 四片齊燒先放行；
#   2) 燒錄前串口必須自由：本工具自己嘅 Sender 先閂（toggle_conn 有 join，唔留
#      「GUI 已閂、串口未釋放」窗口），再 lsof／pgrep 查第二把 handle／第二個 session；
#   3) 手動救援路徑用 write_flash --no-compress（圧縮 stub 寫 2.2 MB app 會喺隨機
#      百分比撕斷 USB-JTAG），而 --no-compress 同 -z 同場會 argparse 打架 ⇒ 唔准放 -z；
#   4) 每次 job 開頭落一格 git HEAD 證據：shared worktree 會被其他 session 中途改樹，
#      「以為燒咗邊份」唔算數，燒出嗰一刻嘅 HEAD 先算數。
# ============================================================================
ESPTOOL_PY_DIR = Path.home() / ".platformio" / "packages" / "tool-esptoolpy"
BOOT_APP0_FALLBACKS = [
    REPO_ROOT / ".pio/build/{env}/boot_app0.bin",
    Path.home() / ".platformio/packages/framework-arduinoespressif32"
          "/tools/partitions/boot_app0.bin",
]


def parse_pio_envs(ini_text: str):
    """platformio.ini → [{name, extends, flags}]（含 continuation 行）。
    清單只准由呢度派生（同 V1 位表食 Raw76Codec.cpp 同一條紀律）：新 env 落.ini
    即喺面板見到，唔准喺本檔硬编码第二份 env 名單。"""
    envs = {}
    order = []
    section = None
    last_key = None
    for raw_line in ini_text.splitlines():
        line = raw_line.rstrip()
        if not line or line.lstrip().startswith(("#", ";")):
            continue
        m = re.match(r"^\[([^\]]+)\]$", line)
        if m:
            section = m.group(1)
            last_key = None
            if section.startswith("env:"):
                name = section[4:]
                envs.setdefault(name, {"name": name, "extends": "", "flags": []})
                if name not in order:
                    order.append(name)
            else:
                section = None            # 唔係 [env:*]（[env]/[common]/[platformio]）⇒ 唔收
            continue
        if section is None or not section.startswith("env:"):
            continue
        cur = envs[section[4:]]
        stripped = line.lstrip()
        if raw_line[:1] in (" ", "\t") and stripped and last_key:   # continuation 行
            kv = stripped
        else:
            m2 = re.match(r"^(\w[\w.]*)\s*=\s*(.*)$", stripped)
            if not m2:
                last_key = None
                continue
            last_key = m2.group(1)
            kv = m2.group(2)
            if last_key == "extends":
                cur["extends"] = kv.strip().replace("env:", "")
                continue
        if last_key == "build_flags":
            for tok in kv.split():
                if tok.startswith("-D"):
                    cur["flags"].append(tok)
    for e in envs.values():                                 # extends 鏈合并（顯示用）
        seen = set(e["flags"])
        parent = e["extends"]
        hops = 0
        while parent in envs and hops < 8:
            for tok in envs[parent]["flags"]:
                if tok not in seen:
                    e["flags"].append(tok)
                    seen.add(tok)
            parent = envs[parent]["extends"]
            hops += 1
    return [envs[n] for n in order if n in envs]


def parse_board_flash_size(ini_text: str):
    m = re.search(r"^\s*board_upload\.flash_size\s*=\s*(\S+)", ini_text, re.M)
    return m.group(1) if m else "8MB"


def plan_images(build_dir: Path, env_name: str):
    """四片清單 (addr, path)；任何一片缺席 ⇒ 回傳 missing，燒錄直接拒（紅線 1）。"""
    want = [("0x0", build_dir / "bootloader.bin"),
            ("0x8000", build_dir / "partitions.bin"),
            ("0xe000", None),                               # boot_app0：兩個候選位置
            ("0x10000", build_dir / "firmware.bin")]
    pairs, missing = [], []
    for addr, p in want:
        if p is None:
            hit = None
            for cand in BOOT_APP0_FALLBACKS:
                q = Path(str(cand).format(env=env_name))
                if q.exists():
                    hit = q
                    break
            if hit is None:
                missing.append(f"{addr}:boot_app0.bin")
                continue
            p = hit
        if p.exists():
            pairs.append((addr, p))
        else:
            missing.append(f"{addr}:{p.name}")
    return pairs, missing


def esptool_argv(port, pairs, flash_size, baud="460800"):
    """手動救援命令：--no-compress（唔帶 -z，紅線 3）＋pio 同款 dio/80m/size。"""
    argv = [sys.executable, "-m", "esptool", "--chip", "esp32s3",
            "-p", port, "-b", baud,
            "write_flash", "--no-compress",
            "--flash_mode", "dio", "--flash_freq", "80m",
            "--flash_size", flash_size]
    for addr, p in pairs:
        argv += [addr, str(p)]
    return argv


class BuildJob(threading.Thread):
    """一條子工（pio run／esptool）喺背景線程跑，逐行吐返俾 GUI 水位餵。
    ⚠ 同 §26「主線程唔准直接寫串口」同一條教訓：構建／燒錄動輒幾十秒到幾分鐘，
    喺 Tk callback 直接 subprocess.run 就係成個 GUI 凍死要 Ctrl-C。"""

    def __init__(self, argv, label, env_extra=None):
        super().__init__(daemon=True)
        self.argv = list(argv)
        self.label = label
        self.env_extra = env_extra or {}
        self.lines = []
        self._lock = threading.Lock()
        self.rc = None
        self.done = threading.Event()
        self._proc = None
        self._killed = False     # kill() 喺 Popen 未起時收到嘅請求 ⇒ run() 起完即刻補殺

    def _append(self, text):
        with self._lock:
            self.lines.append(text)

    def tail(self, idx):
        """由絕對序號 idx 攞新行＋新水位。job 行唔截頭（一次構建幾千行，量級安全）；
        截頭發生喺 GUI Text widget 嗰邊（見 _bf_poll 4000 行上限）。"""
        with self._lock:
            idx = max(0, min(idx, len(self.lines)))
            return list(self.lines[idx:]), len(self.lines)

    def run(self):
        env = dict(os.environ)
        env.update(self.env_extra)
        try:
            p = subprocess.Popen(self.argv, cwd=str(REPO_ROOT),
                                 stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                 text=True, bufsize=1, env=env,
                                 start_new_session=True)
            self._proc = p
            # ⚠ kill() 可能喺 job.start() 之後、Popen 未起時就收到（_proc 仲係 None
            #   ⇒ 舊寫法直接 return，殺 requests 落街、細工照起＝孤兒食串口）。
            #   起完即補殺：直接 SIGKILL 成組（呢度唔再行 TERM 週期，收工指令已等咗）。
            if self._killed:
                self._append("[bf] kill 請求早過 Popen ⇒ 起完即刻 SIGKILL")
                self._escalate_sigkill()
            for line in p.stdout:
                self._append(line.rstrip("\n"))
            p.wait()
            self.rc = p.returncode          # ⚠ 判成敗只准睺 exit code，唔准 grep 輸出
        except FileNotFoundError as e:      #（2026-10-18 教訓：error 字樣都係 grep 嘅內容）
            self._append(f"[bf] 命令搵唔到: {e}")
            self.rc = -1
        except Exception as e:
            self._append(f"[bf] job 異常: {type(e).__name__}: {e}")
            self.rc = -1
        finally:
            self.done.set()

    def kill(self):
        """送 SIGTERM 俾**成組**子工（`start_new_session` ⇒ pgid 就係 p.pid）。
        ⚠ 只送 TERM 唔夠：esptool 喺 USB bulk 環迴可以完全唔理 signal，job 永遠
          `done` 唔到 ⇒ 構建／燒錄掣永遠 disabled、端口繼續俾呢粒孤兒食住（下一条
          燒錄命令就食 lsof／端口busy，即 `_bf_precheck` ③ 嗰個根因）。故 3 s 後
          未收工就升格 SIGKILL。"""
        p = self._proc
        if p is None:
            self._killed = True    # 細工未起 ⇒ 記低請求，run() Popen 之後補殺
            return
        if p.poll() is not None:
            return
        try:
            os.killpg(os.getpgid(p.pid), signal.SIGTERM)
            self._append("[bf] 已送 SIGTERM（pio／esptool 收工中）")
        except ProcessLookupError:
            return
        t = threading.Timer(3.0, self._escalate_sigkill)
        t.daemon = True      # 唔准拖住收工程（升格唔到就由 kill_and_wait 親手做）
        t.start()

    def _escalate_sigkill(self):
        p = self._proc
        if p is None or p.poll() is not None:
            return
        try:
            os.killpg(os.getpgid(p.pid), signal.SIGKILL)
            self._append("[bf] SIGTERM 冇收工 ⇒ 已 SIGKILL（端口釋放）")
        except ProcessLookupError:
            pass

    def kill_and_wait(self, grace=1.0):
        """收窗口徑：程序就 exit，daemon Timer 一齊死 ⇒ 升格必須喺呢度親手做，
        否则 SIGTERM 冇郁嘅 esptool 正好變返自己嗰個「串口俾人食緊」。"""
        self.kill()
        if self.done.wait(grace):
            return
        self._escalate_sigkill()
        self.done.wait(grace)


def run_capture(argv):
    """主線程以外先准用呢個做**只讀**小查（git/lsof/pgrep 都係毫秒級）；
    長工一律 BuildJob，唔准喺呢度 block。"""
    try:
        r = subprocess.run(argv, cwd=str(REPO_ROOT), capture_output=True,
                           text=True, timeout=5)
        return r.returncode, (r.stdout or "").strip()
    except Exception as e:
        return -1, f"({e})"

# ============================================================================
# AeroGyro §172「戰鬥機陀螺儀姿態環」鏡像（逐字照抄 src/AeroGyro.cpp
#   `updateTelemetry()` 嘅整數運算：幀距鉗 → 淡入/淡出 → G EMA → 俯仰／翻滾 → 色表）
#   ⚠ 錨點一律用 #define 名／段名，唔准寫行號（行號隨後續改動漂移，§157／§158／§162
#     已各食過一輪）。
#   呢批 AG_* 係固件常數嘅第二份抄手 ⇒ 由 selfcheck 閘 0`ag_mirror_vs_firmware()`
#     逐格對帳，唔准靠人眼跟。
#   ⚠ 呢度冇粒子池／flow／丝長 sf／剪切 shear／深度 dq——五條全部屬 §158 平行剪切場，
#     §172 用家直令「賽博粒子流全面刪除」⇒ mode 7 嘅形態就係 f(bank, pitch, level, fam)
#     四粒輸入嘅純函數；留低任何一條舊賬都係第二份口徑（＝錯判詞）。
# ============================================================================
AG_ACCEL_NUM_Q8 = 128      # raw·128/15 ≡ raw/30 G
AG_ACCEL_DEN = 15
AG_G_CEIL_Q8 = 768         # ±3.0G 總線衛生鉗（raw ±127 ⇒ 理論 ±4.2 G）
AG_FB_MIN_Q8 = 8           # §159 仲裁閘：|raw76 g_q8| < 呢格 ⇒ 該軸食推算兜底
AG_FB_MIN_SPEED_KMH = 20   # §159 餵方閘：車速 < 呢度 ⇒ 橫向兜底餵 0（判詞③要嘅就係 20–30 km/h 彎道）
AG_TAU_LON_MS = 90         # 縱向 EMA τ（§157 定低嘅 90 ms 一階常數，§172 原值搬嚟 ⇒ 城市 0–60 跟手）
AG_TAU_LAT_MS = 90
AG_LEVELS = 16             # 淡入淡出級數
AG_FADE_STEP_PER_S = 8     # 每秒 8 級 ⇒ 入/退場 2 s
AG_PUSH_MIN_MS = 33        # 自主補推最小間隔 ≈30 Hz
AG_FRAME_DT_MIN = 8        # 幀距鉗位下限（固件係 `ag_clampi((int)dt, 8, 250)` 字面量，冇 #define）
AG_FRAME_DT_MAX = 250      # 幀距鉗位上限（同上）

# ---- 姿態映射（HTML bankAngle = −g_lat·0.45 rad／pitchPx = g_lon·55）----
AG_ROLL_K_Q16 = 4694       # 0.45 rad 換 Q16 角 ⇒ 1 G 傾 25.8°
AG_PITCH_PX_PER_G = 55     # 1 G 落 55 px（HTML 逐字）
AG_LAT_SIGN = +1           # 未收口：accelLateral 正負未對過駕駛員視角 ⇒ 符號 A/B 旋鈕
AG_DISP_CEIL_Q8 = 384      # 姿態顯示鉗 ±1.5 G（HTML 兩粒滑桿範圍，唔係總線鉗位）

# ---- 色表閘（鐵律 2：|G|² 平方比較，唔開 sqrt；次序照 HTML getThemeColors）----
AG_G2_RED_Q16 = 59148      # |G|>0.95 ⇒ 紅（0.95²×65536）
AG_G2_AMBER_Q16 = 19828    # |G|>0.55 ⇒ 琥珀
AG_REGEN_Q8 = -115         # g_lon ≤ −0.45 G ⇒ 綠（回收）；閘喺紅之後、琥珀之前

# ---- 幾何／推送帶（本檔只用嚟計「每幀成本」同中央淨空呢兩條賬；updateTelemetry 唔食）----
#   ⚠ 呢批照抄係**改名陷阱**：固件把粒常數改名或刪走，下面 `ag_mirror_vs_firmware()`
#     嘅殭屍欄就報，唔准靠人眼跟（同 CS 年代一條理）。
AG_SCREEN = 466            # 面板邊長
AG_C = 233                 # 圓心（HTML CENTER = 233，同板同制）
AG_R_OUT = 212             # 落筆閘：圓盤外沿（`AG_R_OUT2` 係表達式 ⇒ 呢度唔抄，抄就係殭屍欄）
AG_R_RING = 205            # 外圈陀螺環半徑（233−28）
AG_R_RING2 = 206           # lineWidth 2 ⇒ 整數只能兩圈 ⇒ 推送帶恆等 2·206+1 行
AG_TH_PER_DEG_Q16 = 182    # 65536/360 ⇒ 每度誤 0.022°，細過弦表 0.352° 量子
AG_TICK_DEG = 15           # 24 條刻度
AG_TICK_MAJOR_DEG = 45     # 8 條粗（deg%45==0）
AG_R_TICK_OUT = 205        # 粗細共用外端（=環半徑，刻度由環向內生）
AG_R_TICK_IN_MAJ = 193     # 粗刻度跨 12 px
AG_R_TICK_IN_MIN = 199     # 幼刻度跨 6 px
AG_TICK_W_MAJ = 2
AG_LAD_N = 7               # 俯仰梯 −3..3
AG_LAD_STEP_PX = 36
AG_LAD_IN_MAJ = 86         # innerClearance ⇒ 中央淨空係**幾何**，唔係「畫咗再遮」
AG_LAD_IN_WNG = 98         # 86+12
AG_LAD_OUT_HOR = 173       # 155+18：地平線外端
AG_LAD_OUT = 155           # outerLadder
AG_LAD_TAPER = 10          # 外端隨 |step| 縮 10 px/級
AG_LAD_DROP = 7            # 內端指向地平線嘅短豎
AG_LAD_SKIP = 188          # |ladderY| > 233−45 ⇒ 呢一級唔畫（HTML 原條閘）
AG_LAD_W_HOR = 2           # HTML 2.5/1.5 ⇒ 整數只能 2/1
AG_LAD_W_WNG = 1
AG_TIER_RING = 45          # HTML alpha 0.45 ⇒ 我哋只有「查表位置」，鐵律 4 唔准混合
AG_TIER_WING = 55
AG_TIER_BAR = 100          # 地平線＋粗刻度＝primary 實色
AG_MINOR_MIN_LEVEL = 8     # 幼刻度（具名暗灰）喺淡入过半先至有


# ============================================================================
# §159 推算兜底「餵方」鏡像（NaviUI.cpp 姿態環段，唔係 AeroGyro.cpp 嗰半邊）
# ----------------------------------------------------------------------------
# 點解餵方都要抄：用家板上判詞②「只有向前加速有 G force 反應」＋判詞③「20–30 km/h 轉彎
#   完全冇反應」兩條嘅**修法都喺呢度**（raw76 橫向嗰欄構造上近零 ⇒ 由舵角＋車速補一份
#   同刻度嘅數）。如果枱架只抄 AeroGyro 嗰半邊，面板就會永遠食 raw76=0 ⇒ 判詞③喺枱架
#   構造上測唔到，用家上板先見到「有反應」——呢種「枱架講冇、板講有」嘅落差正正係紅線 8
#   想殺死嘅嘢，所以餵方必抄。
#   §172 口徑：呢成組原本掛喺 CyberStarfield 名下去答呢三條判詞；粒子流已全面刪除，
#   但**訊號來源嘅決定唔隨佢死**（承接者係姿態環）⇒ 欄名一律改食 AG_FB_*，物理式逐字唔改。
# ⚠ 命名刻咁用 **FB_***／**GM_*** 唔用 AG_*：呢批唔係 AeroGyro.h 嘅欄（佢哋喺 NaviUI.h／
#   NaviUI.cpp），加 AG_ 前綴會令 `ag_mirror_vs_firmware()` 以為要喺檔頭搵到佢哋 ⇒ 假 mismatch。
#   對帳由第二條式（FB_MIRROR_PAIRS）獨立負責。
# ============================================================================
FB_LON_TIC_PER_MS = 849     # tic = Δv(km/h)·849/Δt(ms)（= Δv/3.6 /Δt·1000 /9.81 ·30 嘅整數式）
FB_G_TIC = 30.0             # G → raw76 tic（同 AG_ACCEL_NUM_Q8/AG_ACCEL_DEN 嗰條刻度）
FB_RAD_PER_DEG = 0.01745329252
FB_G_ACCEL = 9.81
GM_MIN_DT_MS = 50           # ⇄ NaviUI.h（Δv 樣本下限：低於呢度算唔到導數）
GM_MAX_DT_MS = 500          # ⇄ NaviUI.h（Δt 上限：隔太耐嘅兩格唔准當「急加速」）
GM_SAMPLE_HOLD_MS = 400     # ⇄ NaviUI.h（一次 Δv 嘅新鮮期，過咗 target 歸零）
GM_STEER_RATIO = 10.3       # ⇄ NaviUI.h（方向盤齒比 ⇒ 前輪角）
GM_WHEELBASE_M = 2.875      # ⇄ NaviUI.h（Model 3/Y 軸距）
FSD_STEER_CEIL_DEG = 360.0  # ⇄ NaviUI.cpp（訊號衛生閘；本批**只借用**，唔碰光毯幾何＝紅線 3）


def ag_fallback_state() -> dict:
    """固件嗰五隻 static 變數嘅鏡像容器（面板每次 Start／連接要 reset 一次）。"""
    return {"v_prev": -1, "v_seen_ms": 0, "lon": 0, "lon_ms": 0, "lat": 0}


def ag_fallback_tics(st, speed_kmh, gear, steer_deg, now_ms):
    """§159 推算兜底：回 (fb_lon_tic, fb_lat_tic)，單位同 raw76 兩欄（÷30≈G）。
    st 當固件嘅 static（跨幀持有）⇒ 面板每 tick 帶同一份跑，唔准每次新建。
    ⚠ 呢度只算**輸入**：仲裁（一次取大）＋EMA 全部留喺 AgGPMirror，度兩次 EMA＝τ 翻倍。
    ⚠ 縱向係「衝量」（車速欄整數 km/h）⇒ 過咗新鮮期必須歸零，唔准講成持續 G；
      橫向係「連續量」⇒ 每幀照算（穩態過彎舵角恆定，用「有冇變化」判新會構造上誤殺）。"""
    if gear != "D":
        st.update(v_prev=-1, v_seen_ms=0, lon=0, lon_ms=0, lat=0)
        return 0, 0
    v = int(speed_kmh)
    if v != st["v_prev"]:
        if st["v_prev"] >= 0 and st["v_seen_ms"]:
            dtv = int(now_ms - st["v_seen_ms"])
            if GM_MIN_DT_MS <= dtv <= GM_MAX_DT_MS:
                st["lon"] = clampi(cdiv((v - st["v_prev"]) * FB_LON_TIC_PER_MS, dtv), -127, 127)
                st["lon_ms"] = now_ms
            elif dtv > GM_MAX_DT_MS:
                st["lon_ms"] = 0        # 陳舊對（熄屏返嚟）：寧可冇數，唔造假 G
        st["v_prev"] = v
        st["v_seen_ms"] = now_ms
    if st["lon_ms"] and int(now_ms - st["lon_ms"]) >= GM_SAMPLE_HOLD_MS:
        st["lon"] = 0
        st["lon_ms"] = 0
    s = clampi(float(steer_deg), -FSD_STEER_CEIL_DEG, FSD_STEER_CEIL_DEG)
    v_mps = v / 3.6
    g_lat = clampi(v_mps * v_mps *
                   math.tan((s / GM_STEER_RATIO) * FB_RAD_PER_DEG) /
                   (GM_WHEELBASE_M * FB_G_ACCEL), -3.0, 3.0)
    #   符號口徑（餵方定義，環唔再反）：舵角＋＝向右彎＝橫 G＋；翻向由 AG_LAT_SIGN 一粒管。
    #   ⚠ C 做嘅係 `(int8_t)(g*30.0f)`＝向零截斷 ⇒ int() 同式。
    st["lat"] = 0 if v < AG_FB_MIN_SPEED_KMH else int(g_lat * FB_G_TIC)
    return st["lon"], st["lat"]


# ============================================================================
# 鏡像常數 ⇄ 固件 `#define` 逐格對帳（把上面嗰份「改咗固件就要跟住改」嘅註解紀律
#   收做 `--selfcheck` 一條硬閘）
# ----------------------------------------------------------------------------
# 點解要機械化和解：上面成批 AG_* 係固件常數嘅**第二份抄手**，而面板 pitch／bank／色表
#   全部由佢哋派生 ⇒ 固件郁咗一粒常數、呢度冇跟，枱架就照錯嘅常數吐「預測值」，用家
#   攞住錯嘅預期去對板上 `[AG]` ⇒ 錯嘅判詞比冇判詞更糟（同 V1 `temp_line()` 改口徑
#   嗰條紀律同一樣）。舊寫法只靠人眼逐行睇註解，呢度改做 selfcheck 即時讀返固件檔頭。
# ⚠ 正則只收「值係純整數字面量」嘅 #define：`(212 * 212)`／`((v) >> 8)` 呢類表達式一律
#   唔收 ⇒ 寧可少比一格，唔准比分錯格（收錯值就係假對帳，仲壞過冇對帳）。
# ============================================================================
AG_DEFINE_RE = re.compile(
    r'^\s*#\s*define\s+(AG_[A-Z0-9_]+)\s+\(?\s*([+-]?\d+)[uUlL]?\s*\)?\s*(?://.*)?$',
    re.M)
# 幀距鉗位喺固件係**字面量**（`updateTelemetry()` 入面 `ag_clampi((int)dt, 8, 250)`，
#   冇 #define）⇒ 呢兩粒要食多一條式先至對得到帳。
AG_DT_CLAMP_RE = re.compile(
    r'ag_clampi\(\s*\(\s*int\s*\)\s*dt\s*,\s*(\d+)\s*,\s*(\d+)\s*\)')
# §159 餵方（NaviUI 姿態環段）刻度：同一條紀律、多兩條式（int 帶 u 後綴／float 帶 f 後綴都要收）。
#   ⚠ 呢度**容許** float 係有條件嘅：GM_STEER_RATIO／GM_WHEELBASE_M 喺固件就係浮點，
#     鏡像照抄做 float，比對用 1e-9 絕對差；唔准借此放寬上面 AG_* 嗰條「只收整數」閘。
#   ⚠ 每粒常數**各自一條式**（名入喺 pattern 度）：用一條通用式 search 會命中檔頭任何
#     一個 `#define X 1.5f`，嗰種「對到帳」係假嘅（比唔到實名就係冇對過）。
FB_MIRROR_PAIRS = (("GM_MIN_DT_MS", "int"), ("GM_MAX_DT_MS", "int"),
                   ("GM_SAMPLE_HOLD_MS", "int"), ("GM_STEER_RATIO", "float"),
                   ("GM_WHEELBASE_M", "float"), ("FSD_STEER_CEIL_DEG", "float"))


def fw_navi_def_re(name: str, kind: str):
    if kind == "int":
        return re.compile(r'^\s*#\s*define\s+' + name +
                          r'\s+\(?\s*([+-]?\d+)[uUlL]?\s*\)?\s*(?://.*)?$', re.M)
    return re.compile(r'^\s*#\s*define\s+' + name +
                      r'\s+\(?\s*([+-]?\d+(?:\.\d+)?)f?\s*\)?\s*(?://.*)?$', re.M)


def load_fw_ag_defines(path: Path) -> dict:
    """name -> int：固件 `AeroGyro.h` 嘅純整數 `#define AG_*`。攞唔到檔就回空表
    （空表由 selfcheck 嗰邊嘅覆蓋下限閘住，唔准默默變「全部通過」）。"""
    try:
        txt = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return {}
    return {m.group(1): int(m.group(2)) for m in AG_DEFINE_RE.finditer(txt)}


def ag_mirror_vs_firmware():
    """回 (對帳格數, 唔啱清單 [(欄名, 鏡像值, 固件值)], 殭屍欄清單)。
    ⚠ 格數必須一齊回傳畀 selfcheck 釘下限：正則失效／檔頭改結構 ⇒ 共同欄為零 ⇒
      「冇 mismatch」構造上會假 OK（同 §158「讀取證面前先設護欄」一口徑）。"""
    fw = load_fw_ag_defines(REPO_ROOT / "src" / "AeroGyro.h")
    mirror = {k: v for k, v in globals().items()
              if k.startswith("AG_") and isinstance(v, int) and not isinstance(v, bool)}
    shared = sorted(set(mirror) & set(fw))
    bad = [(k, mirror[k], fw[k]) for k in shared if mirror[k] != fw[k]]
    n = len(shared)
    try:
        cpp = (REPO_ROOT / "src" / "AeroGyro.cpp").read_text(
            encoding="utf-8", errors="replace")
    except OSError:
        cpp = ""
    m = AG_DT_CLAMP_RE.search(cpp)
    if m:
        n += 2
        if int(m.group(1)) != AG_FRAME_DT_MIN:
            bad.append(("AG_FRAME_DT_MIN", AG_FRAME_DT_MIN, int(m.group(1))))
        if int(m.group(2)) != AG_FRAME_DT_MAX:
            bad.append(("AG_FRAME_DT_MAX", AG_FRAME_DT_MAX, int(m.group(2))))
    # 鏡像有、固件 #define 冇嘅欄名（固件改名／刪咗粒常數，而呢度照抄舊值）：
    #   呢啲欄對唔住數（唔喺 shared 入面），所以要另外回傳，唔准靠「唔比較」當無事發生。
    orphan = sorted(set(mirror) - set(fw) - {"AG_FRAME_DT_MIN", "AG_FRAME_DT_MAX"})
    # —— §159 餵方對帳（第二條式）：兜底估算器嘅刻度住喺 **NaviUI.h／NaviUI.cpp**，
    #   唔係姿態環檔頭 ⇒ 食多一條 float 都收嘅式，逐粒實名釘住。餵方郁咗而呢度冇跟，
    #   枱架就會吐一個板上永遠唔會出現嘅 fb_lat ⇒ 判詞③（彎道有冇反應）嘅驗證直接失效。
    navi_txt = ""
    for rel in ("src/NaviUI.h", "src/NaviUI.cpp"):
        try:
            navi_txt += (REPO_ROOT / rel).read_text(encoding="utf-8", errors="replace")
        except OSError:
            pass
    n += len(FB_MIRROR_PAIRS)
    g = globals()
    for name, kind in FB_MIRROR_PAIRS:
        m2 = fw_navi_def_re(name, kind).search(navi_txt)
        if m2 is None:
            bad.append((name, g[name], "NaviUI 度搵唔到呢粒 #define"))
            continue
        want = float(m2.group(1)) if kind == "float" else int(m2.group(1))
        got = float(g[name])
        if abs(got - want) > (1e-9 if kind == "float" else 0):
            bad.append((name, g[name], want))
    return n, bad, orphan


# ============================================================================
# 跨模組色值零重疊閘（§168 硬閘机械化，§170 補帳）
# ----------------------------------------------------------------------------
# 三粒 direct-fb 場作者（AG 姿態環／BG 雷達／CF 充電向心場）嘅 self-erase 判據都係
#   「`*px == 上幀呢度畫嘅色` 先擦」⇒ 兩張色表只要有**一格同值**，喺檔位交替／淡入淡出
#   重疊嘅窗口就會擦走別人啱啱畫咗嘅一筆（§152 條碼堆積同一類根因，唔係审美問題）。
#   呢條規則已經實際踩過兩手：§168 舊稿 0x0861 正好 == BG_LUT[UNKNOWN][3]、§170 規格書
#   0x47FF 正好 == 星場青表末格——兩手都靠目測先食到。
# ⚠ `src/ChargeEnergyField.h` 檔頭白纸黑字寫「由 tools/hud_simulator_v2.py 嘅 [CF] 色閘
#   逐格對帳，唔准靠目測」，而呢條閘本檔之前構造上唔存在 ⇒ 固件嗰邊嘅承諾唔係證據，
#   本批把佢補做返一条真閘（照 `ag_mirror_vs_firmware()`／V1 `led_mirror_vs_firmware()`
#   同一口徑：註解紀律收做 `--selfcheck` 硬閘）。
# ⚠ 正則只收**具名色表**（`s_lut_*`／`BG_LUT*` 陣式 ＋ `*_COLOR*` #define）：呢三檔同時
#   住埋 BLE company ID（0x004C…）、NimBLE UUID（0xFE95…）、xorshift 種子（0x9E3779B9）
#   呢類唔係色嘅字面量，淨掃「檔內全部 0xNNNN」會砌出假重疊；`(?![0-9A-Fa-f])` 又係
#   必需——否則 0xFFFFFFFF 會俾人當佢含 0xFFFF（= BG 激發白）而報錯。
# ⚠ 覆蓋格數要一齊畀 selfcheck 釘下限＋表名改冇人要講：正則失效 ⇒「零重疊」會構造性
#   假 OK（照 §158「讀取證面前先設護欄」口徑）。
# ⚠ §172：CS 嗰條「兩張表同值但憑證食表號」嘅豁免連同 CyberStarfield 一齊刪走；
#   AeroGyro 四張表 64 格＋具名幼刻度 `AG_MINOR_COLOR` 一律**互唔同值**（檔頭白纸黑字
#   嘅宣稱），呢條就係將該宣稱机械化 ⇒ AG 入 `PALETTE_INTRA_CHECKED`，唔准留豁免。
# ============================================================================
FW_COLOR_ARRAY_RE = re.compile(
    r'\b((?:s_lut_\w+|BG_LUT\w*))\b\s*(?:\[[^\]]*\])*\s*=\s*\{(.*?)\};', re.S)
FW_COLOR_DEFINE_RE = re.compile(
    r'^\s*#\s*define\s+((?:BG|CF|AG)_[A-Z0-9_]*COLOR[A-Z0-9_]*)\s+\(?\s*(0x[0-9A-Fa-f]{4})'
    r'\s*\)?\s*(?://.*)?$',
    re.M)
FW_HEX16_RE = re.compile(r'0x([0-9A-Fa-f]{4})(?![0-9A-Fa-f])')

# 模組 -> 要掃嘅 src 檔（新增一場就要喺呢度加檔名；表名本身靠正則食，唔抄死）
FIELD_PALETTE_SRC = {
    "AG": ("AeroGyro.cpp", "AeroGyro.h"),
    "BG": ("BleGalaxyRadar.cpp", "BleGalaxyRadar.h"),
    "CF": ("ChargeEnergyField.cpp", "ChargeEnergyField.h"),
}
# 需要「表同表都唔准同值」嘅模組（無表號憑證 ⇒ 只認色）：BG 結清食 (brand, level,
#   excite) 重算、CF 食 (table, li) 但跨表同值照樣撞 ⇒ 兩邊都校；AG 四張表嘅檔頭宣稱
#   本身就係「65 格全部互唔同值」⇒ 照校（宣稱寫咗就要有閘，唔准當审美註解）。
PALETTE_INTRA_CHECKED = ("BG", "CF", "AG")


def field_palettes_vs_firmware():
    """回 (每模組 (具名表數, 色格數), 撞色清單 [(類別, "0xNNNN", [(模組, 表名, 索引)…])],
    讀唔到／無表嘅模組清單)。唔連板、唔開串口，只讀 src/。"""
    spots = {}           # color -> [(mod, table, idx)]
    counts = {}          # mod -> (具名表數, 色格數)
    missing = []
    for mod, files in FIELD_PALETTE_SRC.items():
        tables = {}
        seen_any = False
        for fn in files:
            try:
                txt = (REPO_ROOT / "src" / fn).read_text(encoding="utf-8",
                                                          errors="replace")
            except OSError:
                continue
            for m in FW_COLOR_ARRAY_RE.finditer(txt):
                tables.setdefault(m.group(1), []).extend(
                    int(h, 16) for h in FW_HEX16_RE.findall(m.group(2)))
            for m in FW_COLOR_DEFINE_RE.finditer(txt):
                tables.setdefault(m.group(1), []).append(int(m.group(2), 16))
            if tables:
                seen_any = True
        if not seen_any:
            missing.append(mod)
            continue
        counts[mod] = (len(tables), sum(len(c) for c in tables.values()))
        for tname, cols in tables.items():
            for i, c in enumerate(cols):
                spots.setdefault(c, []).append((mod, tname, i))
    bad = []
    for c, owners in sorted(spots.items()):
        mods = {o[0] for o in owners}
        if len(mods) > 1:
            bad.append(("跨模組", f"0x{c:04X}", sorted(owners)))
        elif owners[0][0] in PALETTE_INTRA_CHECKED and len(owners) > 1:
            bad.append(("同模組跨表", f"0x{c:04X}", sorted(owners)))
    return counts, bad, missing


# ============================================================================
# §170 雷達 want-on 仲裁（現讀固件四條線索，唔准喺工具抄第二份 1..5）
# ----------------------------------------------------------------------------
# 固件路徑：`NaviUI.cpp` 唯一呼叫點把 `charge_view_active(car)` 當第三粒參數落入
#   `BleGalaxyRadar::updateFrame()`，而 `BleGalaxyRadar.cpp` 得返
#   `s_gear_p = (gear == 'P' && !charging)` ⇒ **充電態會令雷達讓路**（`p=0`／`alive=0`／
#   `tier=0/0/0`）。呢個形態喺板上同「渲染壞咗」一模一樣（§168 枱架第一輪就食過注入
#   餓死雷達嗰條），而充電欄係第二條出口 ⇒ 判詞唔講清楚就係錯判詞。
# 「安全 chargeStatus 值集」由固件推落嚟，唔准硬編 0：`Raw76Codec.cpp` 有兩條閘
#   （`chargeStatusCode=(cs<=5)?cs:0xFF` 同 `isChargingNow=(cs>=2)`）⇒ 6/7 唔喺 1..5 但
#   經 `isChargingNow` 照樣算充電中。邊格安全要固件答，唔係本檔記憶。
# ============================================================================
BG_CHARGE_CALL_RE = re.compile(
    r'BleGalaxyRadar::updateFrame\(\s*\(uint8_t\)\s*car\.gear\s*,\s*\w+\s*,\s*'
    r'(\w+)\(\s*car\s*\)')
BG_GEAR_P_RE = re.compile(r"s_gear_p\s*=\s*\(\s*gear\s*==\s*'(.)'\s*&&\s*!charging\s*\)")
CHARGE_VIEW_ACTIVE_RE = re.compile(
    r'charge_view_active\(\s*const\s+\w+\s*&\s*\w+\s*\)\s*\{\s*return\s+'
    r'(\w+(\.isChargingNow)?)\s*\|\|\s*\(\s*car\.chargeStatusCode\s*>=\s*(\d+)u\s*&&\s*'
    r'car\.chargeStatusCode\s*<=\s*(\d+)u\s*\)')
CODEC_CHARGE_CODE_RE = re.compile(
    r'car\.chargeStatusCode\s*=\s*\(\s*s\.chargeStatus\s*<=\s*(\d+)\s*\)\s*\?\s*'
    r's\.chargeStatus\s*:\s*(0x[0-9A-Fa-f]+)')
CODEC_CHARGING_NOW_RE = re.compile(
    r'car\.isChargingNow\s*=\s*\(\s*s\.chargeStatus\s*>=\s*(\d+)\s*\)')


def bg_want_on_from_firmware():
    """回 (活躍檔位字母, 讓路嘅 chargeStatus 值 frozenset, 安全值 frozenset)。

    任何一條線索讀唔到即抛 ValueError：默默回空集合會將「未對帳」講成「冇任何值擋到雷達」
    ＝假綠（照 §158「讀取證面前先設護欄」口徑）。"""
    nav = (REPO_ROOT / "src" / "NaviUI.cpp").read_text(encoding="utf-8", errors="replace")
    radar = (REPO_ROOT / "src" / "BleGalaxyRadar.cpp").read_text(encoding="utf-8",
                                                                  errors="replace")
    codec = (REPO_ROOT / "src" / "Raw76Codec.cpp").read_text(encoding="utf-8",
                                                             errors="replace")
    call = BG_CHARGE_CALL_RE.search(nav)
    gate = BG_GEAR_P_RE.search(radar)
    active = CHARGE_VIEW_ACTIVE_RE.search(nav)
    code = CODEC_CHARGE_CODE_RE.search(codec)
    now = CODEC_CHARGING_NOW_RE.search(codec)
    missing = [n for n, m in (("updateFrame 充電參數呼叫點", call),
                              ("s_gear_p want-on 閘", gate),
                              ("charge_view_active 判準", active),
                              ("codec chargeStatusCode 閘", code),
                              ("codec isChargingNow 閘", now)) if m is None]
    if missing:
        raise ValueError(f"固件線索讀唔到：{'／'.join(missing)}")
    code_max, code_unk = int(code.group(1)), int(code.group(2), 16)
    now_min = int(now.group(1))
    lo, hi = int(active.group(3)), int(active.group(4))
    width = v1.FIELDS["chargeStatus"][1]          # 欄寬由位表現讀（唔抄 3 bit／0..7）
    block, safe = set(), set()
    for cs in range(1 << width):
        charging = (cs >= now_min) or (lo <= (cs if cs <= code_max else code_unk) <= hi)
        (block if charging else safe).add(cs)
    return gate.group(1), frozenset(block), frozenset(safe)


# 雷達 tab「P 檔預設」一齊落嘅欄位（唔准只設檔位＋車速：§170 之後充電欄都係 want-on 條件）
BG_PRESET_FIELDS = {"gear": "P", "uiSpeed": 0, "chargeStatus": 0, "$sim_kw": 0.0}


def cdiv(a, b):
    """C 語言整數除法（向零截斷）。Python // 係 floor ⇒ 負數會錯（例如
    -896//15=-60 而 gcc 俾 -59），呢度構造上唔准同固件行分岔。"""
    q = abs(int(a)) // abs(int(b))
    return q if (int(a) < 0) == (int(b) < 0) else -q


def clampi(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


def ag_luts_from_firmware():
    """現讀 `src/AeroGyro.cpp` 四張 16 級實色表（name -> [16 個 RGB565 int]）。
    呢度唔准喺本檔抄色值：色就係 `field_palettes_vs_firmware()` 嗰三粒模組嘅色賬，
    抄一份變第二份真相，而失效形態係「面板吐嘅預測色同板上唔同，用家以為固件錯咗」。
    讀唔到（表名改／檔冇）⇒ 回空表，由调用端（tab 嗰格）老實講「讀唔到」，唔准默默當全暗。"""
    try:
        txt = (REPO_ROOT / "src" / "AeroGyro.cpp").read_text(encoding="utf-8",
                                                              errors="replace")
    except OSError:
        return {}
    out = {}
    for m in FW_COLOR_ARRAY_RE.finditer(txt):
        cols = [int(h, 16) for h in FW_HEX16_RE.findall(m.group(2))]
        if len(cols) >= AG_LEVELS:               # 只收真色表（唔收 `s_lut[4]` 嗰張 pointer 表）
            out[m.group(1)] = cols[:AG_LEVELS]
    return out


def ag_tier_index(top, tier):
    """固件 `ag_clampi((top * tier) / 100, 0, AG_LEVELS-1)`（top = level−1；全正 ⇒ / 同 // 一致）。"""
    return clampi((int(top) * int(tier)) // 100, 0, AG_LEVELS - 1)


_AG_LUT_BY_FAM = ("s_lut_cyan", "s_lut_green", "s_lut_amber", "s_lut_red")


def ag_tic_disp(q8):
    """固件 `[AG] el=/er=` 欄嘅算式係 `eff*Q8() * 15 / 128` ⇒ C 整數除法**向零截斷**。
    §172 枱架實測：rl=−19 ⇒ q8=−162 ⇒ 板上 −18，Python `//` floor 出 −19 ⇒ 差一格係
    預期值寫错咗方向（唔係固件錯），故呢度照 C 口徑（取整規則用 `cdiv`，唔准開第二份）。"""
    return cdiv(int(q8) * 15, 128)


def ag_bank_disp_q16(bank_q16):
    """固件 `AeroGyro::bankQ16()` ＝ `(int)(int16_t)s_bank_q16` ⇒ 板上 `[AG] bank=` 係**有符最短角**
    （62878 ≡ −2658 ≡ −14.6°）。預期欄要同板上逐字對，唔准逼用家自己做 ±32768 折返。"""
    a = int(bank_q16) & 0xFFFF
    return a - 65536 if a >= 32768 else a


def ag_frame_colors(level, fam):
    """回 (粗, 翼, 環) 三格色值；讀唔到表／level<1 ⇒ None（面板要講「讀唔到」，唔准當 0x0000）。
    ⚠ 四張表嘅**順序**呢度係鏡像；表名改咗就回 None，由面板講出嚟（唔准抄死色值頂數）。"""
    if level < 1:
        return None
    luts = ag_luts_from_firmware()
    name = _AG_LUT_BY_FAM[fam] if 0 <= fam < len(_AG_LUT_BY_FAM) else None
    lut = luts.get(name)
    if lut is None:
        return None
    top = level - 1
    return (lut[ag_tier_index(top, AG_TIER_BAR)],
            lut[ag_tier_index(top, AG_TIER_WING)],
            lut[ag_tier_index(top, AG_TIER_RING)])


class AgGPMirror:
    """AeroGyro §172 嘅 G→姿態／色表鏡像。內部全程整數（同固件一樣），float 只准喺「顯示換算」。
    update() 語義＝固件 `AeroGyro::updateTelemetry()` 嘅**全部**賬：幀距鉗 → 淡入/淡出 →
    G EMA → 姿態映射（奇函數）→ |G|² 色表。呢個模組同 CS 最大嘅分別：形態就係
    f(bank, pitch, level, fam) 嘅純函數 ⇒ 冇池、冇隨機、冇逐粒狀態，賬得返四粒。
    ⚠ 冇 speed 參數——規格書 `drawMode7AeroGyro()` 構造上唔食車速（selfcheck 閘 7a 直接釘
      呢條結構）：為咗「接線似啲」補粒假輸入，就係把 §158 已刪嘅第二條車速賬搬返入嚟。"""

    FAM_NAMES = ("青", "綠（回收）", "琥珀", "紅")

    def __init__(self):
        self.reset()

    def reset(self):
        self.level = 0                 # init()（完全退場後由零起手）
        self.g_lon_q8 = 0
        self.g_lat_q8 = 0
        self.eff_lon_q8 = 0            # §159 仲裁**之後**、EMA **之前**＝固件 s_eff_lon_q8
        self.eff_lat_q8 = 0
        self.now_ms = 0                # 餵方（ag_fallback_tics）要用絕對時間，同面板 tick 同步遞增
        self.bank_q16 = 0              # Q16 環形角（0..65535 ≡ 0°..360°）＝固件 s_bank_q16
        self.pitch_px = 0              # 本幀俯仰偏移 px＝固件 s_pitch_px
        self.fam = 0                   # 0=青 1=綠 2=琥珀 3=紅＝固件 s_fam
        self._acc_on = 0               # 淡入 dt 累積器（固件檔層 s_fade_acc；唔准函數內 static
        self._acc_off = 0              #   ⇒ init() 清唔到就係跨運行非確定性，host 閘⑧食過呢手）

    @staticmethod
    def _odd(disp, k):
        """固件 `ag_odd()`：先取幅度、後還符號。
        ⚠ 唔准直接 `(disp·k)>>8`：算術右移向下取整 ⇒ 負半邊多 1 格，而 HTML mode 7 兩條映射
          本身就係奇函數 ⇒ 「左右唔對稱」係實作偏差唔係規格（host 閘⑥實測 pitch 跑到 −83..+82）。"""
        mag = (abs(int(disp)) * int(k)) >> 8
        return -mag if disp < 0 else mag

    def update(self, gear, accel_lon, accel_lat, dt_ms, fb_lon=0, fb_lat=0):
        """gear 傳 'D'/'P'/'R'/'N' 名稱；accel_* 傳 raw8（÷30≈G 嗰套刻度）；
        fb_* 傳 §159 推算兜底 tic（同 raw76 完全同一條刻度；唔餵就係 0＝舊形態）。
        回傳自身狀態供顯示；唔回傳副本 ⇒ 面板讀就讀呢個物件（一份真相）。"""
        dt = clampi(int(dt_ms), AG_FRAME_DT_MIN, AG_FRAME_DT_MAX)
        self.now_ms += dt
        # —— 淡入/淡出（非 D ⇒ 只郁 level，唔算物理）——
        want_on = (gear == "D")        # 固件比較嘅係 'D'（car.gear 落嚟口徑同 V1 面板）
        if want_on:
            if self.level < AG_LEVELS:
                self._acc_on += dt
                while self._acc_on >= 1000 // AG_FADE_STEP_PER_S and self.level < AG_LEVELS:
                    self._acc_on -= 1000 // AG_FADE_STEP_PER_S
                    self.level += 1
        elif self.level > 0:
            self._acc_off += dt
            while self._acc_off >= 1000 // AG_FADE_STEP_PER_S and self.level > 0:
                self._acc_off -= 1000 // AG_FADE_STEP_PER_S
                self.level -= 1
            if self.level == 0:        # 完全退場：釋放跟隨器＋姿態形態＋仲裁簿記
                self.g_lon_q8 = 0
                self.g_lat_q8 = 0
                self.eff_lon_q8 = 0
                self.eff_lat_q8 = 0
                self.bank_q16 = 0
                self.pitch_px = 0
                self.fam = 0
        if self.level == 0:            # 退場中唔算物理（固件同款早返；擦殘影係 present() 嗰邊嘅賬）
            return self
        # —— 真值/兜底 → Q8（÷30≈G，C 向零截斷），四條全部先食 ±3 G 衛生鉗 ——
        raw_lon = clampi(cdiv(int(accel_lon) * AG_ACCEL_NUM_Q8, AG_ACCEL_DEN),
                         -AG_G_CEIL_Q8, AG_G_CEIL_Q8)
        raw_lat = clampi(cdiv(int(accel_lat) * AG_ACCEL_NUM_Q8, AG_ACCEL_DEN),
                         -AG_G_CEIL_Q8, AG_G_CEIL_Q8)
        fb_lon_q8 = clampi(cdiv(int(fb_lon) * AG_ACCEL_NUM_Q8, AG_ACCEL_DEN),
                           -AG_G_CEIL_Q8, AG_G_CEIL_Q8)
        fb_lat_q8 = clampi(cdiv(int(fb_lat) * AG_ACCEL_NUM_Q8, AG_ACCEL_DEN),
                           -AG_G_CEIL_Q8, AG_G_CEIL_Q8)
        # —— §159 仲裁：**逐軸**一次取大（|raw76| < AG_FB_MIN_Q8 先食兜底）——
        #   ⚠ 唔准相加（雙重計數）／唔准加權平均（拖慢跟手）／唔准「全場二選一」
        #     （raw 縱向聽得見、橫向耳背 ⇒ 兩軸各食各嘅，呢條係固件 er 欄嘅由來）。
        lon_t = raw_lon if (abs(raw_lon) >= AG_FB_MIN_Q8 or abs(fb_lon_q8) <= abs(raw_lon)) else fb_lon_q8
        lat_t = raw_lat if (abs(raw_lat) >= AG_FB_MIN_Q8 or abs(fb_lat_q8) <= abs(raw_lat)) else fb_lat_q8
        self.eff_lon_q8 = lon_t
        self.eff_lat_q8 = lat_t
        # —— 一階整數 EMA＋微步補償（step 截 0 未達標 ⇒ 行 1 Q8；固件逐字）——
        a_lon = (256 * dt) // (dt + AG_TAU_LON_MS)
        step = ((lon_t - self.g_lon_q8) * a_lon) >> 8
        if step == 0 and lon_t != self.g_lon_q8:
            step = 1 if lon_t > self.g_lon_q8 else -1
        self.g_lon_q8 += step
        a_lat = (256 * dt) // (dt + AG_TAU_LAT_MS)
        step = ((lat_t - self.g_lat_q8) * a_lat) >> 8
        if step == 0 and lat_t != self.g_lat_q8:
            step = 1 if lat_t > self.g_lat_q8 else -1
        self.g_lat_q8 += step
        # —— 姿態映射：橫 G 只推旋轉、縱 G 只推平移（±1.5 G 顯示鉗＝HTML 滑桿範圍）——
        lon_disp = clampi(self.g_lon_q8, -AG_DISP_CEIL_Q8, AG_DISP_CEIL_Q8)
        lat_disp = clampi(self.g_lat_q8, -AG_DISP_CEIL_Q8, AG_DISP_CEIL_Q8)
        self.pitch_px = self._odd(lon_disp, AG_PITCH_PX_PER_G)
        #   固件：s_bank_q16 = (uint16_t)(int16_t)(-AG_LAT_SIGN · odd)；& 0xFFFF 就係嗰次回捲
        self.bank_q16 = (-AG_LAT_SIGN * self._odd(lat_disp, AG_ROLL_K_Q16)) & 0xFFFF
        # —— 色表：|G|² 平方比較（唔開 sqrt）＋回收閘，次序照 HTML getThemeColors ——
        g2 = self.g_lon_q8 * self.g_lon_q8 + self.g_lat_q8 * self.g_lat_q8   # Q16
        if g2 > AG_G2_RED_Q16:
            self.fam = 3
        elif self.g_lon_q8 <= AG_REGEN_Q8:
            self.fam = 1
        elif g2 > AG_G2_AMBER_Q16:
            self.fam = 2
        else:
            self.fam = 0
        return self

    # —— 顯示換算（只准喺呢度見 float）——
    @property
    def g_lon(self):
        return self.g_lon_q8 / 256.0

    @property
    def g_lat(self):
        return self.g_lat_q8 / 256.0

    @property
    def bank_deg_signed(self):
        """盤面旋轉角，以 ±180° 講（人眼讀法）；固件嘅值係 Q16 環形，两者同一份真相。"""
        a = self.bank_q16 & 0xFFFF
        if a >= 32768:
            a -= 65536
        return a * 360.0 / 65536.0

    @property
    def fam_name(self):
        return self.FAM_NAMES[self.fam] if 0 <= self.fam < len(self.FAM_NAMES) else "?"

    @property
    def minor_on(self):
        """幼刻度（具名暗灰）喺淡入过半先至有——呢條係「level 推形態」嘅第二格賬。"""
        return self.level >= AG_MINOR_MIN_LEVEL

    @property
    def pitch_max_px(self):
        """顯示鉗落尽時嘅俯仰極值（由常數派生，唔准抄死 82）。"""
        return (AG_DISP_CEIL_Q8 * AG_PITCH_PX_PER_G) >> 8

    @property
    def bank_max_q16(self):
        return (AG_DISP_CEIL_Q8 * AG_ROLL_K_Q16) >> 8

    @property
    def band_rows_floor(self):
        """推送帶嘅**結構性下限**：外圈環恆喺 r=AG_R_RING..AG_R_RING2 ⇒ 帶高恆等
        2·AG_R_RING2+1（唔食 bank／pitch），梯級只准向上加。§106g：X 恆全寬，只收窄 Y。"""
        return 2 * AG_R_RING2 + 1


# ============================================================================
# 時序劇本（食「變化率」先至逼得到 EMA τ90ms／淡入閘跟手；靜態滑桿永遠觸發唔到）
#   每段劇本 = (名稱, 時長秒, fn(p)→{欄位: 顯示單位值})；p∈[0,1] 線性进度。
#   ⚠ 值一律用「面板顯示單位」（accel 兩粒 slider 顯示單位＝raw8，FIELD_GAIN 冇入名）
#     ⇒ 引擎寫返入 tk 變數，collect()/pack_frame() 照 V1 唯一路徑落線。
#   ⚠ §172 姿態環得返**兩條輸入賬**（rl→俯仰平移、rr→成盤翻滾）＋一条色賬（|G|² 平方閘）
#     ⇒ 劇本唔准再把車速送落 mirror：uiSpeed 照送（HUD 其他元素食），但環構造上食唔到佢
#     ——呢條就係規格書 mode 7 同 mode 4 嘅分別，唔准為咗「劇本似啲」補假輸入。
# ============================================================================
def _ticks(g):
    """G → raw8 刻度（÷30≈G 反推）；鉗入 int8 欄位物理範圍。"""
    return clampi(int(round(g * FB_G_TIC)), -128, 127)


def _sc_pitch_up(p):
    """①加速抬頭：D 檔；前 1/4 段 +0.85G（raw≈+26，實車加速經驗值）之後线性收油到 0。
    呢度讀嘅係兩條账同場：俯仰梯沿旋轉後嘅豎軸**平移**（+0.85 G ⇒ pitch ≈+46 px），
    同一時間色表由青→琥珀→紅（|G| 爬過 0.55／0.95 兩格閘）；收油 ⇒ 梯退回地平線、
    色退回青 ⇒「入/退場」同「幾何／色」分得開（旧星場嗰套 flow/sf 已連粒子池一齊刪走）。"""
    return {"gear": "D",
            "uiSpeed": int(80 * min(1.0, p / 0.75)),
            "accelLongitudinal": _ticks(0.85 * (1.0 - clampi(p / 0.5, 0, 1)) if p < 0.5 else 0.0),
            "accelLateral": 0}


def _sc_pitch_down(p):
    """②煞車/動能回收：前半 -0.63G（raw≈-19，回收經驗值），後半 -1.0G 收停。
    呢格係**次序**判詞：-0.63 G 嘅 g² 已經大過琥珀閘，但 HTML `getThemeColors()` 把「回收⇒綠」
    排喺琥珀之前 ⇒ 屏上應該係綠；再加深到 -1.0 G，g² 大過紅閘 ⇒ 紅排最前 ⇒ 翻紅。
    ⇒ 一次劇本食晒三格色（綠→紅），而且證到「色唔係由符號決定，係由 |G|² 同閘次序決定」。"""
    g = -0.63 if p < 0.6 else -1.0
    return {"gear": "D",
            "uiSpeed": int(80 * (1.0 - min(1.0, p / 0.9))),
            "accelLongitudinal": _ticks(g),
            "accelLateral": 0}


def _sc_bank(p):
    """③彎道橫滚：D 檔恆速；橫向 G 做完整一個 sin 掃（±0.57G ⇒ raw±17，實車過彎經驗值）
    ＋舵角 ±90° 同步。判詞兩條：成個刻度盤**繞圓心旋轉**（bank = −g_lat·0.45 rad），而
    俯仰梯構造上唔准郁（rl 恆 0 ⇒ pitch 凍結喺 0）——呢條就係「兩條賬唔准互串」嘅實證。
    ⚠ 符號懸案照 §S3 口徑等重燒 A/B（`AG_LAT_SIGN` 改唔到串口）⇒ 枱架只能證「往邊邊傾」
      嘅**對稱性**，唔准拿本檔出廠符號當車嘅事實。"""
    s = math.sin(2.0 * math.pi * p)
    return {"gear": "D",
            "uiSpeed": 50,
            "accelLongitudinal": 0,
            "accelLateral": _ticks(0.57 * s),
            "steeringAngle": int(90 * s)}


def _sc_gclamp(p):
    """④G 標尺對帳：raw 由 -127→+127 匀掃（橫向食一半）⇒ 板嘅 rl/rr 同本鏡像應該逐幀對得上，
    同時一次過驗證兩條鉗位：總生 ±3.0G（raw·128/15：±127 ⇒ ±1083 鉗到 ±768）同**姿態顯示鉗
    ±1.5G**（HTML 兩粒滑桿嘅範圍 ⇒ pitch 頂 ±82 px、bank 頂 ±38.7°），而色表喺呢段掃到四格。"""
    raw = clampi(int(-127 + 254 * p), -127, 127)
    return {"gear": "D",
            "uiSpeed": 30,
            "accelLongitudinal": raw,
            "accelLateral": int(raw * 0.5)}


def _sc_park_exit(p):
    """⑤水平基線＋泊車退場：D 檔 G=0 企稳（環照畫、梯留地平線 ⇒ 「0 G 唔係冇嘢画」呢條
    同星場年代一樣係本職），後半切 P 檔 ⇒ level 由 16 淡到 0（2 s）＋self-erase。
    ⚠ 枱架證到嘅只有 mirror 呢邊：板上「P 檔之後盤上冇渣」一定要睺 [AG] lvl=0 加目視，
      未燒未枱架 ⇒ 呢格只係**劇本存在**，唔係收口。"""
    return {"gear": ("D" if p < 0.55 else "P"),
            "uiSpeed": 0,
            "accelLongitudinal": 0,
            "accelLateral": 0}


SCENARIOS = [
    ("姿態環|加速抬頭翻紅", 6.0, _sc_pitch_up),
    ("姿態環|回收轉綠再到紅", 5.0, _sc_pitch_down),
    ("姿態環|彎道橫滚", 8.0, _sc_bank),
    ("姿態環|G 標尺對帳", 8.0, _sc_gclamp),
    ("姿態環|水平基線＋泊車退場", 6.0, _sc_park_exit),
]


def phases(seg_list):
    """聲明式多段劇本：[(秒, {欄: 值 或 (起,迄)}), ...] ⇒ fn(p)。
    值用「面板顯示單位」；tuple 係段內線性插值（食變化率）；冇列嘅欄自動維持上一段
    （因為引擎只寫列出的 tk 變數，其他變數原值照經 collect() 落線）。"""
    total = float(sum(d for d, _ in seg_list))

    def fn(p):
        t = max(0.0, min(p, 1.0)) * total
        out = {}
        for i, (d, fields) in enumerate(seg_list):
            if t <= d or i == len(seg_list) - 1:
                q = min(1.0, (t / d) if d > 0 else 1.0)
                for k, v in fields.items():
                    if isinstance(v, tuple):
                        out[k] = v[0] + (v[1] - v[0]) * q
                    else:
                        out[k] = v
                return out
            t -= d
        return out
    return fn


# ---- ①行車工況包（長時連環，姿態環/HUD 全部元素一齊食）----
SCENARIOS += [
    ("工況|城市衝街停", 13.0, phases([
        (2.0, {"gear": "D", "uiSpeed": 0, "accelLongitudinal": 0}),
        (2.5, {"gear": "D", "uiSpeed": (0, 40), "accelLongitudinal": _ticks(0.65)}),
        (4.0, {"gear": "D", "uiSpeed": 40, "accelLongitudinal": 0}),
        (2.5, {"gear": "D", "uiSpeed": (40, 0), "accelLongitudinal": _ticks(-0.9)}),
        (2.0, {"gear": "D", "uiSpeed": 0, "accelLongitudinal": 0}),
    ])),
    ("工況|高速巡航", 18.0, phases([
        (1.0, {"gear": "D", "uiSpeed": 0, "fusedSpeedLimit": 12, "accelLongitudinal": 0}),
        (6.0, {"uiSpeed": (0, 110), "accelLongitudinal": (_ticks(0.8), _ticks(0.1))}),
        (3.0, {"uiSpeed": 108, "accelLateral": 10, "steeringAngle": 30, "fusedSpeedLimit": 14}),
        (3.0, {"uiSpeed": 106, "accelLateral": -10, "steeringAngle": -30}),
        (3.0, {"uiSpeed": 105, "accelLateral": 0, "steeringAngle": 0}),
        (2.0, {"uiSpeed": (105, 90), "accelLongitudinal": _ticks(-0.5)}),
    ])),
    ("工況|山路連彎", 14.0, phases([
        (1.5, {"gear": "D", "uiSpeed": (20, 45), "accelLongitudinal": _ticks(0.5)}),
        (2.0, {"uiSpeed": (45, 38), "accelLateral": 14, "steeringAngle": 70,
               "accelLongitudinal": _ticks(-0.3)}),
        (2.0, {"uiSpeed": (38, 46), "accelLateral": -14, "steeringAngle": -70,
               "accelLongitudinal": _ticks(0.3)}),
        (2.0, {"uiSpeed": (46, 36), "accelLateral": 16, "steeringAngle": 90,
               "accelLongitudinal": _ticks(-0.4)}),
        (2.0, {"uiSpeed": (36, 48), "accelLateral": -16, "steeringAngle": -90,
               "accelLongitudinal": _ticks(0.4)}),
        (2.0, {"uiSpeed": 45, "accelLateral": (8, 0), "steeringAngle": (40, 0),
               "accelLongitudinal": 0}),
        (1.5, {"uiSpeed": (45, 30), "accelLongitudinal": _ticks(-0.5)}),
    ])),
    ("工況|泊車入位", 13.0, phases([
        (0.1, {"gear": "D", "uiSpeed": 8}),
        (3.0, {"gear": "R", "uiSpeed": 6, "steeringAngle": (0, 120)}),
        (3.0, {"uiSpeed": 5, "steeringAngle": (120, -120)}),
        (2.0, {"uiSpeed": (5, 0), "steeringAngle": (-120, 0)}),
        (1.0, {"gear": "P", "uiSpeed": 0}),
        (2.0, {"doorStatusFL": True}),
    ])),
    # ---- §179 P 檔鏈路（熄屏・喚醒・交棒）：判詞八格＋全部時限**現讀固件**喺
    #   `tools/inject_scenarios.py` 嘅 `p_gear_demo`（`_p_policy_consts()`）。呢條只係同一份
    #   欄位序列嘅手免版，唔准喺本檔再抄一份「5 秒／8 秒／180 秒」當第二份真相。
    #   ⚠ 熄屏段 9 s 係結構要求（要長過告別圖先見得到 `[DISP] OFF`），唔係板上判詞；
    #     退場段由 `AG_LEVELS`／`AG_FADE_STEP_PER_S` 推，改淡入淡出常數唔使改呢度。
    #   ⚠ 板上「P 切 D 要等幾耐」要分段歸因（政策／喚醒安全網／交棒淡入／鏈路積壓），
    #     GUI 呢條只能證「欄位序列有冇推到」，毫秒賬一律睺串口 ⇒ 判詞請跑 `p_gear_demo`。
    ("泊車|P 熄屏→喚醒→交棒 D", 23.0, phases([
        (4.0, {"gear": "P", "uiSpeed": 0, "displayOn": 1, "accelLongitudinal": 0}),
        (9.0, {"displayOn": 0}),        # raw76 bit64=0 ⇒ 告別圖 ⇒ 落熄屏指令
        (4.0, {"displayOn": 1}),        # 喚醒：板上量 `[DISP] ON bright=... wake=`
        (3.0, {"gear": "D", "uiSpeed": 40, "accelLongitudinal": _ticks(0.13)}),
        (1.0 + 1000.0 * AG_LEVELS / AG_FADE_STEP_PER_S,   # 淡出跑完先攞到 lvl=0
         {"gear": "P", "uiSpeed": 0, "accelLongitudinal": 0}),
    ])),
    # ---- ②充電全流程（$sim_kw 特鑰入 sim_kw_var ⇒ poll_stat 每 500 ms 交 Sender）----
    ("充電|全流程", 24.0, phases([
        (1.0, {"gear": "P", "uiSpeed": 0, "chargeStatus": 0, "$sim_kw": 0.0}),
        (2.0, {"chargeStatus": 2}),                      # ABOUT_TO：插槍
        (2.0, {"chargeStatus": 3, "$sim_kw": 7.5,        # CHARGING：彗星環起
               "uSOE": 20, "chargeHoursRemaining": 240}),
        (12.0, {"uSOE": (20, 75), "chargeHoursRemaining": (240, 90)}),
        (4.0, {"uSOE": (75, 90), "chargeHoursRemaining": (90, 10)}),
        (3.0, {"chargeStatus": 4, "$sim_kw": 0.0}),      # 充滿
    ])),
    # ---- ③AP 全程 ----
    ("AP|巡航到接管", 20.0, phases([
        (2.0, {"gear": "D", "uiSpeed": 0, "accState": 1, "autopilotState": 0,
               "autopilotHandsOnState": 0, "fusedSpeedLimit": 12}),
        (4.0, {"uiSpeed": (0, 60), "autopilotState": 3}),
        (4.0, {"uiSpeed": 60, "autopilotHandsOnState": 3}),     # 藍閃圈
        (3.0, {"uiSpeed": (60, 55), "autopilotHandsOnState": 5}),  # 最高級警報
        (3.0, {"autopilotState": 5, "uiSpeed": (55, 25)}),       # 將退出
        (4.0, {"autopilotState": 0, "autopilotHandsOnState": 0,
               "driverBrakeApply": True, "uiSpeed": (25, 0)}),   # 人接管
    ])),
    # ---- ④警示／燈光包 ----
    ("警示|AEB 连环", 10.0, phases([
        (2.0, {"gear": "D", "uiSpeed": 60, "forwardCollisionWarning": 0,
               "brakeLightStatus": 0, "accelLongitudinal": 0}),
        (1.5, {"forwardCollisionWarning": 1, "uiSpeed": (60, 55)}),
        (1.5, {"forwardCollisionWarning": 2, "uiSpeed": (55, 45),
               "accelLongitudinal": _ticks(-0.5)}),
        (2.0, {"forwardCollisionWarning": 3, "brakeLightStatus": 1,
               "accelLongitudinal": _ticks(-1.0), "uiSpeed": (45, 15)}),
        (1.5, {"uiSpeed": (15, 5), "accelLongitudinal": _ticks(-0.6)}),
        (1.5, {"forwardCollisionWarning": 0, "brakeLightStatus": 0,
               "accelLongitudinal": 0, "uiSpeed": (5, 0)}),
    ])),
    ("警示|BSM 變線", 12.0, phases([
        (2.0, {"gear": "D", "uiSpeed": 60, "indicatorLeft": 0, "blindSpotRearLeft": 0,
               "steeringAngle": 0}),
        (1.0, {"indicatorLeft": 2, "blindSpotRearLeft": 1}),
        (3.0, {"blindSpotRearLeft": 2, "steeringAngle": (0, -15)}),
        (2.0, {"indicatorLeft": 0, "steeringAngle": -15}),
        (2.0, {"blindSpotRearLeft": 0, "steeringAngle": (0, 0)}),
        (2.0, {"uiSpeed": 60}),
    ])),
    ("警示|夜燈循環", 10.0, phases([
        (2.0, {"gear": "D", "uiSpeed": 30, "lightingState": 0, "isDarkMode": False}),
        (2.0, {"lightingState": 4}),                       # 近光
        (2.0, {"highBeamStatus": 1, "isDarkMode": True}),  # 遠光＋深色主題
        (2.0, {"highBeamStatus": 0, "frontFogStatus": True}),
        (2.0, {"frontFogStatus": False}),
    ])),
    ("警示|胎壓突發", 10.0, phases([
        (0.1, {"$preset": "tpms_fl_low"}),                 # 借 V1 preset 拗 TPMS 面板
        # ⚠ 警告框食 preset 帶落嘅 soft/hard mux 位；舊寫法逐幀再寫 tpmsTellTale=1
        #   係死格（固件冇 vdfGet）⇒ 照 inject §163④ 口徑撤走，判詞只准講「有冇警告框」。
        (4.5, {"gear": "D", "uiSpeed": (0, 50)}),
        (5.0, {"uiSpeed": 50}),
    ])),
]

# 劇本欄位值域（顯示單位口徑；selfcheck 逐 50 ms 採樣斷言，越界=pack 截位假象）
SCENARIO_BOUNDS = {
    "uiSpeed": (0, 255), "uiRange": (0, 1023), "uSOE": (0, 127),
    "accelPedalPos": (0, 255), "vehicleHeading": (0, 359),
    "steeringAngle": (-360, 360), "accelLongitudinal": (-128, 127),
    "accelLateral": (-128, 127), "chargeStatus": (0, 7),
    "chargeHoursRemaining": (0, 4095), "autopilotState": (0, 15),
    "autopilotHandsOnState": (0, 15), "fusedSpeedLimit": (0, 31),
    "forwardCollisionWarning": (0, 3), "laneDepartureWarning": (0, 7),
    "tcControlDistance": (0, 255), "indicatorLeft": (0, 3), "indicatorRight": (0, 3),
    "hazardLightRequest": (0, 15), "brakeLightStatus": (0, 3),
    "blindSpotRearLeft": (0, 3), "blindSpotRearRight": (0, 3),
    "lightingState": (0, 7), "highBeamStatus": (0, 3), "tpmsTellTale": (0, 3),
    "sentryModeState": (0, 7), "simpleLockStatus": (0, 3),
}
SCENARIO_SPECIALS = {"$sim_kw", "$preset"}


def _v1_preset_names():
    """V1 `App.preset()` 可用名**現讀**（照本檔「唔抄 env 清單」同一口徑）：
    抄一份名單就係 V1 以外嘅第二份真相，而失效形態好靜——V1 改名的嗰刻，
    本檔快捷條照畫、劇本閘 9 照過，但按落去 `preset()` 一路 fall-through
    只 apply DEFAULTS ⇒「綠咗但冇做嘢」，枱架判詞當面講錯嘢。"""
    return set(re.findall(r'name == "([a-z0-9_]+)"',
                          inspect.getsource(v1.App.preset)))


# 覆蓋下限 10（實算 13）：`preset()` 改成 dict 查表／字串唔再係 `name == "x"` ⇒ 正則
#   攞返空集，呢度要喺 **import 階段**就炸，唔准默默變「任何 preset 名都算非法」
#   （空集會令閘 9 全部假紅，假紅比盲更易搵，但盲嗰種先係貴：見 selfcheck 閘 9b）。
SCENARIO_PRESET_NAMES = _v1_preset_names()
if len(SCENARIO_PRESET_NAMES) < 10:
    sys.exit(f"由 V1 App.preset() 只攞到 {len(SCENARIO_PRESET_NAMES)} 粒 preset 名"
             " — preset() 結構改咗，正則失效（唔准抄返一份名單頂數）")

# 快捷預設條（名稱全部要喺上面現讀出來，selfcheck 閘 9b 逐粒核；label 係本檔嘅事）
QUICK_PRESETS = [("P檔充電", "charge"), ("充電+開門", "charge_door"),
                 ("D檔行車", "drive"), ("R檔倒車", "reverse"),
                 ("夜燈煞車", "night_brake"), ("全部熄", "zero"),
                 ("AP扶手", "ap_handson"), ("AP將退出", "ap_exit"),
                 ("AEB", "aeb"), ("胎壓FL低", "tpms_fl_low"),
                 ("夜行全燈", "night_lights"), ("紅燈", "traffic_red"),
                 ("綠燈", "traffic_green")]


# ============================================================================
# V2 App：V1 原班人马 ＋ 兩粒新 tab（notebook 由 V1 __init__ 起，V2 只追加）
# ============================================================================
class AppV2(v1.App):
    """V2 重塑介面：唔 call V1 嘅 __init__（佢嘅佈局就係用家嫌『一樣』嘅來源），
    改用本工程嘅深色主题＋新分組；**引擎全部照舊**——slider/check/spin/option/preset/
    push/toggle_conn/poll_stat/build_log_tab/build_frame_tab/build_config_tab/
    build_led_test_tab/LedLinkProbe/Zengge 預覽全部係 v1.App 嘅方法，一行冇抄。
    幀路徑（collect→pack_frame→ENVELOPE）零改 ⇒ V2 同 V1 落線逐 byte 相同。"""

    # —— 主题色（唯一一組常量，改風格只改呢度）——
    C_BG = "#141a24"        # 窗/凹槽底
    C_PANEL = "#1d2534"     # 面板
    C_FG = "#dfe6ee"        # 主字
    C_SUB = "#8fa0b8"       # 次要字
    C_ACC = "#6fd0ff"       # accent（tab 選中/組標題）
    C_BTN = "#2a3547"
    C_BTN_ACT = "#3b4d68"
    C_FIELD = "#10161f"
    C_OK = "#39c46f"
    C_WARN = "#f0a13a"
    C_ERR = "#ef5b5b"

    def __init__(self, root: tk.Tk):
        # —— session 狀態初始化（同 v1.App.__init__ 嗰段逐粒對帳，少一粒 inherited
        #    方法就會 AttributeError；呢段係运行期狀態，唔係協議真相）——
        self.root = root
        root.title("TITA HUD 枱架調試介面 V2（重塑介面）")
        root.configure(bg=self.C_BG)
        root.geometry("1280x880")
        self.sender = None
        self.lock = threading.Lock()
        self.vars = {}
        self.tpms = v1.default_tpms_cfg()
        self.tpms_vars = []
        self.temp = v1.default_temp_cfg()
        self._log_seen = 0
        self.log_show_max = 1200
        self._log_shown_rows = 0
        self._log_at = (time.time(), 0)
        self._refreshers = []
        self._led_seen = 0
        self._cfg_seen = 0
        self._cfg_applied = None
        self.probe = v1.LedLinkProbe()
        self._ltx_seen = 0
        self._ltx = None
        # §179一批 V1 `_arm()` 嘅留痕欄，讀方係 inherited `poll_stat()`。V2 唔行
        #   `v1.App.__init__`（上面嗰段自己逐粒對帳），少登記一粒就係 Connect 第一拍
        #   `AttributeError: 'AppV2' object has no attribute 'poll_err'`（本檔實測重現過）：
        #   `toggle_conn` 係**直接**叫 `poll_stat()`（唔經 `_arm`）⇒ 冇人接 ⇒ 成條狀態鏈
        #   構造上起唔到，而顶欄照寫「注入中 @ port」——Hz／自動時間戳／§111 模擬 kW
        #   全部送唔到 Sender，屬「面板睇落正常但 injection 參數 freezes」嗰類最難取證形態。
        #   呢條契約由 selfcheck 9f 釘住（V1 init 登記嘅 self.* ⇒ V2 要有同等登記）。
        self.poll_err = None

        self._apply_theme(root)

        # ===================== 頂欄：串口／速率／狀態 =====================
        top = ttk.Frame(root); top.pack(fill="x", padx=10, pady=(8, 2))
        ttk.Label(top, text="串口").pack(side="left")
        self.port_cb = ttk.Combobox(top, width=24, values=self.ports())
        self.port_cb.pack(side="left", padx=4)
        ttk.Button(top, text="刷新", width=5,
                   command=lambda: self.port_cb.configure(values=self.ports())).pack(side="left")
        self.conn_btn = ttk.Button(top, text="Connect", width=10, command=self.toggle_conn)
        self.conn_btn.pack(side="left", padx=8)
        ttk.Label(top, text="Hz").pack(side="left")
        self.rate_var = tk.DoubleVar(value=10.0)
        ttk.Spinbox(top, from_=v1.INJECT_HZ_MIN, to=v1.INJECT_HZ_MAX,
                    textvariable=self.rate_var, width=4).pack(side="left")
        self.ts_var = tk.BooleanVar(value=True)
        ttk.Checkbutton(top, text="自動時間戳", variable=self.ts_var).pack(side="left", padx=8)
        self.stat_lbl = ttk.Label(top, text="未連接", foreground=self.C_SUB)
        self.stat_lbl.pack(side="left", padx=10)

        # ===================== 快捷預設條（全用 v1.App.preset 名，冇新邏輯）=====
        # 名單放喺 module 層 `QUICK_PRESETS` ⇒ selfcheck 閘 9b 唔使開 Tk 就核到呢條鏈
        #   （舊寫法個名單淨係喺 __init__ 入面，V1 改名時呢粒按鈕按落去係靜默冇效果）。
        q = ttk.Frame(root); q.pack(fill="x", padx=10, pady=2)
        for txt, name in QUICK_PRESETS:
            ttk.Button(q, text=txt, command=lambda n=name: self.preset(n)).pack(
                side="left", padx=2, pady=1)

        # ===================== 文字命令＋~SEAM（照 V1 row3/row4）=================
        c = ttk.Frame(root); c.pack(fill="x", padx=10)
        ttk.Label(c, text="文字命令").pack(side="left")
        for txt, cmd in [("哨兵閃動", "~SENT"), ("告別圖", "~BYE"), ("BLE診斷", "~D"),
                         ("重連", "~R"), ("匯出log", "~L"), ("清log", "~C")]:
            ttk.Button(c, text=txt, command=lambda x=cmd: self.send_text_cmd(x)).pack(
                side="left", padx=2)
        ttk.Label(c, text="  ~SEAM秒").pack(side="left")
        self.seam_var = tk.IntVar(value=10)
        ttk.Spinbox(c, from_=1, to=60, textvariable=self.seam_var, width=4).pack(side="left")
        ttk.Button(c, text="啟動", command=lambda: self.send_seam(True)).pack(side="left", padx=2)
        ttk.Button(c, text="停止", command=lambda: self.send_seam(False)).pack(side="left")

        # ===================== 主 notebook（新分組，控件全用 inherited helpers）====
        self.nb = ttk.Notebook(root)
        self.nb.pack(fill="both", expand=True, padx=10, pady=6)
        self._build_drive_tab()
        self._build_lights_tab()
        self._build_ap_tab()
        self._build_charge_tab()
        self._build_tpms_temp_motor_tab()
        self._build_led_tab()
        ledtest = ttk.Frame(self.nb); self.nb.add(ledtest, text="LED 連線測試")
        self.build_led_test_tab(ledtest)          # V1 十步序列 builder 原粒
        gyro = ttk.Frame(self.nb); self.nb.add(gyro, text="姿態環劇本")
        bgtab = ttk.Frame(self.nb); self.nb.add(bgtab, text="星系雷達")
        bftab = ttk.Frame(self.nb); self.nb.add(bftab, text="構建／燒錄")
        self._build_gyro_tab(gyro)
        self._build_blegalaxy_tab(bgtab)
        self._build_bf_tab(bftab)
        logtab = ttk.Frame(self.nb); self.nb.add(logtab, text="串口取證 log")
        frmtab = ttk.Frame(self.nb); self.nb.add(frmtab, text="幀解碼對帳")
        cfgtab = ttk.Frame(self.nb); self.nb.add(cfgtab, text="配置 / WiFi config")
        self.build_log_tab(logtab)                # V1 builder 原粒（tag 由 src/ 派生）
        self.build_frame_tab(frmtab)              # V1 builder 原粒
        self.build_config_tab(cfgtab)             # V1 §124 閉環原粒

        self._bg_seen = 0
        self._bg_skipped = 0     # ring 截頭而睇唔到嘅行數（照 V1 probe.skipped 口徑）
        # 收窗必須經自己手上過（详见 _on_close：唔准留低食住串口嘅孤兒子工）
        root.protocol("WM_DELETE_WINDOW", self._on_close)
        self._bg_poll()
        self._led_log_poll()
        self._log_poll()
        self.push()

    # ---------------- 深色主题（clam 上調色，唔引入了第三方主题檔）----------------
    def _apply_theme(self, root):
        st = ttk.Style()
        try:
            st.theme_use("clam")
        except tk.TclError:
            pass
        base_font = ("Helvetica Neue", 12)
        st.configure(".", background=self.C_PANEL, foreground=self.C_FG,
                     fieldbackground=self.C_FIELD, bordercolor=self.C_BTN,
                     lightcolor=self.C_PANEL, darkcolor=self.C_PANEL,
                     focuscolor=self.C_ACC, font=base_font, troughcolor=self.C_BG)
        st.configure("TNotebook", background=self.C_BG, borderwidth=0, tabmargins=(0, 0, 0, 4))
        st.configure("TNotebook.Tab", padding=(16, 8), background=self.C_BG,
                     foreground=self.C_SUB, font=("Helvetica Neue", 13, "bold"))
        st.map("TNotebook.Tab", background=[("selected", self.C_PANEL)],
               foreground=[("selected", self.C_ACC)], expand=[("selected", (0, 0, 0, 2))])
        for w in ("TFrame", "TLabelframe", "TLabelframe.Label", "TLabel",
                  "TCheckbutton", "TRadiobutton"):
            st.configure(w, background=self.C_PANEL, foreground=self.C_FG)
        st.configure("TLabelframe.Label", foreground=self.C_ACC,
                     font=("Helvetica Neue", 12, "bold"))
        st.configure("TButton", background=self.C_BTN, foreground=self.C_FG,
                     activebackground=self.C_BTN_ACT, activeforeground="#ffffff",
                     borderwidth=0, focuscolor=self.C_BTN, padding=(10, 5), relief="flat")
        st.map("TButton", background=[("active", self.C_BTN_ACT)],
               foreground=[("disabled", "#5a6675")])
        st.configure("TScale", background=self.C_PANEL, troughcolor=self.C_BG,
                     sliderthickness=16)
        st.configure("TScale.TTrough", background=self.C_BG, troughcolor=self.C_BG)
        for w in ("TSpinbox", "TCombobox", "TEntry"):
            st.configure(w, fieldbackground=self.C_FIELD, background=self.C_BTN,
                         foreground=self.C_FG, arrowcolor=self.C_ACC,
                         insertcolor=self.C_FG, bordercolor=self.C_BTN)
        st.map("TCombobox", fieldbackground=[("readonly", self.C_FIELD)],
               foreground=[("readonly", self.C_FG)], selectbackground=[("readonly", self.C_FIELD)])
        root.option_add("*TCombobox*Listbox*Background", self.C_FIELD)
        root.option_add("*TCombobox*Listbox*Foreground", self.C_FG)
        root.option_add("*TCombobox*Listbox*selectBackground", self.C_BTN_ACT)
        root.option_add("*TCombobox*Listbox*selectForeground", "#ffffff")
        root.option_add("*Font", base_font)

    def _group(self, parent, title):
        gf = ttk.LabelFrame(parent, text=title)
        gf.pack(fill="x", padx=8, pady=5)
        return gf

    def _note(self, parent, text, color=None):
        ttk.Label(parent, text=text, foreground=color or self.C_SUB,
                  justify="left").pack(anchor="w", pady=1)

    # ---------------- tab 1：行車動態 ----------------
    def _build_drive_tab(self):
        f = ttk.Frame(self.nb); self.nb.add(f, text="行車動態")
        two = ttk.Frame(f); two.pack(fill="x")
        left = ttk.Frame(two); left.pack(side="left", fill="both", expand=True)
        right = ttk.Frame(two); right.pack(side="left", fill="both", expand=True)

        gf = self._group(left, "檔位")
        self.gear_var = tk.StringVar(value="P")
        for g in "PRND":
            ttk.Radiobutton(gf, text=g, value=g, variable=self.gear_var,
                            command=self.push).pack(side="left", padx=8, pady=2)

        gf = self._group(left, "速度／續航／電量")
        self.slider(gf, "車速 km/h", "uiSpeed", 0, 255)
        self.slider(gf, "續航 km", "uiRange", 0, 1023)
        self.slider(gf, "SOC %", "uSOE", 0, 127)

        gf = self._group(left, "方向盤（舵角欄 0.1°/tic，±360=物理限位）")
        steer_f = self.slider(gf, "舵角 °", "steeringAngle", -360, 360,
                              offset=v1.STEER_CENTER_RAW)
        bf = ttk.Frame(steer_f); bf.pack(side="left", padx=4)
        ttk.Button(bf, text="−10°", width=5,
                   command=lambda: self.step("steeringAngle", -10)).pack(side="left")
        ttk.Button(bf, text="＋10°", width=5,
                   command=lambda: self.step("steeringAngle", 10)).pack(side="left")
        self.slider(gf, "羅盤方位 vehicleHeading °（0=北 90=西 §117⑦）", "vehicleHeading", 0, 359)

        gf = self._group(right, "踏板／煞車")
        self.slider(gf, "加速踏板", "accelPedalPos", 0, 255)
        self.check(gf, "HOLD", "vehicleHoldTelltaleOn")
        self.check(gf, "踩腳煞 driverBrake", "driverBrakeApply")
        self.check(gf, "手煞 brakePark", "brakePark")
        self.check(gf, "里製單位 mph", "distanceUnits")

        gf = self._group(right, "G-Force（raw8，÷30≈G）—姿態環鏡像嘅兩條輸入")
        self.slider(gf, "縱向 accelLongitudinal", "accelLongitudinal", -128, 127)
        self.slider(gf, "橫向 accelLateral", "accelLateral", -128, 127)

        gf = self._group(right, "顯示光暗／日夜")
        self.slider(gf, "顯示亮度（7bit：0-127）", "displayBrightness", 0, 127)
        self.check(gf, "顯示開 displayOn", "displayOn")
        self.check(gf, "深色 isDarkMode（§93 夜間判據）", "isDarkMode")
        self.slider(gf, "氛圍灯 RGB565 raw", "ambientLightColor", 0, 65535)

    # ---------------- tab 2：燈光／車門 ----------------
    def _build_lights_tab(self):
        f = ttk.Frame(self.nb); self.nb.add(f, text="燈光／車門")
        gf = self._group(f, "大燈／霧燈")
        self.option(gf, "大燈 lightingState", "lightingState",
                    [(0, "0 熄"), (1, "1"), (2, "2"), (3, "3"),
                     (4, "4 近光 isLowBeam"), (5, "5"), (6, "6"), (7, "7")])
        self.spin(gf, "高燈 highBeamStatus（==1 遠光）", "highBeamStatus", 0, 3)
        self.check(gf, "霧燈 frontFogStatus", "frontFogStatus")
        self.check(gf, "後霧燈 rearFogStatus", "rearFogStatus")

        gf = self._group(f, "轉向／雙閃／煞車燈")
        self.spin(gf, "左轉向 indicatorLeft（2=著）", "indicatorLeft", 0, 3)
        self.spin(gf, "右轉向 indicatorRight（2=著）", "indicatorRight", 0, 3)
        self.slider(gf, "雙閃 hazardLightRequest", "hazardLightRequest", 0, 15)
        self.spin(gf, "煞車燈 brakeLightStatus（含 Regen）", "brakeLightStatus", 0, 3)

        gf = self._group(f, "BSM 盲區")
        self.spin(gf, "BSM 左 blindSpotRearLeft", "blindSpotRearLeft", 0, 3)
        self.spin(gf, "BSM 右 blindSpotRearRight", "blindSpotRearRight", 0, 3)

        gf = self._group(f, "車門")
        df = ttk.Frame(gf); df.pack(anchor="w", pady=2)
        for nm, key in [("FL", "doorStatusFL"), ("FR", "doorStatusFR"),
                        ("RL", "doorStatusRL"), ("RR", "doorStatusRR"),
                        ("前箱", "doorStatusFrunk"), ("尾箱", "doorStatusTrunk")]:
            self.check(df, nm, key, inline=True)

    # ---------------- tab 3：AP／警示 ----------------
    def _build_ap_tab(self):
        f = ttk.Frame(self.nb); self.nb.add(f, text="AP／警示")
        gf = self._group(f, "自駕狀態")
        self.spin(gf, "autopilotState（3/4/5=ACTIVE）", "autopilotState", 0, 15)
        self.spin(gf, "handsOnState（3/4/5=藍閃圈）", "autopilotHandsOnState", 0, 15)
        self.check(gf, "accState（1=巡航著）", "accState")
        self.slider(gf, "限速牌 fusedSpeedLimit（0=冇）", "fusedSpeedLimit", 0, 31)
        self.option(gf, "前撞 forwardCollisionWarning（3=AEB變紅）", "forwardCollisionWarning",
                    [(0, "0 熄"), (1, "1 低"), (2, "2 中"), (3, "3 高/AEB")])
        self.spin(gf, "車道偏離 laneDepartureWarning", "laneDepartureWarning", 0, 7)
        self.check(gf, "倒車預備 autoparkReady", "autoparkReady")

        gf = self._group(f, "交通燈號誌（D 檔背景圓）")
        self.option(gf, "tcControlLightState", "tcControlLightState",
                    [(0, "0 無號誌"), (1, "1 紅燈"), (2, "2 綠燈")])
        self.slider(gf, "距離停止線 tcControlDistance m", "tcControlDistance", 0, 255)
        self._note(f, "紅→綠過渡時綠燈閃爍兩次（1.2 s）")

        gf = self._group(f, "其他狀態")
        self.check(gf, "喇叭 hornSwitchPressed", "hornSwitchPressed")
        self.spin(gf, "哨兵 sentryModeState（0=關/1=待命）", "sentryModeState", 0, 7)
        self.spin(gf, "車鎖 simpleLockStatus（1=駐車/2=行車鎖）", "simpleLockStatus", 0, 3)

    # ---------------- tab 4：充電／能量 ----------------
    def _build_charge_tab(self):
        f = ttk.Frame(self.nb); self.nb.add(f, text="充電／能量")
        gf = self._group(f, "充電畫面（§106–§114 環）")
        self.slider(gf, "chargeStatus（1-5=充電）", "chargeStatus", 0, 7)
        self.slider(gf, "剩餘時間 分鐘（SOC>90%=0）", "chargeHoursRemaining", 0, 4095)
        self.check(gf, "電池加熱 isHeatingBattery", "isHeatingBattery")
        sim = ttk.Frame(gf); sim.pack(anchor="w", pady=2)
        ttk.Label(sim, text="模擬充電功率 kW（0=停；>0 且食固件 Δ→kw 差分閘"
                            f"（cs≥{v1.CHARGE_NOW_MIN}、cs≠{v1.CHARGE_CODE_STOP}、"
                            f"SOC<{v1.SOC_MAX}）⇒ counter 自增）:").pack(side="left")
        self.sim_kw_var = tk.DoubleVar(value=0.0)
        ttk.Spinbox(sim, from_=0, to=250, increment=0.5, textvariable=self.sim_kw_var,
                    width=8, justify="left").pack(side="left")

        gf = self._group(f, "能量統計（Wh；§111 差分窗 ~8 s 先出 kW）")
        for label, key in (("充電 kwhChargeTotal Wh", "kwhChargeTotal"),
                           ("放電 kwhDischargeTotal Wh", "kwhDischargeTotal")):
            r = ttk.Frame(gf); r.pack(anchor="w", pady=1)
            ttk.Label(r, text=label + ":").pack(side="left")
            ev = tk.IntVar(value=v1.DEFAULTS[key])
            ttk.Entry(r, textvariable=ev, width=12).pack(side="left")
            self.var(key, ev)

        gf = self._group(f, "電池電氣")
        self.slider(gf, "電壓 battVoltage raw", "battVoltage", 0, 65535)
        self.slider(gf, "電流 smoothBattCurrent raw（signed）", "smoothBattCurrent", -32768, 32767)

    # ---------------- tab 5：胎壓／溫度／馬達 ----------------
    def _build_tpms_temp_motor_tab(self):
        f = ttk.Frame(self.nb); self.nb.add(f, text="胎壓／溫度／馬達")
        gf = self._group(f, "胎壓 TPMS（mux：每幀一輪 FL→FR→RL→RR）")
        self._note(gf, "pressure raw×0.025 bar；0<raw<200 先入固件；raw=0＝無數據")
        cbv = tk.BooleanVar(value=True)
        ttk.Checkbutton(gf, text="模擬TPMS發送", variable=cbv,
                        command=self.push_tpms).pack(anchor="w")
        self.tpms_enable_var = cbv
        for i, wheel in enumerate(v1.TPMS_WHEELS):
            row = ttk.Frame(gf); row.pack(fill="x", pady=1)
            v = tk.IntVar(value=self.tpms["pressure"][i])
            lbl = ttk.Label(row, text="", width=32)
            lbl.pack(side="left")
            ttk.Scale(row, from_=1, to=v1.TPMS_RAW_MAX, variable=v, orient="horizontal",
                      length=260,
                      command=lambda _e, vi=v, l=lbl, wi=i: self._tpms_lbl(vi, l, wi)).pack(
                      side="left", fill="x", expand=True)
            soft = tk.BooleanVar(value=False)
            hard = tk.BooleanVar(value=False)
            ttk.Checkbutton(row, text="軟警報", variable=soft,
                            command=self.push_tpms).pack(side="left", padx=4)
            ttk.Checkbutton(row, text="硬警報", variable=hard,
                            command=self.push_tpms).pack(side="left")
            self.tpms_vars.append((i, v, soft, hard))
            self._tpms_lbl(v, lbl, i)
            self._refreshers.append(lambda v=v, l=lbl, wi=i: self._tpms_lbl(v, l, wi))
        self.spin(gf, "胎壓警告燈 tpmsTellTale（死格：固件冇讀呢欄）", "tpmsTellTale", 0, 3)

        gf = self._group(f, "溫度（tempIdx mux：0=車內 1=車外）")
        tmv = tk.BooleanVar(value=self.temp["mux"])
        self.temp_mux_var = tmv
        ttk.Checkbutton(gf, text="車內/車外 輪替發送（§140b⑥）", variable=tmv,
                        command=self.push_temp).pack(anchor="w")
        self.temp_in_var = tk.IntVar(value=self.temp["inside"])
        self.temp_out_var = tk.IntVar(value=self.temp["outside"])
        for which, var in (("in", self.temp_in_var), ("out", self.temp_out_var)):
            rin = ttk.Frame(gf); rin.pack(fill="x", pady=1)
            lbl = ttk.Label(rin, text="", width=58, anchor="w"); lbl.pack(side="left")
            ttk.Scale(rin, from_=0, to=v1.TEMP_RAW_SNA, variable=var, orient="horizontal",
                      length=200, command=lambda _e: self.push_temp()).pack(
                      side="left", fill="x", expand=True)
            setattr(self, f"temp_lbl_{which}", lbl)
        self._refreshers.append(self._temp_lbls)
        self._temp_lbls()
        self.slider(gf, "單欄 temperature raw（輪替熄先有意義）", "temperature", 0, 2047)
        self.option(gf, "單欄 tempIdx", "tempIdx",
                    [(0, "0 車內"), (1, "1 車外"), (2, "2 電池"), (3, "3 電池"), (6, "6 壓縮機")])
        self.slider(gf, "剎車溫度 brakeTemp raw（°C=raw-40）", "brakeTemp", 0, 1023)

        gf = self._group(f, "馬達功率/扭矩（HUD_AUX_BADGES=0：淨係注入信令）")
        self.slider(gf, "前功率 frontPower raw（kW=raw-1024）", "frontPower", 0, 2047)
        self.slider(gf, "後功率 rearPower raw（kW=raw-1024）", "rearPower", 0, 2047)
        self.slider(gf, "前扭矩 frontTorque raw（Nm=raw-4096）", "frontTorque", 0, 8191)
        self.slider(gf, "後扭矩 rearTorque raw（Nm=raw-4096）", "rearTorque", 0, 8191)
        self.slider(gf, "前定子 temp frontStatorTemp raw", "frontStatorTemp", 0, 255)
        self.slider(gf, "後定子 temp rearStatorTemp raw", "rearStatorTemp", 0, 255)
        ttk.Label(f, text="里程", foreground=self.C_ACC).pack(anchor="w", padx=8)
        r = ttk.Frame(f); r.pack(anchor="w", padx=8)
        odo = tk.IntVar(value=v1.DEFAULTS["odometer"])
        ttk.Label(r, text="odometer km:").pack(side="left")
        ttk.Entry(r, textvariable=odo, width=12).pack(side="left")
        self.var("odometer", odo)

    # ---------------- tab 6：LED 燈帶（掣＝設車況，映射喺固件）----------------
    def _build_led_tab(self):
        f = ttk.Frame(self.nb); self.nb.add(f, text="LED 燈帶")
        self._note(f, "按鈕設車況 ⇒ 固件 ledLinkMapSignals() 自動映射燈效；判據睺 [LED] 串口行。")
        gf = self._group(f, "燈效測試")
        led_groups = [
            ["turn_left", "turn_right", "hazard"],
            ["bsm_left_l1", "bsm_left", "bsm_right_l1", "bsm_right", "bsm_strong_l"],
            ["aeb", "hard_brake", "door_open"],
            ["ap_cruise", "ap_weak", "ap_exit", "welcome", "charge_flow", "off"],
        ]
        for group in led_groups:
            r = ttk.Frame(gf); r.pack(fill="x", pady=1)
            for key in group:
                ttk.Button(r, text=v1.LED_EFFECT_PRESETS[key][0],
                           command=lambda k=key: self.led_preset(k)).pack(side="left", padx=2)

        gf = self._group(f, "Zengge 幀預覽（Python 編碼＝固件應送 hex）")
        pf = ttk.Frame(gf); pf.pack(fill="x")
        ttk.Label(pf, text="效果").pack(side="left")
        self.tl_fx_var = tk.IntVar(value=0)
        choices = [f"{eid} {v1.ZenggeEffect.NAMES.get(eid, 'FX_' + str(eid))}"
                   for eid in sorted(v1.ZenggeEffect.NAMES.keys())]
        self.tl_fx_cb = ttk.Combobox(pf, width=18, state="readonly", values=choices)
        self.tl_fx_cb.set(choices[0] if choices else "0 OFF")
        self.tl_fx_cb.bind("<<ComboboxSelected>>", lambda _e: self._tl_update())
        self.tl_fx_cb.pack(side="left", padx=4)
        ttk.Label(pf, text="Zone").pack(side="left")
        self.tl_zone_var = tk.IntVar(value=0)
        zone_choices = [f"{z} {v1.ZenggeZone.NAMES.get(z, str(z))}" for z in range(6)]
        self.tl_zone_cb = ttk.Combobox(pf, width=10, state="readonly", values=zone_choices)
        self.tl_zone_cb.set(zone_choices[0])
        self.tl_zone_cb.bind("<<ComboboxSelected>>", lambda _e: self._tl_update())
        self.tl_zone_cb.pack(side="left", padx=4)
        self.tl_hex_lbl = ttk.Label(gf, text="Frame: (未產生)", font=("Menlo", 11))
        self.tl_hex_lbl.pack(anchor="w", pady=2)
        self.tl_seq = 0
        self._tl_update()

        gf = self._group(f, "[LED] 連線 log")
        lf = ttk.Frame(gf); lf.pack(fill="both", expand=True)
        self.led_log = tk.Text(lf, height=8, font=("Menlo", 10), state="disabled",
                               bg=self.C_FIELD, fg="#d8e0e8", insertbackground="white",
                               relief="flat")
        self.led_log.pack(fill="both", expand=True)
        btn_f = ttk.Frame(lf); btn_f.pack(fill="x", pady=2)
        ttk.Button(btn_f, text="清除 log", command=self._led_clear_log).pack(side="left")
        self.led_status_lbl = ttk.Label(btn_f, text="未連接", foreground=self.C_SUB)
        self.led_status_lbl.pack(side="left", padx=8)

    # ---------------- tab ①：姿態環劇本＋G 鏡像 ----------------
    def _build_gyro_tab(self, f):
        ttk.Label(f, foreground="#555", justify="left", text=(
            "劇本引擎每 tick 只寫「劇本列明嘅欄」入现有控件（行車動態／充電／AP 等 tab），\n"
            "其餘控件持原值；再經 V1 唯一幀路徑落線 ⇒ 幀解碼對帳照食；掣「停」之後人手接手。\n"
            "⚠ 板上姿態環要食開 `HUD_AERO_GYRO=1` 嘅映像先見到（邊條 env 開咗呢粒睺燒錄 tab）；右邊鏡像係固件整數路徑嘅預測，\n"
            "   收口只准睺板實測（[AG]/[FRAMESTAT]），唔准拿預測當「板已咁畫」。\n"
            "   ⚠ §172 起 CyberStarfield 已全面刪除 ⇒ 呢度冇粒子／流速／丝長／剪切四條賬；環得返「橫 G→成盤翻滾、\n"
            "   縱 G→梯級平移、|G|²→色表」三條，而**車速構造上唔係輸入**（規格書 mode 7 冇食 speed）。"
        )).pack(anchor="w", pady=2)

        row = ttk.Frame(f); row.pack(fill="x", pady=2)
        ttk.Label(row, text="劇本:").pack(side="left")
        self.sc_cb = ttk.Combobox(row, width=20, state="readonly",
                                  values=[n for n, _d, _fn in SCENARIOS])
        self.sc_cb.current(0)
        self.sc_cb.pack(side="left", padx=4)
        self.sc_loop_var = tk.BooleanVar(value=False)
        ttk.Checkbutton(row, text="循環", variable=self.sc_loop_var).pack(side="left", padx=4)
        ttk.Button(row, text="▶ Start", width=8, command=self.sc_start).pack(side="left", padx=3)
        ttk.Button(row, text="■ Stop", width=8, command=self.sc_stop).pack(side="left", padx=3)
        self.sc_lbl = ttk.Label(row, text="未跑", foreground="#888")
        self.sc_lbl.pack(side="left", padx=8)

        # 鏡像表：每格講「固件度而家應該係咩」，全部读 AgGPMirror 一份狀態
        gf = ttk.LabelFrame(f, text="姿態鏡像（AeroGyro::updateTelemetry ＋ NaviUI 兜底餵方，同條整數路徑）")
        gf.pack(fill="x", pady=4)
        self.ag_mirror = AgGPMirror()
        self.ag_fb = ag_fallback_state()   # 固件嗰五隻 static ⇒ 面板只留一份
        self.ag_lbls = {}
        cells = [("g_lon", "縱向 G（EMA 後）"), ("g_lat", "橫向 G（EMA 後）"),
                 ("eff", "仲裁後目標 el/er"), ("fb", "推算兜底餵入 fb_lon/fb_lat"),
                 ("pitch", "俯仰 pitch px（只食縱 G）"), ("bank", "翻滾 bank（只食橫 G）"),
                 ("fam", "色表（|G|²＋回收閘）"), ("color", "查表即色 粗/翼/環"),
                 ("level", "淡入級 level/16"), ("band", "推送帶行數（結構）")]
        for key, txt in cells:
            r = ttk.Frame(gf); r.pack(fill="x", padx=4)
            ttk.Label(r, text=txt, width=22, anchor="w").pack(side="left")
            lbl = ttk.Label(r, text="—", font=("Menlo", 11))
            lbl.pack(side="left")
            self.ag_lbls[key] = lbl
        # §159 手動撳掣都要有數：舊寫法鏡像只喺劇本 tick 先郁 ⇒ 用家拉「舵角＋車速」兩粒
        #   slider（判詞③ 20–30 km/h 彎道嘅正檔）枱架永遠吐 0，得返跑劇本先見到反應。
        #   呢條 100 ms 心跳只喺**冇跑劇本**時頂上（有劇本 ⇒ _sc_apply 食緊同一份狀態，
        #   兩邊一齊喂就會把同一幀推兩遍＝τ 變一半，屬第二種口徑事故）。
        # 輪詢鏈一律經 V1 `_arm()`（§179一批 口徑）：直接排 `root.after` 嘅鏈，任何一次
        #   拋錯就係成條鏈永久靜默，而面板照睇落「正常跑緊」——呢條心跳死咗，姿態鏡像
        #   會凍喺最後一幀，用家會當「板上冇反應」來讀（selfcheck 9e 有閘盯住）。
        self._arm(100, self._ag_manual_tick, "_ag_manual_tick")
        ttk.Label(f, foreground="#888", justify="left", text=(
            "邊界登記：AG_LAT_SIGN／AG_ROLL_K_Q16／AG_PITCH_PX_PER_G／AG_DISP_CEIL_Q8／AG_FB_MIN_Q8 係裸 #define"
            "（改唔到串口，只可重燒）；\n"
            "鏡像 EMA 食嘅 dt 係工具 tick，板食渲染幀距（兩者鉗位同 8..250ms）⇒ 數唔同屬預期，"
            "只證「訊號衛生同干」。\n"
            "§172 三口徑分工：橫 G→盤面旋轉（HTML −g·0.45 rad）、縱 G→梯級平移（g·55 px）、"
            "|G|²→色表（紅>回收綠>琥珀>青）；色嗰格係**現讀固件四張 LUT**，本檔冇抄色值。\n"
            "G 來源（§159，唔隨粒子流死）：raw76 真值優先；|raw76| < AG_FB_MIN_Q8 先食推算兜底"
            "（逐軸一次取大，唔准相加）。\n"
            "推送帶嗰格係結構性下限（外圈環恆 r=205..206 ⇒ 帶高恆等），梯級平移只准向上加；"
            "板上實數睺 [AG] rows=。"
        )).pack(anchor="w", pady=2)

    def sc_start(self):
        self.sc_stop()
        name, dur, fn = SCENARIOS[self.sc_cb.current()]
        self._sc = {"name": name, "dur": dur, "fn": fn,
                    "t0": time.monotonic(), "last": time.monotonic(), "done": False}
        self._sc_last_preset = None      # $preset 特鑰嘅 edge 觸發記性（每次 Start 重新起錨）
        self.sc_lbl.configure(text=f"跑緊「{name}」{dur:.0f}s", foreground="#07a")
        self._sc_tick()

    def sc_stop(self):
        self._sc = None
        if hasattr(self, "sc_lbl"):
            self.sc_lbl.configure(text="未跑（控件留返人手）", foreground="#888")

    def _sc_tick(self):
        """10 Hz（50 ms 兩拍先至穩住 tk 寫入）；值寫返入现有 tk 變數 ⇒ 一份真相。"""
        if not getattr(self, "_sc", None):
            return
        sc = self._sc
        now = time.monotonic()
        dt_ms = max(1.0, (now - sc["last"]) * 1000.0)
        sc["last"] = now
        p = (now - sc["t0"]) / sc["dur"]
        if p >= 1.0:
            if self.sc_loop_var.get():
                sc["t0"] = now
                p = 0.0
            else:
                vals = sc["fn"](1.0)
                self._sc_apply(vals, dt_ms)
                self.sc_stop()
                self.sc_lbl.configure(text="跑完（控件留返最後值）", foreground="#07a")
                return
        self._sc_apply(sc["fn"](min(1.0, p)), dt_ms)
        self._arm(50, self._sc_tick, "_sc_tick")

    def _sc_apply(self, vals, dt_ms):
        """通用欄位套用：key＝面板顯示單位；gear／$特鑰各行行自己路徑；
        **冇列嘅欄持原值**（phases 係疊加語義，寫返入 tk 變經 collect() 唯一幀路徑落線）。
        $sim_kw→充電模擬功率（poll_stat 每 500 ms 交 Sender）；$preset→借 V1 preset 一次。"""
        if "gear" in vals:
            self.gear_var.set(str(vals["gear"]))
        for key, val in vals.items():
            if key == "gear":
                continue
            if key.startswith("$"):
                if key == "$sim_kw":
                    self.sim_kw_var.set(float(val))
                elif key == "$preset":
                    if getattr(self, "_sc_last_preset", None) != val:   # edge：只觸發一次
                        self._sc_last_preset = val
                        self.preset(str(val))
                continue
            if key in self.vars:
                v, kind, _off, _ov = self.vars[key]
                try:
                    v.set(bool(val) if kind == "bool" else int(round(float(val))))
                except (tk.TclError, ValueError):
                    pass
        self.push()
        self._ag_step(dt_ms)

    def _ag_vals(self):
        """面板→鏡像嘅**唯一**讀值口徑（劇本 tick 同手動 tick 都食呢份，唔准各寫一份）。"""
        g = lambda k, d=0: int(self.vars[k][0].get()) if k in self.vars else d
        return g("uiSpeed"), g("accelLongitudinal"), g("accelLateral"), g("steeringAngle")

    def _ag_step(self, dt_ms):
        # 鏡像餵同一啲意圖值（唔准第二份來源：呢度讀嘅就係啱啱寫落去嘅變數）
        speed, alon, alat, steer = self._ag_vals()
        dt = max(1.0, float(dt_ms))
        # 先算兜底（同固件順序：set_g_fallback → updateTelemetry ⇒ 仲裁食啱啱嗰份）
        fb_lon, fb_lat = ag_fallback_tics(self.ag_fb, speed, self.gear_var.get(),
                                          steer, self.ag_mirror.now_ms + int(dt))
        #   ⚠ 車速/舵角只准經「推算兜底」呢條路入鏡像：規格書 mode 7 唔食車速 ⇒
        #     updateTelemetry 構造上收唔到 speed（唔准喺呢度「補返」一粒假輸入）。
        self.ag_mirror.update(self.gear_var.get(), alon, alat, dt,
                              fb_lon=fb_lon, fb_lat=fb_lat)
        self._ag_render()

    def _ag_manual_tick(self):
        """冇跑劇本時先頂上；跑緊就交返畀 _sc_apply（一份狀態、一條路徑）。"""
        if not getattr(self, "_sc", None):
            self._ag_step(100)
        self._arm(100, self._ag_manual_tick, "_ag_manual_tick")

    def _ag_render(self):
        m = self.ag_mirror
        self.ag_lbls["g_lon"].configure(text=f"{m.g_lon:+.3f} G (q8={m.g_lon_q8})")
        self.ag_lbls["g_lat"].configure(text=f"{m.g_lat:+.3f} G (q8={m.g_lat_q8})")
        # 仲裁欄：el/er 用 tic 講（同板上 [AG] 嗰兩欄同一份換算），fb 係餵方輸入
        self.ag_lbls["eff"].configure(
            text=f"el={ag_tic_disp(m.eff_lon_q8):+d} tic｜er={ag_tic_disp(m.eff_lat_q8):+d} tic"
                 f"（閘 |raw|<AG_FB_MIN_Q8={AG_FB_MIN_Q8} 先食兜底）")
        self.ag_lbls["fb"].configure(
            text=f"fb_lon={self.ag_fb['lon']:+d}｜fb_lat={self.ag_fb['lat']:+d} tic"
                 f"（餵方閘 <{AG_FB_MIN_SPEED_KMH} km/h ⇒ 橫向 0）")
        # 俯仰＝沿旋轉後豎軸平移嘅 px；顯示鉗 ±1.5 G 所以極值由常數派生（唔准抄死 82）
        self.ag_lbls["pitch"].configure(
            text=f"{m.pitch_px:+d} px（極 ±{m.pitch_max_px}＝±1.5 G 顯示鉗）")
        # 翻滾＝成個刻度盤繞圓心旋轉；**主欄照板上 `[AG] bank=` 嗰個有符最短角**
        #   （固件 `bankQ16()` 做 `(int16_t)` 折返 ⇒ 62878 ≡ −2658），環形原值留喺括號做旁證
        self.ag_lbls["bank"].configure(
            text=f"{ag_bank_disp_q16(m.bank_q16):6d}（板上欄）＝{m.bank_q16:5d} q16 環形"
                 f"｜{m.bank_deg_signed:+.1f}°，極 ±{m.bank_max_q16 * 360.0 / 65536.0:.1f}°")
        self.ag_lbls["fam"].configure(
            text=f"{m.fam} {m.fam_name}" + ("｜幼刻度未到有" if not m.minor_on else "｜幼刻度已有"))
        # 查表即色：色值**現讀固件四張 LUT**（本檔冇抄第二份），同 level/tier 一齊派生
        cols = ag_frame_colors(m.level, m.fam)
        if cols:
            col_txt = "粗 0x%04X｜翼 0x%04X｜環 0x%04X" % cols
        elif m.level < 1:
            col_txt = "level=0 ⇒ 本幀唔畫（退場中）"
        else:
            col_txt = "讀唔到固件色表（表名改咗？selfcheck 色閘會講）"
        self.ag_lbls["color"].configure(text=col_txt)
        self.ag_lbls["level"].configure(text=f"{m.level}/{AG_LEVELS}")
        self.ag_lbls["band"].configure(
            text=f"≥{m.band_rows_floor} 行（環恆等 2·{AG_R_RING2}+1；板上實數睺 [AG] rows=）")

    # ---------------- tab ②：星系雷達 ~BLE ----------------
    def _build_blegalaxy_tab(self, f):
        ttk.Label(f, foreground="#555", justify="left", text=(
            "BleGalaxyRadar（want-on＝P 檔**同**唔喺充電態，§170；粒子＝真 BLE 廣播，RSSI→半徑鉗 [-95,-35]）。\n"
            "⚠ 串口構造上注入唔到假廣播 ⇒ 呢度只控制命令鏈＋食板自己嘅 [BG] 回讀行；\n"
            "   「已排入」唔等於「已落線」，判據只准睺串口 echo（§26 口徑）。"
        )).pack(anchor="w", pady=2)

        row = ttk.Frame(f); row.pack(fill="x", pady=4)
        for txt, cmd in [("~BLE 快照", "~BLE"), ("~BLE=burst 即刻爆一次", "~BLE=burst"),
                         ("~BLE=win=1 開觀察窗", "~BLE=win=1"),
                         ("~BLE=win=0 純順風車", "~BLE=win=0")]:
            ttk.Button(row, text=txt, width=22,
                       command=lambda c=cmd: self.send_text_cmd(c)).pack(side="left", padx=3)

        row2 = ttk.Frame(f); row2.pack(fill="x")
        ttk.Button(row2, text="P 檔預設（檔位=P、車速=0、chargeStatus=0）", width=34,
                   command=self.bg_p_preset).pack(side="left", padx=3)
        ttk.Button(row2, text="清 [BG] 视图", width=10,
                   command=self._bg_clear).pack(side="left", padx=3)
        self.bg_state_lbl = ttk.Label(row2, text="板上狀態：未食到 ~BLE 回讀", foreground="#888")
        self.bg_state_lbl.pack(side="left", padx=8)

        ttk.Label(f, text="—— [BG] 串口回讀（由 V1 取證 buffer 餵，唔另開串口）——").pack(anchor="w", pady=(6, 0))
        lf = ttk.Frame(f); lf.pack(fill="both", expand=True, padx=4)
        self.bg_log = tk.Text(lf, height=12, font=("Menlo", 10), state="disabled",
                              bg="#101820", fg="#d8e0e8", insertbackground="white")
        self.bg_log.pack(fill="both", expand=True)

        ttk.Label(f, foreground="#888", justify="left", text=(
            "判讀表（~BLE dump 欄位，BleGalaxyRadar.cpp bleGalaxyDebugCommand）：ios/xiaomi/google/other/"
            "unknown=品牌粒子數；alive/vis=存活/可見節點；ing/evict=入環/逐出計數；\n"
            "win/refuse=觀察窗開成/被閘阻；burst=衝擊波進行中；r=目前半徑 px；"
            "win_en=觀察窗开关；p=want-on 位（§170：P 檔**同**唔喺充電態先會 1）。\n"
            "脈衝：**§181 起唔自動**（用家「P 檔掃描嘅紅色發射框取消」⇒ 5 s 節拍已停），"
            "唯一入口＝`~BLE=burst` ⇒ 閒時 `burst=0`／`r=0` 係正常，唔准讀做「脈衝壞咗」。\n"
            "⚠ `p=0`／`alive=0` 而檔位確實係 P ⇒ 先疑充電欄食咗 want-on（`chargeStatus` 1..5，"
            "或 >=2 嗰條 `isChargingNow`＝「入電即讓路」），唔好讀做「渲染壞咗」；"
            "上面「P 檔預設」已經連 `chargeStatus` 一齊清返 0。\n"
            "§157 成本賬：plots=本幀落筆嘗試（含 self-erase）／rows=最近補推帶行數（466 行≈28 ms 嗰條大頭）"
            "/push=累計補推筆數；§158 歸因：pend=待擦痕跡節點數／pb=脈衝環未結清位／prows=累計推送行。"
        )).pack(anchor="w", pady=2)

    def bg_p_preset(self):
        """§170 want-on 有兩格條件：`gear == 'P'` **同** 板唔喺充電態（`charge_view_active`
        食 `chargeStatus 1..5` 或 `>=2` 嗰條 `isChargingNow`）。舊寫法只設檔位＋車速，
        「星系雷達活躍態」呢句判詞喺用家玩完充電 tab 之後構造上係假嘅——板上 `p=0`／
        `alive=0` 會俾人讀做「渲染壞咗」（同 §168 注入餓死雷達嗰個形態同一類誤讀）。
        欄位一律經 `_sc_apply`（面板唯一路徑），值集係 `BG_PRESET_FIELDS`，由 selfcheck
        閘 9d 對住固件派生嘅「安全 chargeStatus 值集」驗。"""
        self._sc_apply(dict(BG_PRESET_FIELDS), 100)
        self.stat_lbl.configure(
            text="已設 P 檔＋車速 0＋chargeStatus 0（§170 雷達 want-on 兩格條件齊）")

    def _bg_clear(self):
        self.bg_log.configure(state="normal")
        self.bg_log.delete("1.0", "end")
        self.bg_log.configure(state="disabled")

    # ---------------- tab ③：構建／燒錄 ----------------
    def _build_bf_tab(self, f):
        try:
            ini_text = (REPO_ROOT / "platformio.ini").read_text(encoding="utf-8")
            self.bf_envs = parse_pio_envs(ini_text)
            self.bf_flash_size = parse_board_flash_size(ini_text)
        except Exception as e:
            self.bf_envs, self.bf_flash_size = [], "8MB"
        self._job = None
        self._bf_seen = 0

        ttk.Label(f, foreground="#555", justify="left", text=(
            "env 清單由 platformio.ini 即時派生（唔砌第二份名單）；選中環境會列佢嘅 -D 旗標。\n"
            "⚠ 燒出去嘅係**而家呢份工作樹**（其他 session 可能中途改樹／切分支）⇒ 每次 job 開頭會落 HEAD 證據。\n"
            "紅線：四片齊先准燒（唔准 firmware 獨吞 0x0）；燒錄前自動閂本工具 Sender 交還串口；"
            "lsof／pgrep 見第三者即拒。"
        )).pack(anchor="w", pady=2)

        row = ttk.Frame(f); row.pack(fill="x")
        ttk.Label(row, text="環境:").pack(side="left")
        names = [e["name"] for e in self.bf_envs]
        self.bf_env_cb = ttk.Combobox(row, width=30, state="readonly", values=names)
        if names:
            self.bf_env_cb.current(0)
        self.bf_env_cb.bind("<<ComboboxSelected>>", lambda _e: self._bf_flags_show())
        self.bf_env_cb.pack(side="left", padx=4)
        self.bf_port_lbl = ttk.Label(row, text="port: ?", foreground="#888")
        self.bf_port_lbl.pack(side="left", padx=8)
        self.bf_status = ttk.Label(f, text="_idle", foreground="#888")
        self.bf_status.pack(anchor="w")
        self._bf_flags_show()

        self.bf_btns = {}
        br = ttk.Frame(f); br.pack(fill="x", pady=4)
        for key, txt in [("build", "構建（pio run）"),
                         ("upload", "燒錄（構建＋pio upload）"),
                         ("rescue", "救援：四片直燒 --no-compress"),
                         ("appswap", "只換 app（env 間 A/B 快捷）")]:
            b = ttk.Button(br, text=txt, width=24,
                           command=lambda k=key: self.bf_start(k))
            b.pack(side="left", padx=2)
            self.bf_btns[key] = b
        self.bf_stop_btn = ttk.Button(br, text="停止", width=6, command=self.bf_kill)
        self.bf_stop_btn.pack(side="left", padx=2)

        self.bf_out = tk.Text(f, height=22, font=("Menlo", 10), state="disabled",
                              bg="#14181c", fg="#dfe6ee", insertbackground="white")
        self.bf_out.pack(fill="both", expand=True, pady=2)
        self._bf_poll()

    def _bf_flags_show(self):
        e = self._bf_env_sel()
        if not e:
            self.bf_status.configure(text="platformio.ini 讀唔到 env（repo 根判錯？）")
            return
        hud = [t for t in e["flags"] if t.startswith("-DHUD") or "LED_LINK" in t]
        ext = f"（extends←{e['extends']}）" if e["extends"] else ""
        # 揀中環境嘅旗標摘要直接講喺 status 行（邊條 env 開咗 HUD_AERO_GYRO 一眼看到）
        self.bf_status.configure(
            text="揀咗: " + e["name"] + ext + ": "
                 + (" ".join(hud) if hud else "冇 HUD_* 自訂旗標"))

    def _bf_env_sel(self):
        if not self.bf_envs:
            return None
        i = self.bf_env_cb.current()
        return self.bf_envs[i if i >= 0 else 0]

    def _bf_log(self, s):
        self.bf_out.configure(state="normal")
        self.bf_out.insert("end", s + "\n")
        n = int(float(self.bf_out.index("end-1c").split(".")[0]))
        if n > 4000:
            self.bf_out.delete("1.0", f"{n - 4000}.0")
        self.bf_out.see("end")
        self.bf_out.configure(state="disabled")

    # —— 前置檢查（全部只讀毫秒級；失敗逐條講明，唔准靜吞）——
    def _bf_precheck(self, need_images=None):
        problems = []
        # ① 自己食住串口 ⇒ 先閂（交還端口呢步唔准省）
        if self.sender is not None:
            self.toggle_conn()
            self._bf_log("[bf] 已自動閂本工具連線，交還串口（toggle_conn 有 join）")
        time.sleep(0.15)   # 讓 OS 完成 fd 釋放（Resource busy 嘅窗口期）
        # ② 端口現睇現用：101↔1101 會 flip，永遠唔准硬編碼
        ports = sorted(glob.glob("/dev/cu.usbmodem*"))
        self.bf_port_lbl.configure(text="port: " + (", ".join(ports) if ports else "冇！"))
        if not ports:
            problems.append("冇 /dev/cu.usbmodem* ⇒ 板未插／重新枚舉緊")
            self._bf_port = None
        else:
            self._bf_port = (self.port_cb.get() if self.port_cb.get() in ports else ports[0])
            # ③ lsof：第二把 handle 係「chip stopped responding」嘅頭號根因（recipe 實證）
            rc, out = run_capture(["lsof", "-t", self._bf_port])
            if rc == 0 and out:
                rc2, detail = run_capture(["lsof", self._bf_port])
                problems.append(f"串口俾人食緊:\n{detail}\n⇒ 先清 holder 再燒（唔准燒緊搶端口）")
        # ④ pgrep：其他 Qoder session 同時燒 ⇒ USB-JTAG 俾人中途搶斷
        rc, out = run_capture(["pgrep", "-f", "esptool|scons.py.*upload|pio run"])
        mine = {str(os.getpid())}
        others = [p for p in out.split() if p not in mine]
        # ⚠ 照上面 lsof 嗰步同一個 `rc == 0` 閘：run_capture 出錯時回 (-1, "(異常文字)")，
        #   呢度唔校 rc 就將「pgrep 自己執行唔到」（例：路徑唔夾／權限）讀成一粒「其他
        #   程序 pid」⇒ 前置檢查假拒絕、燒錄成世俾自己擋住（而判詞表面睇落好似真嘅）。
        #   pgrep 冇匹配時 rc=1＋空輸出，呢度同樣放行，唔會漏判。
        if rc == 0 and others:
            problems.append(f"見到其他構建／燒錄程序 (pid {','.join(others)}) ⇒ 枱架要排隊，唔准同燒")
        # ⑤ 映像齊唔齊（紅線 1：四片少一粒就唔准行 esptool 路徑）
        if need_images is not None:
            pairs, missing = need_images
            if missing:
                problems.append("缺少映像：" + "、".join(missing) + " ⇒ 先構建呢個 env 再燒")
        return problems

    def bf_start(self, kind):
        if self._job is not None and self._job.done.is_set() is False:
            self._bf_log("[bf] 已有 job 進行中 ⇒ 先「停止」")
            return
        e = self._bf_env_sel()
        if e is None:
            self._bf_log("[bf] platformio.ini 入面揀唔到 env")
            return
        env_name = e["name"]
        build_dir = REPO_ROOT / ".pio/build" / env_name
        rc, sha = run_capture(["git", "rev-parse", "--short", "HEAD"])
        rc2, br = run_capture(["git", "rev-parse", "--abbrev-ref", "HEAD"])
        self._bf_log(f"===== {kind} [{env_name}] @HEAD={sha}({br}) =====")
        pairs = missing = None
        if kind in ("rescue", "appswap"):
            if kind == "appswap":
                fw = build_dir / "firmware.bin"
                pairs = [("0x10000", fw)] if fw.exists() else []
                missing = [] if fw.exists() else ["0x10000:firmware.bin"]
            else:
                pairs, missing = plan_images(build_dir, env_name)
            problems = self._bf_precheck((pairs, missing))
        else:
            problems = self._bf_precheck() if kind == "upload" else []
            # 純構建唔使查串口（冇燒嘢）；upload 要查
        if problems:
            for p in problems:
                self._bf_log("[bf] 拒： " + p)
            self.bf_status.configure(text=f"拒：{kind} 前置檢查唔過", foreground="#c00")
            return
        pio = shutil.which("pio") or "pio"
        if kind == "build":
            argv = [pio, "run", "-e", env_name]
            extra = {}
        elif kind == "upload":
            argv = [pio, "run", "-e", env_name, "-t", "upload",
                    "--upload-port", self._bf_port]
            extra = {}
        else:
            argv = esptool_argv(self._bf_port, pairs, self.bf_flash_size)
            extra = {"PYTHONPATH": str(ESPTOOL_PY_DIR)}
            self._bf_log("[bf] 命令: " + " ".join(argv))   # 救援路徑要睺到成條命令（可複製落 CLI）
        job = BuildJob(argv, f"{kind}:{env_name}", env_extra=extra)
        self._job = job
        self._bf_seen = 0
        for b in self.bf_btns.values():
            b.configure(state="disabled")
        job.start()

    def bf_kill(self):
        if self._job is not None:
            self._job.kill()

    def _on_close(self):
        """收窗：先打死背景子工，再交還串口，最後先至 destroy。
        ⚠ `BuildJob` 用 `start_new_session=True`（子工自組 session ⇒ GUI 嘅 Ctrl-C
          傳唔到過去，呢個分離係為咺構建唔食 Terminal 中斷），但舊寫法冇任何
          WM_DELETE 處理 ⇒ 喺燒錄中途掯 X：Python 行 `mainloop` 返回就收工（全部
          線程係 daemon），esptool 卻變孤兒繼續食住 /dev/cu.usbmodem*，GUI 已冇
          「停止」掣可以按 ⇒ 用家只能自己 pgrep＋殺，同 _bf_precheck ③④ 兩閘報
          嘅係同一條賬（呢度係源头，唔靠事後請用家清）。"""
        job = self._job
        if job is not None and not job.done.is_set():
            job.kill_and_wait()
        if self.sender is not None:
            try:
                self.toggle_conn()    # 有 join ⇒ 串口確定釋放（同 _bf_precheck ① 嗰步）
            except Exception:
                pass                  # 收工路上 widget 已拆 ⇒ 唔好為報錯留低未關嘅窗
        self.root.destroy()

    def _bf_poll(self):
        """job 行由絕對序號水位餵入（同 §26/_bg_poll 同一個口徑）。"""
        job = self._job
        if job is not None:
            new, total = job.tail(self._bf_seen)
            if total < self._bf_seen:            # 新 job（行計數歸零）⇒ 重新起錨
                self._bf_seen = 0
                new, total = job.tail(0)
            if new:
                self.bf_out.configure(state="normal")
                for line in new:
                    self.bf_out.insert("end", line + "\n")
                n = int(float(self.bf_out.index("end-1c").split(".")[0]))
                if n > 4000:
                    self.bf_out.delete("1.0", f"{n - 4000}.0")
                self.bf_out.see("end")
                self.bf_out.configure(state="disabled")
                self._bf_seen = total
            if job.done.is_set():
                # exit code 先係成敗（2026-10-18 教訓：grep 輸出會假成功）
                ok = (job.rc == 0)
                sizes = [l for l in job.lines if re.search(r"\b(RAM|Flash):", l)]
                self._bf_log(f"[bf] 完場 rc={job.rc} {'SUCCESS' if ok else 'FAIL'}"
                             + (f" | {sizes[-1].strip()}" if ok and sizes else ""))
                if ok and job.label.startswith(("upload", "rescue", "appswap")):
                    self._bf_log("[bf] 燒錄完成 ⇒ 板會重新枚舉；回頂部 Connect 重連再食開機行"
                                 "（boot 行判讀照 V1 取證 tab，RESET 口徑見 README）")
                self._job = None
                for b in self.bf_btns.values():
                    b.configure(state="normal")
                self.bf_status.configure(
                    text=f"{job.label}: " + ("SUCCESS" if ok else f"FAIL rc={job.rc}"),
                    foreground="#07a" if ok else "#c00")
        self._arm(250, self._bf_poll, "_bf_poll")

    def _bg_poll(self):
        """餵食水位同 §26 _ltx_poll 同一個口徑：log_total/log_base 絕對序號起錨，
        ring 截頭時承認 skipped 並照食留存行；新 Sender（計數歸零）重新起錨。"""
        s = self.sender
        if s is not None:
            if s.log_total < self._bg_seen:      # 新會話 ⇒ 重新起錨，唔計丟行
                self._bg_seen = 0
            start = self._bg_seen - s.log_base
            if start < 0:
                # 截頭：將「睇唔到幾多行」落數（舊寫法只起錨唔計數，註解講嘅
                # 「承認丟咗幾多」構造上無從談起 ⇒ 空面板會被讀成「板上冇講」）
                self._bg_skipped += s.log_base - self._bg_seen
                self._bg_seen = s.log_base
                start = 0
            # ⚠ 必須原子切片：舊寫法逐格 `s.log_lines[i]`，讀線程喺迴圈生猛時截頭
            #   （del 頭段 ⇒ 索引移位）會吃移位行甚至 IndexError——而 after() 喺函數
            #   尾先排，拋錯即雷達 tab 永久凍死（「板上冇講嘢」假象）。同 V1 _log_poll
            #   嘅封頂切片修復同一口徑：水位追唔上嘅行留返下一輪，截頭由 skipped 落數。
            limit = s.log_total - self._bg_seen
            batch = s.log_lines[start:start + limit] if limit > 0 else []
            new = [text for _stamp, text in batch if "[BG]" in text]
            self._bg_seen += len(batch)
            if new:
                self.bg_log.configure(state="normal")
                for text in new:
                    if text.startswith("[BG] cmd:") or "ios=" in text:
                        # ⚠ 唔准截斷：§168 主判詞（plots/pend/pb/prows，同 ~BLE dump 嘅
                        #   tier=／win_en=）全喺行尾——舊 [:120] 標題窗對住 ~180 字嘅 dump
                        #   行將判詞構造性切走，睇落「板上冇講」。行長由 printf 格式封頂
                        #   （~200 字），唔使再護 window。
                        self.bg_state_lbl.configure(
                            text="板上狀態 " + text
                                 + (f"｜⚠ 截頭未睺 {self._bg_skipped} 行" if self._bg_skipped else ""))
                    self.bg_log.insert("end", text + "\n")
                shown = int(float(self.bg_log.index("end-1c").split(".")[0]))
                if shown > 300:
                    self.bg_log.delete("1.0", f"{shown - 300}.0")
                self.bg_log.see("end")
                self.bg_log.configure(state="disabled")
        self._arm(250, self._bg_poll, "_bg_poll")


# ============================================================================
# V2 selfcheck：唔開 Tk、唔開串口——斷言鏡像整數路徑＋劇本值域，再委托 V1 selfcheck
#   ⚠ 只證「鏡像數學同固件抄手冇錯」，唔證「板嘅行為啱」（同 §26 selfcheck 同一條界線）。
# ============================================================================
def _v2_selfcheck() -> int:
    bad = 0

    def check(name, ok, detail=""):
        nonlocal bad
        print(f"[v2] {name}: {'OK' if ok else 'MISMATCH'} {detail}")
        if not ok:
            bad += 1

    # 0) 鏡像常數 ⇄ 固件**逐格對帳**（要喺最前面：下面全部數值斷言——pitch ±82 px、
    #    bank ±7041 q16、色表四格閘位——都以呢批常數為前提 ⇒ 固件郁咗一粒而呢度冇跟，
    #    期望值就集體過時，面板吐嘅「預測姿態」就係錯嘢（錯嘅判詞比冇判詞更糟）。
    #    ⚠ 覆蓋下限 35（§172 實算 compared=44；§159 餵方對帳 6 格＋兜底兩粒閘上船 ⇒
    #      現算 compared=52）：正則失效／檔頭改結構 ⇒ 共同欄跌穿即報，
    #      唔准等到低過舊下限 30 先覺（30 係星場年代嘅格子數，場換成姿態環後已過時）。
    n_ag, ag_bad, ag_orphan = ag_mirror_vs_firmware()
    check("鏡像常數 == 固件 #define", not ag_bad, f"{ag_bad[:4]}")
    check("對帳覆蓋唔准空轉", n_ag >= 35, f"compared={n_ag}")
    check("鏡像冇殭屍欄（固件已冇呢粒常數）", not ag_orphan, f"{ag_orphan[:6]}")
    # 0b) 跨模組色值零重疊（self-erase 硬閘，唔係审美）：三粒 direct-fb 場靠「色對得上」
    #     先擦，同值格 ⇒ 檔位交替嘅淡入淡出窗口會擦走別人啱啱畫嘅一筆。§168（0x0861）同
    #     §170（0x47FF）兩手都係目測食啱，而 ChargeEnergyField.h 檔頭一直宣稱呢條 [CF] 色閘
    #     喺本檔存在——之前構造上唔存在，故机械化。覆蓋閘：表食唔到 ⇒ 零格要即刻報，
    #     唔准「冇撞色」默認通過（同 0) 嗰條護欄同一口徑）。
    pal_counts, pal_bad, pal_missing = field_palettes_vs_firmware()
    check("[CF] 色閘 == 跨模組色值零重疊", not pal_bad,
          f"{[(k, v, o) for k, v, o in pal_bad[:3]]}")
    # 覆蓋閘只釘**結構**（具名表數／色格數唔准空轉），唔准抄死今轮嘅 32・51・32 當第二份
    #   真相：固件改表長／加一級係合法改動，抄死就係每輪假紅（照 §168「預期值零抄死」）。
    pal_present = {m: c for m, c in pal_counts.items() if m not in pal_missing}
    check("[CF] 色閘唔准空轉（每粒落地嘅模組都要食到 ≥2 張具名色表）",
          all(n_tab >= 2 and n_cell >= 8 for n_tab, n_cell in pal_present.values())
          and len(pal_present) >= 2,
          f"counts={pal_counts} missing={pal_missing}")
    if "CF" in pal_missing:
        # 充電場未落地（檔冇／未起用）唔算紅，但要喺 selfcheck 講明「今輪冇校 CF」，
        # 唔准俺人睇落好似三粒都過咗。
        print("[v2] 註：CF 色表讀唔到 ⇒ 本輪只校 AG×BG（ChargeEnergyField 未落地或已改名）")
    # 1) C 截斷除法（gcc 口徑，Python floor 會錯）
    check("cdiv 負數截斷", cdiv(-896, 15) == -59, f"got {cdiv(-896, 15)}")
    check("cdiv 正數", cdiv(896, 15) == 59, f"got {cdiv(896, 15)}")
    # 2) 目標 G 刻度：raw+30 ⇒ 恰 1.0G q8=256；raw-30 ⇒ -256
    lon = clampi(cdiv(30 * AG_ACCEL_NUM_Q8, AG_ACCEL_DEN), -AG_G_CEIL_Q8, AG_G_CEIL_Q8)
    check("raw30⇒256q8(1.00G)", lon == 256, f"got {lon}")
    # 3) ±3.0G 總生鉗：raw±127 ⇒ 1083 → 768
    hi = clampi(cdiv(127 * AG_ACCEL_NUM_Q8, AG_ACCEL_DEN), -AG_G_CEIL_Q8, AG_G_CEIL_Q8)
    check("raw127 鉗到 768(3.0G)", hi == 768, f"got {hi}")
    # 4) EMA：dt=100ms 由零追 +256（raw+30 ⇒ 1.0G）⇒ 單調、唔准過頭、最終精準到 256
    m = AgGPMirror()
    trace = []
    for _ in range(400):
        m.update("D", 30, 0, 100)
        trace.append(m.g_lon_q8)
    mono = all(b >= a for a, b in zip(trace, trace[1:]))
    check("EMA 單調唔過頭", mono and max(trace) <= 256,
          f"max={max(trace)}")
    check("EMA 收歛到目標", abs(trace[-1] - 256) <= 1, f"q8={trace[-1]}")
    # 微步補償：目標差 1 q8 ⇒ 每幀行 1（液壓感唔會卡死喺差 1）
    m = AgGPMirror(); m.level = AG_LEVELS; m.g_lon_q8 = 255
    m.update("D", 30, 0, 100)
    check("微步到 256", m.g_lon_q8 == 256, f"q8={m.g_lon_q8}")
    # 5) 幀距鉗位：dt=1000 ⇒ α 照 dt=250 計：step=(256·α)>>8，α=(256·250)//(250+τ)
    #    （若冇鉗位 α=(256·1000)//(1000+τ)=234 ⇒ step 234≠188，一幀就分岔。
    #    ⚠ α 期望值一律**由 AG_TAU_LON_MS 派生**，唔准硬編 148／188（τ 一郁就過時）。）
    m = AgGPMirror(); m.level = AG_LEVELS
    a250 = (256 * 250) // (250 + AG_TAU_LON_MS)
    m.update("D", 30, 0, 1000)
    check("dt=1000 照 250 計", m.g_lon_q8 == ((256 * a250) >> 8),
          f"q8={m.g_lon_q8} α250={a250}")

    def _settle(raw_lon, raw_lat=0, frames=120, dt=100, fb_lon=0, fb_lat=0):
        """企稳到 EMA 收口後嘅姿態鏡像（120 幀×100 ms 遠超 τ90 ⇒ 只剩常數決定形態）。
        fb_* 係 §159 推算兜底 tic（唔傳就係「冇兜底」＝舊形態嗰格）。"""
        mm = AgGPMirror(); mm.level = AG_LEVELS
        for _ in range(frames):
            mm.update("D", raw_lon, raw_lat, dt, fb_lon=fb_lon, fb_lat=fb_lat)
        return mm

    def _q16_signed(a):
        """固件 s_bank_q16 係 uint16 環形角；本閘只講「偏左定偏右」⇒ 折返 ±32768 講 signed。
        算式一律委派 `ag_bank_disp_q16()`（＝固件 `bankQ16()`），呢度唔留第二份折返。"""
        return ag_bank_disp_q16(a)

    # 6) 俯仰：**只食縱 G**（1.0 G ⇒ 55 px，HTML pitchPx=g·55 逐字）＋奇函數對稱＋顯示鉗。
    #    ⚠ 「奇函數」呢條唔係审美：直接 `(disp·k)>>8` 因算術右移向下取整 ⇒ 負半邊多 1 格，
    #      host 閘⑥實測 pitch 跑到 −83..+82（唔對稱）⇒ 固件改做 `ag_odd()`；呢度釘住兩端一致。
    m = _settle(30, 0)
    check("俯仰 1.0G ⇒ 55 px（跟 AG_PITCH_PX_PER_G）",
          m.g_lon_q8 == 256 and m.pitch_px == AG_PITCH_PX_PER_G,
          f"q8={m.g_lon_q8} pitch={m.pitch_px}")
    m_neg = _settle(-30, 0)
    check("俯仰奇函數對稱（−1.0G ⇒ −55 px，唔准負半邊多 1 格）",
          m_neg.pitch_px == -m.pitch_px, f"+{m.pitch_px} / {m_neg.pitch_px}")
    m = _settle(127, 0)
    check("俯仰鉗到 ±1.5G 顯示極（raw127 照樣 ±82）",
          m.g_lon_q8 == AG_G_CEIL_Q8 and m.pitch_px == m.pitch_max_px,
          f"q8={m.g_lon_q8} pitch={m.pitch_px} 極={m.pitch_max_px}")
    m = _settle(0, 30)
    check("橫 G 構造上推唔到俯仰（兩條賬唔准互串）",
          m.pitch_px == 0 and m.g_lon_q8 == 0 and m.bank_q16 != 0,
          f"pitch={m.pitch_px} bank={m.bank_q16}")
    # 6b) 翻滾：**只食橫 G**（1.0 G ⇒ 4694 q16 = 25.8°，HTML bank=−g·0.45 rad）＋對稱＋鉗位。
    #    ⚠ 全部斷言只講**幅度**同 ± 配對，唔校符號方向：`AG_LAT_SIGN` 係未收口嘅 A/B 旋鈕
    #      （總線正負未對過駕駛員視角），喺工具度硬編方向就係拿出廠值當車嘅事實。
    m_p, m_n = _settle(0, 30), _settle(0, -30)
    check("翻滾 1.0G ⇒ |bank|=4694 q16（25.8°，跟 AG_ROLL_K_Q16）",
          abs(_q16_signed(m_p.bank_q16)) == ((256 * AG_ROLL_K_Q16) >> 8),
          f"bank={m_p.bank_q16} signed={_q16_signed(m_p.bank_q16)}")
    check("翻滾 ± 對稱（同 |G| 必須同幅度、反方向 ⇒ 唔准一側多 1 格）",
          _q16_signed(m_p.bank_q16) == -_q16_signed(m_n.bank_q16),
          f"{_q16_signed(m_p.bank_q16)} / {_q16_signed(m_n.bank_q16)}")
    m = _settle(0, 127)
    check("翻滾鉗到 ±1.5G 顯示極", m.bank_max_q16 == ((AG_DISP_CEIL_Q8 * AG_ROLL_K_Q16) >> 8)
          and abs(_q16_signed(m.bank_q16)) == m.bank_max_q16,
          f"|bank|={abs(_q16_signed(m.bank_q16))} 極={m.bank_max_q16}"
          f"（{m.bank_max_q16 * 360.0 / 65536.0:.1f}°）")
    check("縱 G 構造上推唔到翻滾", _settle(30, 0).bank_q16 == 0,
          f"bank={_settle(30, 0).bank_q16}")
    # 6c) 幀距脫鈐：同 (rl, rr) 用唔同 dt／幀數跑，穩定後形態必須一致（同 host 閘⑥同一判詞）
    mA, mB = _settle(30, 20, frames=120, dt=100), _settle(30, 20, frames=400, dt=25)
    check("形態唔食幀距／幀數（只食常數＋輸入）",
          mA.pitch_px == mB.pitch_px and mA.bank_q16 == mB.bank_q16 and mA.fam == mB.fam,
          f"A pitch={mA.pitch_px} bank={mA.bank_q16}｜B pitch={mB.pitch_px} bank={mB.bank_q16}")
    # 7) 色表：|G|² 平方比較（唔開 sqrt）＋回收閘，次序照 HTML getThemeColors
    #    （紅 > 回收綠 > 琥珀 > 青）。呢度每格都將「選嘅 raw」同「閘常數」對帳，唔准抄死結果。
    m = _settle(0, 0)
    check("0 G ⇒ 青表（盤面水平、色唔准憑空翻檔）", m.fam == 0 and m.pitch_px == 0,
          f"fam={m.fam} pitch={m.pitch_px}")
    m_lo, m_hi = _settle(16, 0), _settle(17, 0)
    check("琥珀閘兩邊都校：16tic(136q8, g²≤AMBER)⇒青／17tic(145q8, g²>AMBER)⇒琥珀",
          m_lo.g_lon_q8 ** 2 <= AG_G2_AMBER_Q16 and m_lo.fam == 0
          and m_hi.g_lon_q8 ** 2 > AG_G2_AMBER_Q16 and m_hi.fam == 2,
          f"lo q8={m_lo.g_lon_q8} fam={m_lo.fam}｜hi q8={m_hi.g_lon_q8} fam={m_hi.fam}")
    m = _settle(19, 0)
    check("19tic(0.63G) ⇒ 紅閘未過（g²≤RED）留返琥珀",
          m.g_lon_q8 ** 2 <= AG_G2_RED_Q16 and m.fam == 2,
          f"q8={m.g_lon_q8} g²={m.g_lon_q8 ** 2} RED={AG_G2_RED_Q16} fam={m.fam}")
    m = _settle(30, 0)
    check("1.0G ⇒ 紅（g²>AG_G2_RED_Q16，平方比較唔開 sqrt）",
          m.g_lon_q8 ** 2 > AG_G2_RED_Q16 and m.fam == 3,
          f"g²={m.g_lon_q8 ** 2} fam={m.fam}")
    m = _settle(-19, 0)
    check("回收 −0.63G ⇒ 綠（回收閘排喺琥珀**之前**：g²已過琥珀都係綠）",
          m.g_lon_q8 <= AG_REGEN_Q8 and m.g_lon_q8 ** 2 > AG_G2_AMBER_Q16 and m.fam == 1,
          f"q8={m.g_lon_q8} g²={m.g_lon_q8 ** 2} fam={m.fam}")
    m = _settle(-30, 0)
    check("重煞 −1.0G ⇒ 紅排最前（綠讓位：次序唔准由符號決定）",
          m.g_lon_q8 <= AG_REGEN_Q8 and m.g_lon_q8 ** 2 > AG_G2_RED_Q16 and m.fam == 3,
          f"q8={m.g_lon_q8} fam={m.fam}")
    fam_seq = [_settle(r, 0).fam for r in range(0, 42, 3)]
    check("|G| 由細到大 ⇒ 色表唔准回落（青→琥珀→紅；1 綠只属回收嗰格）",
          all(b >= a for a, b in zip(fam_seq, fam_seq[1:])) and 1 not in fam_seq
          and fam_seq[0] == 0 and fam_seq[-1] == 3,
          f"seq={fam_seq}")
    # 7a) 結構斷言：鏡像**冇 speed 參數**（規格書 mode 7 唔食車速）。
    #     呢條閘點解唔能省：舊星場有 flow 條車速賬，只要有人為咗「接線似啲」喺 update()
    #     補返一粒 speed，屏上就多出一條車速決定嘅形態 ⇒ 用家對住 [AG] 就永遠分唔清邊格推嘅。
    ag_params = list(inspect.signature(AgGPMirror.update).parameters)
    check("update() 唔准有 speed 參數（車速構造上唔係姿態環嘅輸入）",
          "speed" not in ag_params and "speed_kmh" not in ag_params,
          f"params={ag_params[1:]}")
    # 7a2) §159「raw76 真值優先＋推算兜底」：呢條唔係調參閘，係**決定繼承閘**——
    #      粒子流已刪，但板上「彎道有冇反應」嘅答案住喺餵方（NaviUI 段）＋仲裁（模組段）。
    #      呢三格斷言各答一個失效形態：①只抄模組半邊 ⇒ 枱架永遠食 raw=0，判詞③測唔到；
    #      ②仲裁寫成相加 ⇒ 同 G 之下 pitch 比「直接俵呢個值」更大（雙重計數）；
    #      ③兩軸綁成一場二選一 ⇒ 縱向有真值時橫向兜底構造上永遠上唔到場。
    st = ag_fallback_state()
    fb_low = ag_fallback_tics(st, 15, "D", 360, 1000)      # 15 km/h ⇒ 低速閘（判詞③要嘅 20 以下）
    st = ag_fallback_state()
    fb_turn = ag_fallback_tics(st, 40, "D", 360, 1000)     # 40 km/h＋滿舵 ⇒ 有幾何合法橫 G
    st = ag_fallback_state()
    _ = ag_fallback_tics(st, 40, "D", 360, 1000)
    fb_hold = ag_fallback_tics(st, 40, "P", 360, 1100)     # 退 D ⇒ 五隻 static 一齊歸零
    check("§159 餵方：低速閘<20 ⇒ 橫向 0｜40 km/h 滿舵 ⇒ 有數（>0 tic）｜退 D ⇒ 全歸零",
          fb_low[1] == 0 and fb_turn[1] != 0 and fb_hold == (0, 0),
          f"low={fb_low} turn={fb_turn} hold={fb_hold}")
    m_raw = _settle(15, 0, fb_lon=45, fb_lat=45)
    m_only = _settle(15, 0)
    m_fb = _settle(0, 0, fb_lon=45)
    m_direct = _settle(45, 0)
    q45 = clampi(cdiv(45 * AG_ACCEL_NUM_Q8, AG_ACCEL_DEN), -AG_G_CEIL_Q8, AG_G_CEIL_Q8)
    q15 = clampi(cdiv(15 * AG_ACCEL_NUM_Q8, AG_ACCEL_DEN), -AG_G_CEIL_Q8, AG_G_CEIL_Q8)
    check("§159 仲裁：raw15 贏過 fb45（el==raw、形態==冇兜底 ⇒ 唔准相加）",
          m_raw.eff_lon_q8 == q15 and m_raw.pitch_px == m_only.pitch_px,
          f"el={m_raw.eff_lon_q8} raw={q15} pitch={m_raw.pitch_px}/{m_only.pitch_px}")
    check("§159 仲裁：raw 耳背 ⇒ 兜底上位，而且頂落嘅形態等於「raw 直接俵呢個值」",
          m_fb.eff_lon_q8 == q45 and m_fb.pitch_px == m_direct.pitch_px and
          m_fb.pitch_px != m_only.pitch_px,
          f"fb={m_fb.pitch_px} direct={m_direct.pitch_px} raw15={m_only.pitch_px}")
    check("§159 仲裁逐軸獨立（縱有真值、橫耳背 ⇒ el=raw 而 er=fb）",
          m_raw.eff_lon_q8 == q15 and m_raw.eff_lat_q8 == q45,
          f"el={m_raw.eff_lon_q8} er={m_raw.eff_lat_q8}")
    # 固件側結構錨：仲裁規則郁咗（例如由「一次取大」改做「相加」），鏡像照舊就係假判詞。
    try:
        ag_cpp = (REPO_ROOT / "src" / "AeroGyro.cpp").read_text(
            encoding="utf-8", errors="replace")
    except OSError:
        ag_cpp = ""
    n_fb_gate = ag_cpp.count("AG_FB_MIN_Q8")
    check("固件仲裁欄喺度（|raw|>=AG_FB_MIN_Q8 逐軸兩條式；鏡像先至有根據）",
          n_fb_gate >= 2 and "s_eff_lon_q8 = " in ag_cpp and "s_fb_lon" in ag_cpp,
          f"AG_FB_MIN_Q8 出現 {n_fb_gate} 次")
    # §172 枱架實測：rl=−19 ⇒ 板上 el=−18，而鏡像用 Python floor 印咗 −19 ⇒ 預期欄本身寫錯
    #   （固件係 C 向零截斷）。呢條閘就係鎖住「el=/er= 兩欄嘅取整方向」，唔准再靠肉眼對。
    q19n = clampi(cdiv(-19 * AG_ACCEL_NUM_Q8, AG_ACCEL_DEN), -AG_G_CEIL_Q8, AG_G_CEIL_Q8)
    check("§159 取整口徑：el=/er= 欄照固件向零截斷（−19 tic ⇒ −18，唔係 floor 嘅 −19）",
          ag_tic_disp(q19n) == -18 and ag_tic_disp(-q19n) == 18 and
          "AeroGyro::effLonQ8() * 15 / 128" in (REPO_ROOT / "src" / "NaviUI.cpp")
          .read_text(encoding="utf-8", errors="replace"),
          f"q8={q19n} disp={ag_tic_disp(q19n)}")
    # 7b) 幾何偏序（全部由固件常數派生）：中央淨空 ⇒ 梯級構造上入唔到數字區；刻度由環向內生；
    #     三檔 tier 次序＝落筆次序「亮者先行」嘅根據（黑像素閘先到先得 ⇒ 次序錯就係讀感錯）。
    check("幾何偏序：中央淨空 < 翼內端 < 梯外端 < 地平線外端 < 圓盤閘",
          AG_LAD_IN_MAJ < AG_LAD_IN_WNG < AG_LAD_OUT < AG_LAD_OUT_HOR < AG_R_OUT,
          f"{AG_LAD_IN_MAJ}<{AG_LAD_IN_WNG}<{AG_LAD_OUT}<{AG_LAD_OUT_HOR}<{AG_R_OUT}")
    check("刻度由環向內生（外端=環半徑；粗刻度內端比幼刻度更入 ⇒ 粗刻度較長）",
          AG_R_TICK_OUT == AG_R_RING and AG_R_TICK_IN_MAJ < AG_R_TICK_IN_MIN < AG_R_TICK_OUT,
          f"maj={AG_R_TICK_IN_MAJ} min={AG_R_TICK_IN_MIN} out={AG_R_TICK_OUT}")
    check("tier 次序：環 < 翼 < 地平線（亮者先行先至食得到黑像素閘）",
          AG_TIER_RING < AG_TIER_WING < AG_TIER_BAR,
          f"{AG_TIER_RING}/{AG_TIER_WING}/{AG_TIER_BAR}")
    # 7c) 淡入級推形態：幼刻度要 level ≥ AG_MINOR_MIN_LEVEL 先至有（唔准突現）；
    #     同 level 三檔色必須**分得開**（用家鐵律：指示要喺最小輸入就睇到，唔准全場同色）。
    probe = AgGPMirror()
    probe.level = AG_MINOR_MIN_LEVEL - 1
    minor_lo = probe.minor_on
    probe.level = AG_MINOR_MIN_LEVEL
    check("幼刻度帶閘：level=MIN−1 冇、level=MIN 有（淡入过半先至有墨，唔准突現）",
          not minor_lo and probe.minor_on, f"MIN={AG_MINOR_MIN_LEVEL}")
    # 8) 淡入/退場閘：D 檔 2 s 入場（AG_FADE_STEP_PER_S 級/秒）；P 檔 ⇒ level 落 0
    #    ⇒ 物理唔算，跟隨器＋姿態形態全部歸零（呢度歸零係**鏡像**嘅賬，板上殘影要靠 self-erase）
    mm = AgGPMirror()
    elapsed = 0
    while mm.level < AG_LEVELS and elapsed < 10000:
        mm.update("D", 0, 0, 125)
        elapsed += 125
    check("入場時長 == 1000·LEVELS/FADE_STEP_PER_S（唔准突現）",
          elapsed == 1000 * AG_LEVELS // AG_FADE_STEP_PER_S,
          f"ms={elapsed} 預期={1000 * AG_LEVELS // AG_FADE_STEP_PER_S}")
    m = _settle(30, 20, frames=100)
    for _ in range(300):
        m.update("P", 30, 20, 100)
    check("退場後跟隨器與姿態形態歸零",
          m.level == 0 and m.g_lon_q8 == 0 and m.g_lat_q8 == 0
          and m.bank_q16 == 0 and m.pitch_px == 0 and m.fam == 0,
          f"level={m.level} q8={m.g_lon_q8}/{m.g_lat_q8} pitch={m.pitch_px} "
          f"bank={m.bank_q16} fam={m.fam}")
    # 8b) 色表**現讀**固件（呢度唔准抄色值）：四張表讀到、表長 == AG_LEVELS、64 格互唔同值，
    #     而 level 满級時「粗」嗰格一定食到表末格（= 規格書主色，鐵律 4 查表即色嘅落點）。
    luts = ag_luts_from_firmware()
    all_cells = [c for cols in luts.values() for c in cols]
    check("現讀固件色表：4 張、每張 AG_LEVELS 格、64 格全部互唔同值",
          len(luts) == 4 and all(len(c) == AG_LEVELS for c in luts.values())
          and len(set(all_cells)) == len(all_cells),
          f"tables={sorted(luts)} 格={len(all_cells)} 去重={len(set(all_cells))}")
    bar_full = ag_frame_colors(AG_LEVELS, 0)
    check("满級 ⇒ 粗刻度色 == 表末格（primary），且三檔 tier 色分得開",
          bar_full is not None and bar_full[0] == luts["s_lut_cyan"][AG_LEVELS - 1]
          and len({ag_tier_index(AG_LEVELS - 1, t) for t in
                   (AG_TIER_BAR, AG_TIER_WING, AG_TIER_RING)}) == 3,
          f"colors={tuple('0x%04X' % c for c in bar_full) if bar_full else None}")
    # 9) 劇本值域：逐 50ms 採樣，全部欄位要喺面板顯示單位範圍＋gear 名稱合法＋特鑰有效
    #    （越界＝collect()/pack 截位假象；呢條界 V1「幀解碼對帳」同样答唔落線，先喺呢度擋）
    for name, dur, fn in SCENARIOS:
        t = 0.0
        ok, detail = True, ""
        while t <= dur:
            v = fn(min(1.0, t / dur))
            if "gear" in v and v["gear"] not in GEAR_RAW:
                ok, detail = False, f"gear={v['gear']}"
            for k, val in v.items():
                if k.startswith("$"):
                    if k == "$sim_kw" and not (0.0 <= float(val) <= 250.0):
                        ok, detail = False, k
                    if k == "$preset" and val not in SCENARIO_PRESET_NAMES:
                        ok, detail = False, f"$preset={val}"
                    continue
                if k in SCENARIO_BOUNDS:
                    lo, hi = SCENARIO_BOUNDS[k]
                    if not (lo - 0.001 <= float(val) <= hi + 0.001):
                        ok, detail = False, f"{k}={val}"
            t += 0.05
        check(f"劇本值域「{name}」", ok, detail)
    # 9b) 快捷預設條逐粒核對**現讀自 V1** 嘅 preset 名單：閘 9 只食 SCENARIOS，而快捷條
    #     要開咗 Tk 先執行 ⇒ 冇呢條閘就係「V1 改名／刪粒 preset ⇒ 按钮靜默 fall-through
    #     只 apply DEFAULTS，selfcheck 照綠」。名單本身唔再抄死（見 SCENARIO_PRESET_NAMES）。
    quick_bad = [n for _txt, n in QUICK_PRESETS if n not in SCENARIO_PRESET_NAMES]
    check("快捷條 preset 名 == V1 現讀名單", not quick_bad,
          f"缺={quick_bad[:4]} 現讀={len(SCENARIO_PRESET_NAMES)} 快捷={len(QUICK_PRESETS)}")
    # 9b) _bg_poll 餵食水位（唔開 Tk／唔開串口）：ring 截頭要**落數**並講喺面板上，
    #     唔准把「未睺」講成「板上冇講」（V1 §26 selfcheck 對 probe.skipped 有同樣斷言）
    class _Out:
        def __init__(self): self.rows = []
        def configure(self, **k): pass
        def insert(self, pos, text, tags=None): self.rows.append(text)
        def index(self, pos): return f"{len(self.rows) + 1}.0"
        def delete(self, a, b): pass
        def see(self, pos): pass

    class _Lbl:
        def __init__(self): self.text = ""
        def configure(self, **k): self.text = k.get("text", self.text)

    class _Null:
        def after(self, *_a, **_k): pass

    class _Ring:
        def __init__(self, cap=3):
            self.cap, self.log_lines, self.log_total, self.log_base = cap, [], 0, 0
        def push(self, text):
            self.log_lines.append(("00:00:00.000", text))
            self.log_total += 1
            over = len(self.log_lines) - self.cap
            if over > 0:
                del self.log_lines[:over]
                self.log_base += over

    bg_app = AppV2.__new__(AppV2)
    bg_app.root, bg_app.bg_log, bg_app.bg_state_lbl = _Null(), _Out(), _Lbl()
    bg_app._bg_seen, bg_app._bg_skipped = 0, 0
    ring = _Ring()
    bg_app.sender = ring
    ring.push("[BG] ios=1 xiaomi=0 google=0 alive=1 vis=1 p=1")
    bg_app._bg_poll()
    check("[BG] 首行食到＋無截頭唔准講截頭",
          bg_app._bg_seen == 1 and bg_app._bg_skipped == 0
          and "截頭" not in bg_app.bg_state_lbl.text, bg_app.bg_state_lbl.text[:60])
    for tx in ("[BG] ios=2 alive=2 p=1", "[RAW76] 唔關事", "[FRAMESTAT] fr=10", "[BG] ios=3 alive=3 p=1"):
        ring.push(tx)                      # cap=3 ⇒ 留存 [FRAMESTAT]/[BG] ios=3 前後三行
    bg_app._bg_poll()                      # 呢輪先至追返：ios=2 已被截頭、構造上睇唔到
    check("[BG] 截頭落數＋留存行照食",
          bg_app._bg_skipped == 1 and "截頭未睺 1 行" in bg_app.bg_state_lbl.text
          and any("ios=3" in r for r in bg_app.bg_log.rows),
          f"skipped={bg_app._bg_skipped} lbl={bg_app.bg_state_lbl.text[-24:]}")
    # 9c) 真長嘅 ~BLE dump 行（BleGalaxyRadar.cpp printf 实际 ~190 字）：§168 主判詞
    #     （tier=／win_en=／plots／pend／pb／prows）全部喺 120 字之後 ⇒ 邊日有人將
    #     標題改返截斷窗，呢條閘即刻紅（上面兩條假行太短，構造上測唔到呢一點）。
    ring.push("[BG] ios=1 xiaomi=0 google=2 other=0 unknown=3 alive=2 vis=1 "
              "tier=0/1/4 ing=12 evict=3 win=5 refuse=20 burst=1 r=65 "
              "win_en=1 p=1 plots=596 rows=88 push=3421 pend=2 pb=1 prows=15980")
    bg_app._bg_poll()
    lbl9c = bg_app.bg_state_lbl.text
    check("[BG] 標題唔准截走行尾判詞（tier/win_en/plots/pend/pb/prows 要齊）",
          all(t in lbl9c for t in ("tier=0/1/4", "win_en=1", "plots=596",
                                   "pend=2", "pb=1", "prows=15980")),
          f"len={len(lbl9c)} tail={lbl9c[-40:]}")
    # 9d) §170 雷達 want-on 仲裁：`p=` 而家要**兩格**條件齊（P 檔 ＋ 唔喺充電態），而「邊格
    #     chargeStatus 會擋」係固件四條線索派生嘅數（現讀，唔准喺呢度抄 1..5／硬編 0）。
    #     呢條閘點解唔能省：面板快捷設檔淨設檔位＋車速 ⇒ 用家玩完充電 tab 再落 P 檔預設，
    #     板上 `p=0`／`alive=0`／`tier=0/0/0` 睇落同「渲染壞咗」一模一樣＝錯判詞。
    #     ⚠ 讓路段空集都要紅：正則失準會令「安全值」測試構造上永遠通過（假綠）。
    try:
        bg_gear, bg_block, bg_safe = bg_want_on_from_firmware()
        bg_err = ""
    except (ValueError, OSError, KeyError) as e:
        bg_gear, bg_block, bg_safe, bg_err = "?", frozenset(), frozenset(), \
            f"{type(e).__name__}: {e}"
    check("§170 雷達 want-on 線索喺固件讀到（呼叫點／s_gear_p／charge_view_active／codec 兩閘）",
          not bg_err and bool(bg_block) and bool(bg_safe),
          bg_err or f"gear={bg_gear} 讓路段={sorted(bg_block)} 安全段={sorted(bg_safe)}")
    check("§170「P 檔預設」落嘅欄位真係滿足固件 want-on（檔位字母＋充電欄唔喺讓路段）",
          BG_PRESET_FIELDS.get("gear") == bg_gear
          and BG_PRESET_FIELDS.get("chargeStatus") in bg_safe,
          f"preset gear={BG_PRESET_FIELDS.get('gear')} "
          f"chargeStatus={BG_PRESET_FIELDS.get('chargeStatus')} 固件檔位={bg_gear}")
    # 9e) §179一批 口徑跟手：V2 四條 Tk 輪詢鏈（`_ag_manual_tick`／`_sc_tick`／`_bf_poll`／
    #     `_bg_poll`）嘅 re-arm 一律食 V1 `App._arm()`，唔准再直接排 `self.root.after`。
    #     點解要閘：舊形態係 `after(...)` 排喺每條鏈嘅**最後一句**、前面冇任何保護 ⇒
    #     任何一次拋錯（widget 被拆、Sender 欄位俾讀線程改到一半）就係成條鏈永久靜默，
    #     而顶欄照寫「注入中／跑緊」——姿態鏡像凍喺最後一幀會被讀成「板上冇反應」，
    #     雷達 tab 凍死會被讀成「板吐咗零行」，全部係本專案最難取證嗰類假綠。
    #     ⚠ 本檔 `__bg_poll` 嗰段註解早就承認「after() 喺尾先排，拋錯即雷達 tab 永久凍死」，
    #     但當時只修咗 IndexError 嗰個源头，鏈層保護一直欠住 ⇒ 呢度結構＋行為兩邊都釘：
    #     結構（源文唔准有直接 after、四條鏈都要有 `_arm(..., "名")` 嗰句）＋行為
    #     （毒死一拍都要留痕喺 `poll_err`、並**恰好一次**補排下一拍，唔准雙排）。
    #     ⚠ 唔開 Tk、唔開串口（食 9b 嗰套假 widget／假 ring），同 §179 各條閘同一條界線。
    #     ⚠ 針要砌出嚟（下面嗰句係拆字拼嘅）：字面寫喺源文 ⇒ 呢條閘會捉到自己呢一行，
    #       實測 first run 就假紅一次（直接 after=1）。拼字先至講到「除咗本條掃描以外，
    #       全檔冇人再用直接排程」。
    v2_src = Path(__file__).resolve().read_text(encoding="utf-8", errors="replace")
    # 兩支針都要拆字砌：字面寫落源文 ⇒ 掃描會捉到自己呢一行（實測 first run 假紅過一次，
    #   舊帳照留在呢度：`direct after=1`）。
    direct_after = [l for l in v2_src.splitlines() if ("self.root." + "after(") in l]
    arm_lines = [l for l in v2_src.splitlines() if ("self._arm" + "(") in l]
    missing = [n for n in ("_ag_manual_tick", "_sc_tick", "_bf_poll", "_bg_poll")
               if not any(n in l for l in arm_lines)]
    # 排程位要**恰好** 5 格：四條鏈尾＋AG 心跳起手。加一條鏈就要同時改呢格，唔准默默
    #   （跌穿即代表有人刪咗某條鏈嘅 re-arm ⇒ 嗰條鏈行完一拍就永久靜默）。
    check("§179 V2 輪詢鏈 re-arm 全部經 _arm()（冇直接 root.after）",
          not direct_after and not missing and len(arm_lines) == 5,
          f"直接 after={len(direct_after)} 缺鏈={missing} 排程位={len(arm_lines)}")

    class _RecRoot:
        def __init__(self): self.jobs = []
        def after(self, ms, fn): self.jobs.append((ms, fn))

    poisoned = type("_Poison", (), {"log_total": "唔係數", "log_base": 0,
                                    "log_lines": []})()
    pe_app = AppV2.__new__(AppV2)
    pe_app.root, pe_app.bg_log, pe_app.bg_state_lbl = _RecRoot(), _Out(), _Lbl()
    pe_app._bg_seen, pe_app._bg_skipped = 0, 0
    pe_app.poll_err, pe_app.sender = None, poisoned
    pe_app._arm(250, pe_app._bg_poll, "_bg_poll")   # 排第一拍（同 `__init__` 嗰手同形）
    pe_app.root.jobs[-1][1]()                       # 行呢拍：`log_total` 係字串 ⇒ 必拋
    check("§179 毒死一拍唔准靜默：留痕＋恰好一次補排下一拍",
          len(pe_app.root.jobs) == 2 and bool(pe_app.poll_err)
          and "_bg_poll" in str(pe_app.poll_err),
          f"jobs={len(pe_app.root.jobs)} err={str(pe_app.poll_err)[:70]}")
    pe_app.sender.log_total = 0                     # 解 poison ⇒ 同一條鏈要照樣行得落
    pe_app.root.jobs[-1][1]()
    check("§179 補返嗰拍真係接返落去（唔係排咗個死拍当過）",
          len(pe_app.root.jobs) == 3, f"jobs={len(pe_app.root.jobs)}")
    # 9f) V1↔V2 「inherited 方法食嘅属性有冇登記」契約（上面 9e 嗰手補嘅數要有人守）：
    #     `AppV2` 唔 call `v1.App.__init__`，佢自己重寫嗰段运行期狀態 ⇒ V1 init 登記嘅
    #     每一粒 `self.*`，只要 V2 有用到對應 inherited 方法，就必須喺 V2 都有同等登記。
    #     實測帳：本條上船之前 V2 独缺 `poll_err` 一粒 ⇒ Connect 第一拍 `poll_stat()` 就
    #     AttributeError、狀態鏈構造上起唔到（`toggle_conn` 直接叫，唔經 `_arm`，冇人接）。
    #     ⚠ 動態登記都要認：`temp_lbl_in`／`temp_lbl_out` 係 `setattr(self, f"...")` 落嘅，
    #     只認 `self.X =` 嗰種寫法會報假紅（呢條閘第一次寫就踩過，照留帳）。
    v1_i_src = inspect.getsource(v1.App.__init__)
    v2_c_src = inspect.getsource(AppV2)
    v1_attrs = set(re.findall(r"self\.(\w+)\s*=", v1_i_src))
    v2_static = set(re.findall(r"self\.(\w+)\s*=", v2_c_src))
    v2_dyn_prefixes = [p for p in re.findall(r'setattr\(\s*self\s*,\s*f?"([^"{]*)\{', v2_c_src)]
    drift = sorted(a for a in v1_attrs
                   if a not in v2_static
                   and not any(re.fullmatch(re.escape(p) + r"\w+", a) for p in v2_dyn_prefixes))
    # 覆蓋下限：V1 init 嗰段改到用嚟抽唔到屬性（改名／換寫法）⇒ drift 會空轉變假綠。
    check("§179 V2 登記齊 V1 App.__init__ 嘅运行期 self.*（inherited 唔食未登記屬性）",
          not drift and len(v1_attrs) >= 30,
          f"V1 init={len(v1_attrs)} 動態登記前綴={v2_dyn_prefixes} 缺={drift}")
    # 10) 構建／燒錄面（唔碰真硬件：只測派生同閘邏輯）
    ini_text = (REPO_ROOT / "platformio.ini").read_text(encoding="utf-8")
    envs = parse_pio_envs(ini_text)
    names = [e["name"] for e in envs]
    check("env 派生自 platformio.ini", len(names) >= 8,
          f"{len(names)} 條")
    by = {e["name"]: e for e in envs}
    check("-gyro 帶 HUD_AERO_GYRO=1",
          "-DHUD_AERO_GYRO=1" in by.get("esp32-s3-devkitc-1-gyro", {}).get("flags", []))
    check("-blegalaxy 帶 HUD_BLEGALAXY=1",
          "-DHUD_BLEGALAXY=1" in by.get("esp32-s3-devkitc-1-blegalaxy", {}).get("flags", []))
    base_flags = by.get("esp32-s3-devkitc-1", {}).get("flags", [])
    check("base 唔帶姿態環/雷達旗",
          "-DHUD_AERO_GYRO=1" not in base_flags and "-DHUD_BLEGALAXY=1" not in base_flags,
          " ".join(base_flags[:6]))
    check("flash_size 派生", parse_board_flash_size(ini_text) in ("8MB", "16MB", "4MB"),
          parse_board_flash_size(ini_text))
    # 四片閘（紅線 1）：冇構建過嘅 env ⇒ missing 要釘住 firmware/bootloader，pairs 唔准得 firmware 獨吞
    pairs, missing = plan_images(REPO_ROOT / ".pio/build" / "__唔存在__", "__唔存在__")
    check("缺片即拒", any("firmware.bin" in m for m in missing)
          and any("bootloader.bin" in m for m in missing), f"missing={missing}")
    fake4 = [("0x0", Path("/tmp/bootloader.bin")), ("0x8000", Path("/tmp/partitions.bin")),
             ("0xe000", Path("/tmp/boot_app0.bin")), ("0x10000", Path("/tmp/firmware.bin"))]
    argv = esptool_argv("/dev/cu.usbmodemX", fake4, "8MB")
    joined = " ".join(argv)
    check("--no-compress 喺度", "--no-compress" in argv)
    check("唔准同 -z 打架", "-z" not in argv and "--compress" not in joined)
    check("救援路徑四片全列", all(a in argv for a, _ in fake4) and joined.count(".bin") == 4)
    # 10b) 子工收口實測（唔碰硬件、唔開 Tk／串口）：食住 SIGTERM 唔死嘅 stub 必須俾
    #   `kill_and_wait` 打死。⚠ 呢度唔係「有呢個函數就算過」：收窗留低孤兒 esptool
    #   正正係 `_bf_precheck` ③ 嗰條「串口俾人食緊」嘅源头，而升格路徑（Timer／
    #   SIGKILL）光 py_compile 構造上證唔到 ⇒ 用一粒真子工跑一次，幾秒级。
    stub = BuildJob(["/bin/sh", "-c", "trap '' TERM; sleep 10"], "stub")
    stub.start()
    t_deadline = time.monotonic() + 3.0
    while stub._proc is None and time.monotonic() < t_deadline:
        time.sleep(0.02)
    stub_pid = stub._proc.pid if stub._proc is not None else None
    stub.kill_and_wait(grace=1.0)
    # done 已 set ⇒ run() 嗰邊 `p.wait()` 已收尸（唔會留殭屍俾 os.kill 誤判「仲生」）
    try:
        os.kill(stub_pid, 0)
        alive = True
    except (ProcessLookupError, TypeError):
        alive = stub_pid is None
    except OSError:
        alive = True
    check("SIGTERM 唔理嘅子工都要收口",
          stub.done.is_set() and not alive and stub.rc != 0,
          f"done={stub.done.is_set()} rc={stub.rc} alive={alive}")
    # 10c) §178 S1「熄屏射頻退避」固件側結構錨（唔碰硬件、唔開串口）：
    #   本批冇板級數（未燒），但有三條判詞屬**構造性**、今天就能釘死：
    #     ① 兩道節流閘一定要食同一粒巨集——只改一道 ⇒ 内层 2 s 靜靜鉗返階梯，
    #        睇落有 `[SLEEP] step=` 遞增而射頻佔空比冇變（最難由肉眼發現嘅假退避）；
    #     ② 掃描參數（active／interval 160／window 80／3 s 窗）一行唔准改——改咗就
    #        變成用「掃得淺」換「瞓得耐」，兩單账混做一體；
    #     ③ 閘 0（出货）要展開成常數 `(2000u)` ⇒ 先至撑得住「default env 逐字相同」
    #        呢條實證（本次沙箱實測：default 改前改後 RAM 145,752／Flash 2,404,293 一致）。
    #   階梯表本身**現讀固件**（唔准喺呢度抄一份數字當第二份真相）。
    try:
        ts_cpp = (REPO_ROOT / "src" / "TeslaSerial.cpp").read_text(
            encoding="utf-8", errors="replace")
        ts_h = (REPO_ROOT / "src" / "TeslaSerial.h").read_text(
            encoding="utf-8", errors="replace")
        hf_h = (REPO_ROOT / "src" / "HudFeatures.h").read_text(
            encoding="utf-8", errors="replace")
        mn_cpp = (REPO_ROOT / "src" / "main.cpp").read_text(
            encoding="utf-8", errors="replace")
    except OSError:
        ts_cpp = ts_h = hf_h = mn_cpp = ""
    check("§178 閘預設 0（出货映像零 footprint；HUD_SLEEP_BACKOFF_MAX_MS 有值）",
          "#define HUD_SLEEP_BACKOFF 0" in hf_h and "HUD_SLEEP_BACKOFF_MAX_MS" in hf_h,
          "")
    check("§178 兩道節流閘食同一粒 TESLA_SCAN_GAP_MS()（舊字面 2000 兩处全部退場）",
          "m_lastReconnectAttemptMs > TESLA_SCAN_GAP_MS()" in ts_cpp and
          "s_lastNimbleScanMs < gap_ms" in ts_cpp and
          "const uint32_t gap_ms = TESLA_SCAN_GAP_MS();" in ts_cpp and
          "m_lastReconnectAttemptMs > 2000" not in ts_cpp and
          "s_lastNimbleScanMs < 2000" not in ts_cpp,
          f"gap 呼叫 {ts_cpp.count('TESLA_SCAN_GAP_MS()')} 处")
    check("§178 掃描射頻參數冇被退避拖細（interval 160／window 80／3 s 窗照舊）",
          "pScan->setInterval(160);" in ts_cpp and "pScan->setWindow(80);" in ts_cpp and
          "pScan->start(3, nullptr, false);" in ts_cpp,
          "")
    check("§178 閘 0 展開成常數（唔准留低冇人食嘅符號，否則 §176 對帳報銷）",
          "#define TESLA_SCAN_GAP_MS()     (2000u)" in ts_cpp,
          "")
    lad = re.search(r"kBackoffLadderMs\[\]\s*=\s*\{([^}]*)\}", ts_cpp)
    ladder = [int(x) for x in re.findall(r"\d+", lad.group(1))] if lad else []
    mx = re.search(r"#define\s+HUD_SLEEP_BACKOFF_MAX_MS\s+(\d+)", hf_h)
    check("§178 階梯現讀固件：首格 == 2000（屏亮恒等原節流）、單調不減、尾格 <= 上限",
          bool(ladder) and ladder[0] == 2000 and
          all(b >= a for a, b in zip(ladder, ladder[1:])) and
          bool(mx) and ladder[-1] <= int(mx.group(1)),
          f"ladder={ladder} max={mx.group(1) if mx else '?'}")
    check("§178 歸零路徑齊（食到一幀／~R／退避解除各一手，升格只喺真起掃嗰度）",
          ts_cpp.count("TESLA_BACKOFF_RESET();") >= 3 and
          ts_cpp.count("TESLA_BACKOFF_STEP_UP();") == 1 and
          "void teslaSetRadioBackoff(bool on);" in ts_h,
          f"reset={ts_cpp.count('TESLA_BACKOFF_RESET();')} step={ts_cpp.count('TESLA_BACKOFF_STEP_UP();')}")
    check("§178 餵方喺 `panel_off_request`（唔准自己再判一次「而家係咪瞇緊」）",
          "teslaSetRadioBackoff(panel_off_request);" in mn_cpp and
          mn_cpp.count("teslaSetRadioBackoff(") == 1,
          f"main.cpp 呼叫 {mn_cpp.count('teslaSetRadioBackoff(')} 处")
    # 11) V1 selfcheck 委托（LED 連線判詞照過，V2 冇改 V1 一行判據）
    print("[v2] 委托 V1 --selfcheck …")
    v1_bad = v1._ltx_selfcheck()
    check("V1 selfcheck 委托", v1_bad == 0, f"rc={v1_bad}")
    return bad


def main():
    if len(sys.argv) > 1 and sys.argv[1] == "--selfcheck":
        sys.exit(1 if _v2_selfcheck() else 0)
    root = tk.Tk()
    AppV2(root)
    root.mainloop()


if __name__ == "__main__":
    main()
