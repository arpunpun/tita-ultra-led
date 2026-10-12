// DashboardTab：儀表總覽 —— 全部數值都由「最後實送出嘅 76B 幀」反解（韌體視角），
// 唔係編輯器／控件狀態（控件態睇其它 tab）。frozen lib 內嘅欄位直接讀 store，
// 唔喺 PanelModel 嘅（odometer／kwh*／G 力…）即場由 frame unpack。
import { memo, useMemo } from "react";
import { BatteryCharging, Monitor, Moon, Shield, Sun, Zap } from "lucide-react";
import { useHud } from "@/lib/hud/store";
import { unpackFrame, unpackSigned } from "@/lib/hud/raw76/pack";
import type { FirmwareTables } from "@/lib/hud/fw/fields";
import { TPMS_WHEELS } from "@/lib/hud/raw76/defaults";
import { cn } from "@/lib/utils";
import { Bar, Chip, Lamp, Num, Panel, Row, dash, type Tone } from "./Gauge";
import { SpeedCluster } from "./SpeedCluster";
import { CarSilhouette, SteeringWheel } from "./CarSilhouette";
import { WheelCorner } from "./WheelCorner";
import { CompassPanel, ForensicStrip, SpeedLimitPanel, TrafficLightPanel } from "./MiniPanels";

interface RawVals {
  odometer: number | null;
  kwhChargeTotal: number | null;
  kwhDischargeTotal: number | null;
  accelLateral: number | null;
  accelLongitudinal: number | null;
  ambientLightColor: number | null;
  uiSpeed: number | null;
  drivetrainType: number | null;
  tcControlDistance: number | null;
  headingBits: number | null;
  missing: string[];
}

/** 由實送幀即場解「唔喺 PanelModel」嘅欄；位表未載入 ⇒ null（格仔顯示 —）。 */
function decodeRaw(tables: FirmwareTables | null, frame: Uint8Array): RawVals | null {
  if (!tables) return null;
  const t = tables.table;
  const missing = new Set<string>();
  const u = (n: string): number | null => {
    try {
      return unpackFrame(t, frame, n);
    } catch {
      missing.add(n);
      return null;
    }
  };
  const s = (n: string): number | null => {
    try {
      return unpackSigned(t, frame, n);
    } catch {
      missing.add(n);
      return null;
    }
  };
  return {
    odometer: u("odometer"),
    kwhChargeTotal: u("kwhChargeTotal"),
    kwhDischargeTotal: u("kwhDischargeTotal"),
    accelLateral: s("accelLateral"),
    accelLongitudinal: s("accelLongitudinal"),
    ambientLightColor: u("ambientLightColor"),
    uiSpeed: u("uiSpeed"),
    drivetrainType: u("drivetrainType"),
    tcControlDistance: u("tcControlDistance"),
    headingBits: t.byName.get("vehicleHeading")?.width ?? null,
    missing: [...missing],
  };
}

const socTone = (soc: number): Tone => (soc >= 50 ? "ok" : soc >= 20 ? "cyan" : soc >= 10 ? "warn" : "danger");

