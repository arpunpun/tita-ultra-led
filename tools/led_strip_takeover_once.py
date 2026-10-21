#!/usr/bin/env python3
"""一次性 Mac  takeover：直接連 IOTBT 燈帶送**固件同款**靜態綠，用嚟判「燈珠食唔食命令」。
送完即斷（唔好食住條帶，HUD 嗰邊要重新掃描先連返）。
"""
import asyncio
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import hud_simulator as hs
from bleak import BleakScanner, BleakClient

WRITE_UUID = "0000FF01-0000-1000-8000-00805F9B34FB"
NOTIFY_UUID = "0000FF02-0000-1000-8000-00805F9B34FB"
GREEN = hs.zengge_encode_color(1, 0, 255, 0, 63)     # 3BA1 3C 64 64 ... 3F
POWER_ON = hs.zengge_encode_power_on(0, 0x32)


async def main():
    devs = await BleakScanner.discover(timeout=12.0, return_adv=True)
    dev = next((d for d, a in devs.values()
                if (d.name or a.local_name or "").upper().startswith("IOTBT")), None)
    if not dev:
        print("[takeover] 掃唔到 IOTBT ⇒ 燈帶而家俾人連住（大概率係 HUD）")
        return 1
    print(f"[takeover] 命中 {dev.name}，送 3B23 開燈 ＋ 靜態綠，停 12 s 等你目視，然後斷線")
    echo = []

    # 新版 bleak 冇 `set_disconnected_callback`（舊 API 已刪）⇒ 一定要喺構造參數入面俾
    async with BleakClient(dev, disconnected_callback=lambda *_: echo.append("disc")) as client:
        try:
            await client.start_notify(NOTIFY_UUID, lambda _, d: echo.append(d.hex()))
        except Exception as e:
            print(f"[takeover] 訂閱失敗：{e}")
        for f, tag in ((POWER_ON, "3B23"), (GREEN, "3BA1 綠")):
            print(f"[takeover] 送出 {tag}: {f.hex()}")
            await client.write_gatt_char(WRITE_UUID, f, response=True)
            await asyncio.sleep(0.3)
        await asyncio.sleep(12)
    print(f"[takeover] 已斷線（燈帶應該返返去廣播）。notify 收到 {len(echo)} 條：")
    for e in echo:
        print("   ", f"{len(bytes.fromhex(e))} B" if e != "disc" else "disconnect", e)
    return 0


sys.exit(asyncio.run(main()))
