#!/usr/bin/env python3
"""
Query LED strip status and try different segment configurations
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

notifications = []

def notification_handler(sender, data):
    notifications.append(data)
    print(f"    📥 NOTIFY: {data.hex(' ')}")

async def main():
    print("🔍 Scanning for LED strip (15s)...")
    devices = await BleakScanner.discover(timeout=15.0)
    led_device = next((d for d in devices if d.name and d.name.startswith("IOTBT")), None)

    if not led_device:
        print("❌ Device not found. Retrying (20s)...")
        devices = await BleakScanner.discover(timeout=20.0)
        led_device = next((d for d in devices if d.name and d.name.startswith("IOTBT")), None)

    if not led_device:
        print("❌ Device still not found. Please check:")
        print("   1. LED strip is powered ON")
        print("   2. BLE is enabled on Mac")
        print("   3. Device is in range")
        return

    print(f"✅ Found: {led_device.name} @ {led_device.address}")

    async with BleakClient(led_device) as client:
        await client.start_notify(NOTIFY_CHAR, notification_handler)
        await asyncio.sleep(1)

        # Query status
        print("\n📊 Querying device status...")
        query_payload = bytes.fromhex("818a8b96")
        query_cmd = frame(query_payload)
        print(f"   Query frame: {query_cmd.hex(' ')}")
        await client.write_gatt_char(WRITE_CHAR, query_cmd, response=True)
        await asyncio.sleep(2)

        if notifications:
            last_notify = notifications[-1]
            print(f"\n   Status packet: {last_notify.hex(' ')}")
            # Parse status - look for segment/LED count info
            if len(last_notify) > 20:
                print(f"   Byte 21 (LED count?): {last_notify[21]} (0x{last_notify[21]:02x})")

        # Try different segment counts
        test_segments = [7, 14, 28, 35, 70]

        for seg_count in test_segments:
            print(f"\n{'='*60}")
            print(f"🔧 Testing {seg_count} segments...")

            # Set RED with this segment count
            base = f"e10300{seg_count:02x}0000{seg_count:02x}"
            colors = f"006464" * seg_count  # RED
            payload = bytes.fromhex(base + colors)
            cmd = frame(payload)

            print(f"   Payload length: {len(payload)} bytes")
            await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
            print(f"   ⏳ Watch strip for 3s...")
            await asyncio.sleep(3)

        print("\n✅ Done!")

if __name__ == "__main__":
    asyncio.run(main())
