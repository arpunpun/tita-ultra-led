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
      ① 「時序劇本」— 欄位序列引擎（行車工況／充電／AP／警示一條條自動落線）。
        ⚠ §184（2026-10-22）用家直令「全面刪除 g force 效果」⇒ 本 tab 原初嘅 G 值鏡像
        面板（逐字抄 `src/AeroGyro.cpp updateTelemetry()`）連同固件模組一齊拆走。
      ② 「星系雷達」— BleGalaxyRadar 嘅 ~BLE 命令面＋[BG] 取證视图（§151–§153）。
      ③ 「構建／燒錄」— env 由 platformio.ini 派生，背景線程跑 pio／esptool（GUI 唔凍死）；
        燒錄前置檢查照用家 memory 嘅四條紅線逐條落：四片齊先准燒（firmware 獨吞 0x0＝
        變磚案）、自動閂返自己 Sender 交還串口、lsof／pgrep 見第三者即拒（搶枱架案）、
        --no-compress 唔帶 -z（argparse 打架案）；成敗只判 exit code 唔准 grep 輸出
        （假 21/21 案）；每次 job 開頭落一格 git HEAD ⇒ 「燒出嚟嘅係邊份樹」有數得下。
      ④ 劇本包 12 條：行車工況 4（城市衝街停/高速巡航/山路連彎/泊車入位）＋
        P 檔 2（熄屏→喚醒→交棒／駐車位數・門・插槍）＋充電全流程＋AP 全程＋
        警示燈光 4（AEB/BSM/夜燈循環/胎壓突發）（§184 拆走姿態環 5 條）。
  * ⚠ 劇本引擎係**疊加語義**：每 tick 只寫劇本列明嘅欄入现有 tk 變數（其他欄持原值），
    再 push() 行 V1 唯一幀路徑 ⇒ 唔會喺工具度另砌幀路；用家隨時人手接手拉 bar，
    「幀解碼對帳」對劇本輸出同樣生效。

新增功能邊界（構造上答唔到嘅嘢，先講明，唔准當已證）：
  * ⚠ §184 起本工具**冇任何 G 視覺預測**：`src/AeroGyro.{cpp,h}` 已連檔刪走，固件 D 檔
    構造上冇 G 載體（旧 G-Force 球標亦已 §148 撤回）。accelLongitudinal/accelLateral
    兩欄照屬 raw76 協議欄位 ⇒ 注入照送、V1「幀解碼對帳」照計，但唔准再攞佢哋砌
    「板上應該見到乜」嘅判詞；要恢復 G 視覺＝新模組，唔係本檔可以答嘅事。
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
        # 唔開 Tk、唔開串口：斷言固件抄手對帳＋劇本值域，再委托 V1 selfcheck。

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
# §184（2026-10-22）用家直令「全面刪除 g force 效果」⇒ `src/AeroGyro.{cpp,h}` 連檔拆走，
#   本檔嗰份「逐字抄固件 `updateTelemetry()`」嘅整數鏡像、AG_* 常數抄手、NaviUI 推算兜底
#   餵方同 `ag_mirror_vs_firmware()` 對帳閘全部删晒：固件冇咗載體，留低抄手就係第二份
#   口徑，而對帳閘喺「檔冇咗」呢一刻必然假紅 ⇒ 唔准留低當歷史註解。
#   FB_G_TIC 照留：劇本包嘅 accelLongitudinal/Lateral 兩欄仍係 raw76 **協議欄位**
#   （÷30≈G 嘅顯示刻度），注入照送、解碼帳照計，但構造上已經冇 G 視覺載體。
# ============================================================================
FB_G_TIC = 30.0             # G → raw76 tic（÷30≈G，同固件解碼刻度同一条式）


