// 解碼＋仲裁參考模型：raw76 76B 幀 → PanelModel。
//
// 移植自 src/Raw76Codec.cpp `raw76ApplyTo()` ＋ src/TeslaSerial.cpp `ingestRaw76()`
// 嘅檔位仲裁鏡像（basis）。保留「sticky」語義（prev 傳入）：uiSpeed>510／uSOE 越界／
// uiRange=0/1023／tcControlDistance≥254／temperatureRaw 0/2047／TPMS raw 越界
// 都係「保留上一有效值」而唔係清零 —— 同韌體車況模型一致。
//
// 用途：① 儀表板顯示「韌體會解到嘅值」（由本工具實際 pack 出嘅幀反解）
//      ② mock 裝置照抄出 [Tesla] diag 行
//      ③ 全狀態測試嘅回報期望值（同韌體回讀對帳）
import type { FieldTable } from "../fw/fields";
import { unpackFrame } from "./pack";

export interface PanelModel {
  timeStamp: number;
  hour: number; minute: number; second: number;

  speed: number;            // km/h（已按 distanceUnits 換算）
  speedRaw: number;         // raw uiSpeed
  unitIsMph: boolean;
  gear: "P" | "R" | "N" | "D";
  rawGear: number;
  gearBasis: string;        // CAN-P / OVR-SPEED / OVR-HOLD / …
  isHold: boolean;
  vehicleHeading: number;

  batterySoc: number;
  remainRangeKm: number;

  turnLevelLeft: number; turnLevelRight: number;
  isTurnLeft: boolean; isTurnRight: boolean;
  hazardRequestCode: number; isHazardActive: boolean;
  blindSpotLeft: boolean; blindSpotRight: boolean;
  blindSpotLevelLeft: number; blindSpotLevelRight: number;

  doorFL: boolean; doorFR: boolean; doorRL: boolean; doorRR: boolean;
  doorFrunk: boolean; doorTrunk: boolean;
  doorBits: number;

  steeringAngle01: number;  // raw−8192（0.1°/tic）
  steeringDeg: number;      // 韌體 car.steeringAngle（1°/tic，round-half-away)

  driveMode: number;
  apStateCode: number; apEngaged: boolean; apAttention: boolean;
  apDisplayGate: boolean; apSteeringState: number; apHandsOnCode: number;

  driverBrake: boolean; brakePark: boolean; brakeLightOn: boolean;
  accelPedalRaw: number;
  fcwWarning: number; laneDepWarning: number;

  chargeStatusCode: number; isChargingNow: boolean; chargeComplete: boolean;
  chargeRemainMin: number;
  chargingPowerKw: number;   // §111① 固件同款差分：ΔkwhChargeTotal(Wh)/Δt＋EMA

  powerKw: number; powerBarPx: number; powerIsRegen: boolean;
  speedLimitKmh: number; speeding: boolean;

  trafficLightState: number; trafficLightDistance: number;

  tpms: [number, number, number, number];
  tpmsReceived: [boolean, boolean, boolean, boolean];
  tpmsWarning: [boolean, boolean, boolean, boolean];
  tpmsSoft: [boolean, boolean, boolean, boolean];
  tpmsHard: [boolean, boolean, boolean, boolean];

  isLowBeam: boolean; isHighBeam: boolean; isFogLight: boolean;
  isHeadlightOn: boolean; lightSwitch: number;
  displayOn: boolean; displayBrightness: number;
  isDarkMode: boolean; isSunUp: boolean;
  sentryModeState: number;

  // 取證用 raw 直通（1 Hz [RAW76] 行嘅欄）
  battVoltageRaw: number; smoothBattCurrentRaw: number;
  frontPowerRaw: number; rearPowerRaw: number;
  tempIdx: number; temperatureRaw: number;
}

// §111① 充電功率差分狀態（模塊級，同固件 raw76ApplyTo 的 static 等價）
const chgPw = { have: false, ms: 0, wh: 0 };

