// 轉向弧場景 — 移植 tools/inject_scenarios.py turn_flush。
import { ZenggeEffect } from "../../zengge/encode";
import type { SceneDef } from "../types";

export const TURN_SCENES: SceneDef[] = [
  {
    id: "turn_flush",
    name: "轉向弧貼邊 16 s",
    group: "turn",
    // 把左右轉向嘅亮滅相位照實車 raw76 語義打出：`indicator*==2` 先係亮階段
    // （Raw76Codec.cpp 轉向段），1↔2 交替即原廠 ~1.43 Hz 閃爍 ⇒ 10 Hz 注入以
    // 「每 7 幀一循環、其中 4 幀為 2」重現。排程：左 4 s → 右 4 s → 雙閃 4 s → 熄 4 s。
    //
    // 判詞（目視・§100①）：綠芯外緣要直接吃到圓幕邊（黑框底已刪，唔應該再見黑弧）；
    // 判詞（§101⑤）：左／右段弧要常亮唔好閃（渲染食 level!=0），雙閃段照舊閃；
    // 串口對帳：Tlvl: 全程 L1↔L2（非 0），而 Turn: 相位 1↔0 跳 ⇒ 兩者唔同先證明
    // 「渲染改食 level」生效。
    desc: "左 4s→右 4s→雙閃 4s→熄 4s；1↔2 相位 = 原廠 ~1.43 Hz 閃；綠芯直接吃圓幕邊",
    durationMs: 16000,
    seed: { gear: 4, uiSpeed: 30 },
    expectFx: [ZenggeEffect.TURN_LEFT, ZenggeEffect.TURN_RIGHT, ZenggeEffect.HAZARD],
    timeline: (t, s) => {
      const i = Math.floor(t / 100);
      const seg = Math.floor(t / 4000) % 4; // 0=L 1=R 2=hazard 3=off
      const lit = i % 7 < 4 ? 2 : 1;        // 1↔2 交替 = 硬件閃爍相位
      s.indicatorLeft = seg === 0 || seg === 2 ? lit : 0;
      s.indicatorRight = seg === 1 || seg === 2 ? lit : 0;
      s.hazardLightRequest = seg === 2 ? 1 : 0;
    },
  },
];
