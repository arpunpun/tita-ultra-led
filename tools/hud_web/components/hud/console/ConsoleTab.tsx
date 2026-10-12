// ConsoleTab — 全終端頁：全高 LogPanel ＋ '~' 命令列（快速 chips／送出／歷史）。
//
// 送出紀律：唔喺前端假 echo（韌體／mock 自己會回行落 log），但另外落一條 cmd 日誌
//   `$ ~X`，等用家一定見到自己送咗咩（store.pushLog —— cmd 行唔計入 conn.rxLines）。
//
// 命令對帳自 src/TeslaSerial.cpp teslaHandleCommandChar（'~' 命令只喺 HUD_DEBUG_UI=1 映像生效）：
//   ⚠ 刻意唔提供 ~F / ~F=GO / ~FORMAT：會抹 FlightLog flash 分區（不可逆）；
//     Python 工具（tools/hud_simulator.py row3 註釋）同樣刻意唔做掣 —— 維持呢條規矩。
//     （輸入欄冇攔：真要用家自己打嘅，責任喺佢。）
import { useEffect, useState } from "react";
import { Send } from "lucide-react";

import { LogPanel } from "@/components/hud/console/LogPanel";
import { Button } from "@/components/ui/button";
import { Input } from "@/components/ui/input";
import { cn } from "@/lib/utils";
import { getEngine } from "@/lib/hud/engine/instance";
import { store, useHud, type HudState } from "@/lib/hud/store";

type ConnStatus = HudState["conn"]["status"];

const STATUS_ZH: Record<ConnStatus, string> = {
  idle: "未連接",
  connecting: "連接中",
  connected: "已連接",
  error: "錯誤",
};
const STATUS_DOT: Record<ConnStatus, string> = {
  idle: "bg-[#55606d]",
  connecting: "bg-[#fbbf24]",
  connected: "bg-[#34d399]",
  error: "bg-[#f87171]",
};
const STATUS_TXT: Record<ConnStatus, string> = {
  idle: "text-[#8b98a5]",
  connecting: "text-[#fbbf24]",
  connected: "text-[#34d399]",
  error: "text-[#f87171]",
};

/** 快速命令：desc 同 TeslaSerial.cpp 分支對帳（一行一句）。 */
const QUICK: ReadonlyArray<{ cmd: string; desc: string }> = [
  { cmd: "~D", desc: "BLE 診斷（印 [BLEDBG] state／fail／scan／retry）" },
  { cmd: "~SEAM", desc: "撕裂縫光學探針（無參＝韌體預設 20 s）" },
  { cmd: "~SEAM=OFF", desc: "停止撕裂縫探針" },
  { cmd: "~SEAM=3", desc: "撕裂縫探針 3 s（P 檔靜止限定，行車自動退出）" },
  { cmd: "~L", desc: "匯出 FlightLog 到 USB（#FLIGHTLOG BEGIN/END）" },
  { cmd: "~SENT", desc: "哨兵閃動 3 下（視覺測試；觸發閘未接）" },
  { cmd: "~BYE", desc: "告別圖 5 秒預覽（唔改熄屏判定）" },
  { cmd: "~R", desc: "即刻重連 Tesla BLE" },
];

