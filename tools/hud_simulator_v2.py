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
      ① 「星場劇本」— CyberStarfield 時序劇本引擎＋G 值鏡像面板（§146–§152）。
      ② 「星系雷達」— BleGalaxyRadar 嘅 ~BLE 命令面＋[BG] 取證视图（§151–§153）。
      ③ 「構建／燒錄」— env 由 platformio.ini 派生，背景線程跑 pio／esptool（GUI 唔凍死）；
        燒錄前置檢查照用家 memory 嘅四條紅線逐條落：四片齊先准燒（firmware 獨吞 0x0＝
        變磚案）、自動閂返自己 Sender 交還串口、lsof／pgrep 見第三者即拒（搶枱架案）、
        --no-compress 唔帶 -z（argparse 打架案）；成敗只判 exit code 唔准 grep 輸出
        （假 21/21 案）；每次 job 開頭落一格 git HEAD ⇒ 「燒出嚟嘅係邊份樹」有數得下。
      ④ 劇本包 15 條：星場 5＋行車工況 4（城市衝街停/高速巡航/山路連彎/泊車入位）＋
        充電全流程＋AP 全程＋警示燈光 4（AEB/BSM/夜燈循環/胎壓突發）。
  * ⚠ 劇本引擎係**疊加語義**：每 tick 只寫劇本列明嘅欄入现有 tk 變數（其他欄持原值），
    再 push() 行 V1 唯一幀路徑 ⇒ 唔會喺工具度另砌幀路；用家隨時人手接手拉 bar，
    「幀解碼對帳」對劇本輸出同樣生效。

新增功能邊界（構造上答唔到嘅嘢，先講明，唔准當已證）：
  * G 鏡像面板係「預測板會算到嘅 Q8 G／流速 flow／丝長 sf／剪切 shear／色表」，依據係
    逐字抄 src/CyberStarfield.cpp `updateTelemetry()` 嘅整數路徑（同干常數、C 截斷
    除法、EMA 微步、D 檔淡入閘、幀距鉗 8..250ms）。板嘅幀距同工具 tick 唔同步 ⇒ 鏡像
    係同干訊號衛生下嘅**參考值**，收口只准睺板上實測（[CS]／[FRAMESTAT] 取證行）。
    ⚠ §158 起場幾何係**平行剪切場**：消失點偏移／vz／0..200 係數三條路徑已連透視投影
    一齊刪走，呢度唔准留低第二份口徑（留低就係錯判詞）。
  * CS_LAT_SIGN／CS_FLOW_*／CS_LEN_*／CS_TILT_K 全部係裸 #define（冇 #ifndef、
    ~CFGSET 改唔到）⇒ 要 A/B 只能重燒，本工具只反映固件出廠值。
  * 星系雷達嘅**粒子資料只能嚟自真 BLE 廣播**（noteAdvertised 由車況鏈順風車轉交，
    TeslaSerial.cpp:132）⇒ 串口層構造上注入唔到假廣播；本 tab 只控制同觀察
    ~BLE／~BLE=burst／~BLE=win=0|1 呢四條命令鏈。
  * 編譯閘：HUD_CYBERSTAR 開喺 [env:esp32-s3-devkitc-1-cs]、HUD_BLEGALAXY 開喺
    [env:esp32-s3-devkitc-1-blegalaxy]（platformio.ini），**冇一條 env 同時開兩粒**
    ⇒ 同時玩兩 tab 需要兩份燒錄，或者自行加 env（固件改動要你批准先做）。

用法（⚠ 同 V1 一樣必須用 brew python；系統 Tk 8.5 有空白窗 bug）：
    /opt/homebrew/bin/python3 tools/hud_simulator_v2.py        # 圖形介面（V1＋新 tab）
    /opt/homebrew/bin/python3 tools/hud_simulator_v2.py --selfcheck
        # 唔開 Tk、唔開串口：斷言 G 鏡像整數路徑＋劇本值域，再委托 V1 selfcheck。

回退：V2 只加唔改 — 殺咗 V2 直接跑 tools/hud_simulator.py 就係 V1，板完全無感。
"""
import glob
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
# CyberStarfield §159 平行剪切場鏡像（逐字照抄 src/CyberStarfield.cpp
#   `updateTelemetry()` 嘅整數運算：raw76／兜底仲裁 → G 合成 → 向量流速 →
#   合矢量丝長 → 剪切（斜度＋橫漂）→ 色表）
#   ⚠ 錨點一律用 #define 名／段名，唔准寫行號（行號隨後續改動漂移，§157／§158／§162
#     已各食過一輪；呢度 formerly 寫死 `.cpp:154-241` 就係一例）。
#   呢批 CS_* 係固件常數嘅第二份抄手 ⇒ 由 selfcheck 閘 ①`cs_mirror_vs_firmware()`
#     逐格對帳，唔准靠人眼跟。
# ============================================================================
CS_ACCEL_NUM_Q8 = 128      # raw·128/15 ≡ raw/30 G
CS_ACCEL_DEN = 15
CS_ACCEL_LON_SIGN = 1      # §159 raw76 縱向落屏符號（出廠 +1＝食總線原樣，未實車對過）
CS_ACCEL_LAT_SIGN = 1      # §159 raw76 橫向落屏符號（同上）
CS_G_CEIL_Q8 = 768         # ±3.0G 鉗位
CS_FB_MIN_Q8 = 8           # §159 仲裁閘：|raw76 g_q8| ≤ 呢格 ⇒ 食推算兜底（一次取大，唔准相加）
CS_FB_MIN_SPEED_KMH = 20   # §159 餵方閘：車速 < 呢度 ⇒ 橫向兜底餵 0（泊位扭盡舵唔使有反應）
CS_TAU_LON_MS = 90         # 縱向 EMA τ（§157 180→90，跟手）
CS_TAU_LAT_MS = 90         # 橫向 EMA τ
CS_BRAKE_HOLD_MS = 500     # 熱調（紅/琥珀）保持窗
CS_LEVELS = 16             # 淡入淡出級數
CS_FADE_STEP_PER_S = 32    # §173：每秒 32 級 ⇒ 入/退場 0.5 s（旧 8 ⇒ 2 s＝交棒 delay 嘅載體）
CS_FRAME_DT_MIN = 8        # 幀距鉗位下限（固件係 `cs_clampi((int)dt, 8, 250)` 字面量，冇 #define）
CS_FRAME_DT_MAX = 250      # 幀距鉗位上限（同上）

# ---- §158 場幾何（平行剪切場：冇 z、冇焦距、冇消失點）----
CS_SCREEN = 466            # 面板邊長
CS_C = 233                 # 圓心
CS_R_IN = 0              # §158：20→0——平行場冇輻射中心，中央死區存在理由消失
CS_R_OUT = 226             # 圓盤半徑（帶閘上界）
CS_MAX_PARTICLES = 52      # §158：44→52（on-panel 粒數對齊參考圖 33）
CS_DQ_MIN_Q8 = 128         # 最遠 0.5×
CS_DQ_MAX_Q8 = 640         # 最近 2.5× ⇒ 深度決定快／長／粗／亮四條一次過
CS_RAIL = 298              # 重生平面 = R_OUT + LEN_MAX

# ---- 流速：**向量**（§159）——大小只食車速＋|縱向 G| 加成，方向食縱向 G **反號** ----
#   落煞／回收由「稍微慢咗」升級做**成場向上掃**（用家判詞②）；下限食 |vy| ⇒ 反轉照郁。
#   ⚠ §159 起 |G| 加成係**恒正**（舊版負 G 減速嗰條路構造上冇咗）：煞車係「向上掃得更快」
#     而唔係「慢落嚟」⇒ 呢度唔准再寫 `if g>0 … elif g<0 …` 兩向加減（會同固件分岔）。
CS_FLOW_BASE_Q8 = 25600    # 100 px/s 恆動底（§172：40→100；v=0 都郁）
CS_FLOW_K_Q8 = 1760        # px/s ≈ 6.9·(m/s)
CS_FLOW_G_SHIFT = 9        # |flow| += |flow|·|g|/512
CS_FLOW_MIN_Q8 = 5120      # 20 px/s **大小**下限（反轉向上掃之後都要郁）

# ---- 丝長：食**合矢量 |G|**（0 G ⇒ 圓點）；§157 折線形狀原樣搬嚟 ----
#   ⚠ 舊版條「速度加性底」（CS_STREAK_V_SHIFT）就係「放射图案永遠喺度、油門→拉丝
#     無從分辨」嘅真兇，§158 構造上刪走 ⇒ 呢度唔准留低任何速度→丝長嘅路徑。
#   ⚠ §159：食嘅唔再係 |縱向 G| 而係 ag = gmax + (gmin>>CS_G_MAG_SHIFT)（八角形近似）
#     ⇒ 純橫向彎道都有丝（用家判詞③「20–30 km/h 轉彎完全冇反應」嘅第二條根）。
CS_LEN_K1 = 60             # 低段斜率（≤KNEE＝0.25 G，日常城市帶；§159 46→60 加敏 ≈30%）
CS_LEN_KNEE_Q8 = 64        # 轉折點 0.25 G（raw +8 tic）
CS_LEN_K2 = 11             # 高段斜率（收斂，唔准一踩就頂死）
CS_LEN_MAX = 72            # 封頂 ⇒ 光柵步數有界
CS_DOT_LEN = 2             # ln ≤ 呢格 ⇒ 畫圓點唔畫線
CS_LEN_EXT_STEP = 12       # [CS] ext= 取證桶寬（sf px /12 ⇒ 0..6）
CS_G_MAG_SHIFT = 2         # §159 合矢量整數近似 |G| ≈ max + (min>>2)（唔准 sqrt／浮點）

# ---- 逐粒形態（全部由 dq 單調推出）----
CS_LW_BASE = 2             # 線寬 = 2 + dq>>8 ⇒ 2..4 px
CS_LI_BASE = 5             # 頭部亮度級 = 5 + dq>>6 ⇒ 7..15
CS_DOT_CORE_BOOST = 3      # 圓點「亮核＋暈」抬級；§159 判據係 **t ≥ 2**（唔再係 lw≠0）
CS_DOT_T1_Q8 = 192         # §159 帶界 256→192：dq < 呢格 ⇒ t=0（實心盒 3×3）
CS_DOT_T2_Q8 = 384         # §159 帶界 512→384：dq ≥ 呢格 ⇒ t=2（5×5 盒＋四支暗暈臂，外接 7×7）
                           # 中間帶 t=1 ⇒ 5×5 盒（核 3×3 ＋外圈收一級）

# ---- 彎道剪切（整場斜切 ＋ §159 頭位橫向累積）----
CS_TILT_K = 140            # shear_q8 = (g_lat·140)>>8 每郁 1 px（|dy|）嘅 X 位移；§159 90→140
CS_TILT_MAX = 128          # 鉗 ±0.5 px/px（≈27°）；§159 起同時係橫向速度上限
CS_LAT_SIGN = -1           # §159 出廠 −1＝「場行虛擬力方向」（右彎＝橫 G＋ ⇒ 場向左飄＋丝向右斜）

# ---- 色調表（一刀決定成場青定紅雨）----
CS_HOT_MIN_Q8 = 16         # §159：32→16 ⇒ 0.0625 G 就切熱表（食合矢量 ag，判詞③）
CS_HOT_ON_POS_G = 1        # 1=加速都食熱表（照用家參考圖）；0=退回 §148 口徑
CS_PUSH_MIN_MS = 33        # 自主補推最小間隔 ≈30 Hz

# ============================================================================
# §159 推算兜底**餵方**鏡像（照抄 NaviUI.cpp 星場段 `#if HUD_CYBERSTAR` 嗰一隻 block）
# ----------------------------------------------------------------------------
# 點解餵方都要抄：用家判詞②「只有向前加速有 G force 反應」＋判詞③「20–30 km/h 轉彎完全
#   冇反應」兩條嘅**修法都喺呢度**（raw76 橫向嗰欄構造上近零 ⇒ 由舵角＋車速補一份同刻度
#   嘅數）。如果枱架只抄 CyberStarfield 嗰半邊，面板就會永遠食 raw76＝0 ⇒ 判詞③喺枱架
#   構造上測唔到，用家上板先見到「有反應」——呢種「枱架講冇、板講有」嘅落差正正係紅線 8
#   想殺死嘅嘢，所以餵方必抄。
# ⚠ 命名刻咁用 **FB_*** 唔用 CS_*：呢批唔係 CyberStarfield.h 嘅欄（佢哋喺 NaviUI.h／
#   FSD_STEER_CEIL_DEG），混入 CS_ 前綴會令 `cs_mirror_vs_firmware()` 以為要喺星場檔頭
#   搵到佢哋 ⇒ 假 mismatch。對帳由第二條式（FB_MIRROR_PAIRS）獨立負責。
# ============================================================================
FB_LON_TIC_PER_MS = 849     # tic = Δv(km/h)·849/Δt(ms)（= Δv/3.6 /Δt·1000 /9.81 ·30 嘅整數式）
FB_G_TIC = 30.0            # G → raw76 tic（同 CS_ACCEL_NUM_Q8/CS_ACCEL_DEN 嗰條刻度）
FB_RAD_PER_DEG = 0.01745329252
FB_G_ACCEL = 9.81
GM_MIN_DT_MS = 50          # ⇄ NaviUI.h（Δv 樣本下限：低於呢度算唔到導數）
GM_MAX_DT_MS = 500         # ⇄ NaviUI.h（Δt 上限：隔太耐嘅兩格唔准當「急加速」）
GM_SAMPLE_HOLD_MS = 400    # ⇄ NaviUI.h（一次 Δv 嘅新鮮期，過咗 target 歸零）
GM_STEER_RATIO = 10.3      # ⇄ NaviUI.h（方向盤齒比 ⇒ 前輪角）
GM_WHEELBASE_M = 2.875     # ⇄ NaviUI.h（Model 3/Y 軸距）
FSD_STEER_CEIL_DEG = 360.0  # ⇄ NaviUI.cpp（訊號衛生閘；本批**只借用**，唔碰光毯幾何＝紅線 3）


def cs_fallback_state() -> dict:
    """固件嗰五隻 static 變數嘅鏡像容器（面板每次 Start／連接要 reset 一次）。"""
    return {"v_prev": -1, "v_seen_ms": 0, "lon": 0, "lon_ms": 0, "lat": 0}


def cs_fallback_tics(st, speed_kmh, gear, steer_deg, now_ms):
    """§159 推算兜底：回 (fb_lon_tic, fb_lat_tic)，單位同 raw76 兩欄（÷30≈G）。
    st 當固件嘅 static（跨幀持有）⇒ 面板每 tick 帶同一份跑，唔准每次新建。
    ⚠ 呢度只算**輸入**：仲裁（一次取大）＋EMA 全部留喺 CsGPMirror，度兩次 EMA＝τ 翻倍。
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
    #   符號口徑（餵方定義，星場唔再反）：舵角＋＝向右彎＝橫 G＋；出廠 CS_LAT_SIGN=−1
    #   ⇒ 場向左飄＝「行虛擬力方向」。⚠ C 做嘅係 `(int8_t)(g*30.0f)`＝向零截斷 ⇒ int() 同式。
    st["lat"] = 0 if v < CS_FB_MIN_SPEED_KMH else int(g_lat * FB_G_TIC)
    return st["lon"], st["lat"]


