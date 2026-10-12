// 場景註冊入口。
//   · 型別／預設／執行器：本檔統一出
//   · 場景序列（SEQUENCES＝python inject_scenarios.py 35 條）：./sequences/index.ts
export * from "./types";
export * from "./presets";
export * from "./runtime";
export { SEQUENCES, findScene, SCENE_GROUPS, ALL_SCENE_GROUPS } from "./sequences";
