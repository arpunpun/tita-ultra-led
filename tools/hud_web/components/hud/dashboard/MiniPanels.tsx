// 細面板：限速牌、交通燈、羅盤方位、取證 raw 帶。
// 通則：未標定／未定案嘅欄位一律掛「取證」tag 或喺旁邊寫明「原始值」，唔准當成物理量。
import type { ReactNode } from "react";
import { cn } from "@/lib/utils";
import { Chip, Num, Panel, Row, dash } from "./Gauge";

// ---------------------------------------------------------------- 限速牌
export function SpeedLimitPanel({
  limitKmh,
  speeding,
  speed,
}: {
  limitKmh: number;
  speeding: boolean;
  speed: number;
}) {
  const hasSign = limitKmh > 0;
  const fused = limitKmh / 5; // 牌面 = fused×5（raw 5bit）
  return (
    <Panel title="限速牌 / 超速" className="justify-between">
      <div className="flex items-center gap-3">
        <svg viewBox="0 0 80 80" className={cn("h-16 w-16 shrink-0", speeding && "animate-pulse")}>
          <circle cx="40" cy="40" r="36" fill={hasSign ? "#f3f4f6" : "#141c26"}
            stroke={hasSign ? (speeding ? "#f87171" : "#dc2626") : "#2b3644"} strokeWidth="9" />
          <text x="40" y="52" textAnchor="middle" fontSize="28"
            className={cn("font-mono", hasSign ? (speeding ? "fill-[#f87171]" : "fill-[#111827]") : "fill-[#5b6673]")}>
            {hasSign ? limitKmh : "—"}
          </text>
        </svg>
        <div className="flex flex-col gap-1">
          {speeding ? <Chip tone="danger" pulse>超速・{limitKmh} 上限</Chip> : hasSign ? <Chip tone="muted">未超速</Chip> : <Chip tone="muted">無牌面資料</Chip>}
          <Num className="text-[10px] text-[#5b6673]">fused {hasSign ? fused : "—"}（5bit・×5=牌面）</Num>
          <Num className="text-[10px] text-[#5b6673]">當前 {speed} km/h</Num>
        </div>
      </div>
      <p className="mt-2 text-[10px] leading-snug text-[#5b6673]">
        超速閘＝牌面×1.1 且 ≥60 km/h（韌體口徑）
      </p>
    </Panel>
  );
}

// ---------------------------------------------------------------- 交通燈
export function TrafficLightPanel({
  state,
  distance,
  wireDistance,
}: {
  state: number;
  distance: number;
  /** 幀內 raw tcControlDistance：≥254 = SNA（號誌未給距離）。 */
  wireDistance: number | null;
}) {
  const sna = wireDistance !== null && wireDistance >= 254;
  const red = state === 1;
  const green = state === 2;
  const invalid = !red && !green;
  return (
    <Panel title="交通號誌">
      <div className="flex items-center gap-3">
        <svg viewBox="0 0 40 90" className="h-20 w-9 shrink-0">
          <rect x="2" y="2" width="36" height="86" rx="10" fill="#101822" stroke="#2b3644" />
          <circle cx="20" cy="22" r="10" fill={red ? "#f87171" : "#242e3b"}
            className={cn(red && "animate-pulse")} stroke={red ? "#fca5a5" : "#2b3644"} />
          <circle cx="20" cy="45" r="10" fill="#242e3b" stroke="#2b3644" />
          <circle cx="20" cy="68" r="10" fill={green ? "#34d399" : "#242e3b"}
            className={cn(green && "animate-pulse")} stroke={green ? "#6ee7b7" : "#2b3644"} />
        </svg>
        <div className="flex flex-col gap-1">
          <Chip tone={red ? "danger" : green ? "ok" : "muted"}>
            {red ? "紅燈" : green ? "綠燈" : `無效 raw ${state}`}
          </Chip>
          <div className="flex items-baseline gap-1">
            <Num className="text-2xl text-[#e6edf3]">{sna || !Number.isFinite(distance) ? "—" : distance}</Num>
            <span className="text-[10px] uppercase text-[#7d8a99]">m 停止線</span>
          </div>
          <Num className="text-[10px] text-[#5b6673]">raw dist {dash(wireDistance)}</Num>
        </div>
      </div>
      {sna ? (
        <p className="mt-2 text-[10px] leading-snug text-[#5b6673]">raw 254/255＝SNA：距離顯示「—」，唔沿用舊值。</p>
      ) : invalid ? (
        <p className="mt-2 text-[10px] leading-snug text-[#5b6673]">state 只認 1 紅／2 綠，其餘當無效。</p>
      ) : null}
    </Panel>
  );
}

