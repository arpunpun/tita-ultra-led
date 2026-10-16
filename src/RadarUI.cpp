// ============================================================================
//  RadarUI.cpp — 幽靈近場雷達面（左上角 104×104，DRAW_MAIN 自繪）
//  ----------------------------------------------------------------------------
//  口徑同 gmeter（NaviUI.cpp:658–712）：一粒盒、一次繪完、失效面積恆 104×104。
//  繪製端只讀 `s_snap`（由 Core 1 自己喺 update 入面填），完全唔碰 NimBLE 棧
//  ⇒ 符合 §優化#7 條紅線：渲染路徑冇 BLE 呼叫。
// ============================================================================
#include "HudFeatures.h"

#if HUD_GHOST_RADAR

#include "RadarUI.h"
#include "HudRadar.h"
#include "TeslaSerial.h"
#include "FlightLog.h"

#include <lvgl.h>
#include <cstdio>
#include <cstring>

// FlightLog：Serial 輸出同時鏡射到 flash（見 FlightLog.h）
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// ---- 幾何／節拍 -------------------------------------------------------------
#define RAD_UI_SIZE        104     // 盒邊（圓幕校驗見 RadarUI.h 檔頭：內緣 115／外緣 219）
#define RAD_UI_DX         (-118)   // @CENTER x 偏移
#define RAD_UI_DY         (-118)   // @CENTER y 偏移
#define RAD_UI_R_OUT       48      // 最外圈半徑（px）↔ RAD_UI_RANGE_M10
#define RAD_UI_R_MID       32
#define RAD_UI_R_IN        16
#define RAD_UI_RANGE_M10  120u     // 外圈對應 12.0 m；dist10 超過即鉗喺圈上
#define RAD_UI_PERIOD_MS   40u     // 有數據時 redraw 地板（≈25 fps）
#define RAD_UI_IDLE_MS     500u    // 未就緒時嘅查詢週期（唔准空轉 invalidate）
#define RAD_UI_STEP_DEG10  20u     // 掃描角至少郁 2.0° 先值得失效一次
#define RAD_UI_SWEEP_DMS    90.0f  // 掃描速率（°/s）：用**實際 dt** 推進，唔靠定時器節奏
#define RAD_UI_DOT            5    // 目標點邊長（奇數 ⇒ 半徑 2，中心唔會偏半格）
#define RAD_UI_TAIL_N         5    // 掃描尾跡根數
#define RAD_UI_TAIL_STEP10   80u   // 尾跡每根落後 8.0°
#define RAD_UI_PROX_M10      20u   // 2.0 m 以內 ⇒ 近場警示（同 burst 共用紅光）

static lv_obj_t* s_box = nullptr;
static lv_obj_t* s_stat = nullptr;
static bool      s_want = false;
static bool      s_on = false;

static RadarSnapshot s_snap;                 // 繪製端唯一資料來源（Core 1 自寫自讀）
static bool          s_snap_valid = false;
static uint32_t      s_last_poll_ms = 0;
static uint16_t      s_ang10 = 0;            // 掃描角（0.1°；0°＝12 點，順時針）
static uint16_t      s_ang10_drawn = 0;      // 上一幀實際畫咗嘅角度 ⇒ 失效判據用

// 失效判據：只有「睇落唔同」先准 invalidate（write-only-on-change 條規）
static uint16_t s_prev_apple = 0xFFFF, s_prev_other = 0xFFFF;
static uint8_t  s_prev_blipn = 0xFF, s_prev_burst = 0xFF, s_prev_state = 0xFF;
static char     s_prev_text[24] = "";

