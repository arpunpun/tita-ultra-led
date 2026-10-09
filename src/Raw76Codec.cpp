// Raw76Codec.cpp — VDF 128 欄表 ↔ 76-byte raw notify 解碼
// 表由 tools/vdf_fields.json 注入（順序、bit offset、位寬、符號逐欄一致）；
// 守門閘：tools/check_raw76_alignment.py（C 表 ↔ JSON，唔啱即紅）。
#include "Raw76Codec.h"
#include "TeslaSerial.h"

// ===== VDF 欄位表（128 欄；順序即 JSON 順序，bit＝由 0 起累加，LSB-first）=====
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
    // ★ §82e 舵角根因修正：官方 SteeringAngle129 係 14-bit **無號**、factor 0.1、
    //   **offset −819.2** ⇒ raw 8192 = 0°。舊碼用 vdfGetS（二補數有號）讀 ⇒
    //   直行讀成 −8192（−819.2°），raw 喺 8192 附近震盪時「有號值」喺
    //   +819.1 ↔ −819.2 之間翻轉——FSD ±45° clamp 後只剩雨極，即用家回報
    //   「左右不分、只得兩個角度、無變化」。正解：無號讀、減 8192 偏移。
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
    // §85：AEB／LDW 預警直通（表內 2u@224／3u@226）
    snap.forwardCollisionWarning = uint8_t(vdfGet(frame, F_forwardCollisionWarning));
    snap.laneDepartureWarning    = uint8_t(vdfGet(frame, F_laneDepartureWarning));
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
    snap.tpmsPressureRaw   = uint8_t(vdfGet(frame, F_tpmsPressure));
    snap.tpmsSoftWarning   = vdfGet(frame, F_tpmsSoftWarning) != 0;
    snap.tpmsHardWarning   = vdfGet(frame, F_tpmsHardWarning) != 0;
    snap.brakeTemp         = uint16_t(vdfGet(frame, F_brakeTemp));
    snap.tempIdx           = uint8_t(vdfGet(frame, F_tempIdx));
    snap.temperatureRaw    = uint16_t(vdfGet(frame, F_temperature));
    snap.accelLongitudinal = int8_t(vdfGetS(frame, F_accelLongitudinal));
    snap.accelLateral      = int8_t(vdfGetS(frame, F_accelLateral));
    snap.frontPowerRaw     = uint16_t(vdfGet(frame, F_frontPower));
    snap.frontTorqueRaw    = uint16_t(vdfGet(frame, F_frontTorque));
    snap.frontStatorTempRaw= uint8_t(vdfGet(frame, F_frontStatorTemp));
    snap.rearPowerRaw      = uint16_t(vdfGet(frame, F_rearPower));
    snap.rearTorqueRaw     = uint16_t(vdfGet(frame, F_rearTorque));
    snap.rearStatorTempRaw = uint8_t(vdfGet(frame, F_rearStatorTemp));
    snap.kwhChargeTotal    = vdfGet(frame, F_kwhChargeTotal);
    snap.kwhDischargeTotal = vdfGet(frame, F_kwhDischargeTotal);
    snap.odometer          = vdfGet(frame, F_odometer);
    snap.valid = true;
    return true;
}

// 時區：raw76 只有 Unix 秒，無偏移欄位 ⇒ 默認 UTC+8（車喺廣東）。
// 只影響 car.hour/minute/second（夜間政策輸入），唔影響任何物理量。
static int16_t s_tz_offset_minutes = 480;
void raw76SetTzOffsetMinutes(int16_t m) { s_tz_offset_minutes = m; }

