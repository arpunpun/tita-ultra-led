#pragma once
#include <lvgl.h>
#include "NaviANCS.h"

// ==============================================================================
// NaviArrow — 導航轉向箭頭的向量繪製器（可重用）
// ------------------------------------------------------------------------------
// 【為什麼存在】本專案的可用字型全部不含箭頭字符，故箭頭一律自繪，禁止再用
//   Unicode 字符 + label 方案。量測證據（2026-09-19）：
//     lv_font_montserrat_48.c 的 cmaps 只有兩段 —
//       (1) range_start=32,  range_length=95  → 純 ASCII
//       (2) range_start=176, list_length=62   → 全為 U+F0xx（FontAwesome 私用區）
//     故 "↑"(U+2191) "↱"(U+21B1) "↰"(U+21B0) "↗"(U+2197) "↖"(U+2196)
//        "↶"(U+21B6) "↻"(U+21B7) "★"(U+2605) 全部無字符 → 空白或豆腐塊。
//     lv_font_montbd_168/108 更窄，Range 僅 0x20–0x7E。
//
// 【幾何契約】與 tools/simulator.html 的 NAV_ARROW_SVGS 逐點對齊（48x48 設計座標），
//   確保模擬器與實機顯示一致。改動任一侧都必須同步，否則視覺漂移。
//
// 【用法】物件式（一般情況，一行搞定）：
//       lv_obj_t* box = lv_obj_create(parent);
//       lv_obj_set_size(box, 88, 88);
//       NaviArrow::attach(box, TURN_LEFT);
//       NaviArrow::setAction(box, TURN_RIGHT);   // 換方向時呼叫（含失效重繪）
//
//   事件式（已有 draw_cb、想在同一個回呼裡畫箭頭）：
//       NaviArrow::draw(lv_event_get_draw_ctx(e), lv_event_get_target(e),
//                       TURN_LEFT, my_color);
//
// 【效能契約】依照本專案髒矩形規範：只在 action 真的變更時才 invalidate，
//   本模組不持有任何 timer/anim，也絕不每幀無條件重繪。
// ==============================================================================

class NaviArrow {
public:
    /** 箭頭設計座標邊長；attach() 會用它設定物件尺寸。 */
    static const int DESIGN = 48;

    /** 把箭頭綁到一個既有物件上：設定尺寸、透明底、註冊繪製回呼。
     *  @param obj     目標物件（會被設定為正方形、無邊框、無底色）
     *  @param action  初始方向
     *  @param size_px 實際像素邊長，預設 88（配合 simulator 的 .nav-arrow-huge）
     *  @param color   填色，預設霓虹綠 #00FF66
     *  @return obj（方便鏈式書寫） */
    static lv_obj_t* attach(lv_obj_t* obj, TurnAction action,
                            lv_coord_t size_px = 88,
                            lv_color_t color = lv_color_make(0x00, 0xFF, 0x66));

    /** 變更已 attach 物件的方向；與目前方向相同時不做事（維持零重繪）。
     *  這組 action 由 attach() 時寫入的 user_data 保存。 */
    static void setAction(lv_obj_t* obj, TurnAction action);

    /** 取得目前方向（attach 過的物件才有意義）。 */
    static TurnAction getAction(const lv_obj_t* obj);

    /** 直接繪製（給自行管理狀態的 draw_cb 使用）。
     *  @param draw_ctx  LVGL 繪製上下文
     *  @param obj       目標物件（僅用其座標換算縮放與平移）
     *  @param action    要畫的方向
     *  @param color     填色，預設霓虹綠 #00FF66 */
    static void draw(lv_draw_ctx_t* draw_ctx, const lv_obj_t* obj, TurnAction action,
                     lv_color_t color = lv_color_make(0x00, 0xFF, 0x66));

private:
    static void drawCb(lv_event_t* e);
};
