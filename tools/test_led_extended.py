#!/usr/bin/env python3
"""
Try handshake patterns and more protocol variations.
"""
import asyncio
from bleak import BleakClient

DEVICE_ADDR = "E921D0BF-9E38-D862-D633-98DB0E02123C"
WRITE_FF01 = "0000ff01-0000-1000-8000-00805f9b34fb"
WRITE_FF11 = "0000ff11-0000-1000-8000-00805f9b34fb"

def notification_handler(sender, data):
    print(f"    📥 NOTIFY: {data.hex(' ')}")

async def try_commands(client, char_uuid, commands, delay=1.5):
    """Send a batch of commands and watch for notifications"""
    for name, data in commands:
        print(f"  {name}: {data.hex(' ')}")
        try:
            await client.write_gatt_char(char_uuid, data, response=False)
            await asyncio.sleep(delay)
        except Exception as e:
            print(f"    ❌ {e}")

async def main():
    print("🔍 LED Strip Protocol Discovery - Extended\n")

    async with BleakClient(DEVICE_ADDR) as client:
        print("✅ Connected\n")

        # Subscribe to notifications
        notify_chars = ["0000ff02-0000-1000-8000-00805f9b34fb",
                        "0000ff22-0000-1000-8000-00805f9b34fb"]
        for char_uuid in notify_chars:
            try:
                await client.start_notify(char_uuid, notification_handler)
                print(f"✓ Subscribed to {char_uuid}")
            except Exception as e:
                print(f"⚠ {char_uuid}: {e}")

        await asyncio.sleep(0.5)
        print("\n" + "="*60)

        # Test 1: Common handshake/init sequences
        print("\n📤 Test 1: Handshake sequences on FF01")
        handshake_cmds = [
            ("Handshake 0x00", bytes([0x00])),
            ("Handshake 0xFF", bytes([0xFF])),
            ("Init AA", bytes([0xAA])),
            ("Init 55", bytes([0x55])),
            ("Init A5", bytes([0xA5])),
            ("Init 5A", bytes([0x5A])),
            ("Long init", bytes([0xAA, 0x55, 0x00, 0xFF])),
        ]
        await try_commands(client, WRITE_FF01, handshake_cmds)

        # Test 2: Try on FF11
        print("\n📤 Test 2: Handshake sequences on FF11")
        await try_commands(client, WRITE_FF11, handshake_cmds)

        # Test 3: RGB with different headers
        print("\n📤 Test 3: RGB variations on FF01")
        rgb_cmds = [
            ("0x01 + RGB", bytes([0x01, 0xff, 0x00, 0x00])),
            ("0x02 + RGB", bytes([0x02, 0xff, 0x00, 0x00])),
            ("0x03 + RGB", bytes([0x03, 0xff, 0x00, 0x00])),
            ("0x05 + RGB", bytes([0x05, 0xff, 0x00, 0x00])),
            ("0x07 + RGB", bytes([0x07, 0xff, 0x00, 0x00])),
            ("0x0A + RGB", bytes([0x0A, 0xff, 0x00, 0x00])),
            ("0x10 + RGB", bytes([0x10, 0xff, 0x00, 0x00])),
            ("0x20 + RGB", bytes([0x20, 0xff, 0x00, 0x00])),
            ("RGB + 0x00", bytes([0xff, 0x00, 0x00, 0x00])),
            ("RGB + 0xFF", bytes([0xff, 0x00, 0x00, 0xff])),
            ("RGB long", bytes([0xff, 0x00, 0x00, 0x00, 0x00, 0x00])),
        ]
        await try_commands(client, WRITE_FF01, rgb_cmds)

        # Test 4: Try padded/longer packets
        print("\n📤 Test 4: Padded packets on FF01")
        padded_cmds = [
            ("20-byte zero pad + RGB", bytes([0x00]*20 + [0xff, 0x00, 0x00])),
            ("RGB + 20-byte pad", bytes([0xff, 0x00, 0x00] + [0x00]*20)),
            ("All 0x01", bytes([0x01]*20)),
            ("All 0xFF", bytes([0xFF]*20)),
        ]
        await try_commands(client, WRITE_FF01, padded_cmds, delay=1.0)

        # Test 5: Common BLE LED protocols with checksums
        print("\n📤 Test 5: Checksum protocols on FF01")
        def xor_checksum(data):
            cs = 0
            for b in data:
                cs ^= b
            return cs

        def sum_checksum(data):
            return sum(data) & 0xFF

        base_red = bytes([0xff, 0x00, 0x00])
        checksum_cmds = [
            ("0xAA + RGB + XOR", bytes([0xAA]) + base_red + bytes([xor_checksum(bytes([0xAA]) + base_red)])),
            ("0x55 + RGB + XOR", bytes([0x55]) + base_red + bytes([xor_checksum(bytes([0x55]) + base_red)])),
            ("0xAA + RGB + SUM", bytes([0xAA]) + base_red + bytes([sum_checksum(bytes([0xAA]) + base_red)])),
            ("0x68 + RGB + SUM", bytes([0x68]) + base_red + bytes([sum_checksum(bytes([0x68]) + base_red)])),
        ]
        await try_commands(client, WRITE_FF01, checksum_cmds)

        print("\n⏳ Final wait for notifications...")
        await asyncio.sleep(3)

    print("\n📋 Extended testing complete.")
    print("\n⚠️  If still no response, we need to:")
    print("1. Find the official app for this LED strip")
    print("2. Capture BLE packets while using the app")
    print("3. Reverse engineer the actual protocol")

if __name__ == "__main__":
    asyncio.run(main())
