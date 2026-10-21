#pragma once
#include <Arduino.h>

// ==============================================================================
// 車載發射器的比對條件（單一真相來源）
// ------------------------------------------------------------------------------
// 發射器嘅廣播名稱是 **"TITA"**（唔係 "TITA_BLE"）。名稱／MAC 字面一律經本檔
//   常數引用，唔准散落喺各 .cpp —— 散落嘅字面一旦要改就會漏。
//
// ⚠ 比對採**前綴包含**（indexOf），故 "TITA" 亦會命中 "TITA-HUD-NAVI"。
//   這對本用途是**可接受且刻意**的：車載發射器就叫 TITA；而 HUD 自身廣播的是
//   "TITA-HUD-NAVI"（HudBleServer.cpp），這條前綴包含比對就是它唯一的下游依賴。
//   自我匹配風險由 isStockTransmitterHit() 內嘅 "-HUD-NAVI" 排除過濾擋掉，
//   最終命中仍以服務／特徵訂閱成敗為準（連自己會失敗並有明確狀態碼）。
// ==============================================================================

// ==============================================================================
// 車況鏈路
// ------------------------------------------------------------------------------
// 唯一入口＝原生 NimBLE 客戶端訂閱發射器嘅 76-byte raw76 幀，交 Raw76Codec 解碼。
// USB／BLE 注入流用二進位信封 0xA5 0xA5 0x5A + 76 bytes（見 TeslaSerial::processStreamByte），
// '~' 指令只在流狀態機 IDLE 時辨認。
// ==============================================================================

// ==============================================================================
// 原廠發射器廣播名稱與 MAC 定義
// ------------------------------------------------------------------------------
// 寫死嘅發射器 MAC 有 3 個（完整 17 字元）：
//       05:DF:39:4C:99:B4
//       05:DF:39:4C:99:B5
//       E4:DE:9F:A7:14:54
//   （原廠 NVS 另有 `wchAddress` 鍵，用於記住「上次配對的 MAC」，但那不是寫死值。）
// ==============================================================================
#define STOCK_TX_NAME_TITA         "TITA"
#define STOCK_TX_NAME_TITA_ULTRA   "TITA_ULTRA"
#define STOCK_TX_NAME_TITA_SENDER  "TITA_SENDER"

// 原廠發射器 MAC 前綴（由上述 3 個完整 MAC 歸納；05:DF:39 涵蓋前兩筆）
#define STOCK_TX_MAC_E4DE9F        "E4:DE:9F"

// ==============================================================================
// 發射器 **V1.70** 自建嘅 NimBLE GATT 通道身份（車況 raw76 幀嘅實際載體）
//   · 廣播裝置名 `TITA_BLE`
//   · 服務 `4fafc201-1fb5-459e-8fcc-c5c9c331914b`
//   · 特徵 `beb5483e-36e1-4688-b7f5-ea07361b26a8`（READ|NOTIFY，單一 notify 推 76-byte 幀）
//   掃描命中優先以「廣播內含 4fafc201 服務」為準。
// ==============================================================================
#define TITA_V170_NIMBLE_NAME      "TITA_BLE"
#define TITA_V170_SERVICE_UUID     "4fafc201-1fb5-459e-8fcc-c5c9c331914b"
#define TITA_V170_CHAR_UUID        "beb5483e-36e1-4688-b7f5-ea07361b26a8"

extern const char* const STOCK_TX_NAMES[];
extern const size_t STOCK_TX_NAMES_COUNT;

extern const char* const STOCK_TX_MAC_PREFIXES[];
extern const size_t STOCK_TX_MAC_PREFIXES_COUNT;

/**
 * 已知發射器的 MAC 前綴（原廠寫死 MAC 為 05:DF:39:4C:99:B4 / …B5 / E4:DE:9F:A7:14:54）。
 */
#define TITA_TX_MAC_PREFIX   "05:DF:39"

/**
 * 原廠 NVS `globalConfig` / `wchAddress` 的預設 MAC（完整 17 字元）。
 *
 * ⚠ 與 `TITA_TX_MAC_PREFIX` 是**不同用途**，不可互相取代：
 *   - `TITA_TX_MAC_PREFIX`（"05:DF:39"）用於**掃描命中判斷**（比對子字串）。
 *   - `TITA_TX_DEFAULT_MAC`（完整 MAC）用於**連線目標的預設值**。
 *   車上發射器的真實 MAC 需以實車掃描結果寫入 NVS `wchAddress` 覆蓋（優先於此預設）。
 *
 * 單一來源：`main.cpp` 嘅 NVS 預設引數與 `m_targetMac` 初始值全部引用此巨集。
 */
#define TITA_TX_DEFAULT_MAC  "05:DF:39:4C:99:B4"

/**
 * 統一發射器比對函式（含防禦性自身廣播 "-HUD-NAVI" 排除過濾）
 */
