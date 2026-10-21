# Zengge IOTBT0 LED 燈帶協議文檔

> 設備：Zengge IOTBT 系列 BLE LED 控制器（型號 IOTBTCD0）
> 文檔版本：2026-10-12（新增 §12 枱架取證；§4.3 嘅「3B A1 出靜態色」結論已被目視推翻）
> 狀態：⚠️ **命令鏈路已通、輸出未通** — 控制器會 ack 並改自己嘅狀態字段，但燈珠從未顯示任一靜態色；詳見 §12

---

## 1. 設備識別

| 項目 | 值 |
|---|---|
| 廣播名稱 | `IOTBTCD0` |
| BLE 地址（真） | `08:65:f0:20:8c:d0` — 2026-10-12 由 ESP NimBLE 掃描直接讀到（`[LED] 候選燈帶: IOTBTCD0 (08:65:f0:20:8c:d0)`），係 public address，唔會變 |
| BLE 地址（macOS 視角） | `E921D0BF-9E38-D862-D633-98DB0E02123C` — **CoreBluetooth 對 external device 嘅隨機 identifier，唔係設備 MAC**；兩個「地址」指同一條帶，唔代表 NVS 入面嘅 MAC 過期 |
| 廠家 ID | `0x5A00`（Zengge，藍牙協會註冊 0x005A） |
| LED 數量 | **未坐實**：狀態包 `+16` 一粒，舊樣本 `8c`=140、2026-10-19 樣本 `b4`=180 ⇒ 呢欄可能係分段／IC 計數而唔係燈珠數，見 §5 |
| GATT 屬性（實測） | `FF01` = `write` + `write-without-response`；`FF02` = `notify`；另有 `FF11`（同 FF01 形態）／`FF22`（notify） |
| 設備分支 | **Segment 分支**（使用 0x0A 命令族） |

⚠️ **重要**：唔好硬編碼 MAC 地址，應以名稱前綴 `IOTBT*` 或廠家 ID `0x5A00` 匹配設備。
⚠️ **BLE 係 point-to-point**：一條帶同一時刻只能俾 **一個 central** 連住。Mac 同 ESP 搶邊個連到，邊個先連；連住之後另一方掃描就睇唔到（或睇到但連唔上）。呢個係 2026-10-12 排查「固件連唔上」嘅真正原因，唔係協議問題。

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

⚠️ 呢條係**繼承自上游項目嘅假設，本項目從未做過「唔訂閱」對照實驗**；我哋所有測試都係先訂閱再寫，所以「訂閱係前提」未證實。實際觀察到嘅係：訂閱後先會收到 report，write 一直有 ack。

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

### 4.2 Segment HSV 命令層 ✅（像素層見 §12，未證實）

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
| 紅色 | 0x00 | 色相 0° ✅ 2026-10-19 目視 |
| 琥珀/橙 | 0x0A | 色相 20° ✅ 2026-10-19 目視 |
| 綠色 | 0x3C | 色相 120° ✅ 2026-10-19 目視 |
| 藍色 | **0x78** | 色相 240° ✅ 2026-10-19 目視 |
| 桃紅 | 0xAA | 色相 340° ✅ 2026-10-19 目視（**舊表呢行寫「藍＝0xAA」係錯**） |
| 白色 | 0x00 | sat=0x00 即無飽和度 ⚠ 枱架兩送（seq 0／1）皆「照藍」⇒ s=0 疑為死值，未收口 |

=> 五粒實測點全部落喺同一條直線：**色相角度 ＝ hue 位元組 × 2**（0→0°、0x0A→20°、0x3C→120°、0x78→240°、0xAA→340°）。
=> 所以舊表「藍=0xAA」係將 340° 桃紅當藍；呢個錯傳落固件 `LedLink.h::rgbToHsv()`，佢以「Blue(240°)→0xAA」為前提砌咗分段線性映射 ⇒ h≥120° 全段換算錯（送藍出桃紅）。

