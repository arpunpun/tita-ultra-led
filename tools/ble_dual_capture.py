#!/usr/bin/env python3
"""
TITA / TITA_BLE 雙路 BLE Notify 擷取工具
=========================================
用途：同時連接 TITA（原廠發射器）同 TITA_BLE（V1.70），記錄兩路 76-byte raw notify，
      方便對比搵出邊啲欄位係「紅」（未定案）邊啲係「綠」（已證）。

使用：
    source tools/.venv/bin/activate
    python tools/ble_dual_capture.py [--duration 60] [--output log.csv]

UUID：
    TITA_BLE:
        Service:  4fafc201-1fb5-459e-8fcc-c5c9c331914b
        Char:     beb5483e-36e1-4688-b7f5-ea07361b26a8  (NOTIFY, 76-byte)
    TITA:
        需要掃描後自動探索（原廠發射器 UUID 可能唔同）
"""

import asyncio
import argparse
import csv
import sys
import time
from datetime import datetime
from pathlib import Path

try:
    from bleak import BleakClient, BleakScanner
    from bleak.backends.characteristic import BleakGATTCharacteristic
except ImportError:
    print("錯誤：未安裝 bleak。請執行：")
    print("  source tools/.venv/bin/activate")
    print("  pip install bleak")
    sys.exit(1)

# === V1.70 TITA_BLE UUID ===
TITA_BLE_SERVICE_UUID = "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
TITA_BLE_CHAR_UUID    = "beb5483e-36e1-4688-b7f5-ea07361b26a8"

# === 裝置名稱 ===
TITA_NAMES     = ["TITA", "TITA_ULTRA", "TITA_SENDER"]
TITA_BLE_NAME  = "TITA_BLE"
HUD_NAME       = "TITA-HUD-NAVI"  # 排除（HUD 自己嘅廣播）

# === VDF 欄位表（同 Raw76Codec.cpp 一致）===
VDF_FIELDS = [
    # (name, bit_offset, width, signed)
    ("protocolVer", 0, 3, False),
    ("messageType", 3, 2, False),
    ("isFastFrame", 5, 1, False),
    ("reservedUINT8", 8, 8, False),
    ("mapRegion", 16, 4, False),
    ("distanceUnits", 20, 1, False),
    ("drivetrainType", 21, 1, False),
    ("tpmsTypeAuto", 22, 1, False),
    ("rightHandDrive", 23, 1, False),
    ("exteriorColor", 24, 3, False),
    ("timeStamp", 32, 32, False),
    ("displayOn", 64, 1, False),
    ("isSunUp", 65, 1, False),
    ("isDarkMode", 66, 1, False),
    ("displayBrightness", 67, 7, False),
    ("activeTouchPoints", 74, 3, False),
    ("ambientLightEquipped", 77, 1, False),
    ("ambientLightColor", 80, 16, False),
    ("gear", 96, 3, False),
    ("pedalMap", 99, 2, False),
    ("trackModeState", 101, 2, False),
    ("hornSwitchPressed", 103, 1, False),
    ("sentryModeState", 104, 3, False),
    ("simpleLockStatus", 107, 2, False),
    ("locatedAtHome", 109, 1, False),
    ("locatedAtWork", 110, 1, False),
    ("locatedAtFavorite", 111, 1, False),
    ("hvacReqKeepClimateOn", 112, 2, False),
    ("vehicleHeading", 114, 9, False),
    ("uiSpeed", 128, 9, False),
    ("steeringAngle", 137, 14, False),
    ("accelPedalPos", 151, 8, False),
    ("driverBrakeApply", 159, 1, False),
    ("brakePark", 160, 3, False),
    ("vehicleHoldTelltaleOn", 163, 1, False),
    ("tpmsTellTale", 164, 2, False),
    ("tractionControlMode", 166, 3, False),
    ("vdcTelltaleFlash", 169, 1, False),
    ("vdcTelltaleOn", 170, 1, False),
    ("tcTelltaleFlash", 171, 1, False),
    ("tcTelltaleOn", 172, 1, False),
    ("telltaleLimRegen", 173, 1, False),
    ("indicatorLeft", 176, 2, False),
    ("indicatorRight", 178, 2, False),
    ("hazardLightRequest", 180, 4, False),
    ("blindSpotRearLeft", 184, 2, False),
    ("blindSpotRearRight", 186, 2, False),
    ("brakeLightStatus", 188, 2, False),
    ("lightingState", 192, 4, False),
    ("lightSwitch", 196, 3, False),
    ("highBeamRequest", 199, 2, False),
    ("autoHighBeamEnabled", 201, 1, False),
    ("highBeamStatus", 202, 2, False),
    ("frontFogStatus", 204, 1, False),
    ("rearFogStatus", 205, 2, False),
    ("courtesyLightRequest", 207, 1, False),
    ("autopilotState", 208, 4, False),
    ("autopilotHandsOnState", 212, 4, False),
    ("fusedSpeedLimit", 216, 5, False),
    ("accState", 221, 1, False),
    ("autoparkReady", 222, 1, False),
    ("forwardCollisionWarning", 224, 2, False),
    ("laneDepartureWarning", 226, 3, False),
    ("sideCollisionAvoid", 229, 2, False),
    ("sideCollisionInhibit", 231, 1, False),
    ("sideCollisionWarning", 232, 2, False),
    ("tcControlLightState", 240, 3, False),
    ("tcControlDistance", 243, 8, False),
    ("doorStatusFL", 256, 1, False),
    ("doorStatusFR", 257, 1, False),
    ("doorStatusRL", 258, 1, False),
    ("doorStatusRR", 259, 1, False),
    ("doorStatusFrunk", 260, 1, False),
    ("doorStatusTrunk", 261, 1, False),
    ("driverUnbuckled", 264, 1, False),
    ("passengerUnbuckled", 265, 1, False),
    ("rearLeftUnbuckled", 266, 1, False),
    ("rearCenterUnbuckled", 267, 1, False),
    ("rearRightUnbuckled", 268, 1, False),
    ("swcLeftButton", 272, 3, False),
    ("swcleftScroll", 275, 2, False),
    ("swcRightButton", 280, 3, False),
    ("swcRightScroll", 283, 2, False),
    ("battVoltage", 288, 16, False),
    ("smoothBattCurrent", 304, 16, True),
    ("uiRange", 320, 10, False),
    ("uSOE", 330, 7, False),
    ("speedTestResult", 337, 10, False),
    ("isHeatingBattery", 352, 1, False),
    ("chargeStatus", 354, 3, False),
    ("chargeHoursRemaining", 357, 12, False),
    ("TPMSLocation", 384, 2, False),
    ("tpmsPressure", 386, 8, False),
    ("tpmsSoftWarning", 394, 1, False),
    ("tpmsHardWarning", 395, 1, False),
    ("brakeTemp", 400, 10, False),
    ("tempIdx", 416, 3, False),
    ("temperature", 419, 11, False),
    ("accelLongitudinal", 432, 8, True),
    ("accelLateral", 440, 8, True),
    ("frontPower", 448, 11, False),
    ("frontTorque", 459, 13, False),
    ("frontStatorTemp", 472, 8, False),
    ("rearPower", 480, 11, False),
    ("rearTorque", 491, 13, False),
    ("rearStatorTemp", 504, 8, False),
    ("kwhChargeTotal", 512, 32, False),
    ("kwhDischargeTotal", 544, 32, False),
    ("odometer", 576, 32, False),
]