bool isStockTransmitterHit(const char* name, const char* mac, const char* rawStr = nullptr, const char* targetMac = nullptr);

// ==============================================================================
// BLE 連線診斷
// ------------------------------------------------------------------------------
// 目的：卡喺連線某一步時，可以從螢幕判斷卡咗邊度。本結構把狀態機、掃描結果、
//   錯誤碼、時間戳全部保留下來，同時供「序列埠」與「螢幕面板」使用。
//
// 為什麼不只用 Serial 日誌：實車測試時 HUD 裝在車上、USB 不一定接得到，
//   螢幕是唯一一定看得到的輸出。
// ==============================================================================

/** 連線狀態機（原生 NimBLE 客戶端路徑）。 */
enum BleLinkState : uint8_t {
    BLE_IDLE = 0,       // 尚未開始
    BLE_SCANNING,       // 原生 NimBLE 掃描 'TITA' 發射器中（3s 窗，2s 節流）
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
 *  取證出處：src/Raw76Codec.h 嘅欄位表＋ 1 Hz log 行 `[RAW76] … light=<st>/<sw>/<hi>`
 *  嘅**中間嗰個**；同一個值經 `car.lightSwitch` 俾 TaskDisplay 分「早／晚」亮度模式。
 *  注意 AUTO(0) 本身唔分日夜——早上暗環境開喺 AUTO 都會亮燈，所以「有冇亮燈」要照
 *  `isHeadlightOn` 判，唔准單食呢個欄。 */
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
    int speed = 0;                  // 即時車速，**km/h 基準**：
                                    //   distanceUnits 置位 ⇒ 解碼層已 round(1.609344×raw) 轉 km/h；
                                    //   渲染層要 mph 就食 unitIsMph ×0.621371 換返
    uint16_t speedRaw = 0;          // 車速原始 16-bit 值（未換算，僅供診斷／日誌）
    //   官方 `DI_uiSpeed` 係 9-bit、域 [0|510]，而 511 = `DI_UI_SPEED_SNA`（「無效值」，唔係時速）
    //   ⇒ 讀到 0x1FF／0xFFFF 一律當「無資料」，唔準顯示成 511 km/h（見 raw76ApplyTo／ingestRaw76）。
    char gear = 'P';                // 檔位 'P','R','N','D' ← raw76 gear：1P/2R/3N/4D／0 INVALID／7 SNA ⇒ 一律落 P
                                    //   （同官方 DBC `DI_gear`（ID118, bits 21..23）逐值吻合）
    float powerKw = 0.0f;           // 整車功率 kW ＝ battVoltageRaw × smoothBattCurrentRaw / 1e6（＋行駛／−回充 regen）
    uint16_t powerBarPx = 0;        // 功率條長度 0..222 px（dead zone：行駛 ≤3／回充 ≤2 → 0）
    bool   powerIsRegen = false;    // 功率條方向：true＝回充，false＝行駛
    bool isHold = true;             // 自動駐車 HOLD ← raw76 `DI_vehicleHoldTelltaleOn`（官方 telltale，1 bit 語義一致）
    uint8_t driveMode = 1;          // 0 CHILL／1 SPORT／2 PERFORMANCE ← raw76 `UI_pedalMap`（官方列舉；3＝未定義 ⇒ 解碼層 clamp 做 0）
    bool unitIsMph = false;         // 車速單位：true = MPH，false = KM/H ← raw76 header `distanceUnits`
    //   ⚠ 唔準即改極性：官方 CAN 幀 DBC（`DI_uiSpeedUnits`）係 1=KPH／0=MPH，同呢度相反；
    //   現行口徑（置位 ⇒ MPH）係照發射器 re-pack 嘅實證，收口要靠實車切去 mph 再擷取一次。
    uint16_t vehicleHeading = 0;    // 羅盤方位角 0~359°（0=正北；§117⑦ 實車證**逆時針**，90=西）← raw76 vehicleHeading 9u@114

    // 1.1 多工通道：raw76 幀內無對應載體 ⇒ 呢個欄目前冇寫入點，只保留結構。
    uint16_t mux[8] = {0};          // 多工通道原始值（×10 定點數）

