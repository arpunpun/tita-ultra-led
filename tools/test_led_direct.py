#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Mac 直連 LED 燈帶測試（跳過 HUD，直接用 BLE 送 TL$ 幀）。

依賴：pip3 install bleak
用法：/opt/homebrew/bin/python3 tools/test_led_direct.py
"""
import asyncio
import sys
from pathlib import Path

# 借用 hud_simulator 嘅 TL$ 編碼器
sys.path.insert(0, str(Path(__file__).resolve().parent))
import hud_simulator as hs

try:
    from bleak import BleakScanner, BleakClient
except ImportError:
    print("錯誤：未安裝 bleak")
    print("請執行：pip3 install bleak")
    sys.exit(1)

# 燈帶候選 UUID（鏡像 LedLink.cpp）
LED_SVC_FFE0 = "0000FFE0-0000-1000-8000-00805F9B34FB"
LED_CHR_FFE1 = "0000FFE1-0000-1000-8000-00805F9B34FB"
LED_SVC_FF00 = "0000FF00-0000-1000-8000-00805F9B34FB"

# 燈帶廣播名稱前綴
LED_PREFIXES = ["IOTBTCD", "TITA-LED", "LED-", "Govee", "Lux"]


async def scan_led_strip():
    """掃描 BLE 燈帶（10 秒）。"""
    print("掃描 BLE 燈帶（10 秒）...")
    devices = await BleakScanner.discover(timeout=10.0, return_adv=True)
    
    candidates = []
    for dev, adv in devices.values():
        name = adv.local_name or ""
        # 檢查名稱前綴
        for prefix in LED_PREFIXES:
            if name.startswith(prefix):
                candidates.append((dev, adv))
                print(f"  ✓ 找到: {name} [{dev.address}] RSSI={adv.rssi}")
                break
        # 或檢查服務 UUID
        if adv.service_uuids:
            for uuid in adv.service_uuids:
                if LED_SVC_FFE0 in uuid or LED_SVC_FF00 in uuid:
                    if not any(d.address == dev.address for d, _ in candidates):
                        candidates.append((dev, adv))
                        print(f"  ✓ 找到（UUID）: {name} [{dev.address}]")
                    break
    
    if not candidates:
        print("  ✗ 未找到燈帶（確保燈帶著電並喺範圍內）")
        return None
    
    return candidates[0][0]


async def test_effect(client, chr_uuid, effect_id, label, duration=3.0):
    """測試單個燈效。"""
    print(f"\n▶ {label} (effect={effect_id})")
    
    # 編碼 TL$ 幀
    seq = 0
    frame = hs.tl_encode_effect_preset(seq, effect_id)
    if not frame:
        print(f"  ✗ 編碼失敗")
        return
    
    print(f"  Frame: {frame.hex().upper()}")
    
    # 發送
    try:
        await client.write_gatt_char(chr_uuid, frame, response=False)
        print(f"  ✓ 已發送")
        await asyncio.sleep(duration)
    except Exception as e:
        print(f"  ✗ 發送失敗: {e}")


async def main():
    # 掃描
    device = await scan_led_strip()
    if not device:
        return
    
    print(f"\n連接 {device.name} [{device.address}]...")
    
    try:
        async with BleakClient(device) as client:
            print(f"  ✓ 已連接")
            
            # 探索服務
            print("\n探索服務...")
            target_chr = None
            for svc in client.services:
                print(f"  服務: {svc.uuid}")
                for chr in svc.characteristics:
                    print(f"    特徵: {chr.uuid} 屬性: {chr.properties}")
                    if "write" in chr.properties and not target_chr:
                        target_chr = chr.uuid
                        print(f"    ✓ 可寫特徵: {chr.uuid}")
            
            if not target_chr:
                print("  ✗ 未找到可寫特徵")
                return
            
            # 測試燈效序列
            print("\n" + "=" * 60)
            print("開始測試燈效（每個 3 秒）")
            print("=" * 60)
            
            # 1. 迎賓燈（藍）
            await test_effect(client, target_chr, 5, "迎賓燈（藍）")
            
            # 2. 充電流水（綠）
            await test_effect(client, target_chr, 6, "充電流水（綠）")
            
            # 3. AP 巡航（藍彩虹）
            await test_effect(client, target_chr, 14, "AP 巡航（藍彩虹）")
            
            # 4. 轉向燈左（綠閃）
            await test_effect(client, target_chr, 1, "轉向燈左（綠閃）")
            
            # 5. 轉向燈右（綠閃）
            await test_effect(client, target_chr, 2, "轉向燈右（綠閃）")
            
            # 6. 雙閃（黃呼吸）
            await test_effect(client, target_chr, 10, "雙閃（黃呼吸）")
            
            # 7. BSM 左（橙閃）
            await test_effect(client, target_chr, 3, "BSM 左（橙閃）")
            
            # 8. 車門開（黃閃）
            await test_effect(client, target_chr, 8, "車門開（黃閃）")
            
            # 9. AEB（橙紅閃）
            await test_effect(client, target_chr, 7, "AEB（橙紅閃）")
            
            # 10. 急剎車（紅快閃）
            await test_effect(client, target_chr, 9, "急剎車（紅快閃）")
            
            # 11. 關閉
            print("\n▶ 關閉所有效果")
            stop_frame = hs.tl_encode_stop(seq=99)
            await client.write_gatt_char(target_chr, stop_frame, response=False)
            print("  ✓ 已關閉")
            
            print("\n" + "=" * 60)
            print("測試完成！")
            
    except Exception as e:
        print(f"\n✗ 連接或測試失敗: {e}")
        import traceback
        traceback.print_exc()


if __name__ == "__main__":
    print("LED 燈帶直連測試（Mac BLE → 燈帶）")
    print("=" * 60)
    asyncio.run(main())