// ---- palette ---------------------------------------------------------------
// 雷達綠做掃描；倉底琥珀／§136 純黃留俾轉向角標同交通燈（§136 立例：唔引入第三種黃）。
// 藍／白係用家指定嘅敵我語義（iOS＝藍、其他＝白）；104 px 角落之內唔會同任何其他
// 版面元素撞位（胎壓膠囊／充電環帶／公里數全部喺 y>300 嘅下半部）。
static inline lv_color_t COL_RING()  { return lv_color_hex(0x5A626E); }   // 圈（同 gmeter 邊框同值）
static inline lv_color_t COL_SWEEP() { return lv_color_hex(0x4BE08C); }   // 掃描
static inline lv_color_t COL_APPLE() { return lv_color_hex(0x3C96FF); }   // iOS 目標
static inline lv_color_t COL_OTHER() { return lv_color_hex(0xEDEDED); }   // 其他目標
static inline lv_color_t COL_ALERT() { return lv_color_hex(0xFF3C3C); }   // 警示紅

static bool radarProxHit()
{
    if (!s_snap_valid) return false;
    for (uint8_t i = 0; i < s_snap.blipN; ++i) {
        if (s_snap.blipDist10[i] <= RAD_UI_PROX_M10) return true;
    }
    return false;
}

/** 0°＝12 點、順時針。`lv_trigo_sin` 係 1024 定點 ⇒ 唔使 FPU，亦唔使拉 math。
 *  繪製精度 1°（角度欄位保留 0.1°，只喺度呢落坐標時截）。 */
static void radarPolar(lv_point_t* out, lv_coord_t cx, lv_coord_t cy,
                       uint16_t ang10, int32_t r)
{
    const int16_t a = (int16_t)(ang10 / 10u);
    const int32_t s = lv_trigo_sin(a);          // 1024·sin(a)
    const int32_t c = lv_trigo_sin(a + 90);     // 1024·cos(a)
    out->x = (lv_coord_t)(cx + (r * s) / 1024);
    out->y = (lv_coord_t)(cy - (r * c) / 1024);
}

static const uint8_t RAD_TAIL_OPA[RAD_UI_TAIL_N] = {LV_OPA_COVER, 160, 105, 66, 38};

