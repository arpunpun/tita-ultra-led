#!/usr/bin/env python3
"""燈帶「收到命令但燈珠唔郁」協議 A/B 探針。

流程：先㧬 RTS reset HUD（冇注入時 TITA 掃住 ⇒ LED client 禮讓 ⇒ 燈帶空出），
再由 Mac 連線，打印 GATT 表 ＋ 全量 raw notify，然後逐個變體送綠（每格 5 s，要目視）。

用法：python3 -u tools/led_strip_proto_ab.py [--hold-esp]
"""
import argparse
import asyncio
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hud_simulator as hs

try:
    from bleak import BleakScanner, BleakClient
except ImportError:
    sys.exit("未安裝 bleak：pip3 install bleak")

PORT = "/dev/cu.usbmodem101"
SVC_FFFF = "0000ffff-0000-1000-8000-00805f9b34fb"
CHR_FF01 = "0000ff01-0000-1000-8000-00805f9b34fb"
CHR_FF02 = "0000ff02-0000-1000-8000-00805f9b34fb"
SVC_FE00 = "0000fe00-0000-1000-8000-00805f9b34fb"
CHR_FF11 = "0000ff11-0000-1000-8000-00805f9b34fb"


def reset_esp():
    """脈衝 RTS（EN）＝硬件 reset；DTR 一定要放低，否则入燒錄模式。"""
    import serial
    ser = serial.Serial(PORT, 115200)
    ser.dtr = False
    ser.rts = True
    time.sleep(0.2)
    ser.rts = False
    ser.close()
    print(f"[reset] 已㧬 RTS，HUD 重啟（LED client 會因為 TITA 一直掃而被禮讓，唔食燈帶）")


def hold_reset_esp():
    """鎮住 HUD 喺 reset（RTS _hold_EN_低）：NVS 有真 MAC 之後開機即直連，唔再禮讓，
    所以做 Mac 側協議對照一定要物理上隔離部機。返返嚟用 release_reset_esp()。"""
    import serial
    ser = serial.Serial(PORT, 115200)
    ser.dtr = False
    ser.rts = True          # EN 拉低 ⇒ 芯片停留喺 reset
    print(f"[reset] HUD 已鎮住喺 reset（EN 拉低），燈帶獨佔俾 Mac")
    return ser


def release_reset_esp(ser):
    if ser is not None:
        ser.rts = False
        ser.close()
        print("[reset] 已放返 HUD（EN 返高，芯片重新 boot）")


def green_frame(counter, marker=0x0A, hsv=(0x3C, 0x64, 0x64), bri=0x64):
    """3B A1 靜態綠（同固件 encodeSetColor 對綠燈嘅輸出逐 byte 一致，只是可換 marker）。"""
    payload = bytes([0x3B, 0xA1, *hsv, 0, 0, 0, 0, 0, 0, bri])
    body = bytes([marker]) + payload + bytes([sum(payload) & 0xFF])
    return bytes([0x00, counter & 0xFF, 0x80, 0, 0, len(body) - 1, len(body)]) + body


def e1_03_frame(counter, n_seg, hsv=(0x3C, 0x64, 0x64)):
    """E1 03 分段 HSV：段數由 1 到 n，每段自帶色。"""
    payload = bytes([0xE1, 0x03, 0x00, n_seg, 0x00, 0x00, n_seg]) + bytes([*hsv]) * n_seg
    body = bytes([0x0A]) + payload + bytes([sum(payload) & 0xFF])
    return bytes([0x00, counter & 0xFF, 0x80, 0, 0, len(body) - 1, len(body)]) + body


def net_frame(counter, payload, marker=0x0B):
    """0x0B 命令族（LEDnetWF 語義）：88=program on/off、41=靜態 RGB、50=選模式、
    51=速度、52=亮度、89=燈珠數。文檔 §4.4 只排除咗「0x41 配 marker 0x0A」。"""
    body = bytes([marker]) + payload + bytes([sum(payload) & 0xFF])
    return bytes([0x00, counter & 0xFF, 0x80, 0, 0, len(body) - 1, len(body)]) + body


