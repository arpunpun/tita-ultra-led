#!/usr/bin/env python3
"""
Try common BLE LED strip protocols to find which one works.
Device: IOTBTCD0 [E921D0BF-9E38-D862-D633-98DB0E02123C]
Services: FFF0/FF01, FE00/FF11
"""
import asyncio
import sys
from bleak import BleakScanner, BleakClient

DEVICE_ADDR = "E921D0BF-9E38-D862-D633-98DB0E02123C"
WRITE_CHAR_FF01 = "0000ff01-0000-1000-8000-00805f9b34fb"
WRITE_CHAR_FF11 = "0000ff11-0000-1000-8000-00805f9b34fb"

# Protocol 1: LEDENET / Magic Home
# Format: [header, cmd, ..., checksum]
# Common commands:
#   ON:  0x71 0x23 0x0f (turn on)
#   OFF: 0x71 0x24 0x0f (turn off)
#   RGB: 0x31 R G B 0x00 0xf0 0x0f (set color)
PROTOCOL_LEDENET = {
    "name": "LEDENET/MagicHome",
    "char": WRITE_CHAR_FF01,
    "commands": [
        ("ON", bytes([0x71, 0x23, 0x0f])),
        ("RED", bytes([0x31, 0xff, 0x00, 0x00, 0x00, 0xf0, 0x0f])),
        ("GREEN", bytes([0x31, 0x00, 0xff, 0x00, 0x00, 0xf0, 0x0f])),
        ("BLUE", bytes([0x31, 0x00, 0x00, 0xff, 0x00, 0xf0, 0x0f])),
    ]
}

# Protocol 2: Triones / Simple BLE LED
# Format: [0x7E, cmd, ..., 0x7E] or with checksum
PROTOCOL_TRIONES = {
    "name": "Triones",
    "char": WRITE_CHAR_FF01,
    "commands": [
        ("ON", bytes([0x7E, 0x00, 0x01, 0x7F])),
        ("RED", bytes([0x7E, 0x07, 0x05, 0x03, 0xff, 0x00, 0x00, 0x00, 0x7E])),
        ("GREEN", bytes([0x7E, 0x07, 0x05, 0x03, 0x00, 0xff, 0x00, 0x00, 0x7E])),
    ]
}

# Protocol 3: Govee-like
# Format: [0x33, cmd, ..., checksum]
PROTOCOL_GOVEE = {
    "name": "Govee",
    "char": WRITE_CHAR_FF01,
    "commands": [
        ("ON", bytes([0x33, 0x01, 0x01])),
        ("RED", bytes([0x33, 0x05, 0x01, 0xff, 0x00, 0x00, 0x00])),
        ("GREEN", bytes([0x33, 0x05, 0x01, 0x00, 0xff, 0x00, 0x00])),
    ]
}

# Protocol 4: Raw RGB on FF01 (no header, just RGB)
PROTOCOL_RAW_RGB = {
    "name": "Raw RGB",
    "char": WRITE_CHAR_FF01,
    "commands": [
        ("RED", bytes([0xff, 0x00, 0x00])),
        ("GREEN", bytes([0x00, 0xff, 0x00])),
        ("BLUE", bytes([0x00, 0x00, 0xff])),
    ]
}

# Protocol 5: Try FF11 char instead
PROTOCOL_FF11 = {
    "name": "FF11 char",
    "char": WRITE_CHAR_FF11,
    "commands": [
        ("ON", bytes([0x71, 0x23, 0x0f])),
        ("RED", bytes([0x31, 0xff, 0x00, 0x00, 0x00, 0xf0, 0x0f])),
        ("GREEN", bytes([0x31, 0x00, 0xff, 0x00, 0x00, 0xf0, 0x0f])),
    ]
}

# Protocol 6: LEDENET with checksum
def lednet_checksum(cmd_bytes):
    cs = sum(cmd_bytes) & 0xFF
    return cs if cs != 0 else 1

PROTOCOL_LEDENET_CS = {
    "name": "LEDENET+checksum",
    "char": WRITE_CHAR_FF01,
    "commands": [
        ("ON", bytes([0x71, 0x23]) + bytes([lednet_checksum([0x71, 0x23])])),
        ("RED", bytes([0x31, 0xff, 0x00, 0x00, 0x00, 0xf0]) + bytes([lednet_checksum([0x31, 0xff, 0x00, 0x00, 0x00, 0xf0])])),
    ]
}

# Protocol 7: iDual / generic
PROTOCOL_IDUAL = {
    "name": "iDual",
    "char": WRITE_CHAR_FF01,
    "commands": [
        ("ON", bytes([0x00, 0x00, 0x01, 0x80, 0x80, 0x80, 0x19])),
        ("RED", bytes([0x56, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00])),
    ]
}

PROTOCOLS = [
    PROTOCOL_LEDENET,
    PROTOCOL_TRIONES,
    PROTOCOL_GOVEE,
    PROTOCOL_RAW_RGB,
    PROTOCOL_FF11,
    PROTOCOL_LEDENET_CS,
    PROTOCOL_IDUAL,
]

async def try_protocol(protocol_name, char_uuid, commands):
    print(f"\n{'='*60}")
    print(f"Testing protocol: {protocol_name}")
    print(f"Characteristic: {char_uuid}")
    print(f"{'='*60}")

    try:
        async with BleakClient(DEVICE_ADDR) as client:
            if not client.is_connected:
                print("❌ Failed to connect")
                return False

            print("✅ Connected\n")

            for cmd_name, cmd_bytes in commands:
                print(f"  Sending {cmd_name}: {cmd_bytes.hex(' ')}")
                try:
                    await client.write_gatt_char(char_uuid, cmd_bytes, response=True)
                    print(f"    ✓ Sent (response mode)")
                except Exception as e:
                    print(f"    ⚠ Response mode failed: {e}")
                    try:
                        await client.write_gatt_char(char_uuid, cmd_bytes, response=False)
                        print(f"    ✓ Sent (no-response mode)")
                    except Exception as e2:
                        print(f"    ❌ Both modes failed: {e2}")
                        continue

                print(f"    ⏳ Waiting 2s for LED response...")
                await asyncio.sleep(2)
                print(f"    👀 Did you see any change? (check LED strip)")
                print()

            return True

    except Exception as e:
        print(f"❌ Connection failed: {e}")
        return False

async def main():
    print("🔍 LED Strip Protocol Discovery Tool")
    print(f"Target device: {DEVICE_ADDR}\n")
    print("⚠️  Please watch the LED strip carefully for any response!\n")

    for protocol in PROTOCOLS:
        await try_protocol(
            protocol["name"],
            protocol["char"],
            protocol["commands"]
        )

    print("\n" + "="*60)
    print("📋 Summary: All protocols tested.")
    print("\nIf you saw ANY response, note which protocol worked.")
    print("If NO response at all, we need to reverse engineer the protocol.")

if __name__ == "__main__":
    asyncio.run(main())
