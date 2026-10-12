// LedTab — Zengge 燈帶台：A 手動合成器／B 韌體鏡像（實時）／C 觸發表／D 預設→訊號對照。
//
// WHY 呢版永遠唔會真連燈帶：本工具冇 BLE 通道；所有幀都用**韌體同一批 encoder 函式**
// （zenggeEncodeFrame 家族）砌出嚟做「應送幀」參考 —— 攞去同實車行為（熄燈／色停滯）
// 對帳。鏡像（model.ledTx）係引擎每 tick 用 LedMappingEngine 跑出嚟嘅同一路結果。
//
// 效能：成個 tab 只有 Mirror 區訂閱 model.ledTx（10 Hz）；Composer／觸發表／對照表
// 全部 memo 冇 props（或只有 activeFx），唔會跟住 tick 重畫。
import { memo, useMemo, useState, type ReactNode } from "react";
import { TriangleAlert } from "lucide-react";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import {
  Select, SelectContent, SelectItem, SelectTrigger, SelectValue,
} from "@/components/ui/select";
import { Slider } from "@/components/ui/slider";
import {
  LED_COLORS, ZenggeEffect, ZENGGE_EFFECT_NAMES, ZENGGE_PRESETS, ZENGGE_ZONE_NAMES,
  chargeLedColor, hexLine, zenggeEncodeColor, zenggeEncodeEffectPreset,
  zenggeEncodePowerOff, zenggeEncodePowerOn, zenggeEncodeStaticHsv, type RGB,
} from "@/lib/hud/zengge/encode";
import { LED_PRIORITY, SENT_SOLID, SENT_STOP, type LedStanding, type LedTx } from "@/lib/hud/zengge/mapping";
import { LED_EFFECT_PRESETS } from "@/lib/hud/scenes/presets";
import { useHud } from "@/lib/hud/store";
import { cn } from "@/lib/utils";
import { LedStrip } from "./LedStrip";

// —— 小工具：Zengge hue 係非標準分段（Red 0°→0、Green 120°→0x3C、Blue 240°→0xAA），
//    畫色板要反推角度先似樣。 ——
function zenggeHueToDeg(h: number): number {
  if (h < 60) return h * 2;
  if (h < 170) return 120 + ((h - 60) * 120) / 110;
  return 240 + ((h - 170) * 120) / 85;
}

function zenggeHsvToRgb(h: number, s: number, v: number): RGB {
  const deg = zenggeHueToDeg(h & 0xff) % 360;
  const sf = s / 100;
  const vf = v / 100;
  const c = vf * sf;
  const x = c * (1 - Math.abs(((deg / 60) % 2) - 1));
  const m = vf - c;
  const t: [number, number, number] =
    deg < 60 ? [c, x, 0] : deg < 120 ? [x, c, 0] : deg < 180 ? [0, c, x]
      : deg < 240 ? [0, x, c] : deg < 300 ? [x, 0, c] : [c, 0, x];
  return [Math.round((t[0] + m) * 255), Math.round((t[1] + m) * 255), Math.round((t[2] + m) * 255)];
}

const rgbCss = (c: RGB | null): string => (c ? `rgb(${c[0]},${c[1]},${c[2]})` : "#161d26");

function Swatch({ color, className }: { color: RGB | null; className?: string }) {
  return (
    <span
      className={cn("inline-block size-4 shrink-0 rounded-[3px] border border-[#1c2530]", className)}
      style={{ backgroundColor: rgbCss(color) }}
      title={color ? `rgb(${color.join(",")})` : "無色"}
    />
  );
}

// ---------------------------------------------------------------- A 手動合成器

type ComposerMode = "effect" | "color" | "hsv" | "on" | "off";

const MODES: { m: ComposerMode; label: string }[] = [
  { m: "effect", label: "效果幀" },
  { m: "color", label: "直接色 3B A1" },
  { m: "hsv", label: "靜態 HSV" },
  { m: "on", label: "開燈 3B 23" },
  { m: "off", label: "熄燈 3B 24" },
];

