// TestTab — 測試台（Python 工具「自檢＋掃描」嘅網頁版）。
//
// 結構：
//   · 自檢閘：runSelftest() 全鏈自檢（欄位對齊／pack／解碼／Tesla／Zengge／場景／LED）。
//   · 掃描：四路（LED 矩陣／場景×LED／全欄位往返／裝置對帳），報告表 項目/期望/實際/結果。
//   · 進度：一律讀 store.test.progress（掃描器內部寫入）；期間唔准再撳（running 鎖）。
//
// 響應性：場景掃描可以行 1–30 s，全部係 await Promise；組件只靠 store 訂閱重繪，
//   唔會卡 UI。掃描係純離線計算（pack→解碼→LED 鏡像）；裝置對帳先會真送幀 ＋ 讀 [Tesla]。
import { useEffect, useMemo, useRef, useState } from "react";
import { Cable, Check, CircleCheck, CircleX, ClipboardCheck, Copy, ListChecks, Loader2, Play, Radar, ScanLine, X } from "lucide-react";

import { Badge } from "@/components/ui/badge";
import { Button } from "@/components/ui/button";
import { Progress } from "@/components/ui/progress";
import { Tooltip, TooltipContent, TooltipProvider, TooltipTrigger } from "@/components/ui/tooltip";
import { cn } from "@/lib/utils";
import { getEngine } from "@/lib/hud/engine/instance";
import { store, useHud } from "@/lib/hud/store";
import type { ScanReport, SelfTestCase, SelfTestReport } from "@/lib/hud/types";
import { runSelftest } from "@/lib/hud/selftest/checks";
import { runLedMatrixScan, runSceneLedScan, runFieldScan } from "@/lib/hud/selftest/scan";
import { runDeviceReconcile } from "@/lib/hud/selftest/device";
import { LED_EFFECT_PRESETS } from "@/lib/hud/scenes";

// ---------------------------------------------------------------- 小工具

const PANEL = "rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3";
const TITLE = "text-[11px] font-medium uppercase tracking-wider text-[#7d8a99]";
const BTN_RUN = "h-7 border border-[#1c2530] bg-[#111827]/60 text-[#c9d4df] hover:border-[#22d3ee]/40 hover:bg-[#22d3ee]/10 hover:text-[#22d3ee]";
const BTN_PRIMARY = "h-7 border border-[#22d3ee]/40 bg-[#22d3ee]/15 text-[#22d3ee] hover:bg-[#22d3ee]/25 hover:text-[#67e8f9]";
const BADGE_PASS = "border-[#34d399]/50 bg-[#34d399]/10 text-[#34d399]";
const BADGE_FAIL = "border-[#f87171]/50 bg-[#f87171]/10 text-[#f87171]";

type TaskKey = "selftest" | "led" | "scene" | "state" | "reconcile";

const CONN_ZH = { idle: "未連接", connecting: "連接中", connected: "已連接", error: "錯誤" } as const;

const GROUP_ZH: Record<SelfTestCase["group"], string> = {
  align: "欄位對齊",
  pack: "pack 打包",
  apply: "解碼 apply",
  tesla: "Tesla 語義",
  zengge: "Zengge BLE",
  scene: "場景",
  led: "LED 鏡像",
};

const SCAN_TITLES: Record<TaskKey, string> = {
  selftest: "自檢",
  led: "LED 矩陣掃描",
  scene: "場景×LED 掃描",
  state: "全欄位往返掃描",
  reconcile: "裝置對帳",
};

const SCAN_DEFS: ReadonlyArray<{
  key: TaskKey;
  label: string;
  desc: string;
  icon: typeof ScanLine;
  run: () => Promise<ScanReport>;
  needsConn?: boolean;
}> = [
  { key: "led", label: "LED 矩陣掃描", desc: `${LED_EFFECT_PRESETS.length} 個效果預設，pack→解碼→LED 鏡像核對（離線）`, icon: ScanLine, run: runLedMatrixScan },
  { key: "scene", label: "場景×LED 掃描", desc: "場景全時間軸採樣；最慢（約 1–30 s）", icon: Radar, run: runSceneLedScan },
  { key: "state", label: "全欄位往返掃描", desc: "逐欄 pack→反解往返（離線）", icon: ListChecks, run: runFieldScan },
  { key: "reconcile", label: "裝置對帳", desc: "實連：送幀去韌體／mock，讀返 [Tesla] 行對帳", icon: Cable, run: runDeviceReconcile, needsConn: true },
];