# ============================================================================
# 跨模組色值零重疊閘（§168 硬閘机械化，§170 補帳）
# ----------------------------------------------------------------------------
# 兩粒 direct-fb 場作者（BG 雷達／CF 充電向心場）嘅 self-erase 判據都係
#   「`*px == 上幀呢度畫嘅色` 先擦」⇒ 兩張色表只要有**一格同值**，喺檔位交替／淡入淡出
#   重疊嘅窗口就會擦走別人啱啱畫咗嘅一筆（§152 條碼堆積同一類根因，唔係审美問題）。
#   呢條規則已經實際踩過兩手：§168 舊稿 0x0861 正好 == BG_LUT[UNKNOWN][3]、§170 規格書
#   0x47FF 正好 == 星場青表末格——兩手都靠目測先食到。
# ⚠ `src/ChargeEnergyField.h` 檔頭白纸黑字寫「由 tools/hud_simulator_v2.py 嘅 [CF] 色閘
#   逐格對帳，唔准靠目測」，而呢條閘本檔之前構造上唔存在 ⇒ 固件嗰邊嘅承諾唔係證據，
#   本批把佢補做返一条真閘（照 V1 `led_mirror_vs_firmware()` 同一口徑：註解紀律收做
#   `--selfcheck` 硬閘）。
# ⚠ 正則只收**具名色表**（`s_lut_*`／`BG_LUT*` 陣式 ＋ `*_COLOR*` #define）：呢兩粒模組嘅檔同時
#   住埋 BLE company ID（0x004C…）、NimBLE UUID（0xFE95…）、xorshift 種子（0x9E3779B9）
#   呢類唔係色嘅字面量，淨掃「檔內全部 0xNNNN」會砌出假重疊；`(?![0-9A-Fa-f])` 又係
#   必需——否則 0xFFFFFFFF 會俾人當佢含 0xFFFF（= BG 激發白）而報錯。
# ⚠ 覆蓋格數要一齊畀 selfcheck 釘下限＋表名改冇人要講：正則失效 ⇒「零重疊」會構造性
#   假 OK（照 §158「讀取證面前先設護欄」口徑）。
# ⚠ §184：CS／AG 兩家嘅「表同值豁免」連同模組一齊刪走 ⇒ `PALETTE_INTRA_CHECKED` 得返
#   BG／CF，兩張表嘅檔頭宣稱（互唔同值）机械化照留，唔准留豁免。
# ============================================================================
FW_COLOR_ARRAY_RE = re.compile(
    r'\b((?:s_lut_\w+|BG_LUT\w*))\b\s*(?:\[[^\]]*\])*\s*=\s*\{(.*?)\};', re.S)
FW_COLOR_DEFINE_RE = re.compile(
    r'^\s*#\s*define\s+((?:BG|CF)_[A-Z0-9_]*COLOR[A-Z0-9_]*)\s+\(?\s*(0x[0-9A-Fa-f]{4})'
    r'\s*\)?\s*(?://.*)?$',
    re.M)
FW_HEX16_RE = re.compile(r'0x([0-9A-Fa-f]{4})(?![0-9A-Fa-f])')

# 模組 -> 要掃嘅 src 檔（新增一場就要喺呢度加檔名；表名本身靠正則食，唔抄死）
FIELD_PALETTE_SRC = {
    "BG": ("BleGalaxyRadar.cpp", "BleGalaxyRadar.h"),
    "CF": ("ChargeEnergyField.cpp", "ChargeEnergyField.h"),
}
# 需要「表同表都唔准同值」嘅模組（無表號憑證 ⇒ 只認色）：BG 結清食 (brand, level,
#   excite) 重算、CF 食 (table, li) 但跨表同值照樣撞 ⇒ 兩邊都校（宣稱寫咗就要有閘，
#   唔准當审美註解）。
PALETTE_INTRA_CHECKED = ("BG", "CF")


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


def clampi(v, lo, hi):
    return lo if v < lo else (hi if v > hi else v)

# ============================================================================
# 時序劇本（食「變化率」先至逼得到跟手；靜態滑桿永遠觸發唔到）
#   每段劇本 = (名稱, 時長秒, fn(p)→{欄位: 顯示單位值})；p∈[0,1] 線性进度。
#   ⚠ 值一律用「面板顯示單位」（accel 兩粒 slider 顯示單位＝raw8，FIELD_GAIN 冇入名）
#     ⇒ 引擎寫返入 tk 變數，collect()/pack_frame() 照 V1 唯一路徑落線。
#   ⚠ §184：姿態環連檔拆走 ⇒ 劇本得返**欄位序列**嘅職責（車速／舵角／檔位／充電／警示
#     等 HUD 元素）。accelLongitudinal/Lateral 兩欄照送但構造上冇 G 載體，唔准再當
#     「鏡像輸入」計判詞；要 G 視覺就唔係本檔可以答嘅事。
# ============================================================================
def _ticks(g):
    """G → raw8 刻度（÷30≈G 反推）；鉗入 int8 欄位物理範圍。
    ⚠ §184 起呢個換算只服務「raw76 欄位注入」，唔再對應任何板上 G 視覺。"""
    return clampi(int(round(g * FB_G_TIC)), -128, 127)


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


