// ScenesTab — 場景序列台（tools/inject_scenarios.py 嘅網頁版）。
//
// 三碌：
//   ① 車況預設（GUI_PRESETS）：一撳擺好一組車況（DEFAULTS ⊕ state）
//   ② LED 效果預設（觸發側）：連 note 警語都擺出嚟 —— welcome/aeb/hard_brake 嘅
//      「撳咗唔一定有」都係實測得出嘅坑，收埋就等於呃用戶
//   ③ 場景序列：時間軸驅動（t 嘅純函式）＋每場景獨立「迴圈」掣
//
// WHY 唔喺組件直接 pack／送幀：引擎（getEngine()）先係唯一送出口 —— 佢要順手
// 做 auto_ts／斜坡／場景覆寫／LED 鏡像；組件自己砌幀會繞過成條線。
import { memo, useCallback, useState, type ReactNode } from "react";
import { CarFront, Lightbulb, Play, Repeat2, Square, TriangleAlert, Video } from "lucide-react";
import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Progress } from "@/components/ui/progress";
import { Switch } from "@/components/ui/switch";
import { Tooltip, TooltipContent, TooltipProvider, TooltipTrigger } from "@/components/ui/tooltip";
import { getEngine } from "@/lib/hud/engine/instance";
import { GUI_PRESETS, LED_EFFECT_PRESETS } from "@/lib/hud/scenes/presets";
import { SCENE_GROUPS, SEQUENCES, findScene } from "@/lib/hud/scenes/sequences";
import type { SceneDef } from "@/lib/hud/scenes/types";
import { useHud } from "@/lib/hud/store";
import { ZENGGE_EFFECT_NAMES } from "@/lib/hud/zengge/encode";
import { cn } from "@/lib/utils";

const PANEL = "rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3";
const TITLE = "flex items-center gap-1.5 text-[11px] font-medium uppercase tracking-wider text-[#7d8a99]";
const BTN_RUN = "h-7 border border-[#1c2530] bg-[#111827]/60 text-[#c9d4df] hover:border-[#22d3ee]/40 hover:bg-[#22d3ee]/10 hover:text-[#22d3ee]";
const BTN_RUNNING = "h-7 border border-[#22d3ee]/50 bg-[#22d3ee]/15 text-[#22d3ee] hover:bg-[#22d3ee]/25";
const BTN_STOP = "h-7 border border-[#f87171]/40 bg-[#f87171]/10 text-[#f87171] hover:bg-[#f87171]/20";
const CARD = "rounded-lg border border-[#1c2530] bg-[#111827]/40 p-2 text-left transition-colors";
const CARD_ON = "border-[#22d3ee]/50 bg-[#22d3ee]/[0.07]";

function fmtSec(ms: number): string {
  const s = ms / 1000;
  return `${Number.isInteger(s) ? s : s.toFixed(1)} 秒`;
}

/** getEngine() 為 null（boot 未完）時，撳唔到嘅掣一律包呢層 tooltip（字眼跟規格）。 */
function EngineTip({ disabled, children }: { disabled: boolean; children: ReactNode }) {
  if (!disabled) return <>{children}</>;
  return (
    <Tooltip>
      <TooltipTrigger asChild>
        {/* disabled <button> 收唔到 pointer event ⇒ 用 span 做 tooltip 載體 */}
        <span className="inline-flex">{children}</span>
      </TooltipTrigger>
      <TooltipContent className="bg-[#111827] text-[#e6edf3]">未連接</TooltipContent>
    </Tooltip>
  );
}

// ---------------------------------------------------------------- ① 車況預設

const PresetCards = memo(function PresetCards({ activeId, engineOk }: { activeId: string | null; engineOk: boolean }) {
  return (
    <div className="grid grid-cols-1 gap-2 sm:grid-cols-2 xl:grid-cols-3">
      {GUI_PRESETS.map((p) => {
        const on = p.id === activeId;
        return (
          <EngineTip key={p.id} disabled={!engineOk}>
            <button
              type="button"
              disabled={!engineOk}
              onClick={() => getEngine()?.applyPreset(p.id)}
              title={p.desc}
              className={cn(CARD, "disabled:opacity-50", on ? CARD_ON : "hover:border-[#22d3ee]/30")}
            >
              <span className="flex items-center gap-2">
                <span className={cn("text-xs", on ? "text-[#22d3ee]" : "text-[#e6edf3]")}>{p.name}</span>
                {on && <Badge className="border-[#22d3ee]/40 bg-[#22d3ee]/10 text-[#22d3ee]">現行</Badge>}
                <span className="ml-auto font-mono text-[10px] text-[#55606d]">{p.id}</span>
              </span>
              <span className="mt-0.5 block text-[11px] leading-[1.4] text-[#8b98a5]">{p.desc}</span>
            </button>
          </EngineTip>
        );
      })}
    </div>
  );
});

// ---------------------------------------------------------------- ② LED 效果預設

