#!/usr/bin/env python3
"""
Deep BLE scan: subscribe to notify chars, then send commands.
Some LED strips require notification subscription before accepting commands.
"""
import asyncio
from bleak import BleakClient

DEVICE_ADDR = "E921D0BF-9E38-D862-D633-98DB0E02123C"

def notification_handler(sender, data):
    print(f"    📥 Notification from {sender}: {data.hex(' ')}")

async def main():
    print("🔍 Deep BLE LED Strip Analysis")
    print(f"Device: {DEVICE_ADDR}\n")

    async with BleakClient(DEVICE_ADDR) as client:
        if not client.is_connected:
            print("❌ Failed to connect")
            return

        print("✅ Connected\n")

        # Discover all services
        services = client.services
        print("📋 Available services and characteristics:\n")

        notify_chars = []
        write_chars = []

        for service in services:
            print(f"Service: {service.uuid} ({service.description})")
            for char in service.characteristics:
                props = char.properties
                print(f"  Char: {char.uuid}")
                print(f"    Props: {props}")

                if "notify" in props:
                    notify_chars.append(char.uuid)
                    print(f"    → Will subscribe to notifications")
                if "write" in props or "write-without-response" in props:
                    write_chars.append(char.uuid)
                    print(f"    → Writable")
                print()

        # Subscribe to all notify characteristics
        if notify_chars:
            print(f"\n🔔 Subscribing to {len(notify_chars)} notify characteristic(s)...\n")
            for char_uuid in notify_chars:
                try:
                    await client.start_notify(char_uuid, notification_handler)
                    print(f"  ✓ Subscribed to {char_uuid}")
                except Exception as e:
                    print(f"  ⚠ Failed to subscribe to {char_uuid}: {e}")

            await asyncio.sleep(1)
            print()

        # Now try commands on all writable characteristics
        print(f"\n📤 Testing commands on {len(write_chars)} writable characteristic(s)...\n")

        test_commands = [
            ("ON (LEDENET)", bytes([0x71, 0x23, 0x0f])),
            ("RED (LEDENET)", bytes([0x31, 0xff, 0x00, 0x00, 0x00, 0xf0, 0x0f])),
            ("ON (Triones)", bytes([0x7e, 0x00, 0x01, 0x7f])),
            ("RED (Triones)", bytes([0x7e, 0x07, 0x05, 0x03, 0xff, 0x00, 0x00, 0x00, 0x7e])),
            ("RED (raw)", bytes([0xff, 0x00, 0x00])),
        ]

        for char_uuid in write_chars:
            print(f"\n--- Testing {char_uuid} ---")
            for cmd_name, cmd_bytes in test_commands:
                print(f"  Sending {cmd_name}: {cmd_bytes.hex(' ')}")
                try:
                    await client.write_gatt_char(char_uuid, cmd_bytes, response=True)
                    print(f"    ✓ Sent")
                    await asyncio.sleep(1)
                except Exception as e:
                    print(f"    ❌ Failed: {e}")

        # Keep connection open to receive any delayed notifications
        print("\n\n⏳ Waiting 5s for any delayed notifications...")
        await asyncio.sleep(5)

        # Unsubscribe
        for char_uuid in notify_chars:
            try:
                await client.stop_notify(char_uuid)
            except:
                pass

    print("\n📋 Analysis complete.")
    print("If you saw notifications but no LED response, the device uses a different protocol.")
    print("If you saw NO notifications, the device may require a handshake/initialization sequence.")

if __name__ == "__main__":
    asyncio.run(main())