# ============================================================================
# 鏡像常數 ⇄ 固件 `#define` 逐格對帳（把上面嗰份「改咗固件就要跟住改」嘅註解紀律
#   收做 `--selfcheck` 一條硬閘）
# ----------------------------------------------------------------------------
# 點解要機械化和解：上面成批 CS_* 係固件常數嘅**第二份抄手**，而面板 sf／flow／剪切
#   全部由佢哋派生 ⇒ 固件郁咗一粒常數、呢度冇跟，枱架就照錯嘅常數吐「預測值」，用家
#   攞住錯嘅預期去對板上 `[CS]` ⇒ 錯嘅判詞比冇判詞更糟（同 V1 `temp_line()` 改口徑
#   嗰條紀律同一樣）。舊寫法只靠人眼逐行睇註解，呢度改做 selfcheck 即時讀返固件檔頭。
# ⚠ 正則只收「值係純整數字面量」嘅 #define：`(226 * 226)`／`((v) >> 8)` 呢類表達式一律
#   唔收 ⇒ 寧可少比一格，唔准比分錯格（收錯值就係假對帳，仲壞過冇對帳）。
# ============================================================================
CS_DEFINE_RE = re.compile(
    r'^\s*#\s*define\s+(CS_[A-Z0-9_]+)\s+\(?\s*([+-]?\d+)[uUlL]?\s*\)?\s*(?://.*)?$',
    re.M)
# 幀距鉗位喺固件係**字面量**（`updateTelemetry()` 入面 `cs_clampi((int)dt, 8, 250)`，
#   冇 #define）⇒ 呢兩粒要食多一條式先至對得到帳。
CS_DT_CLAMP_RE = re.compile(
    r'cs_clampi\(\s*\(\s*int\s*\)\s*dt\s*,\s*(\d+)\s*,\s*(\d+)\s*\)')
# §159 餵方（NaviUI）刻度：同一條紀律、多兩條式（int 帶 u 後綴／float 帶 f 後綴都要收）。
#   ⚠ 呢度**容許** float 係有條件嘅：GM_STEER_RATIO／GM_WHEELBASE_M 喺固件就係浮點，
#     鏡像照抄做 float，比對用 1e-9 絕對差；唔准借此放寬上面 CS_* 嗰條「只收整數」閘。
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


def load_fw_cs_defines(path: Path) -> dict:
    """name -> int：固件 `CyberStarfield.h` 嘅純整數 `#define CS_*`。攞唔到檔就回空表
    （空表由 selfcheck 嗰邊嘅覆蓋下限閘住，唔准默默變「全部通過」）。"""
    try:
        txt = path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return {}
    return {m.group(1): int(m.group(2)) for m in CS_DEFINE_RE.finditer(txt)}


def cs_mirror_vs_firmware():
    """回 (對帳格數, 唔啱清單 [(欄名, 鏡像值, 固件值)], 殭屍欄清單)。
    ⚠ 格數必須一齊回傳畀 selfcheck 釘下限：正則失效／檔頭改結構 ⇒ 共同欄為零 ⇒
      「冇 mismatch」構造上會假 OK（同 §158「讀取證面前先設護欄」一口徑）。"""
    fw = load_fw_cs_defines(REPO_ROOT / "src" / "CyberStarfield.h")
    mirror = {k: v for k, v in globals().items()
              if k.startswith("CS_") and isinstance(v, int) and not isinstance(v, bool)}
    shared = sorted(set(mirror) & set(fw))
    bad = [(k, mirror[k], fw[k]) for k in shared if mirror[k] != fw[k]]
    n = len(shared)
    try:
        cpp = (REPO_ROOT / "src" / "CyberStarfield.cpp").read_text(
            encoding="utf-8", errors="replace")
    except OSError:
        cpp = ""
    m = CS_DT_CLAMP_RE.search(cpp)
    if m:
        n += 2
        if int(m.group(1)) != CS_FRAME_DT_MIN:
            bad.append(("CS_FRAME_DT_MIN", CS_FRAME_DT_MIN, int(m.group(1))))
        if int(m.group(2)) != CS_FRAME_DT_MAX:
            bad.append(("CS_FRAME_DT_MAX", CS_FRAME_DT_MAX, int(m.group(2))))
    # 鏡像有、固件 #define 冇嘅欄名（固件改名／刪咗粒常數，而呢度照抄舊值）：
    #   呢啲欄對唔住數（唔喺 shared 入面），所以要另外回傳，唔准靠「唔比較」當無事發生。
    orphan = sorted(set(mirror) - set(fw) - {"CS_FRAME_DT_MIN", "CS_FRAME_DT_MAX"})
    # —— §159 餵方對帳（第二條式）：兜底估算器嘅刻度住喺 **NaviUI.h／NaviUI.cpp**，
    #   唔係星場檔頭 ⇒ 食多一條 float 都收嘅式，逐粒實名釘住。餵方郁咗而呢度冇跟，
    #   枱架就會吐一個板上永遠唔會出現嘅 fb_lat ⇒ 判詞③嘅驗證直接失效。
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


def cdiv(a, b):
    """C 語言整數除法（向零截斷）。Python // 係 floor ⇒ 負數會錯（例如
    -896//15=-60 而 gcc 俾 -59），呢度構造上唔准同固件行分岔。"""
    q = abs(int(a)) // abs(int(b))
    return q if (int(a) < 0) == (int(b) < 0) else -q


