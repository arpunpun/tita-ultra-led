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

/* 無損 crop：數組覆蓋「縮後畫布」x=116..480, y=130..575 ⇒ 若畫布本身要擺喺
   螢幕 (dx,dy)，則 lv_obj_set_pos(obj, dx+116, dy+130)（尺寸 365x446，325580 bytes flash）。 */
#endif /* LV_BG_FAREWELL */

#ifdef __cplusplus
}
#endif