    // 2. 電池與續航
    int batterySoc = 0;             // 電量百分比 0-100%（未連線預設 0，配合 Loading 動畫）
    int remainRangeKm = 0;          // 剩餘續航里程 km ← raw76 `uiRange`（英里 raw，恆 round(1.609344×raw)）
                                    //   0／1023(SNA) ⇒ 當無資料，唔清欄
    // charging 狀態用官方 `BMS_uiChargeStatus`（ID212，3-bit）嘅**編號**：
    //   0 DISCONNECTED／1 NO_POWER／2 ABOUT_TO_CHARGE／3 CHARGING／4 COMPLETE／5 STOPPED
    //   （raw76 `chargeStatus` 直接攜帶官方編號）⇒ 唔准再引入自家編號。
    uint8_t chargeStatusCode = 0xFF;  // 官方列舉；0xFF = 未知（無實證來源時唔准假裝 0=未充電）
    bool isChargingNow = false;       // ← raw76 `BMS_uiChargeStatus >= 2`
    bool chargeComplete = false;      // charging && uSOE >= 100 ⇒「充電完成」
    uint16_t chargeRemainMin = 0;     // 剩餘充電時間（**分鐘**；VDF 欄名 chargeHoursRemaining 係誤名，實際單位係分）
    bool isChargingPlugged = false;   // raw76 無「插槍／充電口開」載體 ⇒ 無寫入點；消費者一律食 isChargingNow
    float chargingPowerKw = 0.0f;   // §111① 充電功率 kW ← Raw76Codec：ΔkwhChargeTotal(Wh)/Δt 差分＋EMA；未插/完成/停止=0

    // 3. 車門與車身 ← raw76 `doorBits` 低 6 位（序已證：FL FR RL RR Frunk Trunk）
    bool doorDriverOpen = false;    // 主駕門開啟   (bit 0)
    bool doorPassOpen = false;      // 副駕門開啟   (bit 1)
    bool doorRearLeftOpen = false;  // 左後門開啟   (bit 2)
    bool doorRearRightOpen = false; // 右後門開啟   (bit 3)
    bool frunkOpen = false;         // 前備箱開啟   (bit 4, FRUNK)
    bool trunkOpen = false;         // 後備箱開啟   (bit 5, TRUNK)

