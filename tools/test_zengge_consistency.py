#!/usr/bin/env python3
"""
Verify Python ↔ C++ Zengge encoding consistency.
Tests RGB→HSV conversion and frame encoding.
"""

import sys
sys.path.insert(0, '/Users/arpunpun/Project/tita_ultra_led/tools')

from hud_simulator import rgb_to_hsv, zengge_encode_frame, zengge_encode_static_hsv, zengge_encode_color, zengge_encode_power_on

def test_rgb_to_hsv():
    """Test RGB→HSV conversion matches Zengge's non-standard hue mapping."""
    print("=== RGB → HSV Conversion Test ===\n")

    # Calculate actual expected values based on the piecewise linear formula
    # Red(255,0,0) → 0° → 0x00
    # Green(0,255,0) → 120° → 0x3C (60)
    # Blue(0,96,255) → 217.4° → 0x95 (149) [not pure blue at 240°!]
    # Yellow(255,255,0) → 60° → 0x1E (30)
    # Orange(255,128,0) → 30° → 0x0F (15)

    test_cases = [
        # (name, r, g, b, expected_h, expected_s, expected_v)
        ("Red",     255, 0,   0,   0x00, 100, 100),
        ("Green",   0,   255, 0,   0x3C, 100, 100),  # 60 decimal
        ("Blue",    0,   96,  255, 0x95, 100, 100),  # 149 decimal (217.4°, not 240°!)
        ("White",   255, 255, 255, 0x00, 0,   100),  # sat=0
        ("Yellow",  255, 255, 0,   0x1E, 100, 100),  # 30 decimal
        ("Orange",  255, 128, 0,   0x0F, 100, 100),  # 15 decimal
    ]

    all_pass = True
    for name, r, g, b, exp_h, exp_s, exp_v in test_cases:
        h, s, v = rgb_to_hsv(r, g, b)
        h_ok = "✓" if h == exp_h else "✗"
        s_ok = "✓" if s == exp_s else "✗"
        v_ok = "✓" if v == exp_v else "✗"

        print(f"{name:8s} RGB({r:3d},{g:3d},{b:3d}) → HSV(0x{h:02X},0x{s:02X},0x{v:02X})")
        print(f"         Expected:         HSV(0x{exp_h:02X},0x{exp_s:02X},0x{exp_v:02X})  {h_ok}{s_ok}{v_ok}")

        if h != exp_h or s != exp_s or v != exp_v:
            all_pass = False
        print()

    return all_pass

def test_frame_encoding():
    """Test full frame encoding for key commands."""
    print("\n=== Frame Encoding Test ===\n")

    # Test 3B A1 static HSV (red)
    print("Test 1: 3B A1 Static HSV (Red, brightness=50%)")
    frame = zengge_encode_static_hsv(1, 0x00, 0x64, 0x64, 0x32)
    # payload = 3B A1 00 64 64 00 00 00 00 00 00 32
    payload = bytes.fromhex("3ba100646400000000000032")
    ck = sum(payload) & 0xFF
    body = bytes([0x0A]) + payload + bytes([ck])
    expected = bytes([0x00, 0x01, 0x80, 0x00, 0x00, len(body)-1, len(body)]) + body

    print(f"  Frame:    {frame.hex().upper()}")
    print(f"  Expected: {expected.hex().upper()}")
    match1 = frame == expected
    print(f"  Match: {'✓' if match1 else '✗'}\n")

    # Test RGB → 3B A1 (Green)
    print("Test 2: RGB(0,255,0) → 3B A1 (should map to hue=0x3C)")
    frame = zengge_encode_color(2, 0, 255, 0, brightness=0x32)
    # Should produce: 3B A1 3C 64 64 00 00 00 00 00 00 32
    payload = bytes.fromhex("3ba13c646400000000000032")
    ck = sum(payload) & 0xFF
    body = bytes([0x0A]) + payload + bytes([ck])
    expected = bytes([0x00, 0x02, 0x80, 0x00, 0x00, len(body)-1, len(body)]) + body

    print(f"  Frame:    {frame.hex().upper()}")
    print(f"  Expected: {expected.hex().upper()}")
    match2 = frame == expected
    print(f"  Match: {'✓' if match2 else '✗'}\n")

    # Test power on
    print("Test 3: Power ON (3B 23, brightness=50%)")
    frame = zengge_encode_power_on(3, brightness=0x32)
    # payload = 3B 23 00 00 00 00 00 00 00 32 00 00
    payload = bytes.fromhex("3b2300000000000000320000")
    ck = sum(payload) & 0xFF
    body = bytes([0x0A]) + payload + bytes([ck])
    expected = bytes([0x00, 0x03, 0x80, 0x00, 0x00, len(body)-1, len(body)]) + body

    print(f"  Frame:    {frame.hex().upper()}")
    print(f"  Expected: {expected.hex().upper()}")
    match3 = frame == expected
    print(f"  Match: {'✓' if match3 else '✗'}\n")

    return match1 and match2 and match3

if __name__ == "__main__":
    hsv_ok = test_rgb_to_hsv()
    frame_ok = test_frame_encoding()

    print("\n" + "="*50)
    if hsv_ok and frame_ok:
        print("✓ All tests passed! Python ↔ C++ encoding consistent.")
        sys.exit(0)
    else:
        print("✗ Some tests failed. Check output above.")
        sys.exit(1)