function fmtClock(ms: number): string {
  const d = new Date(ms);
  const p2 = (n: number) => String(n).padStart(2, "0");
  return `${p2(d.getHours())}:${p2(d.getMinutes())}:${p2(d.getSeconds())}`;
}

function errText(err: unknown): string {
  return err instanceof Error ? err.message : String(err);
}

/** 純文字報告（複製用）：標頭＋ tab 分隔表。 */
function scanToText(title: string, rep: ScanReport): string {
  const head = `${title}（kind=${rep.kind}）@ ${fmtClock(rep.ranAtMs)}  pass ${rep.pass} / fail ${rep.fail}`;
  const body = rep.rows.map((r) =>
    [`${r.label}（${r.id}）`, r.expect, r.got, r.pass ? "PASS" : "FAIL", r.note ?? ""].join("\t"),
  );
  return [head, ["項目", "期望", "實際", "結果", "備註"].join("\t"), ...body].join("\n");
}

/** 由 store 現存報告反推去邊格（mount 時接住別人／上一頁留低嘅結果）。 */
function seedKey(): TaskKey | null {
  const s = store.getState().test.scan;
  if (!s) return null;
  return s.kind === "led" ? "led" : s.kind === "scene" ? "scene" : "state";
}

// ---------------------------------------------------------------- 報告子組件

function GroupedCases({ cases }: { cases: SelfTestCase[] }) {
  const groups = useMemo(() => {
    const m = new Map<string, SelfTestCase[]>();
    for (const c of cases) {
      const arr = m.get(c.group) ?? [];
      arr.push(c);
      m.set(c.group, arr);
    }
    return [...m.entries()];
  }, [cases]);

  return (
    <div className="flex flex-col gap-2">
      {groups.map(([group, list]) => {
        const pass = list.filter((c) => c.pass).length;
        return (
          <div key={group}>
            <h3 className="mb-1 flex items-center gap-2 text-[10px] tracking-wider text-[#7d8a99] uppercase">
              {GROUP_ZH[group as SelfTestCase["group"]] ?? group}
              <span className={cn("font-mono", pass === list.length ? "text-[#34d399]" : "text-[#f87171]")}>
                {pass}/{list.length}
              </span>
            </h3>
            <ul className="flex flex-col gap-1">
              {list.map((c) => (
                <li
                  key={c.id}
                  className={cn(
                    "flex items-start gap-2 rounded border px-2 py-1.5",
                    c.pass ? "border-[#1c2530]/70 bg-[#111827]/40" : "border-[#f87171]/30 bg-[#f87171]/[0.06]",
                  )}
                >
                  {c.pass ? (
                    <CircleCheck className="mt-px size-3.5 shrink-0 text-[#34d399]" />
                  ) : (
                    <CircleX className="mt-px size-3.5 shrink-0 text-[#f87171]" />
                  )}
                  <div className="min-w-0 flex-1">
                    <div className="flex flex-wrap items-center gap-x-2 gap-y-0.5">
                      <span className={cn("text-xs", c.pass ? "text-[#e6edf3]" : "text-[#f87171]")}>{c.name}</span>
                      <span className="font-mono text-[10px] text-[#55606d]">{c.id}</span>
                      <Badge className={c.pass ? BADGE_PASS : BADGE_FAIL}>{c.pass ? "PASS" : "FAIL"}</Badge>
                    </div>
                    <p className="mt-0.5 font-mono text-[11px] leading-[1.4] break-words whitespace-pre-wrap text-[#8b98a5]">{c.detail}</p>
                  </div>
                </li>
              ))}
            </ul>
          </div>
        );
      })}
    </div>
  );
}

function SelfTestResult({ report }: { report: SelfTestReport }) {
  const allGreen = report.fail === 0;
  return (
    <div className="mt-2 flex flex-col gap-2">
      <div className="flex flex-wrap items-center gap-2">
        <Badge className={allGreen ? BADGE_PASS : BADGE_FAIL}>
          {allGreen ? `全綠 ${report.pass}/${report.pass + report.fail}` : `有 ${report.fail} 條紅`}
        </Badge>
        <span className="font-mono text-[10px] text-[#8b98a5]">跑於 {fmtClock(report.ranAtMs)}</span>
      </div>
      <GroupedCases cases={report.cases} />
    </div>
  );
}

