// Raw76Codec — V1.70 發射器原生 notify（76-byte raw、608 bit、LSB-first）解碼器
// 權威欄位表：tools/vdf_fields.json（128 欄，出自發射器同系 app 嘅 packer `zka`）。
// bit 對齊錨點：timeStamp 32u@bit32 = Unix 秒。
// 守門：tools/check_raw76_alignment.py 逐欄撞本表 ↔ JSON（名/offset/位寬/符號）。
//
// 分層紀律（紅線：未定案唔准入渲染）：
//   raw76ApplyTo() 只寫「已證定案」欄位入 TeslaCarStatus（＝渲染可食）；
//   其餘欄位只入 Raw76Snapshot ＋ 1 Hz [RAW76] 取證 log，唔准接進渲染。
#pragma once
#include <stdint.h>
#include <stddef.h>

struct TeslaCarStatus;

// 全部 128 欄嘅 raw 抽取快照（未縮放、未仲裁，保原值供取證＋第二程對數）
struct Raw76Snapshot {
    bool valid = false;
    // header/config
    uint8_t  protocolVer = 0, messageType = 0;
    bool     isFastFrame = false, distanceUnits = false;
    bool     drivetrainType = false, tpmsTypeAuto = false, rightHandDrive = false;
    uint8_t  mapRegion = 0, exteriorColor = 0;
    uint32_t timeStamp = 0;
    // 車機螢幕（呢條流先有嘅欄位）
    bool     displayOn = false, isSunUp = false, isDarkMode = false;
    uint8_t  displayBrightness = 0;      // /127
    uint16_t ambientLightColor = 0;      // RGB565
    // 行駛
    uint8_t  gear = 0;                   // 1P/2R/3N/4D；0 INVALID/7 SNA
    uint8_t  pedalMap = 0;               // 0 CHILL/1 SPORT/2 PERF/3 未定義
    bool     hornSwitchPressed = false;
    uint16_t uiSpeed = 0;                // 9-bit；511 = SNA
    uint16_t vehicleHeading = 0;         // 9u@114：羅盤方位角 0~359°（0=正北，90=正東）
    uint8_t  sentryModeState = 0;        // 3u@104：哨兵模式（0=關閉／行車中、1=武裝待命；2+ 未證）
    int16_t  steeringAngle01 = 0;        // u14 raw−8192 ⇒ 0.1°/tic，直行=0（官方 offset −819.2）
    bool     driverBrakeApply = false;
    uint8_t  brakePark = 0;
    uint8_t  accelPedalPos = 0;      // 油門踏板位置 0-255 raw（刻度未定案 ⇒ snapshot only）
    bool     vehicleHoldTelltaleOn = false;
    bool     vdcTelltaleOn = false, tcTelltaleOn = false;
    // 燈光／轉向／盲區
    uint8_t  indicatorLeft = 0, indicatorRight = 0;     // 0/1/2＝熄/暗/亮階段
    uint8_t  hazardLightRequest = 0;                    // 0 NONE/1 BUTTON/…原因碼
    uint8_t  blindSpotRearLeft = 0, blindSpotRearRight = 0; // 0無/1 L1/2 L2/3 SNA
    uint8_t  brakeLightStatus = 0;      // 2u@bit188：煞車燈狀態（含 Regen 減速亮燈）
    uint8_t  lightingState = 0, lightSwitch = 0;        // lightSwitch 0 AUTO/1 ON/2 PARKING/3 OFF/4 SNA
    uint8_t  highBeamRequest = 0, highBeamStatus = 0;
    bool     autoHighBeamEnabled = false;
    bool     frontFogStatus = false, courtesyLightRequest = false;
    // AP
    uint8_t  autopilotState = 0;         // 3/4/5 = ACTIVE_*
    uint8_t  autopilotHandsOnState = 0;
    uint8_t  fusedSpeedLimit = 0;
    bool     accState = false, autoparkReady = false;
    // AEB／車道偏離預警直通（raw76 forwardCollisionWarning
    //   2u@bit224／laneDepartureWarning 3u@bit226，見 k_vdf 表）。
    uint8_t  forwardCollisionWarning = 0, laneDepartureWarning = 0;
    // 交通燈控制（Traffic Control，bit 240-250）
    //   tcControlLightState (3u@bit240)：0=無號誌, 1=紅燈, 2=綠燈
    //   tcControlDistance (8u@bit243)：距離停止線公尺數，254/255=SNA
    uint8_t  tcControlLightState = 0;
    uint8_t  tcControlDistance = 255;
    // 車身
    uint8_t  doorBits = 0;               // bits0-5 = FL FR RL RR Frunk Trunk
    uint8_t  seatbeltBits = 0;           // bits0-4
    // 能量（刻度部分未定案 ⇒ snapshot only）
    uint16_t battVoltageRaw = 0;         // /100 V
    int16_t  smoothBattCurrentRaw = 0;   // /10 A，有號
    uint16_t uiRangeRaw = 0;             // 英里 raw（km＝round(raw×1.609344)）；0/1023=SNA
    uint8_t  uSOE = 0;                   // 7-bit %（SoC 唯一權威格）
    uint8_t  chargeStatus = 0;           // 官方 0..5（3=CHARGING）
    uint16_t chargeHoursRemaining = 0;   // 實際單位＝**分鐘**（VDF 欄名係歷史誤名）
    bool     isHeatingBattery = false;
    // TPMS mux（每幀一輪）
    uint8_t  tpmsLocation = 0, tpmsPressureRaw = 0;     // ×0.025 bar；≥200 视为无效 ⇒ 沿用上一值
    // 方向盤控制鍵原值（§124；3u/2u 位見 Raw76Codec.cpp X-macro）。
    //   ⚠ 碼值語義未實車證實（1＝按？2＝滾左？）⇒ 只准取證＋當「非零＝有動作」用。
    uint8_t  swcLeftButton = 0, swcLeftScroll = 0;
    uint8_t  swcRightButton = 0, swcRightScroll = 0;
    bool     tpmsSoftWarning = false, tpmsHardWarning = false; // bit↔級別次序未定案 ⇒ 只 log
    uint16_t brakeTemp = 0;
    uint8_t  tempIdx = 0; uint16_t temperatureRaw = 0;
    int8_t   accelLongitudinal = 0, accelLateral = 0;
    uint16_t frontPowerRaw = 0, rearPowerRaw = 0;      // 有來源未校準刻度 ⇒ 唔入渲染
    uint16_t frontTorqueRaw = 0, rearTorqueRaw = 0;
    uint8_t  frontStatorTempRaw = 0, rearStatorTempRaw = 0;
    uint32_t kwhChargeTotal = 0, kwhDischargeTotal = 0, odometer = 0;
};

// len!=76 ⇒ false。抽取全部欄位入 snap（唔改狀態模型）。
bool raw76Extract(const uint8_t* frame, size_t len, Raw76Snapshot& snap);

// 只把「已證定案」欄位套入狀態模型；未定案欄位一律唔准經本函式流入渲染。
void raw76ApplyTo(TeslaCarStatus& car, const Raw76Snapshot& snap);

// 時區偏移（分鐘）：raw76 只有 Unix 秒，無偏移欄位 ⇒ 默認 UTC+8（480）。
// 只影響 car.hour/minute/second；唔影響任何物理量。
void raw76SetTzOffsetMinutes(int16_t m);
