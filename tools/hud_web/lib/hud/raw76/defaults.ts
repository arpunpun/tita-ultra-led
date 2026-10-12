// 預設車況／檔位／舵角刻度／TPMS mux — 逐一對齊 tools/hud_simulator.py（同一批數值）。
import type { CarState, TpmsConfig } from "../types";

/** 同 hud_simulator.DEFAULTS 一字不差（含 §93 中性 baseline：淺色主題、displayOn=1、br=80）。 */
export function defaultState(): CarState {
  return {
    protocolVer: 0, messageType: 0, isFastFrame: 0,
    mapRegion: 1, distanceUnits: 0, drivetrainType: 0,
    rightHandDrive: 0,
    timeStamp: Math.floor(Date.now() / 1000),
    displayOn: 1, displayBrightness: 80,
    isSunUp: 0, isDarkMode: 0,
    ambientLightColor: 0,
    gear: 1, pedalMap: 0, trackModeState: 0, hornSwitchPressed: 0,
    sentryModeState: 0, simpleLockStatus: 0,
    vehicleHeading: 0,
    uiSpeed: 0, steeringAngle: 8192,
    accelPedalPos: 0, driverBrakeApply: 0, brakePark: 0,
    vehicleHoldTelltaleOn: 0, tpmsTellTale: 0,
    tractionControlMode: 0,
    indicatorLeft: 0, indicatorRight: 0, hazardLightRequest: 0,
    blindSpotRearLeft: 0, blindSpotRearRight: 0, brakeLightStatus: 0,
    lightingState: 0, lightSwitch: 0, highBeamRequest: 0,
    autoHighBeamEnabled: 0, highBeamStatus: 0, frontFogStatus: 0,
    rearFogStatus: 0, courtesyLightRequest: 0,
    autopilotState: 0, autopilotHandsOnState: 0,
    fusedSpeedLimit: 0, accState: 0, autoparkReady: 0,
    forwardCollisionWarning: 0, laneDepartureWarning: 0,
    tcControlLightState: 0, tcControlDistance: 255,
    doorStatusFL: 0, doorStatusFR: 0, doorStatusRL: 0, doorStatusRR: 0,
    doorStatusFrunk: 0, doorStatusTrunk: 0,
    driverUnbuckled: 0, passengerUnbuckled: 0,
    battVoltage: 0, smoothBattCurrent: 0,
    uiRange: 380, uSOE: 95, speedTestResult: 0,
    isHeatingBattery: 0, chargeStatus: 0, chargeHoursRemaining: 0,
    TPMSLocation: 0, tpmsPressure: 0, tpmsSoftWarning: 0, tpmsHardWarning: 0,
    brakeTemp: 0, tempIdx: 0, temperature: 0,
    accelLongitudinal: 0, accelLateral: 0,
    frontPower: 0, frontTorque: 0, frontStatorTemp: 0,
    rearPower: 0, rearTorque: 0, rearStatorTemp: 0,
    kwhChargeTotal: 0, kwhDischargeTotal: 0, odometer: 12345,
  };
}

export const GEAR_RAW: Record<string, number> = { P: 1, R: 2, N: 3, D: 4 };
export const GEAR_NAME: Record<number, string> = { 1: "P", 2: "R", 3: "N", 4: "D" };

// 欄位「顯示單位 → raw」增益：raw76 `steeringAngle` 係 14-bit、0.1°/tic、中心 8192
// （Raw76Codec.cpp：X(steeringAngle,137,14) ＋ 解碼 raw−8192 ＋ /10）。
// GUI 以「度」為準 ⇒ 落欄先 ×10 加 offset 8192。
export const FIELD_GAIN: Record<string, number> = { steeringAngle: 10 };

export const toUnits = (key: string, raw: number, offset = 0): number =>
  Math.round((raw - offset) / (FIELD_GAIN[key] ?? 1));

export const fromUnits = (key: string, units: number, offset = 0): number =>
  Math.round(units) * (FIELD_GAIN[key] ?? 1) + offset;

/** 角度（度，正=右）→ raw76 `steeringAngle`（0.1°/tic、中心 8192）。 */
export const steer = (deg: number): number => 8192 + Math.round(deg * 10);

// ---------------------------------------------------------------- TPMS mux
// 協議每幀只報一輪（Raw76Codec.cpp:437）：location 0=FL/1=FR/2=RL/3=RR；
// 守門 raw>0 && <200（=4.975 bar），raw=0 ⇒「無數據」；raw ×0.025 bar。
export const TPMS_WHEELS = ["FL", "FR", "RL", "RR"] as const;
export const TPMS_BAR_PER_RAW = 0.025;
export const TPMS_RAW_MAX = 199;
export const PSI_PER_BAR = 14.503774;

export function defaultTpmsConfig(): TpmsConfig {
  return {
    enabled: true,
    pressure: [100, 100, 100, 100],
    soft: [false, false, false, false],
    hard: [false, false, false, false],
  };
}

export function cloneTpmsConfig(cfg: TpmsConfig): TpmsConfig {
  return {
    enabled: cfg.enabled,
    pressure: [...cfg.pressure],
    soft: [...cfg.soft],
    hard: [...cfg.hard],
  };
}

/** 每幀覆寫 TPMS 欄（location 順 FL→FR→RL→RR 循環）。
 *  enabled=false ⇒ pressure=0（韌體 raw>0 守門丟 ⇒ car 端維持「無數據」）。 */
export function muxTpms(state: CarState, cfg: TpmsConfig, frameIndex: number): CarState {
  const d = { ...state };
  if (!cfg.enabled) {
    d.TPMSLocation = 0; d.tpmsPressure = 0;
    d.tpmsSoftWarning = 0; d.tpmsHardWarning = 0;
    return d;
  }
  const i = frameIndex % 4;
  d.TPMSLocation = i;
  d.tpmsPressure = Math.trunc(cfg.pressure[i] ?? 0);
  d.tpmsSoftWarning = cfg.soft[i] ? 1 : 0;
  d.tpmsHardWarning = cfg.hard[i] ? 1 : 0;
  return d;
}