# ---- 劇本包 ①行車工況（長時連環，HUD 全部元素一齊食；§184 起冇 G 載體）----
SCENARIOS = [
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
    #     退場段 3 s 係「切返 P 後俾板収完尾」嘅觀察窗（§184 起姿態環淡出常數已唔喺固件，
    #     唔准再由任何模組常數派生呢格數；改呢格要連上面嘅 23.0 一齊改，兩邊唔准分岔）。
    #   ⚠ 板上「P 切 D 要等幾耐」要分段歸因（政策／喚醒安全網／交棒淡入／鏈路積壓），
    #     GUI 呢條只能證「欄位序列有冇推到」，毫秒賬一律睺串口 ⇒ 判詞請跑 `p_gear_demo`。
    ("泊車|P 熄屏→喚醒→交棒 D", 23.0, phases([
        (4.0, {"gear": "P", "uiSpeed": 0, "displayOn": 1, "accelLongitudinal": 0}),
        (9.0, {"displayOn": 0}),        # raw76 bit64=0 ⇒ 告別圖 ⇒ 落熄屏指令
        (4.0, {"displayOn": 1}),        # 喚醒：板上量 `[DISP] ON bright=... wake=`
        (3.0, {"gear": "D", "uiSpeed": 40, "accelLongitudinal": _ticks(0.13)}),
        (3.0, {"gear": "P", "uiSpeed": 0, "accelLongitudinal": 0}),
    ])),
    # ---- ②P 檔駐車（§185／§185b 電量版面嘅目視格）：SOC 8→9→10→99→100 逐格停，
    #   專登跨「1→2 位」「2→3 位」門檻（§185 ⑦ 未收口嗰格：置中位移／100% 最闊）；
    #   然後 FL→FR→尾箱門弧逐隻開關；插槍 chargeStatus 2/3 ⇒ P 隱藏、電量單獨置中，
    #   拔槍 chargeStatus 0 ⇒ P 返場。⚠ 每段明寫 doorStatus*／chargeStatus／$sim_kw，
    #   唔靠疊加語義食上一條劇本嘅殘值（上一條可以係充電 4／開住門）。
    ("泊車|P 檔駐車", 27.0, phases([
        (2.0, {"gear": "P", "uiSpeed": 0, "displayOn": 1, "chargeStatus": 0,
               "uSOE": 64, "uiRange": 380, "$sim_kw": 0.0,
               "doorStatusFL": False, "doorStatusFR": False,
               "doorStatusRL": False, "doorStatusRR": False,
               "doorStatusFrunk": False, "doorStatusTrunk": False}),
        (2.0, {"uSOE": 8, "uiRange": 40}),
        (2.0, {"uSOE": 9, "uiRange": 45}),
        (2.0, {"uSOE": 10, "uiRange": 50}),
        (2.0, {"uSOE": 99, "uiRange": 420}),
        (2.0, {"uSOE": 100, "uiRange": 430}),
        (2.0, {"uSOE": 64, "uiRange": 380, "doorStatusFL": True}),
        (2.0, {"doorStatusFL": False, "doorStatusFR": True}),
        (2.0, {"doorStatusFR": False, "doorStatusTrunk": True}),
        (2.0, {"doorStatusTrunk": False, "chargeStatus": 2}),
        (4.0, {"chargeStatus": 3, "$sim_kw": 7.5, "uSOE": 65}),
        (3.0, {"chargeStatus": 0, "$sim_kw": 0.0, "uSOE": 64}),
    ])),
    # ---- ③充電全流程（$sim_kw 特鑰入 sim_kw_var ⇒ poll_stat 每 500 ms 交 Sender）----
    ("充電|全流程", 24.0, phases([
        (1.0, {"gear": "P", "uiSpeed": 0, "chargeStatus": 0, "$sim_kw": 0.0}),
        (2.0, {"chargeStatus": 2}),                      # ABOUT_TO：插槍
        (2.0, {"chargeStatus": 3, "$sim_kw": 7.5,        # CHARGING：彗星環起
               "uSOE": 20, "chargeHoursRemaining": 240}),
        (12.0, {"uSOE": (20, 75), "chargeHoursRemaining": (240, 90)}),
        (4.0, {"uSOE": (75, 90), "chargeHoursRemaining": (90, 10)}),
        (3.0, {"chargeStatus": 4, "$sim_kw": 0.0}),      # 充滿
    ])),
    # ---- ④AP 全程 ----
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
    # ---- ⑤警示／燈光包 ----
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
        sce = ttk.Frame(self.nb); self.nb.add(sce, text="時序劇本")
        bgtab = ttk.Frame(self.nb); self.nb.add(bgtab, text="星系雷達")
        bftab = ttk.Frame(self.nb); self.nb.add(bftab, text="構建／燒錄")
        self._build_scenario_tab(sce)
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

        gf = self._group(right, "G-Force（raw8，÷30≈G）—§184 起純 raw76 欄位，冇 G 載體")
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

    # ---------------- tab ①：時序劇本（欄位序列引擎）----------------
    def _build_scenario_tab(self, f):
        ttk.Label(f, foreground="#555", justify="left", text=(
            "劇本引擎每 tick 只寫「劇本列明嘅欄」入现有控件（行車動態／充電／AP 等 tab），\n"
            "其餘控件持原值；再經 V1 唯一幀路徑落線 ⇒ 幀解碼對帳照食；掣「停」之後人手接手。\n"
            "⚠ §184（2026-10-22）用家直令「全面刪除 g force 效果」⇒ 本 tab 嘅 G 值鏡像面板連同\n"
            "   `src/AeroGyro.{cpp,h}` 一齊拆走，得返**欄位序列引擎**（車速／舵角／檔位／充電／警示）；\n"
            "   accel 兩欄照係 raw76 協議欄位，但構造上冇任何 G 視覺載體。\n"
            "   判詞一律睺板上取證行（[FRAMESTAT]／[BG]／[CF]），唔准拿工具預測當「板已咁畫」。"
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

    def sc_start(self):
        self.sc_stop()
        name, dur, fn = SCENARIOS[self.sc_cb.current()]
        self._sc = {"name": name, "dur": dur, "fn": fn,
                    "t0": time.monotonic(), "done": False}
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
        p = (now - sc["t0"]) / sc["dur"]
        if p >= 1.0:
            if self.sc_loop_var.get():
                sc["t0"] = now
                p = 0.0
            else:
                vals = sc["fn"](1.0)
                self._sc_apply(vals)
                self.sc_stop()
                self.sc_lbl.configure(text="跑完（控件留返最後值）", foreground="#07a")
                return
        self._sc_apply(sc["fn"](min(1.0, p)))
        self._arm(50, self._sc_tick, "_sc_tick")

    def _sc_apply(self, vals):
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
        self._sc_apply(dict(BG_PRESET_FIELDS))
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
        # 揀中環境嘅旗標摘要直接講喺 status 行（邊條 env 開咗 HUD_BLEGALAXY／HUD_CHARGE_FIELD
        #   一眼看到；§184 起 HUD_AERO_GYRO 連檔冇咗，任何 env 都唔應該再出現呢粒旗）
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

    # 0b) 跨模組色值零重疊（self-erase 硬閘，唔係审美）：兩粒 direct-fb 場靠「色對得上」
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
        print("[v2] 註：CF 色表讀唔到 ⇒ 本輪只校 BG 一粒（ChargeEnergyField 未落地或已改名）")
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
    # 9e) §179一批 口徑跟手：V2 三條 Tk 輪詢鏈（`_sc_tick`／`_bf_poll`／`_bg_poll`／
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
    missing = [n for n in ("_sc_tick", "_bf_poll", "_bg_poll")
               if not any(n in l for l in arm_lines)]
    # 排程位要**恰好** 3 格＝三條鏈各自嘅 re-arm（§184 拆走 AG 心跳，連起手嗰格一齊減）。加一條鏈就要同時改呢格，唔准默默
    #   （跌穿即代表有人刪咗某條鏈嘅 re-arm ⇒ 嗰條鏈行完一拍就永久靜默）。
    check("§179 V2 輪詢鏈 re-arm 全部經 _arm()（冇直接 root.after）",
          not direct_after and not missing and len(arm_lines) == 3,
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
    check("-blegalaxy 帶 HUD_BLEGALAXY=1",
          "-DHUD_BLEGALAXY=1" in by.get("esp32-s3-devkitc-1-blegalaxy", {}).get("flags", []))
    base_flags = by.get("esp32-s3-devkitc-1", {}).get("flags", [])
    check("base 唔帶雷達旗",
          "-DHUD_BLEGALAXY=1" not in base_flags,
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
