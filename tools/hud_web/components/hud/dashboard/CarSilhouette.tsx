// 俯視車模：車門／前後箱、盲區弧、轉向箭嘴、雙閃、頭燈光束、尾煞車燈、四輪胎壓感應位。
//
// 顏色語義（同韌體 NaviUI 一致，改色前先讀 src/NaviUI.cpp:3554）：
//   · BSM L1（遠／弱）＝**鮮黃 255,230,0**（用家指定，唔准用橙）；
//     L2 或「打燈＋同側盲區」＝亮紅 255,30,56。級別 3 = 訊號未定（SNA）⇒ 唔畫弧。
//   · 轉向：indicator 係分相位編碼 —— 1＝暗階段、2＝亮階段（codec 只當 2 係「亮」），
//     顯示層口徑係「!= 0 即打緊燈」（§101⑤）⇒ 暗階段畫琥珀、亮階段畫綠常亮；
//     雙閃跟硬件相位閃（黃）。
//   · 煞車燈綁 brakeLightStatus（含 Regen 減速亮燈），唔係 driverBrakeApply。
import { memo } from "react";
import { cn } from "@/lib/utils";
import { Chip, Num } from "./Gauge";

export interface CarSilhouetteProps {
  doorFL: boolean;
  doorFR: boolean;
  doorRL: boolean;
  doorRR: boolean;
  doorFrunk: boolean;
  doorTrunk: boolean;
  doorBits: number;
  turnLevelLeft: number;
  turnLevelRight: number;
  isTurnLeft: boolean;
  isTurnRight: boolean;
  isHazardActive: boolean;
  hazardRequestCode: number;
  bsmLevelLeft: number;
  bsmLevelRight: number;
  bsmLeft: boolean;
  bsmRight: boolean;
  isLowBeam: boolean;
  isHighBeam: boolean;
  isFogLight: boolean;
  isHeadlightOn: boolean;
  brakeLightOn: boolean;
}

const AMBER = "#fbbf24";
const BSM_YELLOW = "#ffe600"; // L1 鮮黃（255,230,0）
const BSM_RED = "#f87171"; // L2／打燈＋盲區

/** 轉向箭嘴顏色：雙閃黃、亮階段綠（韌體 0x00FF66）、暗階段琥珀、未打燈 null。 */
function turnColor(hazard: boolean, level: number): string | null {
  if (hazard) return BSM_YELLOW;
  if (level === 0) return null;
  return level === 2 ? "#00ff66" : AMBER;
}

/** 左箭嘴（指向左）；右側用 scale(-1,1) 鏡像。 */
const ARROW = "M 0 0 L 12 -6 L 12 -2 L 28 -2 L 28 2 L 12 2 L 12 6 Z";

function bsmColor(level: number, active: boolean, turnActive: boolean): string | null {
  if (!active || level > 2) return null; // 3 = SNA：髹 SNA 標記，唔畫弧
  return level >= 2 || turnActive ? BSM_RED : BSM_YELLOW;
}

