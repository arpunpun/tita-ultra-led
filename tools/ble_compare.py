#!/usr/bin/env python3
"""
BLE 雙路對比分析工具
====================
讀取 ble_dual_capture.py 輸出嘅 CSV，對比 TITA 同 TITA_BLE 兩路訊號，
搵出邊啲欄位一致（綠）邊啲唔一致（紅）。

使用：
    source tools/.venv/bin/activate
    python tools/ble_compare.py [tools/ble_capture.csv]
"""

import csv
import sys
from collections import defaultdict
from pathlib import Path

# 關鍵欄位（用來對比）
KEY_FIELDS = [
    "timeStamp", "gear", "uiSpeed", "distanceUnits",
    "uSOE", "uiRange", "battVoltage", "smoothBattCurrent",
    "displayOn", "isDarkMode", "lightSwitch", "lightingState",
    "indicatorLeft", "indicatorRight", "hazardLightRequest",
    "autopilotState", "fusedSpeedLimit",
    "doorStatusFL", "doorStatusFR", "doorStatusRL", "doorStatusRR",
    "doorStatusFrunk", "doorStatusTrunk",
    "tpmsLocation", "tpmsPressure",
    "steeringAngle", "driverBrakeApply", "vehicleHoldTelltaleOn",
    "blindSpotRearLeft", "blindSpotRearRight",
    "chargeStatus", "isHeatingBattery",
    "tempIdx", "temperature",
    "accelLongitudinal", "accelLateral",
]

# 欄位分類（用嚟標記紅綠）
FIELD_STATUS = {
    # 已證定案（綠）
    "timeStamp": "🟢",
    "gear": "🟢",
    "uiSpeed": "🟢",
    "distanceUnits": "🟡",  # DBC 極性衝突
    "uSOE": "🟢",
    "uiRange": "🟢",
    "battVoltage": "🟢",
    "smoothBattCurrent": "🟢",
    "displayOn": "🟢",
    "isDarkMode": "🟢",
    "lightSwitch": "🟢",
    "lightingState": "🟢",
    "indicatorLeft": "🟢",
    "indicatorRight": "🟢",
    "hazardLightRequest": "🟢",
    "autopilotState": "🟢",
    "fusedSpeedLimit": "🟢",
    "doorStatusFL": "🟢",
    "doorStatusFR": "🟢",
    "doorStatusRL": "🟢",
    "doorStatusRR": "🟢",
    "doorStatusFrunk": "🟢",
    "doorStatusTrunk": "🟢",
    "tpmsLocation": "🟢",
    "tpmsPressure": "🟢",
    "steeringAngle": "🟢",
    "driverBrakeApply": "🟢",
    "vehicleHoldTelltaleOn": "🟢",
    "blindSpotRearLeft": "🟢",
    "blindSpotRearRight": "🟢",
    "chargeStatus": "🟢",
    "isHeatingBattery": "🟢",
    "tempIdx": "🟢",
    "temperature": "🟢",
    # 未定案（紅）
    "isSunUp": "🔴",
    "accelPedalPos": "🔴",
    "tpmsSoftWarning": "🔴",
    "tpmsHardWarning": "🔴",
    "frontPower": "🔴",
    "rearPower": "🔴",
    "frontTorque": "🔴",
    "rearTorque": "🔴",
    "speedTestResult": "🔴",
    "accelLongitudinal": "🟡",  # 刻度未標
    "accelLateral": "🟡",
}


def load_csv(path: str) -> dict:
    """載入 CSV，按 source 分組"""
    data = defaultdict(list)
    with open(path, 'r', encoding='utf-8') as f:
        reader = csv.DictReader(f)
        for row in reader:
            source = row.get("source", "unknown")
            data[source].append(row)
    return data


def compare_frames(tita_rows: list, tita_ble_rows: list) -> dict:
    """對比兩路嘅欄位值"""
    # 按 timeStamp 配對
    tita_by_ts = {r["timeStamp"]: r for r in tita_rows if r.get("timeStamp")}
    tita_ble_by_ts = {r["timeStamp"]: r for r in tita_ble_rows if r.get("timeStamp")}

    # 搵共同 timeStamp
    common_ts = set(tita_by_ts.keys()) & set(tita_ble_by_ts.keys())

    stats = defaultdict(lambda: {"match": 0, "mismatch": 0, "missing": 0})

    for ts in sorted(common_ts):
        r1 = tita_by_ts[ts]
        r2 = tita_ble_by_ts[ts]

        for field in KEY_FIELDS:
            v1 = r1.get(field, "")
            v2 = r2.get(field, "")

            if v1 == "" or v2 == "":
                stats[field]["missing"] += 1
            elif v1 == v2:
                stats[field]["match"] += 1
            else:
                stats[field]["mismatch"] += 1

    return stats, len(common_ts)