const Composer = memo(function Composer() {
  const [mode, setMode] = useState<ComposerMode>("effect");
  const [fx, setFx] = useState<number>(ZenggeEffect.CHARGE_FLOW);
  const [zone, setZone] = useState(0);
  const [rgb, setRgb] = useState<RGB>([...LED_COLORS.Green] as RGB);
  const [bri, setBri] = useState(0x32);
  const [soc, setSoc] = useState(60);
  const [hue, setHue] = useState(60);
  const [sat, setSat] = useState(100);
  const [val, setVal] = useState(100);
  const [seq, setSeq] = useState(0);

  const preview = useMemo(() => {
    if (mode === "effect") {
      const frame = zenggeEncodeEffectPreset(seq, fx, fx === ZenggeEffect.CHARGE_FLOW ? soc : null);
      const color: RGB | null =
        fx === ZenggeEffect.OFF ? [0, 0, 0]
          : fx === ZenggeEffect.CHARGE_FLOW ? chargeLedColor(soc)
            : (ZENGGE_PRESETS[fx]?.[1] ?? rgb);
      return { frame, color, note: "效果幀：亮度硬寫 0x32（唔食作曲器亮度）" };
    }
    if (mode === "color") {
      return { frame: zenggeEncodeColor(seq, rgb[0], rgb[1], rgb[2], bri), color: rgb, note: `直接色：亮度用你揀嘅 0x${bri.toString(16).toUpperCase()}` };
    }
    if (mode === "hsv") {
      return { frame: zenggeEncodeStaticHsv(seq, hue, sat, val, bri), color: zenggeHsvToRgb(hue, sat, val), note: "靜態 HSV 3B A1（色板係近似反推）" };
    }
    if (mode === "on") {
      return { frame: zenggeEncodePowerOn(seq, bri), color: rgb, note: `開燈 3B 23：bri 落 payload（0x${bri.toString(16).toUpperCase()}）` };
    }
    return { frame: zenggeEncodePowerOff(seq), color: null, note: "熄燈 3B 24：全 payload 0" };
  }, [mode, fx, rgb, bri, soc, hue, sat, val, seq]);

  return (
    <section className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
      <header className="mb-2 flex flex-wrap items-center justify-between gap-2">
        <h3 className="text-[11px] uppercase tracking-wider text-[#7d8a99]">A · 手動合成器（韌體同一批 encoder）</h3>
        <span className="flex items-center gap-2 font-mono text-[10px] text-[#5c6975]">
          seq
          <Input
            type="number"
            min={0}
            max={255}
            value={seq}
            onChange={(e) => setSeq(Math.max(0, Math.min(255, Number(e.target.value) || 0)))}
            className="h-6 w-[64px] px-1.5 font-mono text-[11px] tabular-nums"
          />
          <Button
            variant="outline"
            size="sm"
            className="h-6 border-[#1c2530] bg-transparent px-1.5 text-[10px] text-[#8b98a5] hover:bg-[#161d26]"
            onClick={() => setSeq((s) => (s + 1) & 0xff)}
          >
            +1
          </Button>
        </span>
      </header>

      <div className="mb-2 flex flex-wrap items-center gap-1.5">
        {MODES.map(({ m, label }) => (
          <Button
            key={m}
            variant="outline"
            size="sm"
            onClick={() => setMode(m)}
            className={cn(
              "h-7 border-[#1c2530] bg-transparent px-2 text-[11px]",
              mode === m ? "border-[#22d3ee] text-[#22d3ee]" : "text-[#8b98a5] hover:bg-[#161d26]",
            )}
          >
            {label}
          </Button>
        ))}
      </div>

      <div className="grid gap-3 lg:grid-cols-[minmax(0,1fr)_minmax(0,340px)]">
        <div className="space-y-2.5">
          {mode === "effect" && (
            <>
              <Row label="效果">
                <Select value={String(fx)} onValueChange={(v) => setFx(Number(v))}>
                  <SelectTrigger size="sm" className="h-7 w-full max-w-[300px] font-mono text-[11px]">
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    {Object.entries(ZENGGE_EFFECT_NAMES).map(([id, name]) => (
                      <SelectItem key={id} value={id} className="font-mono text-[11px]">
                        {id} {name}
                        {ZENGGE_PRESETS[Number(id)] && (
                          <span className="ml-1 text-[#5c6975]">（預設色 {ZENGGE_PRESETS[Number(id)][1].join(",")}）</span>
                        )}
                      </SelectItem>
                    ))}
                  </SelectContent>
                </Select>
              </Row>
              <Row label="zone">
                <Select value={String(zone)} onValueChange={(v) => setZone(Number(v))}>
                  <SelectTrigger size="sm" className="h-7 w-[160px] font-mono text-[11px]">
                    <SelectValue />
                  </SelectTrigger>
                  <SelectContent>
                    {Object.entries(ZENGGE_ZONE_NAMES).map(([id, name]) => (
                      <SelectItem key={id} value={id} className="font-mono text-[11px]">
                        {id} {name}
                      </SelectItem>
                    ))}
                  </SelectContent>
                </Select>
                <span className="text-[10px] text-[#5c6975]">
                  zone 唔落幀（韌體 encodeEffectPreset 只出 3B A1 靜態色）—— 淨係示意鏡像版
                </span>
              </Row>
              {fx === ZenggeEffect.CHARGE_FLOW && (
                <Row label="SOC（CHARGE_FLOW）">
                  <Slider min={0} max={100} step={1} value={[soc]} onValueChange={(v) => setSoc(v[0] ?? soc)} className="min-w-[120px] flex-1" />
                  <span className="w-10 text-right font-mono text-[11px] tabular-nums text-[#e6edf3]">{soc}</span>
                  <Swatch color={chargeLedColor(soc)} />
                  <span className="text-[10px] text-[#5c6975]">≤8 紅／≤20 黃／&gt;20 綠</span>
                </Row>
              )}
            </>
          )}

          {(mode === "color" || mode === "hsv" || mode === "on") && (
            <>
              {mode !== "hsv" ? (
                <Row label="色板">
                  <span className="flex flex-wrap items-center gap-1">
                    {Object.entries(LED_COLORS).map(([name, c]) => (
                      <button
                        key={name}
                        type="button"
                        title={name}
                        onClick={() => setRgb([...c] as RGB)}
                        className={cn(
                          "size-5 rounded-[3px] border",
                          rgb[0] === c[0] && rgb[1] === c[1] && rgb[2] === c[2]
                            ? "border-[#22d3ee]" : "border-[#1c2530]",
                        )}
                        style={{ backgroundColor: rgbCss(c as RGB) }}
                      />
                    ))}
                  </span>
                </Row>
              ) : null}
              {mode !== "hsv" ? (
                (["R", "G", "B"] as const).map((ch, i) => (
                  <Row key={ch} label={ch}>
                    <Slider
                      min={0}
                      max={255}
                      step={1}
                      value={[rgb[i] ?? 0]}
                      onValueChange={(v) => setRgb((cur) => {
                        const next = [...cur] as RGB;
                        next[i] = v[0] ?? next[i];
                        return next;
                      })}
                      className="min-w-[120px] flex-1"
                    />
                    <span className="w-10 text-right font-mono text-[11px] tabular-nums text-[#e6edf3]">{rgb[i] ?? 0}</span>
                  </Row>
                ))
              ) : (
                <>
                  <Row label="H（0..255）">
                    <Slider min={0} max={255} step={1} value={[hue]} onValueChange={(v) => setHue(v[0] ?? hue)} className="min-w-[120px] flex-1" />
                    <span className="w-10 text-right font-mono text-[11px] tabular-nums text-[#e6edf3]">{hue}</span>
                  </Row>
                  <Row label="S（0..100）">
                    <Slider min={0} max={100} step={1} value={[sat]} onValueChange={(v) => setSat(v[0] ?? sat)} className="min-w-[120px] flex-1" />
                    <span className="w-10 text-right font-mono text-[11px] tabular-nums text-[#e6edf3]">{sat}</span>
                  </Row>
                  <Row label="V（0..100）">
                    <Slider min={0} max={100} step={1} value={[val]} onValueChange={(v) => setVal(v[0] ?? val)} className="min-w-[120px] flex-1" />
                    <span className="w-10 text-right font-mono text-[11px] tabular-nums text-[#e6edf3]">{val}</span>
                  </Row>
                </>
              )}
            </>
          )}

          <Row label="亮度 bri">
            <Slider min={0} max={100} step={1} value={[bri]} onValueChange={(v) => setBri(v[0] ?? bri)} className="min-w-[120px] flex-1" />
            <span className="w-16 text-right font-mono text-[11px] tabular-nums text-[#e6edf3]">
              {bri} (0x{bri.toString(16).toUpperCase()})
            </span>
            <span className="text-[10px] text-[#5c6975]">效果幀唔食（硬寫 0x32）；3B A1／3B 23 先食</span>
          </Row>
        </div>

        {/* —— 實時預覽 —— */}
        <div className="rounded-md border border-[#1c2530] bg-[#07090c] p-3">
          <div className="mb-2 flex items-center gap-3">
            <Swatch color={preview.color} className="size-9 rounded-md" />
            <div className="min-w-0">
              <div className="font-mono text-[11px] text-[#e6edf3]">
                {preview.frame.length > 0 ? `${preview.frame.length}B` : "0B（唔應該發生）"}
              </div>
              <div className="text-[10px] text-[#8b98a5]">{preview.note}</div>
            </div>
          </div>
          <div className="break-all rounded border border-[#1c2530] bg-[#0d1117] p-2 font-mono text-[10px] leading-relaxed text-[#e6edf3]">
            {preview.frame.length > 0 ? hexLine(preview.frame) : "（空幀）"}
          </div>
          <p className="mt-2 text-[10px] leading-relaxed text-[#5c6975]">
            工具唔連燈帶；呢個係韌體應送幀（LedLink.cpp encodeEffectPreset／encodeColor 同一路）。
            亮度註：效果幀內建 0x32 —— 實車睇落「暗一半」係正常。
          </p>
        </div>
      </div>
    </section>
  );
});

