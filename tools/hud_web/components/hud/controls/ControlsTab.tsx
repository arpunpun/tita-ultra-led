// ControlsTab — 全 128 欄 raw76 手動編輯器 ＋ TPMS mux 注入設定。
//
// 紀律（WHY）：
//   · 欄清單一律由 boot.tables.table.list 嚟（parse 自韌體 RAW76_FIELDS），唔准前端手抄
//     bit／width —— 位表一改，呢版跟住變。
//   · 只訂閱 inject slice（state／tpms）＋ boot.tables：model／log 每 tick 換新 identity，
//     一掛落去 128 行就會隨 10 Hz 嗰條怪獸 loop 重畫。
//   · 每行獨立 React.memo ⇒ 拖一條 slider 只重畫嗰一行，其餘 127 行 skip。
//   · signed 欄（smoothBattCurrent／accelLongitudinal…）顯示二補數還原值（可負數），
//     寫入 store 就用負值 —— packFrame 落位時 `>>>0` mask 返正確位，前端唔使特判。
import { memo, useCallback, useMemo, useState, type ReactNode } from "react";
import { RotateCcw, Search, TriangleAlert } from "lucide-react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import {
  Select, SelectContent, SelectItem, SelectTrigger, SelectValue,
} from "@/components/ui/select";
import { Slider } from "@/components/ui/slider";
import { Switch } from "@/components/ui/switch";
import type { FieldDef } from "@/lib/hud/fw/fields";
import {
  GEAR_NAME, PSI_PER_BAR, TPMS_BAR_PER_RAW, TPMS_RAW_MAX, TPMS_WHEELS,
  cloneTpmsConfig, defaultState,
} from "@/lib/hud/raw76/defaults";
import { store, useHud } from "@/lib/hud/store";
import type { TpmsConfig } from "@/lib/hud/types";
import { cn } from "@/lib/utils";

// ---------------------------------------------------------------- 欄位規格

interface FieldSpec {
  /** 有 options ＝ 呢欄當 enum 用 Select 編輯（唔喺表內嘅 raw 會自動補「raw N」項）。 */
  options?: { v: number; label: string }[];
  min?: number;
  max?: number;
  /** 32-bit 大數（timeStamp／odometer…）唔出 slider —— 拖一條 0..4G 冇意義。 */
  huge?: boolean;
  /** 唯讀人類標註（顯示喺控件右邊；唔影響寫入值）。 */
  readout?: (raw: number) => string;
}

const nums = (n: number): { v: number; label: string }[] =>
  Array.from({ length: n }, (_, i) => ({ v: i, label: String(i) }));

const rgb565 = (raw: number): string => {
  const r = (((raw >> 11) & 0x1f) * 255 + 15) / 31;
  const g = (((raw >> 5) & 0x3f) * 255 + 63) / 63;
  const b = ((raw & 0x1f) * 255 + 15) / 31;
  return `RGB(${Math.round(r)},${Math.round(g)},${Math.round(b)})`;
};

const milesToKm = (raw: number): number => Math.floor((raw * 1609344 + 500000) / 1000000);

const tpmsBar = (raw: number): number | null =>
  raw >= 1 && raw <= TPMS_RAW_MAX ? raw * TPMS_BAR_PER_RAW : null;

