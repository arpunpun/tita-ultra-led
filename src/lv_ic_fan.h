/* 由 tools/png_to_lvgl565.py 生成（lv_ic_fan）。DO NOT EDIT BY HAND. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

#ifndef LV_IC_FAN
#define LV_IC_FAN 1
#endif

#if LV_IC_FAN

#include "lvgl.h"

LV_IMG_DECLARE(lv_ic_fan);

/* 無損 crop：數組覆蓋「縮後畫布」x=0..19, y=0..19 ⇒ 若畫布本身要擺喺
   螢幕 (dx,dy)，則 lv_obj_set_pos(obj, dx+0, dy+0)（尺寸 20x20，800 bytes flash）。 */
#endif /* LV_IC_FAN */

#ifdef __cplusplus
}
#endif
