#!/usr/bin/env python3
r"""燈帶逐格目視判詞工具（Mac 直連，一次一格，送完即斷）。

點解要逐格：呢條帶嘅 report 係 report-on-change ⇒ 一次送一排命令，得返第一條有
report，判詞面就會將「後果冇發生」睇錯做「後果發生咗但唔亮」。一格一斷線，先至
分得清邊格有動作。

用法（brew python，要 bleak）：
    /opt/homebrew/bin/python3 -u tools/led_fx_step_once.py list
    /opt/homebrew/bin/python3 -u tools/led_fx_step_once.py power_on
    /opt/homebrew/bin/python3 -u tools/led_fx_step_once.py static_red --hold 8

⚠ 灯带係 point-to-point：跑之前板唔准連住（`~CFG` 入 config mode 會放開佢）。
"""
import argparse
import asyncio
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hud_simulator as hs
from bleak import BleakScanner, BleakClient

WRITE_UUID = "0000FF01-0000-1000-8000-00805F9B34FB"
NOTIFY_UUID = "0000FF02-0000-1000-8000-00805F9B34FB"

# E1 03 段數上限由 payload 算死，唔准抄第二份真相：
# payload = 7 B 頭 + 4 B/段（`A1` 段標記 + h,s,v）≤ ZENGGE_MAX_PAYLOAD(87) ⇒ 20 段＝整條。
SEG_MAX = (hs.ZENGGE_MAX_PAYLOAD - 7) // 4


def e1_03(seq, hsvs):
    """E1 03 分段 HSV：hsvs 係 [(hue, sat, val)] × n。

    每段落設備係 **4 B：`[0xA1, hue, sat, val]`**（A1＝段標記），唔係 3 B／段。
    2026-10-24 上板目視收口：`[A1 00 64 64]×20`（96 B）⇒ 全條 140 粒紅；舊 3 B/段流
    會俾設備按 `[marker,h,s,v]` 旋轉讀成黑／白／紅三相（用家 2026-10-23 嗰句
    「黑白紅 黑白紅」就係呢個）。

    自己砌 envelope 而唔用 hs.zengge_encode_frame：本工具要送多段彩虹（>87 B），
    會被固件容量閘截；越閘嘅數由呢度自己講明，唔准默默返 b'' 當冇事發生。
    段數多過 20 唔會多亮幾段（條帶硬件得 20 段），只作越界對照。
    """
    n = len(hsvs)
    payload = bytes([0xE1, 0x03, 0x00, n, 0x00, 0x00, n])
    for h in hsvs:
        payload += bytes([0xA1]) + bytes(h)
    body = bytes([hs.ZENGGE_MARKER]) + payload + bytes([hs.zengge_checksum(payload)])
    return (bytes([0x00, seq & 0xFF, 0x80, 0, 0, len(body) - 1, len(body)]) + body)


