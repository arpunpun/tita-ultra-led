// TPMS 四角卡：一輪一格（mux 每幀只報一輪 —— 0=FL/1=FR/2=RL/3=RR）。
// 口徑：raw×0.025 bar；raw=0 ⇒「無數據」，**唔准顯示 0.0 bar**（韌體 raw>0 先收）。
// 分級同韌體 NaviUI 一致：<2.5 bar 或軟/硬旗標 ⇒ 紅（閃）；>3.2 bar ⇒ 琥珀常亮。
import { memo } from "react";
import { cn } from "@/lib/utils";
import { PSI_PER_BAR } from "@/lib/hud/raw76/defaults";
import { Bar, Num } from "./Gauge";

export interface WheelCornerProps {
  wheel: string;
  /** bar；null = 該輪未收過實測值（唔係 0）。 */
  bar: number | null;
  soft: boolean;
  hard: boolean;
  /** 本幀 mux 正報呢一輪。 */
  active: boolean;
}

export const WheelCorner = memo(function WheelCorner({ wheel, bar, soft, hard, active }: WheelCornerProps) {
  const valid = bar !== null && bar > 0;
  const psi = valid ? Math.round(bar * PSI_PER_BAR) : null;
  const danger = valid && (hard || bar < 2.5);
  const caution = valid && !danger && (soft || bar > 3.2);
  const tone = !valid ? "muted" : danger ? "danger" : caution ? "warn" : "ok";
  const pct = valid ? Math.min(100, (bar / 4.975) * 100) : 0; // 4.975 bar = raw 199 上限

  return (
    <div
      className={cn(
        "rounded-md border bg-[#0b1016]/60 p-2",
        active ? "border-[#22d3ee]/45" : "border-[#1c2530]",
        danger && "animate-pulse",
      )}
    >
      <div className="flex items-center justify-between gap-1">
        <span className="text-[10px] uppercase tracking-wider text-[#7d8a99]">{wheel}</span>
        {active ? <span className="h-1.5 w-1.5 rounded-full bg-[#22d3ee] animate-pulse" /> : null}
      </div>
      <div className="mt-0.5 flex items-baseline gap-1">
        <Num
          className={cn(
            "text-lg leading-none",
            tone === "danger" ? "text-[#f87171]" : tone === "warn" ? "text-[#fbbf24]" : tone === "muted" ? "text-[#5b6673]" : "text-[#e6edf3]",
          )}
        >
          {valid ? bar.toFixed(2) : "—"}
        </Num>
        <span className="text-[9px] uppercase text-[#7d8a99]">bar</span>
      </div>
      <Num className="text-[10px] text-[#8b98a5]">{psi === null ? "— PSI" : `${psi} PSI`}</Num>
      <Bar className="mt-1" pct={pct} tone={tone === "muted" ? "muted" : tone} />
      <div className="mt-1 flex items-center gap-2">
        <span className={cn("text-[9px] uppercase tracking-wider", soft ? "text-[#fbbf24]" : "text-[#39424f]")}>
          軟 {soft ? "1" : "0"}
        </span>
        <span className={cn("text-[9px] uppercase tracking-wider", hard ? "text-[#f87171]" : "text-[#39424f]")}>
          硬 {hard ? "1" : "0"}
        </span>
        {!valid ? <span className="text-[9px] uppercase tracking-wider text-[#5b6673]">無數據</span> : null}
      </div>
    </div>
  );
});