void raw76ApplyTo(TeslaCarStatus& car, const Raw76Snapshot& s) {
    if (!s.valid) return;

    // —— 時間戳（已證：timeStamp 32u@bit32 = Unix 秒）——
    if (s.timeStamp != 0) {
        car.timestamp = s.timeStamp;
        uint32_t local = s.timeStamp + uint32_t(s_tz_offset_minutes) * 60u;
        uint32_t days = local / 86400u; (void)days;
        uint32_t secOfDay = local % 86400u;
        car.hour   = uint8_t(secOfDay / 3600u);
        car.minute = uint8_t((secOfDay % 3600u) / 60u);
        car.second = uint8_t(secOfDay % 60u);
    }

    // —— 車速：官方 9-bit，域 [0|510]，511=SNA ⇒「無資料唔清欄」（同 TS$ §74 口徑）。
    //    §82 計劃（小程序 ground truth）：distanceUnits 置位 ⇒ raw 係**英里**，
    //    數據模型統一存 km/h（round(1.609344×raw)，同續航同一條換算式）；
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

    // —— HOLD：官方 `DI_vehicleHoldTelltaleOn`（同 TS$ b39 bit2 語義一致）
    //    ＋ §76 物理仲裁（同 TS$ 鏈：有車速即唔可能 HOLD）。§80 時搬喺 gear
    //    仲裁之前——舊次序令下面條 gear 仲裁食到**上一幰**嘅 isHold，HOLD
    //    轉換幀會出一幰錯檔位。——
    car.isHold = s.vehicleHoldTelltaleOn;
    if (car.speed > 0) car.isHold = false;

    // —— 檔位：1P/2R/3N/4D；0=INVALID、5/6 未定義、7=SNA ⇒ 無有效檔位（落 P 介面）。
    //    §82 計劃收口：舊代碼 `if (isHold) gear='D'` 係**非法覆寫**（小程序對照：
    //    檔位純食 b12 欄位，HOLD 另有 108px 大字表達），已刪除 ⇒ 還原真實檔位。
    //    僅保留 §76 物理仲裁嘅車速方向（行車中結構上唔可能食到 P）。——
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

    // —— SoC：uSOE 7-bit 係唯一權威格（同 TS$ 只讀 p[22] 嘅規則：唔准由 range 反推）——
    if (s.uSOE >= 1 && s.uSOE <= 100) car.batterySoc = int(s.uSOE);
    // —— 續航：§82（2026-10-08）對照小程序 ground truth（wx_毛豆_TITA formatData）：
    //    uiRange raw 係英里，無條件 round(1.609344×raw) 轉公里；0/1023(SNA) ⇒ 當無資料唔清欄。——
    if (s.uiRangeRaw > 0 && s.uiRangeRaw != 1023u) {
        car.remainRangeKm = int((uint32_t(s.uiRangeRaw) * 1609344u + 500000u) / 1000000u);
    }

    // —— 轉向：§82 計劃收口（小程序 ground truth：`2 == p` 先當燈亮，1 係暗階段）。
    //    用家 raw76 實測 1↔2 交替 @1.43Hz ＝ 硬件閃爍嘅明/滅兩階段 ⇒ 只有 ==2 入
    //    isTurn*，渲染層即刻同車身原廠方向燈 100% 物理同步，唔准再加軟體假時鐘。
    //    turnLevel* 照舊俾 raw 原值（0/1/2）俾「打燈中」判據（BSM 連動）。——
    car.turnLevelLeft  = s.indicatorLeft;
    car.turnLevelRight = s.indicatorRight;
    const bool turnLitPhaseL = (s.indicatorLeft  == 2);
    const bool turnLitPhaseR = (s.indicatorRight == 2);

    // —— hazard：raw76 正牌 4-bit 原因碼（0 NONE／1 BUTTON／2 LOCK／3 UNLOCK／
    //    4 MISLOCK／5 CRASH／6 CAR_ALARM／7 DAS／8 UDS）。小程序對照：D>0 雙閃 ⇒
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

    // —— 盲區：官方 2-bit 四級（0 無／1 LEVEL_1／2 LEVEL_2／3 SNA）。呢條流先有
    //    完整載體（TS$ 得 1 bit 且 drive_1401 恆 0 ⇒ §69「零資料來源」由 raw76 解困）。——
    car.blindSpotLeft  = (s.blindSpotRearLeft  == 1 || s.blindSpotRearLeft  == 2);
    car.blindSpotRight = (s.blindSpotRearRight == 1 || s.blindSpotRearRight == 2);
    // §84（2026-10-09）：raw 0-3 級別原值直通（0 無／1 L1／2 L2／3 SNA），
    // 渲染層未定案前只作取證參考，唔改上面已定案嘅 bool 口徑。
    car.blindSpotLevelLeft  = s.blindSpotRearLeft;
    car.blindSpotLevelRight = s.blindSpotRearRight;

    // —— 車門：bits0-5 序 FL/FR/RL/RR/Frunk/Trunk（§2 已證＝VDF 256-261）——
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

    // —— 駕駛模式：`UI_pedalMap` 值比較 0 CHILL/1 SPORT/2 PERFORMANCE（3 clamp CHILL）——
    car.driveMode = (s.pedalMap <= 2) ? s.pedalMap : 0;

    // —— AP：`DAS_autopilotState` {3,4,5}＝ACTIVE_*（同 TS$ 已證集合逐值吻合）。
    //    §82：hands-on 警示集對照小程序 = {3,4,5}（REQD_VISUAL／CHIME_1／CHIME_2）；
    //    2（REQD_NOT_DETECTED）喺官方係早期提示階段，小程序唔當佢係警示。——
    car.apStateCode = s.autopilotState;
    car.apEngaged   = (s.autopilotState >= 3 && s.autopilotState <= 5);
    car.apAttention = (s.autopilotHandsOnState >= 3 && s.autopilotHandsOnState <= 5);
    car.apDisplayGate = car.apEngaged || car.apAttention;
    // §82 計劃（小程序 ground truth）：N=2 ⇒ ACC 巡航（灰方向盤），N>=3 ⇒ AP 自動
    // 輔助（藍/彩虹）——apSteeringState 0/1/2 俾渲染層分級圖標（NaviUI AP 環）。
    car.apSteeringState = (car.apEngaged ? 2 : (s.autopilotState == 2 ? 1 : 0));
    car.apHandsOnAlert  = car.apAttention;
    // §85⑩⑪：hands-on 原值直通（渲染要分級：3/4=扶手請求⇒藍閃、5=CHIME_2 最終警告⇒琥珀閃）。
    car.apHandsOnCode   = s.autopilotHandsOnState;
    // §85⑪：官方 `DAS_autopilotState` 嘅 8=ABORTING／9=ABORTED／14=FAULT（§74 DBC 原值）
    //   一路留喺 car.apStateCode，退出提醒由 apStateCode==8 或 apHandsOnCode>=5 驅動。
    // raw76 冇 TS$ 嘅 p[34] AP 主狀態階梯；用小程序正牌 hands-on {3,4,5} 驅動
    // 原廠 k8–k12「APPLY STEERING／PAY ATTENTION」橫幅（請輕轉方向盤警示）。
    car.apMainState = car.apAttention ? 3 : 0;

    // —— 煞車（小程序地面真相）：b16 bit31 腳煞 ＋ b20 bits0..2 手煞（==1 著）。
    //    Auto-HOLD 另食 vehicleHoldTelltaleOn（見上方 isHold，108px HOLD 大字）。——
    car.driverBrake = s.driverBrakeApply;
    car.brakePark   = (s.brakePark == 1);
    // §84（2026-10-09）：油門踏板 raw 直通（0-255，物理刻度未定案 ⇒ 渲染只作調試參考）。
    car.accelPedalRaw = s.accelPedalPos;
    car.fcwWarning = s.forwardCollisionWarning;   // §85 AEB 預警直通
    car.laneDepWarning = s.laneDepartureWarning;

    // —— 充電：官方 `BMS_uiChargeStatus` 0..5。§82 對照小程序：>=2 已算充電中；
    //    充滿 = 充電中 且 SOC>=100；剩餘時間官方單位係**分鐘**（VDF 欄名
    //    chargeHoursRemaining 係歷史誤名，勿望文生義）。——
    car.chargeStatusCode = (s.chargeStatus <= 5) ? s.chargeStatus : 0xFF;
    car.isChargingNow    = (s.chargeStatus >= 2);
    car.chargeComplete   = (s.chargeStatus >= 2 && s.uSOE >= 100);
    car.chargeRemainMin  = s.chargeHoursRemaining;

    // —— §82 功率（小程序 ground truth 收口舊「未定案」）：kW = battVoltageRaw ×
    //    smoothBattCurrentRaw / 1e6（rawV=/100 V、rawA=/10 A ⇒ V·A/1000）。
    //    正=驅動、負=回收；條長 222px 量程：驅動 108 kW（雙電機 drivetrainType=1
    //    用 135）、回收 81 kW；小數閾歸零（驅動 ≤3、回收 ≤2 px）同小程序逐行一致。——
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

    // —— §82 限速牌＋超速（小程序 ground truth 逐項收口）：**牌面顯示值 = fused × 5**
    //    km/h（fused==0 ⇒ 無資料唔顯示）；**超速判定** = speed >= floor(1.1×牌面) 且
    //    speed >= 60。舊寫法把 1.1 預先焗進 speedLimitKmh ⇒ 牌面比車機大 10%，已拆返開。——
    const uint16_t limitKmh = (s.fusedSpeedLimit > 0)
        ? uint16_t(s.fusedSpeedLimit) * 5u : 0u;
    car.speedLimitKmh = (limitKmh > 0xFFu) ? 0xFFu : uint8_t(limitKmh);
    car.speeding = (limitKmh > 0 &&
                    car.speed >= int((limitKmh * 11u) / 10u) && car.speed >= 60);

    // —— §82 溫度（小程序 ground truth）：tempIdx 0=車內 raw/10−40 °C、1=車外 raw/2−40 °C；
    //    raw==0 或 2047（11-bit SNA）= 無效，保留舊值。——
    if (s.temperatureRaw != 0 && s.temperatureRaw != 2047u) {
        if (s.tempIdx == 0) {
            car.insideTempC = float(s.temperatureRaw) / 10.0f - 40.0f;
            car.insideTempValid = true;
        } else if (s.tempIdx == 1) {
            car.outsideTempC = float(s.temperatureRaw) / 2.0f - 40.0f;
            car.outsideTempValid = true;
        }
    }

    // —— 胎壓：每幀一輪 mux（官方 location 0FL/1FR/2RL/3RR；UNKNOWN=4 表達唔到＝窄化）。
    //    raw>0 && <200 先收、×0.025 bar（§65 三源＋§74 官方第四證）；255 ⇒ 保留上一有效。——
    if (s.tpmsPressureRaw > 0 && s.tpmsPressureRaw < 200 && s.tpmsLocation <= 3) {
        car.tpms[s.tpmsLocation] = float(s.tpmsPressureRaw) * 0.025f;
        car.tpmsReceived[s.tpmsLocation] = true;
    }
    // ⚠ soft/hard bit↔級別次序 VDF↔DBC 相反（未定案）⇒ 只可以用「soft OR hard」
    //    呢個次序无关嘅合併語義入渲染（§82 計劃：tc==1||td==1 觸發對應輪警告）；
    //    分級（邊個軟邊個硬）定案前仍唔准入渲染。
    if (s.tpmsLocation <= 3) {
        car.tpmsSoftWarning[s.tpmsLocation] = s.tpmsSoftWarning;
        car.tpmsHardWarning[s.tpmsLocation] = s.tpmsHardWarning;
        car.tpmsWarning[s.tpmsLocation] = (s.tpmsSoftWarning || s.tpmsHardWarning);
    }

    // —— 大燈（§82 計劃補完，小程序 ground truth）：lightingState==4 近光、
    //    highBeamStatus==1 遠光、frontFogStatus 霧燈。isHeadlightOn 自此有正牌
    //    寫入點（任一燈著 ⇒ true）⇒ main.cpp 夜間亮度政策嘅「時間後備」升級做
    //    真車燈訊號；渲染接駁見 NaviUI 頂部車燈圖標。——
    car.isLowBeam   = (s.lightingState == 4);
    car.isHighBeam  = (s.highBeamStatus == 1);
    car.isFogLight  = s.frontFogStatus;
    car.isHeadlightOn = (car.isLowBeam || car.isHighBeam || car.isFogLight);
    car.headlightSourceSet = true;
    // §91①：開關**位置**直通（raw76 lightSwitch 0 AUTO/1 ON/2 PARKING/3 OFF/4 SNA）。
    //   用家要求「按車燈開關分早／晚亮度模式」⇒ main.cpp §91 段要食呢個欄，唔使等
    //   燈號；SNA／AUTO 時照樣以 `isHeadlightOn` 為準（AUTO 喺暗處會亮燈）。
    car.lightSwitch = s.lightSwitch;

    // —— §81 車機螢幕同步：bit64（displayOn）／bit67（displayBrightness /127）
    //    §2 已證正牌載體 ⇒ 直接入 TeslaCarStatus 俾 TaskDisplay 食
    //    （OFF 方向熄屏閘＋亮度 ×2 映射，見 main.cpp §81 段）。——
    car.displayOn = s.displayOn;
    car.displayBrightness = s.displayBrightness;

    // —— §66 內容靜默（raw76 版）：舊 TS$ FNV 指紋隨 §80 刪除後，dataChangedMs
    //    一度冇任何寫入點 ⇒ 證據③（泊車凍結熄屏）／§75d 證據④（落車 data_quiet）
    //    恆 false。呢度用「畫面可見欄位逐項比較」補返：只有渲染食嘅欄位先算
    //    「內容變更」；時間戳／TPMS mux 輪詢／取證欄一律唔算。fail-safe 方向：
    //    多計 ⇒ 凍結唔觸發（唔會誤熄）；漏計 ⇒ 熄屏後一有變即返來（同舊 §66）。
    struct DisplayKey {
        int speed; char gear; bool hold; int soc; int rangeKm; bool mph;
        uint8_t turnL, turnR, hazard; bool bsl, bsr; uint8_t doors;
        int16_t steer; uint8_t driveMode; uint8_t apState; bool apAttn;
        bool chgNow, chgDone;
        float tpmsFL, tpmsFR, tpmsRL, tpmsRR;
        uint16_t pwrPx; bool regen, spd; uint8_t lim; int8_t tIn, tOut;
        uint8_t lights;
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
        k.lights != s_prevKey.lights) {
        car.dataChangedMs = millis();
        s_prevKey = k;
        s_prevValid = true;
    }
}