export const CarSilhouette = memo(function CarSilhouette(p: CarSilhouetteProps) {
  const turnLeft = turnColor(p.isHazardActive, p.turnLevelLeft);
  const turnRight = turnColor(p.isHazardActive, p.turnLevelRight);
  // 純盲區恆亮跟級別；「打燈＋盲區」同硬件同相位閃。
  const leftStrong = bsmColor(p.bsmLevelLeft, p.bsmLeft, p.turnLevelLeft !== 0);
  const rightStrong = bsmColor(p.bsmLevelRight, p.bsmRight, p.turnLevelRight !== 0);
  const leftPulse = p.bsmLeft && p.turnLevelLeft !== 0;
  const rightPulse = p.bsmRight && p.turnLevelRight !== 0;
  const doorLamp = p.doorFL || p.doorFR || p.doorRL || p.doorRR;
  const gearLamp = p.doorFrunk || p.doorTrunk;

  const door = (open: boolean) => (open ? AMBER : "#1b2637");
  const doorStroke = (open: boolean) => (open ? "#ffd479" : "#25313f");

  return (
    <div className="flex flex-col gap-2">
      <svg viewBox="0 0 240 420" className="mx-auto h-[340px] w-full max-w-[240px]" role="img"
        aria-label="俯視車模：車門、盲區、燈光狀態">
        <defs>
          <linearGradient id="hudBeam" x1="0" y1="1" x2="0" y2="0">
            <stop offset="0" stopColor="#dbeafe" stopOpacity="0.55" />
            <stop offset="1" stopColor="#dbeafe" stopOpacity="0" />
          </linearGradient>
          <linearGradient id="hudBeamFog" x1="0" y1="1" x2="0" y2="0">
            <stop offset="0" stopColor="#fbbf24" stopOpacity="0.5" />
            <stop offset="1" stopColor="#fbbf24" stopOpacity="0" />
          </linearGradient>
        </defs>

        {/* ---- 頭燈光束（車頭在上）---- */}
        {p.isHeadlightOn ? (
          <g>
            <path
              d={p.isHighBeam ? "M 74 100 L 24 2 L 118 2 Z" : "M 74 100 L 44 20 L 116 20 Z"}
              fill="url(#hudBeam)"
              opacity={p.isHighBeam ? 0.85 : 0.5}
            />
            <path
              d={p.isHighBeam ? "M 166 100 L 216 2 L 122 2 Z" : "M 166 100 L 196 20 L 124 20 Z"}
              fill="url(#hudBeam)"
              opacity={p.isHighBeam ? 0.85 : 0.5}
            />
            {p.isFogLight ? (
              <g>
                <path d="M 74 102 L 30 56 L 122 56 Z" fill="url(#hudBeamFog)" />
                <path d="M 166 102 L 210 56 L 118 56 Z" fill="url(#hudBeamFog)" />
              </g>
            ) : null}
          </g>
        ) : null}

        {/* ---- 盲區漸變帶（後半車身外側，6 條帶簡化成 3 層）---- */}
        {leftStrong ? (
          <g className={cn(leftPulse && "animate-pulse")} style={{ color: leftStrong }}>
            <path d="M 58 210 Q 30 295 58 380" fill="none" stroke="currentColor" strokeWidth="12" strokeLinecap="round" opacity="0.55" />
            <path d="M 50 210 Q 20 295 50 380" fill="none" stroke="currentColor" strokeWidth="8" strokeLinecap="round" opacity="0.3" />
            <path d="M 44 210 Q 12 295 44 380" fill="none" stroke="currentColor" strokeWidth="6" strokeLinecap="round" opacity="0.16" />
          </g>
        ) : null}
        {rightStrong ? (
          <g className={cn(rightPulse && "animate-pulse")} style={{ color: rightStrong }}>
            <path d="M 182 210 Q 210 295 182 380" fill="none" stroke="currentColor" strokeWidth="12" strokeLinecap="round" opacity="0.55" />
            <path d="M 190 210 Q 220 295 190 380" fill="none" stroke="currentColor" strokeWidth="8" strokeLinecap="round" opacity="0.3" />
            <path d="M 196 210 Q 228 295 196 380" fill="none" stroke="currentColor" strokeWidth="6" strokeLinecap="round" opacity="0.16" />
          </g>
        ) : null}
        {p.bsmLevelLeft === 3 ? (
          <text x="30" y="204" fontSize="9" className="fill-[#fbbf24] font-mono">SNA</text>
        ) : null}
        {p.bsmLevelRight === 3 ? (
          <text x="196" y="204" fontSize="9" className="fill-[#fbbf24] font-mono">SNA</text>
        ) : null}

        {/* ---- 轉向箭嘴（前後各一對）---- */}
        {turnLeft ? (
          <g className={cn((p.isHazardActive ? p.isTurnLeft : p.turnLevelLeft === 1) && "animate-pulse")}
            style={{ color: turnLeft }}>
            <g transform="translate(12,118)"><path d={ARROW} fill="currentColor" /></g>
            <g transform="translate(12,372)"><path d={ARROW} fill="currentColor" /></g>
          </g>
        ) : null}
        {turnRight ? (
          <g className={cn((p.isHazardActive ? p.isTurnRight : p.turnLevelRight === 1) && "animate-pulse")}
            style={{ color: turnRight }}>
            <g transform="translate(228,118) scale(-1,1)"><path d={ARROW} fill="currentColor" /></g>
            <g transform="translate(228,372) scale(-1,1)"><path d={ARROW} fill="currentColor" /></g>
          </g>
        ) : null}

        <text x="120" y="88" textAnchor="middle" fontSize="9" className="fill-[#5b6673]">車頭</text>
        <text x="120" y="413" textAnchor="middle" fontSize="9" className="fill-[#5b6673]">車尾</text>

        {/* ---- 四輪 ---- */}
        {[
          [50, 136], [174, 136], [50, 308], [174, 308],
        ].map(([x, y]) => (
          <rect key={`${x}-${y}`} x={x} y={y} width="16" height="48" rx="7"
            fill="#161f2b" stroke="#2b3644" />
        ))}

        {/* ---- 車身 ---- */}
        <path
          d="M 86 96 L 154 96 Q 172 98 174 122 L 174 366 Q 172 390 154 392 L 86 392 Q 68 390 66 366 L 66 122 Q 68 98 86 96 Z"
          fill="#111a24" stroke="#31404f" strokeWidth="1.5"
        />
        {/* 前箱／尾箱區（開＝琥珀） */}
        <path d="M 86 100 L 154 100 L 148 140 L 92 140 Z" fill={door(p.doorFrunk)} stroke={doorStroke(p.doorFrunk)} />
        <path d="M 88 362 L 152 362 L 154 396 L 86 396 Z" fill={door(p.doorTrunk)} stroke={doorStroke(p.doorTrunk)} />
        <text x="120" y="126" textAnchor="middle" fontSize="8" className="fill-[#5b6673]">前箱</text>
        <text x="120" y="384" textAnchor="middle" fontSize="8" className="fill-[#5b6673]">尾箱</text>

        {/* 頭燈（近光恆亮；遠光加圈） */}
        <circle cx="78" cy="106" r="5.5" fill={p.isHeadlightOn ? "#dbeafe" : "#1b2637"}
          stroke={p.isHeadlightOn ? "#93c5fd" : "#2b3644"} />
        <circle cx="162" cy="106" r="5.5" fill={p.isHeadlightOn ? "#dbeafe" : "#1b2637"}
          stroke={p.isHeadlightOn ? "#93c5fd" : "#2b3644"} />
        {p.isHighBeam ? (
          <g>
            <circle cx="78" cy="106" r="9" fill="none" stroke="#93c5fd" opacity="0.7" />
            <circle cx="162" cy="106" r="9" fill="none" stroke="#93c5fd" opacity="0.7" />
          </g>
        ) : null}

        {/* 擋風玻璃／車頂／後窗 */}
        <path d="M 78 176 L 162 176 L 150 144 L 90 144 Z" fill="#16202c" stroke="#26313e" />
        <rect x="78" y="176" width="84" height="146" rx="12" fill="#101822" stroke="#26313e" />
        <path d="M 80 326 L 160 326 L 148 358 L 92 358 Z" fill="#16202c" stroke="#26313e" />
        {/* 側鏡 */}
        <path d="M 78 176 L 62 167 L 62 179 Z" fill="#1b2637" stroke="#2b3644" />
        <path d="M 162 176 L 178 167 L 178 179 Z" fill="#1b2637" stroke="#2b3644" />

        {/* ---- 車門段（開＝琥珀＋脈動）---- */}
        <g className={cn(doorLamp && "animate-pulse")}>
          <rect x="59" y="190" width="14" height="54" rx="5" fill={door(p.doorFL)} stroke={doorStroke(p.doorFL)} />
          <rect x="59" y="250" width="14" height="52" rx="5" fill={door(p.doorRL)} stroke={doorStroke(p.doorRL)} />
          <rect x="167" y="190" width="14" height="54" rx="5" fill={door(p.doorFR)} stroke={doorStroke(p.doorFR)} />
          <rect x="167" y="250" width="14" height="52" rx="5" fill={door(p.doorRR)} stroke={doorStroke(p.doorRR)} />
        </g>
        <text x="80" y="218" fontSize="8" className="fill-[#7d8a99] font-mono">FL</text>
        <text x="80" y="278" fontSize="8" className="fill-[#7d8a99] font-mono">RL</text>
        <text x="158" y="218" fontSize="8" textAnchor="end" className="fill-[#7d8a99] font-mono">FR</text>
        <text x="158" y="278" fontSize="8" textAnchor="end" className="fill-[#7d8a99] font-mono">RR</text>

        {/* ---- 尾煞車燈：brakeLightStatus 含 Regen 減速亮燈 ---- */}
        <g className={cn(p.brakeLightOn && "animate-pulse")}>
          <rect x="68" y="366" width="9" height="26" rx="4"
            fill={p.brakeLightOn ? "#f87171" : "#1b2637"} stroke={p.brakeLightOn ? "#fca5a5" : "#2b3644"} />
          <rect x="163" y="366" width="9" height="26" rx="4"
            fill={p.brakeLightOn ? "#f87171" : "#1b2637"} stroke={p.brakeLightOn ? "#fca5a5" : "#2b3644"} />
        </g>
      </svg>

      <div className="flex flex-wrap items-center gap-1.5">
        <span className="text-[10px] uppercase tracking-wider text-[#7d8a99]">車門</span>
        <Chip tone={p.doorFL ? "warn" : "muted"} pulse={p.doorFL}>FL</Chip>
        <Chip tone={p.doorFR ? "warn" : "muted"} pulse={p.doorFR}>FR</Chip>
        <Chip tone={p.doorRL ? "warn" : "muted"} pulse={p.doorRL}>RL</Chip>
        <Chip tone={p.doorRR ? "warn" : "muted"} pulse={p.doorRR}>RR</Chip>
        <Chip tone={p.doorFrunk ? "warn" : "muted"} pulse={p.doorFrunk}>前箱</Chip>
        <Chip tone={p.doorTrunk ? "warn" : "muted"} pulse={p.doorTrunk}>尾箱</Chip>
        <Num className="text-[10px] text-[#5b6673]">
          門bits {p.doorBits.toString(16).toUpperCase().padStart(2, "0")}
        </Num>

        <span className="ml-1 text-[10px] uppercase tracking-wider text-[#7d8a99]">燈</span>
        <Chip tone={p.isLowBeam ? "cyan" : "muted"}>近光</Chip>
        <Chip tone={p.isHighBeam ? "cyan" : "muted"}>遠光</Chip>
        <Chip tone={p.isFogLight ? "warn" : "muted"}>霧燈</Chip>
        <Chip tone={p.brakeLightOn ? "danger" : "muted"} pulse={p.brakeLightOn}>煞車燈</Chip>
        {p.isHazardActive ? (
          <Chip tone="yellow" pulse>雙閃 hazard={p.hazardRequestCode}</Chip>
        ) : (
          <Chip tone="muted">雙閃 —</Chip>
        )}

        <span className="ml-1 text-[10px] uppercase tracking-wider text-[#7d8a99]">盲區 raw</span>
        <Chip tone={p.bsmLevelLeft === 1 ? "yellow" : p.bsmLevelLeft === 2 ? "danger" : p.bsmLevelLeft === 3 ? "warn" : "muted"}>
          左 {p.bsmLevelLeft}
          {p.bsmLevelLeft === 3 ? " SNA" : ""}
        </Chip>
        <Chip tone={p.bsmLevelRight === 1 ? "yellow" : p.bsmLevelRight === 2 ? "danger" : p.bsmLevelRight === 3 ? "warn" : "muted"}>
          右 {p.bsmLevelRight}
          {p.bsmLevelRight === 3 ? " SNA" : ""}
        </Chip>
        <Chip tone={p.turnLevelLeft !== 0 ? "ok" : "muted"}>轉向 L{p.turnLevelLeft}</Chip>
        <Chip tone={p.turnLevelRight !== 0 ? "ok" : "muted"}>R{p.turnLevelRight}</Chip>
        <Num className="text-[10px] text-[#5b6673]">
          {gearLamp ? "箱門開啟中" : "箱門關"}
        </Num>
      </div>
    </div>
  );
});

