#pragma once
#include <Arduino.h>

// ==============================================================================
// 車載發射器的比對條件（單一真相來源）
// ------------------------------------------------------------------------------
// ★ 2026-09-21 修正：發射器的廣播名稱是 **"TITA"**，不是 "TITA_BLE"。
//
//   證據（實機截圖，帶 RSSI/服務列舉）：
//     手機 BLE App 連上發射器後顯示「設備名. TITA」、RSSI -65dBm，
//     服務含 FFE0（FFE1 = Notify 推播 TS$…）、FFF0、180A。
//
//   影響：舊版用 "TITA_BLE" 當過濾條件 → CH9141 掃描回來的是 "TITA"，
//     `indexOf("TITA_BLE")` 永遠不命中 → 掃到裝置卻判定 no-hit →
//     卡在 CONNECTING（正是實車回報的症狀）。
//
//   為什麼提取成常數：該字面原本散在 TeslaSerial.cpp 的 8 處
//     （含診斷字串、名稱抽取、命中判定）。散落的字面一旦要改就會漏，
//     這就是它當初漂移成 "TITA_BLE" 卻沒被發現的原因。
//
//   ⚠ 比對採**前綴包含**（indexOf），故 "TITA" 也能命中 "TITA-HUD-NAVI"。
//     這對本用途是**可接受且刻意**的：車載發射器就叫 TITA；
//     而 HUD 自身廣播的是 "TITA-HUD-NAVI"（HudBleServer.cpp；§71(d) 刪掉導航後
//     名稱刻意保留 —— 這條前綴包含比對就是它唯一的下游依賴），
//     理論上存在自我匹配風險 —— 但原生 NimBLE 掃描會連自身廣播一齊見到，
//     isStockTransmitterHit 內建 "-HUD-NAVI" 排除過濾擋掉，命中仍以服務/特徵
//     訂閱成敗為準，連自己會失敗並有明確狀態碼。
//     若日後發現自我匹配造成困擾，再加「排除自身 MAC」條件。
// ==============================================================================

// ==============================================================================
// §80（2026-10-08）舊 TS$ 文字流整組移除：CH9141 UART 橋（RX5/TX4）、AT 舞步、
//   base64、§66 ~LIGHT／§75g ~CHG 的 NVS 來源鎖定全部刪除。
//   車況唯一入口＝原生 NimBLE 客戶端訂閱發射器 76-byte raw76 幀
//   （Raw76Codec 解碼；§79 已接通）。USB／BLE 注入流改用二進位信封
//   0xA5 0xA5 0x5A + 76 bytes（見 TeslaSerial::processStreamByte），
//   '~' 指令只在流狀態機 IDLE 時辨認。
// ==============================================================================

// ==============================================================================
// 原廠發射器廣播名稱與 MAC 定義（對齊 HUD Ultra Sceen OTA-2026.08.bin 原廠韌體）
// ------------------------------------------------------------------------------
// ★ 2026-09-22 修正：原廠**只有 3 個**寫死的發射器 MAC，全部是完整 17 字元字串，
//   位於 rodata 相鄰排列（0x3c1faf78 / 0x3c1faf8a / 0x3c1faf9c）：
//       05:DF:39:4C:99:B4
//       05:DF:39:4C:99:B5
//       E4:DE:9F:A7:14:54
//   全映像掃描 MAC 樣式字串只找到這 3 筆；`7C:C8:84` 與 `93:05:ED`
//   **不存在於原廠映像任何位置** —— 那兩個前綴是複刻版自創，已移除。
//   （原廠 NVS 另有 `wchAddress` 鍵，用於記住「上次配對的 MAC」，但那不是寫死值。）
// ==============================================================================
#define STOCK_TX_NAME_TITA         "TITA"
#define STOCK_TX_NAME_TITA_ULTRA   "TITA_ULTRA"
#define STOCK_TX_NAME_TITA_SENDER  "TITA_SENDER"

// 原廠發射器 MAC 前綴（由上述 3 個完整 MAC 歸納；05:DF:39 涵蓋前兩筆）
#define STOCK_TX_MAC_E4DE9F        "E4:DE:9F"

// ==============================================================================
// ★ 2026-09-23 §48：發射器 **V1.70** 自建的 NimBLE GATT 通道身份
//   （反編譯 `bin/发射器V1.70_v2.bin`；證據：`Starting NimBLE Server` →
//    `NimBLEDevice::init("TITA_BLE")` @ 0x420078a4、
//    `createUUID("4fafc201-1fb5-459e-8fcc-c5c9c331914b")` @ 0x4200790c、
//    `createCharacteristic("beb5483e-36e1-4688-b7f5-ea07361b26a8", props=0x12 /*READ|NOTIFY*/,
//                          maxLen=0x200)` @ 0x4200791e。
//    詳見 docs/RE_2026-09-23_TRANSMITTER_V170.md §2。）
//   只有在 `pcbRevision > 0x18f` 或 NVS `forceBLE` 時這條通道才會開；
//   否則 V1.70 一律走 CH9141 透明鏈路（广播名稱 `TITA_SENDER`，憑據 `TSLA1234`）。
// ==============================================================================
#define TITA_V170_NIMBLE_NAME      "TITA_BLE"
#define TITA_V170_SERVICE_UUID     "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define TITA_V170_CHAR_UUID        "beb5483e-36e1-4688-b7f5-ea07361b26a8"

extern const char* const STOCK_TX_NAMES[];
extern const size_t STOCK_TX_NAMES_COUNT;

extern const char* const STOCK_TX_MAC_PREFIXES[];
extern const size_t STOCK_TX_MAC_PREFIXES_COUNT;