function Row({ label, children }: { label: string; children: ReactNode }) {
  return (
    <div className="flex flex-wrap items-center gap-2">
      <span className="w-[124px] shrink-0 text-[10px] uppercase tracking-wider text-[#7d8a99]">{label}</span>
      <span className="flex min-w-0 flex-1 flex-wrap items-center gap-2">{children}</span>
    </div>
  );
}

// ---------------------------------------------------------------- B 韌體鏡像

const KIND_LABEL: Record<LedTx["kind"], string> = {
  effect: "效果", solid: "恆亮", stop: "熄燈", brightness: "亮度", ping: "ping", "power-on": "開機",
};

/** 引擎 standing → 持續狀態視圖。韌體係「持續狀態機」：穩定之後冇變化 ⇒ 本 tick
 *  冇新幀；鏡像用 standing.lastFx 判現行狀態（0xff＝未定色／已熄；0xfe＝恆亮）。 */
function standingView(s: LedStanding | null) {
  if (!s || s.seq === 0) return { lit: false as const, dark: false, never: true };
  if (s.lastFx === SENT_STOP) return { lit: false as const, dark: true, never: false };
  const label = s.lastFx === SENT_SOLID ? "恆亮（氛圍）" : ZENGGE_EFFECT_NAMES[s.lastFx] ?? `fx ${s.lastFx}`;
  return { lit: true as const, dark: false, never: false, rgb: s.lastRgb, zone: s.lastZone, bri: s.lastBriSent, label };
}

