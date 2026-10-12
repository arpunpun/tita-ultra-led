// LedStrip — 48 段燈帶示意（韌體鏡像幀用；本工具唔連 BLE，純視覺化）。
//
// zone 語義照 LedLink.cpp kPresets：0 FULL 全條、1 LEFT 只亮左半、2 RIGHT 只亮右半；
// 其餘 zone（CENTER/FRONT/REAR）效果幀其實唔落 zone，照全條處理。
import type { RGB } from "@/lib/hud/zengge/encode";
import { cn } from "@/lib/utils";

export function LedStrip({
  color, zone, brightness, segments = 48, className,
}: {
  /** null ＝ 熄（無色）。 */
  color: RGB | null;
  /** ZenggeZone：0 FULL／1 LEFT／2 RIGHT（其餘當 FULL）。 */
  zone: number;
  /** 0..100（鏡像 bri；效果幀硬寫 0x32＝50）。 */
  brightness: number;
  segments?: number;
  className?: string;
}) {
  const lit = color !== null && brightness > 0;
  const rgbCss = color ? `rgb(${color[0]},${color[1]},${color[2]})` : "transparent";
  const dim = 0.15 + 0.85 * Math.min(1, Math.max(0, brightness / 100));
  return (
    <div className={cn("flex gap-[2px] rounded-md border border-[#1c2530] bg-[#07090c] p-1.5", className)}>
      {Array.from({ length: segments }, (_, i) => {
        const leftHalf = i < segments / 2;
        const segLit = lit && (zone === 1 ? leftHalf : zone === 2 ? !leftHalf : true);
        return (
          <span
            key={i}
            className="h-4 min-w-0 flex-1 rounded-[2px]"
            style={segLit ? { backgroundColor: rgbCss, opacity: dim } : { backgroundColor: "#161d26" }}
          />
        );
      })}
    </div>
  );
}
