// Raw76Codec.cpp — VDF 128 欄表 ↔ 76-byte raw notify 解碼
// 表由 tools/vdf_fields.json 注入（順序、bit offset、位寬、符號逐欄一致）；
// 守門閘：tools/check_raw76_alignment.py（C 表 ↔ JSON，唔啱即紅）。
#include "Raw76Codec.h"
#include "TeslaSerial.h"

// ===== VDF 欄位表（128 欄；順序即 JSON 順序，bit＝由 0 起累加，LSB-first）=====
// ★ 盲點破解（2026-10-10 實車 Log 分析）：
//   sentryModeState (3u@104): 0=關閉/行車中、1=哨兵武裝待命 (Armed/Standby)
//   simpleLockStatus (2u@107): 1=駐車上鎖 (Parked & Locked)、2=行車自動落鎖 (Drive Locked)
//   vehicleHeading (9u@114): 羅盤方位角，單位度 (°)，值域 0~359（0=正北；§117⑦ 實車
//     取證係**逆時針**：90=正西 ⇒ 渲染層角度取負做水平鏡像）
#define RAW76_FIELDS(X) \
X(protocolVer, 0, 3, false) \
X(messageType, 3, 2, false) \
X(isFastFrame, 5, 1, false) \
X(_reserved0, 6, 2, false) \
X(reservedUINT8, 8, 8, false) \
X(mapRegion, 16, 4, false) \
X(distanceUnits, 20, 1, false) \
X(drivetrainType, 21, 1, false) \
X(tpmsTypeAuto, 22, 1, false) \
X(rightHandDrive, 23, 1, false) \
X(exteriorColor, 24, 3, false) \
X(_reserved1, 27, 5, false) \
X(timeStamp, 32, 32, false) \
X(displayOn, 64, 1, false) \
X(isSunUp, 65, 1, false) \
X(isDarkMode, 66, 1, false) \
X(displayBrightness, 67, 7, false) \
X(activeTouchPoints, 74, 3, false) \
X(ambientLightEquipped, 77, 1, false) \
X(_reserved2, 78, 2, false) \
X(ambientLightColor, 80, 16, false) \
X(gear, 96, 3, false) \
X(pedalMap, 99, 2, false) \
X(trackModeState, 101, 2, false) \
X(hornSwitchPressed, 103, 1, false) \
X(sentryModeState, 104, 3, false) \
X(simpleLockStatus, 107, 2, false) \
X(locatedAtHome, 109, 1, false) \
X(locatedAtWork, 110, 1, false) \
X(locatedAtFavorite, 111, 1, false) \
X(hvacReqKeepClimateOn, 112, 2, false) \
X(vehicleHeading, 114, 9, false) \
X(_reserved3, 123, 5, false) \
X(uiSpeed, 128, 9, false) \
X(steeringAngle, 137, 14, false) \
X(accelPedalPos, 151, 8, false) \
X(driverBrakeApply, 159, 1, false) \
X(brakePark, 160, 3, false) \
X(vehicleHoldTelltaleOn, 163, 1, false) \
X(tpmsTellTale, 164, 2, false) \
X(tractionControlMode, 166, 3, false) \
X(vdcTelltaleFlash, 169, 1, false) \
X(vdcTelltaleOn, 170, 1, false) \
X(tcTelltaleFlash, 171, 1, false) \
X(tcTelltaleOn, 172, 1, false) \
X(telltaleLimRegen, 173, 1, false) \
X(_reserved4, 174, 2, false) \
X(indicatorLeft, 176, 2, false) \
X(indicatorRight, 178, 2, false) \
X(hazardLightRequest, 180, 4, false) \
X(blindSpotRearLeft, 184, 2, false) \
X(blindSpotRearRight, 186, 2, false) \
X(brakeLightStatus, 188, 2, false) \
X(_reserved5, 190, 2, false) \
X(lightingState, 192, 4, false) \
X(lightSwitch, 196, 3, false) \
X(highBeamRequest, 199, 2, false) \
X(autoHighBeamEnabled, 201, 1, false) \
X(highBeamStatus, 202, 2, false) \
X(frontFogStatus, 204, 1, false) \
X(rearFogStatus, 205, 2, false) \
X(courtesyLightRequest, 207, 1, false) \
X(autopilotState, 208, 4, false) \
X(autopilotHandsOnState, 212, 4, false) \
X(fusedSpeedLimit, 216, 5, false) \
X(accState, 221, 1, false) \
X(autoparkReady, 222, 1, false) \
X(_reserved6, 223, 1, false) \
X(forwardCollisionWarning, 224, 2, false) \
X(laneDepartureWarning, 226, 3, false) \
X(sideCollisionAvoid, 229, 2, false) \
X(sideCollisionInhibit, 231, 1, false) \
X(sideCollisionWarning, 232, 2, false) \
X(_reserved7, 234, 6, false) \
X(tcControlLightState, 240, 3, false) \
X(tcControlDistance, 243, 8, false) \
X(_reserved8, 251, 5, false) \
X(doorStatusFL, 256, 1, false) \
X(doorStatusFR, 257, 1, false) \
X(doorStatusRL, 258, 1, false) \
X(doorStatusRR, 259, 1, false) \
X(doorStatusFrunk, 260, 1, false) \
X(doorStatusTrunk, 261, 1, false) \
X(_reserved9, 262, 2, false) \
X(driverUnbuckled, 264, 1, false) \
X(passengerUnbuckled, 265, 1, false) \
X(rearLeftUnbuckled, 266, 1, false) \
X(rearCenterUnbuckled, 267, 1, false) \
X(rearRightUnbuckled, 268, 1, false) \
X(_reserved10, 269, 3, false) \
X(swcLeftButton, 272, 3, false) \
X(swcleftScroll, 275, 2, false) \
X(_reserved11, 277, 3, false) \
X(swcRightButton, 280, 3, false) \
X(swcRightScroll, 283, 2, false) \
X(_reserved12, 285, 3, false) \
X(battVoltage, 288, 16, false) \
X(smoothBattCurrent, 304, 16, true) \
X(uiRange, 320, 10, false) \
X(uSOE, 330, 7, false) \
X(speedTestResult, 337, 10, false) \
X(_reserved13, 347, 5, false) \
X(isHeatingBattery, 352, 1, false) \
X(_reserved14, 353, 1, false) \
X(chargeStatus, 354, 3, false) \
X(chargeHoursRemaining, 357, 12, false) \
X(_reserved15, 369, 15, false) \
X(TPMSLocation, 384, 2, false) \
X(tpmsPressure, 386, 8, false) \
X(tpmsSoftWarning, 394, 1, false) \
X(tpmsHardWarning, 395, 1, false) \
X(_reserved16, 396, 4, false) \
X(brakeTemp, 400, 10, false) \
X(_reserved17, 410, 6, false) \
X(tempIdx, 416, 3, false) \
X(temperature, 419, 11, false) \
X(_reserved18, 430, 2, false) \
X(accelLongitudinal, 432, 8, true) \
X(accelLateral, 440, 8, true) \
X(frontPower, 448, 11, false) \
X(frontTorque, 459, 13, false) \
X(frontStatorTemp, 472, 8, false) \
X(rearPower, 480, 11, false) \
X(rearTorque, 491, 13, false) \
X(rearStatorTemp, 504, 8, false) \
X(kwhChargeTotal, 512, 32, false) \
X(kwhDischargeTotal, 544, 32, false) \
X(odometer, 576, 32, false)