**幀大小上限（2026-10-12 實測）**：`E1 03` 每段 +3 B，全帶 140 段 ⇒ payload ≈ 437 B，**大過協商後 MTU，bleak 直接 `ValueError`；70 段（≈227 B）先至寫得入**。
=> 就算 `E1 03` 係正確路徑，**一次寫唔到 140 段**；要嘛分段推送，要嘛改用 `3B A1` 呢類全帶命令。
=> 固件側另外有 `LedLink.h::MAX_FRAME = 7 + 1 + MAX_PAYLOAD(64) + 1 = 73`，payload 上限 64 B ⇒ **而家呢版固件根本編唔出 70 段幀**；要走呢條路要同時加大 ring＋buffer（約 +1.2 KB 內部 RAM）。

### 4.3 靜態色 HSV（3B A1 命令）✅ 2026-10-19 枱架目視證實（solo 幀直達燈珠）

**2026-10-19 定案**：本節 §130 嗰句「已被目視推翻」係**錯**，錯因見下方「食幀」段。實證（`tools/led_fx_step_once.py`，一條連線得一条幀、逐格目視判詞）：
`h=00`→全紅、`h=3c`→全綠、`h=78`→全藍、`h=aa`→桃紅、`h=0a`→琥珀 ⇒ **`3B A1` 確實繞過 effect mode 出靜態色，且色相跟 `hue×2` 度**。

```
3B A1 <hue> <sat> <val> 00 00 00 00 00 00 <bri>
     hue 0–0xFF（色相＝hue×2 度；紅=00 綠=3C 藍=78 桃紅=AA）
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

**客觀事實（2026-10-12，Mac 直連、逐條慢速送、15 s/格）：**
- ✅ `3B A1` **有 ack**，且 FF02 report 嘅 +9..+11 HSV 字段會跟命令改 ⇒ 控制器**收咗並記住**左呢個色。
- ❌ 用家目視：從未見過任何一格「全帶同一色」。見到嘅只有**空間上重複**嘅 pattern（`藍綠綠藍綠藍綠…`、`黑白紅黑白紅…`）。
- ⚠ **2026-10-19 覆核**：上面呢條 ❌ 唔能當判詞——該輪工具係**一條連線連送多條幀**，而 2026-10-19 實測到「同一條幀第一送唔著、重送先著」，即係旧數據大部分係**未落地嘅幀 ＋ 設備自演示 pattern** 混埋一齊；呢條唔再支持「3B A1 出唔到靜態色」。旧「空間重複 pattern」本身仍未解釋（要嘛係控制器 default 演示，要嘛係 `E1 03` 段幀留低嘅狀態），未收口。

**食幀（2026-10-19 新帳，本節最重要）**：`FF01` 用 **Write Command（write-without-response）** 送 `3B A1` 大約**一半機會靜默唔著**，且著唔著同 envelope `seq`、同有冇陪 `3B 23` 都唔成比例（`solo_green` seq=0 著、`combo_green` seq=1 唔著、`static_blue` 兩送先著）。
=> 判詞紀律：**「冇變」唔係判詞，一定要重送一次**；而「冇 report」對色幀永遠冇意義（色幀構造上不報告）。
=> 固件含意：`LedLink.cpp::ledDrainRing()` 而家正正係 `writeValue(..., false)` 無 ack 無重試 ⇒ 板上「幀有送、燈帶唔反應」有一大半係呢條傳輸層，唔係色映射。

**两者对比（更新後）**：`E1 03` 同 `3B A1` 嘅枱架目視結果**冇可區别差異**（都係重複 pattern / 唔出靜態色），所以「用 3B A1 取代 E1 03 就能出靜態色」呢個固件決策**前提唔成立**；換編碼之前必須先做 §12 嘅一錘定音測試。

### 4.4 命令支援清單（2026-10-12 `--ack-scan` 48 條候選 + `--param-sweep` 80 格實測）

**有 ack / 被接納**（0x0A 族；ack = FF02 有回，或 report 字段有變）：

| 命令 | 結果 |
|---|---|
| `3B 23` / `3B 24` | 開 / 熄；report +4 字節隨之變 `23`/`24`。`3B 24` 有**明確枱架目視證據：即刻全黑** ⇒ 控制器確實 gate 住輸出 |
| `3B 25` | **電源翻轉（toggle）**，非獨立功能（param-sweep p=00..0f 無差異，每次令 +4 喺 23/24 之間跳） |
| `3B A1` / `3B A2` | 有 ack；report +9..+11 HSV 跟命令變 |
| `E1 02` / `E1 04` / `E1 06` / `E1 09` | 有 ack（`E1 02`/`E1 04`/`E1 09` param-sweep：用家「冇，完全冇反應」） |
| `E1 03` | 有 ack（Segment HSV，見 §4.2） |
| `E1 0b` | 有 ack 但**狀態零變化**（用家：「同之前完全一樣」）；實作咗但枱架不可見 ⇒ 語意未定 |

**完全無 ack / 已排除：**

- ❌ `0x0B` LEDnetWF 標準命令族（`--static-hunt` 試晒 `41` 等）— **一條 ack 都冇**，可當呢條帶根本唔行 0x0B 支路
- ❌ `0x41` 標準 LEDnetWF 靜態色
- ❌ `0xE2` Telink 色環命令
- ❌ 所有 TL$ 協議幀（我哋自定義嘅協議）

⚠️ 判「有冇實作」**唔可以淨靠「冇 notify」**：report 只在狀態變化時先爆（見 §5 修正）。正確做法係睇 FF02 有冇 echo，再加目視。

---

## 5. 狀態回報解析（FF02 notify）

### ⚠️ 通知語意（2026-10-12 修正，關係到成排結論嘅對錯）

FF02 report **只在設備自身狀態發生變化時先送出**（report-on-change），並唔係每條 write 都回一條 ack。因此：

- **收到 report ⇒ 狀態真係變咗**（係強證據）。
- **冇收到 report ⇒ 只能話「狀態冇變」**，**唔能**推論「命令唔支援」。舊文檔同我哋 10-10 嘅判斷有一部分正正踩咗呢個坑（把無 notify 當無實作）。
- 判「實作與否」嘅正確組合：①有 ack/report，或 ②report 字段有變，或 ③枱架目視有變化 — 三者其中一個。

設備會通過 FF02 通知回報狀態。**兩份實測樣本逐字節對齊**（下面 A 係舊稿，B 係 2026-10-19 Mac `bleak` 原樣捕獲，35 字节）：

```
A  04 02 80 00 00 1b 1c | 16 ea 81 01 00 ad 0a 23 24 01 50 f0 71 e4 49 00 00 01 00 8c ff ff ff ff 01 00 00 00
B  04 10 80 00 00 1b 1c | 16 ea 81 01 00 ad 0a 23 25 6e 50 f0 00 64 64 00 00 02 00 b4 ff ff ff ff 02 00 00 02
|______envelope_______|   |________payload(0x1c=28 B，結尾一粒係校验)______|
                         16 0xEA 0x81 = 狀態匯報命令
