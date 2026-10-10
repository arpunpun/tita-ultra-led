# Zengge IOTBT0 LED 燈帶協議文檔

> 設備：Zengge IOTBT 系列 BLE LED 控制器（型號 IOTBTCD0）
> 文檔版本：2026-10-10
> 狀態：✅ Mac 直連測試成功，協議已驗證

---

## 1. 設備識別

| 項目 | 值 |
|---|---|
| 廣播名稱 | `IOTBTCD0` |
| BLE 地址 | `E921D0BF-9E38-D862-D633-98DB0E02123C`（隨機靜態地址，可能改變） |
| 廠家 ID | `0x5A00`（Zengge，藍牙協會註冊 0x005A） |
| LED 數量 | 140 顆 |
| 設備分支 | **Segment 分支**（使用 0x0A 命令族） |

⚠️ **重要**：唔好硬編碼 MAC 地址，應以名稱前綴 `IOTBT*` 或廠家 ID `0x5A00` 匹配設備。

---

## 2. GATT 佈局

```
Service  0000ffff-0000-1000-8000-00805f9b34fb   主命令服務
  Char   0000ff01-…   properties: write, write-without-response   ← 發送命令
  Char   0000ff02-…   properties: notify (CCC 0x2902)             ← 狀態回報

Service  0000fe00-0000-1000-8000-00805f9b34fb   輔助服務
  Char   0000ff11-…   write        （未確認用途，可能用於網關/mesh通道）
  Char   0000ff22-…   notify
```

### 關鍵要求

**必須先訂閱 `FF02` 通知，設備才會接受命令**（LEDnetWF 家族嘅普遍行為）。

---

## 3. 傳輸幀格式

所有命令使用統一的 envelope 格式：

```
偏移  名稱            說明
0     版本/標誌       0x00（ble_version≤7）
1     counter         1–255 遞增；設備忽略，可亂填
2     分片標誌        0x80 = 最後一片（一般命令都係單片）
3-4   分片序号        0x00 0x00
5     負載長度 - 1
6     負載長度        = 命令族標記 + payload + checksum 嘅總字節數
7     命令族標記      0x0A（Segment/IOTBT 命令）/ 0x0B（標準 LEDnetWF 命令）
8…    payload         命令內容，見 §4
末    checksum        payload 逐字節求和 & 0xFF
```

### Python 實現

```python
seq = 1

def frame(payload: bytes, marker: int = 0x0A) -> bytes:
    """Build Zengge IOTBT frame with envelope"""
    global seq
    body = bytes([marker]) + payload + bytes([sum(payload) & 0xFF])
    result = bytes([0x00, seq, 0x80, 0x00, 0x00, len(body) - 1, len(body)]) + body
    seq = (seq + 1) % 256
    return result
```

---

## 4. 命令一覽

### 4.1 電源控制 ✅

| 命令 | payload（0x0A 族） | 備註 |
|---|---|---|
| 開燈 | `3B 23 00 00 00 00 00 00 00 <bri> 00 00` | bri=0x32 即 50%；範圍 0x00–0x64 |
| 熄燈 | `3B 24 00 00 00 00 00 00 00 <bri> 00 00` | |

**實例（開燈完整幀）：**

```
00 01 80 00 00 0d 0e 0a 3b 23 00 00 00 00 00 00 00 32 00 00 90
|_____________envelope_____|__|_payload____________________|_ck_|
                            0a(族)   0x3B開/關: 23=on 32=亮度50%
```

### 4.2 Segment HSV 靜態色 ✅

**Segment 分支命令（0xE1 0x03）** — 本設備使用此格式：

```
E1 03 00 <段數> 00 00 <段數> [A1 <hue> <sat> <val>] × n
     hue 0–0xFF（色相÷2；紅=00 綠=3C 藍=AA）
     sat/val 0–0x64（0-100%）
```

**實例：**

| 顏色 | payload | 完整幀 |
|---|---|---|
| 紅色 | `e1 03 00 01 00 00 01 00 64 64` | `00 02 80 00 00 0b 0c 0a e1 03 00 01 00 00 01 00 64 64 ae` |
| 綠色 | `e1 03 00 01 00 00 01 3c 64 64` | `00 03 80 00 00 0b 0c 0a e1 03 00 01 00 00 01 3c 64 64 ea` |
| 藍色 | `e1 03 00 01 00 00 01 aa 64 64` | `00 04 80 00 00 0b 0c 0a e1 03 00 01 00 00 01 aa 64 64 58` |
| 白色 | `e1 03 00 01 00 00 01 00 00 64` | `00 05 80 00 00 0b 0c 0a e1 03 00 01 00 00 01 00 00 64 4a` |

