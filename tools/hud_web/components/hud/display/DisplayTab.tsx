// 顯示 tab：「裝置顯示模擬器」——466×466 圓屏，畫韌體（src/NaviUI.cpp）會顯示嘅內容。
//
// 數據源：store.model（同儀表板同一份 raw76 反解），60 fps rAF 畫布。
// 動畫（充電彗星帶等）用本機單調時鐘；車況每 10 Hz 由引擎更新（model ref 換參照）。
import { useEffect, useMemo, useRef, useState } from "react";
import { Info, Monitor } from "lucide-react";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { Switch } from "@/components/ui/switch";
import { getEngine } from "@/lib/hud/engine/instance";
import { loadSprite } from "@/lib/hud/sim/sprites";
import { loadLvFont, setGlyphScale, type LvFont } from "@/lib/hud/sim/lvfont";
import { SIM_CANVAS_K, renderDisplay } from "@/lib/hud/sim/render";
import { SCREEN } from "@/lib/hud/sim/geom";
import type { SimFonts, SimSprites, SimState } from "@/lib/hud/sim/viewctx";
import type { PanelModel } from "@/lib/hud/raw76/apply";
import { store, useHud } from "@/lib/hud/store";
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
  // §S7 中文庫（歌名／天氣／行程全部食呢兩粒；缺字 ⇒ 同板一樣食 placeholder 方框）
  cjk16: "/firmware/lv_font_cjk_16.c",
  cjk12: "/firmware/lv_font_cjk_12.c",
} as const;

interface Assets {
  fonts: SimFonts;
  sprites: SimSprites;
}

