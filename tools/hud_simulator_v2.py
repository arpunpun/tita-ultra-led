#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
HUD 枱架模擬器 V2 — 照食 V1（hud_simulator.py）全部功能，外加兩粒新 tab。

原理（V2 唔另起爐灶，红线 8 口徑）：
  * 本檔 `import hud_simulator as v1` 再 subclass V1 嘅 App ⇒ V1 嘅 raw76 注入
    （信封 0xA5 0xA5 0x5A＋76 byte，固件零改）、串口取證 log、幀解碼對帳、
    溫度/TPMS mux、§124 CFG 面板、§26 LED 連線測試十步序列、selfcheck 全部
    **原班人馬照用**，唔抄第二份 Sender、唔抄第二份判據。
  * 新功能全部係「加 tab」：
      ① 「星場劇本 §146–§152」— CyberStarfield 時序劇本引擎＋G 值鏡像面板。
      ② 「星系雷達 §151–§153」— BleGalaxyRadar 嘅 ~BLE 命令面＋[BG] 取證视图。
  * ⚠ 劇本引擎**只驅動现有滑桿嘅 tk 變數**（再 push()），唔會喺工具度另砌幀路
    ⇒ 用家隨時可以人手接手拉 bar；「幀解碼對帳」對劇本輸出同樣生效。

新增功能邊界（構造上答唔到嘅嘢，先講明，唔准當已證）：
  * G 鏡像面板係「預測板會算到嘅 Q8 G／消失點偏移」，依據係逐字抄
    src/CyberStarfield.cpp:162-200 嘅整數路徑（同干常數、C 截斷除法、EMA 微步、
    D 檔淡入閘、幀距鉗 8..250ms）。板嘅幀距同工具 tick 唔同步 ⇒ 鏡像係同干訊號
    衛生下嘅**參考值**，收口只准睺板上實測（[CS]／[FRAMESTAT] 取證行）。
  * CS_LAT_SIGN／CS_LON_SIGN／VP 增益全部係裸 #define（CyberStarfield.h:93-94，
    冇 #ifndef、~CFGSET 改唔到）⇒ 要 A/B 只能重燒，本工具只反映固件出廠值 (+1/+1)。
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
                order.append(name)
            continue
        if section is None or not section.startswith("env:"):
            continue
        cur = envs[section]
        if re.match(r"^\s+\S", raw_line) and last_key:      # continuation 行
            kv = last_key
        else:
            m2 = re.match(r"^(\w[\w.]*)\s*=\s*(.*)$", line)
            if not m2:
                last_key = None
                continue
            kv = m2.group(2)
            last_key = m2.group(1)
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


def esptool_argv(port, pairs, flash_size, baud="460800", app_only=False):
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

    def _append(self, text):
        with self._lock:
            self.lines.append(text)

    def tail(self, idx):
        """由絕對序號 idx 攞新行＋新水位（ring 唔截頭：job 行數有上限，4 k 後截）。"""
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
        p = self._proc
        if p is not None and p.poll() is None:
            try:
                os.killpg(os.getpgid(p.pid), signal.SIGTERM)
                self._append("[bf] 已送 SIGTERM（pio／esptool 收工中）")
            except ProcessLookupError:
                pass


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
# CyberStarfield G 路徑鏡像（逐字照抄 src/CyberStarfield.cpp:129-200 嘅整數運算）
#   常數來源全部標明 firmware 行號；改咗固件常數，呢度就要跟住改（同 V1 取證
#   正則「固件改字就要跟住改」同一條紀律）。
# ============================================================================
CS_ACCEL_NUM_Q8 = 128      # CyberStarfield.h:80  raw·128/15 ≡ raw/30 G
CS_ACCEL_DEN = 15          # CyberStarfield.h:81
CS_G_CEIL_Q8 = 768         # CyberStarfield.h:82  ±3.0G 鉗位
CS_TAU_LON_MS = 180        # CyberStarfield.h:83  縱向 EMA τ
CS_TAU_LAT_MS = 90         # CyberStarfield.h:84  橫向 EMA τ
CS_BRAKE_HOLD_MS = 500     # CyberStarfield.h:85  紅/琥珀調保持窗
CS_VZ_BASE_Q8 = 256        # CyberStarfield.h:96  v=0 漂浮速度 1.0 wu/s
CS_VZ_GAIN_Q8 = 384        # CyberStarfield.h:97  vz += v(m/s Q8)·1.5
CS_BRAKE_K_Q8 = 320        # CyberStarfield.h:98  −G 拖累輻射速度
CS_VP_LAT_GAIN = 55        # CyberStarfield.h:99  消失點橫向 px/G
CS_VP_LON_GAIN = 55        # CyberStarfield.h:100 消失點縱向 px/G
CS_LAT_SIGN = +1           # CyberStarfield.h:101 出廠值；A/B 要重燒，唔准喺呢度扮旋鈕
CS_LON_SIGN = +1           # CyberStarfield.h:102 同上
CS_LEVELS = 16             # CyberStarfield.h:107 淡入淡出級數
CS_FADE_STEP_PER_S = 8     # CyberStarfield.h:108 每秒 8 級
CS_FRAME_DT_MIN = 8        # .cpp:133 幀距鉗位下限
CS_FRAME_DT_MAX = 250      # .cpp:133 幀距鉗位上限


