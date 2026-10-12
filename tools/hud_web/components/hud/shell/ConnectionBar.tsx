// ConnectionBar — 頂欄：連線控制／狀態／節奏／計數。
//
// 契約（lib/hud/engine/types.ts）：
//   · engine.connect("serial"|"mock") 失敗會 throw；錯誤咪入 store.conn.error 顯示。
//   · setRate／setAutoTs 即刻生效（引擎下一週期跟住變）。
// Web Serial 只喺 Chrome／Edge（127.0.0.1 算 secure context；file:// 唔得）。
import { useState } from "react";
import { Cable, Loader2, Plug, TriangleAlert, Unplug, Usb } from "lucide-react";
import { Button } from "@/components/ui/button";
import { Switch } from "@/components/ui/switch";
import { getEngine } from "@/lib/hud/engine/instance";
import { useHud, store } from "@/lib/hud/store";
import { cn } from "@/lib/utils";

const RATES = [1, 2, 5, 10, 20];

function statusDot(status: string): string {
  switch (status) {
    case "connected": return "bg-emerald-400 shadow-[0_0_6px_#34d399aa]";
    case "connecting": return "bg-amber-400 animate-pulse";
    case "error": return "bg-red-400 shadow-[0_0_6px_#f87171aa]";
    default: return "bg-zinc-600";
  }
}

function statusText(mode: string | null, status: string, portLabel: string): string {
  if (status === "connected") {
    return mode === "mock" ? "模擬裝置（虛擬韌體）" : portLabel || "已連線";
  }
  if (status === "connecting") return "連線中…";
  if (status === "error") return "連線失敗";
  return "未連線";
}

function fmtBytes(n: number): string {
  if (n < 1024) return `${n} B`;
  if (n < 1024 * 1024) return `${(n / 1024).toFixed(1)} KB`;
  return `${(n / (1024 * 1024)).toFixed(2)} MB`;
}

export function ConnectionBar() {
  const mode = useHud((s) => s.conn.mode);
  const status = useHud((s) => s.conn.status);
  const portLabel = useHud((s) => s.conn.portLabel);
  const error = useHud((s) => s.conn.error);
  const rateHz = useHud((s) => s.conn.rateHz);
  const autoTs = useHud((s) => s.conn.autoTs);
  const sentFrames = useHud((s) => s.conn.sentFrames);
  const txBytes = useHud((s) => s.conn.txBytes);
  const rxLines = useHud((s) => s.conn.rxLines);
  const [busy, setBusy] = useState(false);

  const serialOk = typeof navigator !== "undefined" && "serial" in navigator;
  const connected = status === "connected";
  const connecting = status === "connecting" || busy;

  async function doConnect(m: "serial" | "mock") {
    const eng = getEngine();
    if (!eng) return;
    setBusy(true);
    store.connPatch({ status: "connecting", error: null });
    try {
      await eng.connect(m);
    } catch (e) {
      store.connPatch({ status: "error", error: e instanceof Error ? e.message : String(e), mode: null });
    } finally {
      setBusy(false);
    }
  }

  async function doDisconnect() {
    const eng = getEngine();
    if (!eng) return;
    setBusy(true);
    try {
      await eng.disconnect();
    } catch (e) {
      store.connPatch({ status: "error", error: e instanceof Error ? e.message : String(e) });
    } finally {
      setBusy(false);
    }
  }

  return (
    <header className="flex flex-wrap items-center gap-x-4 gap-y-2 border-b border-border bg-card/80 px-4 py-2">
      <div className="flex items-center gap-2">
        <Usb className="size-4 text-primary" />
        <span className="text-sm font-semibold tracking-wide">
          TITA <span className="text-primary">HUD</span> 注入台
        </span>
      </div>

      <div className="flex items-center gap-2" role="status">
        <span className={cn("inline-block size-2 rounded-full", statusDot(status))} />
        <span className="font-mono text-xs text-muted-foreground">{statusText(mode, status, portLabel)}</span>
      </div>

      <div className="flex items-center gap-1.5">
        <Button
          size="sm"
          variant={connected && mode === "serial" ? "secondary" : "default"}
          disabled={connecting || connected || !serialOk}
          title={serialOk ? "開 Chrome 裝置選擇器揀 COM 埠" : "此瀏覽器唔支援 Web Serial（要用 Chrome／Edge）"}
          onClick={() => void doConnect("serial")}
        >
          {connecting && mode !== "mock" ? <Loader2 className="animate-spin" /> : <Cable />}
          連線 COM
        </Button>
        <Button
          size="sm"
          variant={connected && mode === "mock" ? "secondary" : "outline"}
          disabled={connecting || connected}
          title="虛擬韌體（無需硬件）：回聲 [Tesla] 診斷行同 '~' 命令"
          onClick={() => void doConnect("mock")}
        >
          <Plug />模擬裝置
        </Button>
        <Button size="sm" variant="outline" disabled={!connected || connecting} onClick={() => void doDisconnect()}>
          <Unplug />斷開
        </Button>
      </div>

      {!serialOk && (
        <span className="flex items-center gap-1 text-xs text-amber-400">
          <TriangleAlert className="size-3.5" />Web Serial 唔可用（請用 Chrome 開 127.0.0.1）
        </span>
      )}

      <div className="ml-auto flex flex-wrap items-center gap-x-4 gap-y-2">
        <label className="flex items-center gap-1.5 text-xs text-muted-foreground">
          節奏
          <select
            className="h-6 rounded border border-border bg-secondary px-1 font-mono text-xs text-foreground outline-none focus-visible:ring-1 focus-visible:ring-ring"
            value={rateHz}
            disabled={!connected}
            onChange={(e) => {
              const hz = Number(e.target.value);
              store.connPatch({ rateHz: hz });
              getEngine()?.setRate(hz);
            }}
          >
            {RATES.map((hz) => (
              <option key={hz} value={hz}>{hz} Hz</option>
            ))}
          </select>
        </label>

        <label className="flex cursor-pointer items-center gap-1.5 text-xs text-muted-foreground">
          <Switch
            size="sm"
            checked={autoTs}
            disabled={!connected}
            onCheckedChange={(on) => {
              store.connPatch({ autoTs: on });
              getEngine()?.setAutoTs(on);
            }}
          />
          自動時間戳
        </label>

        <span className="font-mono text-xs tabular-nums text-muted-foreground">
          <span className="text-foreground">{sentFrames}</span> 幀 · TX {fmtBytes(txBytes)} · RX {rxLines} 行
        </span>
      </div>

      {error && (
        <div className="flex w-full items-center gap-1.5 text-xs text-red-400">
          <TriangleAlert className="size-3.5 shrink-0" />
          <span className="truncate">{error}</span>
          <button
            type="button"
            className="ml-1 shrink-0 text-muted-foreground underline-offset-2 hover:underline"
            onClick={() => store.connPatch({ error: null })}
          >
            清除
          </button>
        </div>
      )}
    </header>
  );
}