    // 轉向／雙閃（raw76「左 2-bit／右 2-bit／高位 4-bit」結構，官方 DBC
    //   `VCFRONT_lighting` 命名）：
    //     bits 0..1 `indicatorLeftRequest` ：0 TURN_SIGNAL_OFF／1 暗階段／2 亮階段
    //     bits 2..3 `indicatorRightRequest`：同上
    //     bits 4..7 `hazardLightRequest`   ：0 NONE／1 BUTTON／2 LOCK／3 UNLOCK／4 MISLOCK／
    //                                        5 CRASH／6 CAR_ALARM／7 DAS／8 UDS
    //   ⇒ `isTurn*` 只在 **2（亮階段）** 為真，渲染層即刻同車身硬件 100% 同步閃爍，
    //   **唔准再加任何軟體假時鐘**（打燈期間 raw 嘅 1↔2 交替正係明滅兩階段 @≈1.43 Hz）。
    //   `hazardLightRequest > 0`（雙閃）⇒ 左右同時跟「任一側亮階段」閃。
    //   ⚠ BSM 連動判「打燈中」用 turnLevel != 0（含暗階段），唔好用閃爍相位 bool。
    uint8_t turnLevelLeft = 0;      // raw76 `VCFRONT_indicatorLeft` 原值（0/1/2；3＝官方 SNA）
    uint8_t turnLevelRight = 0;     // raw76 `VCFRONT_indicatorRight` 原值
    bool isTurnLeft = false;        // 左轉向燈硬體同步閃爍（亮階段）
    bool isTurnRight = false;       // 右轉向燈硬體同步閃爍（亮階段）
    uint8_t turnLightLeftState = 0;  // 0=熄, 1=亮, 2=盲區警告, 99=雙閃（無 raw76 載體 ⇒ 無寫入點）
    uint8_t turnLightRightState = 0; // 同上 ⇒ 無寫入點
    bool isLowBeam = false;         // 近光燈 ← raw76 lightingState == 4
    bool isHighBeam = false;        // 遠光燈 ← raw76 highBeamStatus == 1
    bool isFogLight = false;        // 前霧燈 ← raw76 frontFogStatus
    bool isHeadlightOn = false;     // 大燈開啟＝近光／遠光／霧燈任一著
    bool headlightSourceSet = false; // raw76ApplyTo 有無寫過大燈欄組
    // 車燈開關位置（raw76 lightSwitch），俾 TaskDisplay 分「早／晚」亮度模式。
    //   預設 LS_SNA＝未收到 ⇒ 判 mode 時只靠燈號（isHeadlightOn），唔會當「開咗燈」。
    uint8_t lightSwitch = LS_SNA;
    bool blindSpotLeft = false;     // 左側盲區（級別 1／2 即 true；3=SNA 唔命中）
    bool blindSpotRight = false;    // 右側盲區
    uint8_t blindSpotLevelLeft = 0;   // raw76 原始 2-bit 級別 0無/1 L1/2 L2/3 SNA
    uint8_t blindSpotLevelRight = 0;  // raw76 原始 2-bit 級別 0無/1 L1/2 L2/3 SNA
    uint8_t accelPedalRaw = 0;        // raw76 accelPedalPos 0-255 raw（刻度未定案 ⇒ 只作調試參考）
    // §149（2026-10-18）用家直令「不是用 accelLongitudinal / accelLateral？？」⇒ 呢兩條
    //   **破 Raw76Codec.h 檔頭「刻度未定案唔准入渲染」嘅舊紅線**（拍板人＝用家）。
    //   刻度用 2026-10-10 實車單樣本經驗值 ÷30≈G（Raw76Codec.cpp:266-268：加速 ~+25／
    //   回收 ~−19／橫向過彎 ~±17）；符號照同段：+＝加速。枱架 A/B 靠 [CS] 行嘅 rl=/rr=。
    int8_t accelLongitudinal = 0;     // raw76 accelLongitudinal 8s @bit432（÷30≈G）
    int8_t accelLateral = 0;          // raw76 accelLateral 8s @bit440（÷30≈G）
    uint8_t apSteeringState = 0;    // 方向盤狀態：0=正常/關閉, 1=ACC巡航(灰色), 2=Autopilot(藍色/彩虹)
    uint8_t fcwWarning = 0;           // raw76 forwardCollisionWarning 0-3（AEB 預警：背景變紅）
    uint8_t laneDepWarning = 0;       // raw76 laneDepartureWarning 0-7（未入渲染，供調試）
    bool apHandsOnAlert = false;    // 請輕轉方向盤警報 ← raw76 autopilotHandsOnState ∈ {3,4,5}
    // 渲染層要按 hands-on **分級**做唔同視覺（藍閃＝扶手請求、琥珀閃＝最後警告/即退出），
    //   bool 表達唔到 ⇒ 直通官方列舉原值。
    //   口徑：raw76 `DAS_autopilotHandsOnState`（DBC：0 NOT_REQD／1 REQD_DETECTED／
    //   2 REQD_NOT_DETECTED／3 REQD_VISUAL／4 CHIME_1／5 CHIME_2／6 REQD_SLOWING／15 SNA）。
    uint8_t apHandsOnCode = 0;
    bool driverBrake = false;       // 駕駛踩腳煞 ← raw76 driverBrakeApply
    bool brakePark = false;         // 手煞車 ← raw76 brakePark == 1
    bool brakeLightOn = false;      // 煞車燈亮 ← raw76 brakeLightStatus != 0（含 Regen 減速亮燈）
    bool tpmsWarning[4] = {false, false, false, false}; // 四輪警報 (FL, FR, RL, RR)＝soft OR hard 合併
    // 以下為小程序對帳欄位組，全部由 Raw76Codec 每幀重算：
    uint8_t speedLimitKmh = 0;      // 限速牌 km/h ＝ fusedSpeedLimit × 5；0＝無資料唔顯示
    bool   speeding = false;        // 超速閃爍閘：speed >= floor(1.1 * limit) && speed >= 60（雙條件）
    // 交通燈控制（Traffic Control，raw76 bit 240-250）
    //   tcControlLightState：0=無號誌, 1=紅燈, 2=綠燈
    //   tcControlDistance：距離停止線公尺數，254/255=SNA（無偵測）
    uint8_t trafficLightState = 0;  // 交通燈狀態：0無/1紅/2綠
    uint8_t trafficLightDistance = 255;  // 距離停止線 (m)；254/255=無偵測
    float  insideTempC = 0.0f;      // 車內溫度 °C ＝ raw/10 − 40（tempIdx==0 嗰幀先寫入）
    bool   insideTempValid = false; // raw ∈ {0, 2047} ⇒ SNA 無資料（唔顯示，寧缺勿誤）
    float  outsideTempC = 0.0f;     // 車外溫度 °C ＝ raw/2 − 40（tempIdx==1 嗰幀先寫入）
    bool   outsideTempValid = false;// 同上
    // hazard 嘅正牌載體 ＝ raw76 `hazardLightRequest`（bit180／4-bit 原因碼：0 NONE／
    //   1 BUTTON／2 LOCK／3 UNLOCK／4 MISLOCK／5 CRASH／6 CAR_ALARM／7 DAS／8 UDS），
    //   由 Raw76Codec::raw76ApplyTo 寫入。
    //   ⚠ 唔準用其他燈光欄位嘅高位 bit 當 hazard；渲染接駁屬版面改動 ⇒ 要四邊同步。
    bool isHazardActive = false;    // ← hazardLightRequest ∈ [1..8]
    uint8_t hazardRequestCode = 0;  // 原因碼原值（0＝NONE）；數據層＋[RAW76] 1 Hz 日誌
    float radarDistanceM = 2.5f;    // 倒車超聲波測距 (m)：raw76 全 608 bit 冇泊車測距欄 ⇒ 無寫入點
    bool radarValid = false;        // ⇒ 恆 false。UI 必須按「無資料」處理，絕不可當 0.0 m（STOP 誤報）
    //   ★ 盲點確認（2026-10-10 實車泊車 Log 全域掃描）：Raw76 協議中完全沒有包含
    //   Tesla Vision 或 USS 的泊車距離測距訊號 (PARK_status)。在極限倒車入庫至停止的
    //   過程中，所有保留位元 (Reserved bits) 完全處於靜態（無變化）。若要在儀表盤實作
    //   「水波紋」或「障礙物距離 (cm)」顯示，必須要求發射器硬體供應商更新韌體，攔截
    //   原廠 CAN 的 PARK_status2 訊號，並將數據寫入目前閒置的 _reserved15 (15-bit) 區塊。
    int16_t steeringAngle = 0;      // 舵角，渲染層口徑 **1°/tic**（由 raw76 0.1°/tic 原值 ÷10 取整）
    //   raw76 `steeringAngle` 係 14-bit 有號（官方 DBC factor 0.1／offset −819.2
    //   ⇒ 官方單位 0.1°/tic，直行＝0）；原值留喺 Raw76Snapshot.steeringAngle01。
    //   ⚠ 刻度未收口：本欄維持 1°/tic，待實車同 app `steeringAngle` 對數。