const SPECS: Record<string, FieldSpec> = {
  // —— 協議／時間 ——
  protocolVer: { readout: (r) => `v${r}` },
  messageType: { options: nums(4).map((o) => ({ v: o.v, label: `${o.v}（raw）` })) },
  mapRegion: { readout: (r) => `region ${r}` },
  // ⚠ raw76 距離單位係「同車速同一支旗」：1 ⇒ uiSpeed raw 本身係英里，
  // 韌體 milesToKm 轉換（Raw76Codec uiSpeed 段），唔係只換顯示。
  distanceUnits: {
    options: [
      { v: 0, label: "0 KM/H（uiSpeed raw = km/h）" },
      { v: 1, label: "1 MPH（⚠ uiSpeed raw 係英里）" },
    ],
  },
  // drivetrainType 影響功率條分母（apply.ts）：0 單電機 108 kW、1 雙電機 135 kW。
  drivetrainType: {
    options: [
      { v: 0, label: "0 單電機（功率條 108 kW）" },
      { v: 1, label: "1 雙電機（功率條 135 kW）" },
    ],
  },
  timeStamp: {
    huge: true,
    readout: (r) => (r > 0 ? `${new Date(r * 1000).toLocaleString()}（Unix ${r}）` : "未設（0）"),
  },

  // —— 車速／檔位／舵角 ——
  gear: {
    options: [
      { v: 1, label: "1 P 駐車" },
      { v: 2, label: "2 R 倒車" },
      { v: 3, label: "3 N 空檔" },
      { v: 4, label: "4 D 前進" },
    ],
    readout: (r) => `解碼 → ${GEAR_NAME[r] ?? "P（0/5/6/7 無效＝落 P）"}`,
  },
  // pedalMap ≥3 ⇒ 韌體 clamp 去 0（Car.driveMode = (pedalMap<=2) ? pedalMap : 0）。
  pedalMap: {
    options: [
      { v: 0, label: "0 冷靜 CHILL" },
      { v: 1, label: "1 標準 SPORT" },
      { v: 2, label: "2 運動 PERFORMANCE" },
    ],
    readout: (r) => (r <= 2 ? "" : "≥3 韌體 clamp 去 0"),
  },
  // ⚠ 9-bit 車速 [0|510]，511=SNA（保留舊值）；distanceUnits=1 時 raw 係英里。
  uiSpeed: {
    max: 511,
    readout: (r) => (r <= 510 ? `${r}（distanceUnits=1 時 raw 係英里）` : "511 = SNA 保留舊值"),
  },
  // 14-bit、0.1°/tic、中心 8192（Raw76Codec：raw−8192 後 /10 出「度」）。
  steeringAngle: {
    readout: (r) => `±${((r - 8192) / 10).toFixed(1)} °（中心 8192）`,
  },
  vehicleHeading: { readout: (r) => (r <= 359 ? `${r}°（0 北 / 90 東）` : "越界") },
  speedTestResult: {},

  // —— 油門／煞車／HOLD ——
  // 盲點（2026-10-10）：brakeLightStatus 含動能回收亮燈，UI 煞車燈要綁呢支，
  // 唔係 driverBrakeApply（後者只計實體踏板）。
  brakeLightStatus: {
    options: [
      { v: 0, label: "0 熄" },
      { v: 1, label: "1 著（含 Regen 減速亮燈）" },
      { v: 2, label: "2（raw）" },
      { v: 3, label: "3（raw）" },
    ],
  },
  accelPedalPos: { readout: (r) => `${r}/255 raw（物理刻度未定案）` },
  brakePark: {
    options: [
      { v: 0, label: "0 放" },
      { v: 1, label: "1 手煞落（韌體 ==1 先當真）" },
      { v: 2, label: "2（韌體唔當真）" },
    ],
  },
  brakeTemp: { readout: (r) => `${r - 40} °C（raw−40）` },

  // —— 方向燈／雙閃／盲區 ——
  // indicator 2-bit：2 先係「燈亮階段」，1 係硬件閃爍嘅暗階段（韌體只食 ==2）。
  indicatorLeft: {
    options: [
      { v: 0, label: "0 熄" },
      { v: 1, label: "1 暗階段（唔當亮）" },
      { v: 2, label: "2 亮階段（燈亮）" },
      { v: 3, label: "3 SNA" },
    ],
  },
  indicatorRight: {
    options: [
      { v: 0, label: "0 熄" },
      { v: 1, label: "1 暗階段（唔當亮）" },
      { v: 2, label: "2 亮階段（燈亮）" },
      { v: 3, label: "3 SNA" },
    ],
  },
  // 4-bit 原因碼；1..8 有效（0 NONE／1 BUTTON／2 LOCK／3 UNLOCK／4 MISLOCK／
  // 5 CRASH／6 CAR_ALARM／7 DAS／8 UDS），>8 韌體唔當雙閃。
  hazardLightRequest: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1 BUTTON" },
      { v: 2, label: "2 LOCK" },
      { v: 3, label: "3 UNLOCK" },
      { v: 4, label: "4 MISLOCK" },
      { v: 5, label: "5 CRASH" },
      { v: 6, label: "6 CAR_ALARM" },
      { v: 7, label: "7 DAS" },
      { v: 8, label: "8 UDS" },
    ],
  },
  blindSpotRearLeft: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1 LEVEL_1" },
      { v: 2, label: "2 LEVEL_2" },
      { v: 3, label: "3 SNA" },
    ],
  },
  blindSpotRearRight: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1 LEVEL_1" },
      { v: 2, label: "2 LEVEL_2" },
      { v: 3, label: "3 SNA" },
    ],
  },

  // —— 車燈 ——
  // ⚠ lightingState==4 係唯一會令韌體 isLowBeam（＝車燈著）嘅值。
  lightingState: {
    options: [
      { v: 0, label: "0 熄" },
      { v: 4, label: "4 低燈（唯一觸發 isLowBeam）" },
    ],
    readout: (r) => (r === 4 ? "⇒ 車燈著（LED 氛圍色 gate）" : "4 先係低燈"),
  },
  lightSwitch: {
    options: [{ v: 0, label: "0 熄" }],
  },
  highBeamStatus: {
    options: [
      { v: 0, label: "0 熄" },
      { v: 1, label: "1 遠光著" },
    ],
  },
  highBeamRequest: {
    options: [
      { v: 0, label: "0 無請求" },
      { v: 1, label: "1 請求遠光" },
    ],
  },
  ambientLightColor: {
    readout: (r) => (r === 0xffff ? "0xFFFF（未接 ⇒ 鏡像當白）" : `${rgb565(r)}（RGB565）`),
  },

  // —— 車機顯示 ——
  displayBrightness: { min: 0, max: 127, readout: (r) => `${Math.round((r * 100) / 127)} %（韌體 /127）` },
  activeTouchPoints: {},

  // —— AP ——
  // DAS_autopilotState：3/4/5 = ACTIVE（engaged）；2 = ACC 灰環；8/9 = ABORTING/ABORTED
  // 退出警報；14 = FAULT（DBC 原值）。6/7/10.. 保留 raw。
  autopilotState: {
    options: [
      { v: 0, label: "0 關" },
      { v: 1, label: "1 待命" },
      { v: 2, label: "2 ACC 巡航（灰環）" },
      { v: 3, label: "3 ACTIVE engaged" },
      { v: 4, label: "4 ACTIVE 變體 4" },
      { v: 5, label: "5 ACTIVE 變體 5" },
      { v: 8, label: "8 ABORTING 退出警報" },
      { v: 9, label: "9 ABORTED 退出警報" },
      { v: 14, label: "14 FAULT（DBC）" },
    ],
    readout: (r) => (r >= 3 && r <= 5 ? "engaged（LED AP_CRUISE 閘）" : r === 8 || r === 9 ? "退出警報（LED AP_EXIT）" : ""),
  },
  // hands-on 警示集 {3,4,5}（3 視覺／4 CHIME_1／5 CHIME_2 最終警告）；
  // 2 係早期提示階段，韌體唔當警示。
  autopilotHandsOnState: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1（raw）" },
      { v: 2, label: "2 早期提示（唔算警示）" },
      { v: 3, label: "3 REQD_VISUAL 提醒" },
      { v: 4, label: "4 CHIME_1" },
      { v: 5, label: "5 CHIME_2 最終警告" },
    ],
    readout: (r) => (r >= 3 && r <= 5 ? "⇒ 藍閃圈警示" : ""),
  },
  // 牌面顯示值 = fused × 5 km/h（fused==0 ⇒ 冇牌面）。
  fusedSpeedLimit: { min: 0, max: 31, readout: (r) => (r > 0 ? `牌面 ${r * 5} km/h` : "冇牌面") },

  // —— 警報 ——
  // ⚠ 韌體 LED 只播 fcw==1||2（FX_AEB）；==3 屏幕背景變紅但燈帶唔食。
  forwardCollisionWarning: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1 低（LED 播 FX_AEB）" },
      { v: 2, label: "2 中（LED 播 FX_AEB）" },
      { v: 3, label: "3 高（LED 唔食）" },
    ],
  },
  laneDepartureWarning: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1 警告 L1" },
      { v: 2, label: "2 警告 L2" },
    ],
  },
  sideCollisionAvoid: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1 L1" },
      { v: 2, label: "2 L2" },
      { v: 3, label: "3 SNA" },
    ],
  },
  sideCollisionWarning: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1 L1" },
      { v: 2, label: "2 L2" },
      { v: 3, label: "3 SNA" },
    ],
  },
  // 交通燈：0 無／1 紅／2 綠；距離 254/255=SNA（保留舊值，唔閃爍）。
  tcControlLightState: {
    options: [
      { v: 0, label: "0 無號誌" },
      { v: 1, label: "1 紅燈" },
      { v: 2, label: "2 綠燈" },
    ],
  },
  tcControlDistance: {
    min: 0,
    max: 255,
    readout: (r) => (r < 254 ? `${r} m` : `${r} = SNA 保留舊值`),
  },

  // —— 電池／充電／續航 ——
  battVoltage: { readout: (r) => `${(r / 100).toFixed(1)} V（/100）` },
  smoothBattCurrent: { readout: (r) => `${(r / 10).toFixed(1)} A（/10，正=驅動）` },
  // uiRange raw 係英里；0/1023 = SNA（保留舊值）。
  uiRange: {
    readout: (r) => (r > 0 && r !== 1023 ? `${r} mi ≙ ${milesToKm(r)} km` : "0/1023 = SNA 保留舊值"),
  },
  // uSOE 7-bit，唯一權威格 1..100；0／>100 都係 SNA（保留舊值）。
  uSOE: {
    min: 0,
    max: 127,
    readout: (r) => (r >= 1 && r <= 100 ? `${r} %` : "唔喺 1..100 ⇒ 保留舊值"),
  },
  isHeatingBattery: {},
  // chargeStatus 0 無／1 準備／2..5 充電中變體；>5 韌體當 0xFF 未知。
  chargeStatus: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1 準備中" },
      { v: 2, label: "2 充電中" },
      { v: 3, label: "3 充電中（變體 3）" },
      { v: 4, label: "4 充電中（變體 4）" },
      { v: 5, label: "5 充電中（變體 5）" },
    ],
    readout: (r) => (r >= 2 ? "⇒ isChargingNow" : r > 5 ? ">5 ⇒ 0xFF 未知" : ""),
  },
  // ⚠ 欄名歷史誤名：單位係「分鐘」唔係鐘頭；SOC>90% 涓流時輸出 0。
  chargeHoursRemaining: {
    readout: (r) => `${r} 分鐘${r === 0 ? "（SOC>90% 涓流時輸出 0）" : ""}`,
  },

  // —— TPMS（原始欄；實送時每幀由下面 TPMS 設定 mux 覆寫）——
  TPMSLocation: {
    options: [
      { v: 0, label: "0 FL" },
      { v: 1, label: "1 FR" },
      { v: 2, label: "2 RL" },
      { v: 3, label: "3 RR" },
    ],
    readout: (r) => TPMS_WHEELS[r] ?? "越界（>3 ⇒ 韌體唔收）",
  },
  tpmsPressure: {
    min: 0,
    max: 255,
    readout: (r) => {
      const bar = tpmsBar(r);
      return bar === null
        ? "無效（0 或 ≥200 ⇒ 韌體 raw>0&&<200 守門丟幀）"
        : `${bar.toFixed(3)} bar / ${(bar * PSI_PER_BAR).toFixed(1)} PSI`;
    },
  },

  // —— 溫度／功率 ——
  // tempIdx 多工器：0 車內 raw/10−40 °C、1 車外 raw/2−40 °C、2/3 高壓電池、6 壓縮機。
  tempIdx: {
    options: [
      { v: 0, label: "0 車內（raw/10−40 °C）" },
      { v: 1, label: "1 車外（raw/2−40 °C）" },
      { v: 2, label: "2 高壓電池" },
      { v: 3, label: "3 高壓電池（變體）" },
      { v: 6, label: "6 壓縮機" },
    ],
  },
  temperature: {
    readout: (r) =>
      r === 0 || r === 2047
        ? "SNA 保留舊值"
        : `raw ${r}（0⇒車內 /10−40 °C、1⇒車外 /2−40 °C）`,
  },
  accelLongitudinal: { readout: (r) => `${(r / 30).toFixed(2)} G（÷30）` },
  accelLateral: { readout: (r) => `${(r / 30).toFixed(2)} G（÷30）` },
  frontPower: { readout: (r) => `${r - 1024} kW（raw−1024，盲點公式）` },
  rearPower: { readout: (r) => `${r - 1024} kW（raw−1024，盲點公式）` },
  frontTorque: { readout: (r) => `${r - 4096} Nm（raw−4096，盲點公式）` },
  rearTorque: { readout: (r) => `${r - 4096} Nm（raw−4096，盲點公式）` },
  frontStatorTemp: {},
  rearStatorTemp: {},

  // —— 裏程／累計 ——
  // ⚠ 欄名 kwh* 係誤名：單位係 Wh（÷1000 ＝ kWh）。
  kwhChargeTotal: { huge: true, readout: (r) => `${r} Wh ≙ ${(r / 1000).toFixed(1)} kWh` },
  kwhDischargeTotal: { huge: true, readout: (r) => `${r} Wh ≙ ${(r / 1000).toFixed(1)} kWh` },
  odometer: { huge: true, readout: (r) => `${r} km（32-bit）` },

  // —— 其他狀態 ——
  trackModeState: { options: [{ v: 0, label: "0 關" }] },
  sentryModeState: {
    options: [
      { v: 0, label: "0 關閉／行車中" },
      { v: 1, label: "1 哨兵武裝待命" },
    ],
  },
  simpleLockStatus: {
    options: [
      { v: 0, label: "0 無" },
      { v: 1, label: "1 駐車上鎖" },
      { v: 2, label: "2 行車自動落鎖" },
    ],
  },
};

