#!/usr/bin/env python3
r"""LED 燈帶 BLE 調試台（Zengge / IOTBT 族）——六模組重寫版。

用法（brew python，要 bleak＋Tk）：
    /opt/homebrew/bin/python3 -u tools/led_fx_console.py
    /opt/homebrew/bin/python3 -u tools/led_fx_console.py --check   # 協議閘
    /opt/homebrew/bin/python3 -u tools/led_fx_console.py --smoke   # 唔彈窗，淨驗 widget 接線

介面六模組（左欄由上而下，右欄係狀態＋日誌）：
    ① 設備掃描／連線管理    ② 傳輸層與協議配置    ③ 靜態色與全局控制
    ④ 分段動畫引擎          ⑤ 原生命令沙盒        ⑥ 雙向日誌與狀態回報

預設值點解係咁（呢檔所有 default 都照呢張表，唔照外來文檔）：
  已證（全部由**設備自己嘅位元**量出嚟，唔係抄 doc）：
    • 信封：設備上行係 v0／8 粒 header／frag=0x8000／byte6=len+1 ⇒ 我哋 `wrap()` 有外部佐證。
    • 板上自報：`EA 81`（cmdId 0x16，27 B payload）＋廣告帶**同一份**狀態塊
      （`adv[i] == p[i+3]`，i=6..23，兩條同刻樣本 18/18 粒逐粒相同）⇒ 唔連線都读到燈珠數＋現色。
    • 燈珠總數喺 p[17-18]：枱架嗰條 180、用家嗰條 140 ⇒ 兩個獨立來源同一對位。
    • 上行為**冇 checksum**：7 條內容唔同嘅幀，尾粒恆 0x02（checksum 會跟內容郁）。
  已否證（唔准寫進代碼行為，只留掣俾人自己再測）：
    • 「控制器 RX buffer 得 64–72 B ⇒ 76 B 必須拆兩包」：`/tmp/led_fx_console_run1.log` 有
      **88 B 單包 × 92 次成功寫**，斷鏈卻發生喺 **73 B** ⇒ 決定斷唔斷係**持續寫入速率**，
      唔係單包大細。⇒ 分片照做，但預設**人手閘**（自動檔位只喺你親手擰閾值之後生效）。
    • 「廣告 [3]＝bleVersion／[4-9]＝真實 MAC／[10-11]＝productId」：[4-9] 嗰段同固件報嘅
      真實 MAC 零重疊，而 [6..23] 逐粒等於狀態塊 ⇒ 舊 map 只當書記，唔准引用。
    • 「p[7]=0x24 係卡住嘅動態模式」：兩條廣告之間呢粒見過 24→25，而且 `adv[4-5]` 同
      `p[7-8]` 喺第二組**唔對** ⇒ 錨前嗰兩粒未證係同一欄位。
  未證（全部留掣、留 log，唔准當已收口）：
    • 設備食 v0 定 v1，抑或兩套都食 ⇒ ⑤ 嗰格 `0x74 全帶同色` 係最乾淨嘅 A/B 探針。
    • 官方多片編法（`frag_v0/v1`）呢部機識唔識——編法逐行照抄 app encoder，但板上一試都未試過。
    • 段數 20 vs 19（`SEG_HW`／`SEG_FW`）：140÷20＝7 粒/段 係用家硬件口徑，我哋冇第二條樣本。
    • `E1 03` 本身：反編譯 ZENGGE 1.5.7 話官方 app **冇一條 `E1 03` 色命令**（0xE1 只喺
      `3A E1 00…` 配對子命令）⇒ n 階梯而家係「我哋呢個形頭有冇人識」嘅探針，真正色路徑改行
      `0xA0`／`0x74`。
    • `EA 81` 查詢（0xEA 0x81）會唔會有人答。
  我哋呢邊嘅帳（2026-10-20 實測，唔准推俾燈帶）：
    • **幀要喺 GUI 線程砌好先交落 BLE 線程**。舊写法把 builder lambda 交俾 event loop 先執行，
      而啲 lambda 食緊 tk var（`tail`／`cc`／`level`）⇒ 跨線程叫 Tcl，實測擲
      `RuntimeError: main thread is not in main loop`，同一批送幀嘅 submit→完成 仲會拖到
      中位 **0.41 s**／最差 **0.62 s**。改成 `send()` 喺呼叫者線程砌幀之後：18 次送幀 max **0.003 s**，
      event loop 心跳 50 ms 目標實測 max **0.052 s**（即係冇釘）⇒ 呢個係「撳咗冇反應／動畫甩步伐」
      嘅其中一條真因，屬我哋呢邊。
    • ④ 每幀會落 `幀距=…ms(抖 N)`、統計行都有 ⇒ 判詞之前先睇呢粒；抖動計數食嘅係
      「實測 > 目標×2＋30 ms」，屬我哋呢邊就唔好記落燈帶帳上。
紀律：判詞一律用家目視，一格一停；byte 位移只准由**同 seq／同長度嘅配對樣本**量出嚟。
"""
import asyncio
import colorsys
import sys
import threading
import time
import tkinter as tk
from pathlib import Path
from tkinter import ttk

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hud_simulator as hs
from bleak import BleakClient, BleakScanner

# --- 常量 ---------------------------------------------------------------------
WRITE_UUID = "0000FF01-0000-1000-8000-00805F9B34FB"
NOTIFY_UUID = "0000FF02-0000-1000-8000-00805F9B34FB"

LOG_PATH = Path("/tmp/led_fx_console.log")
RX_PATH = Path("/tmp/led_fx_rx.txt")          # 斷線／退出時嘅 rx raw 留底（跨樣本 diff 嘅本錢）
EXPORT_PATH = Path("/tmp/led_fx_console.export.log")

SEG_HW = 20                                 # 用家 2026-10-19 硬件口徑：140 燈珠 ÷ 7 粒/段
SEG_FW = (hs.ZENGGE_MAX_PAYLOAD - 7) // 3   # 19 ＝我哋由容量反推嘅 guess，唔係板上口徑
# n 階梯係探針：n=1 有 docs §4.2 四條實例背書，n=2 冇任何已證樣本 ⇒ 1→2 由啱變錯＝多段
# header 欄位錯；1→2→4 都啱、到 19/24 先錯＝大幀冇落地。故 2 必須係獨立檔位。
SEG_CHOICES = [1, 2, 4, 8, SEG_FW, SEG_HW, 24, 37, 70]

EVERY_MIN = 0.02           # 每幀保底 20 ms：防止 sleep(0) 打爆 BLE 佇列
# 實測斷鏈發生喺 ~5.6–6.5 條/秒嘅**持續寫入**（同單包大細冇關）⇒ 超過呢個速率就提醒。
RATE_WARN = 5.0
FRAG_TH_DEFAULT = 64       # 外來文檔嗰個 64 B 閾值：留做**可擰嘅實驗檔位**，唔做預設行為

NAMED = [("紅", 0x00), ("橙", 0x0A), ("黃", 0x1E), ("綠", 0x3C),
         ("青", 0x5A), ("藍", 0x78), ("紫", 0x96), ("桃紅", 0xAA), ("白(s=0)", None)]

# 四色鋪段用（E1 03）：白＝sat=0 ⇒ 同時係「s=0 死值」同「段序／方向」兩條未收口帳嘅取樣點
PALETTE = [(0x00, 100, 100), (0x3C, 100, 100), (0x78, 100, 100), (0x00, 0, 100)]

# 官方形色板（0xA0／0x74 全部食純 RGB，HSV 轉換放喺手機：i4.java:195-196）
RGB_PALETTE = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)]

OFF_FILLS = [("黑 (0,0,0)", (0, 0, 0)), ("s=100,v=0 (0,100,0)", (0, 100, 0)),
             ("極暗 (0,100,1)", (0, 100, 1))]

SCAN_PREFIXES = ("IOTBT", "ZF", "ZENGGE")


# =============================================================== ① 傳輸層信封
def wrap(seq, payload, ver=0):
    """Zengge/IOTBT transport 單包。ver=0＝8 粒 header（本枱架一直用開、亦即設備自己
    上行用開嗰種）；ver=1＝9 粒（byte6-7 做 BE16「長度+1」、cmdId 落 byte8）。
    v0 嘅 byte6 係單字節 (n+1) ⇒ n>254 會溢位。
    """
    n = len(payload)
    if ver == 1:
        return bytes([0x01, seq & 0xFF, 0x80, 0x00,
                      (n >> 8) & 0xFF, n & 0xFF,
                      ((n + 1) >> 8) & 0xFF, (n + 1) & 0xFF,
                      hs.ZENGGE_MARKER]) + payload
    if n > 254:
        # 寧願拋都係唔好鉗：v0 byte6 係單字節「長度+1」，鉗落 255 就係送一條長度欄講假數
        # 嘅幀（設備收唔齊、簿記當送咗），判詞會將佢讀做「渲染壞咗」。
        raise ValueError(f"v0 單包 payload {n} B > 254 ⇒ 要用分片，或者轉 v1")
    return bytes([0x00, seq & 0xFF, 0x80, 0x00,
                  (n >> 8) & 0xFF, n & 0xFF,
                  n + 1, hs.ZENGGE_MARKER]) + payload


def frag_v0(seq, payload, cmd_id=hs.ZENGGE_MARKER, cap=255):
    """官方 v0 多片編法（逐行照抄 LowerTransportLayerEncoder.generator:36-79）。
    首片 8 粒 header（fragCtrl=0x0000、byte6=cap-7＝容量+1、有 cmdId），其後每一片
    **只有 5 粒** `[ctrl, seq, fragHi, fragLo, len]`——冇 total、冇 cmdId、長度欄單
    byte（set6Bytes:126-132）；**成個 message 全部片共用同一個 seq**（重組按 seq 認，
    逐片加一就變做逐條新 message）。片上限 min(mtu,255)（ZGHBWriteUtils:19-24）。
    ⚠ 呢套編法板上從未驗證過 ⇒ 送之前當做實驗，唔准當安全網自動幫人拆。"""
    ctrl = 0x40                     # bit6 segmented；protect/ack/version 位 app 全部傳 0
    first_room = cap - 8
    if len(payload) <= first_room:
        return [wrap(seq, payload)]
    total = len(payload)
    pkts = [bytes([ctrl, seq & 0xFF, 0x00, 0x00,
                   (total >> 8) & 0xFF, total & 0xFF,
                   (cap - 7) & 0xFF, cmd_id]) + payload[:first_room]]
    pos, idx = first_room, 1
    while pos < total:
        n = min(total - pos, cap - 5)
        frag = (0x8000 | idx) if pos + n >= total else idx
        pkts.append(bytes([ctrl, seq & 0xFF, (frag >> 8) & 0xFF, frag & 0xFF,
                           n & 0xFF]) + payload[pos:pos + n])
        pos += n
        idx += 1
    return pkts


def frag_v1(seq, payload, cmd_id=hs.ZENGGE_MARKER, cap=512):
    """官方 v1 多片（逐行照抄 generatorV1:81-124）：首片 **9 粒** header、其後每一片
    **6 粒** `[ctrl, seq, fragHi, fragLo, lenHi, lenLo]`（setSubHeader:157-164）；
    同樣全片同 seq、尾片 frag 帶 0x8000。片上限 min(mtu,512)。
    ctrl 比 v0 多一粒 version bits＝01 ⇒ 0x41。"""
    ctrl = 0x40 | 0x01
    first_room = cap - 9
    if len(payload) <= first_room:
        return [wrap(seq, payload, 1)]
    total = len(payload)
    pkts = [bytes([ctrl, seq & 0xFF, 0x00, 0x00,
                   (total >> 8) & 0xFF, total & 0xFF,
                   ((cap - 8) >> 8) & 0xFF, (cap - 8) & 0xFF,
                   cmd_id]) + payload[:first_room]]
    pos, idx = first_room, 1
    while pos < total:
        n = min(total - pos, cap - 6)
        frag = (0x8000 | idx) if pos + n >= total else idx
        pkts.append(bytes([ctrl, seq & 0xFF, (frag >> 8) & 0xFF, frag & 0xFF,
                           (n >> 8) & 0xFF, n & 0xFF]) + payload[pos:pos + n])
        pos += n
        idx += 1
    return pkts


def frag_reassemble(pkts):
    """照官方 decoder 口徑還原（v0／v1 兩套都識），用嚟證自己嘅分片編法唔係自 High。
    回傳 (payload, seq 集合, 有冇尾片旗)。"""
    out = bytearray()
    seqs, saw_last = set(), False
    for p in pkts:
        seqs.add(p[1])
        hdr = 9 if (p[0] & 0x03) == 1 else 8          # version bits 決定 header 長
        if not (p[0] & 0x40):                         # 冇分段旗 ⇒ 完整單包
            out += p[hdr:]
            continue
        frag = (p[2] << 8) | p[3]
        if frag & 0x8000:
            saw_last = True
        if frag == 0:                                 # 首片：成個 header
            out += p[hdr:]
        elif hdr == 9:
            out += p[6:6 + ((p[4] << 8) | p[5])]
        else:
            out += p[5:5 + p[4]]
    return bytes(out), seqs, saw_last