/** 方向盤：steeringDeg 係韌體 car.steeringAngle（1°/tic，正＝右）。 */
export function SteeringWheel({ deg, raw01 }: { deg: number; raw01: number }) {
  const text = `${deg >= 0 ? "+" : "−"}${Math.abs(deg)}°`;
  return (
    <div className="flex flex-col items-center gap-2">
      <svg viewBox="-60 -60 120 120" className="h-28 w-28" role="img" aria-label="方向盤角度">
        <circle r="50" fill="none" stroke="#1b2637" strokeWidth="11" />
        <circle r="50" fill="none" stroke="#2b3644" strokeWidth="1.5" />
        <g transform={`rotate(${deg})`}>
          <path d="M -50 0 L -13 0 M 50 0 L 13 0 M 0 50 L 0 13"
            stroke="#8b98a5" strokeWidth="7" strokeLinecap="round" />
          <circle r="11" fill="#161d26" stroke="#8b98a5" strokeWidth="3" />
          <rect x="-3.5" y="-50" width="7" height="12" rx="2.5" fill="#22d3ee" />
        </g>
        <circle r="2.5" fill="#22d3ee" />
      </svg>
      <div className="text-center">
        <Num className="text-2xl text-[#e6edf3]">{text}</Num>
        <div className="text-[10px] text-[#7d8a99]">
          {deg > 0 ? "右舵" : deg < 0 ? "左舵" : "正中"}・1°/tic
        </div>
        <Num className="text-[10px] text-[#5b6673]">raw−8192 = {raw01}（0.1°/tic）</Num>
      </div>
    </div>
  );
}