/**
 * 已知發射器的 MAC 前綴（相容歷史常數；掃描命中判斷用）。
 *
 * ★ 2026-09-22：由自創的 "7C:C8:84" 更正為原廠實證值 "05:DF:39"
 *   （原廠寫死 MAC 為 05:DF:39:4C:99:B4 / …B5 / E4:DE:9F:A7:14:54）。
 */
#define TITA_TX_MAC_PREFIX   "05:DF:39"

/**
 * 原廠 NVS `globalConfig` / `wchAddress` 的預設 MAC（完整 17 字元）。
 *
 * ⚠ 與 `TITA_TX_MAC_PREFIX` 是**不同用途**，不可互相取代：
 *   - `TITA_TX_MAC_PREFIX`（"05:DF:39"）用於**掃描命中判斷**（比對子字串）。
 *   - `TITA_TX_DEFAULT_MAC`（完整 MAC）用於**連線目標的預設值**。
 *
 * ★ 2026-09-22：由自創的 "7C:C8:84:F5:17:C8" 更正為原廠寫死的第 1 筆 MAC。
 *   車上發射器的真實 MAC 需以實車掃描結果寫入 NVS `wchAddress` 覆蓋（優先於此預設）。
 *
 * 2026-09-21（§27 順帶）：本字面原本在 `main.cpp` 有 3 處、`TeslaSerial.h` 有 1 處
 * （共 4 份重複），是典型的漂移溫床 —— 同 §25 的 `TITA_BLE` 事故。
 * 收斂為單一來源後，`main.cpp:278`、`main.cpp:280`（NVS 預設引數）
 * 與 `m_targetMac` 的初始值全部引用此巨集。
 */
#define TITA_TX_DEFAULT_MAC  "05:DF:39:4C:99:B4"

/**
 * 統一發射器比對函式（含防禦性自身廣播 "-HUD-NAVI" 排除過濾）
 */
bool isStockTransmitterHit(const char* name, const char* mac, const char* rawStr = nullptr, const char* targetMac = nullptr);

// ==============================================================================
// BLE 連線診斷（2026-09-20 新增）
// ------------------------------------------------------------------------------
// 背景：實車測試時 HUD 一直停在 CONNECTING，**無法從螢幕判斷卡在哪一步**。
//   2026-09-20 追查出「一次失敗後永不再重試」的邏輯缺陷（見 TeslaSerial.cpp
//   的 connectTransmitter / update 註解），但同類問題日後仍可能以別的形式出現，
//   故建立可觀測性：把狀態機、掃描結果、錯誤碼、時間戳全部保留下來並顯示。
//
// 為什麼不只用 Serial 日誌：實車測試時 HUD 裝在車上、USB 不一定接得到，
//   螢幕是唯一一定看得到的輸出。故本結構同時供「序列埠」與「螢幕面板」使用。
// ==============================================================================

/** 連線狀態機（§80 slim：原生 NimBLE 客戶端路徑專用，CH9141 AT 舞步各態已隨 TS$ 刪除）。 */
enum BleLinkState : uint8_t {
    BLE_IDLE = 0,       // 尚未開始
    BLE_SCANNING,       // 原生 NimBLE 掃描 'TITA' 發射器中（3s 窗，2s 節流——§82 對齊小程序）
    BLE_CONNECT_SCAN,   // 掃到目標，GATT 連線＋訂閱中
    BLE_LINKED,         // 成功，notify 串流中
    BLE_FAILED,         // 本輪失敗（等待退避後重試）
};

/** 失敗原因。與 BleLinkState 分開，因為「哪一態失敗」與「為什麼失敗」是兩個維度。 */
enum BleFailReason : uint8_t {
    BLE_ERR_NONE = 0,       // 無錯誤
    BLE_ERR_CONN_NORESP,    // 連線逾時／無回應
    BLE_ERR_CONN_REJECT,    // 連上但無可訂閱的 Notify 特徵
};

/** 掃描到的一個 BLE 裝置。 */
struct BleScanEntry {
    char     name[20];      // 廣播名稱（可能為空）
    char     mac[18];       // XX:XX:XX:XX:XX:XX
    int16_t  rssi;          // dBm；0 表示未知
    bool     matched;       // 是否命中 TITA / 已知 MAC
};

#define BLE_MAX_SCAN_ENTRIES 8
#define BLE_MAX_TRACE        10

/** raw76 `VCFRONT_lightSwitch`（3-bit）：車燈撥桿／開關嘅**位置**。
 *  取證出處：src/Raw76Codec.h 嗰行註解＋`[RAW76] ... light=<st>/<sw>/<hi>` 1 Hz log
 *  嘅**中間嗰個**（TeslaSerial.cpp:476-493；§91① 起同一個值經 `car.lightSwitch`
 *  俾 TaskDisplay 食）。注意 AUTO(0) 本身唔分日夜——早上暗環境
 *  開喺 AUTO 都會亮燈，所以「有冇亮燈」要照 `isHeadlightOn` 判，唔准單食呢個欄。 */
enum LightSwitchPos : uint8_t {
    LS_AUTO = 0,       // 自動（隨光暗自己決定）
    LS_ON = 1,         // manual ON ⇒ 一定算「晚上模式」
    LS_PARKING = 2,    // 示寬／泊車燈 ⇒ 都算「晚上模式」
    LS_OFF = 3,        // 關 ⇒ 「早上模式」最強證據
    LS_SNA = 4,        // 該車無回報呢個欄位（預設：退回只用燈號判）
};

/** 一次狀態轉移的記錄（環形緩衝，供螢幕顯示最近幾筆）。 */
struct BleTraceEntry {
    uint32_t     atMs;      // millis() 時間戳
    BleLinkState from;
    BleLinkState to;
    uint8_t      fail;      // BleFailReason；0 = 非失敗轉移
};

