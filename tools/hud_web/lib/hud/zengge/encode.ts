// Zengge IOTBT 幀編碼器 — 移植 src/LedLink.cpp namespace led ＋ LedLink.h 顏色常量。
//
// 幀格式：0x00 + seq + 0x80 + 0x00 + 0x00 + (bodyLen-1) + bodyLen + 0x0A + payload + ck
// body = 0x0A + payload + checksum（payload 逐 byte 累加低 8 位）。
// 用途：① LED 頁「韌體應送幀」預覽 ② 全狀態 LED 掃描嘅期望幀 ③ 同 C++ 邊對邊對帳。

export const ZENGGE_MARKER = 0x0a;
export const ZENGGE_MAX_PAYLOAD = 64;

export const ZenggeEffect = {
  OFF: 0,
  TURN_LEFT: 1, TURN_RIGHT: 2,
  BSM_WARN: 3, BSM_STRONG: 4,
  WELCOME: 5, CHARGE_FLOW: 6, AEB: 7, DOOR_OPEN: 8,
  HARD_BRAKE: 9, HAZARD: 10,
  AP_WEAK: 11, AP_STRONG: 12, AP_EXIT: 13, AP_CRUISE: 14,
  OTA_PROGRESS: 15, CRUISE_STEADY: 16,
} as const;

export const ZENGGE_EFFECT_NAMES: Record<number, string> = {
  0: "OFF", 1: "TURN_LEFT", 2: "TURN_RIGHT",
  3: "BSM_WARN", 4: "BSM_STRONG", 5: "WELCOME",
  6: "CHARGE_FLOW", 7: "AEB", 8: "DOOR_OPEN",
  9: "HARD_BRAKE", 10: "HAZARD",
  11: "AP_WEAK", 12: "AP_STRONG", 13: "AP_EXIT", 14: "AP_CRUISE",
  15: "OTA_PROGRESS", 16: "CRUISE_STEADY",
};

export const ZenggeZone = {
  FULL: 0, LEFT: 1, RIGHT: 2, CENTER: 3, FRONT: 4, REAR: 5,
} as const;

export const ZENGGE_ZONE_NAMES: Record<number, string> = {
  0: "FULL", 1: "LEFT", 2: "RIGHT", 3: "CENTER", 4: "FRONT", 5: "REAR",
};

// LedLink.h color 命名空間（RGB888）
export const LED_COLORS = {
  Red: [255, 0, 0] as RGB,
  Orange: [255, 128, 0] as RGB,
  OrangeRed: [255, 64, 0] as RGB,
  Amber: [255, 191, 0] as RGB,
  Yellow: [255, 255, 0] as RGB,
  Green: [0, 255, 0] as RGB,
  Blue: [0, 96, 255] as RGB,
  White: [255, 255, 255] as RGB,
  Off: [0, 0, 0] as RGB,
};

export type RGB = [number, number, number];

/** 效果預設色（鏡像 LedLink.cpp kPresets：id → [zone, rgb]）。 */
export const ZENGGE_PRESETS: Record<number, [number, RGB]> = {
  1: [ZenggeZone.LEFT, LED_COLORS.Green],
  2: [ZenggeZone.RIGHT, LED_COLORS.Green],
  3: [ZenggeZone.FULL, LED_COLORS.Orange],
  4: [ZenggeZone.FULL, LED_COLORS.Red],
  5: [ZenggeZone.FULL, LED_COLORS.Blue],
  6: [ZenggeZone.FULL, LED_COLORS.Green],
  7: [ZenggeZone.FULL, LED_COLORS.OrangeRed],
  8: [ZenggeZone.FULL, LED_COLORS.Yellow],
  9: [ZenggeZone.FULL, LED_COLORS.Red],
  10: [ZenggeZone.FULL, LED_COLORS.Yellow],
  11: [ZenggeZone.FULL, LED_COLORS.Blue],
  12: [ZenggeZone.FULL, LED_COLORS.Orange],
  13: [ZenggeZone.FULL, LED_COLORS.Red],
  14: [ZenggeZone.FULL, LED_COLORS.Blue],
  15: [ZenggeZone.FULL, LED_COLORS.White],
  16: [ZenggeZone.FULL, LED_COLORS.Blue],
};

/** 充電流水三段色（LedLink.h chargeColor：≤8% 紅 | ≤20% 黃 | >20% 綠）。 */
export function chargeLedColor(soc: number): RGB {
  if (soc <= 8) return [...LED_COLORS.Red];
  if (soc <= 20) return [...LED_COLORS.Yellow];
  return [...LED_COLORS.Green];
}

