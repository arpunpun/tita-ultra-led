// 胎壓（TPMS）PSI 場景 — 移植 tools/inject_scenarios.py tpms_*（_tpms_seq，12 s）。
// 讀数以 PSI 顯示（Bar × 14.503774）；協議每幀只報一輪（location 順 FL→FR→RL→RR），
// 由引擎／掃描器嘅 muxTpms(state, cfg, frameIndex) 逐幀輪替。
// ⚠ 場景自己帶 seedTpms（Python _tpms_seq 會註冊 TPMS_CFG；舊版曾每幀用
//   default_tpms_cfg 把低壓 cfg 丟掉 ⇒ 測試情境根本注入唔到，唔好走返轉頭）。
import type { SceneDef } from "../types";

/** 每案例 12 s（Python `_tpms_seq` 自然長度）。 */
const TPMS_MS = 12000;

/** 四輪標稱 108 raw = 2.70 bar ≈ 39 PSI（其餘固定值嘅對照基準）。 */
const NOMINAL = [108, 108, 108, 108];

function tpmsScene(
  id: string,
  name: string,
  desc: string,
  pressure: number[],
  opts: { soft?: boolean[]; hard?: boolean[] } = {},
): SceneDef {
  return {
    id,
    name,
    group: "tpms",
    desc,
    durationMs: TPMS_MS,
    seed: { gear: 4, uiSpeed: 0 },
    seedTpms: {
      enabled: true,
      pressure,
      soft: opts.soft ?? [false, false, false, false],
      hard: opts.hard ?? [false, false, false, false],
    },
    timeline: () => {},
  };
}

export const TPMS_SCENES: SceneDef[] = [
  // 低壓 72 raw = 1.80 bar ≈ 26 PSI（＋硬警報）
  tpmsScene(
    "tpms_low", "胎壓 FL 低＋硬警報",
    "FL 72 raw = 1.8 bar ≈ 26 PSI ＋ hard 警報；其餘三輪 108",
    [72, NOMINAL[1], NOMINAL[2], NOMINAL[3]],
    { hard: [true, false, false, false] },
  ),
  // 無氣 8 raw = 0.20 bar ≈ 3 PSI（＋軟警報）
  tpmsScene(
    "tpms_flat", "胎壓 FL 無氣＋軟警報",
    "FL 8 raw = 0.2 bar ≈ 3 PSI ＋ soft 警報；其餘三輪 108",
    [8, NOMINAL[1], NOMINAL[2], NOMINAL[3]],
    { soft: [true, false, false, false] },
  ),
  // 過高 140 raw = 3.50 bar ≈ 51 PSI
  tpmsScene(
    "tpms_high", "胎壓 FR 過高",
    "FR 140 raw = 3.5 bar ≈ 51 PSI；其餘三輪 108",
    [NOMINAL[0], 140, NOMINAL[2], NOMINAL[3]],
  ),
  // 四輪各異（正常區間內）— 驗 mux 逐輪輪替唔會撈亂 location
  tpmsScene(
    "tpms_all", "四輪各異",
    "108／112／106／115 raw 四輪獨立讀數（驗 mux location 輪替冇錯位）",
    [108, 112, 106, 115],
  ),
];