    // §124 方向盤控制鍵（SWC）原值直通，俾 main.cpp 做「長按進入 config mode」偵測。
    //   raw76 位：swcLeftButton 3u@272／swcleftScroll 2u@275／swcRightButton 3u@280／
    //   swcRightScroll 2u@283（見 Raw76Codec.cpp X-macro 表）。
    //   ⚠ **碼值語義未實車證實**（邊個碼＝按下、邊個碼＝向左滾未定案）⇒
    //     呢四欄只准：①入 [RAW76] 取證行同實車對帳；②經配置頁 trig_source/trig_code
    //     由用家喺實車觀察後先至揀啱嗰格。渲染層其他地方唔准食。
    uint8_t swcLeftButton  = 0;
    uint8_t swcLeftScroll  = 0;
    uint8_t swcRightButton = 0;
    uint8_t swcRightScroll = 0;

    bool cornerRadarLeft = false;   // 左後角障礙感應：raw76 無載體 ⇒ 無寫入點
    bool cornerRadarRight = false;  // 右後角障礙感應：同上

    // 5. 輔助駕駛 (AP / FSD)
    uint8_t apStateCode = 0;        // ← raw76 `DAS_autopilotState`：AP 狀態列舉（**唔係位元欄位**）
    //   官方列舉（ID399 bits 0..3）：0 DISABLED／1 UNAVAILABLE／2 AVAILABLE／3 ACTIVE_NOMINAL／
    //   4 ACTIVE_RESTRICTED／5 ACTIVE_NAV／8 ABORTING／9 ABORTED／14 FAULT／15 SNA
    //   ⇒ 解碼層以 {3,4,5} = AP 作用中（官方三個 ACTIVE_*）。

    uint8_t apMainState = 0;        // 派生：apAttention ? 3 : 0（俾渲染分派狀態訊息）
    uint8_t apAuxByte   = 0;        // raw76 無對應載體 ⇒ 無寫入點
    bool apEngaged   = false;       // AP 作用中 ← raw76 autopilotState ∈ {3,4,5}
    bool apAttention = false;       // 需駕駛注意 ← raw76 autopilotHandsOnState ∈ {3,4,5}
    bool apDisplayGate = false;     // AP 圖標閘 ← apEngaged || apAttention
    bool autoParkFlag  = false;     // raw76ApplyTo 未寫呢格 ⇒ 恆 false

    // 6. 胎壓與電機
    float tpms[4] = {2.9f, 2.9f, 2.9f, 2.9f}; // [0]:左前FL, [1]:右前FR, [2]:左後RL, [3]:右後RR (Bar，raw×0.025)
    //   tpms[] 嘅 2.9 只係「未收數據」佔位值。渲染必須同時檢查 tpmsReceived[i]
    //   （未收 ⇒ 顯示無數據，唔好顯示垃圾值）。
    bool tpmsReceived[4] = {false, false, false, false};
    // TPMS 警報：raw76 每幀一輪 mux 帶兩格 1-bit 旗標（`tpmsSoftWarning`／`tpmsHardWarning`）。
    //   官方 DBC 其實有 4 條（`UI_a013_TPMSHardWarning`／`UI_a014_TPMSSoftWarning`／
    //   `UI_a015_TPMSOverPressureWarning`／`UI_a016_TPMSTemperatureWarning`）⇒ 過壓／高溫兩條
    //   喺呢條流**無載體**（窄化）。
    //   ⚠ soft↔hard 嘅 bit 次序 VDF 同 DBC 相反、未定案 ⇒ 只准用「soft OR hard」呢個
    //   次序无关嘅合併語義入渲染（即 car.tpmsWarning[]）；分級本身只 log。
    bool tpmsSoftWarning[4] = {false, false, false, false}; // 分級旗標（次序未定案 ⇒ 唔准入渲染）
    bool tpmsHardWarning[4] = {false, false, false, false}; // 同上