def pick_ver(switch, ble_version):
    """信封版本唯一規則（`StripLink.frag_ver` 同 selfcheck 共用呢份，唔准各抄一邊）：
    人手掣 v0／v1 直接蓋；auto ⇒ 照官方 `getWriteVersion(bleVersion) = >=8 ⇒ 1`
    （ZGHBWriteUtils.java:27-29）。⚠ 而家 `ble_version` 永遠係 None（廣告嗰段已證明係
    狀態塊、唔係 device info ⇒ 冇可信嘅 bleVersion 讀數）⇒ auto 實際落 v0，同設備自己
    嘅上行為（byte0=0x04 ⇒ version bits 00）一致；呢個一致係「兩條獨立樣本同形」，唔係
    「v1 已被否證」，所以掣照留，⑤ 嗰一格先算收口。"""
    if switch == "v0":
        return 0
    if switch == "v1":
        return 1
    return 1 if (ble_version or 0) >= 8 else 0


def frag_choice(payload_len, ver, mode, th):
    """分片決策（純函數，selfcheck 閘食佢；代碼行為只准經呢度，唔准各處 if 一次）。
    回傳 "single"／"frag"／"blocked"。
    • mode="off"：預設。v0 且 payload>254 ⇒ "blocked"（byte6 單字節會講假數）。
    • mode="auto"：單包**成-frame** 大細（payload＋header）> th ⇒ 拆。呢度用 frame 唔
      用 payload，因為「64 B 上限」嗰句講嘅係空中成包；兩者差 8/9 粒，判詞會錯。
    • mode="force"：一律拆（用嚟證「拆咗有冇分別」）。"""
    hdr = 9 if ver == 1 else 8
    if mode == "force":
        return "frag"
    if mode == "auto" and payload_len + hdr > th:
        return "frag"
    if ver == 0 and payload_len > 254:
        return "blocked"
    return "single"


# =============================================================== ② 命令 builder
def iotbt(seq, cmd, with_ck=False, ver=0):
    payload = bytes(cmd)
    if with_ck:
        payload += bytes([hs.zengge_checksum(payload)])
    return wrap(seq, payload, ver)


def e2_color(seq, cc, level, with_ck=False, ver=0):
    """0xE2 0x0B cc bb：cc＝量化色相 1-240（0＝白），bb＝0xE0|level（level 0-31）。"""
    return iotbt(seq, [0xE2, 0x0B, cc & 0xFF, 0xE0 | (level & 0x1F)], with_ck, ver)


def e0_effect(seq, fx, speed, bri, with_ck=False, ver=0):
    """0xE0 0x02 ff ss bb：設備內建動效 ff＝1-12、speed/bri＝1-100。"""
    return iotbt(seq, [0xE0, 0x02, fx & 0xFF, speed & 0xFF, bri & 0xFF], with_ck, ver)


def power71(seq, on, with_ck=False, ver=0):
    return iotbt(seq, [0x71, 0x23 if on else 0x24], with_ck, ver)


def power71_app(seq, on, tail=0x0F, ver=0):
    """官方電源形：`71 23/24 <tail> <ck>`（Protocol/b.java:665-680 M()）。
    三粒 caller（WidgetProvider:154、r5:977、u.java:33）一律 `M(z, false)` ⇒
    實際尾粒係 **0x0F**；0xF0 係同一粒嘅另一邊，含義未證，故留掣唔准當已收口。"""
    body = bytes([0x71, 0x23 if on else 0x24, tail & 0xFF])
    return wrap(seq, body + bytes([hs.zengge_checksum(body)]), ver)


def query_ea81(seq, with_ck=True, ver=0):
    """照外來文檔講法送 `EA 81` 當狀態查詢。⚠ 未證：我哋見過 `EA 81` 係**設備主動上報**，
    冇樣本證明佢識得人送呢條；送咗冇反應 ⇒ 判詞係「呢條冇答」，唔係「連線壞咗」。"""
    return iotbt(seq, [0xEA, 0x81], with_ck, ver)


def rgb31(seq, r, g, b, mode=0xF0, persist=0x0F, with_ck=True, ver=0):
    return iotbt(seq, [0x31, r & 0xFF, g & 0xFF, b & 0xFF, 0, 0, mode, persist], with_ck, ver)


def rgb74_payload(colors, with_ck=True):
    """官方 `0x74`：`74 + 20×[R,G,B] + ck`（Protocol/b.java:1308-1325 i0()）。
    冇段數欄、冇地址 ⇒ 一條 62 B payload（70/71 B frame）讲完全帶色，正正係「靜態色一段
    一段」呢條判詞最乾淨嘅對照組：如果 `0x74` 全帶一色，問題就喺我哋嗰兩條逐段路
    （E1 03／0xA0），唔係傳輸面。"""
    payload = bytearray([0x74])
    for i in range(20):
        r, g, b = colors[i] if i < len(colors) else (0, 0, 0)
        payload += bytes([r & 0xFF, g & 0xFF, b & 0xFF])
    if with_ck:
        payload.append(hs.zengge_checksum(payload))
    return bytes(payload)


def rgb74(seq, colors, with_ck=True, ver=0):
    return wrap(seq, rgb74_payload(colors, with_ck), ver)


def a0_segments_payload(segs, with_ck=True, index_base=1):
    """`0xA0 00 n [00 <idx> R G B 00 00 FF]×n [+ ck]`——官方 builder 嘅 **idx 由 1 數起**
    （Protocol/a.java:49-73：`for i2 = 1..n`）。index_base 留 0 係為咗同舊形做 A/B，
    唔准當「0 起」有外部依據（嗰個讀法嚟自我哋自己嗰份 doc）。"""
    payload = bytearray([0xA0, 0x00, len(segs) & 0xFF])
    for num, (r, g, b) in segs:
        payload += bytes([0x00, (num + index_base) & 0xFF,
                          r & 0xFF, g & 0xFF, b & 0xFF, 0x00, 0x00, 0xFF])
    if with_ck:
        payload.append(hs.zengge_checksum(payload))
    return bytes(payload)


def a0_segments(seq, segs, with_ck=True, index_base=1, ver=0):
    return wrap(seq, a0_segments_payload(segs, with_ck, index_base), ver)


def e1_03_payload(hsvs):
    """只返回 E1 03 嘅 payload + checksum，方便交俾 wrap 或分片。"""
    n = len(hsvs)
    payload = bytearray([0xE1, 0x03, 0x00, n & 0xFF, 0x00, 0x00, n & 0xFF])
    for h, s, v in hsvs:
        payload += bytes([h & 0xFF, s & 0xFF, v & 0xFF])
    payload.append(hs.zengge_checksum(payload))
    return bytes(payload)


def e1_03(seq, hsvs, ver=0):
    """E1 03 分段 HSV：`E1 03 00 n 00 00 n [HSV]×n ck`。
    ⚠ 反編譯講官方 app 冇呢條色命令 ⇒ 呢度留做「我哋呢個形頭有冇人識」嘅探針。"""
    return wrap(seq, e1_03_payload(hsvs), ver)


def hsv_to_rgb255(h_half_deg, s_pct, v_pct):
    """Zengge HSV（h: 0..180 ⇒ 度數＝h×2；s/v: 0..100）轉標準 RGB 0..255，俾 0xA0／0x74。"""
    if v_pct <= 0:
        return (0, 0, 0)
    r, g, b = colorsys.hsv_to_rgb((h_half_deg * 2.0) / 360.0, s_pct / 100.0, v_pct / 100.0)
    return (int(round(r * 255)), int(round(g * 255)), int(round(b * 255)))


def rgb255_to_hsv(r, g, b):
    """上面嗰條嘅反函數（同口徑：h 落 0..180 半度數）。黑位 h 無定義 ⇒ 歸 0，唔准當證據。"""
    hh, ss, vv = colorsys.rgb_to_hsv(r / 255.0, g / 255.0, b / 255.0)
    return (int(round(hh * 180.0)), int(round(ss * 100.0)), int(round(vv * 100.0)))


# ============================================================== ③ 解碼（外部樣本）
def env_decode(frame):
    """拆**設備嚟嘅**一條幀嘅 transport 信封（同 `wrap()` 同一套規則，反方向食返入面）。
    外部背書：用家 2026-10-19 擷取嘅 35 B 幀＋我哋 log 入面 6 條 35 B 幀，全部
    `type=HEX、version=00、seg=0、frag=0x8000、byte4-5=len(payload)、byte6=len+1` 逐粒自洽
    ⇒ 我哋嘅信封編法係由設備自己嘅上行為佐證，唔使再靠 doc 張表。"""
    if len(frame) < 8:
        return None
    b0 = frame[0]
    ver = b0 & 0x03
    hdr = 9 if ver == 1 else 8
    if len(frame) < hdr:
        return None
    ln = (frame[4] << 8) | frame[5]
    if ver == 1:
        cmd = frame[8]
        size_ok = (ln == len(frame) - hdr) and ((frame[6] << 8) | frame[7]) == ln + 1
    else:
        cmd = frame[7]
        size_ok = (ln == len(frame) - hdr) and frame[6] == ln + 1
    return {"ver": ver, "type": (b0 >> 2) & 3, "ack": (b0 >> 4) & 1,
            "protect": (b0 >> 5) & 1, "seg": (b0 >> 6) & 1, "retransmit": (b0 >> 7) & 1,
            "seq": frame[1], "frag": (frame[2] << 8) | frame[3], "len": ln,
            "byte6": frame[6], "cmd": cmd, "hdr": hdr,
            "payload": frame[hdr:], "size_ok": size_ok}


# 設備 `EA 81` 狀態回報（cmdId 0x16，27 B payload）。欄位全部來自 7 條同長樣本嘅
# **跨樣本 diff**（本枱架 6 條 180 燈珠版 ＋用家 1 條 140 燈珠版），唔係照 doc 抄：
#   恆定：EA 81|01|00 AD|0A|23|24|01|50|F0|.. .. ..|00|00|02|00 <count>|FF FF FF FF|?|00|00|02
#   變化：p[11..13]（跑動畫期間逐條變 ⇒ 現色三元組）、p[17-18]（180 vs 140）、p[23]（02 vs 01）
# ⚠ 尾粒 p[26] 喺 7 條內容唔同嘅幀入面**永遠係 0x02** ⇒ 佢唔係 checksum（checksum 會跟
#   內容郁）；同理「全幀 Σ≡0」呢條用家嗰條啱好中數嘅規則只係巧合，我哋 6 條全部唔中。
#   ⇒ 上行為冇 checksum；下行（我哋送）照 Java `b.b()` 用平總和，兩邊唔同帳，唔准混。
def state2_decode(payload):
    """`EA 81` 回報拆欄位 ⇒ {欄位名: 值}（名照上面嗰段跨樣本結論）。"""
    if len(payload) < 27:
        return None
    g = lambda a, b: payload[a:b + 1]
    return {"p2": g(2, 2)[0], "id": g(3, 4).hex(), "p5": g(5, 5)[0],
            "pw": g(6, 7).hex(), "p8": g(8, 8)[0], "bri?": g(9, 10).hex(),
            "hsv": tuple(g(11, 13)), "p14": g(14, 16).hex(),
            "count": (g(17, 18)[0] << 8) | g(17, 18)[1],
            "tail": g(19, 22).hex(), "mode?": g(23, 23)[0], "p24": g(24, 26).hex()}


# 廣告欄位拆表（口徑照官方 ZGHBDevice.newDevice/setDeviceInfo）。
# ZGHBDevice.java:101 硬閘 `bArr.length < 32`、:131 `bArr3.length != 29 ⇒ reject`；
# bleak 俾嘅 `manufacturer_data` 已切走 2 粒 company id ⇒ 同 app 嗰個陣差一粒位移，
# 邊個先係「29 粒嗰個陣」must be measured, not assumed ⇒ 兩種對齊都試，全部唔過就淨印 raw。
def _zg_family_ok(raw):
    if len(raw) < 3:
        return None
    v = ((raw[1] & 0xFF) << 8) | (raw[2] & 0xFF)
    if (0x5A20 <= v <= 0x5A2F or 0x5A53 <= v <= 0x5A5D
            or 0x5A60 <= v <= 0x5A8F):
        return v
    return None


def adv_decode_zengge(raw):
    """⚠ 舊 map（照 app `setDeviceInfo`）——**已被跨樣本推翻**：枱架嗰 29 粒廣告嘅
    [4-9]「MAC」＝`25:6e:50:f0:66:64`，同固件報嘅真實 MAC `08:65:f0:20:8c:d0` 零重疊，
    而 [6..23] 逐粒等於 `EA 81` 狀態回報嘅 p[9..26]（18 粒，連燈珠數 0x00B4 都照）。
    ⇒ 嗰段唔係 device info，係 live 狀態快照；呢個函數只留返做「舊 map 读出啲咩」嘅
    書記，唔准再用佢揀 v0/v1 或認機。"""
    fam = _zg_family_ok(raw)
    if fam is None or len(raw) < 14:
        return None
    return {"len": len(raw), "family": f"{fam:04X}", "sta": raw[0],
            "bleVersion": raw[3], "mac": ":".join(f"{b:02x}" for b in raw[4:10]),
            "productId": ((raw[10] & 0xFF) << 8) | (raw[11] & 0xFF),
            "fwVer": raw[12], "ledVersion": raw[13]}


