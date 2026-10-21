#!/usr/bin/env python3
"""
Reset effect mode by power cycling, then set solid color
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

def hsv_to_payload(hue, sat=0x64, val=0x64, segments=14):
    """Set color for all segments"""
    base = f"e10300{segments:02x}0000{segments:02x}"
    colors = f"{hue:02x}{sat:02x}{val:02x}" * segments
    return bytes.fromhex(base + colors)

# Color definitions — Zengge hue 刻度 = 色相度數 ÷ 2（枱架 2026-10-19 五點目視釘死，
#   鏡像 src/LedLink.h::rgbToHsv；0x78 先係藍 240°，0xAA 實測出 340° 桃紅）
RED = 0x00
GREEN = 0x3C
BLUE = 0x78
WHITE_HUE = 0x00
WHITE_SAT = 0x00

async def main():
    print("🔍 Scanning for LED strip (15s)...")
    devices = await BleakScanner.discover(timeout=15.0)
    led_device = next((d for d in devices if d.name and d.name.startswith("IOTBT")), None)

    if not led_device:
        print("❌ Device not found. Retrying (20s)...")
        devices = await BleakScanner.discover(timeout=20.0)
        led_device = next((d for d in devices if d.name and d.name.startswith("IOTBT")), None)

    if not led_device:
        print("❌ Device still not found")
        return

    print(f"✅ Found: {led_device.name} @ {led_device.address}")

    async with BleakClient(led_device) as client:
        await client.start_notify(NOTIFY_CHAR, notification_handler)
        await asyncio.sleep(1)

        # Power OFF to reset effect mode
        print("\n⚫ Powering OFF to reset effect mode...")
        power_off = frame(bytes.fromhex("3b2400000000000000320000"))
        await client.write_gatt_char(WRITE_CHAR, power_off, response=True)
        await asyncio.sleep(2)

        # Power ON
        print("\n⚪ Powering ON...")
        power_on = frame(bytes.fromhex("3b2300000000000000320000"))
        await client.write_gatt_char(WRITE_CHAR, power_on, response=True)
        await asyncio.sleep(2)

        # Set solid RED - all 14 segments
        print("\n🔴 Setting solid RED for all 140 LEDs...")
        payload = hsv_to_payload(RED, segments=14)
        cmd = frame(payload)
        print(f"   Frame: {cmd[:20].hex(' ')}... (truncated)")
        await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
        print(f"   ⏳ Watch strip for 5s...")
        await asyncio.sleep(5)

        # Set solid GREEN
        print("\n🟢 Setting solid GREEN...")
        payload = hsv_to_payload(GREEN, segments=14)
        cmd = frame(payload)
        await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
        await asyncio.sleep(5)

        # Set solid WHITE
        print("\n⚪ Setting solid WHITE...")
        payload = hsv_to_payload(WHITE_HUE, WHITE_SAT, 0x64, segments=14)
        cmd = frame(payload)
        await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
        await asyncio.sleep(5)

        print("\n✅ Done! Did the strip show solid colors or still cycling?")

if __name__ == "__main__":
    asyncio.run(main())