    // 6.5 語義未定案嘅原廠欄位登記：raw76 無對應載體 ⇒ 呢組欄冇寫入點、亦唔准入渲染
    //     （寧缺勿誤），只保留結構供日後實車取證時接駁。
    uint8_t  stock_b0 = 0;          // 圖標狀態列舉候選（AP 狀態）
    uint8_t  stock_b17 = 0;         // 狀態列舉（==5 觸發繪圖）
    uint8_t  stock_b18b7_b19b0 = 0; // 2-bit 複合旗標 (b19.bit0<<1 | b18.bit7)
    uint16_t stock_u16_29_30 = 0;   // u16 成對
    uint8_t  stock_b36 = 0;         // 表 index
    uint8_t  stock_b35 = 0;         // 分派參數（入口去抖鎖機鍵候選）
    uint8_t  stock_b38 = 0;         // 帶偏移物理量候選
    int16_t  stock_s16_43_44 = 0;   // s16 LE16（加速度/yaw 候選）
    uint8_t  stock_b37 = 0;         // 模式列舉（充電完成／停止）
    uint8_t  stock_b8 = 0;          // 恆 2（語義未定案）
    uint8_t  stock_b9 = 0;          // 0–100 平滑振盪量（唔係 SoC；SoC 見 batterySoc）

    // 7. 時間與氛圍燈
    uint32_t timestamp = 0;         // 車機 Unix 時間戳 ← raw76 timeStamp
    uint8_t hour = 12;
    uint8_t minute = 0;
    uint8_t second = 0;
    bool ambientLightEquipped = false;  // 是否配備原廠氛圍燈（無寫入點 ⇒ 恆 false）
    uint16_t ambientLightColor = 0xFFFF;// 氛圍燈 RGB565（raw76 有欄位，但 ApplyTo 未寫入 ⇒ 恆 0xFFFF）

    // 9. 螢幕亮度（車機同步）
    //     車機螢幕電源／亮度由 raw76 bit64／bit67 直送（寫入點：Raw76Codec::raw76ApplyTo）。
    //     displayOn==0（封包 fresh＋泊車＋冇門開）⇒ HUD 跟住待機；
    //     displayBrightness 0–127 ×2 ⇒ 0–254 映射 CO5300 0x51，下限 HUD_BRIGHT_NIGHT
    //     （行車安全件，唔跟足 0）。
    uint8_t screenBrightness = 128;     // HUD 目前下发畀面板嘅亮度 0–255（開機預設 50%）
    bool displayOn = false;             // raw76 bit64：車機螢幕電源（0 ⇒ OFF 方向）
    uint8_t displayBrightness = 0;      // raw76 bit67：車機亮度 0–127（×2 映射）
    // §93 車機主題／日夜旗（寫入點：Raw76Codec::raw76ApplyTo）
    //   `isDarkMode`（bit66）＝用家揀咗深色主題 ⇒ TaskDisplay 當**夜間亮度模式**：
    //     唔加 `HUD_BRIGHT_DAY_BOOST`、托底用 `HUD_BRIGHT_NIGHT`。
    //     ⚠ 呢條補咗 §91① 嘅洞：夜間行車但**冇開大燈**（路燈夠／忘捱桿）⇒
    //     `lights_lit=false` 會俾佢食早上政策（+56、托底 200）＝用家所報「晚上太亮」。
    //   `isSunUp`（bit65）＝官方名係「日出／日」旗，**語義未經實車證實** ⇒
    //     目前只准落 `[DISP] su=` 做取證，唔准攞去改任何渲染或亮度決策。
    bool isDarkMode = false;
    bool isSunUp = false;

    // §95 哨兵模式狀態（raw76 `sentryModeState` 3u@bit104；寫入點：Raw76Codec::raw76ApplyTo）
    //   已證：0＝關閉／行車中、1＝武裝待命（Armed/Standby）。
    //   ⚠ 2／3／4… 語義**未經實車證實** ⇒ 呢度只准落數據層＋`[RAW76] sentry=` 取證行，
    //     **唔准**直接驅動任何渲染（包括閃動）。用家决定：先收實車 log，分得到
    //     「武裝」同「被觸發／警報」兩格先接渲染閘（見 NaviUI.h 嘅 naviui_sentry_flash）。
    //   枱架要用視覺驗效果：`~SENT`（BLE／USB 注入）直接觸發三次全屏閃動。
    uint8_t sentryModeState = 0;