# 廣告入面嘅狀態塊：adv[i] == EA81 回報 p[i+3]（i=6..23 ⇒ p=9..26，兩條同刻樣本逐粒核過）。
# 塊頭兩粒 50 F0 係錨；淨閘塊頭就夠，因為佢哋係「邊粒對邊粒」嘅實測位移，唔係猜。
ADV_STATE_ANCHOR = 6          # 50 F0 喺度 ⇒ 成塊由呢度起數


def adv_state(raw):
    """由廣告直接拆板上自報狀態（唔使連線！）：現色三元組＋燈珠總數。
    回傳 None ＝呢條廣告唔係帶狀態塊嘅形頭（唔准當讀到 0）。"""
    if len(raw) < ADV_STATE_ANCHOR + 18:
        return None
    if raw[ADV_STATE_ANCHOR:ADV_STATE_ANCHOR + 2] != bytes([0x50, 0xF0]):
        return None
    i = ADV_STATE_ANCHOR
    return {"hsv": tuple(raw[i + 2:i + 5]), "count": (raw[i + 8] << 8) | raw[i + 9],
            "block": raw[i:i + 18].hex(), "尾塊": raw[i + 10:i + 18].hex()}


def adv_candidates(manufacturer_data):
    """由 bleak 嘅 manufacturer_data 砌出兩種可能對齊（company 兩粒留／唔留）。"""
    out = []
    for cid, data in (manufacturer_data or {}).items():
        d = bytes(data)
        out.append((f"company={cid & 0xFF:02x}{cid >> 8:02x}+data",
                    bytes([cid & 0xFF, (cid >> 8) & 0xFF]) + d))
        out.append(("data-only", d))
    return out


# --- 外部樣本（閘用，唔准當測試數據随意改）------------------------------------
# 用家 2026-10-19 擷取、佢嗰條 140 燈珠帶嘅一條完整上行幀（35 B＝8 粒信封＋27 B `EA 81`）。
USER_FRAME_140_HEX = ("04698000001b1c16ea810100ad0a23240150f0006464"
                      "000002008cffffffff01000002")

# 我哋自己 log 揀出嘅**同刻對照**兩組：廣告（bleak key 0x5A00 ⇒ 公司兩粒 00 5A 起頭，
# 加完 27 粒 data＝29 粒）對埋同一時段收到嘅 `EA 81` payload。兩組都 18/18 粒逐粒相同。
# ⚠ 錨**之前**嗰兩粒（adv[4-5] vs p[7-8]）喺第二組唔啱：廣告 25 6e／回報 24 01
#   ⇒ 呢兩粒未證係同一欄位，而佢喺兩條廣告之間又見過 24→25 郁過。
ADV_PAIR_1 = (bytes.fromhex("005a8023240150f01e633c00000200b4ffffffff"
                            "020000020000000000"),
              bytes.fromhex("ea810100ad0a23240150f01e633c00000200b4ffffffff"
                            "02000002"))
ADV_PAIR_2 = (bytes.fromhex("005a8023256e50f066640a00000200b4ffffffff"
                            "020000020000000000"),
              bytes.fromhex("ea810100ad0a23240150f066640a00000200b4ffffffff"
                            "02000002"))


# =============================================================== ④ 協議閘
def protocol_selfcheck():
    hsvs = [(0x00, 100, 100), (0x3C, 100, 100), (0x78, 100, 100)]
    payload = bytes([0xE1, 0x03, 0x00, 3, 0x00, 0x00, 3])
    for h in hsvs:
        payload += bytes(h)
    big = a0_segments_payload([(i, (0, 0, 255)) for i in range(70)], True)
    pkts = frag_v0(9, big, cap=255)
    back, seqs, saw_last = frag_reassemble(pkts)
    pk1 = frag_v1(11, big, cap=512)
    back1, seqs1, last1 = frag_reassemble(pk1)
    try:
        wrap(0, big, 0)
        v0_overflow_rejected = False
    except ValueError:
        v0_overflow_rejected = True
    user = bytes.fromhex(USER_FRAME_140_HEX)
    u27 = env_decode(user)["payload"]
    return [
        ("envelope==固件 encodeFrame", e1_03(7, hsvs) == hs.zengge_encode_frame(7, payload)),
        ("0x71 ON==doc17 活例", power71(0, True).hex() == "000080000002030a7123"),
        ("0xE2 幀長 12 B", len(e2_color(0, 120, 31)) == 12),
        # docs §4.2 有四條 n=1 實例（紅/綠/藍/白），呢條係**我哋自己嗰份 doc**唯一有活例嘅形狀。
        # ⚠ 反編譯證實官方 app 冇 `E1 03` ⇒ 呢兩條閘只釘「我哋有冇照自己張表砌」，
        # 唔再係「設備識唔識」嘅證據；有人把每段字節數改做 4 或者 header 改序，呢度即刻紅。
        ("E1 03 n=1 紅==docs §4.2 活例",
         e1_03(2, [(0x00, 100, 100)]).hex()
         == "00028000000b0c0ae1030001000001006464ae"),
        ("E1 03 n=2 計數欄兩處都係 2",
         e1_03_payload([(0x00, 100, 100)] * 2)[:7]
         == bytes([0xE1, 0x03, 0x00, 2, 0x00, 0x00, 2])),
        # 以下三條有反編譯外部活例：形頭逐字节照 Java builder 釘死。
        ("0xA0 idx1 起==官方 Protocol/a.java:49-73",
         a0_segments(0, [(0, (0, 255, 0))], True, 1).hex()
         == "00008000000c0d0aa00001000100ff000000ffa0"),
        ("0x71 官方形==app M(z,false)（尾 0F＋ck）",
         power71_app(0, True).hex() == "000080000004050a71230fa3"),
        ("v0 分片重組==原 payload／全片同 seq／尾片旗喺度",
         back == big and len(seqs) == 1 and seqs == {9} and saw_last),
        ("v0 分片形態：首片 8 粒、其後 5 粒、每片 ≤ cap",
         len(pkts[0]) == 255 and pkts[0][2:4] == b"\x00\x00"
         and all(len(p) <= 255 and p[0] == 0x40 and p[4] == len(p) - 5 for p in pkts[1:])),
        ("0x74 全帶色幀 70 B（74+20×RGB+ck）", len(rgb74(0, RGB_PALETTE)) == 70),
        # --- 信封版本 v0/v1：閘只釘「我哋有冇照官方兩套 encoder 逐字节砌」，唔係「設備食
        #     邊套」嘅證據：設備食 v0 定 v1、抑或兩套都食，要靠 ⑤ 嗰一格目視收口。---
        ("v1 單包==官方 generatorV1 首片（byte0=01、9 粒 header、byte6-7=長+1 BE16、cmdId byte8）",
         wrap(0, bytes([0x71, 0x23, 0x0F, 0xA3]), 1).hex() == "01008000000400050a71230fa3"),
        ("v1 分片形態：首片 9 粒（byte6-7=cap-8）、其後 6 粒、每片 ≤512",
         len(pk1) == 2 and pk1[0][0] == 0x41 and pk1[0][8] == hs.ZENGGE_MARKER
         and pk1[0][6:8] == bytes([0x01, 0xF8]) and len(pk1[0]) == 512
         and all(p[0] == 0x41 and len(p) <= 512 and ((p[4] << 8) | p[5]) == len(p) - 6
                 for p in pk1[1:]) and (pk1[1][2] & 0x80) != 0),
        ("v1 分片重組==原 payload／全片同 seq／尾片旗喺度",
         back1 == big and seqs1 == {11} and last1),
        ("v0 單包 >254 B 會抛（唔准 min(255) 硬鉗出假長度欄）", v0_overflow_rejected),
        ("自動版本閘 bleVersion>=8⇒v1（照 ZGHBWriteUtils.java:27-29）",
         pick_ver("auto", 7) == 0 and pick_ver("auto", 8) == 1 and pick_ver("auto", 0x23) == 1
         and pick_ver("v0", 0x23) == 0 and pick_ver("v1", 6) == 1),
        # 廣告舊 map 閘：⚠ 呢個 map 已被推翻（見 `adv_decode_zengge()` 段註）⇒ 此閘只釘
        # 「舊 map 读出乜」嘅書記，唔准當板上事實；真正嘅廣告結論係下面嗰兩條跨樣本閘。
        ("廣告拆表（舊 map，書記）productId/bleVersion/MAC 對得上",
         adv_decode_zengge(bytes([0x11, 0x5A, 0x59, 0x06] + [0x08, 0x65, 0xF0, 0x20, 0x8C, 0xD0]
                                 + [0x00, 0xE1, 0x0F, 0x02] + [0] * 15)) ==
         {"len": 29, "family": "5A59", "sta": 17, "bleVersion": 6,
          "mac": "08:65:f0:20:8c:d0", "productId": 225, "fwVer": 15, "ledVersion": 2}),
        # --- 外部樣本閘（用家擷取嘅板上幀＋我哋 log 兩條同刻對照）：呢三條係本檔唯一由
        #     **設備自己嘅位元**釘住嘅信封／欄位帳。任何一條紅＝我哋送落去嘅信封同設備
        #     食嘅形頭唔一樣。---
        ("用家 35 B 幀 env_decode⇒v0/type=HEX/frag=0x8000/len=27/byte6=28/cmd=0x16/長度自洽",
         (lambda e: e and e["ver"] == 0 and e["type"] == 1 and e["seg"] == 0
          and e["ack"] == 0 and e["frag"] == 0x8000 and e["len"] == 27
          and e["byte6"] == 28 and e["cmd"] == 0x16 and e["hdr"] == 8
          and e["size_ok"] and e["payload"][:2] == b"\xea\x81")(env_decode(user))),
        ("用家條幀 state2_decode⇒140 粒／hsv=(0,100,100) 紅／尾 FF×4＋01 00 00 02",
         (lambda s: s and s["count"] == 140 and s["hsv"] == (0x00, 100, 100)
          and s["tail"] == "ffffffff" and s["mode?"] == 0x01 and s["p24"] == "000002"
          and s["id"] == "00ad")(state2_decode(u27))),
        ("廣告[6..23] == EA81 回報 p[9..26]（兩條同刻樣本逐粒）＋adv_state 讀到 180 粒",
         ADV_PAIR_1[0][6:24] == ADV_PAIR_1[1][9:27]
         and ADV_PAIR_2[0][6:24] == ADV_PAIR_2[1][9:27]
         and adv_state(ADV_PAIR_1[0])["count"] == 180
         and adv_state(ADV_PAIR_1[0])["hsv"] == state2_decode(ADV_PAIR_1[1])["hsv"]
         and adv_state(ADV_PAIR_2[0])["hsv"] == state2_decode(ADV_PAIR_2[1])["hsv"]),
        ("adv_state 唔扮有數：冇 50 F0 錨／過短 ⇒ None",
         adv_state(bytes(24)) is None
         and adv_state(bytes([0] * 6) + bytes([0x50, 0xF1]) + bytes(16)) is None
         and adv_state((ADV_PAIR_1[0][:6] + bytes(4))[:12]) is None),
        # 分片決策閘：呢度釘嘅係「邊個決定」——64 B 嗰句已否證 ⇒ off 必須係預設、
        # 只有人手擰去 auto/force 先准拆；v0 255 B 一律唔准單包（假長度欄紅線）。
        ("分片決策：預設 off 唔拆、auto 用**成 frame** 大細判、force 一律拆",
         frag_choice(68, 0, "off", FRAG_TH_DEFAULT) == "single"
         and frag_choice(20, 0, "auto", FRAG_TH_DEFAULT) == "single"
         and frag_choice(68, 0, "auto", FRAG_TH_DEFAULT) == "frag"
         and frag_choice(56, 0, "auto", FRAG_TH_DEFAULT) == "single"
         and frag_choice(56, 1, "auto", FRAG_TH_DEFAULT) == "frag"
         and frag_choice(4, 0, "force", FRAG_TH_DEFAULT) == "frag"),
        ("分片決策：off 檔位都唔放行 v0 >254 B 單包（要嘛拆、要嘛 blocked）",
         frag_choice(255, 0, "off", FRAG_TH_DEFAULT) == "blocked"
         and frag_choice(255, 0, "auto", FRAG_TH_DEFAULT) == "frag"
         and frag_choice(255, 1, "off", FRAG_TH_DEFAULT) == "single"),
        ("HSV↔RGB 往返喺量化點上（h 半度口徑，0xA0／0x74 全帶 RGB 先至食得落）",
         all(rgb255_to_hsv(*hsv_to_rgb255(h, 100, 100))[0] == h
             for h in (0, 0x0A, 0x1E, 0x3C, 0x5A, 0x78, 0x96, 0xAA))),
    ]


