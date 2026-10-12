// 顯示 tab：「裝置顯示模擬器」——466×466 圓屏，畫韌體（src/NaviUI.cpp）會顯示嘅內容。
//
// 數據源：store.model（同儀表板同一份 raw76 反解），60 fps rAF 畫布。
// 動畫（充電彗星帶等）用本機單調時鐘；車況每 10 Hz 由引擎更新（model ref 換參照）。
import { useEffect, useMemo, useRef, useState } from "react";
import { Info, Monitor } from "lucide-react";
import { loadSprite } from "@/lib/hud/sim/sprites";
import { loadLvFont, setGlyphScale } from "@/lib/hud/sim/lvfont";
import { SIM_CANVAS_K, renderDisplay } from "@/lib/hud/sim/render";
import { SCREEN } from "@/lib/hud/sim/geom";
import type { SimFonts, SimSprites, SimState } from "@/lib/hud/sim/viewctx";
import type { PanelModel } from "@/lib/hud/raw76/apply";
import { useHud } from "@/lib/hud/store";
import { cn } from "@/lib/utils";

const CARD = "rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3";

// 字型清單（vite firmwareAssets serve；lvfont.ts bit-pack 解析 ⇒ 同韌體同一張 glyph bitmap）
const FONT_URLS = {
  uni80: "/firmware/lv_font_uni_80.c",
  uni105: "/firmware/lv_font_uni_105.c",
  uni226: "/firmware/lv_font_uni_226.c",
  uni270: "/firmware/lv_font_uni_270.c",
  uni280: "/firmware/lv_font_uni_280.c",
  uni297: "/firmware/lv_font_uni_297.c",
  ms12: "/firmware/lv_font_montserrat_12.c",
  ms16: "/firmware/lv_font_montserrat_16.c",
  ms18: "/firmware/lv_font_montserrat_18.c",
  ms22: "/firmware/lv_font_montserrat_22.c",
  ms24: "/firmware/lv_font_montserrat_24.c",
  ms28: "/firmware/lv_font_montserrat_28.c",
  ms48: "/firmware/lv_font_montserrat_48.c",
} as const;

interface Assets {
  fonts: SimFonts;
  sprites: SimSprites;
}

export default function DisplayTab() {
  const model = useHud((s) => s.model.model);
  const connected = useHud((s) => s.conn.status === "connected");
  const canvasRef = useRef<HTMLCanvasElement>(null);
  const [assets, setAssets] = useState<Assets | null>(null);
  const [assetErr, setAssetErr] = useState<string | null>(null);

  // 60 fps loop 讀 ref，唔靠 re-render（10 Hz model 更新唔准重建 canvas）
  const modelRef = useRef<PanelModel>(model);
  modelRef.current = model;
  const connRef = useRef(connected);
  connRef.current = connected;
  const assetsRef = useRef<Assets | null>(assets);
  assetsRef.current = assets;
  const stateRef = useRef<SimState>({ hasEverLinked: false });

  useEffect(() => {
    let dead = false;
    setGlyphScale(SIM_CANVAS_K);
    const fontEntries = Object.entries(FONT_URLS).map(async ([key, url]) => {
      const font = await loadLvFont(url, key);
      return [key, font] as const;
    });
    Promise.all([
      Promise.all(fontEntries).then((entries) => Object.fromEntries(entries) as unknown as SimFonts),
      loadSprite("/firmware/lv_bg_neon_car.c", false).catch(() => null),
      loadSprite("/firmware/lv_icon_lightning_64.c", true).catch(() => null),
      loadSprite("/firmware/lv_ic_fan.c", false).catch(() => null),
      loadSprite("/firmware/lv_ic_sun.c", false).catch(() => null),
    ])
      .then(([fonts, neonCar, lightning64, fanIc, sunIc]) => {
        if (!dead) setAssets({ fonts, sprites: { neonCar, lightning64, fanIc, sunIc } });
      })
      .catch((e: unknown) => {
        if (!dead) setAssetErr(e instanceof Error ? e.message : String(e));
      });
    return () => { dead = true; };
  }, []);

  useEffect(() => {
    const cv = canvasRef.current;
    if (!cv) return;
    cv.width = SCREEN * SIM_CANVAS_K;
    cv.height = SCREEN * SIM_CANVAS_K;
    const ctx = cv.getContext("2d");
    if (!ctx) return;
    let raf = 0;
    const draw = () => {
      ctx.setTransform(SIM_CANVAS_K, 0, 0, SIM_CANVAS_K, 0, 0);
      const a = assetsRef.current;
      if (a) {
        renderDisplay(ctx, {
          model: modelRef.current,
          now: performance.now(),
          connected: connRef.current,
          fonts: a.fonts,
          sprites: a.sprites,
          state: stateRef.current,
        });
      }
      raf = requestAnimationFrame(draw);
    };
    draw();
    return () => cancelAnimationFrame(raf);
  }, []);

  return (
    <div className="flex flex-col gap-3 xl:flex-row">
      {/* 圓屏本體 */}
      <div className="flex shrink-0 items-start justify-center xl:justify-start">
        <div className="relative">
          <div className="size-[min(78vw,560px)] xl:size-[min(64vh,560px)]">
            {/* 面板外框（AMOLED 黑殼感） */}
            <div className="absolute inset-0 rounded-full border border-[#2a3644] bg-black shadow-[0_0_0_6px_#0a0d11,0_0_60px_rgba(34,211,238,0.06)]" />
            <canvas
              ref={canvasRef}
              className="absolute inset-0 size-full rounded-full"
              style={{ imageRendering: "auto" }}
            />
            {assetErr && (
              <div className="absolute inset-x-6 bottom-6 rounded border border-[#f87171]/40 bg-[#1a0b0b] p-2 text-center font-mono text-[10px] text-[#f87171]">
                資產載入失敗：{assetErr}
              </div>
            )}
          </div>
        </div>
      </div>

      {/* 側欄：模式＋講明呢個工具畫緊乜 */}
      <div className="flex min-w-0 flex-1 flex-col gap-3">
        <ModeCard model={model} connected={connected} />
        <FieldsCard model={model} />
        <div className={cn(CARD, "text-[11px] leading-[1.6] text-[#8b98a5]")}>
          <div className="mb-1 flex items-center gap-1.5 text-[#e6edf3]">
            <Info className="size-3.5" />
            模擬器範圍（v1）
          </div>
          <ul className="list-inside list-disc space-y-0.5">
            <li>已移植：充電版面＋Loading（P 檔）——時鐘／SOC＋閃電／續航／狀態字／充電環（靜態弧＋彗星帶）</li>
            <li>背景車圖＝韌體 <span className="font-mono">lv_bg_neon_car.c</span>（465×465 @0,0）；文字＝LVGL 字型 .c 逐位反解（同實機同一張 glyph bitmap）</li>
            <li>驅動版面／光毯／警示弧／倒車視圖等跟住規格陸續補——未移植嘅一律唔畫</li>
          </ul>
        </div>
      </div>
    </div>
  );
}