def cdiv(a, b):
    """C 語言整數除法（向零截斷）。Python // 係 floor ⇒ 負數會錯（例如
    -896//15=-60 而 gcc 俾 -59），呢度構造上唔准同固件行分岔。"""
    q = abs(int(a)) // abs(int(b))
    return q if (int(a) < 0) == (int(b) < 0) else -q


def clampi(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)


class CsGPMirror:
    """CyberStarfield 嘅 G／消失點／vz 鏡像。內部全程整數（同固件一樣），
    float 只准喺「顯示換算」出現。update() 語義＝固件 updateTelemetry 嘅物理段。"""

    def __init__(self):
        self.reset()

    def reset(self):
        self.level = 0                 # .cpp:113-121 init（完全退場後由零起手）
        self.g_lon_q8 = 0
        self.g_lat_q8 = 0
        self.vp_dx = 0                 # 相對 CS_C 嘅偏移 px（固件 s_vp_* 減 CS_C）
        self.vp_dy = 0
        self.vz_q8 = CS_VZ_BASE_Q8
        self.brake_hold_left_ms = 0
        self._acc_on = 0               # .cpp:138/147 static acc（入/出各一隻，固件同款）
        self._acc_off = 0
        self.now_ms = 0                # 內部假時計（劇本引擎餵實際 dt）

    def update(self, speed_kmh, gear, accel_lon, accel_lat, dt_ms):
        """gear 傳 'D'/'P'/'R'/'N' 名稱；accel_* 傳 raw8（÷30≈G 嗰套刻度）。
        回傳自身狀態供顯示；唔回傳副本 ⇒ 面板讀就讀呢個物件（一份真相）。"""
        dt = clampi(int(dt_ms), CS_FRAME_DT_MIN, CS_FRAME_DT_MAX)   # .cpp:133
        self.now_ms += dt
        # —— 淡入/淡出（.cpp:136-159：非 D ⇒ 只郁 level，唔算物理）——
        want_on = (gear == "D")        # .cpp:137 固件比較嘅係 'D'（car.gear 落嚟口徑同 V1 面板）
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
            if self.level == 0:        # .cpp:156-159 完全退場：釋放跟隨器
                self.g_lon_q8 = 0
                self.g_lat_q8 = 0
                self.brake_hold_left_ms = 0
        if self.level == 0:            # .cpp:160 退場中唔算物理（省電），鏡像照跟
            self.vz_q8 = CS_VZ_BASE_Q8
            return self
        # —— 目標 G（.cpp:164-169）——
        lon_t = clampi(cdiv(int(accel_lon) * CS_ACCEL_NUM_Q8, CS_ACCEL_DEN),
                       -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
        lat_t = clampi(cdiv(int(accel_lat) * CS_ACCEL_NUM_Q8, CS_ACCEL_DEN),
                       -CS_G_CEIL_Q8, CS_G_CEIL_Q8)
        if accel_lon < 0:              # .cpp:170 紅調保持窗
            self.brake_hold_left_ms = CS_BRAKE_HOLD_MS
        else:
            self.brake_hold_left_ms = max(0, self.brake_hold_left_ms - dt)
        # —— 一階整數 EMA＋微步補償（.cpp:175-185；step 截 0 未達標 ⇒ 行 1 Q8）——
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
        # —— 消失點偏移（.cpp:188-189；±55 px 鐵律）——
        self.vp_dx = clampi(CS_LAT_SIGN * cdiv(self.g_lat_q8 * CS_VP_LAT_GAIN, 256), -55, 55)
        self.vp_dy = clampi(-CS_LON_SIGN * cdiv(self.g_lon_q8 * CS_VP_LON_GAIN, 256), -55, 55)
        # —— 輻射速度 vz（.cpp:192-196）——
        v_q8 = cdiv(int(speed_kmh) * 640, 9)          # km/h→m/s Q8（×256/3.6）
        vz = CS_VZ_BASE_Q8 + ((v_q8 * CS_VZ_GAIN_Q8) >> 8)
        if self.g_lon_q8 < 0:
            vz -= ((-self.g_lon_q8) * CS_BRAKE_K_Q8) >> 8
        self.vz_q8 = max(102, vz)                     # 0.4 wu/s 下限（.cpp:196）
        return self

    # —— 顯示換算（只准喺呢度見 float）——
    @property
    def g_lon(self):
        return self.g_lon_q8 / 256.0

    @property
    def g_lat(self):
        return self.g_lat_q8 / 256.0

    @property
    def vz(self):
        return self.vz_q8 / 256.0


# ============================================================================
# 時序劇本（食「變化率」先至逼得到拉絲/反衝/消失點跟手；靜態滑桿永遠觸發唔到）
#   每段劇本 = (名稱, 時長秒, fn(p)→{欄位: 顯示單位值})；p∈[0,1] 線性进度。
#   ⚠ 值一律用「面板顯示單位」（accel 兩粒 slider 顯示單位＝raw8，FIELD_GAIN 冇入名）
#     ⇒ 引擎寫返入 tk 變數，collect()/pack_frame() 照 V1 唯一路徑落線。
# ============================================================================
def _ticks(g):
    """G → raw8 刻度（÷30≈G 反推）；鉗入 int8 欄位物理範圍。"""
    return clampi(int(round(g * 30.0)), -128, 127)


def _sc_accel(p):
    """①加速拉絲青：D 檔 0→80 km/h；前 1/4 段 +0.85G（raw≈+25，實車加速經驗值），
    之後线性收油到 0 ⇒ 睺 EMA τ180ms 落回零嘅「液壓感」。"""
    return {"gear": "D",
            "uiSpeed": int(80 * min(1.0, p / 0.75)),
            "accelLongitudinal": _ticks(0.85 * (1.0 - clampi(p / 0.5, 0, 1)) if p < 0.5 else 0.0),
            "accelLateral": 0}


def _sc_brake(p):
    """②煞車/動能回收反衝琥珀→紅：D 檔 80→0；前半 -0.63G（raw≈-19，回收經驗值），
    後半 -1.0G 收停 ⇒ 睺 brake_hold 500ms 窗同 vz 拖累（下限 0.4 wu/s）。"""
    g = -0.63 if p < 0.6 else -1.0
    return {"gear": "D",
            "uiSpeed": int(80 * (1.0 - min(1.0, p / 0.9))),
            "accelLongitudinal": _ticks(g),
            "accelLateral": 0}


def _sc_corner(p):
    """③彎道消失點：D 檔恆速 50 km/h；橫向 G 做完整一個 sin 掃（±0.57G ⇒ raw±17，
    實車過彎經驗值）＋舵角 ±90° 同步 ⇒ 枱架只能證「舵角/橫 G ⇒ 消失點向邊邊郁」，
    符號懸案照 §S3 口徑等重燒 A/B（CS_LAT_SIGN 改唔到串口）。"""
    s = math.sin(2.0 * math.pi * p)
    return {"gear": "D",
            "uiSpeed": 50,
            "accelLongitudinal": 0,
            "accelLateral": _ticks(0.57 * s),
            "steeringAngle": int(90 * s)}


def _sc_gclamp(p):
    """④G 標尺對帳：raw 由 -127→+127 匀掃 ⇒ 板嘅 rl/rr 同本鏡像應該逐幀對得上，
    同時驗證 ±3.0G 鉗位（raw·128/15：±127 ⇒ ±1083 鉗到 ±768）。"""
    raw = clampi(int(-127 + 254 * p), -127, 127)
    return {"gear": "D",
            "uiSpeed": 30,
            "accelLongitudinal": raw,
            "accelLateral": int(raw * 0.5)}


def _sc_hold(p):
    """⑤D 檔靜止漂浮：v=0、G=0 ⇒ 只剩 base 漂浮 1.0 wu/s（淡入後嘅最底狀態）。"""
    return {"gear": "D", "uiSpeed": 0, "accelLongitudinal": 0, "accelLateral": 0}


SCENARIOS = [
    ("加速拉絲青", 6.0, _sc_accel),
    ("煞車回收反衝", 5.0, _sc_brake),
    ("S 彎消失點", 8.0, _sc_corner),
    ("G 標尺對帳", 8.0, _sc_gclamp),
    ("D 檔漂浮", 4.0, _sc_hold),
]


# ============================================================================
# V2 App：V1 原班人马 ＋ 兩粒新 tab（notebook 由 V1 __init__ 起，V2 只追加）
# ============================================================================
class AppV2(v1.App):
    def __init__(self, root: tk.Tk):
        super().__init__(root)
        root.title("TITA HUD 枱架調試介面 V2（raw76 注入＋星場劇本＋星系雷達）")
        nb = self._find_notebook(root)
        if nb is None:
            return  # V1 結構變咗 ⇒ 唔假裝加到 tab，用家即刻見到「冇新 tab」
        starf = ttk.Frame(nb); nb.add(starf, text="星場劇本 §146–§152")
        bgtab = ttk.Frame(nb); nb.add(bgtab, text="星系雷達 §151–§153")
        bftab = ttk.Frame(nb); nb.add(bftab, text="構建／燒錄")
        self._build_starfield_tab(starf)
        self._build_blegalaxy_tab(bgtab)
        self._build_bf_tab(bftab)
        self._bg_seen = 0            # [BG] 取證絕對序號水位（§26 餵食口徑）
        self._bg_poll()

    @staticmethod
    def _find_notebook(w):
        for c in w.winfo_children():
            if isinstance(c, ttk.Notebook):
                return c
            got = AppV2._find_notebook(c)
            if got is not None:
                return got
        return None

    # ---------------- tab ①：星場劇本＋G 鏡像 ----------------
    def _build_starfield_tab(self, f):
        ttk.Label(f, foreground="#555", justify="left", text=(
            "劇本引擎只驅動「行車/充電」tab 現有嘅滑桿（車速/檔位/G-Force 兩粒/舵角），\n"
            "再經 V1 唯一幀路徑落線 ⇒ 幀解碼對帳照食；掣「停」之後人手接手拉 bar。\n"
            "⚠ 板上星場要 -cs 映像（HUD_CYBERSTAR=1）先見到；右邊鏡像係固件整數路徑嘅預測，\n"
            "   收口只准睺板實測（[CS]/[FRAMESTAT]），唔准拿預測當「板已咁畫」。"
        )).pack(anchor="w", pady=2)

        row = ttk.Frame(f); row.pack(fill="x", pady=2)
        ttk.Label(row, text="劇本:").pack(side="left")
        self.sc_cb = ttk.Combobox(row, width=16, state="readonly",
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
        gf = ttk.LabelFrame(f, text="G 值鏡像（CyberStarfield.cpp:162-200 同干整數路徑）")
        gf.pack(fill="x", pady=4)
        self.cs_mirror = CsGPMirror()
        self.cs_lbls = {}
        cells = [("g_lon", "縱向 G（Q8 EMA）"), ("g_lat", "橫向 G（Q8 EMA）"),
                 ("vp", "消失點偏移 dx/dy px"), ("vz", "輻射速度 vz wu/s"),
                 ("level", "淡入級 level/16"), ("hold", "紅調保持窗 ms")]
        for i, (key, txt) in enumerate(cells):
            r = ttk.Frame(gf); r.pack(fill="x", padx=4)
            ttk.Label(r, text=txt, width=22, anchor="w").pack(side="left")
            lbl = ttk.Label(r, text="—", font=("Menlo", 11))
            lbl.pack(side="left")
            self.cs_lbls[key] = lbl
        ttk.Label(f, foreground="#888", justify="left", text=(
            "邊界登記：CS_LAT_SIGN/CS_LON_SIGN/VP 增益係裸 #define（改唔到串口，只可重燒）；\n"
            "鏡像 EMA 食嘅 dt 係工具 tick，板食渲染幀距（兩者鉗位同 8..250ms）⇒ 數唔同屬預期，"
            "只證「訊號衛生同干」。"
        )).pack(anchor="w", pady=2)

    def sc_start(self):
        self.sc_stop()
        name, dur, fn = SCENARIOS[self.sc_cb.current()]
        self._sc = {"name": name, "dur": dur, "fn": fn,
                    "t0": time.monotonic(), "last": time.monotonic(), "done": False}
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
        # 寫 tk 變數（顯示單位）⇒ collect() 落 raw ⇒ push() 入 Sender（唯一幀路徑）
        gear = vals.get("gear", "D")
        self.gear_var.set(gear)
        for key in ("uiSpeed", "accelLongitudinal", "accelLateral", "steeringAngle"):
            if key in vals and key in self.vars:
                self.vars[key][0].set(int(vals[key]))
        self.push()
        # 鏡像餵同一啲意圖值（唔准第二份來源：呢度讀嘅就係啱啱寫落去嘅變數）
        self.cs_mirror.update(int(self.vars["uiSpeed"][0].get()), gear,
                              int(self.vars["accelLongitudinal"][0].get()),
                              int(self.vars["accelLateral"][0].get()), dt_ms)
        self._cs_render()

    def _cs_render(self):
        m = self.cs_mirror
        self.cs_lbls["g_lon"].configure(text=f"{m.g_lon:+.3f} G (q8={m.g_lon_q8})")
        self.cs_lbls["g_lat"].configure(text=f"{m.g_lat:+.3f} G (q8={m.g_lat_q8})")
        self.cs_lbls["vp"].configure(text=f"dx={m.vp_dx:+d} dy={m.vp_dy:+d}")
        self.cs_lbls["vz"].configure(text=f"{m.vz:.2f} wu/s")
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
            "判讀表（~BLE dump 欄位，BleGalaxyRadar.cpp:693-700）：ios/xiaomi/google/other/"
            "unknown=品牌粒子數；alive/vis=存活/可見節點；ing/evict=入環/逐出計數；\n"
            "win/refuse=觀察窗開成/被閘阻；burst=衝擊波進行中；r=目前半徑 px；"
            "win_en=觀察窗开关；p=P 檔活躍位。自動脈衝：P 檔每 5 s 一次（BG_BURST_PERIOD_MS）。"
        )).pack(anchor="w", pady=2)

    def bg_p_preset(self):
        """星系雷達只食 gear=P（NaviUI.cpp:5012／main.cpp:1450 口徑）⇒ 快捷設檔＋车速歸零，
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

    def _bg_poll(self):
        """餵食水位同 §26 _ltx_poll 同一個口徑：log_total/log_base 絕對序號起錨，
        ring 截頭時承認 skipped 並照食留存行；新 Sender（計數歸零）重新起錨。"""
        s = self.sender
        if s is not None:
            if s.log_total < self._bg_seen:      # 新會話 ⇒ 重新起錨，唔計丟行
                self._bg_seen = 0
            start = self._bg_seen - s.log_base
            if start < 0:
                self._bg_seen = s.log_base       # 截頭：承認丟咗幾多（視而不見係最難取證嘅錯）
                start = 0
            new = []
            for i in range(start, len(s.log_lines)):
                _stamp, text = s.log_lines[i]
                if "[BG]" in text:
                    new.append(text)
                self._bg_seen += 1
            if new:
                self.bg_log.configure(state="normal")
                for text in new:
                    if text.startswith("[BG] cmd:") or "ios=" in text:
                        self.bg_state_lbl.configure(text="板上狀態 " + text[:120])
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
def _feed(m, raw_lon, raw_lat, dt_ms, n):
    for _ in range(n):
        m.update(0, "D", raw_lon, raw_lat, dt_ms)
    return m


def _v2_selfcheck() -> int:
    bad = 0

    def check(name, ok, detail=""):
        nonlocal bad
        print(f"[v2] {name}: {'OK' if ok else 'MISMATCH'} {detail}")
        if not ok:
            bad += 1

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
    # 5) 幀距鉗位：dt=1000 ⇒ α 照 dt=250 計：step=(256·α)>>8，α=(256·250)//430=148
    #    （若冇鉗位 α=(256·1000)//1180=216 ⇒ step 216≠148，一幀就分岔到肉眼見得到）
    m = CsGPMirror(); m.level = CS_LEVELS
    a250 = (256 * 250) // (250 + CS_TAU_LON_MS)
    m.update(0, "D", 30, 0, 1000)
    check("dt=1000 照 250 計", m.g_lon_q8 == ((256 * a250) >> 8) and a250 == 148,
          f"q8={m.g_lon_q8} α250={a250}")
    # 6) 消失點：1.0G 橫向 ⇒ dx=55（raw30→q8 256→256*55/256=55，鉗 ±55）
    m = _feed(CsGPMirror(), 0, 30, 100, 200)
    check("vp dx 到 1G ⇒ +55", m.vp_dx == 55, f"dx={m.vp_dx}")
    m = _feed(CsGPMirror(), 0, -30, 100, 200)
    check("vp dx 負向 ⇒ -55", m.vp_dx == -55, f"dx={m.vp_dx}")
    # 7) vz：v=0 ⇒ 1.0；+1G 煞車拖累 ⇒ 下限 0.4（102/256）
    m = _feed(CsGPMirror(), 0, 0, 100, 100)
    check("vz 靜止=1.0", abs(m.vz - 1.0) < 0.01, f"vz={m.vz}")
    m = _feed(CsGPMirror(), -120, 0, 100, 200)   # 縱向 -120 raw ⇒ 目標 -4.0G 鉗到 -3.0G ⇒ 拖累 3·1.25=3.75
    check("vz 下限 0.4", abs(m.vz - 0.4) < 0.01, f"vz={m.vz}")
    # 8) 淡入/退場閘：P 檔 ⇒ level 落 0 ⇒ 物理唔算（跟隨器歸零）
    m = _feed(CsGPMirror(), 30, 0, 100, 100)
    for _ in range(300):
        m.update(0, "P", 30, 0, 100)
    check("退場後跟隨器歸零", m.level == 0 and m.g_lon_q8 == 0, f"level={m.level} q8={m.g_lon_q8}")
    # 9) 劇本值域：逐 100ms 採樣，全部欄位要喺滑桿範圍＋gear 名稱合法（越界＝pack 會截位）
    for name, dur, fn in SCENARIOS:
        t = 0.0
        ok = True
        while t <= dur:
            v = fn(min(1.0, t / dur))
            if v.get("gear", "D") not in GEAR_RAW:
                ok = False
            if not (0 <= v.get("uiSpeed", 0) <= 255):
                ok = False
            if not (-128 <= v.get("accelLongitudinal", 0) <= 127):
                ok = False
            if not (-128 <= v.get("accelLateral", 0) <= 127):
                ok = False
            if not (-360 <= v.get("steeringAngle", 0) <= 360):
                ok = False
            t += 0.1
        check(f"劇本值域「{name}」", ok)
    # 10) V1 selfcheck 委托（LED 連線判詞照過，V2 冇改 V1 一行判據）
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