async def wait_strip(timeout=25.0):
    end = time.monotonic() + timeout
    while time.monotonic() < end:
        devs = await BleakScanner.discover(timeout=6.0, return_adv=True)
        for dev, adv in devs.values():
            name = dev.name or adv.local_name or ""
            if name.upper().startswith("IOTBT"):
                print(f"[scan] 燈帶已空出：{name} rssi={adv.rssi}")
                return dev
        print("[scan] 未見 IOTBT 廣播（可能俾 HUD 搶咗／未 reset 完成），再掃…")
    return None


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--hold-esp", action="store_true", help="唔好 reset HUD（自己搞掂燈帶空出）")
    ap.add_argument("--hold-reset", action="store_true",
                    help="用 RTS 鎮住 HUD 喺 reset，Mac 獨佔燈帶（NVS 有真 MAC 時先至需要）")
    ap.add_argument("--step", type=float, default=5.0)
    ap.add_argument("--focus", action="store_true",
                    help="只跑慢導向對照（3B A1 vs E1 03 全帶）")
    ap.add_argument("--static-hunt", action="store_true",
                    help="逐條試 0x0B（LEDnetWF）停 program／靜態 RGB／mode／燈珠數")
    ap.add_argument("--ack-scan", action="store_true",
                    help="掃 3B 2x／3B Ax／E1 0x 命令空間，邊條有 notify ack")
    ap.add_argument("--param-sweep", action="store_true",
                    help="對已實作嘅 3B 25／E1 02/04/09/0b 逐參數 p=00..0f（搵 IC 型號／停 effect）")
    args = ap.parse_args()
    ack_scan_seq = [1]

    esp = None
    if args.hold_reset:
        esp = hold_reset_esp()
    elif not args.hold_esp:
        reset_esp()
    dev = await wait_strip()
    if not dev:
        release_reset_esp(esp)
        sys.exit("[abort] 掃唔到燈帶 ⇒ 佢仍然俾人連住，做唔到 A/B")

    notes = []

    def on_notify(char, data):
        hx = " ".join(f"{b:02x}" for b in data)
        print(f"    notify[{str(char.uuid)[-6:]}] ({len(data)}B): {hx}")
        notes.append((time.monotonic(), hx))

    for attempt in range(3):
        try:
            client = await BleakClient(dev, timeout=30.0).__aenter__()
            break
        except Exception as e:
            print(f"[ble] 連線失敗（第 {attempt+1} 次）：{type(e).__name__}: {e}")
            await asyncio.sleep(3)
    else:
        release_reset_esp(esp)
        sys.exit("[abort] 連唔到燈帶")
    try:
        print("[gatt] 服務／特徵表：")
        writable = {}
        for svc in client.services:
            print(f"  svc {svc.uuid}")
            for chr_ in svc.characteristics:
                print(f"    chr {chr_.uuid} props={chr_.properties}")
                if "write" in chr_.properties or "write-without-response" in chr_.properties:
                    writable[chr_.uuid] = chr_
        for uuid in (CHR_FF02, "0000ff22-0000-1000-8000-00805f9b34fb"):
            try:
                await client.start_notify(uuid, on_notify)
                print(f"[ble] 已訂閱 notify {uuid[-6:]}")
            except Exception as e:
                print(f"[ble] 訂閱 {uuid[-6:]} 冇用：{type(e).__name__}")

        async def push(label, frame, uuid=CHR_FF01, response=True):
            print(f"\n>>> {label}")
            print("    " + " ".join(f"{b:02x}" for b in frame))
            try:
                await client.write_gatt_char(uuid, frame, response=response)
            except Exception as e:
                print(f"    ⚠ 寫入例外：{type(e).__name__}: {e}")
                return
            await asyncio.sleep(args.step)

        w = 63   # bri 用 63（= 車機 displayBrightness 80 映射值）

        async def ensure_conn():
            """燈帶喺連續快寫 ~40 s 後會斷線（兩輪都同點斷）⇒ 斷咗就重連再掃。"""
            nonlocal client
            try:
                if client.is_connected:
                    return True
            except Exception:
                pass
            for k in range(3):
                try:
                    await asyncio.sleep(2.0)
                    client = await BleakClient(dev, timeout=30.0).__aenter__()
                    await client.start_notify(CHR_FF02, on_notify)
                    print("[ble] 已重連，繼續掃")
                    return True
                except Exception as e:
                    print(f"[ble] 重連失敗（{k+1}）：{type(e).__name__}")
            return False

        if args.param_sweep:
            # 全速掃出嘅實作命令（3B 24/25/a1/a2、E1 02/03/04/06/09/0b）入面，
            #   呢幾條會改「顏色/模式」字段 ⇒ 最可能係 IC 型號／effect mode 設定。
            cmds = {
                "3B 25": bytes([0x3B, 0x25]),
                "E1 02": bytes([0xE1, 0x02]),
                "E1 04": bytes([0xE1, 0x04]),
                "E1 09": bytes([0xE1, 0x09]),
                "E1 0b": bytes([0xE1, 0x0B]),
            }

            def status(hexs):
                b = bytes.fromhex(hexs.replace(" ", ""))
                i = b.find(bytes([0x01, 0x00, 0xAD]))
                if i < 0 or len(b) < i + 12:
                    return None
                return b[i + 4], b[i + 9], b[i + 10], b[i + 11]

            print(f"\n=== PARAM SWEEP：{len(cmds)}×16，每格 {args.step:.1f} s"
                  f"（望住：邊格跑馬停／變純色）===")
            for name, base in cmds.items():
                for p in range(0x10):
                    before = len(notes)
                    payload = base + bytes([p]) + bytes(9)
                    try:
                        await client.write_gatt_char(
                            CHR_FF01, net_frame(ack_scan_seq[0], payload, 0x0A), response=True)
                    except Exception as e:
                        print(f"  {name} p={p:02x} → 寫入例外 {type(e).__name__}，試重連")
                        if not await ensure_conn():
                            break
                        continue
                    ack_scan_seq[0] = (ack_scan_seq[0] + 1) & 0xFF
                    await asyncio.sleep(args.step)
                    new = notes[before:]
                    st = status(new[-1][1]) if new else None
                    print(f"  {name} p={p:02x} → "
                          + (f"ACK pw={st[0]:02x} col={st[1]:02x}{st[2]:02x}{st[3]:02x}"
                             if st else ("ACK" if new else "無 ack")))
            release_reset_esp(esp)
            return

        if args.ack_scan:
            # 邊啲 0x0A 命令真有實作：ack（notify 回報）係最可靠嘅機械訊號。
            #   已知：3B 24 有 ack／E1 03 有 ack／3B 23・3B A1・成個 0x0B 族冇 ack。
            def parse_status(hexs):
                b = bytes.fromhex(hexs.replace(" ", ""))
                try:
                    i = b.index(0x01, 4)          # 設備標識起點 01 00 ad
                except ValueError:
                    return None
                if len(b) < i + 12:
                    return None
                return (b[i + 4], b[i + 9], b[i + 10], b[i + 11])   # power, 顏色三色

            cands = [("3B %02x" % c, bytes([0x3B, c]) + bytes(10)) for c in range(0x20, 0x30)]
            cands += [("3B %02x" % c, bytes([0x3B, c]) + bytes(10)) for c in range(0xA0, 0xB0)]
            cands += [("E1 %02x" % c, bytes([0xE1, c]) + bytes(10)) for c in range(0x00, 0x10)]
            print(f"\n=== ACK SCAN：{len(cands)} 條候選，每條 {args.step:.1f} s（速掃， ack 統計用；"
                  f"有實作嘅命令之後再慢跑俾你目視）===")

            acked = []
            for name, payload in cands:
                before = len(notes)
                try:
                    await client.write_gatt_char(CHR_FF01, net_frame(ack_scan_seq[0], payload, 0x0A),
                                                 response=True)
                except Exception as e:
                    print(f"  {name:>7} → 寫入例外 {type(e).__name__}，試重連")
                    if not await ensure_conn():
                        break
                    continue
                ack_scan_seq[0] = (ack_scan_seq[0] + 1) & 0xFF
                await asyncio.sleep(args.step)
                new = notes[before:]
                tag = "無 ack"
                if new:
                    st = parse_status(new[-1][1])
                    tag = f"ACK power={st[0]:02x} col={st[1]:02x}{st[2]:02x}{st[3]:02x}" if st else "ACK"
                    acked.append(name)
                print(f"  {name:>7} → {tag}")
            print(f"[ack_scan] 有實作嘅命令：{acked or '（全部冇 ack）'}")
            print("   >>> 收尾組合：E1 03 綠 70 段 ＋ 3B 23 開燈（先配色後開燈）<<<")
            await client.write_gatt_char(CHR_FF01, e1_03_frame(ack_scan_seq[0], 70), response=True)
            await asyncio.sleep(1.0)
            await client.write_gatt_char(CHR_FF01, hs.zengge_encode_power_on(
                (ack_scan_seq[0] + 1) & 0xFF, 63), response=True)
            await asyncio.sleep(args.step * 2)
            print(f"    notify：{[n[1] for n in notes[-2:]]}")
            release_reset_esp(esp)
            return

        if args.static_hunt:
            async def e1_03_push(counter, n, hsv):
                for seg in (n, 70, 14, 1):
                    try:
                        await client.write_gatt_char(CHR_FF01, e1_03_frame(counter, seg, hsv),
                                                     response=True)
                        print(f">>> E1 03 hsv={hsv} 段數={seg}")
                        return
                    except Exception as e:
                        print(f"    段數 {seg} 寫入唔得：{type(e).__name__}")
            # 目標：熄咗 effect mode，令「靜態色」真係靜態（用家 2026-10-12 目視：
            #   E1 03 之後見到「黑白紅循環」＝色有落但俾 program mode 覆蓋）。
            seq = [
                ("S1 0x0B 88 00（停 program／effect）", net_frame(20, bytes([0x88, 0x00]))),
                ("S2 0x0B 41 00 ff 00（靜態綠）", net_frame(21, bytes([0x41, 0x00, 0xFF, 0x00]))),
                ("S3 0x0B 41 ff 00 00（靜態紅：變色先算通）", net_frame(22, bytes([0x41, 0xFF, 0x00, 0x00]))),
                ("S4 0x0B 50 00（mode=靜態）＋41 00 00 ff（藍）",
                 net_frame(23, bytes([0x50, 0x00]))),
                ("S5 接住送藍", net_frame(24, bytes([0x41, 0x00, 0x00, 0xFF]))),
                ("S6 0x0B 89 00 8c（燈珠數=140）", net_frame(25, bytes([0x89, 0x00, 0x8C]))),
                ("S7 0x0B 52 3f（亮度）", net_frame(26, bytes([0x52, 0x3F]))),
                ("S8 再停 program ＋ E1 03 綠 70 段", net_frame(27, bytes([0x88, 0x00]))),
            ]
            for label, frame in seq:
                await push(label, frame)
            print("   >>> S9：E1 03 綠 70 段（停咗 program 之後再配色）<<<")
            await e1_03_push(28, 70, (0x3C, 0x64, 0x64))
            await asyncio.sleep(args.step)
            await push("S10 0x0A E1 03 紅 70 段（要變色）", e1_03_frame(29, 70, (0, 0x64, 0x64)))
            await push("S11 3B 24 熄燈", hs.zengge_encode_power_off(30))
            print(f"\n[done] notify 總數={len(notes)}")
            release_reset_esp(esp)
            return

        if args.focus:
            # 慢導向對照：3B A1（固件而家用嘅）vs E1 03（設備只 ack 嘅）
            async def e1_write(counter, n, hsv):
                for seg in (n, 70, 14, 1):   # 140 = 狀態回報嘅 LED 數量 0x8c
                    try:
                        await client.write_gatt_char(CHR_FF01, e1_03_frame(counter, seg, hsv),
                                                     response=True)
                        print(f">>> E1 03 hsv={hsv} 段數={seg}")
                        return seg
                    except Exception as e:
                        print(f"    段數 {seg} 寫入唔得：{type(e).__name__}")
                return 0

            print(f"\n=== FOCUS：每格 {args.step:.0f} s，請專登睇「全帶定得一粒」===")
            await push("P1 固件同款：3B A1 靜態綠", green_frame(1, bri=w))
            print("   >>> P2 係關鍵格 <<<")
            await e1_write(9, 140, (0x3C, 0x64, 0x64))
            await asyncio.sleep(args.step)
            print("   >>> P3 係關鍵格（轉紅）<<<")
            await e1_write(10, 140, (0x00, 0x64, 0x64))
            await asyncio.sleep(args.step)
            await push("P4 3B 24 熄燈", hs.zengge_encode_power_off(11))
            print(f"\n[done] notify 總數={len(notes)}")
            release_reset_esp(esp)
            return

        await asyncio.sleep(2)
        await push(f"B 3B 23 開燈（bri={w}）", hs.zengge_encode_power_on(1, w))
        await push("C 3B A1 綠／FF01／with-response", green_frame(2, bri=w))
        await push("D 3B A1 綠／FF01／without-response", green_frame(3, bri=w), response=False)
        await push("E 3B A1 綠／marker 0x0B（LEDnetWF 族）", green_frame(4, marker=0x0B, bri=w))
        await push("F 3B A1 綠／辅助服務 FF11", green_frame(5, bri=w),
                   uuid=next((u for u in writable if u.startswith("ff11")), CHR_FF11))
        await push("G E1 03 單段綠", e1_03_frame(6, 1))
        await push("H E1 03 30 段綠（段數唔係 0？）", e1_03_frame(7, 30))
        await push("I 3B 24 熄燈", hs.zengge_encode_power_off(8))
        print(f"\n[done] notify 總數={len(notes)}；以上邊格有光／全黑請逐格講")
    finally:
        try:
            await client.disconnect()
        except Exception:
            pass
    release_reset_esp(esp)


asyncio.run(main())
