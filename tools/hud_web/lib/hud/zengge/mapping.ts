// LED 信號映射引擎 — 移植 src/LedLink.cpp `ledLinkMapSignals()`（＋`ledLinkBegin` 開機 3B 23、
// LED_READY keepalive ping）。本工具唔連 BLE 燈帶，本引擎係**韌體應送幀嘅參考鏡**：
// 車況（PanelModel）＋單調時鐘 → 一串 Zengge 幀 ＋ 人類可讀原因。調試頁可以拎鏡像幀
// 同實車行為（熄燈／燈色停滯）對帳。
//
// ⚠ 對齊要點（照抄，唔好「改良」）：
//   · 取樣先於 ready／節流：煞車環 s_hist[8]，每 ≥100 ms 記一點（t==0 = 空）
//   · 100 ms 評估節流（`now - lastEvalMs < 100` skip）
//   · decelSince(win)：窗內最舊樣本 − 現速（最舊 ≤ 現速 ⇒ 0）
//   · displayOn=false ⇒ 3B 24 熄燈（只喺 true→false 沿發一次）；bri = displayBrightness×100/127
//   · 亮度差 ≥8（或首發）且當前有色 ⇒ 用**新 bri** 重發當前色；STOP／未初始化唔重發
//   · 優先級（細數贏，p<best 先替換）：AEB 15 < HARD_BRAKE 20 < BSM_STRONG 45 <
//     BSM_WARN 50 < DOOR_OPEN 52 < TURN 55 < HAZARD 58 < AP_EXIT 64 < AP_WEAK 65 <
//     AP_CRUISE 70 = CHARGE_FLOW 70（同分「先考慮者」贏：AP_CRUISE 排前過 CHARGE_FLOW）
//   · 效果幀內建亮度固定 0x32（encodeEffectPreset 硬寫）；只有 SOLID 路徑用 bri
//   · isHeadlightOn ＋ 無效果 ⇒ 氛圍色 SOLID。⚠ 韌體 car.ambientLightColor 恆 0xFFFF
//     （TeslaSerial.h：raw76 有欄位但 ApplyTo 未寫入）⇒ 實況永遠 White；RGB565 公式照抄，
//     `ambientLightColor` 入參純為「若日後接通」預留。
//   · AEB 條款 (radarValid && radarDistanceM < 0.6 && gear=='R')：韌體 radarValid 恆 false
//     （608 bit 冇泊車測距欄）⇒ 此半句死碼；照抄留形。
//   · keepalive：LED_READY 期每 5 s 一條 HSV(0,0,0) 黑（ledLinkTick 排喺映射之前）
import type { PanelModel } from "../raw76/apply";
import {
  ZenggeEffect, ZENGGE_EFFECT_NAMES, ZENGGE_PRESETS,
  LED_COLORS, chargeLedColor,
  zenggeEncodeColor, zenggeEncodePowerOff, zenggeEncodePowerOn,
  zenggeEncodeStaticHsv, zenggeEncodeEffectPreset,
  type RGB,
} from "./encode";

