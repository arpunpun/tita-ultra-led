#!/usr/bin/env python3
"""
Quick test: confirm 3B A1 works for multiple colors
"""
import asyncio
from bleak import BleakScanner, BleakClient

WRITE_CHAR = "0000ff01-0000-1000-8000-00805f9b34fb"
NOTIFY_CHAR = "0000ff02-0000-1000-8000-00805f9b34fb"

seq = 1

def frame(payload: bytes, marker: int = 0x0A) -> bytes:
    global seq
    body = bytes([marker]) + payload + bytes([sum(payload) & 0xFF])
    result = bytes([0x00, seq, 0x80, 0x00, 0x00, len(body) - 1, len(body)]) + body
    seq = (seq + 1) % 256
    return result

def notification_handler(sender, data):
    print(f"    📥 NOTIFY: {data.hex(' ')}")

async def main():
    print("🔍 Scanning...")
    devices = await BleakScanner.discover(timeout=15.0)
    led_device = next((d for d in devices if d.name and d.name.startswith("IOTBT")), None)

    if not led_device:
        print("❌ Not found, retrying...")
        devices = await BleakScanner.discover(timeout=20.0)
        led_device = next((d for d in devices if d.name and d.name.startswith("IOTBT")), None)

    if not led_device:
        print("❌ Device not found")
        return

    print(f"✅ Found: {led_device.name}")

    async with BleakClient(led_device) as client:
        await client.start_notify(NOTIFY_CHAR, notification_handler)
        await asyncio.sleep(1)

        colors = [
            ("RED", 0x00, 0x64, 0x64),
            ("GREEN", 0x3C, 0x64, 0x64),
            # hue 刻度 = 色相度數 ÷ 2（鏡像 src/LedLink.h::rgbToHsv）：藍 240° ⇒ 0x78，
            #   舊稿嗰行「BLUE=0xAA」立喺已證偽嘅分段假設上，0xAA 實測係 340° 桃紅。
            ("BLUE", 0x78, 0x64, 0x64),
            ("MAGENTA(舊稿誤標做藍)", 0xAA, 0x64, 0x64),
            ("YELLOW", 0x1C, 0x64, 0x64),
            ("WHITE", 0x00, 0x00, 0x64),
        ]

        for name, hue, sat, val in colors:
            print(f"\n🎨 {name} (hue=0x{hue:02x})...")
            payload = bytes.fromhex(f"3ba1{hue:02x}{sat:02x}{val:02x}00000000000032")
            cmd = frame(payload)
            await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
            await asyncio.sleep(3)

        print("\n✅ All colors tested!")

if __name__ == "__main__":
    asyncio.run(main())