/** BLE 連線診斷的完整快照。由 getBleDiag() 取得，供 UI 與序列埠輸出。 */
struct BleDiagnostics {
    BleLinkState state;             // 目前狀態
    BleFailReason lastFail;         // 最近一次失敗原因
    uint32_t     stateSinceMs;      // 進入目前狀態的時間（millis）
    uint32_t     stateElapsedMs;    // 已停留時間（由 getBleDiag() 填）
    uint32_t     attempts;          // 本輪重試次數
    uint32_t     totalAttempts;     // 開機至今累計重試次數
    char         targetMac[18];     // 目前嘗試連線的 MAC
    bool         scanHit;           // 本輪掃描是否命中目標
    uint8_t      scanCount;         // 本輪掃到的裝置數
    BleScanEntry scan[BLE_MAX_SCAN_ENTRIES];
    uint8_t      traceCount;        // trace 實際筆數
    BleTraceEntry trace[BLE_MAX_TRACE];  // 最近若干次狀態轉移
    uint32_t     bootMs;            // 開機至今毫秒（供時間戳顯示）
};

struct TeslaCarStatus {
    // 1. 動力與行駛
    int speed = 0;                  // 即時車速，**km/h 基準**（§82 小程序 ground truth：
                                    //   unitIsMph 置位 ⇒ 解碼層已 round(1.609344×raw) 轉 km/h；
                                    //   渲染層要 mph 就食 unitIsMph ×0.621371 換返）
    // ★ 2026-09-22：原廠解析層不縮放（證據 0x420120c4 → 0x42009370 中間無除法）。
    //   單位仍未定案（見 open_questions[SPEED_UNIT]），故原樣保留 raw 值供診斷比對。
    uint16_t speedRaw = 0;          // 車速原始 16-bit 值（未縮放，僅供診斷／日誌）
    //   ★ §74（2026-10-05 開源 DBC 對帳）：官方 `DI_uiSpeed` 係 9-bit、域 [0|510]，
    //     而 511 = `DI_UI_SPEED_SNA`（「無效值」，唔係時速）⇒ 讀到 0x1FF／0xFFFF
    //     一律當「無資料」，唔準顯示成 511 km/h（見 parsePayload）。
    char gear = 'P';                // 檔位 'P','R','N','D' ← §57 三源定案：1P/2R/3N/4D/7=sentinel
    //   ★ §74：呢張表同官方開源 DBC `DI_gear`（ID118，bits 21..23）**逐值吻合**
    //     （1 P／2 R／3 N／4 D／7 SNA／0 INVALID）。唯一衝突係 0：官方係
    //     「INVALID＝唔係檔位」，舊碼當佢「legacy D」屬自創 ⇒ 見 parsePayload。
    // ★ §82（2026-10-08 小程序 ground truth 對帳）：功率 kW ＝ battVoltageRaw ×
    //    smoothBattCurrentRaw / 1e6（正值＝行駛、負值＝回充 regen）——小程序
    //    formatData 同款公式，Raw76Codec 每幀重算。舊註「呢條流冇純量功率欄位」
    //    只適用已刪除嘅 TS$ 45-byte 流；raw76 有正牌載體（VDF 288/16u × 304/16s）。
    float powerKw = 0.0f;           // 整車功率 kW（＋行駛／−回充）
    uint16_t powerBarPx = 0;        // §82 功率條長度 0..222 px（dead zone：行駛 ≤3／回充 ≤2 → 0）
    bool   powerIsRegen = false;    // §82 功率條方向：true＝回充，false＝行駛
    bool isHold = true;             // 自動駐車 HOLD ← 原廠 payload[39] bit2
    //   官方對應訊號係 telltale（`DI_vehicleHoldTelltaleOn`），1 bit 語義一致。
    // ★ §74：官方 `UI_pedalMap`（ID334，bits 5..6，長度 2）列舉
    //   0 CHILL／1 SPORT／2 PERFORMANCE ⇒ 我哋 `(payload[18] >> 5) & 0x03` 嘅
    //   bit 位置同官方完全一致；舊名「Standard/Insane」係廠牌舊文案，改返官方名。
    uint8_t driveMode = 1;          // 0 CHILL／1 SPORT／2 PERFORMANCE（3＝官方未定義）← payload[18] bits 5..6
    bool unitIsMph = false;         // 車速單位：true = MPH，false = KM/H ← 原廠 payload[39] bit5
    //   ★ §74 衝突登記（**唔準即改極性**）：官方 DBC `DI_uiSpeedUnits`／`UI_mapSpeedUnits`
    //   都係 1=KPH、0=MPH，即同我哋「bit 置位 ⇒ MPH」**相反**。點解照跟 bit5：
    //     ① 呢格嘅語義來自廠 binary 自己嘅字串選擇（0x420109b8 `and a7,a7,0x20`
    //        喺 "MPH"/"KM/H" 兩個字串指標之間揸），屬**同一條載體**嘅直接證據；
    //     ② 官方極性係 CAN 幀 `ID257` bit 33 嘅定義，發射器 re-pack 落 b39 時有冇取反
    //        未還原；③ drive_1401 全程 b39 ∈ {0x40,0x50}（bit5 恆 0）⇒ 只觀察到
    //        「clear ⇒ KM/H」呢一個極性，結構上無法區分兩種假設。
    //   ⇒ 結論：保持現狀（bit5 ⇒ MPH），呢條只可靠「用車主切去 mph 再擷取一次」收口。


