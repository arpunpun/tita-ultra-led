/* 由 tools/png_to_lvgl565.py 生成（lv_bg_modely3d）。DO NOT EDIT BY HAND. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#ifndef LV_BG_MODELY3D
#define LV_BG_MODELY3D 1
#endif

#if LV_BG_MODELY3D

#include "lvgl.h"

LV_IMG_DECLARE(lv_bg_modely3d);

/* 無損 crop：數組覆蓋「縮後畫布」x=7..301, y=60..284 ⇒ 若畫布本身要擺喺
   螢幕 (dx,dy)，則 lv_obj_set_pos(obj, dx+7, dy+60)（尺寸 295x225，132750 bytes flash）。 */
#endif /* LV_BG_MODELY3D */

#ifdef __cplusplus
}
#endif