// ---------------------------------------------------------------- 羅盤
export function CompassPanel({ headingRaw, bits }: { headingRaw: number; bits: number | null }) {
  // 9bit 欄：max 511 > 359 ⇒ 唔可以按位元寬線性換算；韌體口徑 0=北、90=東（度）。
  const deg = ((headingRaw % 360) + 360) % 360;
  const cardinal = ["北", "東北", "東", "東南", "南", "西南", "西", "西北"][Math.round(deg / 45) % 8];
  return (
    <Panel title="羅盤方位 vehicleHeading" tag="原始值">
      <div className="flex items-center gap-3">
        <svg viewBox="-50 -50 100 100" className="h-20 w-20 shrink-0">
          <circle r="46" fill="#0b1016" stroke="#2b3644" />
          <circle r="36" fill="none" stroke="#1b2630" />
          {[
            [0, -42, "N"], [42, 0, "E"], [0, 42, "S"], [-42, 0, "W"],
          ].map(([x, y, t]) => (
            <text key={String(t)} x={Number(x)} y={Number(y) + 3} textAnchor="middle" fontSize="9"
              className={t === "N" ? "fill-[#f87171] font-mono" : "fill-[#5b6673] font-mono"}>
              {t}
            </text>
          ))}
          <g transform={`rotate(${deg})`}>
            <path d="M 0 -30 L 6 6 L 0 2 L -6 6 Z" fill="#22d3ee" />
          </g>
          <circle r="2.5" fill="#8b98a5" />
        </svg>
        <div className="flex flex-col gap-1">
          <Num className="text-xl text-[#e6edf3]">{dash(headingRaw)}°</Num>
          <Chip tone="cyan">{cardinal}向</Chip>
          <Num className="text-[10px] text-[#5b6673]">
            {bits === null ? "位寬 —" : `${bits}bit`}・0=北 90=東
          </Num>
        </div>
      </div>
    </Panel>
  );
}

// ---------------------------------------------------------------- 取證 raw 帶
function Tile({ title, children }: { title: string; children: ReactNode }) {
  return (
    <div className="rounded-md border border-[#1c2530] bg-[#0b1016]/60 p-2">
      <div className="mb-1 text-[10px] uppercase tracking-wider text-[#7d8a99]">{title}</div>
      {children}
    </div>
  );
}

function GMeter({ lateral, longitudinal }: { lateral: number | null; longitudinal: number | null }) {
  const lim = 128; // 8bit signed
  const nx = lateral === null ? 0 : Math.max(-1, Math.min(1, lateral / lim));
  const ny = longitudinal === null ? 0 : Math.max(-1, Math.min(1, longitudinal / lim));
  return (
    <div className="flex items-center gap-2">
      <svg viewBox="-42 -42 84 84" className="h-20 w-20 shrink-0">
        <circle r="40" fill="none" stroke="#22303f" />
        <circle r="20" fill="none" stroke="#1b2630" strokeDasharray="2 3" />
        <line x1="-40" y1="0" x2="40" y2="0" stroke="#1b2630" />
        <line x1="0" y1="-40" x2="0" y2="40" stroke="#1b2630" />
        {lateral !== null && longitudinal !== null ? (
          <circle cx={nx * 40} cy={-ny * 40} r="4.5" className="fill-[#22d3ee]" />
        ) : (
          <text x="0" y="4" textAnchor="middle" fontSize="12" className="fill-[#5b6673] font-mono">—</text>
        )}
      </svg>
      <div className="flex flex-col gap-0.5">
        <Num className="text-[10px] text-[#8b98a5]">橫 X {dash(lateral)}</Num>
        <Num className="text-[10px] text-[#8b98a5]">縱 Y {dash(longitudinal)}</Num>
        <span className="text-[9px] leading-tight text-[#5b6673]">8bit signed・標定未定案</span>
      </div>
    </div>
  );
}