    // 1.1 多工通道（原廠 payload[41]/[42]）
    //     idx = payload[41] & 0x07；value = (payload[42] & 0x3F) << 5 | (payload[41] >> 3)
    //     原廠把 value 寫入 uint16[8]（車況結構 +4..+18），以 10.0f 縮放顯示（×10 定點數），
    //     對應 debug overlay 的 RANGE / BATT / TEMP / %a / kW / x10%。
    //     索引↔語意尚未還原，故先忠實解多工、保留原始值。
    uint16_t mux[8] = {0};          // 多工通道原始值（×10 定點數）

    // 2. 電池與續航
    int batterySoc = 0;             // 電量百分比 0-100%（未連線預設 0，配合 Loading 動畫）
    int remainRangeKm = 0;          // 剩餘續航里程 km ← payload[23] | payload[24]<<8
    // ★ §74（2026-10-05 開源 DBC 對帳）： charging 狀態改用官方 `BMS_uiChargeStatus`
    //   （ID212，3-bit）嘅**編號**：0 DISCONNECTED／1 NO_POWER／2 ABOUT_TO_CHARGE／
    //   3 CHARGING／4 COMPLETE／5 STOPPED。兩條獨立佐證：
    //     ① VDF 76-byte packer（同一個 app）實測超充期間 `chargeStatus`==3 ⇒ 官方編號；
    //     ② 原廠 OTA-2026.08 文字消費者 `rec+37==4 →「充電完成」`、`==5 →「充電停止」`
    //        同官方 4=COMPLETE／5=STOPPED 對上 ⇒ b37 好大機會直接攜帶官方編號。
    //   舊自家編號 {0 未充電, 1 充電中, 2 充電完成} 同官方編號**衝突**，而且
    //   `chargeStatus == 1`（舊「充電中」）喺解析器從未產出 1 嘅情況下係死閘
    //   （§72 查出：NaviUI:2030/:2194、LedLink:523 三個消費者永遠行唔到）。
    uint8_t chargeStatusCode = 0xFF;  // 官方列舉；0xFF = 未知（無實證來源時唔准假裝 0=未充電）
    bool isChargingNow = false;       // §82 起：raw76 `BMS_uiChargeStatus >= 2` 驅動（小程序 ground truth；§75g `~CHG` 鎖位已隨 TS$ 刪除）
    bool chargeComplete = false;      // §82：charging && uSOE>=100（小程序「充電完成」條件）
    uint16_t chargeRemainMin = 0;     // §82 剩餘充電時間（**分鐘**；VDF 欄名 chargeHoursRemaining 係歷史誤名，小程式顯示「分」）
    // ⚠ 來源未定：原廠對 payload[37] 唯一的用法係 `(p[37] == 3)`（0x42010c38）＋
    //    OTA 文字嘅 4/5，並非位元遮罩。drive_1401 12,864 幀 b37 值域只有 {0, 8}
    //    ⇒「插槍／充電口開」喺呢條流冇已證載體，保持 false（寧缺勿誤）。
    bool isChargingPlugged = false;   // 無實證來源（舊 bit7 推測已否證）；消費者改食 isChargingNow
    // ⚠ 來源未定：同 powerKw，原廠無純量充電功率欄位。固定 0 時 UI 會落到 AC 預設值。
    float chargingPowerKw = 0.0f;   // 未定案：保留欄位，暫不驅動 UI

    // 3. 車門與車身 ← 原廠 payload[25] 的 6 個位，展開到 car[32..37]
    bool doorDriverOpen = false;    // 主駕門開啟   (bit 0)
    bool doorPassOpen = false;      // 副駕門開啟   (bit 1)
    bool doorRearLeftOpen = false;  // 左後門開啟   (bit 2)
    bool doorRearRightOpen = false; // 右後門開啟   (bit 3)
    bool frunkOpen = false;         // 前備箱開啟   (bit 4, FRUNK)
    bool trunkOpen = false;         // 後備箱開啟   (bit 5, TRUNK)

