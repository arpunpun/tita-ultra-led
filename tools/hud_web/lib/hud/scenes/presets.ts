// GUI 預設 ＋ LED 效果觸發預設 — 逐一移植 tools/hud_simulator.py。
//
// 語義（同 Python 一致）：
//   · preset = DEFAULTS ⊕ preset.state（整塊替換）；tpms 有值先覆寫，冇值保留現行
//   · led preset = 同一路徑 ＋ 可選 ramp（急煞 80→20 km/h 0.5 s）
//     ⚠ ramp 唔喺本檔實現：狀態落 store／engine 斜坡，逐幀插值（engine.setRamp）。
import { defaultState } from "../raw76/defaults";
import type { CarState, TpmsConfig } from "../types";
import type { LedEffectPresetDef, PresetDef } from "./types";

/** DEFAULTS ⊕ partial（新物件；不含 timeStamp 覆寫——auto_ts 由引擎每幀做）。 */
export function mergeDefaults(partial?: Partial<CarState>): CarState {
  const s = defaultState();
  if (partial) {
    for (const [k, v] of Object.entries(partial)) {
      if (v !== undefined) s[k] = v;
    }
  }
  return s;
}

export const GUI_PRESETS: PresetDef[] = [
  {
    id: "charge",
    name: "充電中",
    desc: "P 檔充電 97%：頂部 AP 帶轉充電版面（充電環＋剩 170 分）",
    state: { gear: 1, uiSpeed: 0, chargeStatus: 3, chargeHoursRemaining: 170, uSOE: 97, uiRange: 391, lightingState: 0 },
  },
  {
    id: "charge_door",
    name: "充電＋開門",
    desc: "§106 讓位：車門弧可見 ⇒ 充電彗星環退回 canvas 弄污路徑（提示弧贏）",
    state: { gear: 1, uiSpeed: 0, chargeStatus: 3, uSOE: 60, uiRange: 300, doorStatusFL: 1, lightingState: 0 },
  },
  {
    id: "drive",
    name: "行駛",
    desc: "D 檔 52 km/h、限速 50 牌（fused=10）",
    state: { gear: 4, uiSpeed: 52, fusedSpeedLimit: 10, uSOE: 88, uiRange: 350 },
  },
  {
    id: "reverse",
    name: "倒車",
    desc: "R 檔 6 km/h、舵 −120°（−1200 tic）睇彎",
    state: { gear: 2, uiSpeed: 6, steeringAngle: 8192 - 1200 },
  },
  {
    id: "night_brake",
    name: "夜煞",
    desc: "夜間 D 檔踩煞：brakeLight 亮、低燈著",
    state: { gear: 4, uiSpeed: 30, lightingState: 4, highBeamStatus: 0, driverBrakeApply: 1, brakeLightStatus: 1 },
  },
  {
    id: "zero",
    name: "歸零",
    desc: "全部旗標／訊號清零（uSOE／uiRange／odometer 保留），TPMS 停報",
    // Python 逐個清 bool 欄——DEFAULTS 本身全部 bool 已係 0（displayOn 除外）⇒ 等價 DEFAULTS。
    state: {},
    tpms: { enabled: false },
  },
  {
    id: "ap_handson",
    name: "AP 扶手提醒",
    desc: "AP 3 ＋ hands-on 3：藍色閃圈",
    state: { gear: 4, uiSpeed: 65, autopilotState: 3, autopilotHandsOnState: 3, accState: 1, fusedSpeedLimit: 10 },
  },
  {
    id: "ap_exit",
    name: "AP 將退出",
    desc: "AP 4 ＋ hands-on 5：最高級警報",
    state: { gear: 4, uiSpeed: 70, autopilotState: 4, autopilotHandsOnState: 5, accState: 1 },
  },
  {
    id: "aeb",
    name: "AEB 預警",
    desc: "FCW=3：屏幕背景變紅（⚠ 韌體 LED 只播 1||2）",
    state: { gear: 4, uiSpeed: 45, forwardCollisionWarning: 3, brakeLightStatus: 1, autopilotState: 0, accState: 0 },
  },
  {
    id: "tpms_fl_low",
    name: "胎壓 FL 低",
    desc: "FL 1.80 bar＋硬警報，其餘三輪正常",
    state: { tpmsTellTale: 1 },
    tpms: { enabled: true, pressure: [72, 100, 100, 100], soft: [false, false, false, false], hard: [true, false, false, false] },
  },
  {
    id: "night_lights",
    name: "夜行全燈",
    desc: "夜間：亮度 40、暗色主題、低＋高＋霧燈、氛圍紅 0xF800",
    state: {
      gear: 4, uiSpeed: 20, displayOn: 1, isDarkMode: 1, displayBrightness: 40,
      lightingState: 4, highBeamStatus: 1, frontFogStatus: 1, rearFogStatus: 0,
      ambientLightColor: 0xf800, brakeLightStatus: 0,
    },
  },
  {
    id: "traffic_red",
    name: "交通燈紅",
    desc: "D 檔 40 km/h、紅燈距離 50 m",
    state: { gear: 4, uiSpeed: 40, tcControlLightState: 1, tcControlDistance: 50 },
  },
  {
    id: "traffic_green",
    name: "交通燈綠",
    desc: "D 檔 35 km/h、綠燈距離 30 m（觸發閃爍）",
    state: { gear: 4, uiSpeed: 35, tcControlLightState: 2, tcControlDistance: 30 },
  },
];

