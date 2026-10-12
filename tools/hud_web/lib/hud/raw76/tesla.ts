// [Tesla] diag 行 format／parse — 對齊 TeslaSerial.cpp emitTeslaDiagLine()。
// 格式字串一字唔准改：inject_scenarios.py 等枱架工具以行首 `[Tesla]` 對帳。
import type { PanelModel } from "./apply";

export interface TeslaDiag {
  speed: number;
  gear: "P" | "R" | "N" | "D";
  hold: number;
  unit: "MPH" | "KM/H";
  doors: number;      // 6-bit hex 原值
  rangeKm: number;
  soc: number;
  hour: number;
  minute: number;
  rawGear: number;
  basis: string;
  turnL: number;      // isTurnLeft ? 1 : 0
  turnR: number;
  bsmL: number;       // blindSpotLevelLeft 原值
  bsmR: number;
  tlvlL: number;      // turnLevelLeft 原值
  tlvlR: number;
}

export function formatTeslaLine(m: PanelModel): string {
  const p2 = (n: number) => n.toString().padStart(2, "0");
  return (
    `[Tesla] Speed: ${m.speed} km/h | Gear: ${m.gear} | HOLD: ${m.isHold ? 1 : 0} | ` +
    `Unit: ${m.unitIsMph ? "MPH" : "KM/H"} | Doors: ${m.doorBits.toString(16).toUpperCase().padStart(2, "0")} | ` +
    `Range: ${m.remainRangeKm} km | SOC: ${m.batterySoc}% | Time: ${p2(m.hour)}:${p2(m.minute)} | ` +
    `RawGear: ${m.rawGear} | Basis: ${m.gearBasis} | Turn: L${m.isTurnLeft ? 1 : 0}R${m.isTurnRight ? 1 : 0} | ` +
    `BSM: L${m.blindSpotLevelLeft}R${m.blindSpotLevelRight} | ` +
    `Tlvl: L${m.turnLevelLeft}R${m.turnLevelRight}`
  );
}

const TESLA_RE = new RegExp(
  "^\\[Tesla\\] Speed: (-?\\d+) km/h \\| Gear: ([PRND]) \\| HOLD: (\\d) \\| " +
  "Unit: (MPH|KM/H) \\| Doors: ([0-9A-Fa-f]{2}) \\| Range: (\\d+) km \\| SOC: (\\d+)% \\| " +
  "Time: (\\d{2}):(\\d{2}) \\| RawGear: (\\d+) \\| Basis: (\\S+) \\| " +
  "Turn: L(\\d)R(\\d) \\| BSM: L(\\d)R(\\d) \\| Tlvl: L(\\d)R(\\d)\\s*$",
);

export function parseTeslaLine(text: string): TeslaDiag | null {
  const m = TESLA_RE.exec(text.trim());
  if (!m) return null;
  return {
    speed: Number(m[1]),
    gear: m[2] as TeslaDiag["gear"],
    hold: Number(m[3]),
    unit: m[4] as TeslaDiag["unit"],
    doors: parseInt(m[5], 16),
    rangeKm: Number(m[6]),
    soc: Number(m[7]),
    hour: Number(m[8]),
    minute: Number(m[9]),
    rawGear: Number(m[10]),
    basis: m[11],
    turnL: Number(m[12]),
    turnR: Number(m[13]),
    bsmL: Number(m[14]),
    bsmR: Number(m[15]),
    tlvlL: Number(m[16]),
    tlvlR: Number(m[17]),
  };
}