struct VdfField { const char* name; uint16_t bit; uint8_t width; bool sign; };
#define GEN_ENUM(nm, b, w, s) F_##nm,
enum Raw76FieldIdx { RAW76_FIELDS(GEN_ENUM) F_COUNT };
#define GEN_ROW(nm, b, w, s) { #nm, b, w, s },
static constexpr VdfField k_vdf[F_COUNT] = { RAW76_FIELDS(GEN_ROW) };

// 編譯期欄數鎖：表縮水（JSON 加欄未同步）即時建唔起
static_assert(F_COUNT == 128, "Raw76Codec field table must match tools/vdf_fields.json (128)");
static_assert(k_vdf[F_timeStamp].bit == 32 && k_vdf[F_timeStamp].width == 32,
              "bit alignment anchor: timeStamp 32u@bit32 (Unix seconds)");

static inline uint32_t vdfGet(const uint8_t* f, Raw76FieldIdx i) {
    const VdfField& d = k_vdf[i];
    uint32_t v = 0;
    for (uint8_t k = 0; k < d.width; k++) {
        uint32_t b = uint32_t(d.bit) + k;
        v |= (uint32_t((f[b >> 3] >> (b & 7)) & 1u)) << k;
    }
    return v;
}

static inline int32_t vdfGetS(const uint8_t* f, Raw76FieldIdx i) {
    const VdfField& d = k_vdf[i];
    uint32_t v = vdfGet(f, i);
    if (d.width > 0 && d.width < 32 && ((v >> (d.width - 1)) & 1u)) {
        v -= (1u << d.width);
    }
    return int32_t(v);
}