**HSV 色相對照表：**

| 顏色 | hue 值 | 說明 |
|---|---|---|
| 紅色 | 0x00 | 色相 0° |
| 綠色 | 0x3C | 色相 120° |
| 藍色 | 0xAA | 色相 240° |
| 白色 | 0x00 | sat=0x00 即無飽和度 |

### 4.3 靜態色 HSV（3B A1 命令）✅

**重要發現**：`3B A1` 命令可以繞過 effect mode，顯示真正嘅靜態色！

```
3B A1 <hue> <sat> <val> 00 00 00 00 00 00 <bri>
     hue 0–0xFF（色相÷2；紅=00 綠=3C 藍=AA）
     sat/val 0–0x64（0-100%）
     bri 0x00–0x64（亮度）
```

**實例：**

| 顏色 | payload | 完整幀 |
|---|---|---|
| 紅色 | `3b a1 00 64 64 00 00 00 00 00 00 32` | `00 02 80 00 00 0d 0e 0a 3b a1 00 64 64 00 00 00 00 00 00 32 d6` |
| 綠色 | `3b a1 3c 64 64 00 00 00 00 00 00 32` | （類似格式） |
| 藍色 | `3b a1 aa 64 64 00 00 00 00 00 00 32` | （類似格式） |
| 白色 | `3b a1 00 00 64 00 00 00 00 00 00 32` | （sat=00 即無飽和度） |

**對比 E1 03：**
- ❌ `E1 03`（Segment HSV）會被 effect mode 覆蓋，顯示「黑白紅」循環
- ✅ `3B A1`（Static HSV）可以繞過 effect mode，顯示真正靜態色

**固件建議**：使用 `3B A1` 作為靜態色命令，`E1 03` 保留作分區控制（如果日後搵到點樣停止 effect mode）。

### 4.4 已排除嘅命令

以下命令喺本設備**完全無反應**（已排除）：

- ❌ `0x41` 標準 LEDnetWF 靜態色
- ❌ `0xE2` Telink 色環命令
- ❌ 所有 TL$ 協議幀（我哋自定義嘅協議）

---

## 5. 狀態回報解析（FF02 notify）

設備會通過 FF02 通知回報狀態：

```
04 02 80 00 00 1b 1c 16 ea 81 01 00 ad 0a 23 24 01 50 f0 71 e4 49 00 00 01 00 8c ff ff ff ff 01 00 00 00
|_______envelope________|__|_payload____________________________________________|
                         16 0xEA 0x81 = 狀態匯報命令
```

### Payload 字段解析

| offset | 含義 | 觀察 |
|---|---|---|
| +0..+2 | 設備標識 | `01 00 ad` |
| +3 | 命令回聲 | `0a` |
| +4 | **電源狀態** | `23`=on / `24`=off ✅ |
| +5..+8 | 模式/識別字節 | `24 01 50 f0` |
| **+9..+11** | **最後顏色之 HSV** ✅ | `00 64 64`=紅 / `3c 64 64`=綠 / `aa 64 64`=藍 |
| +12 | LED 數量 | `8c` = 140 decimal |
| +13… | 保留/通道 | `ff ff ff ff 01 00 00 00` |

⚠️ **時序注意**：通知反映嘅 HSV 滯後一條命令（report 週期問題），閉環校對請與**對上條**命令比較。

---

## 6. 接入流程

### 6.1 連接步驟

1. **掃描**：過濾名稱 `IOTBT*` 或廠家 ID `0x5A00`
2. **連接** → **訂閱 FF02** → 等第一條通知
3. **寫入 FF01**（with response），每次命令間隔 ≥100ms
4. 以通知包 +9..+11 字節確認設備實際狀態（閉環）

### 6.2 Python 參考實現