const SocPanel = memo(function SocPanel({
  soc,
  charging,
  chargeCode,
  remainMin,
  complete,
}: {
  soc: number;
  charging: boolean;
  chargeCode: number;
  remainMin: number;
  complete: boolean;
}) {
  const tone = socTone(soc);
  const codeLabel = chargeCode === 5 ? "充電停止" : chargeCode >= 2 ? "充電中" : chargeCode === 0 ? "待機" : `status ${chargeCode}`;
  // chargeRemainMin 係分鐘；SOC>90% 涓流時韌體輸出 0 ⇒ 唔可以當「0 分鐘」。
  const remain =
    remainMin > 0
      ? `${Math.floor(remainMin / 60)}H${String(remainMin % 60).padStart(2, "0")}M 剩餘（${remainMin} 分）`
      : "—（涓流輸出 0）";
  return (
    <Panel title="電量 SOC">
      <div className="flex items-end justify-between gap-2">
        <div className="flex items-baseline gap-1">
          <Num className={cn("text-4xl leading-none", tone === "ok" ? "text-[#34d399]" : tone === "cyan" ? "text-[#22d3ee]" : tone === "warn" ? "text-[#fbbf24]" : "text-[#f87171]")}>
            {soc}
          </Num>
          <span className="text-sm text-[#7d8a99]">%</span>
        </div>
        <div className="flex items-center gap-1.5">
          {complete ? <Chip tone="ok">充滿</Chip> : null}
          <BatteryCharging className={cn("h-4 w-4", charging ? "text-[#60a5fa]" : "text-[#39424f]")} />
        </div>
      </div>
      <Bar className="mt-2" pct={soc} tone={tone} />
      {charging ? (
        <div className="mt-2 rounded-md border border-[#60a5fa]/40 bg-[#60a5fa]/10 px-2 py-1.5">
          <div className="flex items-baseline justify-between gap-2">
            <span className="text-[10px] uppercase tracking-wider text-[#60a5fa]">
              {codeLabel}・status {chargeCode}
            </span>
            <Num className="text-[10px] text-[#93c5fd]">{remain}</Num>
          </div>
        </div>
      ) : (
        <Row k="chargeStatus" v={chargeCode === 0xff ? "0xff 越界" : chargeCode} hint={codeLabel} />
      )}
    </Panel>
  );
});

const RangePanel = memo(function RangePanel({ km }: { km: number }) {
  return (
    <Panel title="續航 remainRangeKm">
      <div className="flex items-baseline gap-1.5">
        <Num className="text-4xl leading-none text-[#e6edf3]">{km}</Num>
        <span className="text-sm text-[#7d8a99]">km</span>
      </div>
      <p className="mt-2 text-[10px] leading-snug text-[#5b6673]">
        uiRange 0/1023 = SNA ⇒ 保持上一有效值（唔會清零）
      </p>
    </Panel>
  );
});

const PowerPanel = memo(function PowerPanel({
  kw,
  px,
  regen,
  dual,
  voltRaw,
  ampRaw,
}: {
  kw: number;
  px: number;
  regen: boolean;
  dual: boolean | null;
  voltRaw: number;
  ampRaw: number;
}) {
  const side = Math.min(100, (px / 222) * 100) / 2; // 222px 標尺；中軸左右各半
  const denom = regen ? 81 : dual ? 135 : 108;
  return (
    <Panel title="電池功率 powerKw" className="col-span-2" right={<Zap className="h-4 w-4 text-[#22d3ee]" />}>
      <div className="flex flex-wrap items-baseline justify-between gap-x-4 gap-y-1">
        <div className="flex items-baseline gap-1.5">
          <Num className={cn("text-4xl leading-none", regen ? "text-[#34d399]" : kw > 0 ? "text-[#22d3ee]" : "text-[#8b98a5]")}>
            {`${kw >= 0 ? "+" : "−"}${Math.abs(kw).toFixed(1)}`}
          </Num>
          <span className="text-sm text-[#7d8a99]">kW</span>
        </div>
        <div className="flex items-center gap-1.5">
          <Chip tone={regen ? "ok" : kw > 0 ? "cyan" : "muted"}>{regen ? "回收 regen" : kw > 0 ? "驅動" : "靜止"}</Chip>
          <Chip tone={dual === null ? "muted" : dual ? "violet" : "muted"}>
            {dual === null ? "馬達 ?" : dual ? "雙馬達" : "單馬達"}
          </Chip>
        </div>
      </div>
      <div className="relative mt-3 h-3 w-full overflow-hidden rounded bg-[#161d26]">
        <div className="absolute left-1/2 top-0 h-full w-px bg-[#2b3644]" />
        <div
          className={cn("absolute top-0 h-full", regen ? "right-1/2 rounded-l bg-[#34d399]" : "left-1/2 rounded-r bg-[#22d3ee]")}
          style={{ width: `${side}%` }}
        />
      </div>
      <div className="mt-2 grid gap-x-4 gap-y-0.5 sm:grid-cols-2">
        <Row k="powerBarPx" v={`${px} / 222`} tone="cyan" />
        <Row k="標尺" v={`驅動 ${denom} kW／回收 81 kW`} tone="muted" />
        <Row k="batt raw" v={`${voltRaw} × ${ampRaw} mA`} tone="muted" />
        <Row k="換算" v="Vraw×Iraw/1e6" tone="muted" />
      </div>
    </Panel>
  );
});