// ---------------------------------------------------------------- 分區

interface SectionDef {
  title: string;
  names: string[];
}

const SECTIONS: SectionDef[] = [
  { title: "協議／時間", names: ["protocolVer", "messageType", "isFastFrame", "timeStamp", "mapRegion", "distanceUnits", "drivetrainType", "tpmsTypeAuto", "rightHandDrive", "exteriorColor"] },
  { title: "車速／檔位／舵角", names: ["gear", "pedalMap", "uiSpeed", "steeringAngle", "vehicleHeading", "speedTestResult"] },
  { title: "油門／煞車／HOLD", names: ["accelPedalPos", "driverBrakeApply", "brakePark", "vehicleHoldTelltaleOn", "brakeLightStatus", "brakeTemp", "tractionControlMode", "vdcTelltaleFlash", "vdcTelltaleOn", "tcTelltaleFlash", "tcTelltaleOn", "telltaleLimRegen"] },
  { title: "方向燈／雙閃／盲區", names: ["indicatorLeft", "indicatorRight", "hazardLightRequest", "blindSpotRearLeft", "blindSpotRearRight"] },
  { title: "車門／艙蓋／安全帶", names: ["doorStatusFL", "doorStatusFR", "doorStatusRL", "doorStatusRR", "doorStatusFrunk", "doorStatusTrunk", "driverUnbuckled", "passengerUnbuckled", "rearLeftUnbuckled", "rearCenterUnbuckled", "rearRightUnbuckled"] },
  { title: "車燈", names: ["lightingState", "lightSwitch", "highBeamRequest", "autoHighBeamEnabled", "highBeamStatus", "frontFogStatus", "rearFogStatus", "courtesyLightRequest"] },
  { title: "車機顯示／氛圍", names: ["displayOn", "isSunUp", "isDarkMode", "displayBrightness", "activeTouchPoints", "ambientLightEquipped", "ambientLightColor"] },
  { title: "AP／駕駛輔助", names: ["autopilotState", "autopilotHandsOnState", "accState", "autoparkReady", "fusedSpeedLimit"] },
  { title: "警報（FCW／LDW／交通燈）", names: ["forwardCollisionWarning", "laneDepartureWarning", "sideCollisionAvoid", "sideCollisionInhibit", "sideCollisionWarning", "tcControlLightState", "tcControlDistance"] },
  { title: "電池／充電／續航", names: ["battVoltage", "smoothBattCurrent", "uiRange", "uSOE", "isHeatingBattery", "chargeStatus", "chargeHoursRemaining"] },
  { title: "TPMS（原始欄）", names: ["TPMSLocation", "tpmsPressure", "tpmsSoftWarning", "tpmsHardWarning", "tpmsTellTale"] },
  { title: "溫度／功率", names: ["tempIdx", "temperature", "accelLongitudinal", "accelLateral", "frontPower", "frontTorque", "frontStatorTemp", "rearPower", "rearTorque", "rearStatorTemp"] },
  { title: "裏程／累計", names: ["odometer", "kwhChargeTotal", "kwhDischargeTotal"] },
  { title: "其他狀態（防盜／按鍵／位置）", names: ["sentryModeState", "simpleLockStatus", "trackModeState", "hornSwitchPressed", "locatedAtHome", "locatedAtWork", "locatedAtFavorite", "hvacReqKeepClimateOn", "swcLeftButton", "swcleftScroll", "swcRightButton", "swcRightScroll"] },
];

