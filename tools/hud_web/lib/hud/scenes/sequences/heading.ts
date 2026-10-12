// 羅盤方位場景 — 移植 tools/inject_scenarios.py heading_sweep（_heading_sweep_seq，36 s）。
import type { SceneDef } from "../types";

export const HEADING_SCENES: SceneDef[] = [
  {
    id: "heading_sweep",
    name: "羅盤 0→360°",
    group: "heading",
    // §92／§100⑥：D 檔先重新顯示。vehicleHeading 0→360° 勻速掃（10°/s，10 Hz ⇒
    // 每幀 +1°），一圈 36 s。判詞（目視）：三角形指標跟住轉、0=正北喺頂；
    // R/N/P 檔唔應該見到指示器 —— GUI 得 slider 逐格拖，呢條先見到連續動向。
    desc: "D 檔 40 km/h，heading 10°/s 一圈 36 s（0=北喺頂；R/N/P 檔唔顯示）",
    durationMs: 36000,
    seed: { gear: 4, uiSpeed: 40 },
    timeline: (t, s) => {
      s.vehicleHeading = Math.floor(t / 100) % 360;
    },
  },
];