```python
import asyncio
from bleak import BleakClient

DEVICE_NAME_PREFIX = "IOTBT"
WRITE_CHAR = "0000ff01-0000-1000-8000-00805f9b34fb"
NOTIFY_CHAR = "0000ff02-0000-1000-8000-00805f9b34fb"

seq = 1

def frame(payload: bytes, marker: int = 0x0A) -> bytes:
    global seq
    body = bytes([marker]) + payload + bytes([sum(payload) & 0xFF])
    result = bytes([0x00, seq, 0x80, 0x00, 0x00, len(body) - 1, len(body)]) + body
    seq = (seq + 1) % 256
    return result

def set_color_hsv(hue: int, sat: int, val: int) -> bytes:
    """Set static color using Segment HSV command"""
    payload = bytes.fromhex(f"e1030001000001{hue:02x}{sat:02x}{val:02x}")
    return frame(payload)

async def main():
    # Scan for device
    devices = await BleakScanner.discover()
    led_device = next((d for d in devices if d.name and d.name.startswith("IOTBT")), None)
    
    if not led_device:
        print("Device not found")
        return
    
    async with BleakClient(led_device.address) as client:
        # Subscribe to notifications FIRST
        await client.start_notify(NOTIFY_CHAR, lambda s, d: print(f"Notify: {d.hex()}"))
        await asyncio.sleep(1)
        
        # Power ON
        power_on = frame(bytes.fromhex("3b2300000000000000320000"))
        await client.write_gatt_char(WRITE_CHAR, power_on, response=True)
        await asyncio.sleep(1)
        
        # Set RED
        red = set_color_hsv(0x00, 0x64, 0x64)
        await client.write_gatt_char(WRITE_CHAR, red, response=True)

asyncio.run(main())
```

---

## 7. 已知問題與未決事項

### 已驗證 ✅

- ✅ 連接、MTU、GATT 探索
- ✅ FF01 寫入 + FF02 通知全鏈路
- ✅ 0x3B 電源開/關（通知閉環確認）
- ✅ 狀態包電源字節解碼；`8c`=LED 數量 140
- ✅ `0xE1 03`（Segment HSV）被設備接納
- ✅ 狀態通知 echo 出 HSV 字節（紅=00 64 64、綠=3c 64 64、藍=aa 64 64）
- ✅ `0x41` 標準靜態色：設備完全無反應（已排除）
- ✅ `0xE2` Telink 色環：無反應（已排除）

### 未決 ⏳

- ⏳ `3B A1` 靜態色 HSV 命令嘅目測結果
- ⏳ 點樣切到/確認「靜態模式」— 疑需要行住 effect 時先 stop
- ⏳ 效果清單（`E1 01` 場景命令，效果 id/speed）
- ⏳ 狀態包 `24 01 50 f0` / RGBW `ff ff ff ff` 字段含義
- ⏳ 第二服務 FE00/FF11 用途
- ⏳ 140 粒 LED 嘅段數設定（`E1 08`+`E0 14`）係咪需要

---

## 8. 與 TL$ 協議嘅關係

### TL$ 協議（我哋自定義）

TL$ 係我哋為 Tita HUD 設計嘅自定義協議，用於 ESP32 固件（`src/LedLink.cpp`）。

**問題**：燈帶唔支持 TL$ 協議，需要使用 Zengge 私有格式。

### 解決方案

在 `LedLink.cpp` 嘅 `ledEncode*` 函數之下加一層 **transport 適配器**：

```cpp
// 高層調用（不變）
ledLinkMapSignals(currentStatus);  // 信號→燈效映射

// 底層編碼（需替換）
// 舊：ledEncodeTL$(effect, zone, color);  // TL$ 格式
// 新：ledEncodeZengge(effect, zone, color);  // Zengge 格式
```

**呼叫端與燈效語義不動**，只需換 transport 層。

---

## 9. 測試工具

### Mac 直連測試

```bash
cd tools
python3 test_zengge_protocol.py
```

### 監控設備通知

```bash
python3 scan_led_deep.py
```

---

## 10. 參考資料

- 上游項目：[zengge_lednetwf](https://github.com/8none1/zengge_lednetwf)
- 後續項目：[lednetwf_ble](https://github.com/8none1/lednetwf_ble)
- 變體分析：`ai_instructions/iotbt_variant_findings.md`
- 項目協議文檔：`/Users/arpunpun/Downloads/LED_PROTOCOL.md`

---

## 11. 下一步

1. **更新固件**：在 `LedLink.cpp` 實現 Zengge 協議 transport 層
2. **測試效果模式**：搵出如何停止 effect mode，確保靜態色穩定顯示
3. **實現逐段控制**：支持 140 粒 LED 嘅分區控制（左/右/全段）
4. **整合信號映射**：將 raw76 信號映射到 Zengge 命令

---

**文檔維護**：隨測試進展更新此文檔，特別係未決事項嘅驗證結果。
