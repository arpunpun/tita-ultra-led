#!/usr/bin/env python3
"""Mac 直連 Zengge 燈帶做「目視驗色」：送嘅幀同固件 ledLinkMapSignals() 逐 byte 一致
（編碼器直接借 tools/hud_simulator.py，佢係 LedLink.h 嘅鏡像），所以見到嘅色＝板實際上會送嘅色。

用法：python3 tools/led_strip_visual_test.py [--step 6] [--only green,white]
⚠ 燈帶一次只准一個 central：跑之前確認 HUD 冇食住佢（本腳本掃到先連，掃唔到即退出）。
"""
import argparse
import asyncio
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hud_simulator as hs

try:
    from bleak import BleakScanner, BleakClient
except ImportError:
    sys.exit("未安裝 bleak：pip3 install bleak")

WRITE_UUID = "0000FF01-0000-1000-8000-00805F9B34FB"
NOTIFY_UUID = "0000FF02-0000-1000-8000-00805F9B34FB"

# 固件 led::color::* 常數（LedLink.h `namespace color`）＋ chargeColor()（≤8% 紅／≤20% 黃／餘綠）
STEPS = [
    ("power_on",   "3B 23 開燈",          None,                      None),
    ("turn",       "轉向（綠）",           (0, 255, 0),               None),
    ("hazard",     "雙閃（黃）",           (255, 255, 0),             None),
    ("bsm_warn",   "BSM 提示（橙）",       (255, 128, 0),             None),
    ("aeb",        "AEB（橙紅）",          (255, 64, 0),              None),
    ("hard_brake", "急煞／BSM 強烈（紅）",  (255, 0, 0),               None),
    ("ap",         "AP 巡航（藍）",        (0, 96, 255),              None),
    ("charge_g62", "充電 SOC 62（綠）",     (0, 255, 0),               None),
    ("charge_y15", "充電 SOC 15（黃）",     (255, 255, 0),             None),
    ("charge_r5",  "充電 SOC 5（紅）",      (255, 0, 0),               None),
    ("ambient",    "車燈恆亮（白）",        (255, 255, 255),           None),
    ("bri_low",    "低亮度（車機 20/127）",  (255, 255, 255),           15),
    ("bri_high",   "滿亮度（車機 127/127）", (255, 255, 255),           100),
    ("power_off",  "3B 24 熄燈",           "off",                     None),
]


def build_frame(seq, key, rgb, bri):
    if key == "power_on":
        return hs.zengge_encode_power_on(seq, 0x32), "3B23 開燈 bri=0x32"
    if rgb == "off":
        return hs.zengge_encode_power_off(seq), "3B24 熄燈"
    b = bri if bri is not None else 63   # displayBrightness 80 → 80*100/127 = 63
    return hs.zengge_encode_color(seq, *rgb, b), \
        f"3BA1 rgb={rgb} bri={b}"


async def find_strip():
    for timeout in (12.0, 15.0):
        devs = await BleakScanner.discover(timeout=timeout, return_adv=True)
        for dev, adv in devs.values():
            name = dev.name or adv.local_name or ""
            if name.upper().startswith("IOTBT"):
                print(f"[scan] 命中 {name} @ {dev.address} rssi={adv.rssi}")
                return dev
        print(f"[scan] 本輪（{timeout:.0f} s）冇 IOTBT 廣播；燈帶未上電定係俾人連咗？")
    return None


async def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--step", type=float, default=6.0, help="每格停留秒數")
    ap.add_argument("--only", default="", help="只跑指定 key（逗號分隔）")
    args = ap.parse_args()
    wanted = {k.strip() for k in args.only.split(",") if k.strip()}

    dev = await find_strip()
    if not dev:
        sys.exit("[abort] 掃唔到燈帶 ⇒ 唔做目視測試（先確認供電／其他 central 未佔用）")

    seq = 0
    async with BleakClient(dev) as client:
        def on_notify(_, data):
            # ⚠ 一定要錨定設備標識 `01 00 AD`：FF02 返嚟係成條 envelope（前 8 byte 係
            #   header），舊寫法 `data[9..12]` 印嘅係錯位元組，而 `data[12]` 從來唔係燈珠數。
            #   同口徑見固件 LedLink.cpp ledNotifyCallback／tools/led_strip_proto_ab.py
            #   parse_status。三色組**順序未收口** ⇒ 只印 raw，唔准印成 hsv 俾判詞食。
            a = data.find(bytes([0x01, 0x00, 0xAD]))
            if a < 0 or a + 17 > len(data):
                print(f"        notify（未識格式 {len(data)} B）: {bytes(data[:16]).hex(' ')}")
                return
            pw = data[a + 4]
            nled = (data[a + 15] << 8) | data[a + 16]
            print(f"        notify power={'on' if pw == 0x23 else ('off' if pw == 0x24 else '?')}"
                  f" raw={data[a + 9]:02x} {data[a + 10]:02x} {data[a + 11]:02x} nled={nled}")
        try:
            await client.start_notify(NOTIFY_UUID, on_notify)
            print("[ble] FF02 已訂閱（唔訂閱設備會唔食命令）")
        except Exception as e:
            print(f"[ble] 訂閱 FF02 失敗：{e}（命令可能無效）")

        for key, label, rgb, bri in STEPS:
            if wanted and key not in wanted:
                continue
            frame, desc = build_frame(seq, key, rgb, bri)
            seq = (seq + 1) & 0xFF
            if not frame:
                print(f"[skip] {label}: 編碼失敗")
                continue
            print(f"\n>>> {label}   [{desc}]")
            print("    " + " ".join(f"{b:02X}" for b in frame))
            await client.write_gatt_char(WRITE_UUID, frame, response=True)
            await asyncio.sleep(args.step)
        print("\n[done] 請逐格講：邊格啱色／邊格唔亮／顏色同預期唔同")


asyncio.run(main())