const FALLBACK_TITLE = "其他（保留位／未分類）";
const SECTION_ORDER = [...SECTIONS.map((s) => s.title), FALLBACK_TITLE];
const SECTION_OF = new Map<string, string>();
for (const s of SECTIONS) for (const n of s.names) SECTION_OF.set(n, s.title);

// ---------------------------------------------------------------- 小控件

/** 二補數還原（顯示用；寫入用負值，pack 時再 mask）。 */
function normSigned(v: number, width: number): number {
  const p = 2 ** width;
  return v >= p / 2 && v < p ? v - p : v;
}

function RawInput({
  value, min, max, onCommit, wide,
}: {
  value: number; min: number; max: number; onCommit: (v: number) => void; wide?: boolean;
}) {
  const [draft, setDraft] = useState<string | null>(null);
  const commit = (text: string): void => {
    const t = text.trim();
    if (t === "" || t === "-") return;
    const n = Number(t);
    if (!Number.isFinite(n)) return;
    const v = Math.round(n);
    if (v < min || v > max) return;
    if (v !== value) onCommit(v);
    setDraft(null); // 收返 store 值做正規顯示（例如 12.7 → 13）
  };
  return (
    <Input
      type="number"
      inputMode="numeric"
      min={min}
      max={max}
      step={1}
      value={draft ?? String(value)}
      onChange={(e) => { setDraft(e.target.value); commit(e.target.value); }}
      onBlur={() => setDraft(null)}
      onKeyDown={(e) => { if (e.key === "Enter") e.currentTarget.blur(); }}
      className={cn("h-7 shrink-0 px-1.5 font-mono text-[11px] tabular-nums", wide ? "w-[112px]" : "w-[72px]")}
    />
  );
}

