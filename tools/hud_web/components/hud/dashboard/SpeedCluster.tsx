// 車速叢集（頂部）：大車速＋檔位/HOLD＋車鐘＋里程。
// 口徑：model.speed 係韌體換算後嘅 km/h（distanceUnits 置位時 raw 係英里，
// 經 milesToKm 換算）；英制車喺呢度再顯示二次 mph，唔改主數字口徑。
import { memo } from "react";
import { cn } from "@/lib/utils";
import { Chip, Num } from "./Gauge";

export interface SpeedClusterProps {
  speed: number;
  speedRaw: number;
  /** 直接由實送幀解出嘅 uiSpeed raw（>510 = SNA 哨兵）。 */
  wireSpeedRaw: number | null;
  unitIsMph: boolean;
  gear: string;
  gearBasis: string;
  rawGear: number;
  isHold: boolean;
  hour: number;
  minute: number;
  second: number;
  timeStamp: number;
  odometerKm: number | null;
}

const GEAR_TONE: Record<string, string> = {
  P: "border-[#2b3644] text-[#8b98a5]",
  R: "border-[#fbbf24]/50 text-[#fbbf24]",
  N: "border-[#2b3644] text-[#e6edf3]",
  D: "border-[#22d3ee]/60 text-[#22d3ee]",
};

/** 檔位仲裁異常 basis（非 CAN-x 直通）＝協議層有話要講，用琥珀標出。 */
const isBasisAnomaly = (basis: string) => !basis.startsWith("CAN-");

export const SpeedCluster = memo(function SpeedCluster({
  speed,
  speedRaw,
  wireSpeedRaw,
  unitIsMph,
  gear,
  gearBasis,
  rawGear,
  isHold,
  hour,
  minute,
  second,
  timeStamp,
  odometerKm,
}: SpeedClusterProps) {
  const mph = Math.round(speed / 1.609344);
  const wireSna = wireSpeedRaw !== null && wireSpeedRaw > 510;
  const p2 = (n: number) => String(n).padStart(2, "0");

  return (
    <div className="flex flex-wrap items-end justify-between gap-x-8 gap-y-4">
      <div className="flex items-end gap-3">
        <Num className="text-6xl leading-none text-[#22d3ee] md:text-7xl">{speed}</Num>
        <div className="flex flex-col gap-1 pb-1">
          <span className="text-[11px] uppercase tracking-wider text-[#7d8a99]">km/h</span>
          {unitIsMph ? (
            <Chip tone="cyan">車設英制 ≈ {mph} mph</Chip>
          ) : (
            <span className="text-[10px] uppercase tracking-wider text-[#5b6673]">公制</span>
          )}
          <Num className="text-[10px] text-[#5b6673]">raw {speedRaw}（511=SNA）</Num>
        </div>
        {wireSna ? (
          <Chip tone="warn" pulse className="mb-2">
            幀內 SNA・保持上一有效值
          </Chip>
        ) : null}
      </div>

      <div className="flex items-end gap-3">
        <div
          className={cn(
            "flex h-16 w-14 items-center justify-center rounded-md border bg-[#0b1016]/60",
            GEAR_TONE[gear] ?? GEAR_TONE.P,
          )}
        >
          <Num className="text-3xl leading-none">{gear}</Num>
        </div>
        <div className="flex flex-col gap-1 pb-1">
          <span className="text-[11px] uppercase tracking-wider text-[#7d8a99]">檔位</span>
          <Num
            className={cn("text-[10px]", isBasisAnomaly(gearBasis) ? "text-[#fbbf24]" : "text-[#8b98a5]")}
          >
            {gearBasis}
          </Num>
          <Num className="text-[10px] text-[#5b6673]">rawGear {rawGear}</Num>
        </div>
        <Chip tone={isHold ? "warn" : "muted"} pulse={isHold} className="mb-1">
          HOLD
        </Chip>
      </div>

      <div className="flex flex-col items-end gap-1">
        <div className="flex items-baseline gap-2">
          <span className="text-[10px] uppercase tracking-wider text-[#7d8a99]">里程 odometer</span>
          <Num className="text-2xl text-[#e6edf3]">
            {odometerKm === null ? "—" : odometerKm.toLocaleString("en-US")}
          </Num>
          <span className="text-[10px] text-[#7d8a99]">km</span>
        </div>
        <div className="flex items-baseline gap-2">
          <span className="text-[10px] uppercase tracking-wider text-[#7d8a99]">車鐘 +8</span>
          <Num className="text-sm text-[#e6edf3]">
            {p2(hour)}:{p2(minute)}:{p2(second)}
          </Num>
        </div>
        <Num className="text-[10px] text-[#5b6673]">timeStamp {timeStamp}</Num>
      </div>
    </div>
  );
});