    // ★ §74（2026-10-05）：官方開源 DBC 將 b26 呢種「左 2-bit／右 2-bit／高位 4-bit」
    //   結構完整命名（ID3F5VCFRONT_lighting）：
    //     bits 0..1 `indicatorLeftRequest` ：0 TURN_SIGNAL_OFF／1 ACTIVE_LOW／2 ACTIVE_HIGH
    //     bits 2..3 `indicatorRightRequest`：同上
    //     bits 4..7 `hazardLightRequest`   ：0 NONE／1 BUTTON／2 LOCK／3 UNLOCK／4 MISLOCK／
    //                                        5 CRASH／6 CAR_ALARM／7 DAS／8 UDS
    //   ⇒ §82 計劃收口（小程序 formatData 地面真相：`2 == p` 先當燈亮）：官方 DBC 雖
    //   命名 1 ACTIVE_LOW／2 ACTIVE_HIGH 為「明/滅兩階段」，小程序喺真車驗證只認
    //   **code2＝亮階段、code1＝暗階段** ⇒ `isTurn* 只在 ==2 為真`，渲染層即刻同
    //   車身硬件 100% 同步閃爍，**唔准再加任何軟體假時鐘**（用家 raw76 實測打燈
    //   期間 1↔2 交替 @1.43Hz，正係明滅兩階段）。hazardLightRequest>0（雙閃）⇒
    //   左右同時跟「任一側亮階段」閃（小程序 x=99 同款）。
    //   ⚠ 舊 §58b「code2＝側後方警示（琥珀 BSM）」係誤映射，已刪除；BSM 連動判
    //   「打燈中」用 turnLevel!=0（含暗階段），唔好用閃爍相位。
    //   ⚠ 亦唔準用 TS$ b26 bit4 當 hazard：drive_1401 行車中 bit4 恆 1（§3f 反證）；
    //   raw76 正牌 hazard 係 hazardLightRequest 4-bit 原因碼（見下面 §79 欄）。
    uint8_t turnLevelLeft = 0;      // §80 起：raw76 `VCFRONT_indicatorLeft` 原值（0/1/2；3＝官方 SNA）
    uint8_t turnLevelRight = 0;     // §80 起：raw76 `VCFRONT_indicatorRight` 原值
    bool isTurnLeft = false;        // 左轉向燈硬體同步閃爍
    bool isTurnRight = false;       // 右轉向燈硬體同步閃爍
    uint8_t turnLightLeftState = 0;  // 小程式地面真相：0=熄, 1=亮, 2=盲區警告, 99=雙閃
    uint8_t turnLightRightState = 0; // 小程式地面真相：0=熄, 1=亮, 2=盲區警告, 99=雙閃
    bool isLowBeam = false;         // 近光燈 (Byte 24 lightingState == 4)
    bool isHighBeam = false;        // 遠光燈 (Byte 24 highBeamStatus == 1)
    bool isFogLight = false;        // 前霧燈 (Byte 24 frontFogStatus == 1)
    bool isHeadlightOn = false;     // 大燈開啟
    bool headlightSourceSet = false; // 大燈來源
    // §91①：車燈開關位置（raw76 lightSwitch），俾 TaskDisplay 分「早／晚」亮度模式。
    //   預設 LS_SNA＝未收到 ⇒ 判 mode 時只靠燈號（isHeadlightOn），唔會當「開咗燈」。
    uint8_t lightSwitch = LS_SNA;
    bool blindSpotLeft = false;     // 左側盲區
    bool blindSpotRight = false;    // 右側盲區
    uint8_t blindSpotLevelLeft = 0;   // §84 原始 2-bit 級別 0無/1 L1/2 L2/3 SNA
    uint8_t blindSpotLevelRight = 0;  // §84 原始 2-bit 級別 0無/1 L1/2 L2/3 SNA
    uint8_t accelPedalRaw = 0;        // §84 accelPedalPos 0-255 raw（渲染層只作調試參考，唔定案物理量）
    uint8_t apSteeringState = 0;    // 方向盤狀態：0=正常/關閉, 1=ACC巡航(灰色), 2=Autopilot(藍色/彩虹)
    uint8_t fcwWarning = 0;           // §85 raw76 forwardCollisionWarning 0-3（AEB 預警：背景變紅）
    uint8_t laneDepWarning = 0;       // §85 raw76 laneDepartureWarning 0-7（未入渲染，供調試）
    bool apHandsOnAlert = false;    // 請輕轉方向盤警報 (Byte 26 R in {3,4,5})
    // §85⑩⑪（2026-10-09）：渲染層要按 hands-on **分級**做唔同視覺（藍閃＝扶手請求、
    //   琥珀閃＝最後警告/即退出），bool 表達唔到 ⇒ 直通官方列舉原值。
    //   口徑：raw76 `DAS_autopilotHandsOnState`（§74 DBC：0 NOT_REQD／1 REQD_DETECTED／
    //   2 REQD_NOT_DETECTED／3 REQD_VISUAL／4 CHIME_1／5 CHIME_2／6 REQD_SLOWING／15 SNA）。
    uint8_t apHandsOnCode = 0;
    bool driverBrake = false;       // 駕駛踩腳煞 (Byte 16 bit 31)
    bool brakePark = false;         // 手煞車狀態 (Byte 20 bit 0..2)
    bool tpmsWarning[4] = {false, false, false, false}; // 四輪警報 (FL, FR, RL, RR)
    // ★ §82（2026-10-08 小程序 ground truth 對帳新增欄位組；全部 Raw76Codec 每幀重算）：
    uint8_t speedLimitKmh = 0;      // 限速牌 km/h ＝ fusedSpeedLimit × 5；0＝無資料唔顯示
    bool   speeding = false;        // 超速閃爍閘：speed >= floor(1.1 * limit) && speed >= 60（小程序同款雙條件）
    float  insideTempC = 0.0f;      // 車內溫度 °C ＝ raw/10 − 40（tempIdx==0 嗰幀先寫入）
    bool   insideTempValid = false; // raw ∈ {0, 2047} ⇒ SNA 無資料（唔顯示，寧缺勿誤）
    float  outsideTempC = 0.0f;     // 車外溫度 °C ＝ raw/2 − 40（tempIdx==1 嗰幀先寫入）
    bool   outsideTempValid = false;// 同上
    // ★ §79（2026-10-08，raw76 接入）：hazard 喺 raw76 有正牌載體 ＝ VDF
    //   `hazardLightRequest`（bit180／4-bit 原因碼：0 NONE／1 BUTTON／2 LOCK／
    //   3 UNLOCK／4 MISLOCK／5 CRASH／6 CAR_ALARM／7 DAS／8 UDS）。只有食 raw76
    //   （Raw76Codec::raw76ApplyTo）先填得到；TS$ 45-byte 流無此欄位 ⇒ 恆 false。
    //   ⚠ 唔準用 b26 bit4 當 hazard（drive_1401 行車中恆 1，§3f 反證）。渲染接駁
    //   屬版面改動 ⇒ 待拍板＋四邊同步（D1 紅線同款規矩）。
    bool isHazardActive = false;    // ← hazardLightRequest ∈ [1..8]（raw76 專用；TS$ 流恆 false）
    uint8_t hazardRequestCode = 0;  // 原因碼原值（0＝NONE）；僅數據層＋[RAW76] 日誌
    float radarDistanceM = 2.5f;    // 倒車超聲波雷達測距 (m) ← payload[10] | payload[11]<<8
    bool radarValid = false;        // §56：p[10..11]==0 ⇒ 發射器未填此欄位（sentinel），
                                    //   UI 必須按「無資料」處理，絕不可當 0.0 m（STOP 誤報根因）
    // 舵角為 16-bit LE 配對 (p[16]<<8)|p[15] −128（§53 定案，原廠 0x42012457/5d；
    //   舊址 0x420122a0 屬誤植）。⚠ 發射器 V1.70 builder 未確認寫入 p[15..16]
    //   ⇒「實測唔轉」屬數據來源問題，[TS$ PKT] 日誌已加 raw15/raw16 供實車取證（§56）。
    int16_t steeringAngle = 0;      // §58：s16(b43,44)−13（原 b15/16−128 已被實車數據翻案；正負號/刻度待二程 C2）
    //   ★ §74 官方對照：DBC `SteeringAngle129` 係 14-bit、factor 0.1、offset −819.2
    //     （即 −819.2…+819.1°），VDF 都係 14-bit 有號 ⇒ 官方舵角單位係 **0.1°/tic**。
    //     我哋嘅 b43/44 讀成「1°/tic」係 drive_1401 推出來的（P 檔原地死命轉舵
    //     出現 −252…+539 嘅量級；若按官方 ×0.1 只有 ±53°，塞唔滿 FSD 路面 ±45° clamp
    //     嘅兩側，亦同「死命轉舵」唔對）⇒ 刻度暫維持 1°/tic，等第二程 C2 同 app
    //     `steeringAngle` 對數先可以收口（docs/DRIVE2_PROTOCOL.md）。

