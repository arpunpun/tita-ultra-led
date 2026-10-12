// FrameTab — 最後實送幀檢視：信封／hex dump／128 欄位矩陣／TPMS mux 預覽。
//
// WHY 呢個 tab 特登訂閱 model slice：frame identity 每 tick 換新，係「想」10 Hz 睇住實送
// 內容量 —— 其餘 tab 唔好學。逐幀 diff 嘅做法：useMemo 釘住 [tables, frame]，
// prevFrameRef 喺 commit 後先更新 ⇒ 普通 re-render（例如改車況）會撞返 memo cache，
// 高亮唔會喺無關互動時閃走。
import { memo, useCallback, useEffect, useMemo, useRef, useState } from "react";
import { Check, Copy } from "lucide-react";
import { Button } from "@/components/ui/button";
import type { FieldDef } from "@/lib/hud/fw/fields";
import { hexCompact, hexDump, unpackFrame, unpackSigned } from "@/lib/hud/raw76/pack";
import {
  GEAR_NAME, PSI_PER_BAR, TPMS_BAR_PER_RAW, TPMS_RAW_MAX, TPMS_WHEELS, muxTpms,
} from "@/lib/hud/raw76/defaults";
import { useHud } from "@/lib/hud/store";
import { ENVELOPE, FRAME_BYTES } from "@/lib/hud/types";
import { cn } from "@/lib/utils";

const AMBER = "#fbbf24";
const CYAN = "#22d3ee";

const milesToKm = (raw: number): number => Math.floor((raw * 1609344 + 500000) / 1000000);
const tpmsBar = (raw: number): number | null =>
  raw >= 1 && raw <= TPMS_RAW_MAX ? raw * TPMS_BAR_PER_RAW : null;

/** 單欄解碼附加資訊（curated；純顯示）。 */
function decodeExtra(name: string, raw: number): string | null {
  switch (name) {
    case "steeringAngle":
      return `舵角 ≙ ${((raw - 8192) / 10).toFixed(1)} °（(raw−8192)/10）`;
    case "gear":
      return `檔位 ≙ ${GEAR_NAME[raw] ?? "（0/5/6/7 無效 ⇒ 車落 P）"}`;
    case "uiSpeed":
      return raw <= 510 ? `${raw} km/h（distanceUnits=1 時 raw 係英里）` : "511 = SNA 保留舊值";
    case "fusedSpeedLimit":
      return raw > 0 ? `牌面 ${raw * 5} km/h` : "冇牌面";
    case "displayBrightness":
      return `≙ ${Math.round((raw * 100) / 127)} %`;
    case "uSOE":
      return raw >= 1 && raw <= 100 ? `${raw} %` : "唔喺 1..100 ⇒ 保留舊值";
    case "uiRange":
      return raw > 0 && raw !== 1023 ? `${raw} mi ≙ ${milesToKm(raw)} km` : "0/1023 = SNA 保留舊值";
    case "TPMSLocation":
      return `輪位 ≙ ${TPMS_WHEELS[raw] ?? "越界（>3 韌體唔收）"}`;
    case "tpmsPressure": {
      const bar = tpmsBar(raw);
      return bar === null
        ? "無效（0 或 ≥200 ⇒ 韌體丟幀）"
        : `${bar.toFixed(3)} bar / ${(bar * PSI_PER_BAR).toFixed(1)} PSI`;
    }
    case "temperature":
      return raw === 0 || raw === 2047 ? "SNA 保留舊值" : "單位隨 tempIdx（0 車內 /10−40、1 車外 /2−40）";
    case "chargeStatus":
      return raw >= 2 ? "⇒ isChargingNow" : "";
    default:
      return null;
  }
}

// ---------------------------------------------------------------- 每幀 diff

interface FieldRowData {
  def: FieldDef;
  value: number;        // 無號 raw
  signedValue: number;  // 二補數還原（signed 欄先有意義）
  changedBits: number;  // 同上一幀 XOR
  changed: boolean;
}