function EnumSelect({
  value, options, onCommit,
}: {
  value: number; options: { v: number; label: string }[]; onCommit: (v: number) => void;
}) {
  // 值唔喺 curated 表內（例如 autopilotState=6）⇒ 補一個項，保留 raw 顯示，
  // 唔可以靜靜咁彈返 0（除錯工具最忌食咗用戶嘅值）。
  const opts = options.some((o) => o.v === value)
    ? options
    : [{ v: value, label: `raw ${value}（未定義）` }, ...options];
  return (
    <Select value={String(value)} onValueChange={(v) => onCommit(Number(v))}>
      <SelectTrigger size="sm" className="h-7 w-full max-w-[300px] font-mono text-[11px]">
        <SelectValue />
      </SelectTrigger>
      <SelectContent>
        {opts.map((o) => (
          <SelectItem key={o.v} value={String(o.v)} className="font-mono text-[11px]">
            {o.label}
          </SelectItem>
        ))}
      </SelectContent>
    </Select>
  );
}

function NumberControl({
  def, value, onEdit,
}: {
  def: FieldDef; value: number; onEdit: (name: string, v: number) => void;
}) {
  const spec = SPECS[def.name];
  const p = 2 ** def.width;
  const lo = spec?.min ?? (def.signed ? -(p / 2) : 0);
  const hi = spec?.max ?? (def.signed ? p / 2 - 1 : p - 1);
  const shown = def.signed ? normSigned(value, def.width) : value;
  const commit = (v: number) => onEdit(def.name, v);
  const readout = spec?.readout?.(shown);
  const input = <RawInput value={shown} min={lo} max={hi} onCommit={commit} wide={def.width > 16 || spec?.huge} />;

  if (def.width > 16 || spec?.huge) {
    return (
      <div className="flex items-center gap-2">
        {input}
        {readout && <span className="truncate font-mono text-[10px] text-[#8b98a5]">{readout}</span>}
      </div>
    );
  }
  return (
    <div className="flex items-center gap-2">
      <Slider
        min={lo}
        max={hi}
        step={1}
        value={[shown]}
        onValueChange={(vals) => commit(vals[0] ?? shown)}
        className="min-w-[96px] flex-1"
      />
      {input}
      {readout && (
        <span className="hidden max-w-[240px] truncate font-mono text-[10px] text-[#8b98a5] xl:inline">
          {readout}
        </span>
      )}
    </div>
  );
}

