#include "NaviArrow.h"
#include "draw/lv_draw_triangle.h"
#include "draw/lv_draw_line.h"
#include <math.h>

// ==============================================================================
// 內部：48x48 設計座標下的各方向路徑數據
// ------------------------------------------------------------------------------
// 全部逐字抄自 tools/simulator.html 的 NAV_ARROW_SVGS（SVG path d 屬性），
// 是「模擬器 ↔ 實機」視覺一致性的契約來源。改這裡就要改那裡。
// ==============================================================================

namespace {

// --- 基本折線箭頭 ---
// RIGHT: M14 38 L14 22 Q14 13 23 13 L28 13  /  三角 (26,5) (38,13) (26,21)
const float RIGHT_STEM[4][2] = {{14,38},{14,22},{23,13},{28,13}};
const float RIGHT_HEAD[3][2] = {{26,5},{38,13},{26,21}};
// LEFT: M34 38 L34 22 Q34 13 25 13 L20 13  /  三角 (22,5) (10,13) (22,21)
const float LEFT_STEM[4][2] = {{34,38},{34,22},{25,13},{20,13}};
const float LEFT_HEAD[3][2] = {{22,5},{10,13},{22,21}};
// STRAIGHT: M24 38 L24 16  /  三角 (15,18) (24,7) (33,18)
const float STRAIGHT_STEM[2][2] = {{24,38},{24,16}};
const float STRAIGHT_HEAD[3][2] = {{15,18},{24,7},{33,18}};
// RIGHT_FRONT: M17 38 L17 25 Q17 18 24 14 L30 11  /  三角 (26,4) (38,10) (30,20)
const float RIGHT_FRONT_STEM[4][2] = {{17,38},{17,25},{24,14},{30,11}};
const float RIGHT_FRONT_HEAD[3][2] = {{26,4},{38,10},{30,20}};
// LEFT_FRONT: M31 38 L31 25 Q31 18 24 14 L18 11  /  三角 (22,4) (10,10) (18,20)
const float LEFT_FRONT_STEM[4][2] = {{31,38},{31,25},{24,14},{18,11}};
const float LEFT_FRONT_HEAD[3][2] = {{22,4},{10,10},{18,20}};
// 環島：原廠模擬器無此項，以「近滿圓弧 + 右向箭頭」表達（複刻版自行設計，見 TASKS.md §20）
const float ROUNDABOUT_STEM[2][2] = {{24,38},{24,20}};
const float ROUNDABOUT_HEAD[3][2] = {{17,20},{24,11},{31,20}};

// --- U 型迴轉：頂部弧線以取樣點逼近 ---
// UTURN: M36 38 L36 21 A11 11 0 0 0 14 21 L14 26  /  三角 (6,24) (14,35) (22,24)
//   SVG 的 A11 11（半圓）在 LVGL 沒有等價物；若直接拉成直線，整支會退化成
//   「禁止進入」符號，故以 9 點取樣逼近。點數越多越平滑，繪製成本也越高。
const int UTURN_ARC_PTS = 9;
float s_uturn_stem[UTURN_ARC_PTS + 2][2];
bool  s_uturn_ready = false;

void ensureUturnStem() {
    if (s_uturn_ready) return;
    // 弧：圓心 (25,21)、半徑 11，由 (36,21) 逆時針經正上方至 (14,21)
    const float r = 11.0f, ccx = 25.0f, ccy = 21.0f;
    for (int i = 0; i < UTURN_ARC_PTS; i++) {
        float t = (float)i / (float)(UTURN_ARC_PTS - 1);
        float a = t * 3.14159265f;          // 0 → π，自右側經上方到左側
        s_uturn_stem[i][0] = ccx + r * cosf(a);
        s_uturn_stem[i][1] = ccy - r * sinf(a);
    }
    // 尾端下折：由 (14,21) 至 (14,26)
    s_uturn_stem[UTURN_ARC_PTS][0] = 14.0f;
    s_uturn_stem[UTURN_ARC_PTS][1] = 26.0f;
    s_uturn_ready = true;
}
const float UTURN_HEAD[3][2] = {{6, 24}, {14, 35}, {22, 24}};

// --- 到達目的地：實心五角星 ---
// 原廠模擬器以 ★ 表示，改為極座標生成的 10 頂點（外/內半徑交錯）實心星形。
float s_dest_star[10][2];
bool  s_dest_star_ready = false;

void ensureDestStar() {
    if (s_dest_star_ready) return;
    const float cx = 24.0f, cy = 25.0f, r_out = 18.0f, r_in = 7.6f;
    for (int i = 0; i < 10; i++) {
        float r = (i % 2 == 0) ? r_out : r_in;
        float a = -90.0f * 3.14159265f / 180.0f + (float)i * (36.0f * 3.14159265f / 180.0f);
        s_dest_star[i][0] = cx + r * cosf(a);
        s_dest_star[i][1] = cy + r * sinf(a);
    }
    s_dest_star_ready = true;
}

// 以「扁平 [x,y,x,y,...] 序列」描述一支箭頭。
// 注意型別是 `const float*`（指向元素）而非 `const float (*)[2]`（指向陣列）——
// 取 `&ARR[0][0]` 得到的是前者，用後者會編譯失敗。
struct ArrowSpec {
    const float* stem;   // [x0,y0,x1,y1,...]
    uint8_t stem_n;      // 點數（非浮點數個數）
    const float* head;   // 三角形三頂點 [x,y]*3
    float corner_r;      // 桿的圓角半徑（模擬 SVG stroke-linejoin:round）
    float stem_w;        // 桿寬（設計座標）
};

// 依 action 取得箭頭規格；TURN_DESTINATION 不走此表（改走星形分支）
ArrowSpec getSpec(TurnAction action) {
    const float CR = 5.5f, SW = 5.5f;
    switch (action) {
        case TURN_RIGHT:       return {&RIGHT_STEM[0][0],       4, &RIGHT_HEAD[0][0],       CR, SW};
        case TURN_LEFT:        return {&LEFT_STEM[0][0],        4, &LEFT_HEAD[0][0],        CR, SW};
        case TURN_RIGHT_FRONT: return {&RIGHT_FRONT_STEM[0][0], 4, &RIGHT_FRONT_HEAD[0][0], CR, SW};
        case TURN_LEFT_FRONT:  return {&LEFT_FRONT_STEM[0][0],  4, &LEFT_FRONT_HEAD[0][0],  CR, SW};
        case TURN_ROUNDABOUT:  return {&ROUNDABOUT_STEM[0][0],  2, &ROUNDABOUT_HEAD[0][0],  CR, SW};
        case TURN_U_TURN:
            ensureUturnStem();
            return {&s_uturn_stem[0][0], (uint8_t)(UTURN_ARC_PTS + 1), &UTURN_HEAD[0][0], CR, SW};
        case TURN_STRAIGHT:
        case TURN_NONE:
        default:               return {&STRAIGHT_STEM[0][0],    2, &STRAIGHT_HEAD[0][0],    CR, SW};
    }
}

// attach() 寫入物件的狀態；用 user_data 綁在物件上，避免全域狀態。
struct ArrowState {
    TurnAction action;
    lv_color_t color;
    bool       visible;
};

void drawCbTrampoline(lv_event_t* e);

}  // namespace