const Mirror = memo(function Mirror({ ledTx, standing, connected }: {
  ledTx: LedTx[]; standing: LedStanding | null; connected: boolean;
}) {
  const tickEff = useMemo(
    () => [...ledTx].reverse().find((t) => t.kind === "effect" || t.kind === "solid" || t.kind === "brightness") ?? null,
    [ledTx],
  );
  const tickStop = ledTx.some((t) => t.kind === "stop");
  const fresh = tickEff !== null || tickStop;
  const sv = useMemo(() => standingView(standing), [standing]);

  return (
    <section className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
      <header className="mb-2 flex flex-wrap items-center justify-between gap-2">
        <h3 className="text-[11px] uppercase tracking-wider text-[#7d8a99]">B · 韌體鏡像（本 tick 應送幀）</h3>
        <span className="font-mono text-[10px] tabular-nums text-[#5c6975]">
          {ledTx.length} 幀{sv.lit && !fresh && connected ? " · 持續中" : ""}
        </span>
      </header>

      <LedStrip
        color={sv.lit ? sv.rgb : null}
        zone={sv.lit ? sv.zone : 0}
        brightness={sv.lit ? sv.bri : 0}
      />
      <div className="mt-1.5 flex flex-wrap items-center gap-x-4 gap-y-1 text-[10px] text-[#8b98a5]">
        {sv.lit ? (
          <>
            <span className="flex items-center gap-1.5">
              <Swatch color={sv.rgb} />
              <span className="font-mono">rgb(${sv.rgb.join(",")})</span>
            </span>
            <span className="font-mono">
              fx {tickEff?.fxName ?? sv.label}／zone {tickEff?.zone ?? sv.zone}／bri {tickEff?.bri ?? sv.bri}
            </span>
            {tickEff ? <span>{tickEff.reason}</span> : <span className="text-[#5c6975]">（持續中・本 tick 無新幀）</span>}
          </>
        ) : sv.dark ? (
          <span className="text-[#fbbf24]">現行狀態：熄燈（最後──3B 24）—— 條帶暗。</span>
        ) : (
          <span className="text-[#5c6975]">未送過幀</span>
        )}
      </div>

      <div className="mt-2 max-h-[240px] space-y-1.5 overflow-auto pr-1">
        {ledTx.length === 0 ? (
          <p className="rounded border border-[#1c2530] bg-[#07090c] p-2 text-[10px] text-[#5c6975]">
            {!connected
              ? "未連線——連接之後先知 LED 應送咩幀。"
              : sv.lit
                ? "本 tick 冇新幀：韌體保持上次效果（穩定態唔重發）；只有轉態（效果／亮度／熄燈）先出新幀。"
                : sv.dark
                  ? "本 tick 冇新幀；條帶維持熄燈（3B 24 已喺轉態一刻送出）。"
                  : "未送過任何幀——連接後等第一個效果觸發。"}
          </p>
        ) : (
          ledTx.map((t) => (
            <div key={`${t.seq}-${t.kind}`} className="rounded border border-[#1c2530] bg-[#07090c] p-2">
              <div className="flex flex-wrap items-center gap-2 text-[10px]">
                <Badge variant="outline" className="rounded px-1.5 py-0 font-mono text-[9px] text-[#8b98a5]">
                  {KIND_LABEL[t.kind]}
                </Badge>
                <span className="font-mono tabular-nums text-[#5c6975]">seq {t.seq}</span>
                {t.fxName && <span className="font-mono text-[#22d3ee]">fx {t.fxName}</span>}
                {t.rgb && (
                  <span className="flex items-center gap-1">
                    <Swatch color={t.rgb} className="size-3" />
                    <span className="font-mono text-[#8b98a5]">{t.rgb.join(",")}</span>
                  </span>
                )}
                {t.bri !== undefined && <span className="font-mono text-[#8b98a5]">bri {t.bri}</span>}
                <span className="text-[#e6edf3]">{t.reason}</span>
              </div>
              <div className="mt-1 break-all font-mono text-[10px] leading-relaxed text-[#7d8a99]">{t.hex}</div>
            </div>
          ))
        )}
      </div>
    </section>
  );
});