/** RGB888 → Zengge HSV（hue 0-0xFF 非標準分段映射，sat/val 0-0x64）。 */
export function rgbToHsv(r: number, g: number, b: number): { h: number; s: number; v: number } {
  const rf = r / 255, gf = g / 255, bf = b / 255;
  const maxc = Math.max(rf, gf, bf);
  const minc = Math.min(rf, gf, bf);
  const delta = maxc - minc;

  let h = 0;
  if (delta > 0.001) {
    if (maxc === rf) h = 60 * (((gf - bf) / delta) % 6);
    else if (maxc === gf) h = 60 * ((bf - rf) / delta + 2);
    else h = 60 * ((rf - gf) / delta + 4);
    if (h < 0) h += 360;
  }
  const s = maxc > 0.001 ? delta / maxc : 0;
  const v = maxc;

  // Zengge 非標準 hue 映射（Red 0°→0x00、Green 120°→0x3C、Blue 240°→0xAA）
  let hue: number;
  if (h < 120) hue = Math.trunc(h / 2);
  else if (h < 240) hue = Math.trunc(60 + ((h - 120) * 110) / 120);
  else hue = Math.trunc(170 + ((h - 240) * 85) / 120);

  return { h: hue & 0xff, s: Math.trunc(s * 100), v: Math.trunc(v * 100) };
}

export function zenggeChecksum(payload: ArrayLike<number>): number {
  let ck = 0;
  for (let i = 0; i < payload.length; i++) ck += payload[i];
  return ck & 0xff;
}

/** envelope：0x00 + seq + 0x80 + 0x00 + 0x00 + (bodyLen-1) + bodyLen + 0x0A + payload + ck */
export function zenggeEncodeFrame(seq: number, payload: number[] | Uint8Array): Uint8Array {
  if (payload.length > ZENGGE_MAX_PAYLOAD) return new Uint8Array(0);
  const bodyLen = 1 + payload.length + 1;
  const out = new Uint8Array(7 + bodyLen);
  out[0] = 0x00; out[1] = seq & 0xff; out[2] = 0x80; out[3] = 0x00; out[4] = 0x00;
  out[5] = bodyLen - 1; out[6] = bodyLen;
  out[7] = ZENGGE_MARKER;
  out.set(payload, 8);
  out[8 + payload.length] = zenggeChecksum(payload);
  return out;
}

/** 3B A1 靜態 HSV 色（繞過 effect mode）。 */
export function zenggeEncodeStaticHsv(
  seq: number, hue: number, sat: number, val: number, brightness: number,
): Uint8Array {
  const payload = [0x3b, 0xa1, hue, sat, val, 0, 0, 0, 0, 0, 0, brightness];
  return zenggeEncodeFrame(seq, payload);
}

/** RGB → 3B A1 靜態色。 */
export function zenggeEncodeColor(
  seq: number, r: number, g: number, b: number, brightness = 0x32,
): Uint8Array {
  const { h, s, v } = rgbToHsv(r, g, b);
  return zenggeEncodeStaticHsv(seq, h, s, v, brightness);
}

/** 3B 23 開燈。 */
export function zenggeEncodePowerOn(seq: number, brightness = 0x32): Uint8Array {
  const payload = [0x3b, 0x23, 0, 0, 0, 0, 0, 0, 0, brightness, 0, 0];
  return zenggeEncodeFrame(seq, payload);
}

/** 3B 24 熄燈。 */
export function zenggeEncodePowerOff(seq: number): Uint8Array {
  const payload = [0x3b, 0x24, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
  return zenggeEncodeFrame(seq, payload);
}

/**
 * 效果預設 → 韌體實際會送嘅幀。
 * 韌體（LedLink.cpp encodeEffectPreset）行「全部效果→3B A1 靜態色」：kPresets 嘅
 * zone/mode/timing 唔落幀，亮度固定 0x32；CHARGE_FLOW 色由 chargeColor(SOC) 覆寫
 * 預設綠（soc 有傳先覆寫，唔傳＝預設綠）。
 */
export function zenggeEncodeEffectPreset(seq: number, effectId: number, soc: number | null = null): Uint8Array {
  if (effectId === 0) return zenggeEncodeColor(seq, 0, 0, 0, 0x32);
  const p = ZENGGE_PRESETS[effectId];
  if (!p) return new Uint8Array(0);
  let rgb: RGB = p[1];
  if (effectId === ZenggeEffect.CHARGE_FLOW && soc !== null) rgb = chargeLedColor(soc);
  return zenggeEncodeColor(seq, rgb[0], rgb[1], rgb[2], 0x32);
}

export function hexLine(frame: Uint8Array): string {
  return Array.from(frame, (b) => b.toString(16).padStart(2, "0").toUpperCase()).join(" ");
}
