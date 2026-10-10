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

/* 無損 crop：數組覆蓋「縮後畫布」x=0..442, y=0..442 ⇒ 若畫布本身要擺喺
   螢幕 (dx,dy)，則 lv_obj_set_pos(obj, dx+0, dy+0)（尺寸 443x443，392498 bytes flash）。 */
#endif /* LV_BG_MODELY3D */

#ifdef __cplusplus
}
#endif