// ---------------------------------------------------------------- 一行

interface RowProps {
  def: FieldDef;
  value: number;
  aux?: number;
  onEdit: (name: string, v: number) => void;
}

const FieldRow = memo(function FieldRow({ def, value, aux, onEdit }: RowProps) {
  const spec = SPECS[def.name];
  let control: ReactNode;
  if (def.width === 1 && !spec?.options) {
    control = (
      <Switch
        size="sm"
        checked={value !== 0}
        onCheckedChange={(checked) => onEdit(def.name, checked ? 1 : 0)}
      />
    );
  } else if (spec?.options) {
    control = <EnumSelect value={value} options={spec.options} onCommit={(v) => onEdit(def.name, v)} />;
  } else {
    control = <NumberControl def={def} value={value} onEdit={onEdit} />;
  }
  return (
    <div className="grid grid-cols-[200px_minmax(0,1fr)] items-center gap-2 px-2 py-1 hover:bg-[#11161d]">
      <div className="min-w-0">
        <div className="truncate font-mono text-xs text-[#e6edf3]" title={def.name}>
          {def.name}
          {def.name === "temperature" && aux !== undefined && (
            <span className="ml-1 text-[10px] text-[#fbbf24]" title="tempIdx 多工器">
              idx={aux}
            </span>
          )}
        </div>
        <div className="font-mono text-[10px] text-[#5c6975]">
          {def.width}u@{def.bit}
          {def.signed ? " signed" : ""}
        </div>
      </div>
      {control}
    </div>
  );
});

