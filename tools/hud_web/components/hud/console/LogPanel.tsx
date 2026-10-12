// LogPanel — 共用序列終端面板。
//   用法一：ConsoleTab 全高殼（compact=false）。
//   用法二：App 外殼底部條（compact：固定 ~180px、細字、冇標題）。
//
// 效能紀律（10 Hz 落行都唔可以拖慢部機）：
//   · 正文係 <LogRow>，memo 化 + key=seq ⇒ 每次淨係新嗰幾行 render，舊行唔動。
//   · 一次最多渲染最尾 800 行；更舊嘅以「…前面 N 行隱藏」提示（store 環上限 2000）。
//   · 跟隨時貼底用 scrollTop 直接寫（唔使 scrollIntoView / smooth），唔會撐爆 layout。
import { memo, useCallback, useEffect, useMemo, useRef, useState } from "react";
import { ArrowDown, Eraser } from "lucide-react";

import { Button } from "@/components/ui/button";
import { Switch } from "@/components/ui/switch";
import { cn } from "@/lib/utils";
import { store, useHud } from "@/lib/hud/store";
import type { LogKind, LogLine } from "@/lib/hud/types";

/** 一次最多渲染幾行。 */
const MAX_RENDER = 800;
/** 離底超過幾 px 就當用家睇舊行 ⇒ 自動暫停跟隨。 */
const UNFOLLOW_PX = 24;

interface KindMeta {
  /** 篩選 chip（開著）。 */
  on: string;
  /** 日誌正文色。 */
  text: string;
}

/** chip 固定順序；顏色按規格：tesla 青／led 紫／raw76 灰／bledbg 藍綠／fsd 靛／disp 琥珀／ui 天藍／cmd 綠／other 灰。 */
const KINDS: readonly LogKind[] = ["tesla", "led", "raw76", "bledbg", "fsd", "disp", "ui", "cmd", "other"];

const KIND_META: Record<LogKind, KindMeta> = {
  tesla: { on: "border-[#22d3ee]/50 bg-[#22d3ee]/10 text-[#22d3ee]", text: "text-[#67e8f9]" }, // [Tesla] 行稍亮一級
  led: { on: "border-[#a78bfa]/50 bg-[#a78bfa]/10 text-[#a78bfa]", text: "text-[#a78bfa]" },
  raw76: { on: "border-[#8b98a5]/50 bg-[#8b98a5]/10 text-[#8b98a5]", text: "text-[#8b98a5]" },
  bledbg: { on: "border-[#2dd4bf]/50 bg-[#2dd4bf]/10 text-[#2dd4bf]", text: "text-[#2dd4bf]" },
  fsd: { on: "border-[#818cf8]/50 bg-[#818cf8]/10 text-[#818cf8]", text: "text-[#818cf8]" },
  disp: { on: "border-[#fbbf24]/50 bg-[#fbbf24]/10 text-[#fbbf24]", text: "text-[#fbbf24]" },
  ui: { on: "border-[#38bdf8]/50 bg-[#38bdf8]/10 text-[#38bdf8]", text: "text-[#38bdf8]" },
  cmd: { on: "border-[#34d399]/50 bg-[#34d399]/10 text-[#34d399]", text: "text-[#34d399]" },
  other: { on: "border-[#6b7280]/50 bg-[#6b7280]/10 text-[#9ca3af]", text: "text-[#9ca3af]" },
};

const ALL_KINDS: ReadonlySet<LogKind> = new Set(KINDS);

/** 單行：props 只有 line（identity 穩定）⇒ memo 擋走其餘 re-render。 */
const LogRow = memo(function LogRow({ line }: { line: LogLine }) {
  return (
    <div className={cn("flex gap-1.5 whitespace-pre-wrap break-all", KIND_META[line.kind].text)}>
      <span className="shrink-0 select-none text-[#4d5a68]">{line.wall}</span>
      <span className="min-w-0">{line.text}</span>
    </div>
  );
});