bool raw76Extract(const uint8_t* frame, size_t len, Raw76Snapshot& snap) {
    if (!frame || len != 76) return false;
    snap = Raw76Snapshot{};
    snap.protocolVer       = uint8_t(vdfGet(frame, F_protocolVer));
    snap.messageType       = uint8_t(vdfGet(frame, F_messageType));
    snap.isFastFrame       = vdfGet(frame, F_isFastFrame) != 0;
    snap.mapRegion         = uint8_t(vdfGet(frame, F_mapRegion));
    snap.distanceUnits     = vdfGet(frame, F_distanceUnits) != 0;
    snap.drivetrainType    = vdfGet(frame, F_drivetrainType) != 0;
    snap.tpmsTypeAuto      = vdfGet(frame, F_tpmsTypeAuto) != 0;
    snap.rightHandDrive    = vdfGet(frame, F_rightHandDrive) != 0;
    snap.exteriorColor     = uint8_t(vdfGet(frame, F_exteriorColor));
    snap.timeStamp         = vdfGet(frame, F_timeStamp);
    snap.displayOn         = vdfGet(frame, F_displayOn) != 0;
    snap.isSunUp           = vdfGet(frame, F_isSunUp) != 0;
    snap.isDarkMode        = vdfGet(frame, F_isDarkMode) != 0;
    snap.displayBrightness = uint8_t(vdfGet(frame, F_displayBrightness));
    snap.ambientLightColor = uint16_t(vdfGet(frame, F_ambientLightColor));
    snap.gear              = uint8_t(vdfGet(frame, F_gear));
    snap.pedalMap          = uint8_t(vdfGet(frame, F_pedalMap));
    snap.hornSwitchPressed = vdfGet(frame, F_hornSwitchPressed) != 0;
    snap.uiSpeed           = uint16_t(vdfGet(frame, F_uiSpeed));
    // ★ 羅盤方位：vehicleHeading 9u@114，0~359°（0=正北；§117⑦ 實車證逆時針，90=正西）。
    snap.vehicleHeading    = uint16_t(vdfGet(frame, F_vehicleHeading));
    // §95 哨兵狀態：3u@104（0=關閉／行車中、1=武裝待命；2+ 語義未證 ⇒ 只准入取證行）。
    snap.sentryModeState   = uint8_t(vdfGet(frame, F_sentryModeState));
    // ★ 舵角：官方 SteeringAngle129 係 14-bit **無號**、factor 0.1、**offset −819.2**
    //   ⇒ raw 8192 = 0°，讀法為無號值減 8192 偏移（0.1°/tic，直行=0）。
    snap.steeringAngle01   = int16_t(vdfGet(frame, F_steeringAngle) - 8192u);
    snap.driverBrakeApply  = vdfGet(frame, F_driverBrakeApply) != 0;
    snap.brakePark         = uint8_t(vdfGet(frame, F_brakePark));
    snap.accelPedalPos     = uint8_t(vdfGet(frame, F_accelPedalPos));
    snap.vehicleHoldTelltaleOn = vdfGet(frame, F_vehicleHoldTelltaleOn) != 0;
    snap.vdcTelltaleOn     = vdfGet(frame, F_vdcTelltaleOn) != 0;
    snap.tcTelltaleOn      = vdfGet(frame, F_tcTelltaleOn) != 0;
    snap.indicatorLeft     = uint8_t(vdfGet(frame, F_indicatorLeft));
    snap.indicatorRight    = uint8_t(vdfGet(frame, F_indicatorRight));
    snap.hazardLightRequest= uint8_t(vdfGet(frame, F_hazardLightRequest));
    snap.blindSpotRearLeft = uint8_t(vdfGet(frame, F_blindSpotRearLeft));
    snap.blindSpotRearRight= uint8_t(vdfGet(frame, F_blindSpotRearRight));
    snap.brakeLightStatus  = uint8_t(vdfGet(frame, F_brakeLightStatus));
    snap.lightingState     = uint8_t(vdfGet(frame, F_lightingState));
    snap.lightSwitch       = uint8_t(vdfGet(frame, F_lightSwitch));
    snap.highBeamRequest   = uint8_t(vdfGet(frame, F_highBeamRequest));
    snap.autoHighBeamEnabled = vdfGet(frame, F_autoHighBeamEnabled) != 0;
    snap.highBeamStatus    = uint8_t(vdfGet(frame, F_highBeamStatus));
    snap.frontFogStatus    = vdfGet(frame, F_frontFogStatus) != 0;
    snap.courtesyLightRequest = vdfGet(frame, F_courtesyLightRequest) != 0;
    snap.autopilotState    = uint8_t(vdfGet(frame, F_autopilotState));
    snap.autopilotHandsOnState = uint8_t(vdfGet(frame, F_autopilotHandsOnState));
    snap.fusedSpeedLimit   = uint8_t(vdfGet(frame, F_fusedSpeedLimit));
    snap.accState          = vdfGet(frame, F_accState) != 0;
    snap.autoparkReady     = vdfGet(frame, F_autoparkReady) != 0;
    // AEB／LDW 預警直通（表內 2u@224／3u@226）
    snap.forwardCollisionWarning = uint8_t(vdfGet(frame, F_forwardCollisionWarning));
    snap.laneDepartureWarning    = uint8_t(vdfGet(frame, F_laneDepartureWarning));
    // 交通燈控制（Traffic Control，bit 240-250）
    snap.tcControlLightState = uint8_t(vdfGet(frame, F_tcControlLightState));
    snap.tcControlDistance   = uint8_t(vdfGet(frame, F_tcControlDistance));
    snap.doorBits          = uint8_t(vdfGet(frame, F_doorStatusFL))
                           | (uint8_t(vdfGet(frame, F_doorStatusFR)) << 1)
                           | (uint8_t(vdfGet(frame, F_doorStatusRL)) << 2)
                           | (uint8_t(vdfGet(frame, F_doorStatusRR)) << 3)
                           | (uint8_t(vdfGet(frame, F_doorStatusFrunk)) << 4)
                           | (uint8_t(vdfGet(frame, F_doorStatusTrunk)) << 5);
    snap.seatbeltBits      = uint8_t(vdfGet(frame, F_driverUnbuckled))
                           | (uint8_t(vdfGet(frame, F_passengerUnbuckled)) << 1)
                           | (uint8_t(vdfGet(frame, F_rearLeftUnbuckled)) << 2)
                           | (uint8_t(vdfGet(frame, F_rearCenterUnbuckled)) << 3)
                           | (uint8_t(vdfGet(frame, F_rearRightUnbuckled)) << 4);
    snap.battVoltageRaw    = uint16_t(vdfGet(frame, F_battVoltage));
    snap.smoothBattCurrentRaw = int16_t(vdfGetS(frame, F_smoothBattCurrent));
    snap.uiRangeRaw        = uint16_t(vdfGet(frame, F_uiRange));
    snap.uSOE              = uint8_t(vdfGet(frame, F_uSOE));
    snap.isHeatingBattery  = vdfGet(frame, F_isHeatingBattery) != 0;
    snap.chargeStatus      = uint8_t(vdfGet(frame, F_chargeStatus));
    snap.chargeHoursRemaining = uint16_t(vdfGet(frame, F_chargeHoursRemaining));
    snap.tpmsLocation      = uint8_t(vdfGet(frame, F_TPMSLocation));
    // §124 方向盤控制鍵原值（swcLeftButton 3u@272／swcleftScroll 2u@275／
    //   swcRightButton 3u@280／swcRightScroll 283）：位已喺 X-macro 表解到，
    //   呢度只係首次攞入 snapshot ⇒ 供 [RAW76] 取證＋config 觸發偵測食。
    snap.swcLeftButton     = uint8_t(vdfGet(frame, F_swcLeftButton));
    snap.swcLeftScroll     = uint8_t(vdfGet(frame, F_swcleftScroll));
    snap.swcRightButton    = uint8_t(vdfGet(frame, F_swcRightButton));
    snap.swcRightScroll    = uint8_t(vdfGet(frame, F_swcRightScroll));
    snap.tpmsPressureRaw   = uint8_t(vdfGet(frame, F_tpmsPressure));
    snap.tpmsSoftWarning   = vdfGet(frame, F_tpmsSoftWarning) != 0;
    snap.tpmsHardWarning   = vdfGet(frame, F_tpmsHardWarning) != 0;
    snap.brakeTemp         = uint16_t(vdfGet(frame, F_brakeTemp));
    snap.tempIdx           = uint8_t(vdfGet(frame, F_tempIdx));
    snap.temperatureRaw    = uint16_t(vdfGet(frame, F_temperature));
    snap.accelLongitudinal = int8_t(vdfGetS(frame, F_accelLongitudinal));
    snap.accelLateral      = int8_t(vdfGetS(frame, F_accelLateral));
    // ★ 盲點破解（2026-10-10）：accelLongitudinal/accelLateral 可直接用來繪製 G-Force 動態球標。
    //   縱向在加速/動能回收時約在 +25 ~ -19 之間跳動；橫向過彎時約在 ±17 之間跳動。
    //   可除以常數 30 來模擬 0.X G（例如 +25/30 ≈ +0.83G 加速）。
    snap.frontPowerRaw     = uint16_t(vdfGet(frame, F_frontPower));
    snap.frontTorqueRaw    = uint16_t(vdfGet(frame, F_frontTorque));
    snap.frontStatorTempRaw= uint8_t(vdfGet(frame, F_frontStatorTemp));
    snap.rearPowerRaw      = uint16_t(vdfGet(frame, F_rearPower));
    snap.rearTorqueRaw     = uint16_t(vdfGet(frame, F_rearTorque));
    snap.rearStatorTempRaw = uint8_t(vdfGet(frame, F_rearStatorTemp));
    snap.kwhChargeTotal    = vdfGet(frame, F_kwhChargeTotal);
    snap.kwhDischargeTotal = vdfGet(frame, F_kwhDischargeTotal);
    // ★ 盲點破解（2026-10-10 實車驗證）：kwhChargeTotal/kWhDischargeTotal 單位係 Wh（瓦時），
    //   轉 kWh 需 raw / 1000。慢充 9 秒內 raw 增加 24 ⇒ 換算功率約 9.3kW 完美吻合。
    //   靜止待機時 frontPower/rearPower raw 值精準停在 1024 ⇒ kW = raw - 1024。
    //   frontTorque/rearTorque 靜止 raw = 4096 ⇒ Nm = raw - 4096。
    //   brakeTemp 靜止 raw = 70 ⇒ °C = raw - 40（30°C 符合常溫）。
    snap.odometer          = vdfGet(frame, F_odometer);
    snap.valid = true;
    return true;
}