/** LED 效果觸發（Python LED_EFFECT_PRESETS，17 項）。 */
export const LED_EFFECT_PRESETS: LedEffectPresetDef[] = [
  { id: "turn_left", label: "← 左轉向", state: { gear: 4, uiSpeed: 30, indicatorLeft: 2 } },
  { id: "turn_right", label: "→ 右轉向", state: { gear: 4, uiSpeed: 30, indicatorRight: 2 } },
  {
    id: "hazard", label: "⚠ 雙閃",
    state: { gear: 4, uiSpeed: 30, hazardLightRequest: 1, indicatorLeft: 2, indicatorRight: 2 },
  },
  { id: "bsm_left", label: "BSM 左 L2", state: { gear: 4, uiSpeed: 50, blindSpotRearLeft: 2 } },
  { id: "bsm_right", label: "BSM 右 L2", state: { gear: 4, uiSpeed: 50, blindSpotRearRight: 2 } },
  {
    id: "bsm_left_l1", label: "BSM 左 L1橙",
    note: "屏幕側 L1 橙（255,165,0，§117⑥）；LED 側仍 FX_BSM_WARN 橙",
    state: { gear: 4, uiSpeed: 50, blindSpotRearLeft: 1 },
  },
  {
    id: "bsm_right_l1", label: "BSM 右 L1黃",
    note: "同左 L1：屏幕黃、LED 橙",
    state: { gear: 4, uiSpeed: 50, blindSpotRearRight: 1 },
  },
  {
    id: "bsm_strong_l", label: "BSM 左＋打燈",
    state: { gear: 4, uiSpeed: 50, blindSpotRearLeft: 2, indicatorLeft: 2 },
  },
  {
    id: "welcome", label: "迎賓(未接)",
    note: "FX_WELCOME 喺 LedLink.cpp 只有 kPresets 定義，全 repo 冇觸發者 ⇒ 粒掣淨係設車況，韌體唔會播",
    state: { gear: 1, uiSpeed: 0, displayOn: 1 },
  },
  { id: "charge_flow", label: "充電流水", state: { gear: 1, uiSpeed: 0, chargeStatus: 2, uSOE: 60 } },
  {
    id: "aeb", label: "AEB(FCW2)",
    note: "韌體閘 fcwWarning==1||2 先播 FX_AEB（=3 唔喺條件內）——燈帶測試要用 2",
    state: { gear: 4, uiSpeed: 45, forwardCollisionWarning: 2 },
  },
  { id: "door_open", label: "開門", state: { gear: 1, uiSpeed: 0, doorStatusFL: 1 } },
  {
    id: "hard_brake", label: "急煞",
    note: "FX_HARD_BRAKE 食 300 ms 減速窗 ≥8 km/h ⇒ 自動行 uiSpeed 80→20 斜坡 0.5 s",
    state: { gear: 4, uiSpeed: 80, driverBrakeApply: 1, brakeLightStatus: 2 },
    ramp: { field: "uiSpeed", to: 20, durS: 0.5 },
  },
  {
    id: "ap_cruise", label: "AP 巡航",
    note: "apEngaged 閘 = autopilotState 3..5；舊值 2 係 ACC 灰環，永遠唔播 FX_AP_CRUISE",
    state: { gear: 4, uiSpeed: 70, autopilotState: 4, accState: 1 },
  },
  {
    id: "ap_weak", label: "AP 扶手提醒",
    state: { gear: 4, uiSpeed: 60, autopilotState: 3, autopilotHandsOnState: 3 },
  },
  { id: "ap_exit", label: "AP 退出", state: { gear: 4, uiSpeed: 60, autopilotState: 8 } },
  { id: "off", label: "全部熄", state: { gear: 1, uiSpeed: 0 } },
];

export function findGuiPreset(id: string): PresetDef | undefined {
  return GUI_PRESETS.find((p) => p.id === id);
}

export function findLedPreset(id: string): LedEffectPresetDef | undefined {
  return LED_EFFECT_PRESETS.find((p) => p.id === id);
}
