// 顯示模擬器共用上下文：每一幀由各 view 模組（charge/drive/rims/overlay/fsd）共用。
import type { PanelModel } from "../raw76/apply";
import type { LvFont } from "./lvfont";
import type { Sprite } from "./sprites";

export interface SimFonts {
  uni80: LvFont;
  uni105: LvFont;
  uni226: LvFont;
  uni270: LvFont;
  uni280: LvFont;
  uni297: LvFont;
  ms12: LvFont;
  ms16: LvFont;
  ms18: LvFont;
  ms22: LvFont;
  ms24: LvFont;
  ms28: LvFont;
  ms48: LvFont;
}

export interface SimSprites {
  neonCar: Sprite | null;      // lv_bg_neon_car（§115 465×262 @ (0,90)，P 檔背景）
  lightning64: Sprite | null;  // lv_icon_lightning_64（64×64 RGB565+A8）
  fanIc: Sprite | null;        // §114 lv_ic_fan 20×20 CHROMA_KEYED（車內膠囊圖標）
  sunIc: Sprite | null;        // §114 lv_ic_sun 18×18 CHROMA_KEYED（車外膠囊圖標）
}

/** 跨幀狀態（韌體 static 變數等價物；DisplayTab 持有，逐幀傳入）。 */
export interface SimState {
  hasEverLinked: boolean; // s_has_ever_linked（NaviUI.cpp L3945-3946）
}

export interface SimCtx {
  model: PanelModel;
  now: number; // 本機單調 ms（動畫相位；等同 lv_tick_get）
  connected: boolean;
  fonts: SimFonts;
  sprites: SimSprites;
  state: SimState;
}
