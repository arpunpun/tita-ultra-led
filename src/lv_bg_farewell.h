/* 由 tools/png_to_lvgl565.py 生成（lv_bg_farewell）。DO NOT EDIT BY HAND. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#ifndef LV_BG_FAREWELL
#define LV_BG_FAREWELL 1
#endif

#if LV_BG_FAREWELL

#include "lvgl.h"

LV_IMG_DECLARE(lv_bg_farewell);

/* 無損 crop：數組覆蓋「縮後畫布」x=0..429, y=105..429 ⇒ 若畫布本身要擺喺
   螢幕 (dx,dy)，則 lv_obj_set_pos(obj, dx+0, dy+105)（尺寸 430x325，279500 bytes flash）。 */
#endif /* LV_BG_FAREWELL */

#ifdef __cplusplus
}
#endif