    bool cornerRadarLeft = false;   // 左後角障礙感應
    bool cornerRadarRight = false;  // 右後角障礙感應

    // 5. 輔助駕駛 (AP / FSD)
    //   ★ 2026-09-17 修正：payload[33] 是「列舉」不是位元欄位。
    //   證據（0x42010bf7，封包解析函式內）：
    //     42010bf7: l8ui  a7, a2, 33     ; a7 = p[33]
    //     42010bfc: addi  a5, a7, -3
    //     42010bff: extui a5, a5, 0, 8   ; ★ 先收成無號 8-bit
    //     42010c02: bltui a5, 3, ...     ; → p[33] ∈ {3,4,5}
    //     42010c07: bnei  a7, 6, ...     ; → p[33] == 6
    //   `extui 0,8` 後才 `bltui 3` 是「無號集合成員測試」的典型寫法；位元欄位不會這樣寫。
    //   全映像對 payload[33] 沒有任何 `& mask` 或 `extui ...,N,1` 用法。
    //   舊版的 bit0=AP啟用 / bit1=扶方向盤 / bit2=立即接管 是自創解讀，已移除。
    uint8_t apStateCode = 0;        // payload[33]：AP 狀態列舉。已知 {3,4,5} = AP 作用中、6 = 需駕駛注意
    // ★ §74 官方對照（DBC `DAS_autopilotState`，ID399 bits 0..3）：
    //   0 DISABLED／1 UNAVAILABLE／2 AVAILABLE／3 ACTIVE_NOMINAL／4 ACTIVE_RESTRICTED／
    //   5 ACTIVE_NAV／8 ABORTING／9 ABORTED／14 FAULT／15 SNA
    //   ⇒ 我哋嘅「{3,4,5} = 作用中」同官方**逐值吻合**（三個 ACTIVE_*）。
    //   ⚠ 官方列舉**冇 6**；6 屬於另一條官方欄 `DAS_autopilotHandsOnState`
    //   （bits 42..45：0 NOT_REQD／1 REQD_DETECTED／2 REQD_NOT_DETECTED／3 REQD_VISUAL／
    //   4 CHIME_1／5 CHIME_2／6 REQD_SLOWING／…／15 SNA）。即 p[33]==6 好可能係
    //   發射器把 hands-on 塞落同一格 ⇒ 「需駕駛注意」語義仍靠原廠反組譯，唔改。
    //   ⚠ drive_1401 全程 p[33] 恆 1（AP 未用），故 3/4/5/6 喺呢條流未獲實測支持。

    uint8_t apMainState = 0;        // payload[34]：AP 主狀態列舉，決定顯示哪條狀態訊息（k8–k12）
    uint8_t apAuxByte   = 0;        // payload[35]：非 0 時原廠分派函式走另一條路徑；語意未解
    bool apEngaged   = false;       // AP 作用中 ← (payload[33] ∈ {3,4,5})，原廠在此集合顯示 APPLY STEERING
    bool apAttention = false;       // 需駕駛注意 ← (payload[33] == 6)，原廠用它把 APPLY STEERING 升級為 PAY ATTENTION
    bool apDisplayGate = false;     // 原廠 car[45]：(p[33] ∈ {3,4,5}) || ((p[33]==6) && !(p[21]&0x08))
    bool autoParkFlag  = false;     // 原廠 car[44]：(p[21] & 0x08) && (p[33] == 6)

    // 6. 胎壓與電機
    float tpms[4] = {2.9f, 2.9f, 2.9f, 2.9f}; // [0]:左前FL, [1]:右前FR, [2]:左後RL, [3]:右後RR (Bar，raw×0.025 — §65 三源定案)
    // ★ §65：tpms[] 嘅 2.9 只係「未收數據」佔位值。渲染必須同時檢查 tpmsReceived[i]
    //   （小程序同一條規則：null → 顯示無數據，唔好顯示垃圾值）。
    bool tpmsReceived[4] = {false, false, false, false};
    // ★ §13 (2026-09-24 V3.23 RE @0x42010e53–0e9a)：原厂每輪另有 1-bit 警報旗標 ×2
    //   （raw8 寫入結構 +20 之後，b13 bit2 → +24、b13 bit3 → +28）。
    // ★ §74 官方命名：TPMS 警報喺官方係**四個** 1-bit 旗標 —— DBC `UI_a013_TPMSHardWarning`／
    //   `UI_a014_TPMSSoftWarning`／`UI_a015_TPMSOverPressureWarning`／
    //   `UI_a016_TPMSTemperatureWarning`；VDF 76-byte 有 `tpmsSoftWarning`394/1／`tpmsHardWarning`395/1。
    //   ⇒ 我哋只有 b13 bit2/bit3 兩格，官方四條過壓／高溫旗標喺呢條流**無載體**（窄化）。
    //   ⚠ bit↔級別次序未定案：VDF 係 soft 喺低 bit、hard 喺高 bit，而 DBC 順序相反
    //   （hard 12／soft 13）⇒ 下面命名跟 VDF（同我哋同一個 app 嘅 packer），
    //   但兩者只能有一個啱，定案前唔準拿呢兩格做渲染輸入（照舊只 log）。
    bool tpmsSoftWarning[4] = {false, false, false, false}; // b13 bit2（VDF 命名候選，語義未定案）
    bool tpmsHardWarning[4] = {false, false, false, false}; // b13 bit3（同上）