interface FrameDiff {
  rows: FieldRowData[];
  changedCount: number;
  hasPrev: boolean;
}

function computeDiff(table: { list: FieldDef[]; byName: Map<string, FieldDef> }, prev: Uint8Array | null, frame: Uint8Array): FrameDiff {
  const rows: FieldRowData[] = [];
  let changedCount = 0;
  for (const def of table.list) {
    const value = unpackFrame(table, frame, def.name);
    let changed = false;
    let changedBits = 0;
    if (prev) {
      const p = unpackFrame(table, prev, def.name);
      changedBits = (value ^ p) >>> 0;
      changed = changedBits !== 0;
      if (changed) changedCount++;
    }
    rows.push({
      def,
      value,
      signedValue: def.signed ? unpackSigned(table, frame, def.name) : value,
      changedBits,
      changed,
    });
  }
  return { rows, changedCount, hasPrev: prev !== null };
}

// ---------------------------------------------------------------- hex dump

const HEX_COLS = 16;

const HexDump = memo(function HexDump({ frame }: { frame: Uint8Array }) {
  const bytes = useMemo(() => hexDump(frame).split(" "), [frame]);
  const rows = Math.ceil(bytes.length / HEX_COLS);
  return (
    <div className="space-y-0.5 font-mono text-[11px] leading-5 tabular-nums">
      {Array.from({ length: rows }, (_, r) => {
        const start = r * HEX_COLS;
        const chunk = bytes.slice(start, start + HEX_COLS);
        return (
          <div key={r} className="flex items-baseline gap-2">
            <span className="text-[#5c6975]">{start.toString(16).toUpperCase().padStart(2, "0")}</span>
            <span className="flex gap-1">
              {chunk.map((b, i) => (
                <span key={i} className={cn(b === "00" ? "text-[#3d4853]" : "text-[#e6edf3]")}>{b}</span>
              ))}
            </span>
            <span className="ml-auto hidden text-[#5c6975] lg:inline">
              {chunk.map((b) => {
                const v = parseInt(b, 16);
                return v >= 32 && v <= 126 ? String.fromCharCode(v) : ".";
              }).join("")}
            </span>
          </div>
        );
      })}
    </div>
  );
});

// ---------------------------------------------------------------- 位矩陣一行

const MatrixRow = memo(function MatrixRow({
  data, selected, onSelect,
}: {
  data: FieldRowData; selected: boolean; onSelect: (name: string) => void;
}) {
  const { def, value, signedValue, changedBits, changed } = data;
  return (
    <button
      type="button"
      onClick={() => onSelect(def.name)}
      className={cn(
        "grid w-full grid-cols-[190px_minmax(0,1fr)_76px] items-center gap-2 px-2 py-[3px] text-left",
        "hover:bg-[#11161d]",
        selected && "bg-[#22d3ee]/10 ring-1 ring-inset ring-[#22d3ee]/40",
      )}
    >
      <span className="truncate font-mono text-[11px]" title={`${def.name} ${def.width}u@${def.bit}`}>
        <span className={cn(changed ? "text-[#fbbf24]" : "text-[#e6edf3]")}>{def.name}</span>
        <span className="ml-1 text-[10px] text-[#5c6975]">
          {def.width}u@{def.bit}
          {def.signed ? "s" : ""}
        </span>
      </span>
      <span className="flex flex-nowrap items-center gap-[2px]">
        {Array.from({ length: def.width }, (_, k) => {
          const filled = ((value >>> k) & 1) === 1;
          const bitChanged = ((changedBits >>> k) & 1) === 1;
          return (
            <span
              key={k}
              title={`bit ${def.bit + k}`}
              className={cn(
                "h-[7px] w-[7px] shrink-0 rounded-[1px]",
                bitChanged ? "bg-[#fbbf24]" : filled ? "bg-[#22d3ee]" : "bg-[#1c2530]",
              )}
            />
          );
        })}
      </span>
      <span
        className={cn("text-right font-mono text-[11px] tabular-nums", def.signed ? "text-[#a78bfa]" : "text-[#e6edf3]")}
        title={def.signed ? `signed ${signedValue}（raw ${value}）` : `raw ${value}`}
      >
        {def.signed ? signedValue : value}
      </span>
    </button>
  );
});