const LedPresetGrid = memo(function LedPresetGrid({ activeId, engineOk }: { activeId: string | null; engineOk: boolean }) {
  return (
    <div className="grid grid-cols-2 gap-2 sm:grid-cols-3 xl:grid-cols-4">
      {LED_EFFECT_PRESETS.map((p) => {
        const on = p.id === activeId;
        return (
          <EngineTip key={p.id} disabled={!engineOk}>
            <button
              type="button"
              disabled={!engineOk}
              onClick={() => getEngine()?.applyLedPreset(p.id)}
              className={cn(CARD, "flex w-full flex-col disabled:opacity-50", on ? CARD_ON : "hover:border-[#22d3ee]/30")}
            >
              <span className="flex items-center gap-1.5">
                <span className={cn("text-xs", on ? "text-[#22d3ee]" : "text-[#e6edf3]")}>{p.label}</span>
                <span className="ml-auto font-mono text-[9px] text-[#55606d]">{p.id}</span>
              </span>
              {p.note && (
                <span className="mt-1 flex items-start gap-1 text-[10px] leading-[1.35] text-[#fbbf24]">
                  <TriangleAlert className="mt-px size-3 shrink-0" />
                  <span>{p.note}</span>
                </span>
              )}
              {p.ramp && (
                <span className="mt-0.5 font-mono text-[10px] text-[#8b98a5]">
                  斜坡：{p.ramp.field} → {p.ramp.to}（{p.ramp.durS * 1000} ms）
                </span>
              )}
            </button>
          </EngineTip>
        );
      })}
    </div>
  );
});

// ---------------------------------------------------------------- ③ 場景序列

const SceneCard = memo(function SceneCard({
  scene,
  running,
  engineOk,
  onRun,
}: {
  scene: SceneDef;
  running: boolean;
  engineOk: boolean;
  onRun: (id: string, loop: boolean) => void;
}) {
  const [loop, setLoop] = useState(false);
  return (
    <div className={cn(CARD, "flex flex-col gap-1.5", running && CARD_ON)}>
      <div className="flex flex-wrap items-center gap-x-2 gap-y-1">
        <span className={cn("text-xs", running ? "text-[#22d3ee]" : "text-[#e6edf3]")}>{scene.name}</span>
        <span className="font-mono text-[10px] text-[#55606d]">{scene.id}</span>
        <span className="font-mono text-[10px] tabular-nums text-[#8b98a5]">{fmtSec(scene.durationMs)}</span>
        {running && <Badge className="border-[#22d3ee]/40 bg-[#22d3ee]/10 text-[#22d3ee]">執行中</Badge>}
        {scene.expectFx && scene.expectFx.length > 0 && (
          <span className="flex flex-wrap items-center gap-1">
            <span className="text-[10px] text-[#55606d]">期望 LED</span>
            {scene.expectFx.map((fx) => (
              <span
                key={fx}
                className="rounded border border-[#22d3ee]/30 bg-[#22d3ee]/10 px-1 py-px font-mono text-[10px] text-[#22d3ee]"
              >
                {ZENGGE_EFFECT_NAMES[fx] ?? fx}
              </span>
            ))}
          </span>
        )}
      </div>
      <p className="text-[11px] leading-[1.4] text-[#8b98a5]">{scene.desc}</p>
      <div className="flex items-center gap-3">
        <EngineTip disabled={!engineOk}>
          <Button
            size="xs"
            disabled={!engineOk}
            onClick={() => onRun(scene.id, loop)}
            className={running ? BTN_RUNNING : BTN_RUN}
            title={running ? "由 t=0 重播" : "即場由 t=0 起跑"}
          >
            <Play className="size-3" />
            {running ? "重播" : "執行"}
          </Button>
        </EngineTip>
        <label className="flex cursor-pointer items-center gap-1.5 text-[10px] text-[#8b98a5]">
          <Switch
            size="sm"
            checked={loop}
            disabled={!engineOk}
            onCheckedChange={setLoop}
            className="data-[state=checked]:bg-[#22d3ee]"
          />
          <Repeat2 className="size-3" />
          迴圈
        </label>
      </div>
    </div>
  );
});

// ---------------------------------------------------------------- 主組件