    // 6.5 §13 原廠有讀、我哋未渲染嘅欄位登記（只入數據層＋[TS$ PKT]，唔畫——寧缺勿誤）
    uint8_t  stock_b0 = 0;          // 圖標狀態列舉（V3.23 0x4200ca5c switch1..5；AP 狀態候選）
    uint8_t  stock_b17 = 0;         // 狀態列舉，==5 兩版觸發繪圖
    uint8_t  stock_b18b7_b19b0 = 0; // 2-bit 複合旗標 (b19.bit0<<1 | b18.bit7)（OTA→0x4200d3b0）
    uint16_t stock_u16_29_30 = 0;   // u16 成對（恆 0＝未覆蓋，第二程充電/能量事件激發）
    uint8_t  stock_b36 = 0;         // 70-byte 表 index（V3.23 @0x42012915）
    uint8_t  stock_b35 = 0;         // 分派函式 a6 參數（本程恆 0）；@0x4200c630 入口去抖鎖機鍵：≠0→5 幀計數鎖存（0x3fc9cb36/38），0→再 20 幀寬限後復位
    uint8_t  stock_b38 = 0;         // 帶偏移物理量候選（OTA −108/190 閘同款；恆 12＝未覆蓋）
    int16_t  stock_s16_43_44 = 0;   // s16 LE16（OTA 三處實錘；b44=符號位；加速度/yaw 候選）
    uint8_t  stock_b37 = 0;         // 模式列舉（V3.23 {3..6} 特殊表；OTA +37==4 充電完成／==5 充電停止）
    // ★ §65（2026-09-25 對外部取證文檔）：以下兩格對方有宣稱、我哋有反證，但語義仍未定案
    //   ⇒ 只入數據層＋[TS$ PKT] 1 Hz flash log，唔渲染（寧缺勿誤）。
    uint8_t  stock_b8 = 0;          // 全程恆 2（12,864/12,864）。文檔稱「行車段恆 0」＝實測否證
    uint8_t  stock_b9 = 0;          // 0–100 平滑振盪量：14:05:52–14:10:43 喺 D 檔 99→64→99（544 幁）
                                    // ⇒ 文檔「b9=SoC%」第四反證（SoC 唔會回升；b22 先係 SoC）

    // 7. 時間與氛圍燈
    uint32_t timestamp = 0;         // 車機 Unix 時間戳
    uint8_t hour = 12;
    uint8_t minute = 0;
    uint8_t second = 0;
    bool ambientLightEquipped = false;  // 是否配備原廠氛圍燈
    uint16_t ambientLightColor = 0xFFFF;// RGB565

    // 9. 螢幕亮度（車機同步）
    //     ★ §81（2026-10-08）：車機螢幕電源／亮度經 raw76 bit64／bit67 直送（§2 已證），
    //     唔再靠「未發現獨立欄位」嘅舊講法。displayOn==0（封包 fresh＋泊車＋冇門開）
    //     ⇒ HUD 跟住待機；displayBrightness 0–127 ×2 ⇒ 0–254 映射 CO5300 0x51，
    //     下限 HUD_BRIGHT_NIGHT（行車安全件，唔跟足 0）。寫入點：Raw76Codec::raw76ApplyTo。
    uint8_t screenBrightness = 128;     // 開機預設 50% (128/255)
    bool displayOn = false;             // raw76 bit64：車機螢幕電源（§81 OFF 方向）
    uint8_t displayBrightness = 0;      // raw76 bit67：車機亮度 0–127（§81 ×2 映射）

    // 8. 狀態與錯誤
    bool isLinked = false;          // 發射器連線正常
    uint8_t errorCode = 0;          // 0: 正常, 1: ERR 01, 2: ERR 02 (未校準), 3: ERR 03
    uint32_t lastUpdateMs = 0;
    // ★ §66（2026-09-25）：「記錄內容」最後變化嘅 millis()（指紋排除時間戳＋噪声欄位）。
    //   用嚟偵測「封包照送但內容係快照相」＝車機螢幕關／車輛休眠而發射器未斷線嘅代理。
    //   0 = 未收到過任何完整記錄。
    uint32_t dataChangedMs = 0;
    // ★ §68（2026-09-26）即時優先閘門（Live-Edge Gate）。
    //   telemStale：true = 偵測到內容落後本地時間超標，積壓舊幀正在丟棄中。
    //   resyncEpoch：每次「由丟棄回到即時」+1。顯示層看到 epoch 改變就直接
    //   對齊最新值（jump/resync），不可逐格重播已被取代的歷史。
    bool     telemStale  = false;
    uint32_t resyncEpoch = 0;
};