// —— 韌體優先級表（供 UI 展示；數字 = 100 − 檔案內 prio 常數）——
export const LED_PRIORITY: { fx: number; prio: number; cond: string }[] = [
  { fx: ZenggeEffect.AEB,        prio: 15, cond: "fcw==1|2（或倒車雷達 <0.6m，韌體恆 false）" },
  { fx: ZenggeEffect.HARD_BRAKE, prio: 20, cond: "speed>3 &&（300ms 內減速 ≥8 或 braked 且 1200ms 減速 ≥3）" },
  { fx: ZenggeEffect.BSM_STRONG, prio: 45, cond: "(盲區&&同向燈) || 盲區 level==2" },
  { fx: ZenggeEffect.BSM_WARN,   prio: 50, cond: "盲區 1|2" },
  { fx: ZenggeEffect.DOOR_OPEN,  prio: 52, cond: "任何門／前後艙開" },
  { fx: ZenggeEffect.TURN_LEFT,  prio: 55, cond: "isTurnLeft && !both" },
  { fx: ZenggeEffect.TURN_RIGHT, prio: 55, cond: "isTurnRight && !both" },
  { fx: ZenggeEffect.HAZARD,     prio: 58, cond: "hazard 1..8 || bothTurn" },
  { fx: ZenggeEffect.AP_EXIT,    prio: 64, cond: "apState 8|9" },
  { fx: ZenggeEffect.AP_WEAK,    prio: 65, cond: "apEngaged && apAttention" },
  { fx: ZenggeEffect.AP_CRUISE,  prio: 70, cond: "apEngaged（同 70 先於 CHARGE_FLOW）" },
  { fx: ZenggeEffect.CHARGE_FLOW, prio: 70, cond: "isChargingNow（色 = chargeColor(SOC)）" },
];

/** 引擎入參：PanelModel 內驅動燈效嘅欄位 ＋ 兩個「韌體恆定」可選欄。 */
export type LedCarInput = Pick<
  PanelModel,
  | "speed" | "gear"
  | "isTurnLeft" | "isTurnRight" | "turnLevelLeft" | "turnLevelRight"
  | "isHazardActive"
  | "blindSpotLeft" | "blindSpotRight" | "blindSpotLevelLeft" | "blindSpotLevelRight"
  | "doorFL" | "doorFR" | "doorRL" | "doorRR" | "doorFrunk" | "doorTrunk"
  | "driverBrake" | "fcwWarning"
  | "apEngaged" | "apAttention" | "apStateCode"
  | "batterySoc" | "isChargingNow" | "isHeadlightOn"
  | "displayOn" | "displayBrightness"
> & {
  radarValid?: boolean;        // 韌體恆 false（無寫入點）
  radarDistanceM?: number;     // 韌體預設 2.5
  ambientLightColor?: number;  // 韌體 car 恆 0xFFFF
};

export type LedTxKind = "effect" | "solid" | "stop" | "brightness" | "ping" | "power-on";

export interface LedTx {
  kind: LedTxKind;
  seq: number;
  frame: Uint8Array;
  hex: string;
  fx?: number;                 // kind=effect 時嘅 ZenggeEffect id
  fxName?: string;
  zone?: number;
  rgb?: RGB;                   // 幀實際載色（effect 取預設表／充電色覆寫）
  bri?: number;                // solid/brightness 有值；effect 幀內建 0x32
  reason: string;
}

interface HistSample { t: number; v: number }

export const SENT_SOLID = 0xfe;
export const SENT_STOP = 0xff;

/** 映射引擎現行狀態（UI 鏡像喺「穩定態冇新幀」時嘅唯一真相）。 */
export interface LedStanding {
  seq: number;
  /** fx 碼｜SENT_SOLID(0xfe)｜SENT_STOP(0xff)＝未定色或已熄。 */
  lastFx: number;
  lastZone: number;
  lastRgb: RGB;
  lastStripOn: boolean;
  lastBriSent: number;
}

function hexLine(frame: Uint8Array): string {
  return Array.from(frame, (b) => b.toString(16).padStart(2, "0").toUpperCase()).join(" ");
}

/** 鏡像韌體 car 嘅「恆定欄」預設。 */
const FIRMWARE_CONST = {
  radarValid: false,
  radarDistanceM: 2.5,
  ambientLightColor: 0xffff,
} as const;

export class LedMappingEngine {
  private seq = 0;
  private lastEvalMs = 0;
  private hist: HistSample[] = Array.from({ length: 8 }, () => ({ t: 0, v: 0 }));
  private histN = 0;

  private lastFx = 0xff;
  private lastZone = 0xff;
  private lastRgb: RGB = [0xff, 0xff, 0xff];
  private lastStripOn = true;   // 韌體 static 初值 = true
  private lastBriSent = 0xff;
  private lastPingMs = 0;