def vdf_get(frame: bytes, bit_offset: int, width: int, signed: bool) -> int:
    """從 76-byte frame 抽取欄位值（LSB-first）"""
    v = 0
    for k in range(width):
        b = bit_offset + k
        byte_idx = b >> 3
        bit_idx = b & 7
        if byte_idx < len(frame):
            v |= ((frame[byte_idx] >> bit_idx) & 1) << k
    if signed and width > 0 and width < 32 and (v >> (width - 1)) & 1:
        v -= (1 << width)
    return v


def decode_frame(frame: bytes) -> dict:
    """解碼 76-byte frame 成欄位字典"""
    if len(frame) != 76:
        return {}
    result = {}
    for name, bit, width, signed in VDF_FIELDS:
        result[name] = vdf_get(frame, bit, width, signed)
    return result


def format_hex(data: bytes) -> str:
    """格式化為 hex 字串"""
    return data.hex().upper()


def format_timestamp(ts: int) -> str:
    """Unix timestamp → 可讀時間"""
    if ts == 0:
        return "N/A"
    return datetime.fromtimestamp(ts).strftime("%H:%M:%S")


class DualCapture:
    def __init__(self, output_path: str, duration: int):
        self.output_path = output_path
        self.duration = duration
        self.start_time = None
        self.csv_writer = None
        self.csv_file = None
        self.tita_client = None
        self.tita_ble_client = None
        self.tita_char = None
        self.tita_ble_char = None
        self.frame_count = {"TITA": 0, "TITA_BLE": 0}
        self.lock = asyncio.Lock()

    def init_csv(self):
        """初始化 CSV 檔案"""
        self.csv_file = open(self.output_path, 'w', newline='', encoding='utf-8')
        fieldnames = [
            "timestamp_ms", "source", "frame_hex",
            "timeStamp", "gear", "uiSpeed", "distanceUnits",
            "uSOE", "uiRange", "battVoltage", "smoothBattCurrent",
            "displayOn", "isDarkMode", "lightSwitch", "lightingState",
            "indicatorLeft", "indicatorRight", "hazardLightRequest",
            "autopilotState", "fusedSpeedLimit",
            "doorBits", "tpmsLocation", "tpmsPressure",
        ]
        self.csv_writer = csv.DictWriter(self.csv_file, fieldnames=fieldnames)
        self.csv_writer.writeheader()
        self.csv_file.flush()

    def write_row(self, source: str, frame: bytes):
        """寫一行 CSV"""
        decoded = decode_frame(frame)
        elapsed_ms = int((time.time() - self.start_time) * 1000) if self.start_time else 0

        door_bits = (
            (decoded.get("doorStatusFL", 0) << 0) |
            (decoded.get("doorStatusFR", 0) << 1) |
            (decoded.get("doorStatusRL", 0) << 2) |
            (decoded.get("doorStatusRR", 0) << 3) |
            (decoded.get("doorStatusFrunk", 0) << 4) |
            (decoded.get("doorStatusTrunk", 0) << 5)
        )

        row = {
            "timestamp_ms": elapsed_ms,
            "source": source,
            "frame_hex": format_hex(frame),
            "timeStamp": decoded.get("timeStamp", 0),
            "gear": decoded.get("gear", 0),
            "uiSpeed": decoded.get("uiSpeed", 0),
            "distanceUnits": decoded.get("distanceUnits", 0),
            "uSOE": decoded.get("uSOE", 0),
            "uiRange": decoded.get("uiRange", 0),
            "battVoltage": decoded.get("battVoltage", 0),
            "smoothBattCurrent": decoded.get("smoothBattCurrent", 0),
            "displayOn": decoded.get("displayOn", 0),
            "isDarkMode": decoded.get("isDarkMode", 0),
            "lightSwitch": decoded.get("lightSwitch", 0),
            "lightingState": decoded.get("lightingState", 0),
            "indicatorLeft": decoded.get("indicatorLeft", 0),
            "indicatorRight": decoded.get("indicatorRight", 0),
            "hazardLightRequest": decoded.get("hazardLightRequest", 0),
            "autopilotState": decoded.get("autopilotState", 0),
            "fusedSpeedLimit": decoded.get("fusedSpeedLimit", 0),
            "doorBits": door_bits,
            "tpmsLocation": decoded.get("TPMSLocation", 0),
            "tpmsPressure": decoded.get("tpmsPressure", 0),
        }
        self.csv_writer.writerow(row)
        self.csv_file.flush()

    def on_notify(self, source: str):
        """返回 notify 回調函數"""
        def callback(sender: BleakGATTCharacteristic, data: bytearray):
            frame = bytes(data)
            self.frame_count[source] += 1
            decoded = decode_frame(frame)
            ts = decoded.get("timeStamp", 0)

            # 終端機即時輸出
            speed = decoded.get("uiSpeed", 0)
            gear_raw = decoded.get("gear", 0)
            gear_map = {1: "P", 2: "R", 3: "N", 4: "D"}
            gear = gear_map.get(gear_raw, "?")
            soc = decoded.get("uSOE", 0)
            lights = decoded.get("lightSwitch", 0)
            lights_map = {0: "AUTO", 1: "ON", 2: "PARK", 3: "OFF", 4: "SNA"}
            lights_str = lights_map.get(lights, "?")

            print(f"[{source:8s}] #{self.frame_count[source]:4d} "
                  f"TS={format_timestamp(ts)} "
                  f"Gear={gear} Speed={speed:3d} SoC={soc:3d}% "
                  f"Light={lights_str} "
                  f"Hex={frame[:8].hex().upper()}...")

            # 寫 CSV
            self.write_row(source, frame)

        return callback

    async def scan_devices(self) -> tuple:
        """掃描 BLE 裝置，返回 (tita_addr, tita_ble_addr)"""
        print("🔍 掃描 BLE 裝置（5 秒）...")
        devices = await BleakScanner.discover(timeout=5.0, return_adv=True)

        tita_addr = None
        tita_ble_addr = None

        for addr, (dev, adv) in devices.items():
            name = dev.name or "Unknown"
            # 排除 HUD 自己
            if name == HUD_NAME:
                continue

            if name in TITA_NAMES and tita_addr is None:
                tita_addr = addr
                print(f"  ✅ 找到 TITA: {name} [{addr}]")
            elif name == TITA_BLE_NAME and tita_ble_addr is None:
                tita_ble_addr = addr
                print(f"  ✅ 找到 TITA_BLE: {name} [{addr}]")

            # 檢查 service UUID
            if adv.service_uuids:
                for uuid in adv.service_uuids:
                    if uuid.lower() == TITA_BLE_SERVICE_UUID.lower():
                        if tita_ble_addr is None:
                            tita_ble_addr = addr
                            print(f"  ✅ 找到 TITA_BLE (by service): {name} [{addr}]")

        return tita_addr, tita_ble_addr

    async def connect_tita_ble(self, address: str):
        """連接 TITA_BLE 並訂閱 notify"""
        print(f"\n🔗 連接 TITA_BLE [{address}]...")
        self.tita_ble_client = BleakClient(address, timeout=10.0)
        await self.tita_ble_client.connect()
        print(f"  ✅ 已連接 TITA_BLE")

        # 探索服務
        services = self.tita_ble_client.services
        for svc in services:
            print(f"  Service: {svc.uuid}")
            for char in svc.characteristics:
                print(f"    Char: {char.uuid} [{','.join(char.properties)}]")

        # 訂閱 notify
        try:
            await self.tita_ble_client.start_notify(
                TITA_BLE_CHAR_UUID,
                self.on_notify("TITA_BLE")
            )
            print(f"  ✅ 已訂閱 TITA_BLE notify ({TITA_BLE_CHAR_UUID})")
        except Exception as e:
            print(f"  ❌ 訂閱 TITA_BLE 失敗: {e}")

    async def connect_tita(self, address: str):
        """連接 TITA 並嘗試訂閱 notify（需要探索 UUID）"""
        print(f"\n🔗 連接 TITA [{address}]...")
        self.tita_client = BleakClient(address, timeout=10.0)
        await self.tita_client.connect()
        print(f"  ✅ 已連接 TITA")

        # 探索服務，尋找 notify 特徵
        notify_char = None
        services = self.tita_client.services
        for svc in services:
            print(f"  Service: {svc.uuid}")
            for char in svc.characteristics:
                props = char.properties
                print(f"    Char: {char.uuid} [{','.join(props)}]")
                if "notify" in props and notify_char is None:
                    notify_char = char

        if notify_char:
            try:
                await self.tita_client.start_notify(
                    notify_char.uuid,
                    self.on_notify("TITA")
                )
                print(f"  ✅ 已訂閱 TITA notify ({notify_char.uuid})")
            except Exception as e:
                print(f"  ❌ 訂閱 TITA 失敗: {e}")
        else:
            print(f"  ⚠️  TITA 無 notify 特徵")

    async def run(self):
        """主執行流程"""
        self.start_time = time.time()
        self.init_csv()

        print("=" * 60)
        print("TITA / TITA_BLE 雙路 BLE Notify 擷取工具")
        print("=" * 60)
        print(f"📁 輸出: {self.output_path}")
        print(f"⏱️  時長: {self.duration} 秒")
        print()

        # 掃描
        tita_addr, tita_ble_addr = await self.scan_devices()

        if not tita_addr and not tita_ble_addr:
            print("\n❌ 未找到任何 TITA 或 TITA_BLE 裝置")
            print("   請確認：")
            print("   1. 發射器已開機並廣播")
            print("   2. Mac 藍牙已開啟")
            print("   3. 裝置在範圍內")
            return

        # 連接
        tasks = []
        if tita_ble_addr:
            tasks.append(self.connect_tita_ble(tita_ble_addr))
        if tita_addr:
            tasks.append(self.connect_tita(tita_addr))

        if tasks:
            await asyncio.gather(*tasks, return_exceptions=True)

        print("\n" + "=" * 60)
        print("📡 開始擷取... (Ctrl+C 停止)")
        print("=" * 60 + "\n")

        # 等待指定時長
        try:
            await asyncio.sleep(self.duration)
        except asyncio.CancelledError:
            pass

        # 統計
        print("\n" + "=" * 60)
        print("📊 擷取統計")
        print("=" * 60)
        print(f"  TITA:     {self.frame_count['TITA']} 幀")
        print(f"  TITA_BLE: {self.frame_count['TITA_BLE']} 幀")
        print(f"  輸出檔:   {self.output_path}")

        # 清理
        if self.tita_client and self.tita_client.is_connected:
            await self.tita_client.disconnect()
        if self.tita_ble_client and self.tita_ble_client.is_connected:
            await self.tita_ble_client.disconnect()
        if self.csv_file:
            self.csv_file.close()

        print("\n✅ 完成")


async def main():
    parser = argparse.ArgumentParser(description="TITA / TITA_BLE 雙路 BLE 擷取")
    parser.add_argument("--duration", "-d", type=int, default=60,
                        help="擷取時長（秒），預設 60")
    parser.add_argument("--output", "-o", type=str, default="tools/ble_capture.csv",
                        help="輸出 CSV 路徑，預設 tools/ble_capture.csv")
    args = parser.parse_args()

    capture = DualCapture(args.output, args.duration)
    try:
        await capture.run()
    except KeyboardInterrupt:
        print("\n\n⚠️  使用者中斷")
    finally:
        if capture.csv_file:
            capture.csv_file.close()


if __name__ == "__main__":
    asyncio.run(main())
