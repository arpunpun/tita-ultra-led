# 系統架構圖（一頁睇晒）

```mermaid
flowchart LR
    subgraph 車上["車上（已裝好）"]
        CAN["Tesla CAN 總線"] --> TX["TITA CAN→BLE 發射器<br/>76-byte 幀 @ BLE notify"]
    end

    subgraph HUD["TITA HUD（ESP32-S3 + 466×466 AMOLED）"]
        TS["TeslaSerial<br/>BLE 掃描→連線→訂閱"] --> RC["Raw76Codec<br/>76-byte → 128 欄位"]
        RC --> CAR["TeslaCarStatus<br/>車況狀態＋仲裁"]
        CAR --> Q["深度1佇列<br/>只留最新一筆"]
        Q --> UI["NaviUI（LVGL）<br/>速度·檔位·SOC·功率·胎壓·溫度·限速·充電"]
        UI --> AMOLED["CO5300 QSPI 推屏"]
    end

    subgraph 除錯["除錯通道（開發用）"]
        USB["USB 串口"] --> TS
        BLEDBG["BLE 寫特徵"] --> TS
    end

    TX -- "BLE notify<br/>4fafc201 / beb5483e" --> TS
```

## 點樣睇呢幅圖

1. **由左至右**就係數據流向：車嘅 CAN 總線 → 發射器轉做藍牙 → HUD 收、解、顯示。
2. **藍色箭嘴**係唯一車況鏈路（§80 起）：掃描「TITA」廣播 → GATT 連線 →
   訂閱 notify 特徵 → 收 76-byte 幀。全程**被動**，HUD 唔會寫任何嘢落發射器。
3. **深度 1 佇列**係關鍵設計：讀取同顯示分兩個 CPU 核行，中間條隊只留最新一筆——
   畫面永遠追得上數據，唔會堆積舊幀。
4. **灰框**係開發用：USB 線或者藍牙寫特徵注入測試幀（`A5 A5 5A` 信封），實車用唔著。
5. **冇 WiFi／Web／OTA**：呢啲喺原廠有但已按安全隔離移除，圖上面都唔會出現。

## 證據

- 協議（UUID、76-byte 格式、被動接收）：`wx_毛豆_TITA/packageA/app-service.js:31568-31642, 31654-31818`
- 韌體對應實作：`src/TeslaSerial.cpp`（連線）、`src/Raw76Codec.cpp`（解碼）、`src/NaviUI.cpp`（顯示）、`src/main.cpp`（雙核編排）
