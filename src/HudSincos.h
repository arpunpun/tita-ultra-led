// ============================================================================
//  HudSincos.h — 全倉唯一一份 1024 點 Q14 正弦查表介面
//  角度口徑（同 BleGalaxyRadar／ChargeEnergyField 共用）：th 係 Q16 角度（uint16 環形 0..65535 ≡ 0°..360°，唔係度/弧度）；表 index = th >> 6（每格 0.35156°），餘弦＝同表再進 256 格。
//  數值係 Q14（±16384≈±1.0）⇒ 半徑乘落去先 >>14，全程整數。
//  ⚠ 查表唔准開新表：兩份表量化誤差唔同 ⇒ 繪製/擦除屏幕格錯位 ⇒ self-erase 收唔到口（§152）。要新表先改呢度。
//  定義喺 HudSincos.cpp；冇人引用時 --gc-sections 會成條丟走（出貨映像零 footprint）。
// ============================================================================
#ifndef TITA_HUD_SINCOS_H
#define TITA_HUD_SINCOS_H

#include <stdint.h>
#include "esp_attr.h"

extern DRAM_ATTR const int16_t SINCOS_LUT_1024[1024];

static inline int16_t hud_sin_q14(uint16_t th) {
    return SINCOS_LUT_1024[((uint16_t)th >> 6) & 0x3FF];
}
static inline int16_t hud_cos_q14(uint16_t th) {
    return SINCOS_LUT_1024[(((uint16_t)th >> 6) + 256) & 0x3FF];
}

// Q16 角每弧度 = 65536/(2π) ⇒ 弧長 a px 喺半徑 r 處嘅角距 = a × 本常數 ÷ r（全整數，BG／CF 一律食呢份）。
#define HUD_TH_PER_PX_Q16  10430u

// 鉗值（全整數、無分支炸裂）：BG／CF／CS 一律食呢份，唔准各檔自砌第二條鉗。
static inline int hud_clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

#endif  // TITA_HUD_SINCOS_H
