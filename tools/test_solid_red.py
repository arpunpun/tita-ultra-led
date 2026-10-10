#!/usr/bin/env python3
"""
Simple test: set all 140 LEDs to solid RED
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

        # Power ON first
        print("\n⚪ Power ON...")
        power_on = frame(bytes.fromhex("3b2300000000000000320000"))
        await client.write_gatt_char(WRITE_CHAR, power_on, response=True)
        await asyncio.sleep(1)

        # Set solid RED - all 14 segments (140 LEDs)
        print("\n🔴 Setting SOLID RED for all 140 LEDs...")
        payload = hsv_to_payload(0x00, 0x64, 0x64, segments=14)
        cmd = frame(payload)
        print(f"   Payload: {len(payload)} bytes, {14} segments")
        await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
        print(f"   ⏳ Watch strip for 10s...")
        await asyncio.sleep(10)

        print("\n✅ Done!")

if __name__ == "__main__":
    asyncio.run(main())