// ---------------------------------------------------------------- C 觸發表

const PriorityTable = memo(function PriorityTable({ activeFx }: { activeFx: number | null }) {
  return (
    <section className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
      <header className="mb-2 flex flex-wrap items-center justify-between gap-2">
        <h3 className="text-[11px] uppercase tracking-wider text-[#7d8a99]">C · 觸發表 LED_PRIORITY（韌體決策樹）</h3>
        {activeFx !== null && (
          <span className="font-mono text-[10px] text-[#22d3ee]">
            本 tick 命中最細 prio：{ZENGGE_EFFECT_NAMES[activeFx] ?? activeFx}
          </span>
        )}
      </header>
      <div className="overflow-hidden rounded border border-[#1c2530]">
        <div className="grid grid-cols-[130px_54px_minmax(0,1fr)] bg-[#0a0e13] px-2 py-1 text-[9px] uppercase tracking-wider text-[#5c6975]">
          <span>效果</span><span>prio</span><span>條件</span>
        </div>
        <div className="divide-y divide-[#141b23]">
          {LED_PRIORITY.map((row) => {
            const name = ZENGGE_EFFECT_NAMES[row.fx] ?? String(row.fx);
            const active = activeFx === row.fx;
            return (
              <div
                key={row.fx}
                className={cn(
                  "grid grid-cols-[130px_54px_minmax(0,1fr)] gap-2 px-2 py-1 font-mono text-[10px]",
                  active ? "bg-[#22d3ee]/10 text-[#22d3ee]" : "text-[#8b98a5]",
                )}
              >
                <span className="truncate" title={name}>{name}</span>
                <span className="tabular-nums">{row.prio}</span>
                <span className={cn("font-sans", !active && "text-[#5c6975]")}>{row.cond}</span>
              </div>
            );
          })}
        </div>
      </div>
      <p className="mt-1.5 text-[10px] text-[#5c6975]">細數贏；同分先考慮者贏（AP_CRUISE 先於 CHARGE_FLOW）。</p>
    </section>
  );
});

