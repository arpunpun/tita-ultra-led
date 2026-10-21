#!/usr/bin/env python3
"""
Test all 16 LED effects on Mac using Zengge IOTBT protocol
Based on 140-LED spec: /Users/arpunpun/Downloads/140_led_raw76.md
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
    print(f"    📥 NOTIFY: {data.hex(' ')}")

# HSV helpers
def hsv_to_payload(hue, sat=0x64, val=0x64):
    """Convert HSV to E1 03 Segment payload (1 segment, full strip)"""
    return bytes.fromhex(f"e1030001000001{hue:02x}{sat:02x}{val:02x}")

# Color definitions — Zengge hue 刻度 = 色相度數 ÷ 2（枱架 2026-10-19 五點目視釘死，
#   鏡像 src/LedLink.h::rgbToHsv；0x78 先係藍 240°，0xAA 實測出 340° 桃紅）
RED = 0x00
GREEN = 0x3C
BLUE = 0x78
YELLOW = 0x1C  # 估算：紅(00)到綠(3C)中間
ORANGE = 0x10  # 估算：偏紅
ORANGE_RED = 0x08  # 估算：橙紅
WHITE_HUE = 0x00
WHITE_SAT = 0x00  # 無飽和度 = 白色

async def test_static_color(client, name, hue, sat=0x64, val=0x64, duration=3):
    """Test static color"""
    print(f"\n{'='*60}")
    print(f"📤 Testing: {name}")
    print(f"   HSV: hue={hue:02x} sat={sat:02x} val={val:02x}")
    payload = hsv_to_payload(hue, sat, val)
    cmd = frame(payload)
    print(f"   Frame: {cmd.hex(' ')}")
    await client.write_gatt_char(WRITE_CHAR, cmd, response=True)
    print(f"   ⏳ Watch LED for {duration}s...")
    await asyncio.sleep(duration)

async def test_flash_effect(client, name, hue, sat, val, flash_count=5, interval=0.5):
    """Simulate flash effect by toggling on/off"""
    print(f"\n{'='*60}")
    print(f"📤 Testing: {name} (FLASH {flash_count}x)")
    for i in range(flash_count):
        # ON
        payload_on = hsv_to_payload(hue, sat, val)
        await client.write_gatt_char(WRITE_CHAR, frame(payload_on), response=True)
        print(f"   ⚡ Flash {i+1}/{flash_count} ON")
        await asyncio.sleep(interval)
        
        # OFF (set val=0)
        payload_off = hsv_to_payload(hue, sat, 0x00)
        await client.write_gatt_char(WRITE_CHAR, frame(payload_off), response=True)
        print(f"   ⚡ Flash {i+1}/{flash_count} OFF")
        await asyncio.sleep(interval)

async def test_breathing_effect(client, name, hue, sat, val, cycles=3, duration=6):
    """Simulate breathing by varying val"""
    print(f"\n{'='*60}")
    print(f"📤 Testing: {name} (BREATHING {cycles} cycles)")
    steps = 20
    step_time = duration / (cycles * steps * 2)
    
    for cycle in range(cycles):
        # Fade in
        for i in range(steps):
            v = int(val * i / steps)
            payload = hsv_to_payload(hue, sat, v)
            await client.write_gatt_char(WRITE_CHAR, frame(payload), response=True)
            await asyncio.sleep(step_time)
        
        # Fade out
        for i in range(steps, 0, -1):
            v = int(val * i / steps)
            payload = hsv_to_payload(hue, sat, v)
            await client.write_gatt_char(WRITE_CHAR, frame(payload), response=True)
            await asyncio.sleep(step_time)

async def main():
    print("🔍 Zengge IOTBT - All 16 LED Effects Test")
    print(f"Device: {DEVICE_ADDR}\n")
    print("⚠️  This test will run through all 16 effects from the spec.")
    print("⚠️  Dynamic effects (flash/breathing/flow) are simulated via software.")
    print("⚠️  Watch the LED strip carefully!\n")

    async with BleakClient(DEVICE_ADDR) as client:
        print("✅ Connected\n")

        # Subscribe to notifications
        await client.start_notify(NOTIFY_CHAR, notification_handler)
        print("✓ Subscribed to FF02\n")
        await asyncio.sleep(1)

        # Power ON
        print("="*60)
        print("📤 Power ON")
        power_on = frame(bytes.fromhex("3b2300000000000000320000"))
        await client.write_gatt_char(WRITE_CHAR, power_on, response=True)
        await asyncio.sleep(2)

        # Test all 16 effects
        effects = [
            # (name, type, hue, sat, val, params)
            ("1. TURN_LEFT - 左轉向燈 (綠色閃爍)", "flash", GREEN, 0x64, 0x64, {"count": 5, "interval": 0.5}),
            ("2. TURN_RIGHT - 右轉向燈 (綠色閃爍)", "flash", GREEN, 0x64, 0x64, {"count": 5, "interval": 0.5}),
            ("3. BSM_WARN - 盲區提醒 (橙色閃爍)", "flash", ORANGE, 0x64, 0x64, {"count": 5, "interval": 0.5}),
            ("4. BSM_STRONG - 盲區強提醒 (紅色閃爍)", "flash", RED, 0x64, 0x64, {"count": 5, "interval": 0.35}),
            ("5. WELCOME - 迎賓燈 (藍色)", "static", BLUE, 0x64, 0x64, {"duration": 3}),
            ("6. CHARGE_FLOW - 充電流水 (綠色)", "static", GREEN, 0x64, 0x64, {"duration": 3}),
            ("7. AEB - 碰撞預警 (橙紅極快閃爍)", "flash", ORANGE_RED, 0x64, 0x64, {"count": 5, "interval": 0.12}),
            ("8. DOOR_OPEN - 車門開啟 (黃色極快閃爍)", "flash", YELLOW, 0x64, 0x64, {"count": 5, "interval": 0.12}),
            ("9. HARD_BRAKE - 急剎車 (紅色極快閃爍)", "flash", RED, 0x64, 0x64, {"count": 5, "interval": 0.05}),
            ("10. HAZARD - 雙閃 (黃色呼吸)", "breathing", YELLOW, 0x64, 0x64, {"cycles": 3, "duration": 6}),
            ("11. AP_WEAK - AP手扶弱提醒 (藍色閃爍)", "flash", BLUE, 0x64, 0x64, {"count": 5, "interval": 0.5}),
            ("12. AP_STRONG - AP手扶強提醒 (橙色閃爍)", "flash", ORANGE, 0x64, 0x64, {"count": 5, "interval": 0.35}),
            ("13. AP_EXIT - 即將退出AP (紅色常亮)", "static", RED, 0x64, 0x64, {"duration": 3}),
            ("14. AP_CRUISE - AP輔助駕駛 (白色)", "static", WHITE_HUE, WHITE_SAT, 0x64, {"duration": 3}),
            ("15. OTA_PROGRESS - OTA進行中 (白色)", "static", WHITE_HUE, WHITE_SAT, 0x64, {"duration": 3}),
            ("16. CRUISE_STEADY - AP藍燈 (藍色呼吸)", "breathing", BLUE, 0x64, 0x64, {"cycles": 3, "duration": 6}),
        ]

        for effect in effects:
            name = effect[0]
            effect_type = effect[1]
            hue = effect[2]
            sat = effect[3]
            val = effect[4]
            params = effect[5]

            if effect_type == "static":
                await test_static_color(client, name, hue, sat, val, params.get("duration", 3))
            elif effect_type == "flash":
                await test_flash_effect(client, name, hue, sat, val, 
                                       params.get("count", 5), 
                                       params.get("interval", 0.5))
            elif effect_type == "breathing":
                await test_breathing_effect(client, name, hue, sat, val,
                                           params.get("cycles", 3),
                                           params.get("duration", 6))

        # Final summary
        print("\n" + "="*60)
        print("📋 All 16 effects tested!")
        print("\nNotes:")
        print("- Static colors: Direct HSV command")
        print("- Flash effects: Software simulation (ON/OFF toggle)")
        print("- Breathing effects: Software simulation (val fade)")
        print("\nIf effects look choppy, we need to find native effect commands.")
        print("Check Zengge protocol for E1 01 (effect mode) commands.")

if __name__ == "__main__":
    asyncio.run(main())