```

### Payload 字段解析（錨定喺 `01 00 ad`，唔係 buffer 頭）

| offset | 含義 | 觀察 |
|---|---|---|
| +0..+2 | 設備標識 | `01 00 ad`（兩份相同） |
| +3 | 命令回聲 | `0a` |
| +4 | **電源狀態** | `23`=on / `24`=off ✅（固件＋Mac 兩邊都即時反映，冇滯後） |
| +5..+8 | 模式/識別字節 | A `24 01 50 f0` / B `25 6e 50 f0` ⇒ **+5、+6 兩粒會唔同 ⇒ 未定語義（型号／IC 代碼候選，未收口）** |
| **+9..+11** | **最後顏色之 HSV** ✅ | `00 64 64`=紅 / `3c 64 64`=綠 / `aa 64 64`=藍 |
| +12..+15 | 未知 | A `00 00 01 00` / B `00 00 02 00` |
| **+16** | **LED 數量** | A `8c`=140 / B `b4`=**180** ⇒ 舊稿寫喺 +12 係**錯**，由呢度先係計數 |
| +17..+20 | 通道/分段 | 兩份都 `ff ff ff ff` |
| +21… | 保留 | A `01 00 00 00` / B `02 00 00 02` |

⚠️ **envelope 第二粒**（A `02`／B `10`）係**設備自己嘅 report 計數器**：2026-10-19 一次連住送 9 條 power 命令，捕到嘅 6 條 report 由 `0x10` 遞增至 `0x16`。同我哋寫入幀嘅 `seq` 無關，唔好攪混。

⚠️ **2026-10-19 Mac 側 A/B（`/tmp/led_ab.py` 口徑，寫入形態唔係瓶頸）**：同一條 `3B 23`／`3B 24`，`response=True`（Write Request，有 ATT ack）×3 ⇒ 2 條 report；`response=False`（Write Command，冇 ack）×3 ⇒ 2 條 report。即係**兩種寫入控制器都食**，每一次 on↔off 翻轉都逐條有 report（無 report＝狀態真係冇變）。⚠️ 訂閱後 3 秒內設備會**主動推一條當前狀態**，唔使另外 query。

⚠️ **時序注意（舊結論，本次未能複核）**：舊稿記「通知嘅 HSV 滯後一條命令」。本次只翻 power、HSV 欄恆 `00 64 64`，分唔出有冇滯後 ⇒ 留待送 `3B A1` 逐色時再核。

⚠️ **report 只喺狀態變化時先有**（見本節開頭）；唔好將「冇收到 notify」解讀做「命令冇實作」。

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

- ✅ 連接、GATT 探索；**MTU 上限 ⇒ 140 段 `E1 03` 寫唔入，70 段先至得**
- ✅ FF01 寫入 + FF02 通知全鏈路
- ✅ 0x3B 電源開/關（通知閉環確認）；**`3B 24` 有枱架目視證據：即刻全黑**
- ✅ `3B 25` = 電源 toggle（param-sweep 八粒參數無差異）
- ✅ 狀態包電源字節解碼；`8c`=LED 數量 140
- ✅ 命令支援清單（§4.4）：`3B 24/25/A1/A2`、`E1 02/03/04/06/09/0b` 有 ack；`0x0B` LEDnetWF 家族一條都冇 ack
- ✅ `0xE1 03`（Segment HSV）命令層被接納（report echo HSV）
- ✅ FF02 report = **report-on-change**（無 notify ≠ 無實作）
- ✅ **BLE 為 point-to-point**：Mac 同 ESP 會搶燈帶；舊時「固件連唔上」實為 central 競爭，唔係協議故障
- ✅ macOS 見到嘅 `E921D0BF-…` 係 CoreBluetooth 隨機 identifier；真 MAC 係 `08:65:f0:20:8c:d0`（NimBLE 掃描）
- ✅ 燈帶連續快速寫入約 40 s 會主動斷線（測試腳本需要有 `ensure_conn()` 重連）
- ✅ `0x41` 標準靜態色：設備完全無反應（已排除）
- ✅ `0xE2` Telink 色環：無反應（已排除）
- ✅ 固件 LED 鏈路喺枱架可以到 `READY`（掃描名稱 → 連接 → 訂閱 FF02 → 等燈效推送）；阻塞式 connect 嘅代價由 `[RXSTALL] … led=1422ms` 可見
- ✅ 固件 keepalive bug 已修：舊版每 5 s 重發**黑色**蓋住效果 ⇒ 現行重發上一格實際送出嘅命令

### 未決 ⏳

- ⏳ **核心未解：命令 ack、report 字段有變，但燈珠從未顯示任何一條命令要求嘅顏色**；只有空間重複嘅 pattern（藍綠、黑白紅）。見 §12
- ⏳ `E1 0b` 有 ack 但零狀態變化 ⇒ 語意未知
- ⏳ 效果清單（`E1 01` 場景命令，效果 id/speed）
- ⏳ 固件燈效仍全部退化成靜態色（閃/呼吸/流水未實作）
- ⏳ 狀態包 `24 01 50 f0` / RGBW `ff ff ff ff` 字段含義
- ⏳ 第二服務 FE00/FF11 用途
- ⏳ 140 粒 LED 嘅段數設定（`E1 08`+`E0 14`）係咪需要
- ⏳ 逐格視覺驗證清單（尚未有一格被目視確認過）：turn=綠、hazard=黃、BSM=橙/紅、AEB=橙紅、charge 按 SOC 分色、頭燈環境實色、`displayOn=false`=全熄、亮度跟車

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

0. **（阻塞中）先做 §12 嘅廠商 App 一錘定音 A/B** — 未出結果之前，下面 1–4 全部擱置；因為佢哋都假設「換命令就能出啱嘅色」，而呢個前提而家無像素層證據支持。
1. **更新固件**：在 `LedLink.cpp` 實現 Zengge 協議 transport 層（已完成：命令層可送、可 ack；配色路徑待 0.）
2. **測試效果模式**：搵出如何停止 effect mode，確保靜態色穩定顯示
3. **實現逐段控制**：支持 140 粒 LED 嘅分區控制（左/右/全段）— 注意 §4.2 嘅 MTU／`MAX_FRAME` 雙重限制
4. **整合信號映射**：將 raw76 信號映射到 Zengge 命令

---

**文檔維護**：隨測試進展更新此文檔，特別係未決事項嘅驗證結果。

---

## 12. 2026-10-12 枱架取證：鏈路通、輸出唔通

### 做咗乜

工具：`tools/led_strip_proto_ab.py`（Mac 直連、逐格慢送）、`tools/led_strip_visual_test.py`（14 格配色）、`tools/led_strip_takeover_once.py`（單次接管推綠）。
取證紀錄：`/tmp/led_sweep.log`（80 格 param-sweep）。
用家（Brian）判詞逐一記錄喺下面。

### 證據鏈

| 觀察 | 判詞 / 事實 | 推論 |
|---|---|---|
| 14 格逐格配色（Mac 直連） | 「完全冇亮過」 | 命令層成功都唔會反映到像素 |
| 慢速 15 s/格重跑（`--focus`） | 「跟唔切，要重跑」→ 最終只見到 ①`藍綠綠藍綠藍綠…` ②`黑白紅黑白紅…` | 出現嘅係**空間重複 pattern**，唔係任何一條命令要求嘅顏色 |
| `3B 24` 熄燈 | 「有，即刻全黑」 | **控制器確實 gate 住輸出** ⇒ 輸出通路無斷、唔係燈珠死咗 |
| `3B A1` / `E1 03` 各條命令 | FF02 report 嘅 +9..+11 HSV **會跟命令變** | 控制器收咗、記住咗命令 |
| param-sweep 第 1–16 格（`3B 25`） | 「冇，完全冇反應」 | 參數掃描無效果（`3B 25` 本身＝toggle，已另證） |
| param-sweep 第 65–80 格（`E1 0b`） | 「同之前完全一樣」 | 有 ack、狀態零可見變化 |
| 用家線索 | 「sm16703p / ws2812e / uc1903b 可能係用上面的芯片」 | 指向**時序/接線層**，唔係 BLE 層 |

### 目前最高機率假設（未證實）

**控制器輸出時序 ↔ 燈珠 IC 唔匹配**：SM16703P 係 **DATA+CLK 兩線**，WS2812E / UC1903B 係**單線**且位週期各唔同。時序對唔上時，移位寄存器會以錯誤嘅位邊界解析同一串數據 ⇒ 正好產生「空間上週期性重複」嘅花色（就係 Brian 見到嘅 `藍綠綠藍…`／`黑白紅…`）。
呢個假設同時解釋到：命令 ack 正常、report 正常、`3B 24` 真係全黑，唯獨顏色永遠唔對。

### 一錘定音測試（下一步，需要用家手機）

用**廠商手機 App**（Zengge / 「凌動智能」類 IOTBT 官方 App）連同一條帶，試設一個純色：

- 若 App 都**出唔到靜態色** ⇒ 硬件/IC 時序唔匹配，**固件層无论地點都修唔好**；要嘛換燈帶/控制盒，要嘛改用直推燈珠嘅方案（ESP32-S3 RMT 直接駆動，唔經 BLE 控制器）。
- 若 App **出到靜態色** ⇒ 我哋嘅命令集 incomplete；用 Mac 抓 App 會話嘅 FF01 寫入流量，逐條 diff 搵出缺嘅「停止 effect / 切換輸出模式」命令。

**呢一條 A/B 未做之前，唔應該再改固件嘅配色路徑（`3B A1` ↔ `E1 03`）**，因為兩者嘅好壞尚未被像素層區分開。

---