export default function ConsoleTab() {
  const status = useHud((s) => s.conn.status);
  const mode = useHud((s) => s.conn.mode);
  const portLabel = useHud((s) => s.conn.portLabel);

  const [text, setText] = useState("");
  const [hist, setHist] = useState<string[]>([]);
  const [histIdx, setHistIdx] = useState(-1); // -1 = 唔喺翻歷史（編輯中）

  // connected 真相喺 engine 單例（boot 完成先 setEngine）；除咗 conn.status 變化，
  //   再每 2 s 補一次 tick 重評，唔靠單一來源。
  const [, tick] = useState(0);
  useEffect(() => {
    const id = window.setInterval(() => tick((n) => n + 1), 2000);
    return () => window.clearInterval(id);
  }, []);
  const connected = getEngine()?.connected() ?? false;

  const send = (raw: string) => {
    const t = raw.trim();
    if (t.length === 0) return;
    const engine = getEngine();
    if (!engine || !engine.connected()) return;
    // 唔帶 '~' 前綴會被韌體當位元組流（唔係命令）：自動補。
    const cmd = t.startsWith("~") ? t : `~${t}`;
    engine.sendCommand(cmd); // engine 自動補 "\n"
    store.pushLog("cmd", `$ ${cmd}`, performance.now());
    setHist((h) => (h[h.length - 1] === cmd ? h : [...h, cmd].slice(-50)));
    setHistIdx(-1);
    setText("");
  };

  /** ↑↓ 翻歷史（同 shell 一樣：最舊／最新兩端停）。 */
  const recall = (dir: -1 | 1) => {
    if (hist.length === 0) return;
    let next: number;
    if (dir === -1) next = histIdx === -1 ? hist.length - 1 : Math.max(0, histIdx - 1);
    else next = histIdx === -1 ? -1 : histIdx >= hist.length - 1 ? -1 : histIdx + 1;
    setHistIdx(next);
    setText(next === -1 ? "" : hist[next]);
  };

  return (
    <div className="flex h-full min-h-0 flex-col gap-2">
      <div className="min-h-0 flex-1">
        <LogPanel />
      </div>

      {/* 命令列 */}
      <div className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 px-2.5 py-2">
        {/* 圖例：每粒 chip 做咩 */}
        <div className="mb-1.5 flex flex-wrap items-center gap-x-3 gap-y-0.5 text-[10px] leading-4 text-[#8b98a5]">
          <span className="text-[#7d8a99]">'~' 命令（HUD_DEBUG_UI=1 映像先認）：</span>
          {QUICK.map((q) => (
            <span key={q.cmd}>
              <span className="font-mono text-[#67e8f9]">{q.cmd}</span> {q.desc}
            </span>
          ))}
        </div>

        {/* 快速 chips */}
        <div className="mb-1.5 flex flex-wrap items-center gap-1">
          {QUICK.map((q) => (
            <button
              key={q.cmd}
              type="button"
              title={q.desc}
              disabled={!connected}
              onClick={() => send(q.cmd)}
              className={cn(
                "rounded border px-1.5 py-0.5 font-mono text-[10px] leading-4 transition-colors",
                connected
                  ? "border-[#1c2530] bg-[#111827]/60 text-[#c9d4df] hover:border-[#22d3ee]/50 hover:text-[#22d3ee]"
                  : "cursor-not-allowed border-[#1c2530]/60 text-[#55606d] opacity-60",
              )}
            >
              {q.cmd}
            </button>
          ))}
          {!connected && <span className="ml-auto text-[10px] text-[#fbbf24]">未連接（去頂欄 Connect）</span>}
        </div>

        {/* 輸入列 */}
        <form
          className="flex flex-wrap items-center gap-2"
          onSubmit={(e) => {
            e.preventDefault();
            send(text);
          }}
        >
          <span className={cn("select-none font-mono text-xs", connected ? "text-[#22d3ee]" : "text-[#55606d]")}>$</span>
          <Input
            value={text}
            onChange={(e) => setText(e.target.value)}
            onKeyDown={(e) => {
              if (e.key === "ArrowUp") {
                e.preventDefault();
                recall(-1);
              } else if (e.key === "ArrowDown") {
                e.preventDefault();
                recall(1);
              }
            }}
            disabled={!connected}
            placeholder={connected ? "輸入 '~' 命令（Enter 送出；↑↓ 摞歷史）" : "未連接（去頂欄 Connect）"}
            autoComplete="off"
            spellCheck={false}
            autoFocus
            className="h-7 min-w-[12rem] flex-1 rounded border-[#1c2530] bg-[#0b0f14] px-2 font-mono text-xs text-[#e6edf3] placeholder:text-[#55606d] focus-visible:border-[#22d3ee]/50 focus-visible:ring-2 focus-visible:ring-[#22d3ee]/20 disabled:opacity-50 md:text-xs"
          />
          <Button
            type="submit"
            size="sm"
            disabled={!connected || text.trim().length === 0}
            className="h-7 gap-1 border border-[#22d3ee]/40 bg-[#22d3ee]/15 px-2.5 text-xs text-[#22d3ee] hover:bg-[#22d3ee]/25 hover:text-[#67e8f9]"
          >
            <Send className="size-3" /> 送出
          </Button>
          <span className="ml-auto flex items-center gap-1.5 text-[10px] whitespace-nowrap text-[#8b98a5]">
            <span className={cn("inline-block size-1.5 rounded-full", STATUS_DOT[status])} />
            <span className="font-mono">{mode ?? "—"}</span>
            <span className={STATUS_TXT[status]}>{STATUS_ZH[status]}</span>
            {portLabel.length > 0 && <span className="font-mono text-[#55606d]">{portLabel}</span>}
          </span>
        </form>
      </div>
    </div>
  );
}