const ApPanel = memo(function ApPanel({
  steeringState,
  stateCode,
  engaged,
  handsOnCode,
  attention,
  displayGate,
  fcw,
  laneDep,
}: {
  steeringState: number;
  stateCode: number;
  engaged: boolean;
  handsOnCode: number;
  attention: boolean;
  displayGate: boolean;
  fcw: number;
  laneDep: number;
}) {
  const steerLabel = steeringState === 2 ? "已啟用" : steeringState === 1 ? "就緒（ACC 灰環）" : "未啟用";
  const steerTone: Tone = steeringState === 2 ? "violet" : steeringState === 1 ? "cyan" : "muted";
  return (
    <Panel title="AP 自駕" className="col-span-2">
      <div className="flex flex-wrap items-center gap-1.5">
        <Chip tone={steerTone}>方向輔助 {steerLabel}</Chip>
        <Chip tone={engaged ? "violet" : "muted"} pulse={engaged}>
          state {stateCode}
          {engaged ? " 已介入" : ""}
        </Chip>
        <Chip tone="muted">handsOn {handsOnCode}</Chip>
        <Chip tone={displayGate ? "ok" : "muted"}>顯示閘 {displayGate ? "開" : "關"}</Chip>
        {attention ? (
          <Chip tone={handsOnCode >= 5 ? "warn" : "charge"} pulse>
            AP 呼喚・請接手
          </Chip>
        ) : null}
      </div>
      <div className="mt-2 flex flex-wrap items-center gap-x-4 gap-y-1">
        <Lamp on={fcw > 0} tone="danger" label={fcw === 3 ? "前撞 AEB" : "前撞預警"} pulse={fcw > 0} />
        <Num className="text-[10px] text-[#5b6673]">fcw {fcw}</Num>
        <Lamp on={laneDep > 0} tone="warn" label="車道偏離" pulse={laneDep > 0} />
        <Num className="text-[10px] text-[#5b6673]">laneDep {laneDep}</Num>
      </div>
      <p className="mt-2 text-[10px] leading-snug text-[#5b6673]">
        介入閘＝state 3..5；扶手 3/4 藍閃圈、5 琥珀；呼喚係閃圈觸發條件，唔係結果
      </p>
    </Panel>
  );
});

const DriveModePanel = memo(function DriveModePanel({ mode }: { mode: number }) {
  const items: { label: string; on: boolean; cls: string }[] = [
    { label: "冷靜", on: mode === 0, cls: "border-[#34d399]/50 bg-[#34d399]/10 text-[#34d399]" },
    { label: "標準", on: mode === 1, cls: "border-[#22d3ee]/50 bg-[#22d3ee]/10 text-[#22d3ee]" },
    { label: "運動", on: mode === 2, cls: "border-[#f87171]/50 bg-[#f87171]/10 text-[#f87171]" },
  ];
  return (
    <Panel title="駕駛模式 pedalMap">
      <div className="grid grid-cols-3 gap-1">
        {items.map((it) => (
          <span
            key={it.label}
            className={cn(
              "rounded border border-[#242e3b] px-1 py-1.5 text-center text-[10px] tracking-wider",
              it.on ? it.cls : "text-[#5b6673]",
            )}
          >
            {it.label}
          </span>
        ))}
      </div>
      <Row k="raw" v={mode} tone="muted" />
      <p className="text-[10px] leading-snug text-[#5b6673]">3+ 落欄前已 clamp 回冷靜</p>
    </Panel>
  );
});

