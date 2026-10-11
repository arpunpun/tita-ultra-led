/* 由 tools/png_to_lvgl565.py 生成（lv_bg_neon_car）。DO NOT EDIT BY HAND. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#ifndef LV_BG_NEON_CAR
#define LV_BG_NEON_CAR 1
#endif

#if LV_BG_NEON_CAR

#include "lvgl.h"

LV_IMG_DECLARE(lv_bg_neon_car);

/* 無損 crop：數組覆蓋「縮後畫布」x=10..456, y=3..457 ⇒ 若畫布本身要擺喺
   螢幕 (dx,dy)，則 lv_obj_set_pos(obj, dx+10, dy+3)（尺寸 447x455，406770 bytes flash）。 */
#endif /* LV_BG_NEON_CAR */

#ifdef __cplusplus
}
#endif