function ModeCard({ model, connected }: { model: PanelModel; connected: boolean }) {
  const mode = useMemo(() => {
    // NaviUI.cpp L340-342 charge_view_active：isChargingNow || chargeStatus ∈ [1..5]
    if (model.isChargingNow || (model.chargeStatusCode >= 1 && model.chargeStatusCode <= 5)) {
      return "充電版面";
    }
    return `驅動版面（${model.gear} 檔，未移植）`;
  }, [model.gear, model.isChargingNow, model.chargeStatusCode]);
  return (
    <div className={cn(CARD, "flex items-center gap-2")}>
      <Monitor className="size-4 text-[#22d3ee]" />
      <span className="text-xs text-[#e6edf3]">{mode}</span>
      <span
        className={cn(
          "ml-auto rounded border px-1.5 py-0.5 font-mono text-[10px]",
          connected
            ? "border-[#34d399]/40 bg-[#34d399]/10 text-[#34d399]"
            : "border-[#55606d]/40 bg-[#55606d]/10 text-[#8b98a5]",
        )}
      >
        {connected ? "車況在流（10 Hz）" : "未連線（讀數凍結）"}
      </span>
    </div>
  );
}

function FieldsCard({ model }: { model: PanelModel }) {
  const rows: [string, string][] = [
    ["檔位", `${model.gear}（${model.gearBasis}）`],
    ["車速", `${model.speed} km/h`],
    ["SOC", `${model.batterySoc}%`],
    ["續航", model.remainRangeKm > 0 ? `${model.remainRangeKm} km` : "SNA"],
    ["充電", chargeText(model)],
    ["車鐘", `${String(model.hour).padStart(2, "0")}:${String(model.minute).padStart(2, "0")}`],
  ];
  return (
    <div className={CARD}>
      <div className="mb-1.5 text-[11px] uppercase tracking-wider text-[#7d8a99]">驅動本畫面嘅車況（raw76 反解）</div>
      <div className="grid grid-cols-2 gap-x-3 gap-y-1 font-mono text-[11px] tabular-nums">
        {rows.map(([k, v]) => (
          <div key={k} className="flex items-baseline justify-between gap-2 border-b border-[#141a22] pb-0.5">
            <span className="text-[#5c6975]">{k}</span>
            <span className="text-[#e6edf3]">{v}</span>
          </div>
        ))}
      </div>
    </div>
  );
}

function chargeText(m: PanelModel): string {
  const names = ["DISCONNECTED", "NO_POWER", "ABOUT_TO_CHARGE", "CHARGING", "COMPLETE", "STOPPED"];
  const code = m.chargeStatusCode <= 5 ? names[m.chargeStatusCode] : `code ${m.chargeStatusCode}`;
  // §111① chargingPowerKw＝固件同款 ΔkwhChargeTotal 差分（apply.ts）
  return m.isChargingNow
    ? `${code}・剩 ${m.chargeRemainMin} min・${m.chargingPowerKw.toFixed(1)} kW`
    : code;
}