export default function ScenesTab() {
  // 引擎喺外殼 boot 後先 setEngine ⇒ 訂 boot.ready／conn.status 觸發重繪（唔用單一來源）。
  const bootReady = useHud((s) => s.boot.ready);
  const connStatus = useHud((s) => s.conn.status);
  const presetId = useHud((s) => s.inject.presetId);
  const ledPresetId = useHud((s) => s.inject.ledPresetId);
  const scene = useHud((s) => s.scene);

  const engine = getEngine();
  const engineOk = engine !== null;

  const onRun = useCallback((id: string, loop: boolean) => {
    getEngine()?.setScene(id, loop);
  }, []);

  const current = scene.running ? findScene(scene.running.id) : null;
  const pct = scene.durationMs > 0 ? Math.min(100, (scene.tMs / scene.durationMs) * 100) : 0;
  const runningId = scene.running?.id ?? null;

  return (
    <TooltipProvider>
      <div className="flex h-full min-h-0 flex-col gap-3 overflow-y-auto bg-[#07090c] p-3">
        {/* ── ① 車況預設 ─────────────────────────────────────── */}
        <section className={PANEL}>
          <header className="mb-2 flex flex-wrap items-center gap-2">
            <h2 className={TITLE}>
              <CarFront className="size-3.5" />
              車況預設
            </h2>
            <span className="text-[10px] text-[#55606d]">DEFAULTS ⊕ 預設值 —— 一撳擺好一組車況（唔覆蓋 TPMS）</span>
            <span
              className={cn(
                "ml-auto font-mono text-[10px]",
                connStatus === "connected" ? "text-[#22d3ee]" : "text-[#8b98a5]",
              )}
            >
              {connStatus === "connected" ? "已連接" : bootReady ? "未連接" : "初始化中"}
            </span>
          </header>
          <PresetCards activeId={presetId} engineOk={engineOk} />
        </section>

        {/* ── ② LED 效果預設 ─────────────────────────────────── */}
        <section className={PANEL}>
          <header className="mb-2 flex flex-wrap items-center gap-2">
            <h2 className={TITLE}>
              <Lightbulb className="size-3.5" />
              LED 效果預設
            </h2>
            <span className="text-[10px] text-[#55606d]">觸發側預設（急煞會自動行 0.5 s 斜坡）—— 幀係引擎鏡像，唔係真連燈帶</span>
          </header>
          <LedPresetGrid activeId={ledPresetId} engineOk={engineOk} />
        </section>

        {/* ── ③ 場景序列 ─────────────────────────────────────── */}
        <section className={PANEL}>
          <header className="mb-2 flex flex-wrap items-center gap-2">
            <h2 className={TITLE}>
              <Video className="size-3.5" />
              場景序列
            </h2>
            <span className="text-[10px] text-[#55606d]">
              {SEQUENCES.length} 條時間軸場景（t 嘅純函式，可 seek／可重播）
            </span>
            <span className="text-[10px] text-[#8b98a5]">TPMS 設定喺「全欄位」頁</span>
            <EngineTip disabled={!engineOk}>
              <Button
                size="xs"
                disabled={!engineOk || !scene.running}
                onClick={() => getEngine()?.clearScene()}
                className={cn(BTN_STOP, "ml-auto")}
              >
                <Square className="size-3" />
                停止場景
              </Button>
            </EngineTip>
          </header>

          {/* 現行場景：id／名／進度（tMs / durationMs）／t 顯示 */}
          {current && scene.running ? (
            <div className="mb-2 rounded border border-[#22d3ee]/30 bg-[#22d3ee]/[0.05] px-2 py-1.5">
              <div className="flex flex-wrap items-center gap-2 text-[11px]">
                <Play className="size-3 text-[#22d3ee]" />
                <span className="text-[#e6edf3]">{current.name}</span>
                <span className="font-mono text-[10px] text-[#55606d]">{current.id}</span>
                {scene.running.loop && (
                  <span className="flex items-center gap-1 rounded border border-[#22d3ee]/30 bg-[#22d3ee]/10 px-1 py-px font-mono text-[10px] text-[#22d3ee]">
                    <Repeat2 className="size-3" />
                    迴圈
                  </span>
                )}
                <span className="ml-auto font-mono text-[10px] tabular-nums text-[#8b98a5]">
                  t {scene.tMs.toFixed(0)} / {scene.durationMs} ms
                </span>
              </div>
              <Progress
                value={pct}
                className="mt-1 h-1.5 bg-[#131c26] [&_[data-slot=progress-indicator]]:bg-[#22d3ee]"
              />
            </div>
          ) : (
            <p className="mb-2 text-[11px] text-[#55606d]">冇場景跑緊 —— 撳場景卡嘅「執行」。</p>
          )}

          <div className="flex flex-col gap-3">
            {SCENE_GROUPS.map((g) => {
              const list = SEQUENCES.filter((s) => s.group === g.id);
              if (list.length === 0) return null;
              return (
                <div key={g.id}>
                  <h3 className="mb-1.5 flex items-center gap-2 text-[10px] tracking-wider text-[#7d8a99] uppercase">
                    {g.name}
                    <span className="font-mono text-[10px] text-[#55606d]">{list.length}</span>
                  </h3>
                  <div className="grid grid-cols-1 gap-2 sm:grid-cols-2 xl:grid-cols-3">
                    {list.map((s) => (
                      <SceneCard
                        key={s.id}
                        scene={s}
                        running={runningId === s.id}
                        engineOk={engineOk}
                        onRun={onRun}
                      />
                    ))}
                  </div>
                </div>
              );
            })}
          </div>
        </section>
      </div>
    </TooltipProvider>
  );
}