// ---------------------------------------------------------------- TPMS 設定

const TpmsPanel = memo(function TpmsPanel({ tpms }: { tpms: TpmsConfig }) {
  const patch = useCallback((fn: (c: TpmsConfig) => void) => {
    const c = cloneTpmsConfig(tpms);
    fn(c);
    store.setTpms(c);
  }, [tpms]);

  return (
    <section className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
      <header className="mb-2 flex flex-wrap items-center justify-between gap-2">
        <h3 className="text-[11px] uppercase tracking-wider text-[#7d8a99]">TPMS 設定（mux 注入）</h3>
        <label className="flex items-center gap-2 text-[11px] text-[#e6edf3]">
          模擬 TPMS 發送
          <Switch size="sm" checked={tpms.enabled} onCheckedChange={(c) => patch((cfg) => { cfg.enabled = c; })} />
        </label>
      </header>

      <p className="mb-2 text-[10px] leading-relaxed text-[#8b98a5]">
        協議每幀只報一輪（mux，location 0=FL/1=FR/2=RL/3=RR），10 Hz 下 0.4 s 一轉。
        raw ×0.025 bar；韌體守門 0&lt;raw&lt;200（=4.975 bar），raw=0 ⇒「無數據」。
      </p>
      {!tpms.enabled && (
        <p className="mb-2 flex items-center gap-1 text-[10px] text-[#fbbf24]">
          <TriangleAlert className="size-3" />
          熄咗 ⇒ mux 每幀寫 0 ⇒ 韌體丟幀，car 端維持「無數據」（保留舊 TPMS）。
        </p>
      )}

      <div className="space-y-1.5">
        {TPMS_WHEELS.map((wheel, i) => {
          const raw = tpms.pressure[i] ?? 0;
          const bar = tpmsBar(raw);
          return (
            <div key={wheel} className="grid grid-cols-[36px_minmax(0,1fr)_72px_170px_150px] items-center gap-2">
              <span className="font-mono text-xs text-[#e6edf3]">{wheel}</span>
              <Slider
                min={0}
                max={255}
                step={1}
                value={[raw]}
                onValueChange={(vals) => patch((c) => { c.pressure[i] = vals[0] ?? raw; })}
              />
              <RawInput
                value={raw}
                min={0}
                max={255}
                onCommit={(v) => patch((c) => { c.pressure[i] = v; })}
              />
              <span className={cn("truncate font-mono text-[10px]", bar === null ? "text-[#f87171]" : "text-[#8b98a5]")}>
                {bar === null
                  ? "無效（0 或 ≥200）"
                  : `${bar.toFixed(3)} bar / ${(bar * PSI_PER_BAR).toFixed(1)} PSI`}
              </span>
              <span className="flex items-center gap-3">
                <label className="flex items-center gap-1 text-[10px] text-[#8b98a5]">
                  軟警報
                  <Switch size="sm" checked={tpms.soft[i] ?? false}
                    onCheckedChange={(c) => patch((cfg) => { cfg.soft[i] = c; })} />
                </label>
                <label className="flex items-center gap-1 text-[10px] text-[#8b98a5]">
                  硬警報
                  <Switch size="sm" checked={tpms.hard[i] ?? false}
                    onCheckedChange={(c) => patch((cfg) => { cfg.hard[i] = c; })} />
                </label>
              </span>
            </div>
          );
        })}
      </div>
      <p className="mt-2 text-[10px] text-[#8b98a5]">
        提示：soft/hard bit 同級別次序未定案（韌體只用 soft OR hard 入渲染）；警告燈另有原始欄 tpmsTellTale。
      </p>
    </section>
  );
});