// ---------------------------------------------------------------- 主體

export default function FrameTab() {
  const tables = useHud((s) => s.boot.tables);
  const frame = useHud((s) => s.model.frame);
  const frameIndex = useHud((s) => s.model.frameIndex);
  const injectState = useHud((s) => s.inject.state);
  const injectTpms = useHud((s) => s.inject.tpms);
  const [selected, setSelected] = useState<string | null>(null);
  const [copied, setCopied] = useState(false);

  // 上一幀 ref：喺 commit 後先更新（唔係 render 中途），memo cache 先至穩得住。
  const prevRef = useRef<Uint8Array | null>(null);
  const diff = useMemo(
    () => (tables ? computeDiff(tables.table, prevRef.current, frame) : null),
    [tables, frame],
  );
  useEffect(() => {
    prevRef.current = frame;
  }, [frame]);

  const onSelect = useCallback((name: string) => {
    setSelected((cur) => (cur === name ? null : name));
  }, []);

  const mux = useMemo(
    () => (tables ? muxTpms(injectState, injectTpms, frameIndex) : null),
    [tables, injectState, injectTpms, frameIndex],
  );

  const copy = useCallback(async () => {
    try {
      await navigator.clipboard.writeText(hexCompact(frame));
      setCopied(true);
      window.setTimeout(() => setCopied(false), 1200);
    } catch {
      // 非 secure context 冇 clipboard —— 唔阻住任何嘢，照看 hex。
    }
  }, [frame]);

  if (!tables || !diff || !mux) {
    return (
      <div className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-6 text-center text-sm text-[#8b98a5]">
        韌體位表未載入 —— 等 boot 完成。
      </div>
    );
  }

  const idx = frameIndex;
  const wheel = TPMS_WHEELS[idx % 4] ?? "FL";
  const sel = selected ? (diff.rows.find((r) => r.def.name === selected) ?? null) : null;
  const selExtra = sel ? decodeExtra(sel.def.name, sel.value) : null;
  const anyNonZero = frame.some((b) => b !== 0);

  // TPMS mux 對帳：幀內實值 vs mux 期望（pack 前覆寫，應該一致）。
  const fwLoc = unpackFrame(tables.table, frame, "TPMSLocation");
  const fwPressure = unpackFrame(tables.table, frame, "tpmsPressure");
  const fwSoft = unpackFrame(tables.table, frame, "tpmsSoftWarning");
  const fwHard = unpackFrame(tables.table, frame, "tpmsHardWarning");
  const muxMatch = fwLoc === (mux.TPMSLocation ?? 0) && fwPressure === (mux.tpmsPressure ?? 0)
    && fwSoft === (mux.tpmsSoftWarning ?? 0) && fwHard === (mux.tpmsHardWarning ?? 0);

  return (
    <div className="space-y-3">
      {/* —— 信封／概括 —— */}
      <section className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
        <div className="flex flex-wrap items-center gap-x-4 gap-y-2 text-xs">
          <span className="flex items-center gap-2">
            <span className="text-[11px] uppercase tracking-wider text-[#7d8a99]">信封</span>
            <span className="font-mono text-[#22d3ee]">{hexDump(ENVELOPE)}</span>
            <span className="text-[#8b98a5]">＋ {FRAME_BYTES}B payload ＝ 79B</span>
          </span>
          <span className="flex items-center gap-2">
            <span className="text-[11px] uppercase tracking-wider text-[#7d8a99]">frameIndex</span>
            <span className="font-mono tabular-nums text-[#e6edf3]">{idx}</span>
          </span>
          <span className="flex items-center gap-2">
            <span className="text-[11px] uppercase tracking-wider text-[#7d8a99]">本幀 TPMS 輪</span>
            <span className="font-mono text-[#e6edf3]">{wheel}（{idx} % 4 = {idx % 4}）</span>
          </span>
          <span className="ml-auto flex items-center gap-2">
            <Button
              variant="outline"
              size="sm"
              className="h-6 border-[#1c2530] bg-transparent px-2 text-[10px] text-[#8b98a5] hover:bg-[#161d26]"
              onClick={() => { void copy(); }}
            >
              {copied ? <Check className="mr-1 size-3 text-[#22d3ee]" /> : <Copy className="mr-1 size-3" />}
              {copied ? "已複製" : "複製 hexCompact"}
            </Button>
          </span>
        </div>
        <p className="mt-1.5 text-[10px] text-[#7d8a99]">
          由最後實送幀反解（同一份韌體位表）—— 「模型」slice 即係送出咗嘅嘢。
          {!anyNonZero && <span className="ml-2 text-[#fbbf24]">⚠ 76B 全零：未送過幀。</span>}
        </p>
      </section>

      <div className="grid gap-3 lg:grid-cols-[minmax(0,1.15fr)_minmax(0,1fr)]">
        {/* —— hex dump —— */}
        <section className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
          <header className="mb-2 flex items-center justify-between">
            <h3 className="text-[11px] uppercase tracking-wider text-[#7d8a99]">76B Hex（offset 00–4B）</h3>
            <span className="font-mono text-[10px] text-[#5c6975]">A5 A5 5A 之後嘅 payload</span>
          </header>
          <HexDump frame={frame} />
        </section>

        <div className="space-y-3">
          {/* —— TPMS mux 預覽 —— */}
          <section className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
            <header className="mb-2 flex items-center justify-between">
              <h3 className="text-[11px] uppercase tracking-wider text-[#7d8a99]">TPMS mux 預覽（本幀帶邊輪）</h3>
              <span className={cn("font-mono text-[10px]", muxMatch ? "text-[#34d399]" : "text-[#fbbf24]")}>
                {muxMatch ? "幀內＝mux 期望 ✓" : "幀內≠mux 期望（未送幀？）"}
              </span>
            </header>
            <div className="grid grid-cols-2 gap-2 font-mono text-[11px] tabular-nums sm:grid-cols-4">
              {[
                ["TPMSLocation", `${mux.TPMSLocation ?? 0} (${TPMS_WHEELS[mux.TPMSLocation ?? 0] ?? "?"})`],
                ["tpmsPressure", (() => {
                  const bar = tpmsBar(mux.tpmsPressure ?? 0);
                  return bar === null ? "無效" : `${bar.toFixed(3)} bar`;
                })()],
                ["tpmsSoftWarning", String(mux.tpmsSoftWarning ?? 0)],
                ["tpmsHardWarning", String(mux.tpmsHardWarning ?? 0)],
              ].map(([k, v]) => (
                <div key={k} className="rounded border border-[#1c2530] bg-[#07090c] px-2 py-1.5">
                  <div className="truncate text-[10px] text-[#5c6975]">{k}</div>
                  <div className="text-[#e6edf3]">{v}</div>
                </div>
              ))}
            </div>
            <p className="mt-2 text-[10px] leading-relaxed text-[#8b98a5]">
              每幀 pack 前 mux 蓋住呢 4 欄（FL→FR→RL→RR 循環，10 Hz 0.4 s 一轉）。
              {!injectTpms.enabled && <span className="text-[#fbbf24]"> 而家 enabled=false ⇒ 全寫 0＝韌體丟幀（無數據）。</span>}
            </p>
          </section>

          {/* —— 單欄檢視 —— */}
          <section className="rounded-lg border border-[#1c2530] bg-[#0d1117]/90 p-3">
            <h3 className="mb-2 text-[11px] uppercase tracking-wider text-[#7d8a99]">單欄檢視（撳矩陣任一行）</h3>
            {sel ? (
              <div className="space-y-1.5 font-mono text-[11px] tabular-nums text-[#e6edf3]">
                <div className="flex flex-wrap items-baseline gap-x-3 gap-y-1">
                  <span className="text-[#22d3ee]">{sel.def.name}</span>
                  <span className="text-[#8b98a5]">
                    raw <span className="text-[#e6edf3]">{sel.value}</span>
                  </span>
                  <span className="text-[#8b98a5]">
                    signed <span className="text-[#e6edf3]">{sel.def.signed ? String(sel.signedValue) : "—"}</span>
                  </span>
                  <span className="text-[#8b98a5]">
                    width <span className="text-[#e6edf3]">{sel.def.width}</span>
                  </span>
                  <span className="text-[#8b98a5]">
                    bit <span className="text-[#e6edf3]">{sel.def.bit}..{sel.def.bit + sel.def.width - 1}</span>
                  </span>
                  <span className="text-[#8b98a5]">
                    hex <span className="text-[#e6edf3]">0x{(sel.value >>> 0).toString(16).toUpperCase()}</span>
                  </span>
                </div>
                {selExtra && <div className="text-[#fbbf24]">{selExtra}</div>}
                {sel.changed && <div className="text-[#fbbf24]">本幀變咗（XOR = 0x{(sel.changedBits >>> 0).toString(16).toUpperCase()}）</div>}
              </div>
            ) : (
              <p className="text-[11px] text-[#5c6975]">未揀欄 —— 撳上面矩陣任何一行，呢度出 raw／signed／bit／解碼。</p>
            )}
          </section>
        </div>
      </div>

      {/* —— 128 欄位矩陣 —— */}
      <section className="overflow-hidden rounded-lg border border-[#1c2530] bg-[#0d1117]/90">
        <header className="flex flex-wrap items-center justify-between gap-2 border-b border-[#1c2530] px-3 py-2">
          <h3 className="text-[11px] uppercase tracking-wider text-[#7d8a99]">位矩陣（LSB-first，BOX i = bit bit+i）</h3>
          <span className="font-mono text-[10px] tabular-nums text-[#8b98a5]">
            {diff.hasPrev ? (
              <>
                本幀 <span className={diff.changedCount > 0 ? "text-[#fbbf24]" : "text-[#34d399]"}>{diff.changedCount}</span> 欄變咗
              </>
            ) : (
              "未記錄上一幀（等下一 tick 對 diff）"
            )}
          </span>
        </header>
        <div className="divide-y divide-[#141b23]">
          {diff.rows.map((row, i) => {
            const groupStart = i % 8 === 0;
            const chunk = groupStart ? diff.rows.slice(i, i + 8) : null;
            return (
              <div key={row.def.name}>
                {chunk && (
                  <div className="flex items-center justify-between bg-[#0a0e13] px-2 py-0.5 font-mono text-[9px] text-[#5c6975]">
                    <span>欄 {i}–{Math.min(i + 7, diff.rows.length - 1)}</span>
                    <span>
                      bit {chunk[0].def.bit}..{chunk[chunk.length - 1].def.bit + chunk[chunk.length - 1].def.width - 1}
                    </span>
                  </div>
                )}
                <MatrixRow data={row} selected={row.def.name === selected} onSelect={onSelect} />
              </div>
            );
          })}
        </div>
        <p className="border-t border-[#1c2530] px-3 py-1.5 text-[10px] text-[#5c6975]">
          <span className="mr-3 inline-flex items-center gap-1">
            <span className="inline-block h-[7px] w-[7px] rounded-[1px]" style={{ background: CYAN }} /> 位＝1
          </span>
          <span className="inline-flex items-center gap-1">
            <span className="inline-block h-[7px] w-[7px] rounded-[1px]" style={{ background: AMBER }} /> 同上一幀唔同位
          </span>
        </p>
      </section>
    </div>
  );
}