// ---- 繪製：一次畫完全部圖元 --------------------------------------------------
static void radar_draw_cb(lv_event_t* e)
{
    lv_obj_t* obj = lv_event_get_target(e);
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    if (!draw_ctx || !obj) return;

    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const lv_coord_t cx = a.x1 + lv_area_get_width(&a) / 2;
    const lv_coord_t cy = a.y1 + lv_area_get_height(&a) / 2;

    // 紅光只有兩個合法觸發源：①自家 broadcast 緊（用家指定嘅「進入狀態即警報紅」）、
    // ②有目標喺 2 m 以內。目標存在本身**唔係**警報（泊車時四周一定有機），
    // 所以佢只調亮圈色，唔改版面。
    const bool red = (s_snap_valid && s_snap.burstPhase != 0) || radarProxHit();
    const lv_color_t frame_col = red ? COL_ALERT() : COL_RING();

    // 1. 碟面：AMOLED 嘅黑係唔發光 ⇒ 用低亮度深灰＋半透明，睇落係壓喺圓幕上面嘅玻璃
    lv_draw_rect_dsc_t disc;
    lv_draw_rect_dsc_init(&disc);
    disc.bg_color = lv_color_make(10, 12, 16);
    disc.bg_opa = LV_OPA_70;
    disc.radius = LV_RADIUS_CIRCLE;
    disc.border_width = 0;
    lv_draw_rect(draw_ctx, &disc, &a);

    // 2. 同心距離圈 16／32／48 px（＝4.0／8.0／12.0 m 刻度，RSSI 推估）
    lv_draw_rect_dsc_t ring;
    lv_draw_rect_dsc_init(&ring);
    ring.bg_opa = LV_OPA_TRANSP;
    ring.radius = LV_RADIUS_CIRCLE;
    ring.border_width = 1;
    ring.border_color = frame_col;
    const lv_coord_t rr[3] = {RAD_UI_R_IN, RAD_UI_R_MID, RAD_UI_R_OUT};
    for (uint8_t i = 0; i < 3; ++i) {
        ring.border_opa = (i == 2) ? LV_OPA_70 : LV_OPA_40;
        lv_area_t o = {(lv_coord_t)(cx - rr[i]), (lv_coord_t)(cy - rr[i]),
                       (lv_coord_t)(cx + rr[i]), (lv_coord_t)(cy + rr[i])};
        lv_draw_rect(draw_ctx, &ring, &o);
    }

    // 3. 十字刻度：只入圈內 8 px，唔准出盒 ⇒ 被 clip 都睇唔到截短
    lv_draw_line_dsc_t cross;
    lv_draw_line_dsc_init(&cross);
    cross.color = frame_col;
    cross.width = 1;
    cross.opa = LV_OPA_50;
    cross.raw_end = 1;
    lv_point_t h1 = {(lv_coord_t)(cx - 8), cy}, h2 = {(lv_coord_t)(cx + 8), cy};
    lv_point_t v1 = {cx, (lv_coord_t)(cy - 8)}, v2 = {cx, (lv_coord_t)(cy + 8)};
    lv_draw_line(draw_ctx, &cross, &h1, &h2);
    lv_draw_line(draw_ctx, &cross, &v1, &v2);

    if (!s_snap_valid) return;

    // 4. 掃描光束＋尾跡：5 條由心向外嘅線，opa 遞減。
    //    用線唔用 `lv_draw_arc`：8.3 嘅 arc docblock 寫「0 deg on the bottom」，
    //    同控件層角度起點要再換一次；線嘅座標系就係本檔嗰個「0°＝12 點、順時針」
//    ⇒ 掃描同目標點構造上必定對齊，唔會一個順時針一個逆時針。
    lv_draw_line_dsc_t sw;
    lv_draw_line_dsc_init(&sw);
    sw.color = red ? COL_ALERT() : COL_SWEEP();
    sw.raw_end = 1;
    for (uint8_t i = 0; i < RAD_UI_TAIL_N; ++i) {
        uint16_t ang = (uint16_t)(s_ang10 + 3600u - i * RAD_UI_TAIL_STEP10);
        ang %= 3600u;
        sw.width = (i == 0) ? 2 : 1;
        sw.opa = (lv_opa_t)RAD_TAIL_OPA[i];
        lv_point_t p0 = {cx, cy}, p2;
        radarPolar(&p2, cx, cy, ang, RAD_UI_R_OUT);
        lv_draw_line(draw_ctx, &sw, &p0, &p2);
    }

    // 5. 目標點：半徑＝dist10 推估、角度＝MAC hash（裝飾，見 HudRadar.h 檔頭）
    lv_draw_rect_dsc_t dot;
    lv_draw_rect_dsc_init(&dot);
    dot.border_width = 0;
    dot.radius = RAD_UI_DOT / 2;
    dot.bg_opa = LV_OPA_COVER;
    for (uint8_t i = 0; i < s_snap.blipN; ++i) {
        int32_t r = ((int32_t)s_snap.blipDist10[i] * RAD_UI_R_OUT) / (int32_t)RAD_UI_RANGE_M10;
        if (r > RAD_UI_R_OUT) r = RAD_UI_R_OUT;
        if (r < 4) r = 4;                      // 唔准堆喺圓心 ⇒ 疊埋一齊會讀成一個目標
        lv_point_t c;
        radarPolar(&c, cx, cy, s_snap.blipAng10[i], r);
        dot.bg_color = (s_snap.blipKind[i] == RADAR_APPLE) ? COL_APPLE() : COL_OTHER();
        lv_area_t d = {(lv_coord_t)(c.x - RAD_UI_DOT / 2), (lv_coord_t)(c.y - RAD_UI_DOT / 2),
                       (lv_coord_t)(c.x + RAD_UI_DOT / 2), (lv_coord_t)(c.y + RAD_UI_DOT / 2)};
        lv_draw_rect(draw_ctx, &dot, &d);
    }
}