def print_report(stats: dict, common_count: int):
    """輸出對比報告"""
    print("\n" + "=" * 70)
    print("📊 TITA vs TITA_BLE 訊號對比報告")
    print("=" * 70)
    print(f"\n共同時間戳配對數: {common_count}")
    print()

    # 分類統計
    green = []  # 一致
    yellow = []  # 部分一致或已知問題
    red = []  # 不一致

    for field, s in sorted(stats.items()):
        total = s["match"] + s["mismatch"] + s["missing"]
        if total == 0:
            continue

        match_rate = s["match"] / total * 100 if total > 0 else 0
        status = FIELD_STATUS.get(field, "⚪")

        row = {
            "field": field,
            "status": status,
            "match": s["match"],
            "mismatch": s["mismatch"],
            "missing": s["missing"],
            "rate": match_rate,
        }

        if s["mismatch"] == 0 and s["match"] > 0:
            green.append(row)
        elif s["mismatch"] > 0 and match_rate >= 50:
            yellow.append(row)
        elif s["mismatch"] > 0:
            red.append(row)
        else:
            yellow.append(row)

    # 輸出
    def print_section(title, rows, emoji):
        if not rows:
            return
        print(f"\n{emoji} {title}")
        print("-" * 70)
        print(f"{'欄位':<28} {'一致':>6} {'差異':>6} {'缺漏':>6} {'一致率':>8}")
        print("-" * 70)
        for r in rows:
            print(f"{r['status']} {r['field']:<26} {r['match']:>6} {r['mismatch']:>6} "
                  f"{r['missing']:>6} {r['rate']:>7.1f}%")

    print_section("已證定案（一致）", green, "🟢")
    print_section("已知問題（部分一致）", yellow, "🟡")
    print_section("未定案（差異大）", red, "🔴")

    # 總結
    print("\n" + "=" * 70)
    print("📋 總結")
    print("=" * 70)
    print(f"  🟢 一致欄位: {len(green)}")
    print(f"  🟡 部分一致: {len(yellow)}")
    print(f"  🔴 差異欄位: {len(red)}")

    if red:
        print("\n⚠️  差異欄位需要進一步調查：")
        for r in red:
            print(f"  - {r['field']}: {r['mismatch']} 次差異")


def print_raw_diff(tita_rows: list, tita_ble_rows: list, max_samples: int = 5):
    """輸出原始 hex 對比（前幾筆）"""
    print("\n" + "=" * 70)
    print("🔍 原始 Hex 對比（前 {} 筆共同時間戳）".format(max_samples))
    print("=" * 70)

    tita_by_ts = {r["timeStamp"]: r for r in tita_rows if r.get("timeStamp")}
    tita_ble_by_ts = {r["timeStamp"]: r for r in tita_ble_rows if r.get("timeStamp")}
    common_ts = sorted(set(tita_by_ts.keys()) & set(tita_ble_by_ts.keys()))[:max_samples]

    for ts in common_ts:
        r1 = tita_by_ts[ts]
        r2 = tita_ble_by_ts[ts]
        hex1 = r1.get("frame_hex", "")
        hex2 = r2.get("frame_hex", "")

        # 標記差異位元
        diff_markers = []
        for i in range(min(len(hex1), len(hex2))):
            if i < len(hex1) and i < len(hex2) and hex1[i] != hex2[i]:
                diff_markers.append(i)

        print(f"\n  TS={ts}")
        print(f"  TITA:     {hex1[:40]}...")
        print(f"  TITA_BLE: {hex2[:40]}...")
        if diff_markers:
            print(f"  差異位置: {len(diff_markers)} 個 byte 不同")


def main():
    csv_path = sys.argv[1] if len(sys.argv) > 1 else "tools/ble_capture.csv"

    if not Path(csv_path).exists():
        print(f"❌ 檔案不存在: {csv_path}")
        print("   請先執行 ble_dual_capture.py 擷取數據")
        sys.exit(1)

    print(f"📂 載入: {csv_path}")
    data = load_csv(csv_path)

    tita_rows = data.get("TITA", [])
    tita_ble_rows = data.get("TITA_BLE", [])

    print(f"  TITA:     {len(tita_rows)} 筆")
    print(f"  TITA_BLE: {len(tita_ble_rows)} 筆")

    if not tita_rows:
        print("\n⚠️  無 TITA 數據，只有 TITA_BLE")
        return
    if not tita_ble_rows:
        print("\n⚠️  無 TITA_BLE 數據，只有 TITA")
        return

    # 對比
    stats, common_count = compare_frames(tita_rows, tita_ble_rows)

    if common_count == 0:
        print("\n⚠️  無共同時間戳，無法對比")
        print("   可能原因：兩部發射器時間未同步")
        # 仍然輸出原始 hex 對比
        print_raw_diff(tita_rows, tita_ble_rows)
        return

    print_report(stats, common_count)
    print_raw_diff(tita_rows, tita_ble_rows)


if __name__ == "__main__":
    main()
