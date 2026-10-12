// App 外殼 —— 引導（固件位表 → 引擎）＋分頁容器＋底部日誌抽屜。
//
// 引導次序（位表 = 唯一真相，同 Python 一致思路）：
//   loadFirmwareTables()（由 repo 固件源實時解析 Raw76Codec.cpp／vdf_fields.json，
//   經 vite firmwareAssets 中間件）
//     → createHudEngine({ table, findScene }) → setEngine()
//   位表載入失敗 ⇒ 顯示錯誤＋重試，唔會靜靜死。
import { useEffect, useState, type ReactNode } from "react";
import {
  Binary, Clapperboard, FlaskConical, Gauge, Lightbulb, Loader2, Monitor, ScrollText,
  SlidersHorizontal, TerminalSquare, TriangleAlert,
} from "lucide-react";
import { Button } from "@/components/ui/button";
import { Tabs, TabsContent, TabsList, TabsTrigger } from "@/components/ui/tabs";
import { ConnectionBar } from "@/components/hud/shell/ConnectionBar";
import { LogPanel } from "@/components/hud/console/LogPanel";
import DashboardTab from "@/components/hud/dashboard/DashboardTab";
import ScenesTab from "@/components/hud/scenes/ScenesTab";
import ControlsTab from "@/components/hud/controls/ControlsTab";
import FrameTab from "@/components/hud/frame/FrameTab";
import LedTab from "@/components/hud/led/LedTab";
import DisplayTab from "@/components/hud/display/DisplayTab";
import TestTab from "@/components/hud/test/TestTab";
import ConsoleTab from "@/components/hud/console/ConsoleTab";
import { loadFirmwareTables } from "@/lib/hud/fw/fields";
import { createHudEngine } from "@/lib/hud/engine/create";
import { getEngine, setEngine } from "@/lib/hud/engine/instance";
import { findScene } from "@/lib/hud/scenes";
import { store, useHud } from "@/lib/hud/store";

const TABS = [
  { id: "dashboard", label: "儀表", icon: Gauge, Comp: DashboardTab },
  { id: "scenes", label: "場景", icon: Clapperboard, Comp: ScenesTab },
  { id: "controls", label: "全欄位", icon: SlidersHorizontal, Comp: ControlsTab },
  { id: "frame", label: "訊框", icon: Binary, Comp: FrameTab },
  { id: "led", label: "LED", icon: Lightbulb, Comp: LedTab },
  { id: "display", label: "顯示", icon: Monitor, Comp: DisplayTab },
  { id: "test", label: "測試", icon: FlaskConical, Comp: TestTab },
  { id: "console", label: "終端", icon: TerminalSquare, Comp: ConsoleTab },
] as const;

function BootGate({ children }: { children: ReactNode }) {
  const ready = useHud((s) => s.boot.ready);
  const error = useHud((s) => s.boot.error);
  const [attempt, setAttempt] = useState(0);

  useEffect(() => {
    let cancelled = false;
    store.setBoot({ ready: false, error: null });
    loadFirmwareTables()
      .then((tables) => {
        if (cancelled) return;
        if (tables.errors.length > 0) {
          store.pushLog("ui", `位表閘：${tables.errors.join("；")}`, performance.now());
        }
        if (!getEngine()) setEngine(createHudEngine({ table: tables.table, findScene }));
        store.setBoot({ ready: true, error: null, tables });
      })
      .catch((e: unknown) => {
        if (cancelled) return;
        store.setBoot({ error: e instanceof Error ? e.message : String(e) });
      });
    return () => { cancelled = true; };
  }, [attempt]);

  if (error) {
    return (
      <div className="flex flex-1 items-center justify-center p-8">
        <div className="flex max-w-lg flex-col items-center gap-3 rounded-lg border border-red-500/30 bg-red-500/5 p-6 text-center">
          <TriangleAlert className="size-6 text-red-400" />
          <div className="text-sm font-medium">固件位表載入失敗</div>
          <div className="font-mono text-xs text-muted-foreground">{error}</div>
          <div className="text-xs text-muted-foreground">
            位表由 repo 固件源（src/Raw76Codec.cpp、vdf_fields.json）經 dev 中間件提供 ——
            請確認喺 tools/hud_web 用 <span className="font-mono">npm run dev</span> 起服務。
          </div>
          <Button size="sm" onClick={() => setAttempt((n) => n + 1)}>重試</Button>
        </div>
      </div>
    );
  }

  if (!ready) {
    return (
      <div className="flex flex-1 items-center justify-center gap-2 p-8 text-sm text-muted-foreground">
        <Loader2 className="size-4 animate-spin" />
        載入固件位表（Raw76Codec.cpp／vdf_fields.json）…
      </div>
    );
  }

  return <>{children}</>;
}

function LogDrawer() {
  const [open, setOpen] = useState(true);
  const total = useHud((s) => s.log.total);
  return (
    <div className="shrink-0 border-t border-border bg-card/60">
      <button
        type="button"
        className="flex w-full items-center gap-2 px-4 py-1.5 text-xs text-muted-foreground hover:text-foreground"
        onClick={() => setOpen((v) => !v)}
      >
        <ScrollText className="size-3.5" />
        日誌
        <span className="font-mono tabular-nums">Σ {total}</span>
        <span className="ml-auto">{open ? "收起 ▾" : "展開 ▸"}</span>
      </button>
      {open && <LogPanel compact />}
    </div>
  );
}

export default function App() {
  return (
    <div className="flex h-dvh flex-col overflow-hidden bg-background text-foreground">
      <ConnectionBar />
      <BootGate>
        <Tabs defaultValue="dashboard" className="min-h-0 flex-1 gap-0">
          <div className="border-b border-border bg-card/40 px-4 pt-2">
            <TabsList variant="line">
              {TABS.map(({ id, label, icon: Icon }) => (
                <TabsTrigger key={id} value={id} className="gap-1.5 px-3">
                  <Icon className="size-3.5" />
                  {label}
                </TabsTrigger>
              ))}
            </TabsList>
          </div>
          {TABS.map(({ id, Comp }) => (
            <TabsContent key={id} value={id} className="min-h-0 overflow-auto px-4 py-3">
              <Comp />
            </TabsContent>
          ))}
        </Tabs>
        <LogDrawer />
      </BootGate>
    </div>
  );
}