  /** 開機事件（鏡像 ledLinkBegin）：3B 23 開燈，bri 0x32。 */
  beginTx(): LedTx {
    const frame = zenggeEncodePowerOn(this.seq++, 0x32);
    return { kind: "power-on", seq: this.seq - 1, frame, hex: hexLine(frame), bri: 0x32, reason: "開機 3B 23 開燈" };
  }

  reset(): void {
    this.seq = 0;
    this.lastEvalMs = 0;
    this.hist = Array.from({ length: 8 }, () => ({ t: 0, v: 0 }));
    this.histN = 0;
    this.lastFx = 0xff;
    this.lastZone = 0xff;
    this.lastRgb = [0xff, 0xff, 0xff];
    this.lastStripOn = true;
    this.lastBriSent = 0xff;
    this.lastPingMs = 0;
  }

  /** 鏡像狀態（UI 側欄；seq=0 ⇒ 未送過任何幀）。 */
  snapshot(): LedStanding {
    return {
      seq: this.seq,
      lastFx: this.lastFx,
      lastZone: this.lastZone,
      lastRgb: [...this.lastRgb] as RGB,
      lastStripOn: this.lastStripOn,
      lastBriSent: this.lastBriSent,
    };
  }

  /** decelSince(win)：窗內最舊樣本 − 現速。 */
  private decelSince(now: number, curSpeed: number, windowMs: number): number {
    let oldest = -1;
    let oldestT = 0;
    for (let i = 0; i < 8; i++) {
      const sm = this.hist[i];
      if (sm.t === 0 || now - sm.t > windowMs) continue;
      if (oldestT === 0 || sm.t < oldestT) { oldestT = sm.t; oldest = sm.v; }
    }
    return oldest >= 0 && oldest > curSpeed ? oldest - curSpeed : 0;
  }