def clampi(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


class CsGPMirror:
    """CyberStarfield §159 嘅 G／流速／丝長／剪切／色表鏡像。內部全程整數（同固件一樣），
    float 只准喺「顯示換算」出現。update() 語義＝固件 updateTelemetry 嘅物理段。
    ⚠ 呢度冇「消失點／vz／streak_f(0..200 係數)」——嗰三條屬於已刪嘅徑向模型：
      平行剪切場得返 vy（帶號流速）＋ L（合矢量 |G|）＋ shear（橫 G：斜度＋頭位橫漂）三條。"""

    def __init__(self):
        self.reset()

    def reset(self):
        self.level = 0                 # init()（完全退場後由零起手）
        self.g_lon_q8 = 0
        self.g_lat_q8 = 0
        self.eff_lon_q8 = 0            # 仲裁後嘅縱向目標（[CS] el= 來源）
        self.eff_lat_q8 = 0            # 仲裁後嘅橫向目標（[CS] er= 來源）
        self.raw_lon_q8 = 0            # raw76 落屏後、仲裁**之前**（[CS] rl= 來源）
        self.raw_lat_q8 = 0            # 同上（[CS] rr=）⇒ 面板比 eff 就知邊個上位
        self.flow_q8 = CS_FLOW_BASE_Q8  # |vy| 大小（selfcheck 舊欄名照用）
        self.flow_sgn = 1              # §159 Y 方向：+1=向下掃（加速／零 G）、−1=向上
        self.vy_q8 = CS_FLOW_BASE_Q8   # 帶號流速（固件 s_vy_q8 同義）
        self.len_px = 0                # s_streak_f：深度 1.0 時嘅丝長 px（0..CS_LEN_MAX）
        self.shear_q8 = 0              # s_shear：每郁 1 px 嘅 X 位移（Q8，斜度＋橫漂同源）
        self.hot = 0                   # s_hot：0=青表 1=熱表（紅雨）
        self.v_q8 = 0                  # 車速 m/s Q8（只入流速大小，構造上唔准入丝長）
        self.ag_q8 = 0                 # 合矢量 |G| 近似（丝長＋色表共同來源）
        self.fb_lon_q8 = 0             # 推算兜底（set_g_fallback 嘅鏡像欄）
        self.fb_lat_q8 = 0
        self.brake_hold_left_ms = 0
        self._acc_on = 0               # static acc（入/出各一隻，固件同款）
        self._acc_off = 0
        self.now_ms = 0                # 內部假時計（劇本引擎餵實際 dt）

    def set_g_fallback(self, fb_lon_tic, fb_lat_tic):
        """§159 推算兜底餵口（固件 `CyberStarfield::set_g_fallback` 逐字抄手）。單位同 raw76
        兩欄（tic，÷30≈G）；符號語義喺餵方已定義（正＝加速／向右彎）⇒ ⚠ 呢度唔食
        CS_ACCEL_*_SIGN（嗰兩粒只校 raw76 總線落屏符號，A/B 收口時郁佢哋、唔准郁餵方）。"""
        self.fb_lon_q8 = clampi(cdiv(int(fb_lon_tic) * CS_ACCEL_NUM_Q8, CS_ACCEL_DEN),
                               -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
        self.fb_lat_q8 = clampi(cdiv(int(fb_lat_tic) * CS_ACCEL_NUM_Q8, CS_ACCEL_DEN),
                               -CS_G_CEIL_Q8, CS_G_CEIL_Q8)

    def update(self, speed_kmh, gear, accel_lon, accel_lat, dt_ms,
               fb_lon=None, fb_lat=None):
        """gear 傳 'D'/'P'/'R'/'N' 名稱；accel_* 傳 raw8（÷30≈G 嗰套刻度）。
        fb_* 傳推算兜底 tic；None ⇒ 沿用上一幀（固件 s_fb_* 係 static，同款口徑）。
        回傳自身狀態供顯示；唔回傳副本 ⇒ 面板讀就讀呢個物件（一份真相）。"""
        dt = clampi(int(dt_ms), CS_FRAME_DT_MIN, CS_FRAME_DT_MAX)
        self.now_ms += dt
        # —— 淡入/淡出（非 D ⇒ 只郁 level，唔算物理）——
        want_on = (gear == "D")        # 固件比較嘅係 'D'（car.gear 落嚟口徑同 V1 面板）
        if want_on:
            if self.level < CS_LEVELS:
                self._acc_on += dt
                while self._acc_on >= 1000 // CS_FADE_STEP_PER_S and self.level < CS_LEVELS:
                    self._acc_on -= 1000 // CS_FADE_STEP_PER_S
                    self.level += 1
        elif self.level > 0:
            self._acc_off += dt
            while self._acc_off >= 1000 // CS_FADE_STEP_PER_S and self.level > 0:
                self._acc_off -= 1000 // CS_FADE_STEP_PER_S
                self.level -= 1
            if self.level == 0:        # 完全退場：釋放跟隨器＋場形態
                self.g_lon_q8 = 0
                self.g_lat_q8 = 0
                self.brake_hold_left_ms = 0
                self.hot = 0
                self.shear_q8 = 0
                self.ag_q8 = 0
        if self.level == 0:            # 退場中唔算物理（省電），鏡像照跟
            self.flow_q8 = CS_FLOW_BASE_Q8
            self.flow_sgn = 1
            self.vy_q8 = CS_FLOW_BASE_Q8
            self.len_px = 0
            return self
        # —— §159 G 來源：raw76 真值優先 ＋ 推算兜底，**一次取大**仲裁 ——
        #   ⚠ 唔准相加（雙重計數）／唔准平均（拖慢跟手）⇒ 一條式收晒。
        raw_lon = clampi(cdiv(int(accel_lon) * CS_ACCEL_LON_SIGN * CS_ACCEL_NUM_Q8,
                              CS_ACCEL_DEN), -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
        raw_lat = clampi(cdiv(int(accel_lat) * CS_ACCEL_LAT_SIGN * CS_ACCEL_NUM_Q8,
                              CS_ACCEL_DEN), -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
        #   存低嗰兩份「邊個食住」先至答得出（[CS] rl=/rr= 同 el=/er= 就係為呢個而設）：
        #   仲裁結果唔係 raw ⇒ 就係兜底上位，面板／selfcheck 一律直接比 q8，唔准再判一次。
        self.raw_lon_q8 = raw_lon
        self.raw_lat_q8 = raw_lat
        if fb_lon is not None:
            self.fb_lon_q8 = clampi(cdiv(int(fb_lon) * CS_ACCEL_NUM_Q8, CS_ACCEL_DEN),
                                    -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
        if fb_lat is not None:
            self.fb_lat_q8 = clampi(cdiv(int(fb_lat) * CS_ACCEL_NUM_Q8, CS_ACCEL_DEN),
                                    -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
        al_r, al_f = abs(raw_lon), abs(self.fb_lon_q8)
        aa_r, aa_f = abs(raw_lat), abs(self.fb_lat_q8)
        #   判據：|raw76| 夠格（≥ CS_FB_MIN_Q8）⇒ 食真值；否側只要兜底唔細過真值就上位。
        self.eff_lon_q8 = raw_lon if (al_r >= CS_FB_MIN_Q8 or al_f <= al_r) else self.fb_lon_q8
        self.eff_lat_q8 = raw_lat if (aa_r >= CS_FB_MIN_Q8 or aa_f <= aa_r) else self.fb_lat_q8
        lon_t, lat_t = self.eff_lon_q8, self.eff_lat_q8
        # —— 熱調保持窗：食仲裁**之後**嘅目標（旧版食 accel_lon 原樣 ⇒ 兜底落煞唔會開窗）——
        if lon_t < 0:
            self.brake_hold_left_ms = CS_BRAKE_HOLD_MS
        else:
            self.brake_hold_left_ms = max(0, self.brake_hold_left_ms - dt)
        # —— 一階整數 EMA＋微步補償（step 截 0 未達標 ⇒ 行 1 Q8）——
        a_lon = (256 * dt) // (dt + CS_TAU_LON_MS)
        step = ((lon_t - self.g_lon_q8) * a_lon) >> 8
        if step == 0 and lon_t != self.g_lon_q8:
            step = 1 if lon_t > self.g_lon_q8 else -1
        self.g_lon_q8 += step
        a_lat = (256 * dt) // (dt + CS_TAU_LAT_MS)
        step = ((lat_t - self.g_lat_q8) * a_lat) >> 8
        if step == 0 and lat_t != self.g_lat_q8:
            step = 1 if lat_t > self.g_lat_q8 else -1
        self.g_lat_q8 += step
        # —— 流速：**向量**（§159）大小食車速＋|縱 G| **恒正**加成；方向食縱 G 反號 ——
        #   ⚠ 旧版「−G 拖慢」嗰條路構造上冇咗：煞車＝成場**向上掃得更快**（用家判詞②），
        #     唔係「慢落嚟」。呢度唔准再寫 if g>0/elif g<0 兩向加減（會同固件分岔）。
        self.v_q8 = cdiv(int(speed_kmh) * 640, 9)     # km/h→m/s Q8（×256/3.6）
        flow = CS_FLOW_BASE_Q8 + ((self.v_q8 * CS_FLOW_K_Q8) >> 8)
        ag_lon = abs(self.g_lon_q8)
        flow += (flow * ag_lon) >> CS_FLOW_G_SHIFT
        self.flow_q8 = max(CS_FLOW_MIN_Q8, flow)      # 下限食 **|vy|** ⇒ 反轉照郁、唔凍屏
        self.flow_sgn = -1 if self.g_lon_q8 < 0 else 1
        self.vy_q8 = self.flow_sgn * self.flow_q8
        # —— 丝長：食**合矢量 |G|**（0 G ⇒ 圓點），低段 K1／高段 K2@KNEE 折線 ——
        #   §159：旧版只食縱向 ⇒「20–30 km/h 轉彎冇反應」嘅第二條根（橫向入唔到丝長，
        #   而 0 G 圆點被斜切構造上睇唔到）。|G| ≈ max + (min>>2)（唔准 sqrt／浮點）。
        al_lat = abs(self.g_lat_q8)
        gmax, gmin = (ag_lon, al_lat) if ag_lon > al_lat else (al_lat, ag_lon)
        self.ag_q8 = gmax + (gmin >> CS_G_MAG_SHIFT)
        lo_seg = min(self.ag_q8, CS_LEN_KNEE_Q8)
        hi_seg = max(0, self.ag_q8 - CS_LEN_KNEE_Q8)
        self.len_px = clampi((lo_seg * CS_LEN_K1 + hi_seg * CS_LEN_K2) >> 8, 0, CS_LEN_MAX)
        # —— 彎道剪切：丝條斜度＋頭位橫漂（同源同一條式，唔准再開第二條 vx）——
        self.shear_q8 = clampi(CS_LAT_SIGN * ((self.g_lat_q8 * CS_TILT_K) >> 8),
                               -CS_TILT_MAX, CS_TILT_MAX)
        # —— 色表：一刀決定成場青定紅雨（門檻食 ag，同丝長同一條來源）——
        brake_hold = self.brake_hold_left_ms > 0
        self.hot = 1 if ((self.ag_q8 >= CS_HOT_MIN_Q8 and
                          (CS_HOT_ON_POS_G or self.g_lon_q8 < 0)) or brake_hold) else 0
        return self

    # —— 顯示換算（只准喺呢度見 float）——
    @property
    def g_lon(self):
        return self.g_lon_q8 / 256.0

    @property
    def g_lat(self):
        return self.g_lat_q8 / 256.0

    @property
    def flow(self):
        return self.flow_q8 / 256.0                  # |vy| px/s（深度 1.0）

    @property
    def vy(self):
        return self.vy_q8 / 256.0                    # 帶號：+ 向下掃／− 向上掃

    @property
    def speed(self):
        return self.v_q8 / 256.0                     # m/s

    def stroke_px(self, dq_q8=256):
        """逐粒丝長 = min(L·dq, CS_LEN_MAX)；深度 1.0（dq=256）時即 len_px。"""
        return min((self.len_px * int(dq_q8)) >> 8, CS_LEN_MAX)

    def dot_tier(self, dq_q8=256):
        """§159 圆點尺寸帶（固件 `cs_dot_tier()` 逐字抄手）：0=實心盒 3×3／1=盒 5×5
        （核 3×3 ＋外圈收一級）／2=盒 5×5＋四支暗暈臂（外接 7×7）。呢條就係「慢嘅細、
        快嘅大」嘅載體：速度本身已經食 dq（`px_per_frame`），所以大細同快慢構造上永遠
        同向，唔准再開第二條旋鈕。
        ⚠ §159 用家判詞①「粒子太細要加大」⇒ 三帶 footprint 2/4/6 行升做 **3/5/7**，
          帶界同時由 256/512 落做 **192/384**（旧帶界下近帶 span 只得 25.1%，
          「大粒」喺屏上偏稀 ⇒ 先至會讀成「全部一樣細」；閘 7d 釘住三帶 span 比例）。
          ⚠ 呢度全部係**池（dq span）**口徑：屏上比例仲要食停留時間（`dy ∝ dq`）⇒
          frac 呢三粒百分比唔准直接引用做「板上會見到幾多粒」，屏上實數見
          `tools/cs_field_port.py` gate ①b／技術簡報 §8.7。
        ⚠ 抬級判據 §159 改做 **t ≥ 2**（旧版 `lw != 0` 已廢）：t=0／t=1 都係無核心嘅
          實心盒，構造上唔食 CS_DOT_CORE_BOOST，否則「遠／中嘅一粒」變全場最亮＝深度判詞反轉。
        ⚠ 呢個帶即固件 `lw` 欄喺圆點形態下嘅**第二義**（憑證 `plw` 存同一份 ⇒ 擦除必然對稱）；
          拉丝形態下 lw 仍係線寬 px，兩條路由 `ln ≤ CS_DOT_LEN` 分流，構造上撞唔到。"""
        return 2 if int(dq_q8) >= CS_DOT_T2_Q8 else (1 if int(dq_q8) >= CS_DOT_T1_Q8 else 0)

    def px_per_frame(self, dt_ms, dq_q8=256):
        """深度 1.0 每幀推進嘅**帶號** px（固件 dy_q8 = (base_q8·dq>>8)·flow_sgn）。
        ⚠ §159 起呢個數可以係負（向上掃）⇒ 呼叫端唔准再假設「永遠向下」，展示要睺符號。"""
        return ((((self.flow_q8 * int(dt_ms)) // 1000) * int(dq_q8)) >> 8) * self.flow_sgn


# ============================================================================
# 時序劇本（食「變化率」先至逼得到流速/丝長/剪切跟手；靜態滑桿永遠觸發唔到）
#   每段劇本 = (名稱, 時長秒, fn(p)→{欄位: 顯示單位值})；p∈[0,1] 線性进度。
#   ⚠ 值一律用「面板顯示單位」（accel 兩粒 slider 顯示單位＝raw8，FIELD_GAIN 冇入名）
#     ⇒ 引擎寫返入 tk 變數，collect()/pack_frame() 照 V1 唯一路徑落線。
# ============================================================================
def _ticks(g):
    """G → raw8 刻度（÷30≈G 反推）；鉗入 int8 欄位物理範圍。"""
    return clampi(int(round(g * 30.0)), -128, 127)


def _sc_accel(p):
    """①加速紅雨：D 檔 0→80 km/h；前 1/4 段 +0.85G（raw≈+25，實車加速經驗值），
    之後线性收油到 0 ⇒ 睺 EMA τ90ms（§157）落回零嘅「液壓感」。
    §158 兩條分工同時可讀：車速只推**流速**（flow 40→306 px/s）、|G| 只推**丝長**
    （L 0→23 px），收油 ⇒ 丝退回圓點而場照郁（舊版兩條糾纏，睇唔到「收油」）。"""
    return {"gear": "D",
            "uiSpeed": int(80 * min(1.0, p / 0.75)),
            "accelLongitudinal": _ticks(0.85 * (1.0 - clampi(p / 0.5, 0, 1)) if p < 0.5 else 0.0),
            "accelLateral": 0}


def _sc_brake(p):
    """②煞車/動能回收：D 檔 80→0；前半 -0.63G（raw≈-19，回收經驗值），後半 -1.0G 收停
    ⇒ 睺 brake_hold 500ms 窗同**流速下限**（CS_FLOW_MIN_Q8=20 px/s，停紅燈都係活嘅場）。
    ⚠ §158 起丝長食 |G| ⇒ 煞車都係長丝，但流速被拖慢＝「又長又慢」嘅紅雨，
      同加速嘅「又長又快」分得開；旧 vz 0.4 wu/s 嗰套口徑已連透視路徑一刪刪走。"""
    g = -0.63 if p < 0.6 else -1.0
    return {"gear": "D",
            "uiSpeed": int(80 * (1.0 - min(1.0, p / 0.9))),
            "accelLongitudinal": _ticks(g),
            "accelLateral": 0}


def _sc_corner(p):
    """③彎道剪切斜雨：D 檔恆速 50 km/h；橫向 G 做完整一個 sin 掃（±0.57G ⇒ raw±17，
    實車過彎經驗值）＋舵角 ±90° 同步 ⇒ 枱架只能證「橫 G ⇒ 成場斜切往邊邊倒」，
    符號懸案照 §S3 口徑等重燒 A/B（CS_LAT_SIGN 改唔到串口）。
    ⚠ §158：消失點偏移已刪，橫向 G 只經 `s_shear`（每 px 行嘅 X 位移）落屏 ⇒
      丝越長越斜、成場平行，構造上再冇「一張圖案跟住中心平移」呢條賬。"""
    s = math.sin(2.0 * math.pi * p)
    return {"gear": "D",
            "uiSpeed": 50,
            "accelLongitudinal": 0,
            "accelLateral": _ticks(0.57 * s),
            "steeringAngle": int(90 * s)}


def _sc_gclamp(p):
    """④G 標尺對帳：raw 由 -127→+127 匀掃 ⇒ 板嘅 rl/rr 同本鏡像應該逐幀對得上，
    同時驗證 ±3.0G 鉗位（raw·128/15：±127 ⇒ ±1083 鉗到 ±768）同丝長封頂 CS_LEN_MAX。"""
    raw = clampi(int(-127 + 254 * p), -127, 127)
    return {"gear": "D",
            "uiSpeed": 30,
            "accelLongitudinal": raw,
            "accelLateral": int(raw * 0.5)}


def _sc_hold(p):
    """⑤D 檔靜止漂浮：v=0、G=0 ⇒ flow 食 CS_FLOW_BASE_Q8（§172 起 100 px/s）、L=0 ⇒ 全場**圓點**
    （參考圖 111 km/h@0 G 就係圓點；旧 §157 嘅速度加性底會喺呢度憑空拉丝，已刪）。"""
    return {"gear": "D", "uiSpeed": 0, "accelLongitudinal": 0, "accelLateral": 0}


SCENARIOS = [
    ("星場|加速紅雨", 6.0, _sc_accel),
    ("星場|煞車回收", 5.0, _sc_brake),
    ("星場|彎道剪切斜雨", 8.0, _sc_corner),
    ("星場|G 標尺對帳", 8.0, _sc_gclamp),
    ("星場|D 檔圓點漂浮", 4.0, _sc_hold),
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


# ---- ①行車工況包（長時連環，星場/HUD 全部元素一齊食）----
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
SCENARIO_PRESET_NAMES = {"tpms_fl_low", "charge", "charge_door", "drive", "reverse",
                         "night_brake", "zero", "ap_handson", "ap_exit", "aeb",
                         "night_lights", "traffic_red", "traffic_green"}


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
        ttk.Spinbox(top, from_=1, to=20, textvariable=self.rate_var, width=4).pack(side="left")
        self.ts_var = tk.BooleanVar(value=True)
        ttk.Checkbutton(top, text="自動時間戳", variable=self.ts_var).pack(side="left", padx=8)
        self.stat_lbl = ttk.Label(top, text="未連接", foreground=self.C_SUB)
        self.stat_lbl.pack(side="left", padx=10)

        # ===================== 快捷預設條（全用 v1.App.preset 名，冇新邏輯）=====
        q = ttk.Frame(root); q.pack(fill="x", padx=10, pady=2)
        for txt, name in [("P檔充電", "charge"), ("充電+開門", "charge_door"),
                          ("D檔行車", "drive"), ("R檔倒車", "reverse"),
                          ("夜燈煞車", "night_brake"), ("全部熄", "zero"),
                          ("AP扶手", "ap_handson"), ("AP將退出", "ap_exit"),
                          ("AEB", "aeb"), ("胎壓FL低", "tpms_fl_low"),
                          ("夜行全燈", "night_lights"), ("紅燈", "traffic_red"),
                          ("綠燈", "traffic_green")]:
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
        starf = ttk.Frame(self.nb); self.nb.add(starf, text="星場劇本")
        bgtab = ttk.Frame(self.nb); self.nb.add(bgtab, text="星系雷達")
        bftab = ttk.Frame(self.nb); self.nb.add(bftab, text="構建／燒錄")
        self._build_starfield_tab(starf)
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
        steer_f = self.slider(gf, "舵角 °", "steeringAngle", -360, 360, offset=8192)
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

        gf = self._group(right, "G-Force（raw8，÷30≈G）—星場鏡像嘅輸入")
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
        ttk.Label(sim, text="模擬充電功率 kW（0=停；>0 且 cs∈[2,3] ⇒ counter 自增）:").pack(side="left")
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

    # ---------------- tab ①：星場劇本＋G 鏡像 ----------------
    def _build_starfield_tab(self, f):
        ttk.Label(f, foreground="#555", justify="left", text=(
            "劇本引擎每 tick 只寫「劇本列明嘅欄」入现有控件（行車動態／充電／AP 等 tab），\n"
            "其餘控件持原值；再經 V1 唯一幀路徑落線 ⇒ 幀解碼對帳照食；掣「停」之後人手接手。\n"
            "⚠ 板上星場要 -cs 映像（HUD_CYBERSTAR=1）先見到；右邊鏡像係固件整數路徑嘅預測，\n"
            "   收口只准睺板實測（[CS]/[FRAMESTAT]），唔准拿預測當「板已咁畫」。"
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

        # 鏡像表：每格講「固件度而家應該係咩」，全部读 CsGPMirror 一份狀態
        gf = ttk.LabelFrame(f, text="G 值鏡像（CyberStarfield::updateTelemetry ＋ NaviUI 兜底餵方，同條整數路徑）")
        gf.pack(fill="x", pady=4)
        self.cs_mirror = CsGPMirror()
        self.cs_fb = cs_fallback_state()   # 固件嗰五隻 static ⇒ 面板只留一份
        self.cs_lbls = {}
        cells = [("g_lon", "縱向 G（EMA 後）"), ("g_lat", "橫向 G（EMA 後）"),
                 ("eff", "仲裁後目標 el/er"), ("fb", "推算兜底餵入 fb_lon/fb_lat"),
                 ("flow", "流速 |vy| px/s（車速＋|G|）"), ("vy", "帶號 vy（↓掃／↑掃）"),
                 ("len", "丝長 sf px（食合矢量 |G|）"),
                 ("shear", "剪切 shear（斜度＋橫漂同源）"),
                 ("hot", "色表（青／紅雨）"),
                 ("level", "淡入級 level/16"), ("hold", "熱調保持窗 ms")]
        for i, (key, txt) in enumerate(cells):
            r = ttk.Frame(gf); r.pack(fill="x", padx=4)
            ttk.Label(r, text=txt, width=22, anchor="w").pack(side="left")
            lbl = ttk.Label(r, text="—", font=("Menlo", 11))
            lbl.pack(side="left")
            self.cs_lbls[key] = lbl
        # §159 手動撳掣都要有數：舊寫法鏡像只喺劇本 tick 先郁 ⇒ 用家拉「舵角＋車速」兩粒
        #   slider（判詞③ 20–30 km/h 彎道嘅正檔）枱架永遠吐 0，得返跑劇本先見到反應。
        #   呢條 100 ms 心跳只喺**冇跑劇本**時頂上（有劇本 ⇒ _sc_apply 食緊同一份狀態，
        #   兩邊一齊喂就會把同一幀推兩遍＝τ 變一半，屬第二種口徑事故）。
        self.root.after(100, self._cs_manual_tick)
        ttk.Label(f, foreground="#888", justify="left", text=(
            "邊界登記：CS_LAT_SIGN／CS_FLOW_*／CS_LEN_*／CS_TILT_K／CS_FB_MIN_Q8 係裸 #define（改唔到串口，只可重燒）；\n"
            "鏡像 EMA 食嘅 dt 係工具 tick，板食渲染幀距（兩者鉗位同 8..250ms）⇒ 數唔同屬預期，\n"
            "只證「訊號衛生同干」。\n"
            "§159 口徑分工：車速＋|縱G|→|vy|（掃幾快）、縱G 符號→vy 方向（落煞**向上**掃）、\n"
            "合矢量 |G|→丝長（踩幾深，0 G＝圓點）、橫G→剪切（丝斜＋成場橫漂，兩件事同一粒數）。\n"
            "G 來源：raw76 真值優先；|raw76| < CS_FB_MIN_Q8 先食推算兜底（一次取大，唔准相加）。"
        )).pack(anchor="w", pady=2)

    def _cs_vals(self):
        """面板→鏡像嘅**唯一**讀值口徑（劇本 tick 同手動 tick 都食呢份，唔准各寫一份）。"""
        g = lambda k, d=0: int(self.vars[k][0].get()) if k in self.vars else d
        return g("uiSpeed"), g("accelLongitudinal"), g("accelLateral"), g("steeringAngle")

    def _cs_step(self, dt_ms):
        speed, alon, alat, steer = self._cs_vals()
        # 先算兜底（同固件順序：set_g_fallback → updateTelemetry ⇒ 仲裁食啱啱嗰份）
        fb_lon, fb_lat = cs_fallback_tics(self.cs_fb, speed, self.gear_var.get(),
                                          steer, self.cs_mirror.now_ms + dt_ms)
        self.cs_mirror.update(speed, self.gear_var.get(), alon, alat, dt_ms,
                              fb_lon=fb_lon, fb_lat=fb_lat)
        self._cs_render()

    def _cs_manual_tick(self):
        """冇跑劇本時先頂上；跑緊就交返畀 _sc_apply（一份狀態、一條路徑）。"""
        if not getattr(self, "_sc", None):
            self._cs_step(100)
        self.root.after(100, self._cs_manual_tick)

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
        self.root.after(50, self._sc_tick)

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
        # 鏡像餵同一啲意圖值（唔准第二份來源：呢度讀嘅就係啱啱寫落去嘅變數）。
        #   §159：兜底估算器都要食同一份 slider 值 ⇒ 全部收做 _cs_step 一條路。
        self._cs_step(dt_ms)

    def _cs_render(self):
        m = self.cs_mirror
        self.cs_lbls["g_lon"].configure(text=f"{m.g_lon:+.3f} G (q8={m.g_lon_q8})")
        self.cs_lbls["g_lat"].configure(text=f"{m.g_lat:+.3f} G (q8={m.g_lat_q8})")
        # el/er 對照板上 [CS] el=/er=：呢兩欄先係「呢一幀究竟 raw76 食住定兜底上位」嘅證據
        #   判「邊個上位」用鏡像自己嘅 q8 直接比（唔准喺面板重做一條仲裁＝第二份口徑）：
        #   eff == raw ⇒ raw76 食住；eff ≠ raw ⇒ 兜底頂上去（改 CS_FB_MIN_Q8 就睇呢兩欄）。
        lon_src = "raw76" if m.eff_lon_q8 == m.raw_lon_q8 else "兜底"
        lat_src = "raw76" if m.eff_lat_q8 == m.raw_lat_q8 else "兜底"
        self.cs_lbls["eff"].configure(
            text=f"el={cdiv(m.eff_lon_q8 * CS_ACCEL_DEN, CS_ACCEL_NUM_Q8)} "
                 f"er={cdiv(m.eff_lat_q8 * CS_ACCEL_DEN, CS_ACCEL_NUM_Q8)} tic"
                 f"｜rl={cdiv(m.raw_lon_q8 * CS_ACCEL_DEN, CS_ACCEL_NUM_Q8)} "
                 f"rr={cdiv(m.raw_lat_q8 * CS_ACCEL_DEN, CS_ACCEL_NUM_Q8)}"
                 f"｜縱 {lon_src}／橫 {lat_src}")
        self.cs_lbls["fb"].configure(text=f"fb_lon={self.cs_fb['lon']} fb_lat={self.cs_fb['lat']} tic")
        self.cs_lbls["flow"].configure(
            text=f"{m.flow:6.1f} px/s｜遠 {m.flow * CS_DQ_MIN_Q8 / 256.0:5.1f}／"
                 f"近 {m.flow * CS_DQ_MAX_Q8 / 256.0:5.1f} px/s")
        # §159 vy 帶號（行號 space：+＝向下掃、−＝落煞向上掃）⇒ 判詞②「G 反方向」有數睇
        self.cs_lbls["vy"].configure(
            text=f"{m.vy:+7.1f} px/s ⇒ {'向下掃' if m.flow_sgn > 0 else '向上掃（落煞/回收）'}"
                 f"｜q8={m.vy_q8}")
        # §158：sf 本身就係「深度 1.0 時嘅丝長 px」，唔使再換算外圈（旧 off−off·256/(256+sf)
        #   條式屬徑向模型，跟著 s_vp_* 一齊刪咗）。逐粒長短只由深度 dq 決定。
        near = m.stroke_px(CS_DQ_MAX_Q8)
        far = m.stroke_px(CS_DQ_MIN_Q8)
        self.cs_lbls["len"].configure(
            text=f"sf={m.len_px} ext={m.len_px // CS_LEN_EXT_STEP} px｜|G|合={m.ag_q8}q8"
                 f"｜近 {near}／深 1.0 {m.len_px}／遠 {far}"
                 + ("｜圓點場（sf ≤ CS_DOT_LEN）" if m.len_px <= CS_DOT_LEN else ""))
        # 剪切直譯：一粒 shear 食兩件事——丝條斜度 ＋ 成場 X 漂移（§159，同源唔准開第二條 vx）
        tilt = m.shear_q8 / 256.0
        self.cs_lbls["shear"].configure(
            text=f"{tilt:+.3f} px/px（最長丝 {near} px 橫移 {near * tilt:+.1f} px）"
                 f"｜{tilt * m.flow:+.0f} px/s 橫漂")
        self.cs_lbls["hot"].configure(text=("熱表（紅雨）" if m.hot else "青表"))
        self.cs_lbls["level"].configure(text=f"{m.level}/{CS_LEVELS}")
        self.cs_lbls["hold"].configure(text=f"{m.brake_hold_left_ms}")

    # ---------------- tab ②：星系雷達 ~BLE ----------------
    def _build_blegalaxy_tab(self, f):
        ttk.Label(f, foreground="#555", justify="left", text=(
            "BleGalaxyRadar（P 檔先活躍；粒子＝真 BLE 廣播，RSSI→半徑鉗 [-95,-35]）。\n"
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
        ttk.Button(row2, text="P 檔預設（檔位=P、車速=0）", width=26,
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
            "win_en=觀察窗开关；p=P 檔活躍位。自動脈衝：P 檔每 5 s 一次（BG_BURST_PERIOD_MS）。\n"
            "§157 成本賬：plots=本幀落筆嘗試（含 self-erase）／rows=最近補推帶行數（466 行≈28 ms 嗰條大頭）"
            "/push=累計補推筆數；§158 歸因：pend=待擦痕跡節點數／pb=脈衝環未結清位／prows=累計推送行。"
        )).pack(anchor="w", pady=2)

    def bg_p_preset(self):
        """星系雷達只食 gear=P（NaviUI.cpp:5001／main.cpp:1450 口徑）⇒ 快捷設檔＋车速歸零，
        其餘欄位唔郁（照 V1 唯一路徑 push）。"""
        self.gear_var.set("P")
        if "uiSpeed" in self.vars:
            self.vars["uiSpeed"][0].set(0)
        self.push()
        self.stat_lbl.configure(text="已設 P 檔＋車速 0（星系雷達活躍態）")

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
        # 揀中環境嘅旗標摘要直接講喺 status 行（邊條 env 開咗 HUD_CYBERSTAR 一眼看到）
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
        if others:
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
        self.root.after(250, self._bf_poll)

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
                        self.bg_state_lbl.configure(
                            text="板上狀態 " + text[:120]
                                 + (f"｜⚠ 截頭未睺 {self._bg_skipped} 行" if self._bg_skipped else ""))
                    self.bg_log.insert("end", text + "\n")
                shown = int(float(self.bg_log.index("end-1c").split(".")[0]))
                if shown > 300:
                    self.bg_log.delete("1.0", f"{shown - 300}.0")
                self.bg_log.see("end")
                self.bg_log.configure(state="disabled")
        self.root.after(250, self._bg_poll)


# ============================================================================
# V2 selfcheck：唔開 Tk、唔開串口——斷言鏡像整數路徑＋劇本值域，再委托 V1 selfcheck
#   ⚠ 只證「鏡像數學同固件抄手冇錯」，唔證「板嘅行為啱」（同 §26 selfcheck 同一條界線）。
# ============================================================================
def _feed(m, raw_lon, raw_lat, dt_ms, n, speed=0):
    """餵 n 幀。⚠ 前三個位置參數係 **raw G**，車速要用 keyword `speed=`（§158 起車速係
      一條獨立賬：佢只推 flow，唔准入丝長 ⇒ 有別於 §157 之前「餵 raw 就夠」嘅寫法）。"""
    for _ in range(n):
        m.update(speed, "D", raw_lon, raw_lat, dt_ms)
    return m


def _v2_selfcheck() -> int:
    bad = 0

    def check(name, ok, detail=""):
        nonlocal bad
        print(f"[v2] {name}: {'OK' if ok else 'MISMATCH'} {detail}")
        if not ok:
            bad += 1

    # 0) 鏡像常數 ⇄ 固件**逐格對帳**（要喺最前面：下面全部數值斷言——剪切 ±CS_TILT_MAX、
    #    flow 100→406 px/s（§172 抬底）、sf 7/15/27/45 px——都以呢批常數為前提 ⇒ 固件郁咗一粒而呢度冇跟，
    #    期望值就集體過時，面板吐嘅「預測 sf」就係錯嘢（錯嘅判詞比冇判詞更糟）。
    #    ⚠ 覆蓋下限 40（§159 實算 compared=50：37 粒 CS_* ＋ 2 粒幀距鉗位 ＋ 6 粒餵方 GM_*/FSD_*）：
    #      正則失效／檔頭改結構 ⇒ 共同欄跌穿即報，唔准等到低過舊下限 30 先覺。
    #    ⚠ 呢度連**餵方**（NaviUI 兜底估算器嘅齒比／軸距／Δt 閘）都一齊對：判詞③ 嘅數全部
    #      由嗰邊產生，餵方郁咗冇人知 ⇒ 枱架就預測一個板上永遠唔會出現嘅 fb_lat。
    n_cs, cs_bad, cs_orphan = cs_mirror_vs_firmware()
    check("鏡像常數 == 固件 #define", not cs_bad, f"{cs_bad[:4]}")
    check("對帳覆蓋唔准空轉", n_cs >= 40, f"compared={n_cs}")
    check("鏡像冇殭屍欄（固件已冇呢粒常數）", not cs_orphan, f"{cs_orphan[:6]}")
    # 1) C 截斷除法（gcc 口徑，Python floor 會錯）
    check("cdiv 負數截斷", cdiv(-896, 15) == -59, f"got {cdiv(-896, 15)}")
    check("cdiv 正數", cdiv(896, 15) == 59, f"got {cdiv(896, 15)}")
    # 2) 目標 G 刻度：raw+30 ⇒ 恰 1.0G q8=256；raw-30 ⇒ -256
    m = CsGPMirror()
    m.level = CS_LEVELS  # 跳過淡入窗（本節只測物理段）
    m._acc_on = 0
    lon = clampi(cdiv(30 * CS_ACCEL_NUM_Q8, CS_ACCEL_DEN), -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
    check("raw30⇒256q8(1.00G)", lon == 256, f"got {lon}")
    # 3) ±3.0G 鉗位：raw±127 ⇒ 1083 → 768
    hi = clampi(cdiv(127 * CS_ACCEL_NUM_Q8, CS_ACCEL_DEN), -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
    check("raw127 鉗到 768(3.0G)", hi == 768, f"got {hi}")
    # 4) EMA：dt=100ms 由零追 +256（raw+30 ⇒ 1.0G）⇒ 單調、唔准過頭、最終精準到 256
    m = CsGPMirror()
    trace = []
    for _ in range(400):
        m.update(0, "D", 30, 0, 100)
        trace.append(m.g_lon_q8)
    mono = all(b >= a for a, b in zip(trace, trace[1:]))
    check("EMA 單調唔過頭", mono and max(trace) <= 256,
          f"max={max(trace)}")
    check("EMA 收歛到目標", abs(trace[-1] - 256) <= 1, f"q8={trace[-1]}")
    # 微步補償：目標差 1 q8 ⇒ 每幀行 1（液壓感唔會卡死喺差 1）
    m = CsGPMirror(); m.level = CS_LEVELS; m.g_lon_q8 = 255
    m.update(0, "D", 30, 0, 100)
    check("微步到 256", m.g_lon_q8 == 256, f"q8={m.g_lon_q8}")
    # 5) 幀距鉗位：dt=1000 ⇒ α 照 dt=250 計：step=(256·α)>>8，α=(256·250)//340=188
    #    （若冇鉗位 α=(256·1000)//(1000+90)=234 ⇒ step 234≠188，一幀就分岔。
    #    ⚠ §157 起 α 期望值係**由 CS_TAU_LON_MS 派生**，唔准再硬編 148（τ 一郁就過時）。）
    m = CsGPMirror(); m.level = CS_LEVELS
    a250 = (256 * 250) // (250 + CS_TAU_LON_MS)
    m.update(0, "D", 30, 0, 1000)
    check("dt=1000 照 250 計", m.g_lon_q8 == ((256 * a250) >> 8),
          f"q8={m.g_lon_q8} α250={a250}")
    # 5b) §159 仲裁「raw76 真值優先 ＋ 推算兜底」：**一次取大**，唔准相加／平均／取細。
    #     呢節係用家判詞②（「只有向前加速有反應」）嘅收口證據：raw76 橫向構造上近零時，
    #     兜底要上到場；raw76 有數（哪怕 1 tic）就必須食真值，唔准兩份疊加。
    g = lambda raw: clampi(cdiv(raw * CS_ACCEL_LAT_SIGN * CS_ACCEL_NUM_Q8, CS_ACCEL_DEN),
                           -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
    m = CsGPMirror(); m.level = CS_LEVELS
    m.update(0, "D", 0, 0, 100, fb_lon=0, fb_lat=15)      # raw76 兩欄全 0，兜底 0.5 G
    check("仲裁：raw76=0 ⇒ 兜底上位（er==fb q8）",
          m.raw_lat_q8 == 0 and m.eff_lat_q8 == m.fb_lat_q8 == 128,
          f"raw={m.raw_lat_q8} eff={m.eff_lat_q8} fb={m.fb_lat_q8}")
    m = CsGPMirror(); m.level = CS_LEVELS
    m.update(0, "D", 0, 30, 100, fb_lon=0, fb_lat=90)     # raw76 1.0 G，兜底 3.0 G
    check("仲裁：raw76 有數 ⇒ 真值優先（唔准「取大」過頭變兜底）",
          m.eff_lat_q8 == g(30) and m.eff_lat_q8 == 256,
          f"raw={m.raw_lat_q8} fb={m.fb_lat_q8} eff={m.eff_lat_q8}")
    m = CsGPMirror(); m.level = CS_LEVELS
    m.update(0, "D", 0, 1, 100, fb_lon=0, fb_lat=127)     # 1 tic ⇒ q8=8==CS_FB_MIN_Q8 門檻
    check("仲裁：1 tic 都算「有數」（閘係 ≥ 唔係 >）⇒ 食真值",
          m.eff_lat_q8 == g(1) == CS_FB_MIN_Q8, f"raw={m.raw_lat_q8} eff={m.eff_lat_q8}")
    # 結構性一條：eff 只准等於 raw 或 fb 其中一份 ⇒ 相加／平均會即刻畀呢條閘殺死
    bad_arb = []
    for r in (-127, -30, -1, 0, 1, 8, 30, 127):
        for f in (-127, -8, -1, 0, 1, 8, 30, 90, 127):
            mm = CsGPMirror(); mm.level = CS_LEVELS
            mm.update(0, "D", 0, r, 100, fb_lon=0, fb_lat=f)
            if mm.eff_lat_q8 not in (mm.raw_lat_q8, mm.fb_lat_q8):
                bad_arb.append((r, f, mm.eff_lat_q8))
    check("仲裁永遠二選一（eff ∈ {raw76, 兜底}，唔准混合）", not bad_arb, f"{bad_arb[:3]}")
    # 5c) §159 餵方（NaviUI 星場段）：橫向係**連續量**，穩態過彎照講；縱向係**衝量**，
    #     過咗新鮮期必須歸零（一次 Δv 唔准講成持續 G）。車速閘 CS_FB_MIN_SPEED_KMH 住喺餵方。
    st = cs_fallback_state()
    _, fb_l = cs_fallback_tics(st, 25, "D", 360, 1000)     # 25 km/h 滿舵（判詞③ 正檔）
    check("餵方 25km/h＋滿舵 360° ⇒ 有橫向數（>0.5 G ⇒ tic>15）", fb_l > 15, f"fb_lat={fb_l}")
    st = cs_fallback_state()
    _, fb_l2 = cs_fallback_tics(st, 19, "D", 360, 1000)    # 低於 CS_FB_MIN_SPEED_KMH
    check("餵方閘：車速 < CS_FB_MIN_SPEED_KMH ⇒ 橫向餵 0（泊位扭盡舵唔使有反應）",
          fb_l2 == 0 and 19 < CS_FB_MIN_SPEED_KMH, f"fb_lat={fb_l2}")
    st = cs_fallback_state()
    cs_fallback_tics(st, 30, "D", 0, 1000)                 # 起手：得一個參考點
    lon_a, _ = cs_fallback_tics(st, 40, "D", 0, 1100)      # Δv=+10 km/h / 100 ms
    check("餵方 Δv/Δt 衝量：10km/h/100ms ⇒ 84 tic（≈2.8G，int km/h 欄嘅代價）",
          lon_a == cdiv(10 * FB_LON_TIC_PER_MS, 100), f"fb_lon={lon_a}")
    _, _ = cs_fallback_tics(st, 40, "D", 0, 1100 + GM_SAMPLE_HOLD_MS)
    check("餵方新鮮期過 ⇒ 縱向歸零（唔准當持續 G）", st["lon"] == 0, f"fb_lon={st['lon']}")
    st = cs_fallback_state()
    cs_fallback_tics(st, 30, "P", 360, 1000)
    check("餵方：非 D ⇒ 五隻 static 全清（唔准帶住上一段行程嘅陳舊樣本）",
          st == cs_fallback_state(), f"st={st}")
    # 6) §158 剪切 ＋ §159 頭位橫漂（同一粒 shear 食兩件事）：
    #    ⚠ §159 K 90→140 之後 **1.0 G 橫向就頂死**（(256·140)>>8=140 > CS_TILT_MAX=128）⇒
    #      舊閘「1.0 G ⇒ shear==(256·K)>>8」構造上已經量唔到斜率，改食 0.5 G（raw +15 ⇒
    #      q8=128 ⇒ shear=(128·K)>>8）先至測到 K 本身；頂死嗰段另外釘（見落去兩條）。
    #    ⚠ 出廠 CS_LAT_SIGN=−1（用家判詞②「粒子行 G 嘅反方向」）⇒ 「正 G ⇒ 正 shear」呢條
    #      旧假設已廢：斷言一律食 CS_LAT_SIGN，唔准硬編正負。
    m = _feed(CsGPMirror(), 0, 15, 100, 200)
    check("剪切 0.5G ⇒ shear_q8 跟 CS_TILT_K（帶 CS_LAT_SIGN）",
          m.shear_q8 == CS_LAT_SIGN * ((128 * CS_TILT_K) >> 8), f"shear={m.shear_q8}")
    m = _feed(CsGPMirror(), 0, -15, 100, 200)
    check("剪切負向對稱", m.shear_q8 == -CS_LAT_SIGN * ((128 * CS_TILT_K) >> 8),
          f"shear={m.shear_q8}")
    m = _feed(CsGPMirror(), 0, 30, 100, 200)
    check("剪切 1.0G 已頂死（K 加敏之後嘅新事實：CS_TILT_MAX 同時係斜度＋橫速上限）",
          m.shear_q8 == -CS_TILT_MAX and (256 * CS_TILT_K >> 8) > CS_TILT_MAX,
          f"shear={m.shear_q8} 未鉗={(256 * CS_TILT_K) >> 8} 上限={CS_TILT_MAX}")
    #    §159 口徑分工：斜度同橫漂都食 shear，而**橫漂只跟 |dy|**（唔食 flow 符號）⇒ 煞車
    #    之時 Y 反咗向、X 唔准跟住反（否則落煞會「橫飄掉轉」＝虛擬力方向錯一半）。
    m_brake = _feed(CsGPMirror(), -30, 15, 100, 200)       # 落煞 1G ＋ 右彎 0.5G
    m_accel = _feed(CsGPMirror(), 30, 15, 100, 200)        # 加速 1G ＋ 同款右彎
    check("煞車唔准反轉橫漂：shear 同 G 組合一樣就一樣（Y 先反，X 後算）",
          m_brake.shear_q8 == m_accel.shear_q8 and m_brake.flow_sgn == -m_accel.flow_sgn,
          f"shear {m_brake.shear_q8}=={m_accel.shear_q8}｜sgn {m_brake.flow_sgn}/{m_accel.flow_sgn}")
    # 7) 流速：**向量**（§159）。大小只食車速＋|縱 G| 恒正加成，方向食縱 G 反號。
    #    v=0 ⇒ CS_FLOW_BASE_Q8；111 km/h ⇒ 由常數派生，唔准硬編。
    m = _feed(CsGPMirror(), 0, 0, 100, 100)
    check("flow 靜止=base", m.flow_q8 == CS_FLOW_BASE_Q8, f"flow={m.flow_q8}")
    exp111 = CS_FLOW_BASE_Q8 + (((cdiv(111 * 640, 9) * CS_FLOW_K_Q8) >> 8))
    m = _feed(CsGPMirror(), 0, 0, 100, 100, speed=111)
    check("flow 111km/h 由常數派生", m.flow_q8 == exp111,
          f"flow={m.flow_q8} 預期={exp111}（{m.flow:.1f} px/s）")
    # 7c) §159 判詞②：落煞由「稍微慢咗」升級做**成場向上掃** ⇒ 呢度釘三條：符號反、
    #     大小唔減（恒正加成）、|vy| 同幅度加速對稱（唔准只係其中一邊有反應）。
    m_b = _feed(CsGPMirror(), -30, 0, 100, 200)            # 落煞 1.0 G
    m_a = _feed(CsGPMirror(), 30, 0, 100, 200)             # 加速 1.0 G
    check("落煞 ⇒ vy 反號向上＋|vy| 增大（唔准再係「慢落嚟」）",
          m_b.flow_sgn == -1 and m_b.vy_q8 == -m_b.flow_q8 and m_b.flow_q8 > CS_FLOW_BASE_Q8,
          f"sgn={m_b.flow_sgn} vy={m_b.vy_q8} |vy|={m_b.flow_q8}>{CS_FLOW_BASE_Q8}")
    check("加減速 |vy| 對稱（同幅度同速 ⇒ 大小唔准分邊）",
          m_b.flow_q8 == m_a.flow_q8 and m_b.flow_sgn != m_a.flow_sgn,
          f"{m_b.flow_q8}=={m_a.flow_q8}｜sgn {m_b.flow_sgn}/{m_a.flow_sgn}")
    #     ⚠ 舊閘「−120 raw ⇒ flow 拖到 CS_FLOW_MIN_Q8」已刪：§159 加成改做恒正之後，
    #       flow 大小永遠 ≥ base(25600) > min(5120) ⇒ 下限構造上**休眠**。呢條要老實講：
    #       唔係 bug（佢係保險絲：萬一將來 base 落低過 min，照頂住唔准凍屏），亦唔准
    #       繼續畀枱架吐一個板上唔會發生嘅「拖到下限」判詞。
    check("flow 下限休眠中（base ≥ min ⇒ 恒頂唔到），但不變量 |vy| ≥ min 照守",
          CS_FLOW_BASE_Q8 >= CS_FLOW_MIN_Q8 and m_b.flow_q8 >= CS_FLOW_MIN_Q8,
          f"base={CS_FLOW_BASE_Q8} min={CS_FLOW_MIN_Q8}")
    # 7e) §172（用家板上判詞「賽博粒子流沒有 G force 只會輕微移動」）：0 G 低中速嗰段每
    #     **一次推送**（CS_PUSH_MIN_MS，≈30 Hz）深度 1.0 粒要郁到 ≥5 px。條數唔係審美：
    #     圆點三帶外接 3/5/7 px ⇒ 每幀位移低過一粒本身嘅大細就係「原地震」，構造上睇唔到
    #     方向。base=10240 嗰陣 40 km/h 實算 3.84 px/幀 ⇒ 呢條閘正正響（反證用過先落地）；
    #     base=25600 ⇒ 5.82 px/幀（176.4 px/s × 33 ms）。⚠ 呢度釘嘅係**位移**唔係速度：K／base 邊一粒抬都要過，
    #     但抬 K 會令 160 km/h 嗰格一齊爆（見 7a 嗰條圓點格），故本批只准抬 base。
    m = _feed(CsGPMirror(), 0, 0, 100, 200, speed=40)
    px_per_push = m.flow_q8 / 256.0 * CS_PUSH_MIN_MS / 1000.0
    check("§172 0 G @40km/h 每推送幀位移 ≥ 5 px（唔准再退返原地震）",
          px_per_push >= 5.0,
          f"|vy|={m.flow:.1f}px/s × {CS_PUSH_MIN_MS}ms = {px_per_push:.2f} px/幀"
          f"｜旧 base 10240 = 3.84")
    # 7f) §173（用家「P 檔掃描時切到 D 檔有 delay」）：星場入/退場 ramp 必須 ≤0.6 s。
    #     舊值 8 級/秒 ⇒ 16 級要 2.00 s，而 `ceiling=(s_level-1)-CS_DOT_CORE_BOOST` 再令
    #     近帶圆點要到 level≥11（實算 1.375 s）先食返原級 ⇒ 交棒空窗係**斜率**造成嘅，
    #     唔係雷達（BG 12 級/秒 ⇒ ≤0.5 s）。呢條閘釘嘅係「ramp 時間」唔係某粒常數：
    #     改 CS_LEVELS 都要照過；退返 8 就響。
    ramp_s = CS_LEVELS / float(CS_FADE_STEP_PER_S)
    check("§173 星場入/退場 ramp ≤ 0.6 s（唔准退返 2 s 嗰格交棒空窗）",
          ramp_s <= 0.6,
          f"{CS_LEVELS}/{CS_FADE_STEP_PER_S} = {ramp_s:.2f}s｜旧 8 級/秒 = 2.00s"
          f"｜近帶圆點全級起點 = {11 / float(CS_FADE_STEP_PER_S):.2f}s")
    # 7a) §158 第三條根（旧 `CS_STREAK_V_SHIFT` 速度加性底 ⇒ 0 G 都拉丝 22 px，屏上永遠
    #     係一張放射图案、「油門→拉丝」無從分辨）：呢度釘死「0 G 高速都係圓點」。
    m = _feed(CsGPMirror(), 0, 0, 100, 200, speed=160)
    check("160km/h @0G ⇒ 丝長 0＋青表（圓點場，唔准有速度加性底）",
          m.len_px == 0 and m.hot == 0 and m.flow_q8 > CS_FLOW_BASE_Q8,
          f"len={m.len_px} hot={m.hot} flow={m.flow:.0f}px/s")
    # 7b) 丝長：食**合矢量 |G|**（低段 CS_LEN_K1／高段 CS_LEN_K2@CS_LEN_KNEE_Q8 折線）＋
    #     同 G 唔同車速必須同長（分工唯一性）、轉折點連續、封頂由 CS_LEN_MAX 講、
    #     逐粒再乘 dq ⇒ 近嘢畫得長。60 幀足以食完 EMA（微步保證到點）。
    #     ⚠ §159 起期望值全部改唭 K1=60／shift=2 之後嘅數（旧 6/10/11/23/41 已過時）。
    def _settle(spd, raw_lon, frames=60, raw_lat=0):
        mm = CsGPMirror(); mm.level = CS_LEVELS
        for _ in range(frames):
            mm.update(spd, "D", raw_lon, raw_lat, 100)
        return mm
    m = _settle(30, 4)
    check("sf 城市 +4tic(0.13G) ⇒ 7 px＋切熱表",
          m.g_lon_q8 == 34 and m.len_px == 7 and m.hot == 1,
          f"sf={m.len_px} q8={m.g_lon_q8} hot={m.hot}")
    # 7a') 用家判詞③「20–30 km/h 轉彎完全睇唔到任何效果」嘅**收口欄**：橫滑桿單獨推、
    #      縱向零 ⇒ 舊版丝長食唔到佢（sf 恆 0），§159 食合矢量 ⇒ 必須有丝＋食熱表。
    m = _settle(25, 0, raw_lat=4)
    check("判詞③：純橫向 +4tic（0.13G，25km/h）⇒ sf 7 px＋熱表（旧版呢度係 0）",
          m.g_lon_q8 == 0 and m.len_px == 7 and m.hot == 1 and m.shear_q8 != 0,
          f"sf={m.len_px} hot={m.hot} shear={m.shear_q8}｜lon q8={m.g_lon_q8}")
    m_slow, m_fast = _settle(30, 4), _settle(160, 4)
    check("同一個 G、唔同車速 ⇒ 丝長必須相同（速度唔准入丝長）",
          m_slow.len_px == m_fast.len_px and m_slow.flow_q8 < m_fast.flow_q8,
          f"len {m_slow.len_px}=={m_fast.len_px}｜flow {m_slow.flow:.0f}<{m_fast.flow:.0f} px/s")
    m2 = _settle(30, 7)
    m3 = _settle(30, 8)
    check("sf 轉折點 q8=CS_LEN_KNEE_Q8 連續（+7→13、+8→15，唔准跳格）",
          m2.len_px == 13 and m3.len_px == 15,
          f"rl7={m2.len_px} rl8={m3.len_px}")
    m = _settle(30, 41)                       # 用家參考圖嗰档＝1.35 G
    check("sf 參考圖 1.35G ⇒ 27 px（深度 1.0，§159 K1 46→60 之後）",
          m.len_px == 27, f"sf={m.len_px}")
    check("sf 近粒 = L·dq 封頂 CS_LEN_MAX",
          m.stroke_px(CS_DQ_MAX_Q8) == 67 and _settle(30, 90).stroke_px(CS_DQ_MAX_Q8) == CS_LEN_MAX,
          f"near27={m.stroke_px(CS_DQ_MAX_Q8)} near45={_settle(30, 90).stroke_px(CS_DQ_MAX_Q8)}")
    m = _settle(30, 90)                       # raw+90 ⇒ +3.0G（鉗位正好）
    check("sf 3.0G ⇒ 45 px（CS_LEN_MAX=72 未頂死，留頭份）", m.len_px == 45, f"sf={m.len_px}")
    m = _settle(30, -19)                      # 實車動能回收真值
    idle_flow = _settle(30, 0).flow_q8
    check("sf 負 G 食 |G| ⇒ 19 px＋熱表＋向上掃，|vy| 反而大過同速 0G（§159 反轉）",
          m.len_px == 19 and m.hot == 1 and m.flow_sgn == -1 and m.flow_q8 > idle_flow,
          f"sf={m.len_px} hot={m.hot} sgn={m.flow_sgn} |vy|={m.flow_q8}>{idle_flow}")
    mm = CsGPMirror(); mm.level = CS_LEVELS
    n = 0
    while mm.g_lon_q8 < 32 and n < 40:        # τ90：3 幀×120 ms 就到 0.94 目標
        mm.update(30, "D", 4, 0, 120); n += 1
    check("τ90 城市目標落定 ≤4 幀（舊 τ180 要 6 幀）", n <= 4, f"frames={n}")
    # 7d) §158d／§159 圆點尺寸帶（用家判詞①「粒子太細要加大」＋「快嘅大粒、慢嘅細粒」）：
    #     帶一律由**已存在**嘅 dq 推出 ⇒ 呢度唔比較像素，只釘三條：
    #     ① 帶唔准退化成一格（遠近賬消失）② 大細同快慢構造上同向 ③ 判詞① 要真有收益
    #     （近帶比例必須比 §158d 旧帶界 256/512 嘅 25.1% 高，否則「加大」喺屏上冇發生）。
    #     幾何／收斂（residual 0）係 host 端口嗰套實測。
    mm = CsGPMirror(); mm.level = CS_LEVELS
    span = list(range(CS_DQ_MIN_Q8, CS_DQ_MAX_Q8 + 1))
    tiers = {mm.dot_tier(d) for d in span}
    frac = {t: sum(1 for d in span if mm.dot_tier(d) == t) / float(len(span)) for t in (0, 1, 2)}
    check("圆點三帶全部 reachable 且無一帶少過 10%（span 口徑；旧閘 20% 係 256/512 年代嘅數）",
          tiers == {0, 1, 2} and min(frac.values()) >= 0.10,
          f"tiers={sorted(tiers)} frac={ {k: round(v, 3) for k, v in frac.items()} }")
    check("判詞①：近帶（5×5＋暈臂）span 比例要企到 ≥40%（旧界 25.1% ⇒ 大粒太稀）",
          frac[2] >= 0.40, f"near={frac[2]:.3f}")
    seq = [mm.dot_tier(d) for d in span]
    check("大細同快慢同向（tier 對 dq 單調非遞減，唔准各開旋鈕）",
          all(b >= a for a, b in zip(seq, seq[1:])) and seq[0] == 0 and seq[-1] == 2,
          f"head={seq[0]} tail={seq[-1]} 逆轉位數={sum(1 for a, b in zip(seq, seq[1:]) if b < a)}")
    # 帶界要講到明：**只有 t=2** 食 CS_DOT_CORE_BOOST（§159 判據由旧 `lw != 0` 改做 t≥2）。
    # t=0（3×3）／t=1（5×5 實心盒）一抬級就會令「遠／中嘅一粒」變全場最亮 ⇒ 深度判詞反轉。
    far, mid, near = CS_DQ_MIN_Q8, (CS_DOT_T1_Q8 + CS_DOT_T2_Q8) // 2, CS_DQ_MAX_Q8
    li = lambda d, boost: min(CS_LI_BASE + (d >> 6) + boost, CS_LEVELS - 1)
    check("t=0／t=1 唔抬級 ⇒ 有效亮度級 far < mid < near 核心（遠暗近光，深度判詞唔准反）",
          mm.dot_tier(far) == 0 and mm.dot_tier(mid) == 1 and mm.dot_tier(near) == 2 and
          li(far, 0) < li(mid, 0) < li(near, CS_DOT_CORE_BOOST),
          f"far={li(far, 0)} mid={li(mid, 0)} near_core={li(near, CS_DOT_CORE_BOOST)}")
    # 8) 淡入/退場閘：P 檔 ⇒ level 落 0 ⇒ 物理唔算（跟隨器＋場形態全部歸零）
    m = _feed(CsGPMirror(), 30, 0, 100, 100)
    for _ in range(300):
        m.update(0, "P", 30, 0, 100)
    check("退場後跟隨器與形態歸零",
          m.level == 0 and m.g_lon_q8 == 0 and m.len_px == 0
          and m.shear_q8 == 0 and m.hot == 0 and m.ag_q8 == 0
          and m.flow_q8 == CS_FLOW_BASE_Q8 and m.flow_sgn == 1 and m.vy_q8 == CS_FLOW_BASE_Q8,
          f"level={m.level} q8={m.g_lon_q8} len={m.len_px} shear={m.shear_q8} hot={m.hot}")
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
    # 10) 構建／燒錄面（唔碰真硬件：只測派生同閘邏輯）
    ini_text = (REPO_ROOT / "platformio.ini").read_text(encoding="utf-8")
    envs = parse_pio_envs(ini_text)
    names = [e["name"] for e in envs]
    check("env 派生自 platformio.ini", len(names) >= 8,
          f"{len(names)} 條")
    by = {e["name"]: e for e in envs}
    check("-cs 帶 HUD_CYBERSTAR=1",
          "-DHUD_CYBERSTAR=1" in by.get("esp32-s3-devkitc-1-cs", {}).get("flags", []))
    check("-blegalaxy 帶 HUD_BLEGALAXY=1",
          "-DHUD_BLEGALAXY=1" in by.get("esp32-s3-devkitc-1-blegalaxy", {}).get("flags", []))
    base_flags = by.get("esp32-s3-devkitc-1", {}).get("flags", [])
    check("base 唔帶星場/雷達旗",
          all("-DHUD_CYBERSTAR=1" not in base_flags and "-DHUD_BLEGALAXY=1" not in base_flags
              for _ in [0]))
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