# =============================================================== ⑤ BLE 工作線程
class StripLink(threading.Thread):
    """一條連線 held 住，所有效果靠開關即時開停；參數由 GUI 線程寫入（plain int），
    呢邊逐幀讀——最壞情況係一幀夾兩個值，唔會死鎖，亦唔准改成鎖（會喺拖桿時積 queue）。"""

    def __init__(self, log_fn):
        super().__init__(daemon=True, name="ledfx-ble")
        self.log = log_fn
        self.ready = threading.Event()
        self.client = None
        self._connecting = False
        self.state = "idle"                 # idle／scanning／connecting／connected／dropped
        self.seq = 0
        self._seq_lock = threading.Lock()   # GUI 線程同 BLE 線程都會派 seq
        self.tx = self.rx = self.tx_err = 0
        self.tx_bytes = 0
        self.write_mode = "req"             # req＝Write Request（有 ack）／cmd＝Write Command
        self.frag_mode = "off"              # off／auto／force（見 frag_choice()）
        self.frag_th = FRAG_TH_DEFAULT
        self.env_ver = "v0"                 # auto／v0／v1（見 pick_ver()）
        self.ble_version = None             # 冇可信來源：廣告嗰段係狀態塊唔係 device info
        self.checksum = False               # 原生命令尾粒 ck 開關（0xE2／0xE0／0x71…）
        self.index_base = 1                 # 0xA0 段地址起點：1＝官方 a.java:49-73，0＝舊形 A/B
        self.anim_proto = "e103"            # "e103"（HSV）／"a0"（逐段 RGB）
        self.hue, self.sat, self.val = 0x3C, 100, 100
        self.bri = 0x3F
        self.segs = SEG_HW                  # 板級預設 20 段（用家硬件口徑），唔係容量反推
        self.every = 0.06
        self.off_fill = (0, 0, 0)
        self.mtu = 0
        self._anim = False
        self._anim_name = ""
        self._anim_step = 0
        self.anim_ms = 0.0                  # 上一幀實測間距（同目標對照 ⇒ 分得開邊邊卡）
        self.anim_write_ms = 0.0            # 其中等寫入（ATT／板上）嘅一段
        self.anim_wait_ms = 0.0             # 其中等節拍（我哋排程）嘅一段
        self.anim_jit = 0                   # 超過目標 2 倍嘅幀數
        # 取證緩衝
        self.devices = []                   # 掃描結果（整批替換，GUI 靠 dev_rev 認）
        self.dev_rev = 0
        self.sel_addr = None
        self.sel_addr_first = True
        self.dev_hsv = None                 # 板上自報現色（廣告 or EA 81 回報都有）
        self.dev_count = None               # 板上自報燈珠總數（枱架 180／用家嗰條 140）
        self.last_state = None              # 最新一條 EA 81 拆完嘅欄位
        self.last_state_sig = None          # 簽名（唔變就唔落 log、唔刷新面板）
        self._raws = []                     # ≤12 條 rx raw ⇒ 斷線時落 /tmp 做跨樣本 diff

    # --- 線程骨架 ---
    def run(self):
        self.loop = asyncio.new_event_loop()
        asyncio.set_event_loop(self.loop)
        self.loop.call_soon(self.ready.set)
        self.loop.run_forever()

    def submit(self, coro):
        self.ready.wait(3)
        return asyncio.run_coroutine_threadsafe(coro, self.loop)

    def ui(self, coro, wait=0.0):
        f = self.submit(coro)
        if wait:
            try:
                f.result(timeout=wait)
            except Exception as e:
                self.log(f"[err] {e}")

    def next_seq(self):
        # seq 喺兩邊都會派：GUI 線程砌單包幀、BLE 線程砌分片 ⇒ 冇鎖就會撞同一個號
        with self._seq_lock:
            s = self.seq
            self.seq = (s + 1) & 0xFF
            return s

    # --- 版本／容量 ---
    def frag_ver(self):
        """而家生效嘅信封版本（規則本体喺 `pick_ver()`，呢度只餵自己嘅兩粒狀態）。"""
        return pick_ver(self.env_ver, self.ble_version)

    def frag_cap(self):
        """片上限 = min(ATT payload, 255／512)（ZGHBWriteUtils.java:19-24：v0 封 255、
        v1 封 512）。bleak 嘅 `mtu` 係 ATT MTU，實際寫入上限要再減 3 粒；app 自己嗰邊
        `getMtu()` 已係減過嘅值（`MTU = i - 4`），兩邊口徑唔同，呢度照 bleak 口徑換算。
        ⚠ 未連線時 `mtu=0`，呢度以 255 估 ⇒ 嗰時 cap 唔係板上嘅真實上限，唔准拿去做判詞。"""
        att = self.att_payload()
        return min(att or 255, 255 if self.frag_ver() == 0 else 512)

    def att_payload(self):
        return max(3, self.mtu - 3) if self.mtu else 0

    # --- 掃描（①）---
    async def _scan(self, seconds=8.0):
        """掃廣告 ⇒ 列表＋RSSI＋板上自報。燈帶一俾人連就停止廣播 ⇒ 呢格只喺未連線時有意義。"""
        prev_state = self.state
        self.state = "scanning"
        try:
            devs = await BleakScanner.discover(timeout=seconds, return_adv=True)
        except Exception as e:
            self.log(f"[scan] 失敗：{type(e).__name__}: {e}")
            self.state = prev_state
            return
        out = []
        for d, a in devs.values():
            name = (d.name or a.local_name or "")
            if not name.upper().startswith(SCAN_PREFIXES):
                continue
            md = getattr(a, "manufacturer_data", None) or {}
            st, old = None, None
            for _, raw in adv_candidates(md):
                st = st or adv_state(raw)
                old = old or adv_decode_zengge(raw)
            out.append({"dev": d, "addr": d.address, "name": name,
                        "rssi": getattr(a, "rssi", None),
                        "hsv": st["hsv"] if st else None,
                        "count": st["count"] if st else None,
                        "mfg": " ".join(f"{k:04X}:{bytes(v).hex()}" for k, v in md.items()),
                        "old": old})
            if st:
                self.dev_hsv, self.dev_count = st["hsv"], st["count"]
        out.sort(key=lambda r: -(r["rssi"] if r["rssi"] is not None else -999))
        self.devices = out                      # 整批換 reference：GUI 永遠食到完整一批
        self.dev_rev += 1
        if out and self.sel_addr_first:
            self.sel_addr = out[0]["addr"]
        self.state = "connected" if self.client else "idle"
        self.log(f"[scan] {len(out)} 粒 Zengge 族候選"
                 + ("｜一個都冇 ⇒ 燈帶俾人連住（大概率係 HUD）" if not out else ""))
        for r in out:
            got = (f"hsv={r['hsv']}（色相 {r['hsv'][0] * 2}°） 燈珠={r['count']}"
                   if r["hsv"] else "冇狀態塊錨（50 F0）")
            self.log(f"       {r['name']} {r['addr']} rssi={r['rssi']}｜板上自報⇒ {got}")

    def scan(self, seconds=8.0):
        self.ui(self._scan(seconds), wait=0)

    def read_adv(self, cb):
        """淨讀一次廣告，用板上自報狀態回調 GUI（讀唔到就 cb(None)，唔准扮有數）。
        ⚠ 唔好放落 BLE 工作線程：佢本身已經行緊一個 event loop，喺度 `asyncio.run()`
        會即刻擲 "cleanup closed event loop" ⇒ 成格永遠讀唔到，仲要誤判做「廣告冇帶狀態」。"""
        def work():
            try:
                devs = asyncio.run(BleakScanner.discover(timeout=8.0, return_adv=True))
            except Exception as e:
                self.log(f"[adv] 讀失敗：{type(e).__name__}: {e}")
                cb(None)
                return
            for d, a in devs.values():
                for _, raw in adv_candidates(getattr(a, "manufacturer_data", None) or {}):
                    st = adv_state(raw)
                    if st:
                        self.dev_hsv, self.dev_count = st["hsv"], st["count"]
                        self.log(f"[adv] 唔連線讀到板上自報⇒ hsv={st['hsv']} "
                                 f"燈珠數={st['count']} 塊={st['block']}")
                        cb(st)
                        return
            self.log("[adv] 冇讀到狀態塊（可能俾人連住，或者呢條廣告真係唔帶現況）")
            cb(None)
        threading.Thread(target=work, daemon=True, name="ledfx-adv").start()

    # --- 連線（①）---
    async def _connect(self):
        if self.client is not None or self._connecting:
            self.log("[link] 已連線／連線緊，唔使再連")
            return
        self._connecting = True
        self.state = "connecting"
        try:
            await self._connect_once()
        except Exception as e:
            self.log(f"[link] 連線擲錯：{type(e).__name__}: {e} ⇒ 未連線，唔好送幀")
            self.client = None
            self.state = "idle"
        finally:
            self._connecting = False

    async def _connect_once(self):
        target = None
        for r in self.devices:
            if r["addr"] == self.sel_addr:
                target = r["dev"]
                break
        if target is None:
            devs = await BleakScanner.discover(timeout=12.0, return_adv=True)
            for d, a in devs.values():
                if (d.name or a.local_name or "").upper().startswith(SCAN_PREFIXES):
                    target = d
                    self.log(f"[link] 未揀設備 ⇒ 自動揀 {d.name} {d.address}")
                    break
        if target is None:
            self.log("[link] 掃唔到 IOTBT ⇒ 俾人連住（大概率係 HUD），先 `~CFG` 放開燈帶")
            self.state = "idle"
            return
        self.log(f"[link] 連線目標 {getattr(target, 'name', '?')}"
                 f"（{getattr(target, 'address', '?')}）")
        client = BleakClient(target, disconnected_callback=self._on_disc)
        await client.connect()
        await client.start_notify(NOTIFY_UUID, self._on_notify)
        self.client = client
        self.state = "connected"
        self.mtu = await self._read_mtu(client)
        self.log(f"[link] 連線＋訂閱 OK｜mtu={self.mtu or '?'} ⇒ ATT 單包可寫 "
                 f"{self.att_payload() or '?'} B｜cap={self.frag_cap()} B")

    @staticmethod
    async def _read_mtu(client):
        """bleak 三套後端口徑唔同（macOS 俾 int、部分版本俾 Future）⇒ 逐個試，
        讀唔到就回 0（0＝未知，唔准當 23）。"""
        for attr in ("mtu_size", "mtu"):
            v = getattr(client, attr, None)
            if v is None:
                continue
            try:
                return int(v.result() if hasattr(v, "result") else v)
            except Exception:
                continue
        return 0

    def _on_disc(self, *_):
        self.log("[link] 設備斷線 ⇒ 動畫停止（設備側主動斷開；枱架見於 ~5.6–6.5 條/秒持續寫入）")
        self._anim_stop()
        self.client = None
        self.mtu = 0
        self.state = "dropped"
        self._log_rx_samples()

    async def _disconnect(self):
        self._anim_stop_now()
        if self.client is not None:
            try:
                await self.client.disconnect()
            except Exception as e:
                self.log(f"[link] 斷線報錯：{e}")
        self.client = None
        self.mtu = 0
        self.state = "idle"
        self.log("[link] 已斷線（燈帶返返去廣播 ⇒ 而家先掃到自報）")

    def connect(self):
        self.ui(self._connect(), wait=0)

    def disconnect(self):
        self.ui(self._disconnect(), wait=0)

    # --- 訂閱／解碼（⑥）---
    def _on_notify(self, _, data):
        self.rx += 1
        raw = bytes(data)
        e = env_decode(raw)
        if e is None:
            self.log(f"  << rx#{self.rx} 短幀／唔識嘅信封 raw={raw.hex()}")
            return
        if len(self._raws) < 12:
            # 跨樣本 diff 嘅本錢：全場 raw 留底（含非 EA81 嘅），先至分得開「恆定欄位」
            # 同「跟內容郁嘅欄位」——得一條幀就永遠分唔出邊粒係 checksum、邊粒係欄位。
            self._raws.append(raw.hex())
        if e["len"] != len(e["payload"]):
            self.log(f"  << rx#{self.rx} ⚠ 長度欄同實際唔夾（欄={e['len']} 實={len(e['payload'])}）"
                     f" raw={raw.hex()}")
        if e["ver"] != 0:
            self.log(f"  << rx#{self.rx} ⚠ 設備上行用咗 v{e['ver']} 信封"
                     f"（我哋一直當佢淨係 v0）raw={raw.hex()}")
        p = e["payload"]
        if p[:2] == bytes([0xEA, 0x81]):
            st = state2_decode(p)
            sig = (st["pw"], st["hsv"], st["count"], st["mode?"]) if st else ("短", p.hex())
            if st:
                self.last_state = st
                self.dev_hsv, self.dev_count = st["hsv"], st["count"]
            if sig != self.last_state_sig:   # 只有變先落 log：動畫期間 5-6 條/秒，全印就睇唔到嘢
                self.last_state_sig = sig
                if st:
                    self.log(f"  << rx#{self.rx} seq={e['seq']} 板上自報 pw={st['pw']} "
                             f"hsv={st['hsv']}（色相 {st['hsv'][0] * 2}°）燈珠數={st['count']} "
                             f"mode?={st['mode?']:02x} 尾={st['p24']}")
                else:
                    self.log(f"  << rx#{self.rx} ea_short={p.hex()}")
        elif self.rx <= 8:
            self.log(f"  << rx#{self.rx} cmd={e['cmd']:02x} seq={e['seq']} "
                     f"frag={e['frag']:04x} payload={p.hex()}")

    def _log_rx_samples(self):
        """斷線／退出前把留低嘅 rx raw 落檔：判詞係「睇一眼」，但 diff 係事後要重跑嘅帳。
        得一條幀分唔出邊粒係 checksum、邊粒係欄位——2026-10-19 嗰條「Σ≡0 好似補數 checksum」
        就係靠我哋 log 入面另外 6 條同長幀先否證得咗。"""
        if not self._raws:
            return
        try:
            RX_PATH.write_text("\n".join(self._raws) + "\n", encoding="utf-8")
            self.log(f"[rx] 留低 {len(self._raws)} 條 raw ⇒ {RX_PATH}（跨樣本 diff 靠呢檔）")
        except OSError as e:
            self.log(f"[rx] raw 檔寫唔入：{e}")

    # --- 發送（②）---
    async def _write(self, frame):
        if self.client is None:
            self.log("[tx] 未連線")
            return False
        if not frame:
            self.log("[tx] 空幀 ⇒ 編碼器拒咗")
            self.tx_err += 1
            return False
        att = self.att_payload()
        if att and len(frame) > att:
            self.log(f"[tx 越 MTU] {len(frame)} B > {att} ⇒ 唔送（② 改分片檔位或者減細段數）")
            self.tx_err += 1
            return False
        try:
            await self.client.write_gatt_char(WRITE_UUID, frame,
                                              response=(self.write_mode == "req"))
            self.tx += 1
            self.tx_bytes += len(frame)
            self.log(f"[tx {len(frame):3d}B mode={self.write_mode}] {frame.hex()}")
            return True
        except Exception as ex:
            self.tx_err += 1
            self.log(f"[tx err] {type(ex).__name__}: {ex}｜{len(frame)} B "
                     f"conn={getattr(self.client, 'is_connected', '?')} mode={self.write_mode}")
            return False

    async def _write_payload(self, payload, note=""):
        """信封＋分片檔位。決策一律經 `frag_choice()`（閘釘緊佢），呢度只落帳同執行：
        • off ＝預設（88 B 單包實測成功過，唔准自動幫人拆包遮咗真因）
        • auto ＝成 frame > 閾值先拆（閾值係你做實驗擰嘅，唔係板上事實）
        • force ＝一律拆
        • v0 且 payload>254 ⇒ 永遠唔准單包（byte6 單字節會講假數）。"""
        ver = self.frag_ver()
        why = frag_choice(len(payload), ver, self.frag_mode, self.frag_th)
        if why == "blocked":
            self.log(f"[tx 攔截] v0 單包 byte6 係 1-byte 長度欄，payload {len(payload)} B 會溢位"
                     f"⇒ 改 auto/force 分片，或者轉 v1；唔准靠 min(255) 硬鉗")
            self.tx_err += 1
            return False
        if why == "frag":
            mk = frag_v0 if ver == 0 else frag_v1
            pkts = mk(self.next_seq(), payload, cap=self.frag_cap())
            self.log(f"[frag] {self.frag_mode}（th={self.frag_th} B／cap={self.frag_cap()}）"
                     f"⇒ {len(payload)} B payload 拆 {len(pkts)} 包｜{note}")
            for p in pkts:
                if not await self._write(p):
                    return False
            return True
        return await self._write(wrap(self.next_seq(), payload, ver))

    def send(self, mk, note=""):
        """`mk(seq) -> frame`：已經砌好信封嘅幀（電源、沙盒 builder）。
        ⚠ 一定要喺**呼叫者（GUI）線程**砌：呢啲 lambda 食緊 tk var（`tail`／`cc`／`level`），
        擰落 BLE 線程先砌就係跨線程叫 Tcl ⇒ 實測擲 `RuntimeError: main thread is not in
        main loop`，喺板上就睇成「撳咗冇反應」，實際係我哋自己炸咗呢幀。"""
        try:
            frame = mk(self.next_seq())
        except Exception as e:
            self.log(f"[tx 砌幀失敗] {type(e).__name__}: {e}｜{note}")
            self.tx_err += 1
            return
        self.ui(self._write(frame), wait=0)

    def send_payload(self, payload, note=""):
        """`payload`（builder 出來嘅命令本體）⇒ 經信封＋分片檔位。"""
        self.ui(self._write_payload(payload, note), wait=0)

    def send_raw(self, data):
        """連信封都唔加，原字节落 FF01——用嚟驗「設備係咪只認我哋嗰個形頭」。"""
        self.ui(self._write(data), wait=0)

    # --- 動畫（④）---
    def start_anim(self, name):
        self._anim_stop_now()
        self._anim_name = name
        self._anim = True
        self._anim_step = 0
        self.submit(self._anim_loop(name))
        rate = 1.0 / max(EVERY_MIN, self.every)
        self.log(f"[anim] 開＝{name}｜proto={self.anim_proto} segs={self.segs} "
                 f"every={self.every * 1000:.0f}ms（≈{rate:.1f} 幀/秒）"
                 f" mode={self.write_mode} frag={self.frag_mode}"
                 + ("｜⚠ 已過枱架斷鏈嗰個速率帶（5.6–6.5 幀/秒）" if rate > RATE_WARN else ""))

    def stop_anim(self):
        if self._anim:
            self.log(f"[anim] 停＝{self._anim_name}")
        self._anim_stop_now()

    def _anim_stop(self):
        self.loop.call_soon_threadsafe(self._anim_stop_now)

    def _anim_stop_now(self):
        self._anim = False

    def _map_frames(self, name, n, k):
        """幀內容：一段一色嘅 HSV 表。段序＝我哋送落去嘅索引序，物理方向（邊粒係段 0）
        未證 ⇒ 判詞要報「紅對開邊一端」。"""
        off = tuple(self.off_fill)
        on = (self.hue, 100, 100)
        white = (0, 0, 100)
        if name == "rainbow":                          # 彩虹流水：成帶 360° 鋪滿，逐幀位移
            return [((k * 3 + i * 180 // n) % 180, 100, 100) for i in range(n)]
        if name == "wsweep":                           # 白色段左右夾擊：兩端向中間食
            return [white if (i < k or i >= n - k) else off for i in range(n)]
        if name == "chase":                            # 跑馬追逐：寬度 n/6 嘅窗繞圈
            w = max(1, n // 6)
            return [on if ((i - k) % n) < w else off for i in range(n)]
        hsvs = [off] * n                               # dot：一粒光點 ping-pong
        hsvs[k % n] = on
        return hsvs

    async def _anim_loop(self, name):
        step = 0
        target = max(EVERY_MIN, self.every)
        t_prev = time.perf_counter()
        t_warn = 0.0
        self.anim_ms = 0.0
        self.anim_jit = 0
        while self._anim and self.client is not None:
            n = max(1, self.segs)
            if name == "rainbow":
                k = step % 60
            elif n == 1:
                k = 0
            else:
                idx = list(range(n)) + list(range(n - 2, 0, -1))    # 頭尾唔重複落幀嘅 Ping-Pong
                k = idx[step % len(idx)]
            hsvs = self._map_frames(name, n, k)
            if self.anim_proto == "a0":
                payload = a0_segments_payload([(i, hsv_to_rgb255(h, s, v))
                                               for i, (h, s, v) in enumerate(hsvs)],
                                              with_ck=self.checksum,
                                              index_base=self.index_base)
            else:
                payload = e1_03_payload(hsvs)
            t_w0 = time.perf_counter()
            await self._write_payload(payload, note=name)
            self.anim_write_ms = (time.perf_counter() - t_w0) * 1000.0
            step += 1
            self._anim_step = step
            target = max(EVERY_MIN, self.every)
            t_s0 = time.perf_counter()
            await asyncio.sleep(target)
            # 幀距要拆兩段先至分得開責任：寫入段俾 ATT／板上拖 ⇒ 唔係我哋嘅帳；
            # 排程段超時 ⇒ 先至係 Mac 呢邊唔恒速（實測改跨線程砌幀之後 50 ms 目標 max 52 ms）。
            now = time.perf_counter()
            self.anim_wait_ms = (now - t_s0) * 1000.0
            dt = now - t_prev
            t_prev = now
            self.anim_ms = dt * 1000.0
            if dt > target * 2 + 0.03:
                self.anim_jit += 1
                if now - t_warn > 1.0:
                    t_warn = now
                    over = "寫入段" if self.anim_write_ms > target * 1000 else "排程段"
                    self.log(f"[anim 抖動] 呢幀實測 {dt * 1000:.0f} ms（目標 "
                             f"{target * 1000:.0f} ms）｜寫入 {self.anim_write_ms:.0f} ms／"
                             f"排程 {self.anim_wait_ms:.0f} ms ⇒ 超喺{over}｜累計 {self.anim_jit} 幀")


# =============================================================== ⑥ GUI
APP_TITLE = "LED 燈帶調試台（Zengge / IOTBT｜六模組版）"

STATE_COLOR = {"idle": "#9e9e9e", "scanning": "#ffc107", "connecting": "#ff9800",
               "connected": "#00e676", "dropped": "#ff1744"}
STATE_TEXT = {"idle": "未連線", "scanning": "掃緊廣告", "connecting": "連線緊",
              "connected": "已連線", "dropped": "意外斷線"}


class Console:
    def __init__(self, smoke=False):
        self.smoke = smoke
        self.root = tk.Tk()
        self.root.title(APP_TITLE)
        if smoke:
            self.root.withdraw()
        self._rotate_log()
        self._lines = []
        self._adv_result = None
        self._adv_wait = False
        self._syncing = False           # HSV↔RGB 雙向同步時擋住回圈
        self._dev_shown_rev = -1
        self._state_shown_sig = None
        self.link = StripLink(self.log)
        self.link.start()
        self._build()
        self._report_gates()
        self._push_transport()
        self._push_off()
        self.root.after(120, self._poll)
        self.root.protocol("WM_DELETE_WINDOW", self._quit)

    @staticmethod
    def _rotate_log():
        try:
            prev = LOG_PATH.with_name(LOG_PATH.stem + ".prev.log")
            if LOG_PATH.exists():
                LOG_PATH.replace(prev)
            LOG_PATH.write_text(f"=== 開檯 {time.strftime('%Y-%m-%d %H:%M:%S')} "
                                f"（上一次封存至 {prev.name}）===\n", encoding="utf-8")
        except OSError:
            pass

    def log(self, text):
        line = f"{time.strftime('%H:%M:%S')} {text}"
        self._lines.append(line)
        try:
            with LOG_PATH.open("a", encoding="utf-8") as fh:
                fh.write(line + "\n")
        except OSError:
            pass

    def _report_gates(self):
        gates = protocol_selfcheck()
        bad = [label for label, ok in gates if not ok]
        for label in bad:
            self.log(f"[閘] ✗ {label} ⇒ 協議層分叉，唔准送幀")
        self.log(f"[閘] {len(gates) - len(bad)}/{len(gates)} 條合格"
                 + ("" if not bad else "｜⚠ 有紅 ⇒ 先修閘，再談板上判詞"))

    # ---------------------------------------------------------- 版面
    def _build(self):
        pan = ttk.PanedWindow(self.root, orient="horizontal")
        pan.pack(fill="both", expand=True)
        left = ttk.Frame(pan)
        right = ttk.Frame(pan)
        pan.add(left, weight=48)
        pan.add(right, weight=52)
        self._g1_devices(left)
        self._g2_transport(left)
        self._g3_color(left)
        self._g4_anim(left)
        self._g5_sandbox(left)
        self._g6_monitor(right)

    def _row(self, parent, *items):
        f = ttk.Frame(parent)
        f.pack(fill="x", pady=1)
        for it in items:
            it.pack(side="left")
        return f

    def _slider(self, parent, label, var, lo, hi, cb=None, width=30, live=True):
        f = ttk.Frame(parent)
        f.pack(fill="x")
        lbl = ttk.Label(f, width=width, anchor="w")
        s = ttk.Scale(f, from_=lo, to=hi, variable=var,
                      command=lambda *_: self._moved(var, lbl, cb, live))
        lbl.config(text=f"{label}: {var.get()}")
        s.pack(side="left", fill="x", expand=True)
        lbl.pack(side="left", padx=6)
        return f

    def _moved(self, var, lbl, cb=None, live=True):
        lbl.config(text=f"{lbl['text'].split(':')[0]}: {round(var.get(), 2)}")
        self._sync()
        if cb:
            cb()
        # ④ 每幀間隔嗰粒滑桿唔准觸發送色：佢係節拍賬，唔係色彩賬
        if live and self.live.get() and not self.link._anim:
            self._color("拖動即送")

    # --- ① 設備掃描／連線管理 ---
    def _g1_devices(self, p):
        g = ttk.LabelFrame(p, text="① 設備掃描／連線管理", padding=6)
        g.pack(fill="x", padx=6, pady=4)
        self.conn_lamp = tk.Canvas(g, width=16, height=16, highlightthickness=0)
        self._lamp_id = self.conn_lamp.create_oval(2, 2, 14, 14,
                                                   fill=STATE_COLOR["idle"], outline="")
        self.conn_txt = tk.StringVar(value=STATE_TEXT["idle"])
        self.mtu_txt = tk.StringVar(value="mtu=—")
        self._row(g, self.conn_lamp, ttk.Label(g, textvariable=self.conn_txt, width=11),
                  ttk.Button(g, text="連線＋訂閱", width=10, command=self._conn),
                  ttk.Button(g, text="斷線", width=6, command=self._disc),
                  ttk.Button(g, text="重連", width=6, command=self._reconnect),
                  ttk.Label(g, textvariable=self.mtu_txt))
        self.scan_for = tk.IntVar(value=8)
        self.auto_first = tk.BooleanVar(value=True)
        self._row(g, ttk.Button(g, text="掃廣告（唔連線）", command=self._scan),
                  ttk.Label(g, text="掃描秒數"),
                  ttk.Spinbox(g, from_=3, to=20, width=4, textvariable=self.scan_for),
                  ttk.Checkbutton(g, text="自動揀 RSSI 最強嗰粒",
                                  variable=self.auto_first, command=self._sync))
        cols = ("name", "addr", "rssi", "count", "hsv")
        self.dev_tree = ttk.Treeview(g, columns=cols, show="headings", height=4)
        for c, txt, w in (("name", "廣告名稱", 88), ("addr", "位址（CoreBluetooth 隨機位址）", 196),
                          ("rssi", "RSSI", 44), ("count", "板上自報燈珠", 88),
                          ("hsv", "現色 hsv", 104)):
            self.dev_tree.heading(c, text=txt)
            self.dev_tree.column(c, width=w, anchor="w")
        self.dev_tree.pack(fill="x", pady=(4, 2))
        self.dev_tree.bind("<<TreeviewSelect>>", self._pick_dev)
        self.adv_line = tk.StringVar(value="板上自報：—（廣告一俾人連就收，要喺未連線時讀）")
        self._row(g, ttk.Button(g, text="睇板上自報（讀廣告，唔連線）", command=self._read_adv),
                  ttk.Label(g, textvariable=self.adv_line, wraplength=400, justify="left"))
        self.log("[g1] 口徑：`address` 係 CoreBluetooth 隨機位址，唔係燈帶真實 MAC"
                 "（真實 MAC 要靠板上 `~` 取證行）；廣告嗰段狀態塊先係板上自報。")

    # --- ② 傳輸層與協議配置 ---
    def _g2_transport(self, p):
        g = ttk.LabelFrame(p, text="② 傳輸層與協議配置", padding=6)
        g.pack(fill="x", padx=6, pady=4)
        self.mode = tk.StringVar(value="req")
        self.env = tk.StringVar(value="v0")
        self.frag = tk.StringVar(value="off")
        self.frag_th = tk.IntVar(value=FRAG_TH_DEFAULT)
        self.ck = tk.BooleanVar(value=False)
        self.idx0 = tk.BooleanVar(value=False)
        r1 = ttk.Frame(g)
        r1.pack(fill="x")
        ttk.Label(r1, text="寫入").pack(side="left")
        for txt, val in (("Request(有ack)", "req"), ("Command(冇ack)", "cmd")):
            ttk.Radiobutton(r1, text=txt, value=val, variable=self.mode,
                            command=self._push_transport).pack(side="left")
        r2 = ttk.Frame(g)
        r2.pack(fill="x")
        ttk.Label(r2, text="信封").pack(side="left")
        for txt, val in (("v0（8 粒 header，照設備上行）", "v0"),
                         ("v1（9 粒 header）", "v1"),
                         ("自動（bleVersion≥8⇒v1；而家無效⇒落 v0）", "auto")):
            ttk.Radiobutton(r2, text=txt, value=val, variable=self.env,
                            command=self._push_transport).pack(side="left")
        r3 = ttk.Frame(g)
        r3.pack(fill="x")
        ttk.Label(r3, text="分片").pack(side="left")
        for txt, val in (("唔拆（預設）", "off"), ("自動（成 frame>閾值先拆）", "auto"),
                         ("一律拆", "force")):
            ttk.Radiobutton(r3, text=txt, value=val, variable=self.frag,
                            command=self._push_transport).pack(side="left")
        ttk.Label(r3, text="閾值B").pack(side="left", padx=(6, 0))
        ttk.Spinbox(r3, from_=20, to=512, width=4, textvariable=self.frag_th,
                    command=self._push_transport).pack(side="left")
        r4 = ttk.Frame(g)
        r4.pack(fill="x")
        ttk.Checkbutton(r4, text="原生命令尾粒加 checksum（0xE2/0xE0/0x71/0xA0…）",
                        variable=self.ck, command=self._sync).pack(side="left")
        ttk.Checkbutton(r4, text="0xA0 段地址 0 起（唔掣＝官方 1 起）",
                        variable=self.idx0, command=self._sync).pack(side="left")
        self.log("[g2] 紀律：分片預設「唔拆」——實測 88 B 單包成功過 92 次，斷鏈發生喺 73 B，"
                 "即係話上限唔係 64；auto/force 俾你親手擰住做實驗，唔自動幫你拆"
                 "（自動拆包會永久遮咗「邊個先係真因」呢條帳）。")

    # --- ③ 靜態色與全局控制 ---
    def _g3_color(self, p):
        g = ttk.LabelFrame(p, text="③ 靜態色與全局控制（h 0..180 ⇒ 度數=×2）", padding=6)
        g.pack(fill="x", padx=6, pady=4)
        self.hue = tk.IntVar(value=0x3C)
        self.sat = tk.IntVar(value=100)
        self.val = tk.IntVar(value=100)
        self.bri = tk.IntVar(value=0x3F)
        self.r_r = tk.IntVar(value=0)
        self.r_g = tk.IntVar(value=255)
        self.r_b = tk.IntVar(value=0)
        self.live = tk.BooleanVar(value=False)
        self.live_cmd = tk.StringVar(value="3ba1")
        self.pwr_cmd = tk.StringVar(value="app")
        for lbl, var, lo, hi in (("hue", self.hue, 0, 180),
                                 ("sat", self.sat, 0, 100),
                                 ("val", self.val, 0, 100),
                                 ("bri（全局亮度）", self.bri, 0, 100),
                                 ("R", self.r_r, 0, 255),
                                 ("G", self.r_g, 0, 255),
                                 ("B", self.r_b, 0, 255)):
            is_rgb = lbl in ("R", "G", "B")
            self._slider(g, lbl, var, lo, hi,
                         cb=(lambda *_: self._rgb_to_hsv()) if is_rgb
                         else (lambda *_: self._hsv_to_rgb()))
        row = ttk.Frame(g)
        row.pack(fill="x", pady=(3, 0))
        for name, h in NAMED:
            ttk.Button(row, text=name, width=8,
                       command=lambda x=h: self._named(x)).pack(side="left", padx=1)
        row2 = ttk.Frame(g)
        row2.pack(fill="x", pady=(3, 0))
        ttk.Checkbutton(row2, text="拖動即送", variable=self.live).pack(side="left")
        ttk.Label(row2, text="送").pack(side="left", padx=(6, 0))
        for txt, val in (("3B A1", "3ba1"), ("0xE2", "e2"), ("0x74 全帶", "rgb74"),
                         ("0xA0 首段", "a0")):
            ttk.Radiobutton(row2, text=txt, value=val, variable=self.live_cmd,
                            command=self._sync).pack(side="left")
        ttk.Button(row2, text="即刻送一次", command=lambda: self._color("手送")).pack(side="left", padx=6)
        row3 = ttk.Frame(g)
        row3.pack(fill="x", pady=(3, 0))
        ttk.Label(row3, text="電源").pack(side="left")
        for txt, val in (("官方 0x71 23/24 0F", "app"), ("固件 3B 23/24", "3b")):
            ttk.Radiobutton(row3, text=txt, value=val, variable=self.pwr_cmd,
                            command=self._sync).pack(side="left")
        ttk.Button(row3, text="開燈", command=lambda: self._power(True)).pack(side="left", padx=(6, 1))
        ttk.Button(row3, text="熄燈", command=lambda: self._power(False)).pack(side="left")
        ttk.Button(row3, text="全帶 0x74 四色（信封 A/B 探針）",
                   command=self._rgb74).pack(side="left", padx=6)

    # --- ④ 分段動畫引擎 ---
    def _g4_anim(self, p):
        g = ttk.LabelFrame(p, text="④ 分段動畫引擎", padding=6)
        g.pack(fill="x", padx=6, pady=4)
        self.segs = tk.IntVar(value=SEG_HW)
        self.every = tk.DoubleVar(value=0.06)
        self.anim_proto = tk.StringVar(value="e103")
        self.offv = tk.IntVar(value=0)
        self.anim_on = tk.StringVar(value="")
        r = ttk.Frame(g)
        r.pack(fill="x")
        ttk.Label(r, text="段數").pack(side="left")
        for n in SEG_CHOICES:
            ttk.Radiobutton(r, text=str(n), value=n, variable=self.segs,
                            command=self._sync).pack(side="left")
        ttk.Spinbox(r, from_=1, to=512, width=5, textvariable=self.segs,
                    command=self._sync).pack(side="left", padx=4)
        self._slider(g, "每幀間隔（秒，20 ms 保底）", self.every, 0.02, 0.30, width=26,
                     live=False)
        r2 = ttk.Frame(g)
        r2.pack(fill="x")
        ttk.Label(r2, text="色路徑").pack(side="left")
        for txt, val in (("E1 03 HSV（官方冇呢條，探針）", "e103"),
                         ("0xA0 逐段 RGB（官方有）", "a0")):
            ttk.Radiobutton(r2, text=txt, value=val, variable=self.anim_proto,
                            command=self._sync).pack(side="left")
        ttk.Label(r2, text="熄滅段").pack(side="left", padx=(8, 0))
        for i, (txt, _) in enumerate(OFF_FILLS):
            ttk.Radiobutton(r2, text=txt, value=i, variable=self.offv,
                            command=self._push_off).pack(side="left")
        r3 = ttk.Frame(g)
        r3.pack(fill="x", pady=(3, 0))
        for txt, name in (("一粒光點來回", "dot"), ("白色段左右夾擊", "wsweep"),
                          ("彩虹流水", "rainbow"), ("跑馬追逐", "chase")):
            ttk.Button(r3, text=txt, command=lambda x=name: self._anim(x)).pack(side="left", padx=2)
        ttk.Button(r3, text="停", command=self._anim_stop).pack(side="left", padx=4)
        ttk.Button(r3, text="靜態全段同色（E1 03）", command=self._e1_static).pack(side="left")
        ttk.Button(r3, text="四色鋪段（E1 03）", command=self._e1_four).pack(side="left", padx=4)
        ttk.Button(r3, text="四色鋪段（0xA0）", command=self._a0_palette).pack(side="left")

    # --- ⑤ 原生命令沙盒 ---
    def _g5_sandbox(self, p):
        g = ttk.LabelFrame(p, text="⑤ 原生命令沙盒（逐格送、逐格停）", padding=6)
        g.pack(fill="x", padx=6, pady=4)
        self.fx = tk.IntVar(value=1)
        self.fxs = tk.IntVar(value=50)
        self.fxb = tk.IntVar(value=100)
        self.cc = tk.IntVar(value=120)
        self.level = tk.IntVar(value=31)
        self.tail = tk.IntVar(value=0x0F)
        r = ttk.Frame(g)
        r.pack(fill="x")
        ttk.Button(r, text="0x71 官方 ON", command=lambda: self._n_power(True)).pack(side="left")
        ttk.Button(r, text="0x71 官方 OFF", command=lambda: self._n_power(False)).pack(side="left", padx=2)
        ttk.Label(r, text="尾粒").pack(side="left", padx=(8, 0))
        ttk.Spinbox(r, from_=0, to=255, width=5, textvariable=self.tail,
                    command=self._sync).pack(side="left")
        ttk.Button(r, text="EA 81 查詢（未證會唔會答）", command=self._n_query).pack(side="left", padx=8)
        ttk.Button(r, text="0x31 純 RGB", command=self._n_31).pack(side="left")
        row = ttk.Frame(g)
        row.pack(fill="x")
        for txt, val in (("0xE2 綠", 120), ("0xE2 白", 0), ("0xE2 藍", 180)):
            ttk.Button(row, text=txt, command=lambda x=val: self._n_e2(x)).pack(side="left", padx=1)
        ttk.Label(row, text="cc").pack(side="left", padx=(8, 0))
        ttk.Spinbox(row, from_=0, to=240, width=5, textvariable=self.cc,
                    command=self._sync).pack(side="left")
        ttk.Label(row, text="level").pack(side="left")
        ttk.Spinbox(row, from_=0, to=31, width=4, textvariable=self.level,
                    command=self._sync).pack(side="left")
        ttk.Button(row, text="送 0xE2", command=lambda: self._n_e2(None)).pack(side="left", padx=4)
        row2 = ttk.Frame(g)
        row2.pack(fill="x")
        ttk.Label(row2, text="內建動效 ff").pack(side="left")
        ttk.Spinbox(row2, from_=1, to=12, width=4, textvariable=self.fx,
                    command=self._sync).pack(side="left")
        ttk.Label(row2, text="speed").pack(side="left")
        ttk.Spinbox(row2, from_=1, to=100, width=4, textvariable=self.fxs,
                    command=self._sync).pack(side="left")
        ttk.Label(row2, text="bri").pack(side="left")
        ttk.Spinbox(row2, from_=1, to=100, width=4, textvariable=self.fxb,
                    command=self._sync).pack(side="left")
        ttk.Button(row2, text="送 0xE0", command=self._n_e0).pack(side="left", padx=4)
        ttk.Button(row2, text="0xA0 首段綠", command=self._n_a0).pack(side="left")
        ttk.Button(row2, text="0xA0 全段藍", command=self._n_a0_all).pack(side="left", padx=2)
        row3 = ttk.Frame(g)
        row3.pack(fill="x")
        self.hex_in = tk.StringVar(value="71 23 0F A3")
        self.raw_env = tk.BooleanVar(value=True)
        ttk.Entry(row3, textvariable=self.hex_in, width=44).pack(side="left")
        ttk.Checkbutton(row3, text="加信封（唔掣＝原字节落 FF01）",
                        variable=self.raw_env, command=self._sync).pack(side="left", padx=4)
        ttk.Button(row3, text="送 hex", command=self._n_hex).pack(side="left")

    # --- ⑥ 雙向日誌與狀態監控 ---
    def _g6_monitor(self, p):
        g = ttk.LabelFrame(p, text="⑥ 狀態回報與日誌（TX 藍／RX 綠／⚠ 紅）", padding=6)
        g.pack(fill="both", expand=True, padx=6, pady=4)
        self.state_line = tk.StringVar(value="板上自報：—（未收到 EA 81／廣告）")
        ttk.Label(g, textvariable=self.state_line, wraplength=430, justify="left").pack(fill="x")
        self.stats = tk.StringVar(value="tx=0 rx=0 err=0")
        ttk.Label(g, textvariable=self.stats, wraplength=430, justify="left").pack(fill="x")
        r = ttk.Frame(g)
        r.pack(fill="x", pady=2)
        self.filt = tk.StringVar(value="all")
        for txt, val in (("全部", "all"), ("淨 TX", "tx"), ("淨 RX", "rx")):
            ttk.Radiobutton(r, text=txt, value=val, variable=self.filt,
                            command=self._clear_view).pack(side="left")
        ttk.Button(r, text="清空顯示", command=self._clear_view).pack(side="left", padx=4)
        ttk.Button(r, text="匯出日誌", command=self._export).pack(side="left")
        ttk.Button(r, text="留底 rx raw", command=self._dump_raw).pack(side="left", padx=4)
        self.logbox = tk.Text(g, height=26, width=74, wrap="none")
        self.logbox.pack(fill="both", expand=True)
        for tag, col in (("tx", "#0b57d0"), ("rx", "#0a7d33"), ("warn", "#c00000")):
            self.logbox.tag_configure(tag, foreground=col)

    # ---------------------------------------------------------- 同步
    def _sync(self):
        L = self.link
        L.hue = int(self.hue.get())
        L.sat = int(self.sat.get())
        L.val = int(self.val.get())
        L.bri = int(self.bri.get())
        L.segs = max(1, int(self.segs.get()))
        L.every = max(EVERY_MIN, float(self.every.get()))
        L.off_fill = OFF_FILLS[int(self.offv.get())][1]
        L.write_mode = self.mode.get()
        L.env_ver = self.env.get()
        L.frag_mode = self.frag.get()
        L.frag_th = int(self.frag_th.get())
        L.checksum = bool(self.ck.get())
        L.index_base = 0 if self.idx0.get() else 1
        L.anim_proto = self.anim_proto.get()
        L.sel_addr_first = bool(self.auto_first.get())

    def _push_transport(self):
        """A/B 格要留帳：判詞「v0 冇反應／v1 有反應」如果唔綁實際生效嘅版本＋cap，
        事後根本分唔出送咗邊套（auto 會跟 bleVersion 變，人手掣會蓋住佢）。"""
        self._sync()
        L = self.link
        self.log(f"[g2] mode={L.write_mode}｜信封={self.env.get()}⇒生效 v{L.frag_ver()}"
                 f"｜分片={L.frag_mode}(th={L.frag_th}) cap={L.frag_cap()} B"
                 f"｜checksum={'on' if L.checksum else 'off'}"
                 f"｜0xA0 idx{'0' if L.index_base == 0 else '1'}起")

    def _hsv_to_rgb(self):
        if self._syncing:
            return
        self._syncing = True
        try:
            r, g, b = hsv_to_rgb255(int(self.hue.get()), int(self.sat.get()), int(self.val.get()))
            self.r_r.set(r)
            self.r_g.set(g)
            self.r_b.set(b)
        finally:
            self._syncing = False

    def _rgb_to_hsv(self):
        if self._syncing:
            return
        self._syncing = True
        try:
            h, s, v = rgb255_to_hsv(int(self.r_r.get()), int(self.r_g.get()), int(self.r_b.get()))
            self.hue.set(h)
            self.sat.set(s)
            self.val.set(v)
        finally:
            self._syncing = False

    # ---------------------------------------------------------- 動作
    def _pick_dev(self, *_):
        sel = self.dev_tree.selection()
        if not sel:
            return
        self.link.sel_addr = str(self.dev_tree.item(sel[0])["values"][1])
        self.link.sel_addr_first = False
        self.auto_first.set(False)
        self.log(f"[g1] 揀咗 {self.link.sel_addr}（連線會用呢粒；唔揀就 RSSI 最強嗰粒）")

    def _conn(self):
        self._sync()
        self.link.connect()

    def _disc(self):
        self.anim_on.set("")
        self.link.disconnect()

    def _reconnect(self):
        self.log("[g1] 重連＝先斷後連。斷線自動重連冇做：設備主動斷鏈時會變無限迴圈，"
                 "而無限迴圈會遮咗「邊個先令佢斷」呢條帳")
        self.link.disconnect()
        self.root.after(1500, self._conn)

    def _scan(self):
        self._sync()
        if self.smoke:
            self.log("[smoke] 「掃廣告」接線過 ⇒ 唔起真實 BLE 掃描")
            return
        self.link.scan(float(self.scan_for.get()))

    def _read_adv(self):
        """讀廣告攞板上自報：燈珠總數＋現色，全程唔連線（一連就收廣告）。
        呢格係**取證**唔係動作：讀到 140／180 都唔會改 `segs`，因為「20 段」而家只有
        用家硬件口徑，我哋冇第二條獨立樣本可以自己簽。"""
        if self.link.client is not None or self.link._connecting:
            self.log("[g1] 已連線／連線緊 ⇒ 廣告收咗，呢格讀唔到；要睇板上自報先食之前嗰次讀數")
            return
        if self._adv_wait:
            self.log("[g1] 上一格掃描未完（8 s），等佢返嚟")
            return
        self._adv_wait = True
        self.adv_line.set("板上自報：掃緊廣告…")
        self.log("[g1] 讀板上自報｜掃 8 s 廣告（唔連線）⇒ 攞 p[17-18] 燈珠總數＋現色三元組")
        if self.smoke:
            self._adv_wait = False
            self.log("[smoke] 「睇板上自報」接線過 ⇒ 唔起真實 BLE 掃描")
            return
        self.link.read_adv(lambda st: self._adv_put(st))

    def _adv_put(self, st):
        """回調喺 `ledfx-adv` 線程落嚟 ⇒ 只准碰普通屬性，唔准碰 tk var。
        用新 dict 一次性交換（唔准原地改）：`_poll` 會喺另一條線程讀呢個 tuple，
        半套欄位就會畫出「有數但唔啱」嘅板上自報。"""
        self._adv_result = dict(st) if st else None
        self._adv_wait = False

    def _named(self, h):
        if h is None:
            self.sat.set(0)
            self.val.set(100)
            self._color("白（sat=0 ⇒ 死值探針）")
            return
        self.hue.set(h)
        self._hsv_to_rgb()
        self._color(f"命名色 h={h:02X}（{h * 2}°）")

    def _color(self, note=""):
        self._sync()
        L = self.link
        cmd = self.live_cmd.get()
        if cmd == "e2":
            L.send(lambda s: e2_color(s, int(self.cc.get()), int(self.level.get()),
                                      L.checksum, L.frag_ver()), note=f"0xE2 {note}")
            return
        rgb = hsv_to_rgb255(L.hue, L.sat, L.val)
        if cmd == "rgb74":
            L.send_payload(rgb74_payload([rgb] * 20, True), note=f"0x74 {note}")
        elif cmd == "a0":
            L.send_payload(a0_segments_payload([(0, rgb)], True, L.index_base),
                           note=f"0xA0 首段 {note}")
        else:
            L.send(lambda s: hs.zengge_encode_static_hsv(s, L.hue, L.sat, L.val, L.bri),
                   note=f"3B A1 {note}")

    def _power(self, on):
        self._sync()
        L = self.link
        if self.pwr_cmd.get() == "app":
            L.send(lambda s: power71_app(s, on, int(self.tail.get()), L.frag_ver()),
                   note=f"0x71 {'ON' if on else 'OFF'}")
        else:
            L.send(lambda s: (hs.zengge_encode_power_on(s, L.bri) if on
                              else hs.zengge_encode_power_off(s)),
                   note=f"3B {'23' if on else '24'}")

    def _rgb74(self):
        """信封 A/B 格：同一條 `0x74`（70/71 B frame）用 v0 送完、翻 ② 檔掣轉 v1 再送 ⇒
        一條幀搞掂全帶色、冇段數欄冇地址 ⇒「信封食唔食」同「段路有冇錯」兩條帳一次分得開。"""
        self._sync()
        L = self.link
        p = rgb74_payload(RGB_PALETTE, True)
        L.send_payload(p, note=f"0x74 四色｜信封=v{L.frag_ver()}（A/B：翻 ② 轉版本再送一次）")
        self.log(f"[g3] 生效信封 v{L.frag_ver()}｜payload={len(p)} B ⇒ "
                 f"frame={len(p) + (9 if L.frag_ver() else 8)} B｜cap={L.frag_cap()} B｜"
                 f"分片={L.frag_mode}(th={L.frag_th})")

    def _push_off(self):
        self._sync()
        self.log(f"[g4] 熄滅段填值＝{OFF_FILLS[int(self.offv.get())][0]} {self.link.off_fill}")

    def _e1_static(self):
        """全段同一粒 HSV：判「靜態色行唔行得通」，但單睇呢格分唔開大幀丟包定 header 砌錯
        ⇒ 必須同 `0x74 全帶同色` 嗰格對照。"""
        self._sync()
        n = max(1, self.link.segs)
        one = (self.link.hue, self.link.sat, self.link.val)
        p = e1_03_payload([one] * n)
        self.log(f"[g4] E1 03 靜態｜{n} 段全用 h={one[0]:02X}({one[0] * 2}°) "
                 f"s={one[1]} v={one[2]}｜payload={len(p)} B frame={len(p) + (9 if self.link.frag_ver() else 8)} B"
                 f"｜判詞請報：①全帶一色定一段一段 ②錯嘅段係咩色 ③紅對開邊一端")
        self.link.send_payload(p, note="E1 03 靜態")

    def _e1_four(self):
        self._sync()
        n = max(1, self.link.segs)
        hsvs = [PALETTE[i % len(PALETTE)] for i in range(n)]
        p = e1_03_payload(hsvs)
        self.log(f"[g4] E1 03 四色鋪段｜{n} 段 × 4 色（紅→綠→藍→白 循環）"
                 f"｜payload={len(p)} B"
                 f"｜判詞請報：①全帶齊色定頭幾段錯 ②錯嘅段睇到邊個色 ③紅對開邊一端")
        self.link.send_payload(p, note="E1 03 四色")

    def _a0_palette(self):
        self._sync()
        L = self.link
        n = max(1, L.segs)
        segs = [(i, RGB_PALETTE[i % len(RGB_PALETTE)]) for i in range(n)]
        p = a0_segments_payload(segs, True, L.index_base)
        self.log(f"[g5] 0xA0 四色鋪段｜{n} 段｜idx{L.index_base}起 ck=on"
                 f"｜payload={len(p)} B frame={len(p) + (9 if L.frag_ver() else 8)} B"
                 f"｜判詞請報：①首段係紅定綠（方向／idx 起點）②白有冇變黑（0,0,255 係纯白，"
                 f"同 E1 03 嗰個 s=0 白唔同帳）")
        L.send_payload(p, note="0xA0 四色")

    def _anim(self, name):
        self._sync()
        if self.anim_on.get() == name:
            self.anim_on.set("")
            self.link.stop_anim()
            return
        self.anim_on.set(name)
        if self.link.client is None:
            self.log("[g4] 未連線 ⇒ 開關掣咗但唔會送（唔准靜迴圈食緊佇列）")
            return
        self.link.start_anim(name)

    def _anim_stop(self):
        self.anim_on.set("")
        self.link.stop_anim()

    # --- 沙盒 ---
    def _n_power(self, on):
        self._sync()
        L = self.link
        L.send(lambda s: power71_app(s, on, int(self.tail.get()), L.frag_ver()),
               note=f"沙盒 0x71 {'ON' if on else 'OFF'} 尾粒={int(self.tail.get()):02X}")

    def _n_query(self):
        self._sync()
        L = self.link
        L.send(lambda s: query_ea81(s, True, L.frag_ver()), note="EA 81 查詢")
        self.log("[g5] 未證：`EA 81` 我哋淨係見過佢做**主動上報**，冇樣本證明識得人送呢條"
                 "⇒ 冇反應係預期內，判詞記「呢條冇答」，唔好讀做「連線壞咗」")

    def _n_31(self):
        self._sync()
        L = self.link
        rgb = hsv_to_rgb255(L.hue, L.sat, L.val)
        L.send(lambda s: rgb31(s, *rgb, with_ck=L.checksum, ver=L.frag_ver()), note=f"0x31 {rgb}")

    def _n_e2(self, cc):
        self._sync()
        if cc is not None:
            self.cc.set(int(cc))
        L = self.link
        L.send(lambda s: e2_color(s, int(self.cc.get()), int(self.level.get()),
                                  L.checksum, L.frag_ver()),
               note=f"0xE2 cc={int(self.cc.get())} level={int(self.level.get())}")

    def _n_e0(self):
        self._sync()
        L = self.link
        f, sp, br = int(self.fx.get()), int(self.fxs.get()), int(self.fxb.get())
        L.send(lambda s: e0_effect(s, f, sp, br, L.checksum, L.frag_ver()),
               note=f"0xE0 ff={f} speed={sp} bri={br}")

    def _n_a0(self):
        self._sync()
        L = self.link
        L.send_payload(a0_segments_payload([(0, (0, 255, 0))], True, L.index_base),
                       note="0xA0 首段綠")

    def _n_a0_all(self):
        self._sync()
        L = self.link
        n = max(1, L.segs)
        L.send_payload(a0_segments_payload([(i, (0, 0, 255)) for i in range(n)], True, L.index_base),
                       note=f"0xA0 全段藍 n={n}")

    def _n_hex(self):
        """沙盒直送：可揀加唔加信封。加 ⇒ 視為 payload（經 ② 檔位，含 v0>254 紅線）；
        唔加 ⇒ 原字节落 FF01（用嚟驗設備係咪只認我哋嗰個形頭，或者人哋文檔嗰個形頭）。"""
        self._sync()
        try:
            raw = bytes.fromhex(self.hex_in.get().replace(" ", "")
                                .replace("0X", "").replace("0x", ""))
        except ValueError:
            self.log("[g5] hex 冇食落：淨 0-9A-F（空格可）")
            return
        if not raw:
            self.log("[g5] hex 空 ⇒ 唔送")
            return
        if self.raw_env.get():
            self.link.send_payload(raw, note=f"沙盒 hex+信封 {len(raw)} B")
        else:
            self.link.send_raw(raw)
            self.log(f"[g5] 原字节直送 {len(raw)} B（冇信封）｜判詞：冇反應即係設備要我哋嗰個形頭")

    # --- 日誌 ---
    def _clear_view(self):
        self.logbox.delete("1.0", "end")

    def _export(self):
        try:
            EXPORT_PATH.write_text(self.logbox.get("1.0", "end"), encoding="utf-8")
            self.log(f"[g6] 日誌已匯出⇒ {EXPORT_PATH}（而家螢幕上睇到嘅部分，唔係全檔）")
        except OSError as e:
            self.log(f"[g6] 匯出失敗：{e}")

    def _dump_raw(self):
        self.link._log_rx_samples()

    # ---------------------------------------------------------- 迴圈
    def _poll(self):
        for ln in self._lines:
            is_tx = ("[tx" in ln or "[frag]" in ln)
            is_rx = ("<< rx" in ln or "[rx]" in ln)
            if self.filt.get() == "tx" and not is_tx:
                continue
            if self.filt.get() == "rx" and not is_rx:
                continue
            tag = "warn" if "⚠" in ln or "✗" in ln else ("tx" if is_tx else "rx" if is_rx else None)
            self.logbox.insert("end", ln + "\n", (tag,) if tag else ())
        self._lines = []
        self.logbox.see("end")
        L = self.link
        self.conn_lamp.itemconfig(self._lamp_id, fill=STATE_COLOR.get(L.state, "grey"))
        self.conn_txt.set(STATE_TEXT.get(L.state, L.state))
        self.mtu_txt.set(f"mtu={L.mtu or '—'}｜ATT可寫={L.att_payload() or '—'} B｜cap={L.frag_cap()}")
        if self._adv_wait:
            self._adv_wait = False
            st, self._adv_result = self._adv_result, None
            if st:
                self.adv_line.set(f"板上自報：{st['count']} 粒｜現色 hsv={st['hsv']}"
                                  f"（色相 {st['hsv'][0] * 2}°）")
                self.log(f"[g1] 板上自報＝{st['count']} 燈珠、現色 {st['hsv']}"
                         f"｜段數格而家={self.segs.get()}（呢格唔會自動改）⇒ "
                         f"{st['count']}÷{self.segs.get()}={st['count'] / max(1, self.segs.get()):.2f} 粒/段，"
                         f"啱唔啱請口述判詞")
            else:
                self.adv_line.set("板上自報：讀唔到（燈帶連住／廣告唔帶狀態塊）")
        if L.dev_rev != self._dev_shown_rev:
            self._dev_shown_rev = L.dev_rev
            self.dev_tree.delete(*self.dev_tree.get_children())
            for r in L.devices:
                self.dev_tree.insert("", "end",
                                     values=(r["name"], r["addr"], r["rssi"],
                                             r["count"] if r["count"] is not None else "—",
                                             r["hsv"] if r["hsv"] else "—"))
        if L.last_state and L.last_state_sig != self._state_shown_sig:
            self._state_shown_sig = L.last_state_sig
            s = L.last_state
            self.state_line.set(
                f"板上自報（EA 81）：pw={s['pw']} 現色 hsv={s['hsv']}（{s['hsv'][0] * 2}°）"
                f"燈珠={s['count']} mode?={s['mode?']:02x} 尾={s['tail']}/{s['p24']}"
                f"｜⚠ 上行為冇 checksum（尾粒恆 0x02）")
        rate = 1.0 / max(EVERY_MIN, L.every)
        self.stats.set(
            f"tx={L.tx} rx={L.rx} err={L.tx_err} 字节={L.tx_bytes} "
            f"信封=v{L.frag_ver()}({L.env_ver}) mode={L.write_mode} "
            f"分片={L.frag_mode}(th={L.frag_th}) segs={L.segs} idx={L.index_base} "
            f"ck={'on' if L.checksum else 'off'} proto={L.anim_proto} "
            f"每幀={L.every * 1000:.0f}ms(≈{rate:.1f}/s"
            f"{'｜⚠>5/s 斷鏈速率帶' if rate > RATE_WARN else ''}) "
            f"anim={L._anim_name or '—'}#{L._anim_step} "
            f"幀距={L.anim_ms:.0f}ms=寫{L.anim_write_ms:.0f}+排{L.anim_wait_ms:.0f}"
            f"(抖 {L.anim_jit}) "
            f"板上={L.dev_count if L.dev_count is not None else '—'}/{L.dev_hsv or '—'}")
        if not self.smoke:
            self.root.after(200, self._poll)

    def _quit(self):
        try:
            self.link._log_rx_samples()
            self.link.ui(self.link._disconnect(), wait=1.5)
        except Exception:
            pass
        self.root.destroy()

    def run(self):
        self.root.mainloop()


def _check_mode():
    gates = protocol_selfcheck()
    bad = [label for label, ok in gates if not ok]
    for label, ok in gates:
        print(f"  {'OK ' if ok else '紅 '} {label}")
    print("\n--- 幀大細階梯（payload／成 frame／auto 檔位點樣判）---")
    for n in SEG_CHOICES:
        e = e1_03_payload([(0x3C, 100, 100)] * n)
        a = a0_segments_payload([(i, (0, 0, 255)) for i in range(n)], True)
        print(f"  {n:3} 段｜E1 03 payload={len(e):4} B frame(v0)={len(e) + 8:4} B"
              f"｜0xA0 payload={len(a):4} B frame(v0)={len(a) + 8:4} B"
              f"｜auto(th={FRAG_TH_DEFAULT})⇒{frag_choice(len(e), 0, 'auto', FRAG_TH_DEFAULT)}"
              f"/{frag_choice(len(a), 0, 'auto', FRAG_TH_DEFAULT)}")
    print(f"  0x74 一條搞掂：{len(rgb74_payload(RGB_PALETTE))} B payload"
          f"＝{len(rgb74_payload(RGB_PALETTE)) + 8} B frame(v0)")
    print(f"\n{'全部閘合格' if not bad else f'⚠ {len(bad)} 條紅'}"
          f"｜{len(gates) - len(bad)}/{len(gates)}")
    return 1 if bad else 0


def main():
    if "--check" in sys.argv:
        return _check_mode()
    con = Console(smoke="--smoke" in sys.argv)
    if con.smoke:
        con.root.update_idletasks()
        reached = []

        def spy_ui(coro, wait=0.0):
            f = con.link.submit(coro)
            reached.append(f)
            return f
        real_ui, con.link.ui = con.link.ui, spy_ui
        for name in ("dot", "wsweep", "rainbow", "chase"):
            con._anim(name)
            con._anim(name)          # 第二次＝同檔位 ⇒ 停（測開關toggle）
        con._color("smoke")
        con._power(True)
        con._power(False)
        con._n_query()
        con._n_31()
        con._n_e2(None)
        con._n_e0()
        con._n_a0()
        con._n_a0_all()
        con._e1_static()
        con._e1_four()
        con._a0_palette()
        con._rgb74()
        con._n_hex()
        con._read_adv()
        con._scan()
        time.sleep(0.5)     # fire-and-forget 都要等佢哋真係行過發送層
        con.link.ui = real_ui
        con._poll()

        fails = []

        def ck(label, ok, got=""):
            if not ok:
                fails.append(f"{label}（得 {got}）")

        # ③ HSV↔RGB 雙向滑桿：拖 RGB 要擰返 HSV，反之亦然（唔准兩邊各自講數）
        con.hue.set(0x5A)
        con.sat.set(100)
        con.val.set(100)
        con._hsv_to_rgb()
        exp = hsv_to_rgb255(0x5A, 100, 100)
        ck("③ HSV→RGB 滑桿有跟數", (con.r_r.get(), con.r_g.get(), con.r_b.get()) == exp,
           (con.r_r.get(), con.r_g.get(), con.r_b.get()))
        con.r_r.set(255)
        con.r_g.set(0)
        con.r_b.set(0)
        con._rgb_to_hsv()
        ck("③ RGB→HSV 擰返（純紅⇒h0 s100 v100）",
           (con.hue.get(), con.sat.get(), con.val.get()) == (0, 100, 100),
           (con.hue.get(), con.sat.get(), con.val.get()))

        # ④ 「拖動即送」只准食色彩滑桿：每幀間隔係節拍賬，郁佢唔准送色
        sent = []
        real_color, con._color = con._color, lambda note="": sent.append(note)
        try:
            con.live.set(True)
            lbl_b = ttk.Label(con.root, text="interval: 0")
            con._moved(con.every, lbl_b, None, False)
            ck("④ 間隔滑桿唔准即送", sent == [], sent)
            lbl_h = ttk.Label(con.root, text="hue: 0")
            con._moved(con.hue, lbl_h, None, True)
            ck("③ 色彩滑桿要即送", sent == ["拖動即送"], sent)
            con.live.set(False)
        finally:
            con._color = real_color
        lbl_b.destroy()
        lbl_h.destroy()

        # ④ 左右夾擊形態：k=3／n=8 ⇒ 兩端各 3 段光、中間 2 段熄
        L = con.link
        L.segs = 8
        L.hue, L.sat, L.val = 0, 0, 100
        L.off_fill = (0, 0, 0)
        wf = L._map_frames("wsweep", 8, 3)
        ck("④ wsweep 兩端對食", [x[2] for x in wf] == [100] * 3 + [0] * 2 + [100] * 3,
           [x[2] for x in wf])
        df = L._map_frames("dot", 8, 3)
        ck("④ dot 淨喺一段著", sum(1 for x in df if x[2] == 100) == 1, df)

        # ⑥ 簿記面要有數：上面嗰批送幀经 `sync_ui` 同步跑完 ⇒ 先至分得開「按鈕冇接線」
        #    同「接咗但未連線」，唔使靠 sleep 撞啱啱好。
        box = con.logbox.get("1.0", "end")
        n_tx = box.count("[tx] 未連線")
        done = [f.result(timeout=3) if f.done() else "pending" for f in reached]
        ck("每粒按鈕都撞到發送層（未連線 ⇒ 老實講未連線，唔准靜迴圈）",
           len(done) >= 14 and all(d is False for d in done) and n_tx >= 14,
           f"{len(done)} 次送／{n_tx} 條 [tx] 未連線／傳回 {set(map(str, done))}")
        stats = con.stats.get()
        ck("⑥ 統計行有渲染", "tx=" in stats and "信封=" in stats, stats)
        ck("① 狀態燈有文字", con.conn_txt.get() in STATE_TEXT.values(), con.conn_txt.get())
        bad = [label for label, ok in protocol_selfcheck() if not ok]
        ck("協議閘全綠", not bad, bad)

        if fails:
            print(f"[smoke] ✗ {len(fails)} 條紅：")
            for f in fails:
                print(f"   - {f}")
            con._quit()
            return 1
        print("[smoke] widget 接線＋③④⑥ 數值斷言全過（未起真實 BLE 掃描／未送幀）")
        con._quit()
        return 0
    con.run()
    return 0


if __name__ == "__main__":
    sys.exit(main())