function ScanReportView({
  title,
  report,
  copied,
  onCopy,
}: {
  title: string;
  report: ScanReport;
  copied: "ok" | "fail" | null;
  onCopy: () => void;
}) {
  const allGreen = report.fail === 0;
  return (
    <div className="overflow-hidden rounded border border-[#1c2530]">
      <div className="flex flex-wrap items-center gap-2 border-b border-[#1c2530] bg-[#111827]/50 px-2 py-1.5">
        <span className="text-[11px] text-[#e6edf3]">{title}</span>
        <span className="font-mono text-[10px] text-[#8b98a5]">跑於 {fmtClock(report.ranAtMs)}</span>
        <Badge className={allGreen ? BADGE_PASS : BADGE_FAIL}>pass {report.pass} / fail {report.fail}</Badge>
        <Button
          size="xs"
          variant="ghost"
          onClick={onCopy}
          className="ml-auto h-5 gap-1 px-1.5 text-[10px] text-[#8b98a5] hover:bg-[#1c2530]/60 hover:text-[#e6edf3]"
        >
          {copied === "ok" ? <ClipboardCheck className="size-3 text-[#34d399]" /> : <Copy className="size-3" />}
          {copied === "ok" ? "已複製" : copied === "fail" ? "複製失敗" : "複製報告"}
        </Button>
      </div>
      <div className="overflow-x-auto">
        <table className="w-full border-collapse text-left">
          <thead>
            <tr className="text-[10px] tracking-wider text-[#7d8a99] uppercase">
              <th className="px-2 py-1 font-medium">項目</th>
              <th className="px-2 py-1 font-medium">期望</th>
              <th className="px-2 py-1 font-medium">實際</th>
              <th className="px-2 py-1 font-medium">結果</th>
            </tr>
          </thead>
          <tbody>
            {report.rows.map((r) => (
              <tr key={r.id} className={cn("border-t border-[#1c2530]/70 align-top", !r.pass && "bg-[#f87171]/[0.06]")}>
                <td className="max-w-[18rem] px-2 py-1 text-[11px] break-words text-[#e6edf3]">
                  {r.label}
                  <span className="ml-1 font-mono text-[10px] text-[#55606d]">{r.id}</span>
                </td>
                <td className="max-w-[16rem] px-2 py-1 font-mono text-[11px] break-words whitespace-pre-wrap text-[#8b98a5]">{r.expect}</td>
                <td className={cn("max-w-[16rem] px-2 py-1 font-mono text-[11px] break-words whitespace-pre-wrap", r.pass ? "text-[#8b98a5]" : "text-[#f87171]")}>
                  {r.got}
                </td>
                <td className="px-2 py-1 text-[11px]">
                  <span className="flex items-center gap-1">
                    {r.pass ? <Check className="size-3.5 text-[#34d399]" /> : <X className="size-3.5 text-[#f87171]" />}
                    <span className={r.pass ? "text-[#34d399]" : "text-[#f87171]"}>{r.pass ? "PASS" : "FAIL"}</span>
                  </span>
                  {!r.pass && r.note && (
                    <div className="mt-0.5 max-w-[22rem] font-mono text-[10px] leading-[1.35] break-words whitespace-pre-wrap text-[#f87171]/90">
                      {r.note}
                    </div>
                  )}
                </td>
              </tr>
            ))}
            {report.rows.length === 0 && (
              <tr>
                <td colSpan={4} className="px-2 py-2 text-center text-[11px] text-[#55606d]">
                  （報告冇行）
                </td>
              </tr>
            )}
          </tbody>
        </table>
      </div>
    </div>
  );
}

// ---------------------------------------------------------------- 主組件