  /**
   * 推進一步（韌體 10 ms 週期呼叫；本工具 10 Hz 注入環呼叫已足夠）。
   * `ready=false` 鏡像「未連線 ⇒ 唔映射」（取樣照記，同韌體一致）。
   * `keepalive=false` 熄 LED_READY 每 5 s 嘅 HSV(0,0,0) ping。
   */
  tick(car: LedCarInput, nowMs: number, opts: { ready?: boolean; keepalive?: boolean } = {}): LedTx[] {
    const now = nowMs;
    const out: LedTx[] = [];

    // ① 煞車取樣（先於 ready／節流；s_histN%8 槽，uint8 環繞）
    if (this.histN === 0 || now - this.hist[this.histN % 8].t >= 100) {
      this.hist[this.histN % 8] = { t: now, v: car.speed };
      this.histN = (this.histN + 1) & 0xff;
    }

    if (!(opts.ready ?? true)) return out;

    // ② keepalive ping（ledLinkTick 喺映射之前）
    if ((opts.keepalive ?? true) && now - this.lastPingMs >= 5000) {
      this.lastPingMs = now;
      const frame = zenggeEncodeStaticHsv(this.seq++, 0, 0, 0, 0x32);
      out.push({
        kind: "ping", seq: this.seq - 1, frame, hex: hexLine(frame), bri: 0x32,
        reason: "keepalive（5s 黑色 ping，防燈帶休眠）",
      });
    }

    // ③ 100 ms 評估節流
    if (now - this.lastEvalMs < 100) return out;
    this.lastEvalMs = now;

    // ④ 開關燈＋光暗跟車機
    const stripOn = car.displayOn;
    const bri = stripOn ? Math.trunc((car.displayBrightness * 100) / 127) : 0;
    if (!stripOn) {
      if (this.lastStripOn) {
        const frame = zenggeEncodePowerOff(this.seq++);
        out.push({ kind: "stop", seq: this.seq - 1, frame, hex: hexLine(frame), reason: "displayOn=false → 3B 24 熄燈" });
        this.lastStripOn = false;
        this.lastBriSent = 0;
        this.lastFx = SENT_STOP;
        this.lastZone = 0 /* ZONE_FULL */;
        this.lastRgb = [0xff, 0xff, 0xff];
      }
      return out;
    }
    if (!this.lastStripOn) {
      this.lastBriSent = 0xff;
      this.lastFx = SENT_STOP;
    }
    this.lastStripOn = true;
    if (this.lastBriSent === 0xff || Math.abs(bri - this.lastBriSent) >= 8) {
      if (this.lastFx === SENT_SOLID || (this.lastFx !== SENT_STOP && this.lastFx !== 0xff)) {
        const [r, g, b] = this.lastRgb;
        const frame = zenggeEncodeColor(this.seq++, r, g, b, bri);
        out.push({
          kind: "brightness", seq: this.seq - 1, frame, hex: hexLine(frame),
          rgb: [r, g, b], bri,
          reason: `亮度 ${bri}（Δ≥8）→ 重發當前色`,
        });
      }
      this.lastBriSent = bri;
    }

    // ⑤ 決策樹（細 prio 贏；同分先考慮者贏）
    const anyDoor = car.doorFL || car.doorFR || car.doorRL || car.doorRR || car.doorFrunk || car.doorTrunk;
    const bothTurn = car.isTurnLeft && car.isTurnRight;
    const moving = car.speed > 3;
    const turnAnyL = car.turnLevelLeft === 1 || car.turnLevelLeft === 2;
    const turnAnyR = car.turnLevelRight === 1 || car.turnLevelRight === 2;
    const radarValid = car.radarValid ?? FIRMWARE_CONST.radarValid;
    const radarDistanceM = car.radarDistanceM ?? FIRMWARE_CONST.radarDistanceM;

    let bestFx: number = ZenggeEffect.OFF;
    let bestZone: number = 0; // ZONE_FULL
    let bestRgb: RGB | null = null;
    let bestPrio = 0xffff;
    const consider = (fx: number, zone: number, rgb: RGB, prio: number, cond: boolean) => {
      if (cond && prio < bestPrio) { bestFx = fx; bestZone = zone; bestRgb = rgb; bestPrio = prio; }
    };

    consider(ZenggeEffect.HARD_BRAKE, 0, LED_COLORS.Red, 100 - 80,
      moving && (this.decelSince(now, car.speed, 300) >= 8 ||
                 (car.driverBrake && this.decelSince(now, car.speed, 1200) >= 3)));
    consider(ZenggeEffect.AEB, 0, LED_COLORS.OrangeRed, 100 - 85,
      car.fcwWarning === 1 || car.fcwWarning === 2 ||
      (radarValid && radarDistanceM < 0.6 && car.gear === "R"));
    consider(ZenggeEffect.AP_WEAK, 0, LED_COLORS.Blue, 100 - 35,
      car.apEngaged && car.apAttention);
    consider(ZenggeEffect.AP_EXIT, 0, LED_COLORS.Red, 100 - 36,
      car.apStateCode === 8 || car.apStateCode === 9);

    const bsmStrongL = (car.blindSpotLeft && turnAnyL) || car.blindSpotLevelLeft === 2;
    const bsmStrongR = (car.blindSpotRight && turnAnyR) || car.blindSpotLevelRight === 2;
    consider(ZenggeEffect.BSM_STRONG,
      bsmStrongL ? 1 : bsmStrongR ? 2 : 0, LED_COLORS.Red, 100 - 55, bsmStrongL || bsmStrongR);
    consider(ZenggeEffect.BSM_WARN,
      car.blindSpotLeft ? 1 : car.blindSpotRight ? 2 : 0, LED_COLORS.Orange, 100 - 50,
      car.blindSpotLeft || car.blindSpotRight);
    consider(ZenggeEffect.DOOR_OPEN, 0, LED_COLORS.Yellow, 100 - 48, anyDoor);
    consider(ZenggeEffect.TURN_LEFT, 1, LED_COLORS.Green, 100 - 45, car.isTurnLeft && !bothTurn);
    consider(ZenggeEffect.TURN_RIGHT, 2, LED_COLORS.Green, 100 - 45, car.isTurnRight && !bothTurn);
    consider(ZenggeEffect.HAZARD, 0, LED_COLORS.Yellow, 100 - 42, car.isHazardActive || bothTurn);
    consider(ZenggeEffect.AP_CRUISE, 0, LED_COLORS.Blue, 100 - 30, car.apEngaged);
    consider(ZenggeEffect.CHARGE_FLOW, 0, chargeLedColor(car.batterySoc), 100 - 30, car.isChargingNow);

    // ⑥ 基礎態：車燈著 ⇒ 恆亮跟氛圍色
    let wantSolid = false;
    let ambientRgb: RGB = [0, 0, 0];
    if (bestFx === ZenggeEffect.OFF && car.isHeadlightOn) {
      wantSolid = true;
      const v = car.ambientLightColor ?? FIRMWARE_CONST.ambientLightColor;
      if (v !== 0xffff) {
        ambientRgb = [
          Math.trunc((((v >> 11) & 0x1f) * 255 + 15) / 31),
          Math.trunc((((v >> 5) & 0x3f) * 255 + 63) / 63),
          Math.trunc(((v & 0x1f) * 255 + 15) / 31),
        ];
        if ((ambientRgb[0] | ambientRgb[1] | ambientRgb[2]) === 0) ambientRgb = [...LED_COLORS.White];
      } else {
        ambientRgb = [...LED_COLORS.White];
      }
    }

    const want = bestFx === ZenggeEffect.OFF ? (wantSolid ? SENT_SOLID : SENT_STOP) : bestFx;
    const curRgb: RGB | null = want === SENT_SOLID ? ambientRgb : bestRgb;
    const rgbChanged = curRgb !== null &&
      (curRgb[0] !== this.lastRgb[0] || curRgb[1] !== this.lastRgb[1] || curRgb[2] !== this.lastRgb[2]);

    if (want !== this.lastFx || bestZone !== this.lastZone || rgbChanged) {
      if (want === SENT_STOP) {
        const frame = zenggeEncodePowerOff(this.seq++);
        out.push({ kind: "stop", seq: this.seq - 1, frame, hex: hexLine(frame), reason: "無效果且車燈熄 → 3B 24" });
      } else if (want === SENT_SOLID) {
        const frame = zenggeEncodeColor(this.seq++, ambientRgb[0], ambientRgb[1], ambientRgb[2], bri);
        out.push({
          kind: "solid", seq: this.seq - 1, frame, hex: hexLine(frame),
          rgb: [...ambientRgb], bri, reason: "車燈著（無效果）→ 氛圍色 SOLID",
        });
      } else {
        const soc = want === ZenggeEffect.CHARGE_FLOW ? car.batterySoc : null;
        const frame = zenggeEncodeEffectPreset(this.seq++, want, soc);
        const rgb: RGB = soc !== null ? chargeLedColor(car.batterySoc) : [...ZENGGE_PRESETS[want][1]];
        out.push({
          kind: "effect", seq: this.seq - 1, frame, hex: hexLine(frame),
          fx: want, fxName: ZENGGE_EFFECT_NAMES[want] ?? String(want),
          zone: bestZone, rgb, bri: 0x32,
          reason: `${ZENGGE_EFFECT_NAMES[want] ?? want}（prio ${bestPrio}，zone ${bestZone}）`,
        });
      }
      this.lastFx = want;
      this.lastZone = bestZone;
      if (curRgb) this.lastRgb = [...curRgb];
    }

    return out;
  }
}