    // 8. 狀態與錯誤
    bool isLinked = false;          // 發射器連線正常
    uint8_t errorCode = 0;          // 0: 正常, 1: ERR 01, 2: ERR 02 (未校準), 3: ERR 03
    uint32_t lastUpdateMs = 0;
    // 「記錄內容」最後變化嘅 millis()（指紋排除時間戳＋噪声欄位）。
    //   用嚟偵測「封包照送但內容係快照相」＝車機螢幕關／車輛休眠而發射器未斷線嘅代理。
    //   0 = 未收到過任何完整記錄。
    uint32_t dataChangedMs = 0;
    // 即時優先閘門（Live-Edge Gate）：
    //   telemStale：true = 偵測到內容落後本地時間超標，積壓舊幀正在丟棄中。
    //   resyncEpoch：每次「由丟棄回到即時」+1。顯示層看到 epoch 改變就直接
    //   對齊最新值（jump/resync），不可逐格重播已被取代的歷史。
    //   ⚠ raw76 鏈路目前冇寫入點 ⇒ 兩者恆 false／0（渲染端嘅檢查照跑）。
    bool     telemStale  = false;
    uint32_t resyncEpoch = 0;
};

// 無號「現在 − 時間戳」防護。
//   為什麼需要：`lastUpdateMs`／`dataChangedMs` 由**解析端**寫，渲染端亦係先取樣
//   `now_ms` 之後先由佇列攞快照 ⇒ 時間戳可以比 `now` 新。此時 `now - ts` 喺 uint32
//   底下會回捲成 ≈ 49.7 天 ⇒ 「啱啱收到封包」被讀成「12 秒／120 秒完全冇資料」，
//   令 isLinked 以封包節奏翻轉、繞過合併節流並誤報「無連線」。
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
     * 只設定目標 MAC（NVS `wchAddress`），**不進行任何連線動作**。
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
    /**
     * §180：回傳「有冇真起咗掃描窗」。射頻物理上已被人掃緊 ⇒ 企返原樣、**唔食 2 s 節拍戳**、
     * 唔改單例 callback（`NimBLEScan` 係單例：喺人哋窗入面 `start()` 會回 EALREADY＝
     * 冇重新計時長，但舊寫法照樣食咗戳，等於連輸幾輪重連 ⇒ P→D 卡 20 秒嘅其中一條根）。
     */
    bool startNimBleFallbackScan();
    /**
     * §180 射頻擁有權：車況鏈「而家」有冇需要射頻（未連＋本開機收過 raw76＋封包已靜
     * ≥3 s）。唯一消費者係燈帶讓路閘（`LedLink`）＋ `[GEARLAG]` 取證行；
     * 其他模組**唔准**自己砌一套「好似射頻閒置」嘅條件（§25⑦ 分岔缺陷）。
     */
    bool carLinkWantsRadio();
    /** §180 本開機有冇收過至少一格 raw76（燈帶讓路閘嘅枱架逃生口判據）。 */
    bool hasEverLinked();
    /**
     * §151 被動觀察窗（P 檔星系雷達用）：射頻擁有權仍然只有一份——窗用車況鏈**自己嗰份
     * scan callback** 起，所以窗入面每條 result 照樣餵車況鏈匹配／燈帶順風車／診斷。
     * 回 false 嘅情況（全部構造上唔准由 caller 自己判第二套）：config mode 已 deinit 棧／
     * 車況鏈未連線或正在連線（重連引擎要食單例）／射頻物理上已被人掃緊／start 失敗。
     */
    bool requestObservedScanWindow(uint16_t duration_ms);
    /**
     * §173 收返**自己起咗**嗰個觀察窗（用家「P 檔掃描時切 D 有 delay」嘅射頻賬）。
     *   起窗只在 P 檔准（radioTick 條閘），但窗一經起身就會行足 `duration_ms` ⇒
     *   掇咗檔嗰一刻最多仲有 1 s「active scan @ interval160/window80（50% duty）」
     *   喺車況鏈同一份射頻單例上面搶氣口，而檔位本身就係經呢條鏈送落嚟嘅事件欄位
     *   ⇒ 交棒期間延遲嘅正好係要即刻食到嘅嗰啲幀。
     *   只准喺「已連線而且唔喺連線中」收窗：重連引擎自己嗰啲掃描（未連線／連線中）
     *   構造上唔俾呢度閂——同 requestObservedScanWindow 嘅拒絕條件逐位對稱。
     *   回 true ⇒ 本次真係收咗一扇窗（呼叫端只准用作取證，唔准入任何決策）。
     */
    bool releaseObservedScanWindow();
    void connectNimBleTarget(const void* addrPtr);
    void onNimBleDisconnect();

