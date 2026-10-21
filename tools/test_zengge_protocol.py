#!/usr/bin/env python3
"""
Test Zengge IOTBT Segment protocol (0x0A marker)
Based on /Users/arpunpun/Downloads/PROTOCOL.md
"""
import asyncio
from bleak import BleakClient

DEVICE_ADDR = "E921D0BF-9E38-D862-D633-98DB0E02123C"
WRITE_CHAR = "0000ff01-0000-1000-8000-00805f9b34fb"
NOTIFY_CHAR = "0000ff02-0000-1000-8000-00805f9b34fb"

seq = 1

def frame(payload: bytes, marker: int = 0x0A) -> bytes:
    """Build Zengge IOTBT frame with envelope"""
    global seq
    body = bytes([marker]) + payload + bytes([sum(payload) & 0xFF])
    result = bytes([0x00, seq, 0x80, 0x00, 0x00, len(body) - 1, len(body)]) + body
    seq = (seq + 1) % 256
    return result

def notification_handler(sender, data):
    print(f"  📥 NOTIFY: {data.hex(' ')}")

async def main():
    print("🔍 Zengge IOTBT Segment Protocol Test")
    print(f"Device: {DEVICE_ADDR}\n")

    async with BleakClient(DEVICE_ADDR) as client:
        print("✅ Connected\n")

        # Subscribe to notifications FIRST (required!)
        await client.start_notify(NOTIFY_CHAR, notification_handler)
        print("✓ Subscribed to FF02\n")
        await asyncio.sleep(1)

        # Test 1: Power ON
        print("="*60)
        print("📤 Test 1: Power ON")
        power_on = frame(bytes.fromhex("3b2300000000000000320000"))
        print(f"  Sending: {power_on.hex(' ')}")
        await client.write_gatt_char(WRITE_CHAR, power_on, response=True)
        await asyncio.sleep(2)

        # Test 2: Segment HSV - RED
        print("\n" + "="*60)
        print("📤 Test 2: Segment HSV - RED (hue=0x00, sat=0x64, val=0x64)")
        # E1 03 00 <segments> 00 00 <segments> [A1 <hue> <sat> <val>] × n
        red_hsv = bytes.fromhex("e1030001000001006464")  # 1 segment, red
        red_frame = frame(red_hsv)
        print(f"  Sending: {red_frame.hex(' ')}")
        await client.write_gatt_char(WRITE_CHAR, red_frame, response=True)
        print("  ⏳ Watch LED for RED color...")
        await asyncio.sleep(3)

        # Test 3: Segment HSV - GREEN
        print("\n" + "="*60)
        print("📤 Test 3: Segment HSV - GREEN (hue=0x3C, sat=0x64, val=0x64)")
        green_hsv = bytes.fromhex("e10300010000013c6464")  # 1 segment, green
        green_frame = frame(green_hsv)
        print(f"  Sending: {green_frame.hex(' ')}")
        await client.write_gatt_char(WRITE_CHAR, green_frame, response=True)
        print("  ⏳ Watch LED for GREEN color...")
        await asyncio.sleep(3)

        # Test 4: Segment HSV - BLUE
        #   hue 刻度 = 色相度數 ÷ 2（鏡像 src/LedLink.h::rgbToHsv）：藍 240° ⇒ 0x78；
        #   本腳本舊稿寫 0xAA，枱架 2026-10-19 實測嗰粒係 340° 桃紅。
        print("\n" + "="*60)
        print("📤 Test 4: Segment HSV - BLUE (hue=0x78, sat=0x64, val=0x64)")
        blue_hsv = bytes.fromhex("e1030001000001786464")  # 1 segment, blue
        blue_frame = frame(blue_hsv)
        print(f"  Sending: {blue_frame.hex(' ')}")
        await client.write_gatt_char(WRITE_CHAR, blue_frame, response=True)
        print("  ⏳ Watch LED for BLUE color...")
        await asyncio.sleep(3)

        # Test 5: Segment HSV - WHITE
        print("\n" + "="*60)
        print("📤 Test 5: Segment HSV - WHITE (hue=0x00, sat=0x00, val=0x64)")
        white_hsv = bytes.fromhex("e1030001000001000064")  # 1 segment, white
        white_frame = frame(white_hsv)
        print(f"  Sending: {white_frame.hex(' ')}")
        await client.write_gatt_char(WRITE_CHAR, white_frame, response=True)
        print("  ⏳ Watch LED for WHITE color...")
        await asyncio.sleep(3)

        # Test 6: Try 3B A1 static HSV
        print("\n" + "="*60)
        print("📤 Test 6: Static HSV - RED (3B A1 command)")
        # 3B A1 <hue> <sat> <val> 00 00 00 00 00 00 <bri>
        static_red = bytes.fromhex("3ba100646400000000000032")
        static_red_frame = frame(static_red)
        print(f"  Sending: {static_red_frame.hex(' ')}")
        await client.write_gatt_char(WRITE_CHAR, static_red_frame, response=True)
        print("  ⏳ Watch LED for RED color...")
        await asyncio.sleep(3)

        print("\n" + "="*60)
        print("📋 Test complete.")
        print("\nIf you saw color changes, the protocol works!")
        print("If colors were intermittent, we need to stop effect mode first.")

if __name__ == "__main__":
    asyncio.run(main())