export default function TestTab() {
  const running = useHud((s) => s.test.running);
  const progress = useHud((s) => s.test.progress);
  const selftest = useHud((s) => s.test.selftest);
  const connStatus = useHud((s) => s.conn.status);

  const [active, setActive] = useState<TaskKey | null>(null);
  const [reports, setReports] = useState<Partial<Record<TaskKey, ScanReport>>>(() => {
    const key = seedKey();
    const s = store.getState().test.scan;
    return key && s ? { [key]: s } : {};
  });
  const [view, setView] = useState<TaskKey | null>(() => seedKey());
  const [errors, setErrors] = useState<Partial<Record<TaskKey, string>>>({});
  const [copied, setCopied] = useState<"ok" | "fail" | null>(null);

  // 「裝置對帳」掣狀態跟 getEngine()（boot 先 setEngine；conn.status 變化已會重繪，
  //   另補 2 s tick 兜底，唔靠單一來源）。
  const [, tick] = useState(0);
  useEffect(() => {
    const id = window.setInterval(() => tick((n) => n + 1), 2000);
    return () => window.clearInterval(id);
  }, []);
  const engineConnected = getEngine()?.connected() ?? false;

  // 場景掃描可以行 30 s：unmount（切 tab）之後唔好再 setState。
  const alive = useRef(true);
  useEffect(() => {
    alive.current = true;
    return () => {
      alive.current = false;
    };
  }, []);

  const runTask = async (key: TaskKey, fn: () => Promise<unknown>) => {
    if (store.getState().test.running) return; // 掃描器唔准並發
    setActive(key);
    setErrors((prev) => {
      const next = { ...prev };
      delete next[key];
      return next;
    });
    try {
      const rep = await fn();
      if (!alive.current) return;
      if (key !== "selftest") {
        setReports((prev) => ({ ...prev, [key]: rep as ScanReport }));
        setView(key);
      }
    } catch (err) {
      if (!alive.current) return;
      // 防呆：runner 若中途抛錯而冇清 running，呢度兜底 —— 唔係成個測試台死鎖。
      if (store.getState().test.running) store.testPatch({ running: false });
      setErrors((prev) => ({ ...prev, [key]: errText(err) }));
    } finally {
      if (alive.current) setActive(null);
    }
  };

  const copyScan = async (key: TaskKey, rep: ScanReport) => {
    try {
      if (!navigator.clipboard?.writeText) throw new Error("clipboard 唔可用");
      await navigator.clipboard.writeText(scanToText(SCAN_TITLES[key], rep));
      setCopied("ok");
    } catch {
      setCopied("fail");
    } finally {
      window.setTimeout(() => {
        if (alive.current) setCopied(null);
      }, 2000);
    }
  };

  const availableKeys = useMemo(
    () => SCAN_DEFS.map((d) => d.key).filter((k) => reports[k] !== undefined),
    [reports],
  );
  const viewKey = view !== null && reports[view] !== undefined ? view : (availableKeys[availableKeys.length - 1] ?? null);
  const viewReport = viewKey !== null ? reports[viewKey] : undefined;
  const scanErrors = SCAN_DEFS.filter((d) => errors[d.key] !== undefined);

  const pct = progress.total > 0 ? (progress.done / progress.total) * 100 : 0;

  return (
    <TooltipProvider>
      <div className="flex h-full min-h-0 flex-col gap-3 overflow-y-auto">
        {/* 進度條（running 期間常駐置頂；掃描器／自檢共用 store.test.progress） */}
        {running && (
          <div className="sticky top-0 z-10 flex flex-col gap-1 rounded-lg border border-[#22d3ee]/30 bg-[#0d1117]/95 px-3 py-2 backdrop-blur-sm">
            <div className="flex items-center gap-2 text-xs">
              <Loader2 className="size-3.5 shrink-0 animate-spin text-[#22d3ee]" />
              <span className="text-[#e6edf3]">{progress.label || "執行中…"}</span>
              <span className="ml-auto font-mono text-[11px] text-[#8b98a5]">
                {progress.done}/{progress.total}
              </span>
            </div>
            <Progress value={pct} className="h-1.5 bg-[#131c26] [&_[data-slot=progress-indicator]]:bg-[#22d3ee]" />
          </div>
        )}

        {/* ── 自檢閘 ─────────────────────────────────────────── */}
        <section className={PANEL}>
          <header className="mb-2 flex flex-wrap items-center gap-2">
            <h2 className={TITLE}>自檢閘</h2>
            <span className="text-[10px] text-[#55606d]">離線自檢：對齊／pack／解碼／Tesla／Zengge／場景／LED 全鏈</span>
            <Button
              size="sm"
              disabled={running}
              onClick={() => void runTask("selftest", runSelftest)}
              className={cn(BTN_PRIMARY, "ml-auto")}
              title="跑全套自檢（每條 case 附證據一句）"
            >
              {active === "selftest" ? <Loader2 className="size-3.5 animate-spin" /> : <Play className="size-3.5" />}
              跑自檢
            </Button>
          </header>
          {errors.selftest && (
            <p className="mb-1.5 rounded border border-[#f87171]/30 bg-[#f87171]/[0.06] px-2 py-1 font-mono text-[11px] break-words text-[#f87171]">
              自檢失敗：{errors.selftest}
            </p>
          )}
          {selftest ? (
            <SelfTestResult report={selftest} />
          ) : (
            <p className="text-[11px] text-[#55606d]">未跑過 —— 撳「跑自檢」。</p>
          )}
        </section>

        {/* ── 掃描 ──────────────────────────────────────────── */}
        <section className={PANEL}>
          <header className="mb-2 flex flex-wrap items-center gap-2">
            <h2 className={TITLE}>掃描</h2>
            <span className="text-[10px] text-[#55606d]">報告表：項目／期望／實際／結果</span>
            {connStatus !== "connected" && (
              <span className="ml-auto text-[10px] text-[#8b98a5]">
                對帳需連接（現況：{CONN_ZH[connStatus]}）
              </span>
            )}
          </header>

          <div className="flex flex-wrap gap-3">
            {SCAN_DEFS.map((d) => {
              const disabled = running || (d.needsConn === true && !engineConnected);
              const btn = (
                <Button
                  size="sm"
                  disabled={disabled}
                  onClick={() => void runTask(d.key, d.run)}
                  title={d.desc}
                  className={BTN_RUN}
                >
                  {active === d.key ? <Loader2 className="size-3.5 animate-spin" /> : <d.icon className="size-3.5" />}
                  {d.label}
                </Button>
              );
              return (
                <div key={d.key} className="flex flex-col gap-0.5">
                  {d.needsConn ? (
                    <Tooltip>
                      <TooltipTrigger asChild>
                        {/* disabled <button> 唔出 pointer event ⇒ 用 span 掛 tooltip 觸發 */}
                        <span className="inline-flex">{btn}</span>
                      </TooltipTrigger>
                      {disabled && (
                        <TooltipContent className="bg-[#111827] text-[#e6edf3]">
                          {!engineConnected ? "要先連接（mock 或 serial）" : "等現行掃描完成"}
                        </TooltipContent>
                      )}
                    </Tooltip>
                  ) : (
                    btn
                  )}
                  <span className="max-w-[17rem] text-[10px] leading-[1.35] text-[#55606d]">{d.desc}</span>
                </div>
              );
            })}
          </div>

          {scanErrors.length > 0 && (
            <div className="mt-2 flex flex-col gap-1">
              {scanErrors.map((d) => (
                <p
                  key={d.key}
                  className="rounded border border-[#f87171]/30 bg-[#f87171]/[0.06] px-2 py-1 font-mono text-[11px] break-words text-[#f87171]"
                >
                  {d.label} 失敗：{errors[d.key]}
                </p>
              ))}
            </div>
          )}

          {availableKeys.length > 0 && viewKey !== null && viewReport && (
            <div className="mt-3 flex flex-col gap-2">
              <div className="flex flex-wrap items-center gap-1">
                {availableKeys.map((k) => (
                  <button
                    key={k}
                    type="button"
                    onClick={() => setView(k)}
                    className={cn(
                      "rounded border px-1.5 py-px text-[10px] leading-4 transition-colors",
                      k === viewKey
                        ? "border-[#22d3ee]/50 bg-[#22d3ee]/10 text-[#22d3ee]"
                        : "border-[#1c2530] text-[#55606d] hover:text-[#8b98a5]",
                    )}
                  >
                    {SCAN_TITLES[k]}
                  </button>
                ))}
                <span className="ml-auto font-mono text-[10px] text-[#55606d]">kind={viewReport.kind}</span>
              </div>
              <ScanReportView
                title={SCAN_TITLES[viewKey]}
                report={viewReport}
                copied={copied}
                onCopy={() => void copyScan(viewKey, viewReport)}
              />
            </div>
          )}
        </section>

        {/* ── 提示 ──────────────────────────────────────────── */}
        <p className="rounded-lg border border-[#1c2530] bg-[#0d1117]/60 px-3 py-2 text-[11px] leading-[1.5] text-[#8b98a5]">
          掃描係純離線計算（pack→解碼→LED 鏡像），裝置對帳會實際送幀去韌體／mock 讀返 [Tesla] 行。
        </p>
      </div>
    </TooltipProvider>
  );
}