// 時區：raw76 只有 Unix 秒，無偏移欄位 ⇒ 默認 UTC+8（車喺廣東）。
// 只影響 car.hour/minute/second（夜間政策輸入），唔影響任何物理量。
static int16_t s_tz_offset_minutes = 480;
void raw76SetTzOffsetMinutes(int16_t m) { s_tz_offset_minutes = m; }

// §111① 充電功率差分狀態：raw76 冇純量充電功率欄位 ⇒ 用累計充電計
//   `kwhChargeTotal`（單位 Wh，2026-10-10 實車已證：慢充 9 s raw +24 ⇒ 9.6 kW
//   ≈ 實測 9.3）做滾動窗口差分。錨點每 ≥8 s 滾一次，EMA 半衰抑抖。
static bool     s_chg_pw_have = false;
static uint32_t s_chg_pw_anchor_ms = 0;
static uint32_t s_chg_pw_anchor_wh = 0;

void raw76ApplyTo(TeslaCarStatus& car, const Raw76Snapshot& s) {
    if (!s.valid) return;

    // —— 時間戳（timeStamp 32u@bit32 = Unix 秒）——
    if (s.timeStamp != 0) {
        car.timestamp = s.timeStamp;
        uint32_t local = s.timeStamp + uint32_t(s_tz_offset_minutes) * 60u;
        uint32_t days = local / 86400u; (void)days;
        uint32_t secOfDay = local % 86400u;
        car.hour   = uint8_t(secOfDay / 3600u);
        car.minute = uint8_t((secOfDay % 3600u) / 60u);
        car.second = uint8_t(secOfDay % 60u);
    }

    // —— 車速：官方 9-bit，域 [0|510]，511=SNA ⇒ 無資料唔清欄。
    //    distanceUnits 置位 ⇒ raw 係**英里**，數據模型統一存 km/h
    //    （round(1.609344×raw)，同續航同一條換算式）；
    //    unitIsMph 保留原始旗標俾渲染層選擇顯示單位。——
    if (s.uiSpeed <= 510) {
        car.speed = s.distanceUnits
            ? int((uint32_t(s.uiSpeed) * 1609344u + 500000u) / 1000000u)
            : int(s.uiSpeed);
        car.speedRaw = s.uiSpeed;
    }
    // 單位旗：同 TS$ 鏈路同一 polarity 假設（置位⇒MPH；小程序 formatData 與原廠
    // 字串選擇兩份獨立實證咁睇）。⚠ 官方 DBC `DI_uiSpeedUnits` 1=KPH 衝突②仍未
    // 收口 ⇒ 最終要靠實車切 mph 再擷取一次先可定案（docs/DRIVE2_PROTOCOL.md）。
    car.unitIsMph = s.distanceUnits;

    // —— 羅盤方位：vehicleHeading 9u@114，0~359°（0=正北，90=正東）。——
    car.vehicleHeading = s.vehicleHeading;

    // —— HOLD：官方 `DI_vehicleHoldTelltaleOn` ＋ 物理仲裁（有車速即唔可能 HOLD）。——
    car.isHold = s.vehicleHoldTelltaleOn;
    if (car.speed > 0) car.isHold = false;

    // —— 檔位：1P/2R/3N/4D；0=INVALID、5/6 未定義、7=SNA ⇒ 無有效檔位（落 P 介面）。
    //    檔位純食 b12 欄位 ⇒ 唔做 isHold 覆寫（§173 之前 HOLD 另有大字顯示分支，而家
    //    成條顯示已退場，見 NaviUI.cpp；isHold 只留數據模型＋[UI]/[RAW76] 取證欄）。
    //    物理仲裁：行車中結構上唔可能食到 P ⇒ 車速 >0 時 P 修正為 D。——
    char g = 'P';
    switch (s.gear) {
        case 1: g = 'P'; break;
        case 2: g = 'R'; break;
        case 3: g = 'N'; break;
        case 4: g = 'D'; break;
        default: g = 'P'; break;
    }
    if (g == 'P' && car.speed > 0) g = 'D';
    car.gear = g;

    // —— SoC：uSOE 7-bit 係唯一權威格（唔准由 range 反推）——
    if (s.uSOE >= 1 && s.uSOE <= 100) car.batterySoc = int(s.uSOE);
    // —— 續航：uiRange raw 係英里，無條件 round(1.609344×raw) 轉公里；
    //    0/1023(SNA) ⇒ 當無資料唔清欄。——
    if (s.uiRangeRaw > 0 && s.uiRangeRaw != 1023u) {
        car.remainRangeKm = int((uint32_t(s.uiRangeRaw) * 1609344u + 500000u) / 1000000u);
    }

    // —— 轉向：indicator raw 2-bit，`2 == p` 先當燈亮（1 係暗階段）。
    //    raw 嘅 1↔2 交替就係硬件閃爍嘅明/滅兩階段 ⇒ 只有 ==2 入 isTurn*，
    //    渲染層即刻同車身原廠方向燈物理同步，唔准再加軟體假時鐘。
    //    turnLevel* 照舊俾 raw 原值（0/1/2）俾「打燈中」判據（BSM 連動）。——
    car.turnLevelLeft  = s.indicatorLeft;
    car.turnLevelRight = s.indicatorRight;
    const bool turnLitPhaseL = (s.indicatorLeft  == 2);
    const bool turnLitPhaseR = (s.indicatorRight == 2);

    // —— hazard：raw76 正牌 4-bit 原因碼（0 NONE／1 BUTTON／2 LOCK／3 UNLOCK／
    //    4 MISLOCK／5 CRASH／6 CAR_ALARM／7 DAS／8 UDS）。D>0 雙閃 ⇒
    //    左右同時跟「任一側亮階段」閃（x=99）， Hardware 兩側同相位。——
    car.hazardRequestCode = s.hazardLightRequest;
    car.isHazardActive = (s.hazardLightRequest >= 1 && s.hazardLightRequest <= 8);
    if (car.isHazardActive) {
        car.isTurnLeft  = (turnLitPhaseL || turnLitPhaseR);
        car.isTurnRight = car.isTurnLeft;
    } else {
        car.isTurnLeft  = turnLitPhaseL;
        car.isTurnRight = turnLitPhaseR;
    }

    // —— 盲區：官方 2-bit 四級（0 無／1 LEVEL_1／2 LEVEL_2／3 SNA）；
    //    raw76 係呢個訊號嘅完整載體。——
    car.blindSpotLeft  = (s.blindSpotRearLeft  == 1 || s.blindSpotRearLeft  == 2);
    car.blindSpotRight = (s.blindSpotRearRight == 1 || s.blindSpotRearRight == 2);
    // raw 0-3 級別原值直通（0 無／1 L1／2 L2／3 SNA）；
    // 渲染層未定案前只作取證參考，唔改上面已定案嘅 bool 口徑。
    car.blindSpotLevelLeft  = s.blindSpotRearLeft;
    car.blindSpotLevelRight = s.blindSpotRearRight;

    // —— 車門：bits0-5 序 FL/FR/RL/RR/Frunk/Trunk（對應 VDF bit 256-261）——
    car.doorDriverOpen   = (s.doorBits & 0x01) != 0;
    car.doorPassOpen     = (s.doorBits & 0x02) != 0;
    car.doorRearLeftOpen = (s.doorBits & 0x04) != 0;
    car.doorRearRightOpen= (s.doorBits & 0x08) != 0;
    car.frunkOpen        = (s.doorBits & 0x10) != 0;
    car.trunkOpen        = (s.doorBits & 0x20) != 0;

    // —— 舵角：官方 14-bit (0.1, −819.2)；0.1° 原值留 snapshot，渲染消費者現行口徑
    //    係 1°/tic（C2 刻度未收口）⇒ 呢度只換算落返同一欄，唔另開渲染路徑。——
    car.steeringAngle = (s.steeringAngle01 >= 0)
        ? int16_t((s.steeringAngle01 + 5) / 10)
        : int16_t(-((-s.steeringAngle01 + 5) / 10));

    // —— §124 方向盤控制鍵原值直通（碼值語義未實車定案 ⇒ 只俾取證行＋config 觸發
    //    偵測食；偵測側用「非零＝有動作」＋可配置碼，唔准渲染層其他地方食）。——
    car.swcLeftButton  = s.swcLeftButton;
    car.swcLeftScroll  = s.swcLeftScroll;
    car.swcRightButton = s.swcRightButton;
    car.swcRightScroll = s.swcRightScroll;

    // —— 駕駛模式：`UI_pedalMap` 值比較 0 CHILL/1 SPORT/2 PERFORMANCE（3 clamp CHILL）——
    car.driveMode = (s.pedalMap <= 2) ? s.pedalMap : 0;

    // —— AP：`DAS_autopilotState` {3,4,5}＝ACTIVE_* ⇒ 已 engage；
    //    hands-on 警示集 = {3,4,5}（REQD_VISUAL／CHIME_1／CHIME_2）；
    //    2（REQD_NOT_DETECTED）喺官方係早期提示階段，唔當佢係警示。——
    car.apStateCode = s.autopilotState;
    car.apEngaged   = (s.autopilotState >= 3 && s.autopilotState <= 5);
    car.apAttention = (s.autopilotHandsOnState >= 3 && s.autopilotHandsOnState <= 5);
    car.apDisplayGate = car.apEngaged || car.apAttention;
    // autopilotState==2 ⇒ ACC 巡航（灰方向盤），>=3 ⇒ AP 自動輔助（藍/彩虹）
    // ——apSteeringState 0/1/2 俾渲染層分級圖標（NaviUI AP 環）。
    car.apSteeringState = (car.apEngaged ? 2 : (s.autopilotState == 2 ? 1 : 0));
    car.apHandsOnAlert  = car.apAttention;
    // hands-on 原值直通（渲染分級：3/4=扶手請求⇒藍閃、5=CHIME_2 最終警告⇒琥珀閃）。
    car.apHandsOnCode   = s.autopilotHandsOnState;
    // 官方 `DAS_autopilotState` 嘅 8=ABORTING／9=ABORTED／14=FAULT（DBC 原值）
    //   一路留喺 car.apStateCode，退出提醒由 apStateCode==8 或 apHandsOnCode>=5 驅動。
    // 用正牌 hands-on {3,4,5} 驅動原廠 k8–k12「APPLY STEERING／PAY ATTENTION」
    // 橫幅（請輕轉方向盤警示）。
    car.apMainState = car.apAttention ? 3 : 0;

    // —— 煞車：bit159 腳煞 ＋ bit160 3u 手煞（==1 著）。
    //    ★ 盲點破解（2026-10-10）：driverBrakeApply 僅在「實體踩下腳煞車」時為 1；
    //    brakeLightStatus 係車身煞車燈，即使實體踏板未踩，只要動能回收 (Regen) 的
    //    減速 G 值達到亮燈標準，brakeLightStatus 即會變為 1。UI 應綁定 brakeLightStatus
    //    來渲染車模煞車燈（唔係 driverBrakeApply）。
    //    Auto-HOLD 另食 vehicleHoldTelltaleOn（見上方 isHold；§173 起介面已冇 HOLD 字，
    //    呢條欄位只作數據／取證）。——
    car.driverBrake = s.driverBrakeApply;
    car.brakePark   = (s.brakePark == 1);
    car.brakeLightOn = (s.brakeLightStatus != 0);
    // 油門踏板 raw 直通（0-255，物理刻度未定案 ⇒ 渲染只作調試參考）。
    car.accelPedalRaw = s.accelPedalPos;
    // §149：真·加速度總線欄位接進渲染層（用家直令，破「刻度未定案唔准入渲染」舊紅線）。
    car.accelLongitudinal = s.accelLongitudinal;
    car.accelLateral = s.accelLateral;
    car.fcwWarning = s.forwardCollisionWarning;   // AEB 預警直通
    car.laneDepWarning = s.laneDepartureWarning;

    // —— 充電：官方 `BMS_uiChargeStatus` 0..5；>=2 已算充電中；
    //    充滿 = 充電中 且 SOC>=100；剩餘時間單位係**分鐘**（VDF 欄名
    //    chargeHoursRemaining 係歷史誤名，勿望文生義）。
    //    ★ 盲點（2026-10-10）：當電池電量 (uSOE) 極高（如 >90%）進入涓流/平衡狀態時，
    //    chargeHoursRemaining 會輸出 0。UI 需做好防呆，避免顯示「0 分鐘充滿」。——
    car.chargeStatusCode = (s.chargeStatus <= 5) ? s.chargeStatus : 0xFF;
    car.isChargingNow    = (s.chargeStatus >= 2);
    car.chargeComplete   = (s.chargeStatus >= 2 && s.uSOE >= 100);
    car.chargeRemainMin  = s.chargeHoursRemaining;

    // §111① 充電功率（kW）＝ ΔkwhChargeTotal/Δt 差分（Wh 累計計，實證見上）。
    //   窗口 ≥8 s 先重算（counter 每幺增加，短窗分辨率唔夠）；EMA α=0.5 抑抖。
    //   未插／完成／停止 ⇒ 歸零＋拆錨點（下次入電重新起算，唔吃舊值）。
    if (!car.isChargingNow || car.chargeComplete || car.chargeStatusCode == 5u) {
        s_chg_pw_have = false;
        car.chargingPowerKw = 0.0f;
    } else {
        const uint32_t pw_ms = millis();
        if (!s_chg_pw_have) {
            s_chg_pw_have      = true;
            s_chg_pw_anchor_ms = pw_ms;
            s_chg_pw_anchor_wh = s.kwhChargeTotal;
        } else if (pw_ms - s_chg_pw_anchor_ms >= 8000u) {
            const int64_t d_wh = (int64_t)s.kwhChargeTotal - (int64_t)s_chg_pw_anchor_wh;
            const float d_ms = float(pw_ms - s_chg_pw_anchor_ms);
            if (d_wh < 0) {
                car.chargingPowerKw = 0.0f;      // counter 復位 ⇒ 重新起錨
            } else {
                // kW = ΔWh×3.6/Δs = ΔWh×3600/Δms（驗證例：24 Wh/9000 ms ⇒ 9.6）
                float inst = float(d_wh) * 3600.0f / d_ms;
                if (inst > 300.0f) inst = 300.0f; // 物理上限防飛點
                car.chargingPowerKw = (car.chargingPowerKw > 0.05f)
                    ? 0.5f * car.chargingPowerKw + 0.5f * inst : inst;
            }
            s_chg_pw_anchor_ms = pw_ms;
            s_chg_pw_anchor_wh = s.kwhChargeTotal;
        }
    }

    // —— 功率：kW = battVoltageRaw × smoothBattCurrentRaw / 1e6（rawV=/100 V、
    //    rawA=/10 A ⇒ V·A/1000）。
    //    正=驅動、負=回收；條長 222px 量程：驅動 108 kW（雙電機 drivetrainType=1
    //    用 135）、回收 81 kW；小數閾歸零（驅動 ≤3、回收 ≤2 px）。——
    car.powerKw = (float(s.battVoltageRaw) * float(s.smoothBattCurrentRaw)) / 1e6f;
    {
        const bool regen = car.powerKw < 0.0f;
        const float kwAbs = regen ? -car.powerKw : car.powerKw;
        const float denom = regen ? 81.0f : float(s.drivetrainType ? 135u : 108u);
        int px = int(kwAbs * 222.0f / denom);
        if (px > 222) px = 222;
        car.powerBarPx   = (px <= (regen ? 2 : 3)) ? 0 : uint16_t(px);
        car.powerIsRegen = regen;
    }

    // —— 限速牌＋超速：**牌面顯示值 = fused × 5** km/h（fused==0 ⇒ 無資料唔顯示，
    //    上限 clamp 0xFF）；**超速判定** = speed >= floor(1.1×牌面) 且 speed >= 60。——
    const uint16_t limitKmh = (s.fusedSpeedLimit > 0)
        ? uint16_t(s.fusedSpeedLimit) * 5u : 0u;
    car.speedLimitKmh = (limitKmh > 0xFFu) ? 0xFFu : uint8_t(limitKmh);
    car.speeding = (limitKmh > 0 &&
                    car.speed >= int((limitKmh * 11u) / 10u) && car.speed >= 60);

    // —— 交通燈控制（Traffic Control，bit 240-250）：
    //    tcControlLightState 0=無/1=紅燈/2=綠燈；tcControlDistance 距離停止線 (m)，
    //    254/255=SNA（無偵測）⇒ 保留舊值。——
    car.trafficLightState = s.tcControlLightState;
    if (s.tcControlDistance < 254) {
        car.trafficLightDistance = s.tcControlDistance;
    } else if (car.trafficLightDistance < 254) {
        // 新幀 SNA 但之前有有效值 ⇒ 保留上一值（避免閃爍）
    } else {
        car.trafficLightDistance = s.tcControlDistance;
    }

    // —— 溫度：tempIdx 多工溫度感知器（2026-10-10 盲點破解）：
    //    0=車內 raw/10−40 °C、1=車外 raw/2−40 °C、2/3=高壓電池包溫度（慢充時升溫至 30°C+）、
    //    6=冷氣壓縮機/蒸發器溫度（充電散熱時降至 2°C）。
    //    raw==0 或 2047（11-bit SNA）= 無效，保留舊值。——
    //  §140b⑥ 收口（2026-10-15）：喺上面「0／2047」之外多加一條**表示得落與否**嘅閘。
    //    理由唔係「猜車嘅物理上限」，而係兩條結構事實：
    //      · 唯一消費者 `NaviUI.cpp:4249-4250` 將 °C `lroundf()` 之後 cast 做 `int8_t`
    //        ⇒ 任何 °C > 127 會二補數回繞，把「+181 °C」變成「−75 °C」呢種**睇落合法
    //        嘅錯數**（用家相片實測；idx1 raw 442 ⇒ 442/2−40 = 181.0）。
    //      · 而渲染層用 `INT8_MIN`(−128) 做「冇效」sentinel ⇒ 回繞仲可以撞入「呢個數
    //        代表冇數據」嗰個域，令膠囊永遠唔更新（第二個独立缺陷，同 lines 域）。
    //    閘放喺**寫入端**唔放喺渲染端：本檔係 `insideTempC/outsideTempC` 嘅唯一寫入者
    //    （`TeslaSerial.h:250-253` 只有宣告），收喺呢度之後
    //    `*TempValid ⇒ |°C| ≤ 127` 先成為不變量，渲染層可以直接信（真相只有一份）。
    //    下界唔入閘：`raw ≥ 1 ⇒ °C ≥ −39.9`，構造上不可能 <-128 ⇒ 唔寫死碼。
    //    唔合理值嘅處理沿用本檔 mux 既有語義：**唔寫、保留舊值**（同 0/2047、同 TPMS
    //    `raw<200` 一條路）；唔做 clamp 到 127 —— 嗰種寫法會喺感知器出錯時畫出一個
    //    「好似真」嘅 127 °C，HUD 口徑寧缺勿誤。
    //  ⚠ 本閘唔影響下面嘅內容靜默 `k.tIn/k.tOut`（:607-608，0.5 °C 步進嘅 int8 ⇒
    //    ±63.5 °C 以外照樣回繞）：嗰邊只決定「有冇內容變更」，失配方向係「漏計」，
    //    而已立例嘅 fail-safe 係「漏計 ⇒ 熄屏後一有變即返來」⇒ 唔屬於顯示錯誤，
    //    改佢等於郁熄屏政策，本批唔碰。
    if (s.temperatureRaw != 0 && s.temperatureRaw != 2047u) {
        if (s.tempIdx == 0) {
            const float c = float(s.temperatureRaw) / 10.0f - 40.0f;
            if (c <= 127.0f) {              // >127 ⇒ int8 表示唔到，寧願保留舊值
                car.insideTempC = c;
                car.insideTempValid = true;
            }
        } else if (s.tempIdx == 1) {
            const float c = float(s.temperatureRaw) / 2.0f - 40.0f;
            if (c <= 127.0f) {
                car.outsideTempC = c;
                car.outsideTempValid = true;
            }
        }
    }

    // —— 胎壓：每幀一輪 mux（官方 location 0FL/1FR/2RL/3RR；UNKNOWN=4 表達唔到＝窄化）。
    //    raw>0 && <200 先收、×0.025 bar；≥200（含 255 SNA）⇒ 保留上一有效。——
    if (s.tpmsPressureRaw > 0 && s.tpmsPressureRaw < 200 && s.tpmsLocation <= 3) {
        car.tpms[s.tpmsLocation] = float(s.tpmsPressureRaw) * 0.025f;
        car.tpmsReceived[s.tpmsLocation] = true;
    }
    // ⚠ soft/hard bit↔級別次序 VDF↔DBC 相反（未定案）⇒ 渲染只可以用「soft OR hard」
    //    呢個次序无关嘅合併語義（任一置位即觸發對應輪警告）；
    //    分級（邊個軟邊個硬）定案前仍唔准入渲染。
    if (s.tpmsLocation <= 3) {
        car.tpmsSoftWarning[s.tpmsLocation] = s.tpmsSoftWarning;
        car.tpmsHardWarning[s.tpmsLocation] = s.tpmsHardWarning;
        car.tpmsWarning[s.tpmsLocation] = (s.tpmsSoftWarning || s.tpmsHardWarning);
    }

    // —— 大燈：lightingState==4 近光、highBeamStatus==1 遠光、frontFogStatus 霧燈；
    //    任一燈著 ⇒ isHeadlightOn=true（同時置 headlightSourceSet）⇒ main.cpp 夜間
    //    亮度政策可以用真車燈訊號；渲染接駁見 NaviUI 頂部車燈圖標。——
    car.isLowBeam   = (s.lightingState == 4);
    car.isHighBeam  = (s.highBeamStatus == 1);
    car.isFogLight  = s.frontFogStatus;
    car.isHeadlightOn = (car.isLowBeam || car.isHighBeam || car.isFogLight);
    car.headlightSourceSet = true;
    // 開關**位置**直通（raw76 lightSwitch 0 AUTO/1 ON/2 PARKING/3 OFF/4 SNA）。
    //   main.cpp 食呢個欄去分早／晚亮度模式，唔使等燈號；SNA／AUTO 時照樣以
    //   `isHeadlightOn` 為準（AUTO 喺暗處會亮燈）。
    car.lightSwitch = s.lightSwitch;

    // —— 車機螢幕同步：bit64（displayOn）／bit67（displayBrightness，0..127）
    //    ⇒ 直接入 TeslaCarStatus 俾 TaskDisplay／LedLink 食
    //    （OFF 方向熄屏閘＋亮度 ×2 映射見 main.cpp／LedLink.cpp）。——
    car.displayOn = s.displayOn;
    car.displayBrightness = s.displayBrightness;
    // —— 車機主題／日夜旗（§93）：`isDarkMode`（bit66）俾 TaskDisplay 當夜間亮度模式
    //    （晚上冇開大燈都唔會再食早上 +56／托底 200）。
    //    ⚠ `isSunUp`（bit65）語義未經實車證實 ⇒ 只准落取證欄，唔准入任何決策。——
    car.isDarkMode = s.isDarkMode;
    car.isSunUp = s.isSunUp;

    // —— §95 哨兵狀態（bit104，3u）：只准入數據層＋取證行，渲染閘待實車 log 定案 ——
    //   已證 0＝關閉／行車中、1＝武裝待命；其餘取值語義未證 ⇒ 消費者一律唔准食佢
    //   （要接渲染先改呢段註解＋過 docs/raw76_signal_table.md 嘅定案記錄）。
    car.sentryModeState = s.sentryModeState;

    // —— 內容靜默（raw76 版）：dataChangedMs 由「畫面可見欄位逐項比較」寫入：
    //    只有渲染食嘅欄位先算「內容變更」；時間戳／TPMS mux 輪詢／取證欄一律唔算。
    //    fail-safe 方向：多計 ⇒ 凍結唔觸發（唔會誤熄）；漏計 ⇒ 熄屏後一有變即返來。
    struct DisplayKey {
        int speed; char gear; bool hold; int soc; int rangeKm; bool mph;
        uint8_t turnL, turnR, hazard; bool bsl, bsr; uint8_t doors;
        int16_t steer; uint8_t driveMode; uint8_t apState; bool apAttn;
        bool chgNow, chgDone;
        float tpmsFL, tpmsFR, tpmsRL, tpmsRR;
        uint16_t pwrPx; bool regen, spd; uint8_t lim; int8_t tIn, tOut;
        uint8_t lights;
        bool brake;   // §126①：踩煞唔渲染任何嘢，但佢係「人郁咗」嘅硬事實——入指紋先至
                      //   令「人坐喺車入面郁嘢 ⇒ ③④即刻唔成立」句註解對腳煞都成立
    };
    DisplayKey k;
    k.speed = car.speed;            k.gear = car.gear;          k.hold = car.isHold;
    k.soc = car.batterySoc;         k.rangeKm = car.remainRangeKm;
    k.mph = car.unitIsMph;          k.turnL = car.turnLevelLeft;
    k.turnR = car.turnLevelRight;   k.hazard = car.hazardRequestCode;
    k.bsl = car.blindSpotLeft;      k.bsr = car.blindSpotRight;
    k.doors = uint8_t((car.doorDriverOpen ? 0x01 : 0) | (car.doorPassOpen ? 0x02 : 0) |
                      (car.doorRearLeftOpen ? 0x04 : 0) | (car.doorRearRightOpen ? 0x08 : 0) |
                      (car.frunkOpen ? 0x10 : 0) | (car.trunkOpen ? 0x20 : 0));
    k.steer = car.steeringAngle;    k.driveMode = car.driveMode;
    k.apState = car.apStateCode;    k.apAttn = car.apAttention;
    k.chgNow = car.isChargingNow;   k.chgDone = car.chargeComplete;
    k.tpmsFL = car.tpms[0];         k.tpmsFR = car.tpms[1];
    k.tpmsRL = car.tpms[2];         k.tpmsRR = car.tpms[3];
    k.pwrPx = car.powerBarPx;       k.regen = car.powerIsRegen;
    k.spd = car.speeding;           k.lim = car.speedLimitKmh;
    k.tIn = int8_t(car.insideTempC * 2.0f);     // 0.5°C 步进
    k.tOut = int8_t(car.outsideTempC * 2.0f);
    k.lights = uint8_t((car.isHeadlightOn ? 1u : 0u) | (car.isLowBeam ? 2u : 0u) |
                       (car.isHighBeam ? 4u : 0u) | (car.isFogLight ? 8u : 0u));
    k.brake = car.driverBrake;                     // §126①
    static DisplayKey s_prevKey;
    static bool s_prevValid = false;
    if (!s_prevValid ||
        k.speed != s_prevKey.speed || k.gear != s_prevKey.gear ||
        k.hold != s_prevKey.hold || k.soc != s_prevKey.soc ||
        k.rangeKm != s_prevKey.rangeKm || k.mph != s_prevKey.mph ||
        k.turnL != s_prevKey.turnL || k.turnR != s_prevKey.turnR ||
        k.hazard != s_prevKey.hazard || k.bsl != s_prevKey.bsl ||
        k.bsr != s_prevKey.bsr || k.doors != s_prevKey.doors ||
        k.steer != s_prevKey.steer || k.driveMode != s_prevKey.driveMode ||
        k.apState != s_prevKey.apState || k.apAttn != s_prevKey.apAttn ||
        k.chgNow != s_prevKey.chgNow || k.chgDone != s_prevKey.chgDone ||
        k.tpmsFL != s_prevKey.tpmsFL || k.tpmsFR != s_prevKey.tpmsFR ||
        k.tpmsRL != s_prevKey.tpmsRL || k.tpmsRR != s_prevKey.tpmsRR ||
        k.pwrPx != s_prevKey.pwrPx || k.regen != s_prevKey.regen ||
        k.spd != s_prevKey.spd || k.lim != s_prevKey.lim ||
        k.tIn != s_prevKey.tIn || k.tOut != s_prevKey.tOut ||
        k.lights != s_prevKey.lights ||
        k.brake != s_prevKey.brake) {             // §126①：踩／放腳煞都算內容變更
        car.dataChangedMs = millis();
        s_prevKey = k;
        s_prevValid = true;
    }
}