// ==============================================================================
// 公開 API
// ==============================================================================
lv_obj_t* NaviArrow::attach(lv_obj_t* obj, TurnAction action,
                            lv_coord_t size_px, lv_color_t color) {
    if (!obj) return nullptr;

    lv_obj_set_size(obj, size_px, size_px);
    lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, 0, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_set_style_radius(obj, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE);

    ArrowState* st = new ArrowState{action, color, true};
    lv_obj_set_user_data(obj, st);
    lv_obj_add_event_cb(obj, drawCbTrampoline, LV_EVENT_DRAW_MAIN, nullptr);
    lv_obj_add_event_cb(obj, [](lv_event_t* e) {          // 物件刪除時釋放狀態
        ArrowState* s = (ArrowState*)lv_obj_get_user_data(lv_event_get_target(e));
        delete s;
    }, LV_EVENT_DELETE, nullptr);
    return obj;
}

void NaviArrow::setAction(lv_obj_t* obj, TurnAction action) {
    if (!obj) return;
    ArrowState* st = (ArrowState*)lv_obj_get_user_data(obj);
    if (!st || st->action == action) return;   // 沒變就不重繪（效能契約）
    st->action = action;
    lv_obj_invalidate(obj);
}

TurnAction NaviArrow::getAction(const lv_obj_t* obj) {
    if (!obj) return TURN_NONE;
    ArrowState* st = (ArrowState*)lv_obj_get_user_data((lv_obj_t*)obj);
    return st ? st->action : TURN_NONE;
}

