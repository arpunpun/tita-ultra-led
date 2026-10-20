// ============================================================================
//  HudSincos.h — 全倉唯一一份 1024 點 Q14 正弦查表介面
//  ----------------------------------------------------------------------------
//  角度口徑（同 BleGalaxyRadar / ChargeEnergyField 共用餐規）：
//    · th 係 **Q16 角度**（uint16 環形，0..65535 ≡ 0°..360°），唔係度、唔係弧度；
//    · 表 index = th >> 6（1024 格 ⇒ 每格 0.35156°），餘弦＝同表再進 256 格；
//    · 數值係 **Q14**（±16384 ≈ ±1.0）⇒ 半徑乘落去先 `>> 14`，全程整數。
//  ⚠ 唔准喺任何粒子模組再自帶第二份弦表：兩份表嘅量化誤差唔同 ⇒ 繪製/擦除嘅屏幕格
//    錯位，self-erase 構造上收唔到口（§152 留渣根因）。要新表先改呢度。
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

// Q16 角每弧度 = 65536/(2π) ⇒ 弧長 a px 喺半徑 r 處嘅角距 = a·CF_TH_PER_PX/r（全整數）。
// 同 BleGalaxyRadar.h BG_TH_PER_PX_Q0 同一條數學，兩邊一律食呢一份常數。
#define HUD_TH_PER_PX_Q16  10430u

#endif  // TITA_HUD_SINCOS_H
