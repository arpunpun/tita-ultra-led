/* 由 tools/png_to_lvgl565.py 生成（lv_ic_sun）。DO NOT EDIT BY HAND. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#ifndef LV_IC_SUN
#define LV_IC_SUN 1
#endif

#if LV_IC_SUN

#include "lvgl.h"

LV_IMG_DECLARE(lv_ic_sun);

/* 無損 crop：數組覆蓋「縮後畫布」x=1..18, y=1..18 ⇒ 若畫布本身要擺喺
   螢幕 (dx,dy)，則 lv_obj_set_pos(obj, dx+1, dy+1)（尺寸 18x18，648 bytes flash）。 */
#endif /* LV_IC_SUN */

#ifdef __cplusplus
}
#endif