export function createPanelModel(): PanelModel {
  return {
    timeStamp: 0, hour: 0, minute: 0, second: 0,
    speed: 0, speedRaw: 0, unitIsMph: false,
    gear: "P", rawGear: 1, gearBasis: "INIT", isHold: false,
    vehicleHeading: 0,
    batterySoc: 0, remainRangeKm: 0,
    turnLevelLeft: 0, turnLevelRight: 0, isTurnLeft: false, isTurnRight: false,
    hazardRequestCode: 0, isHazardActive: false,
    blindSpotLeft: false, blindSpotRight: false,
    blindSpotLevelLeft: 0, blindSpotLevelRight: 0,
    doorFL: false, doorFR: false, doorRL: false, doorRR: false,
    doorFrunk: false, doorTrunk: false, doorBits: 0,
    steeringAngle01: 0, steeringDeg: 0,
    driveMode: 0,
    apStateCode: 0, apEngaged: false, apAttention: false,
    apDisplayGate: false, apSteeringState: 0, apHandsOnCode: 0,
    driverBrake: false, brakePark: false, brakeLightOn: false,
    accelPedalRaw: 0, fcwWarning: 0, laneDepWarning: 0,
    chargeStatusCode: 0, isChargingNow: false, chargeComplete: false,
    chargeRemainMin: 0, chargingPowerKw: 0,
    powerKw: 0, powerBarPx: 0, powerIsRegen: false,
    speedLimitKmh: 0, speeding: false,
    trafficLightState: 0, trafficLightDistance: 0,
    tpms: [0, 0, 0, 0], tpmsReceived: [false, false, false, false],
    tpmsWarning: [false, false, false, false],
    tpmsSoft: [false, false, false, false], tpmsHard: [false, false, false, false],
    isLowBeam: false, isHighBeam: false, isFogLight: false,
    isHeadlightOn: false, lightSwitch: 0,
    displayOn: true, displayBrightness: 0,
    isDarkMode: false, isSunUp: false, sentryModeState: 0,
    battVoltageRaw: 0, smoothBattCurrentRaw: 0,
    frontPowerRaw: 0, rearPowerRaw: 0, tempIdx: 0, temperatureRaw: 0,
  };
}

const milesToKm = (raw: number) => Math.floor((raw * 1609344 + 500000) / 1000000);

/** 16-bit 二補數（smoothBattCurrent）。 */
const asInt16 = (u: number) => (u & 0x8000 ? u - 0x10000 : u);