const PedalsPanel = memo(function PedalsPanel({
  pedalRaw,
  driverBrake,
  brakePark,
  brakeLightOn,
}: {
  pedalRaw: number;
  driverBrake: boolean;
  brakePark: boolean;
  brakeLightOn: boolean;
}) {
  return (
    <Panel title="踏板 / 煞車">
      <div className="flex items-baseline justify-between gap-2">
        <span className="text-[10px] uppercase tracking-wider text-[#7d8a99]">accelPedalPos</span>
        <Num className="text-sm text-[#e6edf3]">
          {pedalRaw}
          <span className="ml-1 text-[10px] text-[#5b6673]">≈{Math.round((pedalRaw / 255) * 100)}%</span>
        </Num>
      </div>
      <Bar className="mt-1" pct={(pedalRaw / 255) * 100} tone="cyan" />
      <div className="mt-2 flex flex-wrap items-center gap-x-3 gap-y-1">
        <Lamp on={driverBrake} tone="danger" label="腳煞" pulse={driverBrake} />
        <Lamp on={brakePark} tone="warn" label="手煞" />
        <Lamp on={brakeLightOn} tone="danger" label="煞車燈" pulse={brakeLightOn} />
      </div>
      <p className="mt-1 text-[10px] leading-snug text-[#5b6673]">煞車燈食 brakeLightStatus（含 Regen 減速亮燈）</p>
    </Panel>
  );
});

const DisplayPanel = memo(function DisplayPanel({
  displayOn,
  brightness,
  isDarkMode,
  isSunUp,
  sentry,
  lightSwitch,
}: {
  displayOn: boolean;
  brightness: number;
  isDarkMode: boolean;
  isSunUp: boolean;
  sentry: number;
  lightSwitch: number;
}) {
  return (
    <Panel title="車機螢幕 / 感測">
      <div className="flex flex-wrap items-center gap-1.5">
        <Chip tone={displayOn ? "ok" : "muted"}>
          <Monitor className="h-3 w-3" />螢幕 {displayOn ? "開" : "關"}
        </Chip>
        <Chip tone={isDarkMode ? "violet" : "muted"}>
          <Moon className="h-3 w-3" />深色 {isDarkMode ? "1" : "0"}
        </Chip>
        <Chip tone={isSunUp ? "warn" : "muted"}>
          <Sun className="h-3 w-3" />日照 {isSunUp ? "1" : "0"}
        </Chip>
        <Chip tone={sentry === 1 ? "danger" : sentry > 0 ? "warn" : "muted"} pulse={sentry === 1}>
          <Shield className="h-3 w-3" />
          哨兵 {sentry === 0 ? "關" : sentry === 1 ? "武裝待命" : `raw ${sentry}`}
        </Chip>
      </div>
      <Row k="displayBrightness" v={`${brightness} / 127`} tone="cyan" />
      <Bar className="mt-1" pct={(brightness / 127) * 100} tone="cyan" />
      <Row k="lightSwitch" v={lightSwitch} tone="muted" />
    </Panel>
  );
});

