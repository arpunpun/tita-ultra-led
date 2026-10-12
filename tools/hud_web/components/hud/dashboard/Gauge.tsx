// 儀表板共用零件（面板殼／數值列／條狀圖／指示燈／膠囊）。
// WHY：console 要一眼分得清「已標定值」同「取證 raw」——取證一律掛琥珀 tag，
// 未標定嘅欄位唔准用正常單位扮成物理量。
import type { ReactNode } from "react";
import { cn } from "@/lib/utils";

export type Tone =
  | "cyan" | "ok" | "warn" | "danger" | "violet" | "charge" | "yellow" | "muted";

export const TONE_TEXT: Record<Tone, string> = {
  cyan: "text-[#22d3ee]",
  ok: "text-[#34d399]",
  warn: "text-[#fbbf24]",
  danger: "text-[#f87171]",
  violet: "text-[#a78bfa]",
  charge: "text-[#60a5fa]",
  yellow: "text-[#ffe600]",
  muted: "text-[#8b98a5]",
};

const TONE_FILL: Record<Tone, string> = {
  cyan: "bg-[#22d3ee]",
  ok: "bg-[#34d399]",
  warn: "bg-[#fbbf24]",
  danger: "bg-[#f87171]",
  violet: "bg-[#a78bfa]",
  charge: "bg-[#60a5fa]",
  yellow: "bg-[#ffe600]",
  muted: "bg-[#5b6673]",
};

const TONE_CHIP: Record<Tone, string> = {
  cyan: "border-[#22d3ee]/35 bg-[#22d3ee]/10 text-[#22d3ee]",
  ok: "border-[#34d399]/35 bg-[#34d399]/10 text-[#34d399]",
  warn: "border-[#fbbf24]/35 bg-[#fbbf24]/10 text-[#fbbf24]",
  danger: "border-[#f87171]/40 bg-[#f87171]/10 text-[#f87171]",
  violet: "border-[#a78bfa]/35 bg-[#a78bfa]/10 text-[#a78bfa]",
  charge: "border-[#60a5fa]/35 bg-[#60a5fa]/10 text-[#60a5fa]",
  yellow: "border-[#ffe600]/35 bg-[#ffe600]/10 text-[#ffe600]",
  muted: "border-[#2b3644] bg-[#161d26] text-[#8b98a5]",
};

/** 數字一律 font-mono tabular-nums：10 Hz 更新下唔跳位。 */
export function Num({ children, className }: { children: ReactNode; className?: string }) {
  return <span className={cn("font-mono tabular-nums", className)}>{children}</span>;
}

/** 取證 tag：提示「呢格係 raw 原值，唔係標定物理量」。 */
export function ForenTag({ label = "取證" }: { label?: string }) {
  return (
    <span className="rounded border border-[#fbbf24]/35 bg-[#fbbf24]/10 px-1 py-px text-[9px] uppercase tracking-wider text-[#fbbf24]">
      {label}
    </span>
  );
}

export function Panel({
  title,
  tag,
  right,
  className,
  bodyClassName,
  children,
}: {
  title?: string;
  tag?: string;
  right?: ReactNode;
  className?: string;
  bodyClassName?: string;
  children: ReactNode;
}) {
  return (
    <section
      className={cn(
        "flex min-w-0 flex-col gap-2 rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3",
        className,
      )}
    >
      {title ? (
        <header className="flex flex-wrap items-center justify-between gap-x-2 gap-y-1">
          <h3 className="text-[10px] uppercase tracking-wider text-[#7d8a99]">{title}</h3>
          <div className="flex items-center gap-2">
            {right}
            {tag ? <ForenTag label={tag} /> : null}
          </div>
        </header>
      ) : null}
      <div className={cn("min-w-0 flex-1", bodyClassName)}>{children}</div>
    </section>
  );
}

export function Row({
  k,
  v,
  tone = "muted",
  hint,
}: {
  k: ReactNode;
  v: ReactNode;
  tone?: Tone;
  hint?: ReactNode;
}) {
  return (
    <div className="flex items-baseline justify-between gap-2">
      <span className="text-[10px] uppercase tracking-wider text-[#7d8a99]">{k}</span>
      <span className={cn("font-mono tabular-nums text-xs", TONE_TEXT[tone])}>
        {v}
        {hint ? <span className="ml-1 text-[9px] text-[#7d8a99]">{hint}</span> : null}
      </span>
    </div>
  );
}

export function Bar({
  pct,
  tone = "cyan",
  className,
}: {
  pct: number;
  tone?: Tone;
  className?: string;
}) {
  const p = Number.isFinite(pct) ? Math.max(0, Math.min(100, pct)) : 0;
  return (
    <div className={cn("h-1.5 w-full overflow-hidden rounded-full bg-[#161d26]", className)}>
      <div className={cn("h-full rounded-full", TONE_FILL[tone])} style={{ width: `${p}%` }} />
    </div>
  );
}

export function Lamp({
  on,
  tone = "ok",
  label,
  pulse,
  className,
}: {
  on: boolean;
  tone?: Tone;
  label: string;
  pulse?: boolean;
  className?: string;
}) {
  return (
    <span className={cn("inline-flex items-center gap-1", className)}>
      <span
        className={cn(
          "h-1.5 w-1.5 rounded-full",
          on ? TONE_FILL[tone] : "bg-[#242e3b]",
          on && pulse ? "animate-pulse" : null,
        )}
      />
      <span
        className={cn(
          "text-[10px] uppercase tracking-wider",
          on ? "text-[#e6edf3]" : "text-[#5b6673]",
        )}
      >
        {label}
      </span>
    </span>
  );
}

export function Chip({
  tone = "muted",
  pulse,
  className,
  children,
}: {
  tone?: Tone;
  pulse?: boolean;
  className?: string;
  children: ReactNode;
}) {
  return (
    <span
      className={cn(
        "inline-flex items-center gap-1 rounded border px-1.5 py-0.5 text-[10px] uppercase tracking-wider",
        TONE_CHIP[tone],
        pulse ? "animate-pulse" : null,
        className,
      )}
    >
      {children}
    </span>
  );
}

/** 空值（位表未載入／欄缺失）一律顯示 —— ，唔准用 0 頂替。 */
export function dash(v: number | null | undefined, text?: (n: number) => string): string {
  if (v === null || v === undefined) return "—";
  return text ? text(v) : String(v);
}