// ---------------------------------------------------------------- 主體

export default function ControlsTab() {
  const tables = useHud((s) => s.boot.tables);
  const state = useHud((s) => s.inject.state);
  const tpms = useHud((s) => s.inject.tpms);
  const [query, setQuery] = useState("");

  const onEdit = useCallback((name: string, v: number) => {
    store.editField(name, v);
  }, []);

  const groups = useMemo(() => {
    if (!tables) return [];
    const needle = query.trim().toLowerCase();
    const byTitle = new Map<string, FieldDef[]>(SECTION_ORDER.map((t): [string, FieldDef[]] => [t, []]));
    for (const def of tables.table.list) {
      if (needle && !def.name.toLowerCase().includes(needle)) continue;
      const title = SECTION_OF.get(def.name) ?? FALLBACK_TITLE;
      byTitle.get(title)?.push(def);
    }
    return SECTION_ORDER
      .map((title) => ({ title, rows: byTitle.get(title) ?? [] }))
      .filter((g) => g.rows.length > 0);
  }, [tables, query]);

  const total = tables?.table.list.length ?? 0;
  const visible = useMemo(() => groups.reduce((n, g) => n + g.rows.length, 0), [groups]);

  if (!tables) {
    return (
      <div className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-6 text-center text-sm text-[#8b98a5]">
        韌體位表未載入 —— 等 boot 完成（或 boot 失敗，睇「連線」狀態）。
      </div>
    );
  }

  return (
    <div className="space-y-3">
      <section className="flex flex-wrap items-center gap-2 rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
        <div className="relative">
          <Search className="pointer-events-none absolute left-2 top-1/2 size-3.5 -translate-y-1/2 text-[#5c6975]" />
          <Input
            value={query}
            onChange={(e) => setQuery(e.target.value)}
            placeholder="過濾欄名（例如 tpms / door / ap）"
            className="h-8 w-[260px] pl-7 font-mono text-xs"
          />
        </div>
        <span className="font-mono text-xs tabular-nums text-[#8b98a5]">
          顯示 {visible}／{total} 欄
        </span>
        <div className="ml-auto flex items-center gap-2">
          <span className="hidden text-[10px] text-[#5c6975] xl:inline">
            ⚠ 蓋回 DEFAULTS：SOC 95%／續航 380 mi／odometer 12345
          </span>
          <Button
            variant="outline"
            size="sm"
            className="h-7 border-[#1c2530] bg-transparent text-[11px] text-[#e6edf3] hover:bg-[#161d26]"
            onClick={() => store.replaceState(defaultState())}
          >
            <RotateCcw className="mr-1 size-3" />
            載入 DEFAULTS
          </Button>
        </div>
        {tables.errors.length > 0 && (
          <p className="flex w-full items-center gap-1 text-[10px] text-[#fbbf24]">
            <TriangleAlert className="size-3" />
            位表對齊閘 {tables.errors.length} 條唔過：{tables.errors[0]}
          </p>
        )}
      </section>

      <TpmsPanel tpms={tpms} />

      {groups.map((g) => (
        <section key={g.title} className="overflow-hidden rounded-lg border border-[#1c2530] bg-[#0d1117]/90">
          <header className="flex items-center justify-between border-b border-[#1c2530] px-3 py-2">
            <h3 className="text-[11px] uppercase tracking-wider text-[#7d8a99]">{g.title}</h3>
            <span className="font-mono text-[10px] tabular-nums text-[#5c6975]">{g.rows.length} 欄</span>
          </header>
          <div className="divide-y divide-[#141b23]">
            {g.rows.map((def) => (
              <FieldRow
                key={def.name}
                def={def}
                value={state[def.name] ?? 0}
                aux={def.name === "temperature" ? state.tempIdx ?? 0 : undefined}
                onEdit={onEdit}
              />
            ))}
          </div>
        </section>
      ))}

      {groups.length === 0 && (
        <p className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-4 text-center text-xs text-[#8b98a5]">
          冇欄名夾「{query}」。
        </p>
      )}
    </div>
  );
}