export function applyRaw76(table: FieldTable, frame: Uint8Array, prev: PanelModel): PanelModel {
  const m: PanelModel = { ...prev, tpms: [...prev.tpms] as PanelModel["tpms"],
    tpmsReceived: [...prev.tpmsReceived] as PanelModel["tpmsReceived"],
    tpmsWarning: [...prev.tpmsWarning] as PanelModel["tpmsWarning"],
    tpmsSoft: [...prev.tpmsSoft] as PanelModel["tpmsSoft"],
    tpmsHard: [...prev.tpmsHard] as PanelModel["tpmsHard"] };

  const get = (name: string) => unpackFrame(table, frame, name);

  // —— 時間戳（Unix 秒；時區 +8 同 raw76ApplyTo 默認一致）——
  m.timeStamp = get("timeStamp");
  if (m.timeStamp !== 0) {
    const local = m.timeStamp + 8 * 3600;
    const secOfDay = ((local % 86400) + 86400) % 86400;
    m.hour = Math.floor(secOfDay / 3600);
    m.minute = Math.floor((secOfDay % 3600) / 60);
    m.second = secOfDay % 60;
  }

  // —— 車速：9-bit，[0|510]，511=SNA；置位 distanceUnits ⇒ raw 係英里 ——
  const uiSpeed = get("uiSpeed");
  const distanceUnits = get("distanceUnits") !== 0;
  if (uiSpeed <= 510) {
    m.speed = distanceUnits ? milesToKm(uiSpeed) : uiSpeed;
    m.speedRaw = uiSpeed;
  }
  m.unitIsMph = distanceUnits;

  m.vehicleHeading = get("vehicleHeading");

  // —— 檔位仲裁鏡像（ingestRaw76）：speed_now 用 raw uiSpeed／上一 car.speed ——
  const rawGear = get("gear");
  const speedNow = uiSpeed <= 510 ? uiSpeed : prev.speed;
  const holdPrev = prev.isHold;
  let resolved: PanelModel["gear"] = "P";
  let basis = "UNDEFINED";
  switch (rawGear) {
    case 1: resolved = "P"; basis = "CAN-P"; break;
    case 2: resolved = "R"; basis = "CAN-R"; break;
    case 3: resolved = "N"; basis = "CAN-N"; break;
    case 4: resolved = "D"; basis = "CAN-D"; break;
    case 0: resolved = "P"; basis = "INVALID-0"; break;
    case 7: resolved = "P"; basis = "SENTINEL-7"; break;
    default: resolved = "P"; basis = "UNDEFINED"; break;
  }
  if (resolved === "P") {
    if (speedNow > 0) { resolved = "D"; basis = "OVR-SPEED"; }
    else if (holdPrev) { resolved = "D"; basis = "OVR-HOLD"; }
  }
  m.rawGear = rawGear;
  m.gearBasis = basis;

  // —— HOLD：telltale ＋ 物理仲裁（有車速即唔可能 HOLD）——
  const holdRaw = get("vehicleHoldTelltaleOn") !== 0;
  const speedNew = uiSpeed <= 510 ? (distanceUnits ? milesToKm(uiSpeed) : uiSpeed) : prev.speed;
  m.isHold = holdRaw && speedNew === 0;

  // —— 檔位（car.gear）：raw 映射後速度>0 時 P 修正為 D ——
  let g: PanelModel["gear"];
  switch (rawGear) {
    case 1: g = "P"; break;
    case 2: g = "R"; break;
    case 3: g = "N"; break;
    case 4: g = "D"; break;
    default: g = "P"; break;
  }
  if (g === "P" && speedNew > 0) g = "D";
  m.gear = g;

  // —— SOC / 續航（SNA 保留舊值）——
  const uSOE = get("uSOE");
  if (uSOE >= 1 && uSOE <= 100) m.batterySoc = uSOE;
  const uiRangeRaw = get("uiRange");
  if (uiRangeRaw > 0 && uiRangeRaw !== 1023) m.remainRangeKm = milesToKm(uiRangeRaw);

  // —— 轉向／雙閃（raw==2 先係亮階段；hazard 1..8 有效）——
  m.turnLevelLeft = get("indicatorLeft");
  m.turnLevelRight = get("indicatorRight");
  const litL = m.turnLevelLeft === 2;
  const litR = m.turnLevelRight === 2;
  m.hazardRequestCode = get("hazardLightRequest");
  m.isHazardActive = m.hazardRequestCode >= 1 && m.hazardRequestCode <= 8;
  if (m.isHazardActive) {
    m.isTurnLeft = litL || litR;
    m.isTurnRight = m.isTurnLeft;
  } else {
    m.isTurnLeft = litL;
    m.isTurnRight = litR;
  }

  // —— 盲區（0 無／1 L1／2 L2／3 SNA）——
  const bsl = get("blindSpotRearLeft");
  const bsr = get("blindSpotRearRight");
  m.blindSpotLevelLeft = bsl; m.blindSpotLevelRight = bsr;
  m.blindSpotLeft = bsl === 1 || bsl === 2;
  m.blindSpotRight = bsr === 1 || bsr === 2;

  // —— 車門 bits0-5（FL/FR/RL/RR/Frunk/Trunk）——
  m.doorFL = get("doorStatusFL") !== 0;
  m.doorFR = get("doorStatusFR") !== 0;
  m.doorRL = get("doorStatusRL") !== 0;
  m.doorRR = get("doorStatusRR") !== 0;
  m.doorFrunk = get("doorStatusFrunk") !== 0;
  m.doorTrunk = get("doorStatusTrunk") !== 0;
  m.doorBits =
    (m.doorFL ? 0x01 : 0) | (m.doorFR ? 0x02 : 0) | (m.doorRL ? 0x04 : 0) |
    (m.doorRR ? 0x08 : 0) | (m.doorFrunk ? 0x10 : 0) | (m.doorTrunk ? 0x20 : 0);

  // —— 舵角：14-bit (0.1, −819.2)；車況口徑 1°/tic（round half away from zero）——
  m.steeringAngle01 = get("steeringAngle") - 8192;
  m.steeringDeg = m.steeringAngle01 >= 0
    ? Math.trunc((m.steeringAngle01 + 5) / 10)
    : -Math.trunc((-m.steeringAngle01 + 5) / 10);

  // —— 駕駛模式 pedalMap 0/1/2（3+ clamp CHILL）——
  const pedalMap = get("pedalMap");
  m.driveMode = pedalMap <= 2 ? pedalMap : 0;

  // —— AP ——
  m.apStateCode = get("autopilotState");
  m.apHandsOnCode = get("autopilotHandsOnState");
  m.apEngaged = m.apStateCode >= 3 && m.apStateCode <= 5;
  m.apAttention = m.apHandsOnCode >= 3 && m.apHandsOnCode <= 5;
  m.apDisplayGate = m.apEngaged || m.apAttention;
  m.apSteeringState = m.apEngaged ? 2 : m.apStateCode === 2 ? 1 : 0;

  // —— 煞車 ——
  m.driverBrake = get("driverBrakeApply") !== 0;
  m.brakePark = get("brakePark") === 1;
  m.brakeLightOn = get("brakeLightStatus") !== 0;
  m.accelPedalRaw = get("accelPedalPos");
  m.fcwWarning = get("forwardCollisionWarning");
  m.laneDepWarning = get("laneDepartureWarning");

  // —— 充電（chargeStatus 0..5；>=2 充電中；剩餘時間單位＝分鐘）——
  const chg = get("chargeStatus");
  m.chargeStatusCode = chg <= 5 ? chg : 0xff;
  m.isChargingNow = chg >= 2;
  m.chargeComplete = chg >= 2 && uSOE >= 100;
  m.chargeRemainMin = get("chargeHoursRemaining");

  // §111① 充電功率（kW）＝ ΔkwhChargeTotal/Δt（同 raw76ApplyTo：8 s 滾動錨＋EMA α=0.5；
  //   未插/完成/停止 ⇒ 歸零拆錨）。
  {
    const nowMs = performance.now();
    if (!m.isChargingNow || m.chargeComplete || m.chargeStatusCode === 5) {
      chgPw.have = false;
      m.chargingPowerKw = 0;
    } else {
      const wh = get("kwhChargeTotal");
      if (!chgPw.have) {
        chgPw.have = true; chgPw.ms = nowMs; chgPw.wh = wh;
      } else if (nowMs - chgPw.ms >= 8000) {
        const dWh = wh - chgPw.wh;
        const dMs = nowMs - chgPw.ms;
        if (dWh < 0) m.chargingPowerKw = 0;
        else {
          let inst = (dWh * 3600) / dMs;
          if (inst > 300) inst = 300;
          m.chargingPowerKw = m.chargingPowerKw > 0.05
            ? 0.5 * m.chargingPowerKw + 0.5 * inst : inst;
        }
        chgPw.ms = nowMs; chgPw.wh = wh;
      }
    }
  }

  // —— 功率：kW = rawV × rawA / 1e6；條 222px（驅動 108/135、回收 81）——
  m.battVoltageRaw = get("battVoltage");
  m.smoothBattCurrentRaw = asInt16(get("smoothBattCurrent"));
  m.powerKw = (m.battVoltageRaw * m.smoothBattCurrentRaw) / 1e6;
  {
    const regen = m.powerKw < 0;
    const kwAbs = Math.abs(m.powerKw);
    const denom = regen ? 81 : get("drivetrainType") ? 135 : 108;
    let px = Math.trunc((kwAbs * 222) / denom);
    if (px > 222) px = 222;
    m.powerBarPx = px <= (regen ? 2 : 3) ? 0 : px;
    m.powerIsRegen = regen;
  }

  // —— 限速牌（牌面 = fused×5）＋超速 ——
  const fused = get("fusedSpeedLimit");
  const limitKmh = fused > 0 ? fused * 5 : 0;
  m.speedLimitKmh = limitKmh > 0xff ? 0xff : limitKmh;
  m.speeding = limitKmh > 0 && speedNew >= Math.floor((limitKmh * 11) / 10) && speedNew >= 60;

  // —— 交通燈（254/255=SNA 保留舊值）——
  m.trafficLightState = get("tcControlLightState");
  const tcd = get("tcControlDistance");
  if (tcd < 254) m.trafficLightDistance = tcd;
  else if (m.trafficLightDistance < 254) { /* 保留 */ }
  else m.trafficLightDistance = tcd;

  // —— TPMS mux（raw>0 && <200 && loc<=3）——
  const loc = get("TPMSLocation");
  const pRaw = get("tpmsPressure");
  if (pRaw > 0 && pRaw < 200 && loc <= 3) {
    m.tpms[loc] = pRaw * 0.025;
    m.tpmsReceived[loc] = true;
  }
  if (loc <= 3) {
    m.tpmsSoft[loc] = get("tpmsSoftWarning") !== 0;
    m.tpmsHard[loc] = get("tpmsHardWarning") !== 0;
    m.tpmsWarning[loc] = m.tpmsSoft[loc] || m.tpmsHard[loc];
  }

  // —— 溫度（tempIdx 多工；raw 0/2047 = SNA 保留）——
  m.tempIdx = get("tempIdx");
  m.temperatureRaw = get("temperature");
  // 註：inside/outside 值由 UI 直接由 (tempIdx, temperatureRaw) 現算，唔喺此模型落欄。

  // —— 車燈 ——
  m.isLowBeam = get("lightingState") === 4;
  m.isHighBeam = get("highBeamStatus") === 1;
  m.isFogLight = get("frontFogStatus") !== 0;
  m.isHeadlightOn = m.isLowBeam || m.isHighBeam || m.isFogLight;
  m.lightSwitch = get("lightSwitch");

  // —— 車機顯示／日夜 ——
  m.displayOn = get("displayOn") !== 0;
  m.displayBrightness = get("displayBrightness");
  m.isDarkMode = get("isDarkMode") !== 0;
  m.isSunUp = get("isSunUp") !== 0;

  m.sentryModeState = get("sentryModeState");

  m.frontPowerRaw = get("frontPower");
  m.rearPowerRaw = get("rearPower");

  return m;
}
