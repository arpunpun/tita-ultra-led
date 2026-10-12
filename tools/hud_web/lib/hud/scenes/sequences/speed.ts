// 車速字級／踏板漸變場景 — 移植 tools/inject_scenarios.py speed_*／pedal_ramp。
import type { SceneDef } from "../types";

export const SPEED_SCENES: SceneDef[] = [
  {
    id: "speed_1digit",
    name: "1 位車速",
    group: "speed",
    desc: "D 檔 8 km/h 定格 20 s（1 位字級版面）",
    durationMs: 20000,
    seed: { gear: 4, uiSpeed: 8 },
    timeline: () => {},
  },
  {
    id: "speed_3digit",
    name: "3 位車速",
    group: "speed",
    desc: "D 檔 125 km/h 定格 20 s（3 位字級版面）",
    durationMs: 20000,
    seed: { gear: 4, uiSpeed: 125 },
    timeline: () => {},
  },
  {
    id: "pedal_ramp",
    name: "踏板全行程漸變",
    group: "speed",
    // 一條場景同時驗三件事：D 檔四角膠囊新版面（前輪向上 10px／後輪向下 10px）＋
    // 加速踏板下半屏綠色漸變全行程。
    //   · gear=D、speed=40 ⇒ 光毯唔喺屏（D 檔 speed<=15 閘）⇒ 睇得清膠囊同能耗條
    //     （361..377 行）重疊嚴唔嚴重。
    //   · 四輪 raw=100（2.5 bar）⇒ 四顆全部「有效讀數」態。
    //   · accelPedalPos 0→255（8 s 線性）→滿開 hold 2 s→放回 0（6 s）→idle 6 s。
    // ⚠ 呢條唔注入 driverBrakeApply：煞車紅環力度係短窗車速斜率推估（協議只有 1-bit
    //   旗標）⇒ 要粗亮紅環要令車速同時跌，唔好指望掗旗標本身有漸變。
    desc: "D 40 km/h＋踏板 0→255（8 s）→hold 2 s→放 6 s→idle 6 s；四角胎壓 raw100 版面對照",
    durationMs: 22000,
    seed: { gear: 4, uiSpeed: 40 },
    seedTpms: { enabled: true, pressure: [100, 100, 100, 100], soft: [false, false, false, false], hard: [false, false, false, false] },
    timeline: (t, s) => {
      let pedal: number;
      if (t < 8000) pedal = Math.trunc((255 * t) / 8000);          // 踩落：0→255
      else if (t < 10000) pedal = 255;                             // 滿開 hold
      else if (t < 16000) pedal = Math.trunc(255 * (1 - (t / 1000 - 10) / 6)); // 放腳：6 s 線性退
      else pedal = 0;                                              // idle（應該完全返黑）
      s.accelPedalPos = pedal;
    },
  },
];