def rainbow(n, off):
    """全圈 hue 分佈（色相=hue×2 ⇒ 0..0xB4 先係 0..360°，唔准用 0..0xFF）。"""
    return [(((off + i * 180 // n) % 180) & 0xFF, 100, 100) for i in range(n)]


def a2(seq, mode):
    """3B A2：外形照抄 3B A1（§4.4 記佢同样有 HSV echo），第二粒掣由 mode 頂。"""
    payload = bytes([0x3B, 0xA2, mode, 0x64, 0x64, 0, 0, 0, 0, 0, 0, 0x3F])
    return hs.zengge_encode_frame(seq, payload)

# 名 → (說明, 幀構造 fn(seq))。幁全部用固件同款編碼器（hud_simulator zengge_*），
# 所以呢度見到嘅結果先可以直接搬到板上。
STEPS = {
    "power_on":     ("3B 23 開燈（唔改色：睇佢自己返邊個效果）",
                     lambda s: hs.zengge_encode_power_on(s, 0x32)),
    "static_red":   ("3B A1 靜態紅 h=00",
                     lambda s: hs.zengge_encode_static_hsv(s, 0x00, 100, 100, 0x32)),
    "static_green": ("3B A1 靜態綠 h=3c",
                     lambda s: hs.zengge_encode_static_hsv(s, 0x3C, 100, 100, 0x32)),
    "static_blue":  ("3B A1 靜態 h=aa ⇒ 實測出桃紅（340°），表原本寫「藍」係錯",
                     lambda s: hs.zengge_encode_static_hsv(s, 0xAA, 100, 100, 0x32)),
    "static_blue78": ("3B A1 靜態 h=78 ⇒ 刻度算落先係真 240° 藍",
                      lambda s: hs.zengge_encode_static_hsv(s, 0x78, 100, 100, 0x3F)),
    "static_white": ("3B A1 靜態白 s=0 v=100",
                     lambda s: hs.zengge_encode_static_hsv(s, 0x00, 0, 100, 0x32)),
    "dim":          ("3B A1 紅但亮度 0x0A（验亮度欄有冇帳）",
                     lambda s: hs.zengge_encode_static_hsv(s, 0x00, 100, 100, 0x0A)),
    "bright":       ("3B A1 紅亮度 0x64（對照 dim）",
                     lambda s: hs.zengge_encode_static_hsv(s, 0x00, 100, 100, 0x64)),
    "fx_cruise":    ("效果預設 FX_CRUISE_STEADY(16)（固件實際送嘅靜態色）",
                     lambda s: hs.zengge_encode_effect_preset(s, 16)),
    "fx_hazard":    ("效果預設 FX_HAZARD(10)",
                     lambda s: hs.zengge_encode_effect_preset(s, 10)),
    "fx_turn_l":    ("效果預設 FX_TURN_LEFT(1)",
                     lambda s: hs.zengge_encode_effect_preset(s, 1)),
    "fx_charge_60": ("效果預設 FX_CHARGE_FLOW(6) @SOC 60（綠）",
                     lambda s: hs.zengge_encode_effect_preset(s, 6, soc=60)),
    "power_off":    ("3B 24 熄燈（判「有冇滅」同判「有冇亮」同樣重要）",
                      lambda s: hs.zengge_encode_power_off(s)),
    # 组合格：同一條連線送兩條（固件正正就係呢個形態：開機 3B 23，之後先至有效果幀）。
    # 複製 2026-10-19 唯一被目視確認過嘅成功格（power_on seq0 → 3B A1 seq1 bri=0x3f），
    # 但把色換成紅／綠兩份，先至分得清「色命令有效」定「設備自己演示」。
    "combo_red":    ("同場：3B 23(seq0) → 3B A1 紅 bri=0x3f(seq1)",
                     lambda s: (hs.zengge_encode_power_on(0, 0x32),
                                hs.zengge_encode_static_hsv(1, 0x00, 100, 100, 0x3F))),
    "combo_green":  ("同場：3B 23(seq0) → 3B A1 綠 bri=0x3f(seq1)（照抄成功格）",
                     lambda s: (hs.zengge_encode_power_on(0, 0x32),
                                hs.zengge_encode_static_hsv(1, 0x3C, 100, 100, 0x3F))),
    # 2026-10-19 判詞：combo_red ⇒ 全紅，但 combo_green ⇒ 照舊紅。
    # ⇒ 色幀喺「已經亮緊」時改唔到色。兩種解釋要靠呢格分開：
    #   (a) 3B A1 只寫「待用色」，要俾一次 power 邊沿先渲染 ⇒ 呢格會出綠
    #   (b) 3B A1 根本空轉，紅係設備自演示 ⇒ 呢格照舊紅（或黑）
    # 次序用 24→色→23：先將上一格嘅輸出清走，先至分得出「渲染出新色」定「返還舊色」。
    "reseq_green":  ("清場重排：3B 24(seq0) → 3B A1 綠 bri=0x3f(seq1) → 3B 23(seq2)",
                     lambda s: (hs.zengge_encode_power_off(0),
                                hs.zengge_encode_static_hsv(1, 0x3C, 100, 100, 0x3F),
                                hs.zengge_encode_power_on(2, 0x32))),
    # 白＝sat 0 ⇒ 同色相刻度完全無關。呢格係「3B A1 有冇落地」最乾淨嘅探針：
    # 出白 ⇒ 命令有效（之前綠唔出係 hue 刻度問題）；出紅 ⇒ 色幀構造上冇用。
    "reseq_white":  ("清場重排：3B 24 → 3B A1 白 s=0 v=100 bri=0x3f → 3B 23",
                     lambda s: (hs.zengge_encode_power_off(0),
                                hs.zengge_encode_static_hsv(1, 0x00, 0, 100, 0x3F),
                                hs.zengge_encode_power_on(2, 0x32))),
    # 2026-10-19 反轉：transcript 覆核發現「送 h=aa ⇒ 肉眼桃紅」正正等於 hue=色相÷2 嘅
    # 340°，加埋「送 h=3c ⇒ 全綠」⇒ 3B A1 係食色相嘅，張表嗰行「藍=AA」先係錯。
    # 咁 combo_green「照舊紅」嘅嫌疑改落「同一連線第二條幀」呢個形態上面（兩條幀得
    # 0.3 s 間隔，好可能第二條根本冇入）。呢格將變數收到只剩一個：照抄 combo_green
    # 嘅色＋bri，但**唔配 3B 23**、一條連線得一条幀。
    "solo_green":   ("單條：3B A1 綠 h=3c s=100 v=100 bri=0x3f（唔配 3B 23）",
                     lambda s: hs.zengge_encode_static_hsv(s, 0x3C, 100, 100, 0x3F)),
    # 2026-10-19 刻度定案：位元組×2 ＝色相角度。00⇒紅、3C⇒綠(120°)、78⇒藍(240°)
    # 全部肉眼命中；0xAA⇒340°桃紅（所以舊表「藍=AA」係錯）。
    # 又實測到「同一条幀 first send 唔著、re-send 先著」⇒ Write Command 會靜默食幀。
    "solo_white":   ("單條：3B A1 白 s=0 v=100 bri=0x3f（hue 無關，驗 s 欄）",
                     lambda s: hs.zengge_encode_static_hsv(s, 0x00, 0, 100, 0x3F)),
    "solo_amber":   ("單條：3B A1 橙 h=0a(20°) s=100 v=100 bri=0x3f（品牌暖色，固件會送）",
                     lambda s: hs.zengge_encode_static_hsv(s, 0x0A, 100, 100, 0x3F)),
    # 2026-10-19：solo_white（s=0）連送兩格（seq 0／1）都「照藍」，而紅/綠/藍各自兩送內
    # 必著 ⇒ 嫌疑落喺「sat=0 俾設備當未設色」。呢格用 s=5 保留同 hue／v／bri，
    # 著到＝s=0 係死值（固件就永唔准送純白，要送近白）。
    "solo_nearwhite": ("單條：3B A1 近白 h=00 s=5 v=100 bri=0x3f（比對 s=0 死值假設）",
                       lambda s: hs.zengge_encode_static_hsv(s, 0x00, 5, 100, 0x3F)),
    # 動效探針（2026-10-19 起）：固件燈效表全部退化成靜態色 ⇒ 「流水／七彩」只可能來自
    #   (i) 控制器內置效果（`3B A2`／`E1 0x` 家族，語意未破解）或
    #  (ii) 我哋逐幀驅動 `E1 03` 段地址。seg_rainbow 就係 (ii) 嘅前提測試：
    #   一段得 19 段（payload 64 B 上限），出到「分段唔同色」先有流水，全帶一色＝段地址冇用。
    "seg_rainbow":  (f"單條：E1 03 {SEG_MAX} 段靜止彩虹（驗段地址有冇生效）",
                     lambda s: e1_03(s, rainbow(SEG_MAX, 0))),
}

# 動畫格：一條連線持續送多幀（流水本来就要逐幀推，呢度唔再守「一連線一幀」）。
# 用 Write Request（有 ack）送 ⇒ 順便驗 ack 能不能消咗嗰一半靜默食幀。
ANIMS = {
    "flow_rainbow": (f"E1 03 {SEG_MAX} 段彩虹，hue offset 每幀 +6 ⇒ 流水七彩",
                     lambda c, h, e, ev, ns: _flow(c, h, e, "rain", ev)),
    "flow_chase":   ("E1 03 全帶黑＋一節 3 段綠，位置每幀前移 2 段 ⇒ 跑馬流水",
                     lambda c, h, e, ev, ns: _flow(c, h, e, "chase", ev)),
    "dot_sweep":    ("E1 03 一粒光點（1 段綠）逐段行：去程 0→n、回程 n→0 ⇒ 驗段索引同空間方向",
                     lambda c, h, e, ev, ns: _dot(c, h, e, ev, ns)),
}


async def _dot(c, hold, echo, ev, nseg):
    """一粒光點（1 段）沿帶去程＋回程。nseg 預設 20＝條帶硬件段數（全條）。

    ⚠ 段索引→帶上嘅物理方向係**本格要測嘅嘢**，唔准假設 0 係左端；去程回程分開印，
      咁用家一句「由邊度去邊度」就可以將索引軸同空間軸對牢。
    """
    seq = 0
    total = 0
    for pass_no, order in enumerate(("fwd", "back")):
        idx = range(nseg) if order == "fwd" else range(nseg - 1, -1, -1)
        for k in idx:
            hsvs = [(0, 0, 0)] * nseg
            hsvs[k] = (0x3C, 100, 100)          # 綠：本輪唯一被反覆证实渲染到嘅色
            f = e1_03(seq & 0xFF, hsvs)
            try:
                await c.write_gatt_char(WRITE_UUID, f, response=True)
            except Exception as e:
                print(f"[fx] 第 {total+1} 幀寫入拋錯：{e}")
                return
            seq += 1
            total += 1
            if k in (0, 1, nseg - 1) or total % 25 == 0:
                print(f"[fx] {order} 段 {k:3d}/{nseg}（{len(f)} B）")
            await asyncio.sleep(ev)
        print(f"[fx] {order} 程完（索引 {'0→' + str(nseg-1) if order == 'fwd' else str(nseg-1) + '→0'}）")
    print(f"[fx] 點燈共 {total} 幀")


async def _flow(c, hold, echo, kind, every=0.12):
    end = asyncio.get_running_loop().time() + hold
    i = 0
    t0 = asyncio.get_running_loop().time()
    while asyncio.get_running_loop().time() < end:
        if kind == "rain":
            hsvs = rainbow(SEG_MAX, (i * 6) % 180)
        else:
            head = (i * 2) % SEG_MAX
            hsvs = []
            for k in range(SEG_MAX):
                on = ((k - head) % SEG_MAX) < 3
                hsvs.append((0x3C, 100, 100) if on else (0, 0, 0))
        f = e1_03(i & 0xFF, hsvs)
        try:
            await c.write_gatt_char(WRITE_UUID, f, response=True)
        except Exception as e:
            print(f"[fx] 第 {i+1} 幀寫入拋錯：{e}")
            break
        if i < 2 or i % 10 == 0:
            print(f"[fx] 幀 {i+1:3d} {f[:14].hex()}… ({len(f)} B)")
        i += 1
        await asyncio.sleep(every)
    dt = asyncio.get_running_loop().time() - t0
    nrep = len([e for e in echo if e != 'disc'])
    print(f"[fx] 動畫共送 {i} 幀／{dt:.1f} s ⇒ {i/max(dt,0.001):.1f} fps"
          f"（每幀 {dt/max(i,1)*1000:.0f} ms）、report {nrep} 條")



async def run(step: str, hold: float, resp: bool, seq: int,
              every: float = 0.12, segs: int = SEG_MAX) -> int:
    label, mk, anim = resolve(step)
    devs = await BleakScanner.discover(timeout=12.0, return_adv=True)
    dev = next((d for d, a in devs.values()
                if (d.name or a.local_name or "").upper().startswith("IOTBT")), None)
    if not dev:
        print(f"[fx] 掃唔到 IOTBT ⇒ 燈帶而家俾人連住（大概率係 HUD），唔好同佢搶")
        return 1

    frame = None if anim else mk(seq)
    print(f"[fx] 格＝{step}：{label}")
    print(f"[fx] 命中 {dev.name}，送 "
          f"{'動畫（連送多幀）' if anim else '1 格'}（{'Write Request' if resp else 'Write Command'}），"
          f"停 {hold:.0f} s 等目視，然後斷線")

    echo = []

    async def on_notify(_, data):
        echo.append(data.hex())
        if len(echo) <= 3 or len(echo) % 20 == 0:      # 動畫格會上百條，唔准淹咗個 log
            print(f"   << notify {len(data)} B[{len(echo)}]: {data.hex()}")

    async with BleakClient(dev, disconnected_callback=lambda *_: echo.append("disc")) as c:
        try:
            await c.start_notify(NOTIFY_UUID, on_notify)
        except Exception as e:
            print(f"[fx] 訂閱失敗：{e}")
        await asyncio.sleep(2)                     # 訂閱後設備會主動推一條當前狀態
        if anim:
            await anim(c, hold, echo, every, segs)
        else:
            frames = frame if isinstance(frame, tuple) else (frame,)
            for i, f in enumerate(frames):
                print(f"[fx] 送出 #{i+1} {f.hex()}")
                await c.write_gatt_char(WRITE_UUID, f, response=resp)
                await asyncio.sleep(0.3)
        # 非動畫格留完整 hold 俾你目視；動畫格 _flow 已食咗 hold，停手後只留 2 s 睇佢會唔會自己繼續郁
        await asyncio.sleep(2 if anim else hold)

    n = len([e for e in echo if e != "disc"])
    print(f"[fx] 已斷線（燈帶返返去廣播）。訂閱後 report 共 {n} 條")
    print("[fx] ⇒ 請目視呢一格：全黑／有光（邊個色）／有冇滅／有冇郁，先至落下一格")
    return 0


def resolve(step: str):
    """名 → (說明, 幀構造 fn, 動畫 fn 或 None)。`a2<n>`／`a2x<n>` 係參數化掃模式格。"""
    if step in ANIMS:
        label, fn = ANIMS[step]
        return label, None, fn
    if step in STEPS:
        label, fn = STEPS[step]
        return label, fn, None
    if step.startswith("a2"):                      # a2 0..15＝動態模式掃描；a2x 用 hue 位
        tail = step[2:]
        param = tail.lstrip("xX")
        if param.isdigit() and int(param) <= 0xFF:
            m = int(param)
            return (f"單條：3B A2 mode/hue 位={m:02x} s=100 v=100 bri=0x3f"
                    "（內置效果掃描）"), (lambda s, m=m: a2(s, m)), None
    return None, None, None



def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("step", nargs="?", default="list")
    ap.add_argument("--hold", type=float, default=8.0)
    ap.add_argument("--ack", action="store_true", help="用 Write Request（有 ATT ack）")
    ap.add_argument("--seq", type=int, default=0, help="envelope 計數器（固件係每條 +1；呢粒係本格唯一可調嘅傳輸欄）")
    ap.add_argument("--every", type=float, default=0.12,
                    help="動畫格每幀間隔（秒）；Write Request 實測每幀成 119 ms ⇒ 設 0 就係吞吐上限")
    ap.add_argument("--segs", type=int, default=SEG_MAX,
                    help=f"E1 03 段數（{SEG_MAX}＝整條 ＋ payload 上限；再多只會越過硬件段數，唔會多亮）")
    a = ap.parse_args()
    if a.step == "list" or resolve(a.step)[0] is None:
        print("可用格（逐格跑，每格之後要目視判詞）：")
        for k, (v, _) in STEPS.items():
            print(f"  {k:16s} {v}")
        print("  a2<n>            3B A2 內置效果掃描（n=00..ff，例 a21／a2ff）")
        for k, (v, _) in ANIMS.items():
            print(f"  {k:16s} {v}    ← 動畫格，用 --ack")
        return 0
    return asyncio.run(run(a.step, a.hold, a.ack, a.seq, a.every, a.segs))


sys.exit(main())