// ---------------------------------------------------------------- D 預設對照

const PresetDocs = memo(function PresetDocs() {
  return (
    <section className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
      <header className="mb-2">
        <h3 className="text-[11px] uppercase tracking-wider text-[#7d8a99]">D · 效果預設 → 觸發訊號對照（LED_EFFECT_PRESETS）</h3>
      </header>
      <div className="overflow-hidden rounded border border-[#1c2530]">
        <div className="grid grid-cols-[132px_minmax(0,1fr)_minmax(0,1.1fr)] bg-[#0a0e13] px-2 py-1 text-[9px] uppercase tracking-wider text-[#5c6975]">
          <span>預設</span><span>需要嘅車況欄（key=value）</span><span>警語</span>
        </div>
        <div className="divide-y divide-[#141b23]">
          {LED_EFFECT_PRESETS.map((p) => {
            const entries = Object.entries(p.state).map(([k, v]) => `${k}=${v}`).join("、");
            const ramp = p.ramp ? `＋斜坡 ${p.ramp.field} → ${p.ramp.to}（${p.ramp.durS}s）` : "";
            return (
              <div key={p.id} className="grid grid-cols-[132px_minmax(0,1fr)_minmax(0,1.1fr)] gap-2 px-2 py-1.5 text-[10px]">
                <span className="truncate text-[#e6edf3]" title={p.label}>{p.label}</span>
                <span className="break-words font-mono leading-relaxed text-[#8b98a5]">{entries}{ramp}</span>
                <span className={cn("leading-relaxed", p.note ? "text-[#fbbf24]" : "text-[#5c6975]")}>
                  {p.note ? (
                    <span className="flex items-start gap-1">
                      <TriangleAlert className="mt-[1px] size-3 shrink-0" />
                      {p.note}
                    </span>
                  ) : "—"}
                </span>
              </div>
            );
          })}
        </div>
      </div>
      <p className="mt-1.5 text-[10px] leading-relaxed text-[#5c6975]">
        註：welcome 全 repo 冇觸發者（按下只改車況，韌體唔會播）；aeb 韌體只食 FCW 1||2；
        hard_brake 靠 300 ms 減速窗 —— 靜態值唔會觸發，一定要斜坡。
      </p>
    </section>
  );
});

// ---------------------------------------------------------------- 主體

export default function LedTab() {
  const ledTx = useHud((s) => s.model.ledTx);
  const ledStanding = useHud((s) => s.model.ledStanding);
  const connected = useHud((s) => s.conn.status === "connected");
  const activeFx = useMemo(() => {
    for (let i = ledTx.length - 1; i >= 0; i--) {
      const t = ledTx[i];
      if (t.fx !== undefined) return t.fx;
    }
    return null;
  }, [ledTx]);

  return (
    <div className="space-y-3">
      <Composer />
      <Mirror ledTx={ledTx} standing={ledStanding} connected={connected} />
      <div className="grid gap-3 xl:grid-cols-2">
        <PriorityTable activeFx={activeFx} />
        <PresetDocs />
      </div>
    </div>
  );
}
