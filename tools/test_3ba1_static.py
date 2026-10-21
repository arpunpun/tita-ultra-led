#!/usr/bin/env python3
"""
Test 3B A1 static HSV command (alternative to E1 03)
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

# Color definitions — Zengge hue 刻度 = 色相度數 ÷ 2（枱架 2026-10-19 五點目視釘死，
#   鏡像 src/LedLink.h::rgbToHsv；0x78 先係藍 240°，0xAA 實測出 340° 桃紅）
RED = 0x00
GREEN = 0x3C
BLUE = 0x78
WHITE_HUE = 0x00
WHITE_SAT = 0x00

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

        # Power ON
        print("\n⚪ Power ON...")
        power_on = frame(bytes.fromhex("3b2300000000000000320000"))
        await client.write_gatt_char(WRITE_CHAR, power_on, response=True)
        await asyncio.sleep(1)

        # Test 3B A1 static HSV command - RED
        print("\n🔴 Testing 3B A1 command - RED...")
        # Format: 3B A1 <hue> <sat> <val> 00 00 00 00 00 00 <bri>
        payload = bytes.fromhex(f"3ba1{RED:02x}646400000000000032")
        cmd = frame(payload)
        print(f"   Payload: {payload.hex(' ')}")
        print(f"   Frame: {cmd.hex(' ')}")
        await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
        print(f"   ⏳ Watch strip for 5s...")
        await asyncio.sleep(5)

        # Test 3B A1 static HSV command - GREEN
        print("\n🟢 Testing 3B A1 command - GREEN...")
        payload = bytes.fromhex(f"3ba1{GREEN:02x}646400000000000032")
        cmd = frame(payload)
        await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
        await asyncio.sleep(5)

        # Test 3B A1 static HSV command - WHITE
        print("\n⚪ Testing 3B A1 command - WHITE...")
        payload = bytes.fromhex(f"3ba1{WHITE_HUE:02x}{WHITE_SAT:02x}6400000000000032")
        cmd = frame(payload)
        await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
        await asyncio.sleep(5)

        print("\n✅ Done!")

if __name__ == "__main__":
    asyncio.run(main())
