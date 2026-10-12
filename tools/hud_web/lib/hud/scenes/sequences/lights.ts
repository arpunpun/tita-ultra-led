// 燈光／亮度模式場景 — 移植 tools/inject_scenarios.py bright_mode／lights_probe／lights_night。
import type { SceneDef } from "../types";

export const LIGHT_SCENES: SceneDef[] = [
  {
    id: "bright_mode",
    name: "亮度模式四段 §93",
    group: "lights",
    // 四個亮度模式接連出現，而 [DISP] 只喺狀態轉換嗰下印一條 ⇒ log 直接對數：
    //   0–8 s   冇燈＋淺色主題（dm=0）＋br=30 ⇒ 30×2+56=116 ⇒ 托底 200，night=0
    //   8–16 s  冇燈＋深色主題（dm=1）＋br=30 ⇒ 60 ⇒ 夜間托底 75，night=1 dm=1 headlight=0
    //           ★ §93 新路徑：正正係「晚上冇開大燈但屏太亮」呢格
    //   16–24 s 近光（ls=4）＋dm=0＋br=30 ⇒ 60 ⇒ 夜間托底 75，night=1 headlight=1
    //   24–32 s 冇燈＋dm=0＋br=100 ⇒ 256 ⇒ 上限 254，night=0
    // 預測 bright=200 → 75 → 75 → 254（每條一次）。
    // ⚠ 段 2 同段 3 要分得開：兩者都 night=1，但段 2 必須 headlight=0 dm=1、段 3 必須
    //   headlight=1 dm=0 ⇒ 先證到「深色主題係獨立第二條腿」而唔係燈號滲位
    //   （bit66 isDarkMode 鄰欄係 bit65 isSunUp／bit67..73 displayBrightness）。
    // ⚠ 用 lightingState（燈號）而唔係 lightSwitch：要證「只靠燈號一條路就夠」；
    //   用 D 檔＋speed 40 ⇒ 行車中永不熄屏，唔會因為亮度測試意外熄屏。
    desc: "32 s 四段：[DISP] 預測 bright 200→75(dm=1)→75(headlight=1)→254；段2/3 分開驗深色主題獨立",
    durationMs: 32000,
    seed: { gear: 4, uiSpeed: 40, displayOn: 1 },
    timeline: (t, s) => {
      if (t < 8000) {
        s.lightingState = 0; s.isDarkMode = 0; s.isSunUp = 1; s.displayBrightness = 30;
      } else if (t < 16000) {
        s.lightingState = 0; s.isDarkMode = 1; s.isSunUp = 0; s.displayBrightness = 30;
      } else if (t < 24000) {
        s.lightingState = 4; s.isDarkMode = 0; s.isSunUp = 0; s.displayBrightness = 30;
      } else {
        s.lightingState = 0; s.isDarkMode = 0; s.isSunUp = 1; s.displayBrightness = 100;
      }
    },
  },
  {
    id: "lights_probe",
    name: "燈號位對位探針",
    group: "lights",
    // 分清「相鄰欄滲位」定「韌體 stale 路徑自己改值」：
    //   0–5 s   lightSwitch=0 lightingState=0 br=30 ⇒ 日：bright=200 ls=0
    //   5–10 s  lightSwitch=2 lightingState=0 br=30 ⇒ PARKING 當晚上：bright=75 ls=2
    //   10–15 s lightSwitch=0 lightingState=7 br=60 ⇒ 燈號 SNA：bright=200 ls=0
    //   15–20 s lightSwitch=1 lightingState=0 br=30 ⇒ 開關 ON：bright=75 ls=1
    // ⚠ 段 3 係關鍵：lightingState(bit192,4) 同 lightSwitch(bit196,3) 相鄰，若呢度讀到
    //   ls!=0 即 raw76 位映射有問題 ⇒ 落 tools/check_raw76_alignment.py 跟。
    // 預測：ls=0→2→0→1，bright 200→75→200→75，各一次。
    desc: "把 lightSwitch／lightingState 相鄰欄拆開逐段送（各 5 s）：預測 ls=0→2→0→1、bright 200→75→200→75",
    durationMs: 20000,
    seed: { gear: 4, uiSpeed: 40, displayOn: 1 },
    timeline: (t, s) => {
      const seg = Math.floor(t / 5000);
      if (seg === 0) {
        s.lightSwitch = 0; s.lightingState = 0; s.displayBrightness = 30;
      } else if (seg === 1) {
        s.lightSwitch = 2; s.lightingState = 0; s.displayBrightness = 30;
      } else if (seg === 2) {
        s.lightSwitch = 0; s.lightingState = 7; s.displayBrightness = 60;
      } else {
        s.lightSwitch = 1; s.lightingState = 0; s.displayBrightness = 30;
      }
    },
  },
  {
    id: "lights_night",
    name: "夜行全燈",
    group: "lights",
    // 夜間：暗色主題＋低燈＋遠光＋霧燈＋br40 ⇒ [DISP] 應見 night=1 headlight=1；
    // LED 側：無效果 ⇒ 氛圍色 SOLID（韌體 car.ambientLightColor 恆 0xFFFF ⇒ 白）。
    desc: "夜＋低燈＋遠光＋霧燈＋br40 定格 20 s（LED 側走氛圍白 SOLID）",
    durationMs: 20000,
    seed: {
      gear: 4, uiSpeed: 60, isDarkMode: 1, lightingState: 4,
      highBeamStatus: 1, frontFogStatus: 1, displayBrightness: 40,
    },
    timeline: () => {},
  },
];