const TEMP_IDX_LABEL: Record<number, string> = {
  0: "車內",
  1: "車外",
  2: "電池",
  3: "電池",
  6: "壓縮機",
};

export interface ForensicStripProps {
  odometer: number | null;
  kwhChargeTotal: number | null;
  kwhDischargeTotal: number | null;
  accelLateral: number | null;
  accelLongitudinal: number | null;
  ambientLightColor: number | null;
  frontPowerRaw: number;
  rearPowerRaw: number;
  tempIdx: number;
  temperatureRaw: number;
  battVoltageRaw: number;
  smoothBattCurrentRaw: number;
}

/** kwh*Total 實際單位係 Wh（唔係 kWh）—— 唔准改名當前綴。 */
const whText = (v: number) => `${v.toLocaleString("en-US")} Wh`;

export function ForensicStrip(p: ForensicStripProps) {
  const rgb = (() => {
    if (p.ambientLightColor === null) return null;
    const v = p.ambientLightColor & 0xffff;
    const r = Math.round((((v >> 11) & 0x1f) * 255) / 31);
    const g = Math.round((((v >> 5) & 0x3f) * 255) / 63);
    const b = Math.round(((v & 0x1f) * 255) / 31);
    return { r, g, b, hex: `#${((1 << 24) | (r << 16) | (g << 8) | b).toString(16).slice(1).toUpperCase()}` };
  })();

  return (
    <Panel title="取證 RAW（未標定・只作對帳）" tag="取證" className="col-span-2 xl:col-span-4">
      <div className="grid grid-cols-2 gap-2 md:grid-cols-3 xl:grid-cols-6">
        <Tile title="G 力 accel X/Y">
          <GMeter lateral={p.accelLateral} longitudinal={p.accelLongitudinal} />
        </Tile>

        <Tile title="溫度 mux">
          <Row k="tempIdx" v={`${p.tempIdx}${TEMP_IDX_LABEL[p.tempIdx] ? ` ${TEMP_IDX_LABEL[p.tempIdx]}` : ""}`} tone="cyan" />
          <Row k="temperature" v={p.temperatureRaw} tone="muted" />
          <span className="text-[9px] leading-tight text-[#5b6673]">raw 0/2047 = SNA（保留舊值）</span>
        </Tile>

        <Tile title="電池原值">
          <Row k="電壓 raw" v={p.battVoltageRaw} tone="cyan" />
          <Row k="電流 raw" v={`${p.smoothBattCurrentRaw} mA`} tone="muted" />
          <span className="text-[9px] leading-tight text-[#5b6673]">kW 鏡像 = Vraw×Iraw/1e6</span>
        </Tile>

        <Tile title="雙馬達原值">
          <Row k="frontPower" v={p.frontPowerRaw} tone="cyan" />
          <Row k="rearPower" v={p.rearPowerRaw} tone="muted" />
          <span className="text-[9px] leading-tight text-[#5b6673]">靜止基準未定案（疑 raw−1024）</span>
        </Tile>

        <Tile title="能量統計">
          <Row k="充電" v={dash(p.kwhChargeTotal, whText)} tone="charge" />
          <Row k="放電" v={dash(p.kwhDischargeTotal, whText)} tone="muted" />
          <span className="text-[9px] leading-tight text-[#5b6673]">32bit 欄・單位 Wh 非 kWh</span>
        </Tile>

        <Tile title="氛圍燈 RGB565">
          <div className="flex items-center gap-2">
            <span
              className="h-8 w-8 shrink-0 rounded border border-[#2b3644]"
              style={{ backgroundColor: rgb ? rgb.hex : "transparent" }}
            />
            <div className="flex flex-col gap-0.5">
              <Num className="text-[10px] text-[#e6edf3]">
                {p.ambientLightColor === null ? "—" : `0x${p.ambientLightColor.toString(16).toUpperCase().padStart(4, "0")}`}
              </Num>
              <Num className="text-[10px] text-[#8b98a5]">
                {rgb ? `${rgb.r},${rgb.g},${rgb.b}` : "—"}
              </Num>
            </div>
          </div>
          <span className="text-[9px] leading-tight text-[#5b6673]">16bit RGB565 raw</span>
        </Tile>
      </div>
      <Num className="mt-1 block text-[10px] text-[#5b6673]">odometer raw {dash(p.odometer)} km（32bit）</Num>
    </Panel>
  );
}