export function LogPanel({ compact = false }: { compact?: boolean }) {
  const lines = useHud((s) => s.log.lines);
  const total = useHud((s) => s.log.total);
  const rxLines = useHud((s) => s.conn.rxLines);

  // follow=true：追最新（自動貼底）；false：凍結畫面（「暫停」，睇舊行時新行唔會郁走佢）。
  const [follow, setFollow] = useState(true);
  const [frozen, setFrozen] = useState<LogLine[] | null>(null);
  const [enabled, setEnabled] = useState<ReadonlySet<LogKind>>(ALL_KINDS);
  const viewRef = useRef<HTMLDivElement | null>(null);

  const source = follow ? lines : frozen ?? lines;
  const { rows, hidden } = useMemo(() => {
    const all = enabled.size >= KINDS.length ? source : source.filter((l) => enabled.has(l.kind));
    if (all.length <= MAX_RENDER) return { rows: all, hidden: 0 };
    return { rows: all.slice(all.length - MAX_RENDER), hidden: all.length - MAX_RENDER };
  }, [source, enabled]);

  // 跟隨時貼底。貼底係程序化 scrollTop，onScroll 計出距離 ≈ 0，唔會誤觸暫停。
  useEffect(() => {
    if (!follow) return;
    const el = viewRef.current;
    if (el) el.scrollTop = el.scrollHeight;
  }, [follow, rows]);

  const pauseFollow = useCallback(() => {
    setFrozen(store.getState().log.lines); // 凍結當下（唔係空數組，用家仍見到停止前內容）
    setFollow(false);
  }, []);
  const resumeFollow = useCallback(() => {
    setFrozen(null);
    setFollow(true);
  }, []);
  const onScroll = useCallback(() => {
    const el = viewRef.current;
    if (!el) return;
    if (follow && el.scrollHeight - el.scrollTop - el.clientHeight > UNFOLLOW_PX) pauseFollow();
  }, [follow, pauseFollow]);

  const toggleKind = (k: LogKind) => {
    setEnabled((prev) => {
      const next = new Set(prev);
      if (next.has(k)) next.delete(k);
      else next.add(k);
      return next;
    });
  };
  const clearAll = () => {
    store.clearLogs();
    if (!follow) setFrozen([]); // 暫停中清空：凍結快照都要清，唔好留住舊 content
  };

  const chipBase = "rounded border px-1.5 py-px font-mono text-[10px] leading-4 transition-colors";

  return (
    <div
      className={cn(
        "flex w-full flex-col overflow-hidden rounded-lg border border-[#1c2530] bg-[#0d1117]/90",
        compact ? "h-[180px]" : "h-full min-h-0",
      )}
    >
      {/* 標頭：compact 唔顯示標題（外殼底部條自己有位） */}
      <div className={cn("flex flex-wrap items-center gap-x-2 gap-y-1 border-b border-[#1c2530]", compact ? "px-1.5 py-1" : "px-2.5 py-1.5")}>
        {!compact && <span className="text-[11px] uppercase tracking-wider text-[#7d8a99]">序列終端</span>}
        <span title="累計行數（log.total；唔受日誌環上限影響）" className="font-mono text-[10px] text-[#8b98a5]">
          Σ {total}
        </span>
        <span title="RX 累計行（conn.rxLines）" className="font-mono text-[10px] text-[#8b98a5]">
          RX {rxLines}
        </span>
        <span className="h-3 w-px bg-[#1c2530]" />
        <button
          type="button"
          onClick={() => setEnabled(ALL_KINDS)}
          className={cn(chipBase, enabled.size >= KINDS.length ? "border-[#22d3ee]/50 bg-[#22d3ee]/10 text-[#22d3ee]" : "border-[#1c2530] text-[#55606d] hover:text-[#8b98a5]")}
        >
          全部
        </button>
        {KINDS.map((k) => (
          <button
            key={k}
            type="button"
            title={`開／關 ${k} 行（可多選）`}
            onClick={() => toggleKind(k)}
            className={cn(chipBase, enabled.has(k) ? KIND_META[k].on : "border-[#1c2530] text-[#55606d] hover:text-[#8b98a5]")}
          >
            {k}
          </button>
        ))}
        <div className="ml-auto flex items-center gap-2">
          <Button
            size="xs"
            variant="ghost"
            onClick={clearAll}
            className="h-5 gap-1 px-1.5 text-[10px] text-[#8b98a5] hover:bg-[#1c2530]/60 hover:text-[#e6edf3]"
          >
            <Eraser className="size-3" /> 清空
          </Button>
          <label className="flex cursor-pointer items-center gap-1.5 text-[10px] text-[#8b98a5]">
            <Switch size="sm" checked={follow} onCheckedChange={(v: boolean) => (v ? resumeFollow() : pauseFollow())} aria-label="跟隨最新" />
            {follow ? "跟隨" : "暫停"}
          </label>
        </div>
      </div>

      {/* 正文（時間序，最新喺底） */}
      <div className="relative min-h-0 flex-1">
        <div
          ref={viewRef}
          onScroll={onScroll}
          className={cn(
            "h-full overflow-y-auto px-2 py-1 font-mono leading-[1.45] [scrollbar-color:#1c2530_transparent] [scrollbar-width:thin]",
            compact ? "text-[10px]" : "text-xs",
          )}
        >
          {hidden > 0 && <div className="select-none py-0.5 text-center text-[10px] text-[#55606d]">…前面 {hidden} 行隱藏</div>}
          {rows.length === 0 ? (
            <div className="select-none py-1 text-[#55606d]">{lines.length === 0 ? "（未有日誌）" : "（現行篩選之下冇行）"}</div>
          ) : (
            rows.map((l) => <LogRow key={l.seq} line={l} />)
          )}
        </div>
        {!follow && (
          <Button
            size="xs"
            variant="outline"
            onClick={resumeFollow}
            className="absolute right-3 bottom-2 z-10 h-6 gap-1 border-[#22d3ee]/40 bg-[#0d1117]/95 px-2 text-[10px] text-[#22d3ee] shadow-lg hover:bg-[#22d3ee]/10 hover:text-[#67e8f9]"
          >
            <ArrowDown className="size-3" /> 回到最新
          </Button>
        )}
      </div>
    </div>
  );
}