// ---- 狀態文字 ---------------------------------------------------------------
// 用短代碼＋計數，唔用整句：104 px 盒裝唔落整句，而中文字形要食 cjk 字體
// （§140 嗰個「缺字畫 1 px 空心方塊」教訓就喺度）⇒ 一律 ASCII，用 montserrat_12。
static void radarStatText(char* dst, size_t n)
{
    if (!s_snap_valid) { snprintf(dst, n, "STBY"); return; }
    if (s_snap.burstPhase) {
        snprintf(dst, n, "TX! A%u O%u",
                 (unsigned)s_snap.appleCount, (unsigned)s_snap.otherCount);
        return;
    }
    if (radarProxHit()) {
        snprintf(dst, n, "PROX A%u", (unsigned)s_snap.appleCount);
        return;
    }
    const char* st = (s_snap.scanState == RAD_SCANNING) ? "SCAN" :
                     (s_snap.scanState == RAD_REST ? "HOLD" : "OFF ");
    snprintf(dst, n, "%s A%u O%u", st,
             (unsigned)s_snap.appleCount, (unsigned)s_snap.otherCount);
}

// ---- 建立 -------------------------------------------------------------------
void radarUiInit()
{
    if (s_box) return;

    // 清理四行同 NaviUI::make_clean_box() 同款。唔借佢嘅 static：跨檔拿唔到，
    // 而重寫四行嘅成本遠低於「兩邊各自漂移」。
    s_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_box, RAD_UI_SIZE, RAD_UI_SIZE);
    lv_obj_clear_flag(s_box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(s_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scrollbar_mode(s_box, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_all(s_box, 0, 0);
    lv_obj_set_style_bg_opa(s_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_box, 0, 0);
    lv_obj_set_style_outline_width(s_box, 0, 0);
    lv_obj_set_style_shadow_width(s_box, 0, 0);
    lv_obj_add_event_cb(s_box, radar_draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
    // ⚠ @CENTER 偏移域：之後只准用 `lv_obj_align` 改位置，唔准 `lv_obj_set_x()`
    //   （後者寫嘅係 align offset，`lv_obj_get_x()` 返嘅係絕對座標 ⇒ 混用兩域會
    //   每幀重觸發；呢條地雷寫喺 §143 #8）。本模組得一次 align，之後郁都唔郁。
    lv_obj_align(s_box, LV_ALIGN_CENTER, RAD_UI_DX, RAD_UI_DY);

    s_stat = lv_label_create(s_box);
    lv_label_set_text(s_stat, "STBY");
    lv_obj_set_style_text_font(s_stat, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_stat, COL_RING(), 0);
    lv_obj_align(s_stat, LV_ALIGN_BOTTOM_MID, 0, -3);

    lv_obj_add_flag(s_box, LV_OBJ_FLAG_HIDDEN);   // 未武裝 ⇒ 零繪製成本
    memset(&s_snap, 0, sizeof(s_snap));
    s_snap_valid = false;
}

void radarUiArm(bool want)
{
    if (s_want == want) return;
    s_want = want;
    Serial.printf("[RADARUI] %s\n", want ? "武裝（等 P 檔閘）" : "解除（盒收返 HIDDEN）");
}

bool radarUiArmed() { return s_want; }

void radarUiUpdate(const TeslaCarStatus& car)
{
    const uint32_t now = millis();

    // 可見閘：武裝 **且** P 檔（用家指定呢個功能只喺泊車檔存在）。行車中一律收，
    // 唔留半個物件喺屏，同 gmeter「唔符合即全部歸零」一條口徑。
    const bool want = s_want && (car.gear == 'P');
    if (want != s_on) {
        s_on = want;
        if (s_on) {
            lv_obj_clear_flag(s_box, LV_OBJ_FLAG_HIDDEN);
            s_ang10 = 0;                     // 入場由 12 點起手，唔准帶住舊角度
            s_ang10_drawn = 0;
            s_snap_valid = false;
            s_prev_apple = s_prev_other = 0xFFFF;
            s_prev_blipn = s_prev_burst = s_prev_state = 0xFF;
            s_prev_text[0] = '\0';
            lv_obj_set_style_text_color(s_stat, COL_RING(), 0);
        } else {
            lv_obj_add_flag(s_box, LV_OBJ_FLAG_HIDDEN);
            s_snap_valid = false;
        }
        s_last_poll_ms = now;
        lv_obj_invalidate(s_box);            // 入場／收場都要一次實畫
        return;
    }
    if (!s_on) return;

    // 自節流：有數據 40 ms、未就緒 500 ms。`lv_timer_handler()` 每支定時器每次至多
    // 跑一遍（§143 #3 嗰段）⇒ 縮細呢度唔會憑空多畫一幀，只係「唔准慢過 40 ms」。
    const uint32_t period = s_snap_valid ? RAD_UI_PERIOD_MS : RAD_UI_IDLE_MS;
    if ((uint32_t)(now - s_last_poll_ms) < period) return;
    const uint32_t dt = (uint32_t)(now - s_last_poll_ms);
    s_last_poll_ms = now;

    RadarSnapshot snap;
    if (!hudRadarSnapshot(&snap)) return;
    const bool first = !s_snap_valid;
    s_snap = snap;
    s_snap_valid = true;

    // 掃描角由**實際 dt** 推進 ⇒ 手感唔俾 93–153 ms 嘅幀距改寫（§143 #6 同一條數）。
    const uint16_t step10 = (uint16_t)(dt * RAD_UI_SWEEP_DMS / 10.0f);   // dt·0.09°/ms→0.1°
    s_ang10 = (uint16_t)((s_ang10 + step10) % 3600u);

    uint16_t ang_diff = (uint16_t)(s_ang10 + 3600u - s_ang10_drawn);
    ang_diff %= 3600u;
    const bool sweep_moved = first || ang_diff >= RAD_UI_STEP_DEG10;

    const bool data_changed = first ||
        snap.appleCount != s_prev_apple || snap.otherCount != s_prev_other ||
        snap.blipN != s_prev_blipn || snap.burstPhase != s_prev_burst ||
        snap.scanState != s_prev_state;

    s_prev_apple = snap.appleCount;
    s_prev_other = snap.otherCount;
    s_prev_blipn = snap.blipN;
    s_prev_burst = snap.burstPhase;
    s_prev_state = snap.scanState;

    char text[24];
    radarStatText(text, sizeof(text));
    const bool text_changed = (strcmp(text, s_prev_text) != 0);
    if (text_changed) {
        lv_label_set_text(s_stat, text);                     // write-only-on-change
        snprintf(s_prev_text, sizeof(s_prev_text), "%s", text);
        // 文字顏色同圈色同一條判據，唔准出現「紅圈配灰字」呢種第三態。
        const lv_color_t c = (snap.burstPhase || radarProxHit()) ? COL_ALERT() : COL_RING();
        lv_obj_set_style_text_color(s_stat, c, 0);
    }

    if (data_changed || text_changed || sweep_moved) {
        s_ang10_drawn = s_ang10;
        lv_obj_invalidate(s_box);
    }
}

void radarUiDump()
{
    RadarSnapshot snap;
    if (!hudRadarSnapshot(&snap)) { Serial.println("[RADARUI] 快照失敗"); return; }
    Serial.printf("[RADARUI] armed=%d on=%d st=%u ios=%u other=%u blips=%u burst=%u prox=%d "
                  "seen=%lu drop=%lu adv_rej=%lu ang10=%u\n",
                  s_want ? 1 : 0, s_on ? 1 : 0, (unsigned)snap.scanState,
                  (unsigned)snap.appleCount, (unsigned)snap.otherCount,
                  (unsigned)snap.blipN, (unsigned)snap.burstPhase,
                  radarProxHit() ? 1 : 0,
                  (unsigned long)snap.seenTotal, (unsigned long)snap.drops,
                  (unsigned long)snap.advReject, (unsigned)s_ang10);
    char hex[100];
    hudRadarLastAdvHex(hex, sizeof(hex));
    if (hex[0]) Serial.printf("[RADARUI] last_adv=%s\n", hex);
}

#endif  // HUD_GHOST_RADAR