export default function DisplayTab() {
  const model = useHud((s) => s.model.model);
  const connected = useHud((s) => s.conn.status === "connected");
  const navi = useHud((s) => s.navi.feed);
  const canvasRef = useRef<HTMLCanvasElement>(null);
  const [assets, setAssets] = useState<Assets | null>(null);
  const [assetErr, setAssetErr] = useState<string | null>(null);

  // 60 fps loop 讀 ref，唔靠 re-render（10 Hz model 更新唔准重建 canvas）
  const modelRef = useRef<PanelModel>(model);
  modelRef.current = model;
  const connRef = useRef(connected);
  connRef.current = connected;
  // ANCS 信箱快照（§S5/§S6 數據源）：只喺注入嗰一刻換物件 ⇒ 60 fps loop 照讀 ref
  const naviRef = useRef(navi);
  naviRef.current = navi;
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
          navi: naviRef.current,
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
        <NaviInjectCard cjk16={assets?.fonts.cjk16 ?? null} connected={connected} />
        <div className={cn(CARD, "text-[11px] leading-[1.6] text-[#8b98a5]")}>
          <div className="mb-1 flex items-center gap-1.5 text-[#e6edf3]">
            <Info className="size-3.5" />
            模擬器範圍（v1）
          </div>
          <ul className="list-inside list-disc space-y-0.5">
            <li>已移植：充電版面＋Loading（P 檔）——時鐘／SOC＋閃電／續航／狀態字／充電環（靜態弧＋彗星帶）</li>
            <li>已移植：驅動版面（車速 Tile／光毯／羅盤／胎壓膠囊／溫度膠囊／AP 帶／BSM）＋§S3 G 值球＋§S5 黑膠・膠囊＋§S6 簡報卡</li>
            <li>背景車圖＝韌體 <span className="font-mono">lv_bg_neon_car.c</span>（465×465 @0,0）；文字＝LVGL 字型 .c 逐位反解（同實機同一張 glyph bitmap）</li>
            <li>倒車視圖等跟住規格陸續補——未移植嘅一律唔畫</li>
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

// ---------------------------------------------------------------- §S5/§S6 注入面板
//
// 點解要專門一格：呢兩條命令嘅 payload 係 UTF-8 文字，而三件事全部喺「送出去之前」就
// 算得出 ⇒ 枱架唔使靠「睇板猜」（同 tools/hud_simulator.py §S8 tab 一條規，紅線 8）：
//   ① 整條線嘅 byte 數：板上 `s_cmdBuf[96]`（TeslaSerial.cpp:291），超閾值係**成條丟掉**
//      ＋印 "too long, discarded"（:570），唔係截尾 ⇒ 睺落「冇反應」其實係冇送；
//   ② 欄位分隔符：`~MEDIA` 五欄**一律** `|`（NaviANCS.cpp 分段迴圈只認 `|`），寫 `,` 就讀錯位；
//   ③ 板上畫唔畫到呢粒字：`lv_font_cjk_16` 係 Noto Sans TC **子集**，缺字食 LVGL 空心方框
//      （紅線 4）⇒ 缺字要喺呢度先講完，唔使上板先知。
// ⚠ 只有 `HUD_DEBUG_UI=1` 嘅 `-navi` 映像先食呢兩條命令：`~` 通道本身閘喺 TeslaSerial.cpp:281，
//   命令名再閘喺 `#if HUD_NAV_ANCS`（:415-428）⇒ 日常映像連命令名都唔識。
const CMD_BYTE_CAP = 95; // sizeof(s_cmdBuf)-1（超咗就係上面①）

const MEDIA_PRESETS: { label: string; title: string; artist: string }[] = [
  { label: "全中文（字庫內）", title: "知足", artist: "五月天" },
  { label: "冇歌手（空段照留）", title: "Bohemian Rhapsody", artist: "" },
  { label: "缺字示範（板上食方框）", title: "孤勇者", artist: "陳奕迅" },
  { label: "超 95 B（板上成條丟）", title: "月亮代表我的心".repeat(5), artist: "五月天" },
];

const utf8Bytes = (s: string): number => new TextEncoder().encode(s).length;

/** 缺字清單（照 `cjk16` 嘅 SPARSE_TINY cmap 逐粒查＝同板同一份 unicode_list ⇒ 判詞可對帳）。
 *  控制字符跳過：LVGL 對 <0x20 直接唔畫框（lv_draw_sw_letter.c:100-103），唔算缺字。 */
function missingGlyphs(font: LvFont | null, s: string): string {
  if (!font) return "";
  const miss = new Set<string>();
  for (const ch of Array.from(s)) {
    const cp = ch.codePointAt(0) ?? 0;
    if (cp < 0x20) continue;
    if (font.gidOf(cp) === 0) miss.add("U+" + cp.toString(16).toUpperCase().padStart(4, "0"));
  }
  return Array.from(miss).join(" ");
}

function NaviInjectCard({ cjk16, connected }: { cjk16: LvFont | null; connected: boolean }) {
  const feed = useHud((s) => s.navi.feed);
  const verdict = useHud((s) => s.navi.verdict);
  const [title, setTitle] = useState("初雪");
  const [artist, setArtist] = useState("Yirumi");
  const [durS, setDurS] = useState("240");
  const [status, setStatus] = useState("1");
  const [withElapsed, setWithElapsed] = useState(true);
  const [elapsedS, setElapsedS] = useState("60");
  const [weather, setWeather] = useState("26°C 多雲");
  const [schedule, setSchedule] = useState("15:30 專案會議");
  const [rawBriefLine, setRawBriefLine] = useState(false); // 打嘅係整行（含 `[HUD]` 前綴）

  const mediaParts = [title, artist, durS, status];
  if (withElapsed) mediaParts.push(elapsedS);
  const mediaLine = "~MEDIA=" + mediaParts.join("|");
  const briefLine = rawBriefLine
    ? "~HUDB=" + weather
    : `~HUDB=[HUD] ${weather} | ${schedule}`;

  // 送出去之前就把判詞講完：byte 超閾／缺字／固件會唔會升 seq
  const mediaBytes = utf8Bytes(mediaLine);
  const briefBytes = utf8Bytes(briefLine);
  const mediaMiss = missingGlyphs(cjk16, title + artist);
  const briefMiss = missingGlyphs(cjk16, weather + schedule);

  const fire = (line: string, kind: "media" | "brief"): void => {
    const now = performance.now();
    const v =
      kind === "media"
        ? store.injectMediaLine(line, now)
        : store.injectBriefLine(line, now);
    const eng = getEngine();
    if (connected && eng) eng.sendCommand(line); // 有真板 ⇒ 同一條線落串口，由固件自己再解一次
    store.pushLog("cmd", `注入(${kind}) ${line} ⇒ ${v}`, now);
  };

  // 一鍵示範：改檔位＋送兩條（優先序「簡報 > 黑膠/膠囊 > 車圖」——P 檔 12 s 內睇到簡報蓋住黑膠）
  const demoP = (): void => {
    store.editFields({ gear: 1, uiSpeed: 0, vehicleHoldTelltaleOn: 0 });
    fire(mediaLine, "media");
    fire(briefLine, "brief");
  };
  const demoD = (): void => {
    store.editFields({ gear: 4, uiSpeed: 60, vehicleHoldTelltaleOn: 0 });
    fire(mediaLine, "media");
    fire(briefLine, "brief");
  };

  const lineCls = "font-mono text-[10px] leading-[1.5] break-all";
  return (
    <div className={CARD}>
      <div className="mb-1.5 text-[11px] uppercase tracking-wider text-[#7d8a99]">
        ANCS/AMS 注入（§S5 播歌・§S6 簡報）
      </div>
      <p className="mb-2 text-[10px] leading-[1.5] text-[#8b98a5]">
        呢度寫嘅字直接落枱架信箱（=板上 Core 0 回調寫入嘅同一個快照）；連線時另外把同一條線送落串口。
        行 cap {CMD_BYTE_CAP} B ⇒ 超咗板上<span className="text-[#f87171]">成條丟掉</span>（唔係截尾）。
      </p>

      {/* ---- ~MEDIA= ---- */}
      <div className="mb-2 grid grid-cols-2 gap-1.5">
        <label className="flex flex-col gap-1 text-[10px] text-[#5c6975]">
          歌名
          <Input className="h-7 text-[11px]" value={title} onChange={(e) => setTitle(e.target.value)} />
        </label>
        <label className="flex flex-col gap-1 text-[10px] text-[#5c6975]">
          歌手
          <Input className="h-7 text-[11px]" value={artist} onChange={(e) => setArtist(e.target.value)} />
        </label>
        <label className="flex flex-col gap-1 text-[10px] text-[#5c6975]">
          時長秒
          <Input className="h-7 text-[11px]" value={durS} onChange={(e) => setDurS(e.target.value)} />
        </label>
        <label className="flex flex-col gap-1 text-[10px] text-[#5c6975]">
          狀態（0 未知/1 播放/2 暫停/3 停止）
          <Input className="h-7 text-[11px]" value={status} onChange={(e) => setStatus(e.target.value)} />
        </label>
        <label className="flex flex-col gap-1 text-[10px] text-[#5c6975]">
          已播秒（唔帶 ⇒ 只送四欄）
          <Input
            className="h-7 text-[11px]"
            value={elapsedS}
            disabled={!withElapsed}
            onChange={(e) => setElapsedS(e.target.value)}
          />
        </label>
        <label className="flex items-end gap-2 pb-1 text-[10px] text-[#5c6975]">
          <Switch size="sm" checked={withElapsed} onCheckedChange={setWithElapsed} />
          帶已播秒
        </label>
      </div>
      <div className={cn(lineCls, mediaBytes > CMD_BYTE_CAP ? "text-[#f87171]" : "text-[#e6edf3]")}>
        {mediaLine}　<span className="text-[#5c6975]">{mediaBytes} B</span>
      </div>
      {mediaMiss && <div className={cn(lineCls, "text-[#f87171]")}>缺字：{mediaMiss}</div>}
      <div className="mb-2 flex flex-wrap gap-1.5">
        <Button size="sm" className="h-7 text-[11px]" onClick={() => fire(mediaLine, "media")}>
          發送 ~MEDIA=
        </Button>
        {MEDIA_PRESETS.map((p) => (
          <Button
            key={p.label}
            size="sm"
            variant="outline"
            className="h-7 text-[10px]"
            onClick={() => {
              setTitle(p.title);
              setArtist(p.artist);
            }}
          >
            {p.label}
          </Button>
        ))}
      </div>

      {/* ---- ~HUDB= ---- */}
      <div className="mb-2 grid grid-cols-2 gap-1.5">
        <label className="flex flex-col gap-1 text-[10px] text-[#5c6975]">
          {rawBriefLine ? "整行（含 [HUD] 前綴／全形【HUD】）" : "天氣"}
          <Input className="h-7 text-[11px]" value={weather} onChange={(e) => setWeather(e.target.value)} />
        </label>
        <label className={cn("flex flex-col gap-1 text-[10px] text-[#5c6975]", rawBriefLine && "opacity-40")}>
          行程
          <Input
            className="h-7 text-[11px]"
            value={schedule}
            disabled={rawBriefLine}
            onChange={(e) => setSchedule(e.target.value)}
          />
        </label>
        <label className="col-span-2 flex items-center gap-2 text-[10px] text-[#5c6975]">
          <Switch size="sm" checked={rawBriefLine} onCheckedChange={setRawBriefLine} />
          我打嘅係整行 ⇒ 唔再自動砌前綴（用嚟試「冇前綴⇒唔屬簡報路」呢條路）
        </label>
      </div>
      <div className={cn(lineCls, briefBytes > CMD_BYTE_CAP ? "text-[#f87171]" : "text-[#e6edf3]")}>
        {briefLine}　<span className="text-[#5c6975]">{briefBytes} B</span>
      </div>
      {briefMiss && <div className={cn(lineCls, "text-[#f87171]")}>缺字：{briefMiss}</div>}
      <div className="mb-2 flex flex-wrap gap-1.5">
        <Button size="sm" className="h-7 text-[11px]" onClick={() => fire(briefLine, "brief")}>
          發送 ~HUDB=
        </Button>
        <Button size="sm" variant="outline" className="h-7 text-[10px]"
          onClick={() => setSchedule("")}>
          得天氣（驗單行）
        </Button>
        <Button size="sm" variant="outline" className="h-7 text-[10px]"
          onClick={() => setWeather("")}>
          得行程
        </Button>
      </div>

      {/* ---- 一鍵示範 ---- */}
      <div className="flex flex-wrap gap-1.5">
        <Button size="sm" variant="outline" className="h-7 text-[10px]" onClick={demoP}>
          P 檔：黑膠＋簡報卡
        </Button>
        <Button size="sm" variant="outline" className="h-7 text-[10px]" onClick={demoD}>
          D 檔：膠囊＋簡報單行（借同一格）
        </Button>
      </div>

      {/* ---- 信箱現況＋判詞（seq 口徑同固件：內容冇變 ⇒ 唔升 seq ⇒ 唔會再彈）---- */}
      <div className="mt-2 grid grid-cols-2 gap-x-3 font-mono text-[10px] tabular-nums text-[#8b98a5]">
        <span>media seq={feed.media.seq} st={feed.media.status} du={feed.media.durationSec} el={feed.media.elapsedSec}</span>
        <span>brief seq={feed.brief.seq} w={feed.brief.weatherHit ? 1 : 0} s={feed.brief.scheduleHit ? 1 : 0}</span>
      </div>
      {cjk16 && (
        <div className="font-mono text-[10px] text-[#5c6975]">
          CJK 字庫：{cjk16.glyphCount - 1} 粒可查字符（另有 LVGL reserved gid 0；讀自 src/lv_font_cjk_16.c，唔係 cjk_chars.txt 嗰份輸入清單）
        </div>
      )}
      {verdict && <div className={cn(lineCls, "text-[#22d3ee]")}>⇒ {verdict}</div>}
    </div>
  );
}