export default function DashboardTab() {
  const model = useHud((s) => s.model.model);
  const frame = useHud((s) => s.model.frame);
  const frameIndex = useHud((s) => s.model.frameIndex);
  const tables = useHud((s) => s.boot.tables);
  const raw = useMemo(() => decodeRaw(tables, frame), [tables, frame]);
  const muxWheel = TPMS_WHEELS[frameIndex % 4];
  const wireUiSpeed = raw === null ? null : raw.uiSpeed;

  return (
    <div className="flex flex-col gap-3">
      {/* 狀態帶：講明呢個 tab 係「實送幀反解」，唔係控件態；順手報位表／缺欄。 */}
      <div className="flex flex-wrap items-center gap-x-3 gap-y-1 rounded-lg border border-[#1c2530] bg-[#0d1117]/90 px-3 py-1.5">
        <span className="inline-flex items-center gap-1.5">
          <span className="h-1.5 w-1.5 animate-pulse rounded-full bg-[#22d3ee]" />
          <span className="text-[10px] uppercase tracking-wider text-[#22d3ee]">由實送幀解出</span>
        </span>
        <span className="text-[10px] uppercase tracking-wider text-[#5b6673]">韌體視角・非編輯器狀態</span>
        <Num className="text-[10px] text-[#8b98a5]">frame #{frameIndex}</Num>
        <span className="text-[10px] uppercase tracking-wider text-[#7d8a99]">
          TPMS 當前輪 <Num className="text-[#e6edf3]">{muxWheel}</Num>
        </span>
        <Num className="text-[10px] text-[#5b6673]">
          uiSpeed raw {dash(wireUiSpeed)}
          {wireUiSpeed !== null && wireUiSpeed > 510 ? "（SNA）" : ""}
        </Num>
        <Num className="text-[10px] text-[#5b6673]">ts {model.timeStamp}</Num>
        {tables === null ? (
          <span className="text-[10px] uppercase tracking-wider text-[#fbbf24]">位表未載入 ⇒ 原值欄暫停</span>
        ) : null}
        {raw && raw.missing.length > 0 ? (
          <span className="text-[10px] uppercase tracking-wider text-[#fbbf24]">
            位表缺欄：{raw.missing.join(", ")}
          </span>
        ) : null}
      </div>

      <Panel title="車速・檔位・里程">
        <SpeedCluster
          speed={model.speed}
          speedRaw={model.speedRaw}
          wireSpeedRaw={raw?.uiSpeed ?? null}
          unitIsMph={model.unitIsMph}
          gear={model.gear}
          gearBasis={model.gearBasis}
          rawGear={model.rawGear}
          isHold={model.isHold}
          hour={model.hour}
          minute={model.minute}
          second={model.second}
          timeStamp={model.timeStamp}
          odometerKm={raw?.odometer ?? null}
        />
      </Panel>

      <div className="grid grid-flow-row-dense grid-cols-2 gap-3 md:grid-cols-3 xl:grid-cols-4">
        <Panel title="車身・車門／盲區／轉向／燈光" className="col-span-2">
          <div className="grid gap-3 sm:grid-cols-[minmax(0,1fr)_auto]">
            <CarSilhouette
              doorFL={model.doorFL}
              doorFR={model.doorFR}
              doorRL={model.doorRL}
              doorRR={model.doorRR}
              doorFrunk={model.doorFrunk}
              doorTrunk={model.doorTrunk}
              doorBits={model.doorBits}
              turnLevelLeft={model.turnLevelLeft}
              turnLevelRight={model.turnLevelRight}
              isTurnLeft={model.isTurnLeft}
              isTurnRight={model.isTurnRight}
              isHazardActive={model.isHazardActive}
              hazardRequestCode={model.hazardRequestCode}
              bsmLevelLeft={model.blindSpotLevelLeft}
              bsmLevelRight={model.blindSpotLevelRight}
              bsmLeft={model.blindSpotLeft}
              bsmRight={model.blindSpotRight}
              isLowBeam={model.isLowBeam}
              isHighBeam={model.isHighBeam}
              isFogLight={model.isFogLight}
              isHeadlightOn={model.isHeadlightOn}
              brakeLightOn={model.brakeLightOn}
            />
            <div className="flex flex-col items-center justify-start gap-2 rounded-md border border-[#1c2530] bg-[#0b1016]/60 p-3">
              <span className="text-[10px] uppercase tracking-wider text-[#7d8a99]">方向盤舵角</span>
              <SteeringWheel deg={model.steeringDeg} raw01={model.steeringAngle01} />
            </div>
          </div>
        </Panel>

        <SocPanel
          soc={model.batterySoc}
          charging={model.isChargingNow}
          chargeCode={model.chargeStatusCode}
          remainMin={model.chargeRemainMin}
          complete={model.chargeComplete}
        />
        <RangePanel km={model.remainRangeKm} />

        <PowerPanel
          kw={model.powerKw}
          px={model.powerBarPx}
          regen={model.powerIsRegen}
          dual={raw === null || raw.drivetrainType === null ? null : raw.drivetrainType !== 0}
          voltRaw={model.battVoltageRaw}
          ampRaw={model.smoothBattCurrentRaw}
        />
        <SpeedLimitPanel limitKmh={model.speedLimitKmh} speeding={model.speeding} speed={model.speed} />
        <TrafficLightPanel
          state={model.trafficLightState}
          distance={model.trafficLightDistance}
          wireDistance={raw?.tcControlDistance ?? null}
        />

        <ApPanel
          steeringState={model.apSteeringState}
          stateCode={model.apStateCode}
          engaged={model.apEngaged}
          handsOnCode={model.apHandsOnCode}
          attention={model.apAttention}
          displayGate={model.apDisplayGate}
          fcw={model.fcwWarning}
          laneDep={model.laneDepWarning}
        />
        <Panel
          title="TPMS 胎壓（mux 每幀一輪）"
          className="col-span-2"
          right={<Chip tone="cyan">當前輪 {muxWheel}</Chip>}
        >
          <div className="grid grid-cols-2 gap-2">
            {TPMS_WHEELS.map((wheel, i) => (
              <WheelCorner
                key={wheel}
                wheel={wheel}
                bar={model.tpmsReceived[i] ? model.tpms[i] : null}
                soft={model.tpmsSoft[i]}
                hard={model.tpmsHard[i]}
                active={frameIndex % 4 === i}
              />
            ))}
          </div>
          <p className="mt-2 text-[10px] leading-snug text-[#5b6673]">
            raw×0.025 bar；raw=0＝無數據（顯示「—」，唔當 0.0 bar）。分級：&lt;2.5 bar 或旗標＝紅、&gt;3.2 bar＝琥珀
          </p>
        </Panel>

        <DriveModePanel mode={model.driveMode} />
        <PedalsPanel
          pedalRaw={model.accelPedalRaw}
          driverBrake={model.driverBrake}
          brakePark={model.brakePark}
          brakeLightOn={model.brakeLightOn}
        />
        <DisplayPanel
          displayOn={model.displayOn}
          brightness={model.displayBrightness}
          isDarkMode={model.isDarkMode}
          isSunUp={model.isSunUp}
          sentry={model.sentryModeState}
          lightSwitch={model.lightSwitch}
        />
        <CompassPanel headingRaw={model.vehicleHeading} bits={raw?.headingBits ?? null} />

        <ForensicStrip
          odometer={raw?.odometer ?? null}
          kwhChargeTotal={raw?.kwhChargeTotal ?? null}
          kwhDischargeTotal={raw?.kwhDischargeTotal ?? null}
          accelLateral={raw?.accelLateral ?? null}
          accelLongitudinal={raw?.accelLongitudinal ?? null}
          ambientLightColor={raw?.ambientLightColor ?? null}
          frontPowerRaw={model.frontPowerRaw}
          rearPowerRaw={model.rearPowerRaw}
          tempIdx={model.tempIdx}
          temperatureRaw={model.temperatureRaw}
          battVoltageRaw={model.battVoltageRaw}
          smoothBattCurrentRaw={model.smoothBattCurrentRaw}
        />
      </div>
    </div>
  );
}