private:
    // --- 注入流狀態機：0xA5 0xA5 0x5A 信封 + 76-byte raw76 幀 ---
    //     信封要有嘅原因：二進位 raw76 幀入面可以有 0x7E／0xA5／0x5A 任何 byte，
    //     冇信封就無法同 '~' 文字命令可靠分流。
    //     '~' 指令由 teslaHandleCommandChar 前置認前綴（只睇指令緩衝閒置，唔睇信封
    //     狀態 ⇒ DEBUG build 幀內容含 0x7E 會俾指令通道食走；出廠版冇指令通道）。
    //     三粒信封 byte 逐粒核對 ⇒ 漏一粒 byte 就丟幀重新對齊，唔會渲染錯位欄位。
    //     相鄰 byte 間隔 >100ms 自動回到 IDLE（時間戳喺信封首 byte 就武裝）。
    //     工具端 `hud_simulator.py` 嘅 `ENVELOPE` 要同步（3 byte）。
    void processStreamByte(uint8_t c);
    void ingestRaw76(const uint8_t* data, size_t len);
    void emitTeslaDiagLine(const char* basis, uint8_t rawGear, uint8_t doors);
    uint8_t  m_streamState = 0;        // 0 IDLE／1 已見 A5／2 已見 A5A5 等 0x5A／3 收幀中
    uint8_t  m_streamBuf[76] = {0};
    size_t   m_streamLen = 0;
    uint32_t m_streamLastByteMs = 0;

    // --- 診斷輔助 ---
    void diagSetState(BleLinkState st, uint8_t fail = BLE_ERR_NONE);
    void diagResetScan();
    void diagAddScan(const char* name, const char* mac, int16_t rssi, bool matched);

    char m_targetMac[24] = TITA_TX_DEFAULT_MAC;
    uint32_t m_lastSuccessPacketMs = 0;
    uint32_t m_lastReconnectAttemptMs = 0;

    // --- BLE 診斷狀態 ---
    BleDiagnostics m_bleDiag = {};
    uint32_t m_bootMs = 0;
    bool     m_forceReconnect = false;   // requestReconnect() 設起
    /**
     * 開機後是否還欠一次「首次連線嘗試」。
     * begin() 設為 true，update() 首次執行時消費（設 false）並立刻嘗試掃描，
     * 免被重連節流閘門擋住。這是「只消費一次」的狀態。
     */
    bool     m_bootConnectPending = false;
};

extern TeslaSerial g_TeslaSerial;

// ------------------------------------------------------------------------------
// 狀態／錯誤碼的顯示字串（全域自由函式）
// ------------------------------------------------------------------------------
// 刻意放在 class 之外：NaviUI.cpp 與 main.cpp 是以「不經物件」的方式呼叫
// （bleStateNamePublic(state)），因為它們只需要把列舉轉成字串，不需要實例。
// 定義在 TeslaSerial.cpp，與內部的 bleStateName()/bleFailName() 共用同一張表。
const char* bleStateNamePublic(uint8_t s);
const char* bleFailNamePublic(uint8_t f);

// ------------------------------------------------------------------------------
// §124 config mode 獨佔閘（無線鏈暫停）
// ------------------------------------------------------------------------------
// 內部 SRAM 養唔起 WiFi＋BLE 兩條無線棧（main.cpp taskReadSerial 上方有實測註解），
// 所以進入 config mode 會 `NimBLEDevice::deinit()` 騰出控制器記憶體。本閘令
// TeslaSerial 嘅 BLE 路徑（排空調試特徵、掃描、連線、重連引擎）全部唔做，
// 只保 USB CDC 注入照用 ⇒ 枱架喺 config mode 都仲可以打幀。
// ⚠ 呼叫順序：`bleDebugInvalidate()` → `teslaSetRadioPaused(true)` → `NimBLEDevice::deinit(true)`
//   →（起 WiFi）。反序就會碰已釋放嘅 NimBLE 物件。
void teslaSetRadioPaused(bool paused);
bool teslaRadioPaused();

// ------------------------------------------------------------------------------
// §178 S1 熄屏射頻退避（語義＋拍板項見 HudFeatures.h 嘅 HUD_SLEEP_BACKOFF 檔頭）
// ------------------------------------------------------------------------------
// 呼叫者＝TaskDisplay（熄屏政策唯一判據 `panel_off_request`），消費者＝taskReadSerial
// 嘅重連引擎 ⇒ 狀態一定要 volatile。
// ⚠ 兩粒宣告**刻意唔閘**（宣告唔使空間）：定義只喺 `#if HUD_SLEEP_BACKOFF` 邊存在，
//   而 gate 0 冇任何呼叫點 ⇒ 符號構造上入唔到映像。反之 TeslaSerial.cpp 入面嘅
//   **呼叫端一律食檔內巨集** `TESLA_SCAN_GAP_MS()`／`TESLA_BACKOFF_RESET()`，唔准
//   直接叫函數——直接叫就會喺 gate 0 留低一份冇人食嘅符號，§176 嗰套 RAM/Flash
//   對帳即刻報銷。
void teslaSetRadioBackoff(bool on);
// 本輪重連起掃嘅最快間隔（ms）：無退避＝2000（原值），退避中＝階梯（上限
// HUD_SLEEP_BACKOFF_MAX_MS）。兩道節流閘共用呢一粒數，唔准各寫一份。
uint32_t teslaScanGapMs();