// ★ §75n（2026-10-06）無號「現在 − 時間戳」防護。
//   為什麼需要：`lastUpdateMs`／`dataChangedMs` 由**解析端**寫（TeslaSerial::update()
//   喺開頭就取樣 `now`，收到封包先寫 `millis()` ⇒ 時間戳可以比 `now` 新）；渲染端
//   亦係取樣 `now_ms` 之後先由佇列攞快照（跨核，同一情況）。此時
//   `now - ts` 喺 uint32 底下會回捲成 ≈ 49.7 天 ⇒ 「幾秒前啱啱收到封包」被讀成
//   「12 秒／120 秒完全冇資料」。枱架實測（17.9 Hz 注入，60 秒視窗）：`isLinked` 以
//   封包節奏翻轉（288 次 `- ALREADY LINKED` ＋ 283 次 standby），每翻轉一次
//   就 (a) 觸發 `telemEventKey` 變動 ⇒ §63d 的 50 ms 合併節流被繞過，(b) 解鎖
//   `!s_car.isLinked` 嘅看門狗分支 ⇒ 連打緊數資料顯示「無連線」，(c) 印兩行 log。
//   「未來時間戳」嘅語意就係「最新」⇒ 回傳 0，讓所有門檻都不成立。
static inline uint32_t hud_elapsed_ms(uint32_t then, uint32_t now) {
    return (now >= then) ? (now - then) : 0u;
}

class TeslaSerial {
public:
    void begin();
    void update();
    TeslaCarStatus getStatus();

    /** 取得 BLE 連線診斷快照（含已停留時間）。供螢幕面板與序列埠使用。 */
    BleDiagnostics getBleDiag();

    /** 要求下一輪 update() 立即重試連線（略過退避）。供除錯按鍵／指令觸發。 */
    void requestReconnect();

    /**
     * 只設定目標 MAC（NVS `wchAddress`），**不進行任何連線動作**（2026-09-21，§27）。
     * 這是 NVS 存過的 MAC 進入物件的唯一路徑；掃描命中判定（isStockTransmitterHit
     * 的 targetMac 覆蓋）與診斷顯示都讀它。
     *
     * @param mac MAC 字串（如 "05:DF:39:4C:99:B4"）；nullptr 或空字串則不動作。
     */
    void setTargetMac(const char* mac);

    /** 取得目前設定的目標 MAC */
    const char* getTargetMac() const { return m_targetMac; }

    /** 供 Native NimBLE 掃描回調更新診斷快照與資料 */
    void addScanDiag(const char* name, const char* mac, int16_t rssi, bool matched);
    void onNimBleData(const uint8_t* pData, size_t length);
    void startNimBleFallbackScan();
    void connectNimBleTarget(const void* addrPtr);
    void onNimBleDisconnect();

private:
    // --- 注入流狀態機（§80）：0xA5 0xA5 0x5A 信封 + 76-byte raw76 幀 ---
    //     '~' 指令由 teslaHandleCommandChar 前置認前綴（只睇指令緩衝閒置，唔睇信封
    //     狀態 ⇒ DEBUG build 幀內容含 0x7E 會俾指令通道食走；出廠版 §71b 無此問題）。
    //     幀間 100ms 逾時自動回到 IDLE（時間戳喺信封首 byte 武裝，§80a）。
    //     ★ §91④（2026-10-10）：呢度一直寫「0x5A」，但實作由 §80 起冇check 第三粒
    //     ⇒ 枱架漏一粒 byte 就會令下一幀 window 移位、成欄錯位（§5.8 「欄位竄入」根因）。
    //     現已補返，工具端 `hud_simulator.py` 嘅 `ENVELOPE` 要一齊改（3 byte）。
    void processStreamByte(uint8_t c);
    void ingestRaw76(const uint8_t* data, size_t len);
    void emitTeslaDiagLine(const char* basis, uint8_t rawGear, uint8_t doors);
    uint8_t  m_streamState = 0;        // 0 IDLE／1 已見 A5／2 已見 A5A5 等 0x5A／3 收幀中
    uint8_t  m_streamBuf[76] = {0};
    size_t   m_streamLen = 0;
    uint32_t m_streamLastByteMs = 0;

    // --- 診斷輔助（2026-09-20）---
    void diagSetState(BleLinkState st, uint8_t fail = BLE_ERR_NONE);
    void diagResetScan();
    void diagAddScan(const char* name, const char* mac, int16_t rssi, bool matched);

    char m_targetMac[24] = TITA_TX_DEFAULT_MAC;
    uint32_t m_lastSuccessPacketMs = 0;
    uint32_t m_lastReconnectAttemptMs = 0;

    // --- BLE 診斷狀態（2026-09-20）---
    BleDiagnostics m_bleDiag = {};
    uint32_t m_bootMs = 0;
    bool     m_forceReconnect = false;   // requestReconnect() 設起
    /**
     * 開機後是否還欠一次「首次連線嘗試」（2026-09-21，§27）。
     * begin() 設為 true，update() 首次執行時消費（設 false）並立刻嘗試掃描，
     * 免被 30 秒退避閘門擋到 t≈30.5s。這是「只消費一次」的狀態。
     */
    bool     m_bootConnectPending = false;
};

extern TeslaSerial g_TeslaSerial;

// ------------------------------------------------------------------------------
// 狀態／錯誤碼的顯示字串（全域自由函式，2026-09-20）
// ------------------------------------------------------------------------------
// 刻意放在 class 之外：NaviUI.cpp 與 main.cpp 是以「不經物件」的方式呼叫
// （bleStateNamePublic(state)），因為它們只需要把列舉轉成字串，不需要實例。
// 定義在 TeslaSerial.cpp，與內部的 bleStateName()/bleFailName() 共用同一張表。
const char* bleStateNamePublic(uint8_t s);
const char* bleFailNamePublic(uint8_t f);