void NaviArrow::draw(lv_draw_ctx_t* draw_ctx, const lv_obj_t* obj,
                     TurnAction action, lv_color_t color) {
    if (!draw_ctx || !obj) return;

    lv_area_t coords;
    lv_obj_get_coords((lv_obj_t*)obj, &coords);
    lv_coord_t w = lv_area_get_width(&coords);
    lv_coord_t h = lv_area_get_height(&coords);
    if (w <= 0 || h <= 0) return;

    // 等比例縮放（取較小邊為準，維持正方形比例），並置中。
    lv_coord_t side = (w < h) ? w : h;
    float k  = (float)side / (float)DESIGN;
    float ox = (float)coords.x1 + ((float)w - (float)side) * 0.5f;
    float oy = (float)coords.y1 + ((float)h - (float)side) * 0.5f;

    auto P = [&](const float* p, lv_point_t* out) {
        out->x = (lv_coord_t)roundf(ox + p[0] * k);
        out->y = (lv_coord_t)roundf(oy + p[1] * k);
    };

    // ---- 目的地：實心星形 ----
    if (action == TURN_DESTINATION) {
        ensureDestStar();
        lv_point_t star[10];
        for (int i = 0; i < 10; i++) P(s_dest_star[i], &star[i]);

        // 星形是凹多邊形，不可從頂點做扇形三角化（三角形會跨過凹口而失真）。
        // 改以幾何中心為扇心，對每個相鄰頂點對建立三角形，恰好無縫覆蓋整個星形。
        lv_point_t ctr;
        ctr.x = (lv_coord_t)roundf(ox + 24.0f * k);
        ctr.y = (lv_coord_t)roundf(oy + 25.0f * k);

        lv_draw_rect_dsc_t dsc;
        lv_draw_rect_dsc_init(&dsc);
        dsc.bg_color = color;
        dsc.bg_opa = LV_OPA_COVER;
        for (int i = 0; i < 10; i++) {
            lv_point_t tri[3] = { ctr, star[i], star[(i + 1) % 10] };
            lv_draw_polygon(draw_ctx, &dsc, tri, 3);
        }
        return;
    }

    const ArrowSpec sp = getSpec(action);

    // ---- 箭頭三角（實心）----
    {
        lv_point_t tri[3];
        for (int i = 0; i < 3; i++) P(sp.head + i * 2, &tri[i]);

        lv_draw_rect_dsc_t dsc;
        lv_draw_rect_dsc_init(&dsc);
        dsc.bg_color = color;
        dsc.bg_opa = LV_OPA_COVER;
        lv_draw_polygon(draw_ctx, &dsc, tri, 3);
    }

    // ---- 桿（折線描邊 + 轉角補圓）----
    {
        lv_draw_line_dsc_t ldsc;
        lv_draw_line_dsc_init(&ldsc);
        ldsc.color = color;
        ldsc.opa = LV_OPA_COVER;
        ldsc.width = (lv_coord_t)(sp.stem_w * k + 0.5f);
        if (ldsc.width < 1) ldsc.width = 1;
        ldsc.round_start = 1;
        ldsc.round_end = 1;

        // 端點與折點上限：UTURN 弧取樣後可達 UTURN_ARC_PTS+1 點
        lv_point_t pts[UTURN_ARC_PTS + 1];
        const uint8_t cap = (uint8_t)(UTURN_ARC_PTS + 1);
        const uint8_t n = (sp.stem_n < cap) ? sp.stem_n : cap;
        for (uint8_t i = 0; i < n; i++) P(sp.stem + i * 2, &pts[i]);
        for (uint8_t i = 0; i + 1 < n; i++) lv_draw_line(draw_ctx, &ldsc, &pts[i], &pts[i + 1]);

        // 轉角補圓：在每個折點與端點畫圓膠囊，模擬 SVG stroke-linecap/linejoin round
        lv_draw_rect_dsc_t cdsc;
        lv_draw_rect_dsc_init(&cdsc);
        cdsc.bg_color = color;
        cdsc.bg_opa = LV_OPA_COVER;
        cdsc.radius = LV_RADIUS_CIRCLE;
        int16_t r = (int16_t)(ldsc.width / 2);
        for (uint8_t i = 0; i < n; i++) {
            lv_area_t ca;
            ca.x1 = pts[i].x - r; ca.y1 = pts[i].y - r;
            ca.x2 = pts[i].x + r; ca.y2 = pts[i].y + r;
            lv_draw_rect(draw_ctx, &cdsc, &ca);
        }
        (void)sp.corner_r;   // 目前以圓膠囊近似，未直接使用
    }
}

namespace {
void drawCbTrampoline(lv_event_t* e) {
    ArrowState* st = (ArrowState*)lv_obj_get_user_data(lv_event_get_target(e));
    if (!st || !st->visible) return;
    NaviArrow::draw(lv_event_get_draw_ctx(e), lv_event_get_target(e), st->action, st->color);
}
}  // namespace

void NaviArrow::drawCb(lv_event_t* e) { drawCbTrampoline(e); }
