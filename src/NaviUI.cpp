#include "NaviUI.h"
#include "NaviRoll.h"
#include "TeslaSerial.h"
#include "Tita_CO5300.h"
// 巨型數字（車速／HOLD／P 檔電量／充電／R 檔車速）由 Universal Sans Display 渲染，
//  數字 0-9 於產生階段烘焙等寬（tabular）。size 用「墨跡等高」對應值：300→297、
//  229→226、168→166、108→105（同 nominal size 下 Universal Sans 比 Montserrat
//  高 ~2%，會溢出 P 檔 214px 數字帶）。
// 此字型為 Trial 授權（EULA 3.1(d)禁商業使用／嵌入發佈），公開版本前須購正授權。
// Universal Sans 冇「%」字符，百分比一律用 lv_font_montserrat_48。
//  產生：python3 tools/gen_font_universal.py --verify（預設 297/226/166/105，純 PIL）。
#include "lv_font_uni_297.h"
#include "lv_font_uni_280.h"
#include "lv_font_uni_270.h"
#include "lv_font_uni_226.h"
#include "lv_font_uni_105.h"
#include "lv_font_uni_80.h"    // 充電版面時鐘字級（tools/gen_font_universal.py --size 80）
#include "lv_bg_neon_car.h"     // P 檔背景圖（tools/png_to_lvgl565.py 焗 RGB565）
#include "lv_ic_fan.h"          // §114 車內風扇圖標（CHROMA_KEYED，黑=透明）
#include "lv_ic_sun.h"          // §114 車外太陽圖標
#include "lv_icon_lightning_16.h"  // 充電閃電圖標 16x16
#include "lv_icon_lightning_32.h"  // 充電閃電圖標 32x32
#include "lv_icon_lightning_64.h"  // 充電閃電圖標 64x64
#if HUD_NAV_ANCS
#include "NaviANCS.h"              // §S5 媒體快照（AMS 複用 ANCS 嗰條已加密 s_client）
#include "lv_font_cjk_16.h"        // §S7 中文庫 16 px（歌名／簡報）
#include "lv_font_cjk_12.h"        // §S7 中文庫 12 px（歌手行）
#endif
#include "draw/lv_draw_triangle.h"
#include "draw/lv_draw_line.h"
#include "draw/lv_draw_arc.h"
#include <math.h>
#include <string.h>   // 車燈圖標 strncat
// 版本／建置編號：讀取映像內 app_desc.version（由 scripts/version_stamp.py 寫入，
// 固定偏移 0x30，格式 `<version>+b<build>`）。用於 BLE 連線除錯面板最上方那一行。
#include "esp_ota_ops.h"
#include "esp_heap_caps.h"   // tile strip 以 heap_caps_malloc(SPIRAM)配置
// LVGL「顯示」旗標的無條件失效陷阱（睇呢段先明白點解要有 navi_show）
// lv_obj_clear_flag(obj,LV_OBJ_FLAG_HIDDEN)的實作是：
//  obj->flags &= ~LV_OBJ_FLAG_HIDDEN;
//  if(f & LV_OBJ_FLAG_HIDDEN)lv_obj_invalidate(obj);  // ← 無條件！
// 而 lv_obj_invalidate → lv_obj_invalidate_area → lv_obj_area_is_visible，
// 該函式第一行就是：
//  if(lv_obj_has_flag(obj,LV_OBJ_FLAG_HIDDEN))return false;
// ⇒ **物件「已可見」時，clear_flag 仍會真的失效整個物件面積。**
//  反之 lv_obj_add_flag(obj,HIDDEN)對已隱藏物件是免費的（被同一行擋掉）。
//  lv_obj_add_flag 的原始碼註解自己寫明了這件事：
//  "We must invalidate the area occupied by the object before we hide it
//  as calls to invalidate hidden objects are ignored"
// ⇒ 四格真值表（f = LV_OBJ_FLAG_HIDDEN）：
//  add_flag，已隱藏 → 不失效 ✅ 免費（每次呼叫都安全）
//  add_flag，可見 → 失效  ✅ 一次性（正確用途）
//  clear_flag，隱藏  → 失效  ✅ 一次性（正確用途）
//  clear_flag，已可見 → 失效  ❌ **每幀全螢幕重繪**
// update 由 TaskDisplay 以 16 ms 週期逐幀呼叫，因此任何一行「無條件 clear_flag」
// 都會讓該物件的整個面積每幀失效。s_drive_layer / s_p_normal_box / s_speed_box /
// s_r_reverse_box 都是 466x466 ⇒ 失效區域 = 整個螢幕 ⇒ 所有相交物件陪著重畫
// ⇒ lv_timer_handler 遠超 16 ms 週期 ⇒ CPU0 的 IDLE 任務排不到 ⇒ task_wdt 逾時重啟。
// 通則（「先讀回、比較、才設定」的 LVGL 特例）：
// **顯示一個物件一律走 navi_show，不要直接呼叫
//  lv_obj_clear_flag(obj,LV_OBJ_FLAG_HIDDEN)。**
//  隱藏物件用 lv_obj_add_flag 即可，它天生免費，不必包裝。
static inline void navi_show(lv_obj_t* obj)
{
    if (obj && lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
        if (lv_obj_get_width(obj) >= 466 && lv_obj_get_height(obj) >= 466)
            g_navi_fullinv[NAVI_FULLINV_SHOW]++;   // 計數：這次展現會掃到整屏
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

// LVGL「樣式／標籤寫入」沒有變更偵測 —— 同 navi_show 嗰條失效陷阱同一族
// 依據（.pio/libdeps/.../lvgl/src/core/lv_obj_style.c，LVGL 8.4.0 原始碼）：
//  void lv_obj_set_local_style_prop(lv_obj_t * obj,lv_style_prop_t prop,
//  lv_style_value_t value,lv_style_selector_t selector)
//  lv_style_t * style = get_local_style(obj,selector);
//  lv_style_set_prop(style,prop,value);  // ← 回傳值被丟棄
//  lv_obj_refresh_style(obj,selector,prop);  // ← **無條件執行**
// 它**不會**因為「新值 == 舊值」而提早返回（lv_style_set_prop 的 LV_RES_INV 被忽略）。
// 而 lv_obj_refresh_style 會做：
//  lv_obj_invalidate(obj)×2
//  lv_obj_mark_layout_as_dirty(obj)← 連帶把 **整個螢幕** 標為 layout dirty
//  lv_event_send(obj,LV_EVENT_STYLE_CHANGED)
// 最後一項對 label 會走進 lv_label_refr_text（用巨型字型重量測文字 + 重算自體尺寸）。
// 最貴的是 lv_obj_align：它是**三個**樣式寫入
//  LV_STYLE_ALIGN + LV_STYLE_TRANSLATE_X + LV_STYLE_TRANSLATE_Y
//  三者皆 LV_STYLE_PROP_LAYOUT_REFR，後兩者還帶 PARENT_LAYOUT_REFR
//  ⇒ 一次 align = 三次 refresh_style。
// lv_label_set_text* 同族：LVGL 會 free 舊字串再 malloc 新字串
//  ⇒ 逐幀呼叫 = 逐幀堆積配置（本機內部 SRAM 只剩 ~36 KB）。
// ⇒ 通則：**凡「值可能不變」的樣式／標籤寫入，一律先讀回、比較、才寫。**
// 同 navi_show 處理 HIDDEN 旗標是同一個道理。
static inline void navi_set_text_font(lv_obj_t* obj, const lv_font_t* font)
{
    if (obj && lv_obj_get_style_text_font(obj, 0) != font) {
        lv_obj_set_style_text_font(obj, font, 0);
    }
}

static inline void navi_set_text_color(lv_obj_t* obj, lv_color_t color)
{
    if (obj && lv_obj_get_style_text_color(obj, 0).full != color.full) {
        lv_obj_set_style_text_color(obj, color, 0);
    }
}

static inline void navi_set_arc_color(lv_obj_t* obj, lv_color_t color)
{
    if (obj && lv_obj_get_style_arc_color(obj, LV_PART_MAIN).full != color.full) {
        lv_obj_set_style_arc_color(obj, color, LV_PART_MAIN);
    }
}

// 位置比對一律用「實際座標」（lv_obj_get_x/y）而非樣式值：
//  實際座標才是 ground truth —— 不論該物件是被 lv_obj_set_pos 還是 lv_obj_align 定位，
//  只要它已經在目標位置上就不必再寫（寫了只是多一次 refresh_style）。
//  本檔所有容器的 pad 皆為 0（make_clean_box），故相對座標與設定值一致。
static inline void navi_set_pos(lv_obj_t* obj, lv_coord_t x, lv_coord_t y)
{
    if (!obj) return;
    if (lv_obj_get_x(obj) == x && lv_obj_get_y(obj) == y) return;
    lv_obj_set_pos(obj, x, y);
}

// 比對欄位必須是 lv_obj_align 的**實際存放處**（LVGL 8.3，lv_obj_pos.c）：
//  lv_obj_align(o,align,x,y)==  set_style_align(o,align)+ lv_obj_set_pos(o,x,y)
//  lv_obj_set_pos → set_x/set_y → 寫入 **LV_STYLE_X / LV_STYLE_Y**（不是 TRANSLATE！）
//  若誤用 get_style_translate_x/y 做讀回比對 —— translate 永遠讀回 0，而 offset 常非 0
//  ⇒ 比對**永遠失敗** ⇒ 每幀 set_style_align ⇒ 每幀 refresh_style
//  （invalidate×2 ＋ label 重量文字 ＋ layout dirty），即逐幀重繪風暴＋task_wdt 重啟。
static inline void navi_align(lv_obj_t* obj, lv_align_t align, lv_coord_t x, lv_coord_t y)
{
    if (!obj) return;
    if (lv_obj_get_style_align(obj, 0) == align &&
        lv_obj_get_style_x(obj, 0) == x &&
        lv_obj_get_style_y(obj, 0) == y) {
        return;
    }
    lv_obj_align(obj, align, x, y);
}

static inline void navi_label_set_text(lv_obj_t* obj, const char* text)
{
    if (!obj || !text) return;
    const char* cur = lv_label_get_text(obj);
    if (cur != nullptr && strcmp(cur, text) == 0) return;
    lv_label_set_text(obj, text);
}

// 生產／調試面開關：HUD_DEBUG_UI（調試面）、HUD_AUX_BADGES（F6/F7 版面取捨）
//  旗標本體同預設值喺 src/HudFeatures.h。
#include "HudFeatures.h"

#if HUD_GHOST_RADAR
// ⚠ 呢條 include 一定要喺 HudFeatures.h **之後**：未定義巨集喺 `#if` 係靜靜當 0
//   （HudFeatures.h 檔頭立嘅陷阱），放前面會變成「頭唔到、但 3755 嗰度照-call」
//   ⇒ undefined reference。
#include "RadarUI.h"             // P 檔近場雷達角落儀表（自節流＋DRAW_MAIN 自繪）
#endif

NaviUI g_NaviUI;
uint32_t g_navi_fullinv[NAVI_FULLINV_N] = {};

// 1. 動態全屏背景層 (R檔紅底 / N檔灰底 / 其餘透明)
static lv_obj_t* s_bg_layer = nullptr;

// 1.05 Model Y 車身背景圖（P 檔／充電介面專用，最底 layer）。
//  建立位置就在 s_bg_layer 之後、s_aeb_layer 之前 ⇒ z 序永遠喺所有內容之下。
static lv_obj_t* s_bg_car_img = nullptr;
static bool      s_bg_car_on  = false;

// 2. R 檔外框閃爍環。遠光燈頂部藍色天幕／HIGH BEAM 字樣冇渲染消費者：b26 bit4
//  第一程恆 1（車上自動遠光即「長開」），原廠語義未閉環前按「寧缺勿誤」不畫；
//  p[26] 仍解碼並入 [TS$ PKT] 日誌（數據層）。
static lv_obj_t* s_r_border_flash = nullptr;

// 3. 圖層 A:正常駕駛狀態
static lv_obj_t* s_drive_layer = nullptr;

// 3.05 圖層 R:外框警示層（§101④「外框的圖層（如 BSM 等）在光毯前面」）
//  466×466、置中於屏、pad 0、透明 ⇒ 佢自己嘅座標系＝螢幕座標系，掛入去嘅物件
//  一個像素都唔會移位。建立时机喺 s_drive_layer **之後**、胎壓膠囊／車門弧／
//  充電版面**之前**：光毯 canvas 喺 drive 層之內 ⇒ 外框元素全部蓋過光毯，
//  而行車數字／車門／充電版面照舊喺外框之上（順序唔郁）。
static lv_obj_t* s_rim_layer = nullptr;

// D 檔：時速上下左右絕對置中（uni_270 巨型數字；HOLD 时用同一 label）
static lv_obj_t* s_speed_box = nullptr;
static lv_obj_t* s_speed_label = nullptr;
static lv_obj_t* s_kmh_label = nullptr;

// 羅盤方位指示（D 檔專屬）：黃色小三角指向車頭朝向（§136；vehicleHeading 0=北；§117⑦ 實車證逆時針，90=西）
static lv_obj_t* s_heading_triangle = nullptr;
static lv_obj_t* s_heading_box = nullptr;
static uint16_t  s_heading_last = 0xFFFF;  // 上次方位角（0xFFFF = 未寫過）

// 數字滾動插值器（見 src/NaviRoll.h）。上限取 spec ranges.speed.max。
// 只用於「顯示連續變化的整數」，且一律在 update 內以 millis 手動積分，
// 不使用 lv_anim / lv_timer（本專案效能紅線）。
static NaviRoll s_speed_roll;   // s_speed_label：時速
static bool     s_speed_roll_init = false;
// §優化#6：R 檔主字（`s_r_dist_label`，raw76 冇測距欄 ⇒ 佢而家承載嘅係車速）舊版係
//   `snprintf` 直寫 ⇒ 每個整數跳一格，同 D 檔「滾動」口徑分化。改食同一支 NaviRoll
//   （參數、>6 直跳、resync 語義全部照 D 檔 :5261 嗰段逐字對齊），兩檔先至可以
//   攞同一份延遲數據對數。⚠ 唔准改用 lv_anim 做數字（上面 :186 嗰條紅線照留）。
static NaviRoll s_r_speed_roll;
static bool     s_r_speed_roll_init = false;

// P 檔冇獨立嘅「正常駐車」版面：P（未充電）與 P 充電統一用充電版面。
//（舊 6 粒流水點已取消 ⇒ 充電動態只由 canvas 填充脈衝環承擔，見 NaviUI.h CHARGE_RING_FILL_*）

// P 檔 Loading 畫面（未連線時顯示）
static lv_obj_t* s_p_loading_box = nullptr;
static lv_obj_t* s_p_loading_arc = nullptr;
static lv_obj_t* s_p_loading_lbl = nullptr;
static lv_obj_t* s_p_loading_sub = nullptr;

// P 檔統一版面（P／P 充電共用）：SOC 進度環＋電量%＋時鐘＋續航＋狀態
static lv_obj_t* s_p_charging_box = nullptr;
static lv_obj_t* s_arc_charging = nullptr;
static lv_obj_t* s_charge_val_label = nullptr;
static lv_obj_t* s_charge_lightning = nullptr;  // 閃電圖標（64x64 RGB565+A8，§102 實量墨跡 x=13..50）
static lv_obj_t* s_charge_pct_label = nullptr;  // §121「%」細字（montserrat_28，數字右；恆跟成組置中）
static lv_obj_t* s_charge_spec_label = nullptr;
static lv_obj_t* s_charge_range_lbl = nullptr;
static lv_obj_t* s_charge_km_lbl = nullptr;    // 「KM」細字（montserrat_28）
static lv_obj_t* s_charge_clock_lbl = nullptr;   // 時鐘「HH:MM」單段（montserrat_28；§91② 曾用 uni_80）
static int       s_charge_ring_soc = -1;   // 進度環快取（-1 = 未寫過；只准喺變更時寫）
// §106 彗星帶：head_q4 = 頭位（1/4°，循環 0..1439 = 360°×4）；
//   s_charge_ring_anim = 而家係咪彗星模式（false = 靜態 SOC 實弧）。
//   cache 由 0xFFFF 起步，確保第一幀一定寫。
static uint16_t  s_charge_ring_head_q4 = 0xFFFFu;
static bool      s_charge_ring_anim = false;
static bool      s_ring_animating = false;         // 對外旗（main.cpp 60fps 豁免）
static const NaviUIRingDirect* s_ring_direct = nullptr;
static uint32_t  s_ring_push_n = 0, s_ring_push_rows_max = 0;
// 漸變動態充電環＝lv_canvas 直寫（12 段弧版本每 tick 令 12×466×466 bbox 失效、
//   再逐弧全 bbox raster ⇒ 卡屏，故淘汰）。PSRAM RGB565 buffer +
//   TRUE_COLOR_CHROMA_KEYED（key=純黑，見 lv_conf.h）⇒ 帶以外全部透明；
//   s_ring_px = 帶像素預列 (§122 起 bits28..31=徑向欄 cls、bits18..27=deg(0..359)、
//   bits0..17=idx)，重繪只掃 ~2.5 萬帶像素。
static lv_obj_t* s_charge_ring_cv = nullptr;
static uint16_t* s_ring_buf = nullptr;      // 466×466 RGB565（PSRAM）
static uint32_t* s_ring_px = nullptr;       // 帶像素 LUT（格式見上）
static uint32_t  s_ring_px_n = 0;
// §122 弧遮蔽表：s_ring_occ[deg] = 最小被遮徑向欄（cls 0..6）；7 ⇒ 該度冇弧食到。
//   直寫路徑（repaint fb／composite_rows）遇到 `cls >= s_ring_occ[deg]` 嘅像素
//   **唔准寫**——車門／BSM／轉向等實色外環弧正覆喺上面，環一寫就會扯走提示
//   （用家紅線「提示贏」）。舊 §105 做法係「任何弧可見 ⇒ 成條環退回 canvas
//   弄污路徑」，但 canvas 路徑每次整屏重組 ~116 ms ⇒ 充電中開門即睇到卡。
//   遮蔽表令兩者共存：弧啲角度環讓位、其餘角度照舊 60 fps 直寫。
static uint8_t   s_ring_occ[360];
#if HUD_DEBUG_UI   // §106 臨時探針：本幀首 6 個改變像素嘅 (x,y)（commit 前刪）
static uint16_t s_rg_probe[12];
static uint32_t s_rg_probe_n = 0;
#endif
// §106b：canvas 而家係咪由直寫路徑負責（canvas 被 LVGL 隱藏，環靠 composite 複寫）
static bool      s_ring_cv_direct = false;
static uint32_t  s_comp_n = 0;   // §106b 臨時探針：composite 實際執行次數（commit 前刪）

void naviui_attach_ring_direct(const NaviUIRingDirect* api) { s_ring_direct = api; }
bool naviui_charge_ring_animating() { return s_ring_animating; }
void naviui_ring_stat(uint32_t* push_n, uint32_t* push_rows_max, uint32_t* comp_n) {
    *push_n = s_ring_push_n; *push_rows_max = s_ring_push_rows_max;
    if (comp_n) { *comp_n = s_comp_n; s_comp_n = 0; }
    s_ring_push_n = 0; s_ring_push_rows_max = 0;
}

// §106b 撕裂修補（詳見 NaviUI.h 宣告位）：整屏推送之前把 s_ring_buf 複寫入 draw buffer。
//   只在 direct 模式（canvas 喺 LVGL 隱藏緊）生效：呢時 LVGL 唔會畫環，而推送嘅幀
//   又係喺環頭掃過幾十至幾百 ms 之前組好——唔複寫就會用舊環位扯走而家嘅帶（撕裂）。
//   ⚠ 退回 canvas 弄污路徑（提示弧可見／冇直寫口）時**唔准複寫**：嗰陣環由 canvas
//     喺 LVGL z 序入面畫，提示弧要贏過充電環（用家紅線），flat 複寫會反轉呢個次序。
bool naviui_ring_composite_rows(uint16_t* buf, int y_first, int y_last) {
    if (!s_ring_cv_direct || !buf || !s_ring_buf || !s_ring_px) return false;
    if (!s_p_charging_box || lv_obj_has_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN))
        return false;                       // 充電版面唔喺屏：唔准塗改別嘅版面
    s_comp_n++;                             // §106b 臨時探針（commit 前刪）
    // §107：buf 係「行距 466、起點 (0, y_first)」嘅全屏切片（mf 模式 rounder 鎖
    //   全寬後先成立）。s_ring_px 生成時 y 外循環逐行 ⇒ idx 單調升，跟行用
    //   移動閾值就夠，唔使逐像素除法。
    uint32_t row = 0, next_row = 466u;
    for (uint32_t k = 0; k < s_ring_px_n; k++) {
        const uint32_t p = s_ring_px[k];
        const uint32_t idx = p & 0x3FFFFu;
        while (idx >= next_row) { next_row += 466u; row++; }
        if (row < (uint32_t)y_first) continue;
        if (row > (uint32_t)y_last) break;
        // §122：弧遮蔽位唔準複寫——LVGL 呢幀帶住嘅就係實色弧像素，環一蓋就扯走提示。
        if (((p >> 28) & 0xFu) >= s_ring_occ[(p >> 18) & 0x3FFu]) continue;
        buf[(size_t)(row - (uint32_t)y_first) * 466u + (idx - row * 466u)] =
            s_ring_buf[idx];
    }
    return true;
}
bool naviui_ring_composite(uint16_t* buf) { return naviui_ring_composite_rows(buf, 0, 465); }

// §92① 用家分級：>50 綠／21..50 橙／0..20 紅（50 歸橙，見 NaviUI.h 註）。
static lv_color_t charge_ring_color(int soc_pct) {
    if (soc_pct > CHARGE_RING_SOC_GREEN_ABOVE) return lv_color_make(0x00, 0xE6, 0x76);
    if (soc_pct > CHARGE_RING_SOC_RED_ABOVE)   return lv_color_make(255, 149, 10);
    return lv_color_make(255, 30, 56);
}

// §110② 未點亮軌跡食同 tier 暗色版（綠 tier 保留原 0x0B3A27；橙/紅為同明度級別
//   嘅暗橙/暗紅），令彗星漸變終點同色相——以前橙/紅 tier 嘅尾会逐渐撚入暗綠變燭色。
static lv_color_t charge_ring_track_color(int soc_pct) {
    if (soc_pct > CHARGE_RING_SOC_GREEN_ABOVE) return lv_color_make(0x0b, 0x3a, 0x27);
    if (soc_pct > CHARGE_RING_SOC_RED_ABOVE)   return lv_color_make(0x3a, 0x22, 0x08);
    return lv_color_make(0x3a, 0x0d, 0x18);
}

// §112 溫度色帶（用家定案）：>25 柔和紅／18..25 白／<18 冰藍。紅刻意唔食最鮮
//   （屏上 0xFF1E38 級別太刺），冰藍同 0x8A939E 灰同明度級別、頂帶細字先睇得清。
static lv_color_t temp_band_color(int8_t t) {
    if (t > 25) return lv_color_make(0xE8, 0x5C, 0x5C);
    if (t < 18) return lv_color_make(0x6F, 0xB6, 0xFF);
    return lv_color_white();
}

// 產生充電環一幀（§106）：
//   彗星模式（comet）：dist = (head_q4 − deg_q4) mod 1440（1/4°，全環 360°×4）。
//     ⚠ §105 冇取模 ⇒ 頭掃過 12 點鐘 seam 後 dist≤0 全域熄火、帶喺 180° 位
//     剝落（用家實見「去咗 180° 就停、之後全黑淨返軌跡」）；mod 之後帶永久
//     跟頭行循環。
//     dist ∈ [0, TAIL_Q4) ⇒ a = 255·(TAIL−dist)/TAIL（頭全色 → TAIL° 後全軌跡）；
//     dist ≥ TAIL_Q4（帶後、即「掃過清走」位）= 軌跡色。
//   靜態模式：deg < arc_end_q4 即實色分級 SOC 弧，其餘軌跡色。
//   ⚠ §106：未點亮像素寫**軌跡色**（§110② 起隨 tier：暗綠/暗橙/暗紅）而唔係 chroma 黑：軌跡由本 canvas
//     自繪（同 LUT 幾何、完美對齊、外緣 r=232 全入屏），466 框嘅 `s_arc_charging`
//     MAIN（外緣 233 > 屏半徑 232.5）喺 canvas 模式已經 HIDDEN——佢先係「頂部
//     1px 黑線」來源：r∈[232.5,233] 嗰層像素被面板邊裁走，弧頂露出參差切口。
//   寫入 s_ring_buf（真相源：LVGL 下次整屏重組照佢 blit，內容恆一致）；
//   若 fb≠nullptr（直寫路徑）同步鏡入「已推上屏」嘅全屏 draw buffer，並以
//   bbox[4]={x0,y0,x1,y1} 回報本幀真係改變咗嘅像素包圍盒（差圖：fb[idx] ≠ out
//   先算改變）⇒ 呼叫端只推呢個細 rect（§106 用家指令：推變化像素，唔推全行）。
// ⚠ 只准喺 SOC／模式／head 變更時呼叫；呼叫端自己決定 invalidate 定 push_rect。
static void charge_ring_repaint(int soc_pct, bool comet, uint16_t head_q4,
                                uint16_t arc_end_q4, uint16_t* fb,
                                int* bbox, uint32_t* changed_out) {
    if (!s_ring_buf || !s_ring_px) return;
    const lv_color_t tier = charge_ring_color(soc_pct);
    const lv_color_t track = charge_ring_track_color(soc_pct);   // §110② 跟 tier 嘅暗軌跡
    const uint32_t TAIL_Q4 = (uint32_t)CHARGE_RING_TAIL_DEG * 4u;   // 40°×4 = 160
    int x0 = 466, y0 = 466, x1 = -1, y1 = -1;
#if HUD_DEBUG_UI   // §106 臨時探針：改變像素數＋首 6 個樣本座標（commit 前刪）
    uint32_t n_ch = 0;
    const bool sampling = (changed_out != nullptr);
#endif
    for (uint32_t k = 0; k < s_ring_px_n; k++) {
        const uint32_t p = s_ring_px[k];
        const uint32_t deg = (p >> 18) & 0x3FFu;          // §122：bits28..31 係 cls，一定要 mask
        const uint32_t deg_q4 = deg * 4u;
        const uint32_t idx = (p & 0x3FFFFu);
        uint16_t out;
        if (comet) {
            int32_t dist = (int32_t)head_q4 - (int32_t)deg_q4;
            if (dist < 0) dist += 1440;           // §106：環上取模，帶永久跟頭
            uint32_t a = 0u;
            if ((uint32_t)dist < TAIL_Q4)
                a = (uint32_t)(TAIL_Q4 - (uint32_t)dist) * 255u / TAIL_Q4;
            out = (a >= 255u) ? tier.full
                  : (a == 0u) ? track.full
                              : lv_color_mix(tier, track, (lv_opa_t)a).full;
        } else {
            out = (deg_q4 < arc_end_q4) ? tier.full : track.full;
        }
        s_ring_buf[idx] = out;
        // §122：實色弧遮蔽緊呢粒像素 ⇒ s_ring_buf 照寫（canvas 降級路徑要全環真相），
        //   但 fb 鏡像＋bbox 一律唔准郁，否則直寫推送會扯走車門／BSM 提示。
        if (fb && ((p >> 28) & 0xFu) < s_ring_occ[deg] && fb[idx] != out) {
            fb[idx] = out;
            const int x = (int)(idx % 466u);
            const int y = (int)(idx / 466u);
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
#if HUD_DEBUG_UI
            n_ch++;
            if (sampling && s_rg_probe_n < 12u) {
                s_rg_probe[s_rg_probe_n++] = (uint16_t)x;
                s_rg_probe[s_rg_probe_n++] = (uint16_t)y;
            }
#endif
        }
    }
    if (bbox) { bbox[0] = x0; bbox[1] = y0; bbox[2] = x1; bbox[3] = y1; }
#if HUD_DEBUG_UI
    if (changed_out) *changed_out = n_ch;
#endif
}

// 進入「充電版面」嘅唯一判準（主視圖分派同 AP 上移提示共用）：
//  `isChargingPlugged` 冇 TS$ 插槍載體（恆 false），`isChargingNow` 要車主落
//  `~CHG=<byte>:<bit>` 先會郁 ⇒ 未鎖定載體時充電 UI 結構上永遠睇唔到；
//  故另以官方 `BMS_uiChargeStatus` 非零域（1–5）作為「有充電語意」嘅證據讓畫面入場。
//  畫面文字按已證程度分派："CHARGING" 只由 `~CHG` 載體驅動，b37 只承載
//  COMPLETE／STOPPED 呢兩個有同載體實證嘅宣稱。
static inline bool charge_view_active(const TeslaCarStatus& car) {
    return car.isChargingNow || (car.chargeStatusCode >= 1u && car.chargeStatusCode <= 5u);
}

// R 檔主視覺為車速（uni_270 白字 + km/h 標籤）；raw76 冇測距欄位，
//  所以唔再整「REV | n km/h」膠囊——速度已經係主字，「R」由檔位徽章承載。
static lv_obj_t* s_r_reverse_box = nullptr;
static lv_obj_t* s_r_dist_label = nullptr;
static lv_obj_t* s_r_unit_label = nullptr;
static lv_obj_t* s_r_corner_l = nullptr;
static lv_obj_t* s_r_corner_r = nullptr;

// D 檔速度數字「tile 合成 + raw copy」快速路徑
// label 路徑嘅成本：每次 ±1 數字變化 = 一次渲染 + 一次 flush，髒區係 label 新舊雙
//  包圍盒（270px 字下 ≈15–16 萬 px），且 LVGL 對巨型 4bpp 字形逐像素 lv_color_mix；
//  渲染回合越長、無 vsync 的多區推送＝撕裂窗口。
// 對策：把數字繪製從「label 排版＋4bpp 混合」換成——
//  ① CPU 端把字形 mask（flash XIP，lv_font_get_glyph_bitmap）經 16 級 565 LUT
//  合成進 PSRAM strip 緩衝（LUT 值＝lv_color_mix(color,black,n*17)，
//  與 label 繪字在同一個純黑底上逐像素**位元相同**）；
//  ② LVGL 側用 lv_img（LV_IMG_CF_TRUE_COLOR、無遮罩／無變換／OPA COVER）
//  整行 lv_memcpy 進渲染緩衝（lv_draw_sw_img.c TRUE_COLOR 快路徑）；
//  ③ 每次只失效「新舊已繪區聯集」單框。
// 佈局與 label 完全同位：x 累加用 lv_font_get_glyph_width(含 kern class)、
//  置中 off 复刻 label 實際座標（见 speed_tiles_off：(466−w)/2 − (233−ADVMAX)）。
//  任何前提不滿足（kern 越界／字框重疊／PSRAM 配置失敗／三位數／
//  光毯顯現／HOLD／10 以下）→ 回落 label 路徑，「寧缺勿誤」。
static lv_obj_t*        s_speed_img = nullptr;      // strip 影像（預設隱藏）
static lv_img_dsc_t     s_speed_img_dsc;
static uint16_t*        s_speed_strip = nullptr;    // PSRAM：2×ADVMAX × LH 的 565 緩衝
static lv_coord_t       s_tile_advmax = 0;          // 全數字對中最大 advance
static lv_coord_t       s_tile_lh = 0;              // line box 高度（取 uni_270 嘅 line_height）
static lv_font_glyph_dsc_t s_tile_g[10];            // 各數字盒框（與 label 同值）
static uint16_t         s_tile_lut[16];             // 4bpp alpha→565（黑底快值，白字）
static lv_color_t       s_tile_fg;                  // 前景白（重疊像素要用 lv_color_mix 對既有 dst 混合）
static bool             s_tiles_ready = false;
static bool             s_speed_img_mode = false;   // 目前由 tile 路徑負責繪字
static char             s_tile_txt[4] = "";         // strip 現況字串
static lv_coord_t       s_tile_used_x1 = 0, s_tile_used_x2 = -1;  // strip 本地已繪區

// 依 label 同款位元運算，把一個數字（4bpp 位元流 mask）合成進 strip
static void speed_tiles_compose_digit(char d, lv_coord_t x0)
{
    const int digit = d - '0';
    const lv_font_glyph_dsc_t* g = &s_tile_g[digit];
    const lv_coord_t stride = s_tile_advmax * 2;
    const uint8_t* map = lv_font_get_glyph_bitmap(&lv_font_uni_280, (uint32_t)('0' + digit));
    if (map == nullptr) return;
    const lv_coord_t gx = x0 + g->ofs_x;
    const lv_coord_t gy = (s_tile_lh - lv_font_uni_280.base_line) - g->box_h - g->ofs_y;
    const uint32_t width_bit = (uint32_t)g->box_w * 4u;   // 4bpp，行不位元對齊
    const uint16_t* lut = s_tile_lut;
    for (int32_t y = 0; y < g->box_h; y++) {
        lv_coord_t py = gy + y;
        if (py < 0 || py >= s_tile_lh) continue;
        uint32_t rowbit = (uint32_t)y * width_bit;
        const uint8_t* bytep = map + (rowbit >> 3);
        const uint32_t bofs = rowbit & 7u;
        uint16_t* dst = s_speed_strip + (size_t)py * stride;
        for (int32_t x = 0; x < g->box_w; x++) {
            uint32_t bit = bofs + (uint32_t)x * 4u;
            uint8_t byte = bytep[bit >> 3];
            uint8_t nib = (bit & 7u) ? (uint8_t)(byte & 0x0Fu) : (uint8_t)(byte >> 4);
            if (nib == 0) continue;                        // 透明＝保留底層（與 LVGL 跳過行為一致）
            lv_coord_t px = gx + x;
            if (px < 0 || px >= stride) continue;
            // 黑底（多數像素）走預換算 LUT；兩字框重疊處（非等寬數字的 kern／
            // 側邊距）必須與 LVGL 同式：lv_color_mix(color,dst,n*17)
            if (dst[px] == 0) dst[px] = lut[nib];
            else {
                lv_color_t dd; dd.full = dst[px];
                dst[px] = lv_color_mix(s_tile_fg, dd, (uint8_t)(nib * 17)).full;
            }
        }
    }
}

// 前置驗證全過才啟用；任何一項不過＝s_tiles_ready 保持 false（走 label）
//  label 置中數學（复刻用）：obj.x1 = (466 − w)/2（lv_obj center layout，向下取整），
//  影像 x1_img = (466 − stride)/2 = 233 − ADVMAX ⇒ off = (466 − w)/2 − (233 − ADVMAX)。
static inline lv_coord_t speed_tiles_off(lv_coord_t w)
{
    return (466 - w) / 2 - (233 - s_tile_advmax);
}

#define TILES_DISABLE(reason) do { \
    Serial.printf("[TILES] \u00a762c DISABLED (%s) \u2192 label path\n", reason); \
    s_tiles_ready = false; return; } while (0)

static void speed_tiles_init(void)
{
    const lv_font_t* f = &lv_font_uni_280;
    s_tile_lh = f->line_height;
    lv_coord_t adv_solo[10];
    for (int i = 0; i < 10; i++) {
        if (!lv_font_get_glyph_dsc(f, &s_tile_g[i], (uint32_t)('0' + i), 0)) TILES_DISABLE("glyph dsc");
        if (s_tile_g[i].box_w <= 0 || s_tile_g[i].box_h <= 0) TILES_DISABLE("empty box");
        if (s_tile_g[i].bpp != 4) TILES_DISABLE("bpp!=4");    // 只認 4bpp 位元流解碼
        adv_solo[i] = lv_font_get_glyph_width(f, (uint32_t)('0' + i), 0);
        if (adv_solo[i] > s_tile_advmax) s_tile_advmax = adv_solo[i];
    }
    if (s_tile_advmax <= 0 || s_tile_advmax * 2 >= 466) TILES_DISABLE("strip>466");
    // 全部 100 個數字對：advance（含 kern）不得超過 ADVMAX，否則 strip 要預留更寬
    for (int a = 0; a < 10; a++)
        for (int b = 0; b < 10; b++) {
            lv_coord_t w0 = lv_font_get_glyph_width(f, (uint32_t)('0' + a), (uint32_t)('0' + b));
            if (w0 > s_tile_advmax) {
                s_tile_advmax = w0;                        // 擴大至最寬 pair
                if (s_tile_advmax * 2 >= 466) TILES_DISABLE("pair adv>233");
            }
        }
    // LUT：與 label 在純黑底逐像素 lv_color_mix(color,black,n*17)完全同式
    s_tile_fg = lv_color_white();
    for (int n = 0; n < 16; n++)
        s_tile_lut[n] = lv_color_mix(s_tile_fg, lv_color_black(), (uint8_t)(n * 17)).full;
    // 幾何驗證：每個 pair simulate label 佈局，檢查兩字框都在 strip 界內。
    // Montserrat 數字非等寬，相鄰字框可重疊（例：11）——這**不是**拒絕條件：
    //  LVGL label 本来就是 a→b 依序把 mask 混合進同一畫布（a 的像素在 b 的
    //  透明處保留、不透明處被覆蓋），本模組同序合成 ⇒ 重疊仍逐像素等價。
    const lv_coord_t stride = s_tile_advmax * 2;
    for (int a = 0; a < 10; a++)
        for (int b = 0; b < 10; b++) {
            lv_coord_t w_a = lv_font_get_glyph_width(f, (uint32_t)('0' + a), (uint32_t)('0' + b));
            lv_coord_t w_b = lv_font_get_glyph_width(f, (uint32_t)('0' + b), 0);
            lv_coord_t off = speed_tiles_off(w_a + w_b);
            lv_coord_t xa = off, xb = off + w_a;
            const lv_font_glyph_dsc_t* ga = &s_tile_g[a];
            const lv_font_glyph_dsc_t* gb = &s_tile_g[b];
            if (off < 0 || xa + ga->ofs_x < 0 || xa + ga->ofs_x + ga->box_w > stride) TILES_DISABLE("h-bound a");
            if (xb + gb->ofs_x < 0 || xb + gb->ofs_x + gb->box_w > stride) TILES_DISABLE("h-bound b");
            // 垂直界內
            lv_coord_t ya = (s_tile_lh - f->base_line) - ga->box_h - ga->ofs_y;
            lv_coord_t yb = (s_tile_lh - f->base_line) - gb->box_h - gb->ofs_y;
            if (ya < 0 || ya + ga->box_h > s_tile_lh) TILES_DISABLE("v-bound a");
            if (yb < 0 || yb + gb->box_h > s_tile_lh) TILES_DISABLE("v-bound b");
        }
    size_t bytes = (size_t)stride * s_tile_lh * sizeof(uint16_t);
    s_speed_strip = (uint16_t*)heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_speed_strip == nullptr) TILES_DISABLE("psram alloc");
    memset(s_speed_strip, 0, bytes);
    s_speed_img = lv_img_create(s_speed_box);
    // 黑底改为 chroma-key 透明（key=純黑，見 lv_conf.h），消除對指揮燈弧
    //  末端（x≈32..60／406..434）與 accel/regen 底色漸層的遮擋；label 路徑本來
    //  就無黑底，此舉令 tile 路徑與其在任何底色下逐像素一致。
    s_speed_img_dsc.header.cf = LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED;
    s_speed_img_dsc.header.w = (uint32_t)stride;
    s_speed_img_dsc.header.h = (uint32_t)s_tile_lh;
    s_speed_img_dsc.data_size = (uint32_t)bytes;
    s_speed_img_dsc.data = (const uint8_t*)s_speed_strip;
    lv_img_set_src(s_speed_img, &s_speed_img_dsc);   // auto-size＝header 尺寸（同下 set_size）
    lv_obj_set_size(s_speed_img, stride, s_tile_lh);
    lv_obj_align(s_speed_img, LV_ALIGN_CENTER, 0, -7);      // 與 s_speed_label 完全同框
    lv_obj_add_flag(s_speed_img, LV_OBJ_FLAG_HIDDEN);
    s_tiles_ready = true;
    Serial.printf("[TILES] \u00a762c ENABLED advmax=%d lh=%d strip=%dx%d (%u KB PSRAM)\n",
                  (int)s_tile_advmax, (int)s_tile_lh, (int)stride, (int)s_tile_lh,
                  (unsigned)(bytes / 1024));
}

// 數字有變才合成＋失效；與 s_speed_roll 共用 節奏
static void speed_tiles_render(int shown)
{
    if (!s_tiles_ready || shown < 10 || shown > 99) return;
    char buf[4];
    lv_snprintf(buf, sizeof(buf), "%d", shown);
    if (strcmp(buf, s_tile_txt) == 0) return;                     // 零寫入零失效
    const lv_coord_t stride = s_tile_advmax * 2;
    const lv_font_t* f = &lv_font_uni_280;
    lv_coord_t w_a = lv_font_get_glyph_width(f, (uint32_t)buf[0], (uint32_t)buf[1]);
    lv_coord_t w_b = lv_font_get_glyph_width(f, (uint32_t)buf[1], 0);
    lv_coord_t off = speed_tiles_off(w_a + w_b);
    // 實際像素界（含字框突出與重疊）：清理／失效一律按這個範圍
    const lv_font_glyph_dsc_t* ga = &s_tile_g[buf[0] - '0'];
    const lv_font_glyph_dsc_t* gb = &s_tile_g[buf[1] - '0'];
    lv_coord_t xa = off, xb = off + w_a;
    lv_coord_t r1 = LV_MIN(xa + ga->ofs_x, xb + gb->ofs_x);
    lv_coord_t r2 = LV_MAX(xa + ga->ofs_x + ga->box_w - 1, xb + gb->ofs_x + gb->box_w - 1);
    // 清掉「舊已繪區 ∪ 新將繪區」，其餘 strip 像素不動
    lv_coord_t c1 = LV_MIN(s_tile_used_x1, r1);
    lv_coord_t c2 = LV_MAX(s_tile_used_x2, r2);
    if (c1 < 0) c1 = 0;
    if (c2 >= stride) c2 = stride - 1;
    for (lv_coord_t y = 0; y < s_tile_lh; y++)
        memset(&s_speed_strip[(size_t)y * stride + c1], 0, sizeof(uint16_t) * (size_t)(c2 - c1 + 1));
    speed_tiles_compose_digit(buf[0], off);           // a→b 同 LVGL 順序（重疊處後者覆蓋）
    speed_tiles_compose_digit(buf[1], off + w_a);
    // 單框失效（新舊聯集、整 line box 高）
    lv_area_t oc; lv_obj_get_coords(s_speed_img, &oc);
    lv_area_t a;
    a.x1 = oc.x1 + c1; a.x2 = oc.x1 + c2;
    a.y1 = oc.y1;      a.y2 = oc.y1 + s_tile_lh - 1;
    lv_obj_invalidate_area(s_speed_img, &a);
    strcpy(s_tile_txt, buf);
    s_tile_used_x1 = r1; s_tile_used_x2 = r2;
}

// 羅盤方位三角形指示器繪製回調
// 繪製一個指向車輛朝向的三角形（§136 黃色，無邊框）
static void heading_triangle_draw_cb(lv_event_t* e)
{
    lv_obj_t* obj = lv_event_get_target(e);
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    if (!draw_ctx || !obj) return;

    lv_draw_rect_dsc_t tri_dsc;
    lv_draw_rect_dsc_init(&tri_dsc);
    // §116②：舊 #FF3030 同 BSM／AEB／車門紅弧／煞車環五種紅搶同一語義，
    //  用家「唔係警示，唔准睇成撞車提示」⇒ 改科技冰藍。
    // §136 用家落令「羅盤改為黃色」⇒ 冰藍退位。黃嘅選值有兩條限制：
    //  ① 唔准引入第三種黃——倉底琥珀家族已佔住 255,165,0（BSM L1／車門弧／轉向燈），
    //     再開一個 0xFFxx 級別嘅新黃會令三個黃喺 AMOLED 上分唔清；
    //  ② 復用倉底唯一嘅純黃 255,220,0（同 §121 交通燈閃黃同一份 RGB），
    //     語義靠「位置（圓幕邊緣）＋形狀（實心小三角）＋恆亮唔閃」同交通燈分開。
    tri_dsc.bg_color = lv_color_make(255, 220, 0);
    tri_dsc.bg_opa = LV_OPA_COVER;
    tri_dsc.border_width = 0;

    // 獲取當前 heading 值（從 user_data）
    uint16_t heading = (uint16_t)(uintptr_t)lv_obj_get_user_data(obj);

    // 取得物件在螢幕上的絕對位置
    lv_area_t obj_area;
    lv_obj_get_coords(obj, &obj_area);
    lv_coord_t obj_cx = obj_area.x1 + lv_obj_get_width(obj) / 2;
    lv_coord_t obj_cy = obj_area.y1 + lv_obj_get_height(obj) / 2;

    // 計算三角形頂點（指向 heading 方向）
    // §117⑦ 實車取證：舊口徑（0=上、90=右）左右反轉 ⇒ raw76 vehicleHeading 係
    //  **逆時針**（90=西／左）。鏡像做法：角度取負（sin(−h)=−sin h、cos(−h)=cos h）
    //  ⇒ 只翻 x、y 唔郁，頂點同兩翼一次過跟。
    float angle_rad = -(float)heading * 3.14159265f / 180.0f;

    // 三角形尺寸：高度 20px，底邊 16px
    const float tri_h = 20.0f;
    const float tri_base = 16.0f;

    // 三個頂點（相對於物件中心，然後旋轉）
    // 頂點（指向 heading 方向）
    float tip_x = obj_cx + tri_h * 0.5f * sinf(angle_rad);
    float tip_y = obj_cy - tri_h * 0.5f * cosf(angle_rad);
    // 左下角（頂點角度 - 120°）
    float angle_left = angle_rad - 2.0944f;  // 2π/3 ≈ 120°
    float left_x = obj_cx + tri_base * 0.5f * sinf(angle_left);
    float left_y = obj_cy - tri_base * 0.5f * cosf(angle_left);
    // 右下角（頂點角度 + 120°）
    float angle_right = angle_rad + 2.0944f;
    float right_x = obj_cx + tri_base * 0.5f * sinf(angle_right);
    float right_y = obj_cy - tri_base * 0.5f * cosf(angle_right);

    lv_point_t tri_points[3];
    tri_points[0].x = (lv_coord_t)tip_x;
    tri_points[0].y = (lv_coord_t)tip_y;
    tri_points[1].x = (lv_coord_t)left_x;
    tri_points[1].y = (lv_coord_t)left_y;
    tri_points[2].x = (lv_coord_t)right_x;
    tri_points[2].y = (lv_coord_t)right_y;

    lv_draw_polygon(draw_ctx, &tri_dsc, tri_points, 3);
}

// ============================================================================
// §S3 D 檔 G 值球：靜態靶心（兩圈＋十字）自繪
// ----------------------------------------------------------------------------
// 口徑：Sport Chrono 嗰種「圓形靶心＋一個跟 G 向量跑嘅點」——1.0 G 外圈／0.5 G 內圈
//   係**純刻度**，唔係數據；點先係動態（update 段算，寫入閘見嗰度）。
// 效能：全部圖元喺一個 72×72 物件嘅 DRAW_MAIN 一次畫完 ⇒ 失效面積恆 72×72，
//   唔碰 466 級物件／唔開 lv_arc／唔食 lv_anim（§94 黑名單＋§143 #8 白名單口徑）。
//   球體只喺閘門成立時先 visible，閒時整粒 HIDDEN ⇒ 零繪製成本。
// ============================================================================
static void gmeter_draw_cb(lv_event_t* e)
{
    lv_obj_t* obj = lv_event_get_target(e);
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    if (!draw_ctx || !obj) return;

    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const lv_coord_t cx = a.x1 + lv_area_get_width(&a) / 2;
    const lv_coord_t cy = a.y1 + lv_area_get_height(&a) / 2;

    // 1. 碟面：AMOLED 嘅「黑」係唔發光，純黑底圓形睇唔到邊 ⇒ 用低亮度深灰＋半透明，
    //    令佢睇落係「壓喺 pedal 漸層上面嘅一片玻璃」而唔係一塊新面板。
    lv_draw_rect_dsc_t disc;
    lv_draw_rect_dsc_init(&disc);
    disc.bg_color = lv_color_make(12, 14, 18);
    disc.bg_opa = LV_OPA_60;
    disc.radius = LV_RADIUS_CIRCLE;
    disc.border_width = 0;
    lv_draw_rect(draw_ctx, &disc, &a);

    // 2. 1.0 G 外圈（實線）＋ 0.5 G 內圈（更暗）：邊框圈＝bg 透明＋border。
    lv_draw_rect_dsc_t ring;
    lv_draw_rect_dsc_init(&ring);
    ring.bg_opa = LV_OPA_TRANSP;
    ring.radius = LV_RADIUS_CIRCLE;
    ring.border_width = 1;
    ring.border_opa = LV_OPA_70;
    ring.border_color = lv_color_make(90, 98, 110);
    const lv_coord_t r100 = (GM_BOX_SIZE - 1) / 2;          // 35 ⇒ 圈外緣貼住盒緣
    lv_area_t o100 = { (lv_coord_t)(cx - r100), (lv_coord_t)(cy - r100),
                       (lv_coord_t)(cx + r100), (lv_coord_t)(cy + r100) };
    lv_draw_rect(draw_ctx, &ring, &o100);

    const lv_coord_t r050 = (lv_coord_t)GM_RING_PX / 2;     // 14 ⇒ 0.5 G ↔ GM_RING_PX px
    ring.border_opa = LV_OPA_40;
    lv_area_t o050 = { (lv_coord_t)(cx - r050), (lv_coord_t)(cy - r050),
                       (lv_coord_t)(cx + r050), (lv_coord_t)(cy + r050) };
    lv_draw_rect(draw_ctx, &ring, &o050);

    // 3. 十字準線：只畫到圈內（30 px），唔准出盒 ⇒ DRAW_MAIN 被 clip 都唔會截短。
    lv_draw_line_dsc_t cross;
    lv_draw_line_dsc_init(&cross);
    cross.width = 1;
    cross.color = lv_color_make(70, 78, 90);
    cross.opa = LV_OPA_50;
    const lv_point_t h1 = { (lv_coord_t)(cx - 30), cy }, h2 = { (lv_coord_t)(cx + 30), cy };
    const lv_point_t v1 = { cx, (lv_coord_t)(cy - 30) }, v2 = { cx, (lv_coord_t)(cy + 30) };
    lv_draw_line(draw_ctx, &cross, &h1, &h2);
    lv_draw_line(draw_ctx, &cross, &v1, &v2);
}

#if HUD_NAV_ANCS
// ============================================================================
// §S5 P 檔黑膠：碟面＋溝紋＋圓標（一次 DRAW_MAIN 畫完）
// ----------------------------------------------------------------------------
// 口徑：呢粒物件係**純靜態**——每次失效只可能嚟自顯隱邊沿（換歌唔會重畫碟面，
//   進度同文字各由自己嗰幾粒小物件承載）。所以本函式零數據依賴。
// 效能：136×136 固定面積（唔開 canvas、唔逐幀 raster）；AMOLED 嘅黑＝唔發光，
//   故碟面用低亮度深灰＋溝紋暗環，靠反差睇到邊，唔再畫一圈亮邊。
// ============================================================================
static void vinyl_draw_cb(lv_event_t* e)
{
    lv_obj_t* obj = lv_event_get_target(e);
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    if (!draw_ctx || !obj) return;

    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const lv_coord_t cx = a.x1 + lv_area_get_width(&a) / 2;
    const lv_coord_t cy = a.y1 + lv_area_get_height(&a) / 2;

    // 1. 碟面
    lv_draw_rect_dsc_t disc;
    lv_draw_rect_dsc_init(&disc);
    disc.bg_color = lv_color_make(10, 11, 14);
    disc.bg_opa = LV_OPA_COVER;
    disc.radius = LV_RADIUS_CIRCLE;
    disc.border_width = 0;
    lv_draw_rect(draw_ctx, &disc, &a);

    // 2. 溝紋：三條同圓心暗環（border 圈＝bg 透明）。呢啲係「係一張唱片」嘅
    //    視覺證據，唔係數據 ⇒ 永遠唔會因為數據而重新無效。
    lv_draw_rect_dsc_t groove;
    lv_draw_rect_dsc_init(&groove);
    groove.bg_opa = LV_OPA_TRANSP;
    groove.radius = LV_RADIUS_CIRCLE;
    groove.border_width = 1;
    groove.border_color = lv_color_make(30, 33, 40);
    groove.border_opa = LV_OPA_COVER;
    static const lv_coord_t kGrooveDia[3] = { 116, 96, 76 };
    for (int i = 0; i < 3; ++i) {
        const lv_coord_t r = kGrooveDia[i] / 2;
        lv_area_t g = { (lv_coord_t)(cx - r), (lv_coord_t)(cy - r),
                        (lv_coord_t)(cx + r), (lv_coord_t)(cy + r) };
        lv_draw_rect(draw_ctx, &groove, &g);
    }

    // 3. 圓標（r=26 區）：唱片標籤位——**唔放字**（52 px 放唔到歌名，理由見
    //    NaviUI.h §S5；文字喺盤底兩行）。顏色用 §121 純黃，同 BSM 琥珀分清。
    lv_draw_rect_dsc_t lab;
    lv_draw_rect_dsc_init(&lab);
    lab.bg_color = lv_color_make(255, 220, 0);
    lab.bg_opa = LV_OPA_20;
    lab.radius = LV_RADIUS_CIRCLE;
    lab.border_width = 1;
    lab.border_color = lv_color_make(255, 220, 0);
    lab.border_opa = LV_OPA_60;
    const lv_coord_t lr = 26;
    lv_area_t la = { (lv_coord_t)(cx - lr), (lv_coord_t)(cy - lr),
                     (lv_coord_t)(cx + lr), (lv_coord_t)(cy + lr) };
    lv_draw_rect(draw_ctx, &lab, &la);

    // 4. 中心孔：黑點（圓幕上睇落先似真嘅一轉盤）
    lv_draw_rect_dsc_t hole;
    lv_draw_rect_dsc_init(&hole);
    hole.bg_color = lv_color_black();
    hole.bg_opa = LV_OPA_COVER;
    hole.radius = LV_RADIUS_CIRCLE;
    hole.border_width = 0;
    lv_area_t ha = { (lv_coord_t)(cx - 3), (lv_coord_t)(cy - 3),
                     (lv_coord_t)(cx + 3), (lv_coord_t)(cy + 3) };
    lv_draw_rect(draw_ctx, &hole, &ha);
}

// §S6 卡內一行寫入：冇內容 ⇒ HIDDEN（唔准留空字串喺度佔失效面積）。
// ⚠ 呢度必須自己閂 add_flag：LVGL 8 嘅 `lv_obj_add_flag` 對 HIDDEN **冇變更偵測**
//   （佢每次都要 `lv_obj_mark_layout_as_dirty`＋invalidate），每幀照加即逐幀重繪。
static void brief_put_line(lv_obj_t* lbl, const char* txt) {
    const bool has = (txt != nullptr && txt[0] != '\0');
    navi_label_set_text(lbl, has ? txt : "");
    if (has) {
        navi_show(lbl);
    } else if (!lv_obj_has_flag(lbl, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(lbl, LV_OBJ_FLAG_HIDDEN);
    }
}
#endif  // HUD_NAV_ANCS

// ============================================================================
// §140 R 檔左右角標：實心三角（取代「◀／▶」文字）
// ----------------------------------------------------------------------------
// 根因（用家 R 檔相片「左右有兩個方型」）：`lv_label` 嗰兩粒字形 U+25C0／U+25B6
//   根本唔喺 montserrat_22 嘅覆蓋範圍內——font 檔頭 `-r 0x20-0x7F,0xB0,0x2022`
//   ＋一列 FontAwesome5 符號碼，U+25C0/25B6 兩樣冇。LVGL 對缺字嘅行為唔係「唔畫」
//   而係 `LV_USE_FONT_PLACEHOLDER`（src/lv_conf.h 冇寫 ⇒ lv_conf_internal.h:1260
//   默認 1）→ 用**文字色**畫一粒 1px 邊框空心方（lv_draw_sw_letter.c:108-122），
//   尺寸取 font 嘅 box_w×box_h ⇒ 畫面就係琥珀空心長方。
// 依據：模擬器早一輪已記錄同一事實並自行改畫實心三角（`drive.ts` §115④ 段
//   「vendored ms22 冇呢兩粒 glyph ⇒ 以等價實心三角近似」）⇒ 三角先係本來的
//   設計意圖，本批係把固件對返過嚟，唔係改設計。
// 口徑：20×22 實心三角、尖端朝外、琥珀 255,149,0（原 label 色）、垂直置中 y=233；
//   盒 21×23 貼 LEFT_MID(25,0)／RIGHT_MID(−25,0) ⇒ 左盒 x 25..45、右盒 x 420..440。
//   ⚠ 盒尺寸唔可以再縮：DRAW_MAIN 會被 clip 到物件座標，三角必須完全喺盒內。
// ============================================================================
static void r_corner_arrow_draw_cb(lv_event_t* e)
{
    lv_obj_t* obj = lv_event_get_target(e);
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    if (!draw_ctx || !obj) return;

    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    const lv_coord_t cy = a.y1 + (lv_area_get_height(&a) - 1) / 2;
    const bool point_left = ((lv_coord_t)(uintptr_t)lv_obj_get_user_data(obj)) == 0;
    const lv_coord_t tip_x  = point_left ? a.x1 + 3  : a.x2 - 3;
    const lv_coord_t base_x = point_left ? a.x2      : a.x1;

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = lv_color_make(255, 149, 0);
    dsc.bg_opa = LV_OPA_COVER;
    dsc.border_width = 0;

    lv_point_t pts[3] = {
        { tip_x,  cy },
        { base_x, (lv_coord_t)(cy - 11) },
        { base_x, (lv_coord_t)(cy + 11) },
    };
    lv_draw_polygon(draw_ctx, &dsc, pts, 3);
}

// ⚠ 本檔嘅 `create_r_corner_arrow()` 排喺 `make_clean_box()` 之後（LVGL 盒工具段）

// 交還給 label（N 檔「N」字／P／R／條件不满足時；只在 tile 模式是真的工作）
static void speed_tiles_release(void)
{
    if (!s_speed_img_mode) return;
    s_speed_img_mode = false;
    lv_obj_add_flag(s_speed_img, LV_OBJ_FLAG_HIDDEN);
    navi_show(s_speed_label);
    // label 在 tile 模式期間仍持續被「讀回比較才寫」餵新值；这里補一次
    // 無條件失效作為保險（隱藏期間 LVGL 跳過失效，重新顯示不保證帶髒區）。
    lv_obj_invalidate(s_speed_label);
}

// 羅盤方位小三角指示器（D 檔專屬，§136 黃色）
// 歷史註記：早期用「方塊代替三角形」做位置驗證，而家畫嘅係真三角形（見 draw cb）。
static void heading_update_position(lv_obj_t* obj, uint16_t heading)
{
    // 儲存 heading 值到 user_data，俾 draw callback 讀取
    lv_obj_set_user_data(obj, (void*)(uintptr_t)heading);
    
    // 計算位置（三角形中心貼螢幕邊緣）
    // 螢幕直徑 466px，中心 (233,233)，邊緣 233px
    // 物件 40x40，中心需距螢幕中心 233-20=213px 先至貼邊
    const lv_coord_t screen_cx = 233;
    const lv_coord_t screen_cy = 233;
    const lv_coord_t radius = 213;  // 三角形中心貼螢幕邊緣
    const lv_coord_t obj_size = 40;
    
    float angle_rad = -(float)heading * 3.14159265f / 180.0f;  // §117⑦ 逆時針口徑（同 draw cb 同步）
    lv_coord_t cx = screen_cx + (lv_coord_t)(radius * sinf(angle_rad));
    lv_coord_t cy = screen_cy - (lv_coord_t)(radius * cosf(angle_rad));

    // §119：改經 navi_set_pos（讀回 x/y 先寫）。呼叫端已喺 heading 邊沿先入呢度，
    //  而 lv_obj_set_pos 本身會 invalidate 新舊位置 ⇒ 舊版「set_pos＋無條件再
    //  invalidate」嘅強制多寫一筆可以撤走（繞過 helper 嘅口徑不一致亦就此收斂）。
    navi_set_pos(obj, cx - obj_size / 2, cy - obj_size / 2);
}

// FSD 3D 立體引導軌跡系統 (半透明梯形光毯 + 兩側霓虹光軌 + 5道橫向距離標尺)
// §130（用家直令）：20→12——清場 A/B 證明瓶頸係全寬 push（~145 ms）唔係 blit。
//   ⚠ 枱架收數（2026-10-13 兩輪）：quad 9–10 ms **冇落**——`fsd_cv_poly_wo` 成本
//   綁總 fill 面積唔綁段數（12 段每段 bbox 變大，總像素不變）；12 保留屬行為／
//   視覺口徑（每段 1/12 弧長，55° 滿舵段距 ~4.6°，過渡仍連貫），唔好再當性能彈藥。
//   依賴核查：邊線/標尺/opa 渐变全部食 (FSD_SAMPLES-1) 比例式自適應；標尺硬編碼
//   索引已改公式（見 cross_idx）；箭嘴回溯由 idx=FSD_SAMPLES 倒走 ⇒ 自動跟 12。
#define FSD_SAMPLES 12

// §132 方案 A：實用滿舵角——而家**只做曲線分母（斜率）**，唔再兼做 clamp（§138 拆開）。
//  ⚠ 插值目標空間同幾何空間必須同寬 ⇒ 呼叫端照 `FSD_STEER_CEIL_DEG` clamp 先比較／插值
//     （見 update 裡 raw_angle 嗰兩行）；目標空間窄過幾何空間 ⇒ 司機喺 300° 回舵到 250°
//     時 anim 要由 300 行返落過閘先有幾何變化 ⇒ 回程頭 1–2 幀（~1 s）光毯「冇郁」。
//     §132 舊版把兩處都釘喺 260 ⇒ 260..355 成死區（用家實測回報），§138 拆做：260 俾斜率、
//     360 俾範圍。
#define FSD_PRACTICAL_LOCK_DEG 260.0f
// §138：訊號衛生閘＝實測 lock-to-lock 全行程 ±360°。佢**唔參與彎度計算**（斜率照食
//   FSD_PRACTICAL_LOCK_DEG），只防 corrupt／超程舵角把光毯彎到反轉（90° 以上開始倒卷）。
#define FSD_STEER_CEIL_DEG 360.0f
static lv_point_t s_fsd_pts_c[FSD_SAMPLES + 1];
static lv_point_t s_fsd_pts_l[FSD_SAMPLES + 1];
static lv_point_t s_fsd_pts_r[FSD_SAMPLES + 1];
static lv_point_t s_fsd_cross_pts[5][2];
// 尾部箭嘴錨點（一層加大 V 形）。
//  [0]=頂、[1]/[2]=兩翼（單層加大翼長＋張角）。
//  喺 `updateFsdGeometry` 一併算好（每次幾何變更先算），繪製端只讀 3 個點 ⇒
//  每幀零三角函數；圓幕裁剪嘅回溯都放喺度，唔喺 draw cb 度逐幀搜索。
static lv_point_t s_fsd_arrow[3];
static bool       s_fsd_arrow_valid = false;

static lv_obj_t* s_fsd_carpet = nullptr;   // 承體：canvas（優）或 466×466 box＋DRAW_MAIN cb（PSRAM 不足降級）
// canvas 模式緩衝：466×466 × (RGB565+u8 alpha) ＝ 651,468 B（PSRAM）
#define FSD_CV_BYTES ((size_t)466 * 466 * 3u)
static uint8_t* s_fsd_cbuf = nullptr;     // nullptr ⇒ 走舊 DRAW_MAIN cb
static bool s_fsd_is_r = false;
// P2:光毯淡入淡出 — 0..255 積分變數，切換時 ±步進而非硬切 hidden 旗標
static uint8_t s_fsd_opa = 0;
// 幾何已重算、需重繪（舵角變更但透明度已滿時，仍須 invalidate 才看得到新軌跡）
static bool s_fsd_geom_dirty = false;
// 光毯幾何上次重算的時間（節流用；0 = 尚未重算過）
static uint32_t s_fsd_last_upd_ms = 0;
// 上一幀已失效的光毯條帶（新舊取聯集，否則舊條帶會留殘影）
static lv_area_t s_fsd_dirty_prev = {0, 0, -1, -1};
// §99-B 取數：本幀光毯幾何外接矩形（含 6 px 餘裕、已 clamp 落面板；x2<x1 ＝ 尚未算過）。
//   用家喺邊度決定「canvas 由 466×466 收到幾多」——呢度係唯一口徑來源，唔准另起爐灶。
static lv_area_t s_fsd_geom_bb = {0, 0, -1, -1};
#if HUD_DEBUG_UI
// 2 s 診斷窗口內見過嘅最壞聯集（讀出後清零）；收細尺寸要按最壞情况，唔係按一幀。
static lv_area_t s_fsd_geom_bbwin = {0, 0, -1, -1};
#endif
// 自適應節拍的目前值（300/600/1200 ms）：量測面要同讀呢個數，先至分得出
//  「數字慢係因為本幀畀光毯重繪塞死」定「係滾動器追得慢」，故由 function-local
//  升到檔層。BASE/MAX 一齊升檔層：留返 function-local const 就要再抄一次初值，
//  係「改一處忘一處」嘅漂移源頭。
// 「節拍目標」同「退避門檻」必須分開：同一個數（300）會令真正轉舵嗰段 300 ms 先補
//  一格彎度；150 ms 先係渲染鏈負擔得起嘅節奏（光毯靜態幀 60–85 ms、變更幀 143–227 ms）。
//  · FSD_MIN_UPDATE_MS_BASE = 45 ⇒ §108 解鎖 ~22 fps（Step 1 局部清零後渲染快咗）。
//  · FSD_BACKOFF_GAP_MS = 300  ⇒ 退避門檻唔准低於光毯幾何幀本身嘅地板成本
//  （~245 ms），否則「畫緊光毯」會被誤判成渲染鏈塞死、cad 釘死 600/1200；
//  即係話退避照舊要真·塞死先觸發。
//  ⚠ 呢個拆分只解決「跟手度」；R 檔嘅**卡**要靠舵角噪音閘（停等零重繪）。
//  §124：BASE／MAX 升做 NVS 設定（預設 45／1200，使用點照經本檔名引用）；
//  FSD_BACKOFF_GAP_MS **刻意唔收進 config**——300 係「光毯幾何幀地板成本（~245 ms）」
//  嘅量測結論，門檻一低於地板成本就會重現「cad 釘死 600/1200」呢個循環（§108）。
#define FSD_MIN_UPDATE_MS_BASE hudCfgFsdMinUpdateMs()   // 預設 45
#define FSD_MIN_UPDATE_MS_MAX  hudCfgFsdMaxUpdateMs()   // 預設 1200
static const uint32_t FSD_BACKOFF_GAP_MS     = 300;
// 初值 0 即：第一帧 update() 行 `fsd_fresh_entry` 分支 ⇒ 立刻由 BASE（已讀 NVS）覆寫。
//   唔准喺度抄一次 45：兩處寫同一個數就係 §108 話嘅「改一處忘一處」漂移源。
static uint32_t s_fsd_min_update_ms = 0;

// ============================================================================
// §128 共用底層：最小保持閃爍狀態機（blink_hold_step）＋ 全域幀預算閘（gov_*）
// ----------------------------------------------------------------------------
// 為咩唔留 `(now/period)%2`／`elapsed%cycle` 呢類**牆鐘相位推算**：取樣格係
//   16 ms tick，但實測幀距 143–300 ms（光毯靜態幀 60–85、幾何幀 143–227）。
//   幀距接近 2× 半週期時每次取樣都跌落同一個相位 ⇒ **暗拍整段消失**
//   （急警告變成长亮）；就算冇撞 aliasing，翻相時刻亦比真成幀時刻最遲慢一幀
//   ⇒ 亮／暗時長不對稱。§127 Exp-B 已將 AP 環改呢個口徑，本檔將同一口徑推廣去
//   其餘六個牆鐘取模閃爍（使用點各自註明）。
// 成本紀律：新口徑「淨係當真翻咗先重錨」⇒ 翻相頻率結構上 **≤** 舊版，
//   所以 466×466 物件「禁止逐幀動畫」（§7 紅線 2）唔會因為呢個改動多食一次失效。
// ============================================================================
struct BlinkHold {
    uint32_t period_ms = 0;   // 而家食緊嘅半週期（0 = 未錨定）
    uint32_t toggle_ms = 0;   // 上次「真翻咗嗰一幀」嘅時刻（錨實際成幀，唔係理論相位）
    bool     on = true;
    bool     was_active = false;
};

// active 期間：重新進入或半週期改變 ⇒ 重錨定並落**亮拍**（第一拍必可見）；
//   之後淨 `now − 上次翻相 ≥ period` 先翻相。傳回本幀應該唔應該係亮拍。
//   active=false（或 period=0＝恒亮分級）⇒ 還原常亮語義，交返調用端嘅 HIDDEN 邏輯。
static inline bool blink_hold_step(BlinkHold& b, bool active, uint32_t period_ms,
                                   uint32_t now) {
    if (!active || period_ms == 0u) {
        b.was_active = false;
        b.on = true;
        return true;
    }
    if (!b.was_active || period_ms != b.period_ms) {
        b.on = true;
        b.toggle_ms = now;
        b.period_ms = period_ms;
    } else if ((uint32_t)(now - b.toggle_ms) >= period_ms) {
        b.on = !b.on;
        b.toggle_ms = now;
    }
    b.was_active = true;
    return b.on;
}

// ============================================================================
// §優化#6 連續量跟隨器（提議 #6；開關 `HUD_UI_SMOOTH`，預設 1）
// ----------------------------------------------------------------------------
// 要收口嘅係**同一族結構缺陷**：本檔舊有平滑全部以「寫入拍」做步進單位——
//   pedal 功率帶 `s_pw_h_ema += (target − ema) × 0.45f` 只喺「通過 60 ms 節流
//   同 gov 放行」嗰一下先算一次（NaviUI.cpp:3692）。於是收斂時間唔係 wall-clock，
//   而係「拍數 × 幀距」。§141 枱架實數：`carpet_sweep_d` 幀距 default 114–141 ms、
//   `-sd` 面 93–116 ms ⇒ 同一腳本、同一條帶，兩條映像嘅「平滑速度」差一倍有多。
//   手感隨載荷改變 ⇒ 呢種平滑冇辦法對數，亦唔可以當基線。
// 新口徑：按**實際 dt** 做指數逼近，用「半衰期」（RC 電路同一個數）表述：
//   v ← target + (v − target) · 2^(−dt/half)
//   ⇒ 「误差剩低一半」嘅時刻只同 `now` 有關，同幀距／映像／gov 降檔一概無關。
//   放行嗰一幀一次過補返晒進度（同 §128 對交通燈跟隨器嘅要求逐字一致：
//   「跟隨器照舊每幀步進 ⇒ 降檔唔係縮慢，只係延後」）。
// ⚠ 紅線（用家批覆原文：「必須保留 write-only-on-change 閘門……確保
//   g_navi_fullinv[] 唔會因為 16ms 插值而暴增」）：
//   本結構**只負責算，唔負責寫**。幾時寫、幾頻密寫、要唔要俾 gov 壓住，全部交返
//   使用點原有嘅節流閘＋髒檢查 ⇒ 失效計數嘅口徑一字冇改。
// ⚠ 唔准食呢條路嘅對象：FSD 光毯幾何／插值／memset（§7 紅線 3，本檔一律唔碰）、
//   底色層（照 §107 舊口徑：`& ~0x1F` 量化＋200 ms 節流，見 :3546）。
// ============================================================================
struct HudFollow {
    float v = 0.0f;
    bool  anchored = false;   // false＝未對齊 ⇒ 下一拍直接落 target（由零爬升無意義）

    // half_ms<=0 ⇒ 恒等 snap（退化返「直接對齊」，畀 HUD_UI_SMOOTH=0 使用）。
    void step(float target, uint32_t dt_ms, float half_ms) {
        if (!anchored || half_ms <= 0.0f) { v = target; anchored = true; return; }
        if (dt_ms == 0u) return;                    // 同一毫秒被叫兩次：原值不動
        const float k = expf(-(float)dt_ms * 0.6931472f / half_ms);
        // expf 溢出／NaN 守衛：任何非有限或越界嘅 k 一律當「已收斂」，
        //   唔容許一個壞 dt 把跟隨器帶去 NaN（帶 NaN 落 lroundf 係未定義行為）。
        if (!(k > 0.0f) || !(k < 1.0f)) { v = target; return; }
        v = target + (v - target) * k;
        if (fabsf(v - target) < 0.5f) v = target;   // 1 個整數格以内當齊（慳一次寫入）
    }
    void snap(float target)   { v = target; anchored = true; }
    void release()            { anchored = false; }
    int  i() const            { return (int)lroundf(v); }
};

// 跟隨器專用 dt：`prev==0`＝本會話首拍 ⇒ 返 0（使用點靠 `anchored` 直接對齊）；
//   dt 超過 `max_dt_ms`（熄屏返嚟、UI 重建、長停頓）一律鉗住，唔准慢慢爬一段
//   舊幾秒前嘅數（§141 登記過「跨隱藏期陳舊值」呢類陷阱）。
static inline uint32_t hudFollowDt(uint32_t now, uint32_t& prev_ms, uint32_t max_dt_ms)
{
    if (prev_ms == 0u) { prev_ms = now; return 0u; }
    const uint32_t dt = (uint32_t)(now - prev_ms);
    prev_ms = now;
    return (dt > max_dt_ms) ? max_dt_ms : dt;
}

// ============================================================================
// §優化#8 小 bbox 動畫白名單（提議 #8；開關 `HUD_UI_SMOOTH_ANIM`，預設 1）
// ----------------------------------------------------------------------------
// 白名單（用家批覆原文：「只准對小 Bounding Box 物件（檔位 chips、溫度膠囊 Y 軸
//   位移、小型狀態／warning box 顯隱或位移）引入 lv_anim_t」）——本批只接兩處：
//   · 檔位徽章縮放    `s_gear_box`          48×44
//   · 溫度膠囊槽位位移 `s_temp_pill_in/out`  88×26（只郁 Y）
//   其餘「小型 box 顯隱」一律**冇接**：本檔得返嘅顯隱點係安全脈動類（AP 環／AP 頂帶
//   ／AEB／哨兵／R 邊框／BSM 弧），§128 已立例「警告可見度唔換流暢度」，加淡入
//   等於俾急警告慢一截；而 §140 角標（21×23）嘅狀態來源就係 `LV_OBJ_FLAG_HIDDEN`
//   本身，動畫會造出第三個「可見但透明」態去污染嗰台機 ⇒ 兩樣都係得不償失。
// 黑名單（§94 教訓）：466×466 全屏層、大 `lv_arc`、canvas、大面積半透明 `opa`
//   漸變一律唔准——合併推送之下每一拍都係一筆 434 KB QSPI，「動畫」喺呢級物件
//   等於把幀率除以 N（舊 §94 就係咁卡死嘅）。
// ⚠ 黑名單由**代碼**守，唔靠人工記憶：`hudAnimAdmit()` 將物件實際尺寸變成啟動前
//   嘅硬閘，超格 ⇒ 回 false、呼叫端退回「一次性寫入」（失敗方向係退回舊行為，
//   唔係退回「冇變化」）。本檔 5,700 行、20+ 粒 466 級物件，淨靠註解「記得唔准郁」
//   係會出事嘅地方。
// 成本模型（逐條讀過 `.pio/libdeps/esp32-s3-devkitc-1/lvgl/src/misc/lv_anim.c`
//   先寫得落呢段，唔係背 API）：
//   · anim 定時器週期 = `LV_DISP_DEF_REFR_PERIOD`（:60）⇒ Batch 1 提議 #3 之後係
//     5 ms；但每支定時器每次 `lv_timer_handler()` 至多跑一遍（:366 `run_round`）
//     ⇒ 實際節奏仍跟渲染幀，唔會憑空多出幀。
//   · 值推進用 `lv_tick_elaps(last_timer_run)`（:354）＝真實時間 ⇒ 同 #6 一樣，
//     手感唔俾幀距改寫（呢個正正係舊牆鐘斜坡做唔到嘅嘢）。
//   · `new_value != current_value` 先 call `exec_cb`（:390）⇒ LVGL 自己就係
//     write-only-on-change，同本檔紅線同源，唔使喺 exec 入面再加髒檢查。
//   · 同 var＋同 exec 再 start ⇒ LVGL 先 del 再插（:81），所以槽位邊沿重複觸發
//     唔會累積多支 anim；物件被 del 時 `lv_obj_core_destruct` 會 `lv_anim_del(obj,NULL)`
//     （`lv_obj.c:462`）⇒ 熄屏／UI 重建唔會留低指向已釋放物件嘅 exec。
//   · 每支 anim 一次 `lv_mem_alloc(sizeof(lv_anim_t))` ⇒ 屬於**峰值 LV 堆**嘅其中
//     一項（#5 收 `LV_MEM_SIZE` 要連埋一齊睺）；`transform_zoom` 仲會行
//     `LV_LAYER_TYPE_TRANSFORM`（`lv_obj_style.c:882`）⇒ 每次重畫開一塊物件面積
//     嘅 temp layer（48×44×2 B ≈ 4.2 KB）＋一次 `lv_draw_sw_transform`。
// ⚠ 數字（車速／kW／胎壓／續航）一律**唔准**改食 lv_anim：照用 NaviRoll，理由見
//   :185 嗰條（lv_anim 逐幀 set_text ⇒ 逐幀堆積配置＋label 重量文字）。
// ============================================================================
static const lv_coord_t HUD_ANIM_MAX_SIDE = 128;   // 白名單幾何上限（48×44／88×26 喺度內；140／466 一律拒）

#if HUD_UI_SMOOTH_ANIM
// 面積守門：尺寸未知（未 layout，寬高 0）都算不合格 ⇒ 退回即時寫入，唔准當「細物件」。
static bool hudAnimAdmit(lv_obj_t* o, const char* who)
{
    if (o == nullptr) return false;
    const lv_coord_t w = lv_obj_get_width(o), h = lv_obj_get_height(o);
    if (w <= 0 || h <= 0 || w > HUD_ANIM_MAX_SIDE || h > HUD_ANIM_MAX_SIDE) {
#if HUD_DEBUG_UI
        Serial.printf("[ANIM] !! %s %dx%d 唔喺白名單(≤%d) => 唔啟動（§94 黑名單）\n",
                      who, (int)w, (int)h, (int)HUD_ANIM_MAX_SIDE);
#endif
        return false;
    }
    return true;
}

// 一次性 to-and-back／單向 anim 啟動器。回 false ⇒ **呼叫端有責任即刻寫終值**。
static bool hudAnimTo(lv_obj_t* o, lv_anim_exec_xcb_t exec, int32_t from, int32_t to,
                      uint32_t ms, uint32_t playback_ms, lv_anim_path_cb_t path,
                      const char* who)
{
    if (!hudAnimAdmit(o, who)) return false;
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, o);
    lv_anim_set_exec_cb(&a, exec);
    lv_anim_set_values(&a, from, to);
    lv_anim_set_time(&a, ms);
    if (playback_ms != 0u) lv_anim_set_playback_time(&a, playback_ms);
    lv_anim_set_path_cb(&a, path);
    return lv_anim_start(&a) != nullptr;
}

// exec_cb 只准做**一件**事：把 anim 算出嘅整數值落到樣式。
//   ⚠ 唔准喺呢度再加條件、讀回比較、印 log 或改第二個物件：anim 每拍都喺
//   `lv_timer_handler()` 入面跑（= 渲染迴圈），任何多做嘅嘢都係直接食幀預算。
//   LVGL 已經保證「值冇變就唔 call」（:390），所以呢度唔使再髒檢查。
static void hudAnimGearZoom(void* var, int32_t v)
{
    lv_obj_set_style_transform_zoom((lv_obj_t*)var, (lv_coord_t)v, 0);
}

// 槽位滑動時長：太短（≤60 ms）喺 137–153 ms 幀距下根本得返一格＝等同瞬間跳，
//   白費 anim 開銷；太長（≥200 ms）喺 P↔R 連續換檔時會拖尾。
static const uint32_t HUD_PILL_SLOT_MS = 120;
// ⚠ 值域係 **align 偏移**，唔係絕對 y：LVGL 8.3 `lv_obj_set_y`（`lv_obj_pos.c:66-78`）
//   寫嘅係 style Y 屬性，而 style Y 喺 `lv_obj_refr_pos`（:629-708）先同
//   `LV_ALIGN_CENTER` 基準相加換成坐標 ⇒ 餵絕對 y 等於「偏移＝絕對 y」嘅錯位。
//   （呼叫端配 `lv_obj_get_style_y()` 讀同一個域，唔好同 `lv_obj_get_y()`
//    （:519-535，返絕對坐標）混用。）
static void hudAnimPillY(void* var, int32_t v)
{
    lv_obj_set_y((lv_obj_t*)var, (lv_coord_t)v);
}
#endif  // HUD_UI_SMOOTH_ANIM

// ---- 全域幀預算閘（`HUD_FRAME_GOVERNOR`，預設 0＝產線行為逐位元唔改）--------
// 壓力訊號**照用 §123 光毯退避嗰條通道**：`NaviUI::update` 之間嘅間隔。主迴圈係
//   vTaskDelayUntil(16 ms) ⇒ 間隔 >16 ms 只可能係本迭代自己食咗時間，所以
//   間隔 ≥ GOV_GAP_MS 就係「上一幀塞死」嘅直接證據（唔另起第二個計時器，
//   亦唔靠 flush 計數呢種間接訊號）。
// 閘門語義＝**凍幾何唔凍色**（同 §118／§127 Exp-C 一口徑）：降檔對象只有
//   · 交通燈圓 `set_size`（466×466 全幅物件，一次寫＝一次整屏失效）
//   · pedal 功率帶 `set_height`＋`align`（466×233，同上；**歸零永遠放行**）
//   安全脈動一律**唔閘**：AP 環／AP 頂帶／AEB／哨兵／R 邊框急閃——拿警告可見度
//   換流暢度唔係工程取捨。
//   TPMS 四角呼吸亦**唔閘**（§128 決策修正）：佢係 opa 寫入，閘佢就係「凍色」，
//   而且口徑要同上面兩條幾何閘保持一致；佢真正嘅收益已經由 min-hold 拿到
//   （四角共用一個狀態機 ⇒ 每次翻相仍係一波寫入）。
//   高優先級動態層（光毯喺屏 `s_fsd_opa>0`，或車速大數字正喺度跳）未活躍 ⇒
//   閘門全開，行為同舊版逐位元一致。
#ifndef HUD_FRAME_GOVERNOR
#define HUD_FRAME_GOVERNOR 0
#endif
static const uint32_t GOV_GAP_MS      = 120u;  // §128b 枱架定標（原 300 係推測值）：2026-10-13 `-gov` 跑 traffic_light/carpet_sweep_d/ap_attention，`gap=` 實測 70–148 ms ⇒ 300 ms 門檻**從未觸發**（gov=0 全場，等於沒改）。120 ms 先有物理意義：全幀渲染實測 ~116 ms ⇒ 「gap ≥120 ms」＝呢幀食咗一成 fullscreen pass；而實測只有光毯段（141–148）跨線，ap 頂帶段（88）／純交通燈段（94–112）唔跨 ⇒ 閘門自然只喺最貴嘅場景咬住
static const uint32_t GOV_LOWPRIO_MS  = 200u;  // 降檔後嘅低優先級幾何寫入網格
static const uint8_t  GOV_CALM_FRAMES = 8u;    // 連續 8 幀唔塞死先放返開閘（避免喺臨界點開關震盪）

static uint32_t s_gov_upd_prev_ms = 0;
static uint32_t s_gov_gap_ms      = 0;   // 本窗內讀過嘅最壞 update 間隔（量測面要讀）
static uint32_t s_gov_slot_ms     = 0;
static uint32_t s_gov_calm        = 0;
static bool     s_gov_active      = false;
static bool     s_gov_slot        = true;  // 本幀准唔准低優先級幾何寫入
static uint32_t s_speed_digit_ms  = 0;     // 上次車速大數字真寫入嘅時刻（高優先級訊號）
// §128b 量測面（枱架實證加嘅兩條計數器）：`gov=` 舊版印嘅係**印行嗰一刻**嘅 instantaneous
//   旗標 ⇒ 光毯段即使成窗食咗幾十幀降檔，只要鬆手嗰下喺 0，喺 `[UI]` 就永遠睇到 gov=0
//   （2026-10-13 三條場景全部咁樣假死）。改印**窗口累計**：降檔幀數＋被壓低優先級寫入數。
static uint16_t s_gov_aframes     = 0;   // 本窗內 s_gov_active 成立嘅幀數
static uint16_t s_gov_blocked     = 0;   // 本窗內因降檔而冇寫嘅幾何寫入數

// 喺 update() 開頭呼叫一次。`hi_prio_active` 用**上一幀**嘅光毯／車速狀態
//   （慢一幀冇所謂：閘門管緊嘅係低優先級層，晚一幀收手唔會睇得出）。
static void gov_tick(uint32_t now, bool hi_prio_active) {
    const uint32_t gap = s_gov_upd_prev_ms ? (uint32_t)(now - s_gov_upd_prev_ms) : 0u;
    s_gov_upd_prev_ms = now;
    if (gap > s_gov_gap_ms) s_gov_gap_ms = gap;

#if HUD_FRAME_GOVERNOR
    if (gap >= GOV_GAP_MS) {
        s_gov_calm = 0;
        if (hi_prio_active) s_gov_active = true;
    } else if (s_gov_calm < GOV_CALM_FRAMES) {
        s_gov_calm++;
    }
    if (s_gov_active && (s_gov_calm >= GOV_CALM_FRAMES || !hi_prio_active)) {
        s_gov_active = false;
        s_gov_calm = 0;
    }
    if (s_gov_active) {
        // 網格對齊：跨過 GOV_LOWPRIO_MS 界先放行一次 ⇒ 低優先級寫入由「每幀都試」
        //   壓到 ≤5 Hz，而且唔會兩層喺同一幀輪流撑大 bbox。
        if ((uint32_t)(now - s_gov_slot_ms) >= GOV_LOWPRIO_MS) {
            s_gov_slot_ms = now;
            s_gov_slot = true;
        } else {
            s_gov_slot = false;
        }
    } else {
        s_gov_slot = true;
    }
    if (s_gov_active) s_gov_aframes++;
#else
    (void)hi_prio_active;
    s_gov_slot = true;    // 閘熄滅 ⇒ 使用點恒放行，行為等同未改
#endif
}

// 低優先級**幾何**寫入而家准唔准（顏色／opa 一律唔經呢個閘）。
static inline bool gov_lowprio_due() { return s_gov_slot; }

// 記一筆「本来要寫、俾降檔壓住」嘅幾何寫入（閘熄滅 ⇒ 空Function，零成本）。
static inline void gov_note_block() {
#if HUD_FRAME_GOVERNOR
    s_gov_blocked++;
#endif
}

#if HUD_DEBUG_UI
uint32_t naviui_gov_stat_128(uint32_t* gap_ms, uint32_t* blocked) {
    const uint32_t g = s_gov_gap_ms;
    const uint16_t af = s_gov_aframes, bl = s_gov_blocked;
    s_gov_gap_ms = 0; s_gov_aframes = 0; s_gov_blocked = 0;   // 印完即清（同 rg=/pu= 口徑）
    if (gap_ms) *gap_ms = g;
    if (blocked) *blocked = bl;
    return af;
}
#endif

#if HUD_DEBUG_UI
// 車速「資料到 → 畫面跳數」延遲計數器
// 要寫喺固件而入面：現有 `[UI]` 行（2 s 一次）印嘅係 `car.speed`＝**原始資料**，
//  唔係畫面實際顯示嘅值 ⇒ 冇任何一行 log 可以證明「跳數慢幾多毫秒」。逐幀印
//  「顯示值變更」雖然直接，但一次變更 = 一次 USB 寫入，量測手本身會拖慢被測對象
//  （光毯段幀已經好慢），所以改做**純計數**：
//  段（episode）＝「目標變咗」到「顯示值追返齊」之間嘅時段；
//  每段收結時記下 `now - 段起點`。
// 段起點必須用 **`car.lastUpdateMs`（資料抵達嘅時刻）**，唔准用「本幀嘅 now」：
//  用幀計時會漏咗「資料喺度等緊下一幀」呢一段（慢幀下滾動器一幀就追齊 ⇒ roll 分量
//  = 0），把「渲染 loop 只有 1.5–2 fps」呢個真凶讀成「零延遲」。用資料抵達做起點，
//  先至係眼裡嘅端到端延遲（＝佇列等待 + 滾動）。
// `lag`（抵達→模型追齊）加 `p`（幀距）仍然**唔等於**見到嘅延遲，因為
//  「模型追齊」≠「像素上屏」。故加第三條**直測**：
//  `q` = 數字 label 寫入嗰一刻（零點取該幀資料抵達時刻）→ 嗰個數真係推完上屏
//  （flush 尾區 `lv_disp_flush_ready`）嘅毫秒數。呢個先係端到端延遲。
//  呼叫端：NaviUI 寫 label ⇒ mark；main.cpp 幀完成 ⇒ pixel。兩者純計數、零 USB 寫入。
// 直測嘅常態：`q` 係**雙峰**——行車窗高車速 `q≈80–127 ms`、低車速（有光毯）`q≈228 ms`；
//  `>500 ms` spikes 只出現喺**未連結**（開機／連結翻轉）時嘅 `connectTransmitter` 阻塞
//  ＋每 5 s 主動掃描風暴（`pScan->start(3)`；`isLinked` 要 12 s 內有 data 先壓到掃描）。
//  低−高個差＝光毯幀重繪成本（full_refresh 地板）＋FSD 退避 `cad`→600，唔係滾動計數器
//  ⇒ 再削低車速要削光毯幀成本，而呢個受制於**唔准為削延遲關撕裂**。
// 出廠版（HUD_DEBUG_UI=0）呢段完全唔進映像 ⇒ 產品行為逐位元不變。
static int      s_lag_i_last_raw  = -1;    // 上幀目標時速（effective，含 mph 換算）；-1 = 未收過資料
static uint32_t s_lag_i_seg_start = 0;     // 0 = 目前收斂（冇未收結段）
static uint32_t s_lag_i_sum_ms    = 0;
static uint32_t s_lag_i_max_ms    = 0;
static uint16_t s_lag_i_n         = 0;
static uint16_t s_lag_i_trail_max = 0;     // 目前段內最大落後格數（視覺上「差幾個數」）
static uint32_t s_lag_i_tick_prev = 0;
static uint32_t s_lag_i_tick_max  = 0;     // 本窗口內 `NaviUI::update` 之間最大間隔
// 資料抵達 → 上屏（真・端到端）
static uint32_t s_lag_i_pix_src   = 0;     // 等待上屏嗰個數字所屬幀嘅抵達時刻
static bool     s_lag_i_pix_wait  = false;
static uint32_t s_lag_i_pix_max   = 0;
static uint32_t s_lag_i_pix_sum   = 0;
static uint16_t s_lag_i_pix_n     = 0;

// 點解要單獨量 update 間距：`lag` 小而 `fps` 低可以互相矛盾 ⇒ BLE 注入同渲染喺
//  **同一個 iteration** 被排空（decode 先、update 後），所以「資料抵達→本幀畫出」
//  只包含幀內幾十毫秒，真正嘅等待發生喺「上一幀到下一幀」之間。呢個計數器把幀距
//  直接擺落 `[UI]` 行，先至分得開「滾動慢」定「loop 慢」。
void naviui_speed_lag_tick_75i(uint32_t now_ms)
{
    if (s_lag_i_tick_prev && now_ms > s_lag_i_tick_prev) {
        uint32_t gap = now_ms - s_lag_i_tick_prev;
        if (gap < 5000 && gap > s_lag_i_tick_max) s_lag_i_tick_max = gap;   // >5 s = 熄屏/復出，唔計
    }
    s_lag_i_tick_prev = now_ms;
}

void naviui_speed_lag_sample_75i(int target, int shown, uint32_t now_ms, uint32_t data_ms)
{
    if (target != s_lag_i_last_raw) {
        if (s_lag_i_last_raw >= 0 && s_lag_i_seg_start == 0) {
            // 資料時戳不可信（0／已繞回）時退回本幀，寧可低估亦唔准算出天文數字
            uint32_t t0 = (data_ms && (int32_t)(now_ms - data_ms) >= 0) ? data_ms : now_ms;
            s_lag_i_seg_start = t0;
        }
        s_lag_i_last_raw = target;
    }
    if (s_lag_i_seg_start == 0) return;                 // 收斂中：零成本，唔計

    int trail = target > shown ? target - shown : shown - target;
    if (trail > s_lag_i_trail_max) s_lag_i_trail_max = (uint16_t)trail;
    if (trail == 0) {                                   // 追返齊 ⇒ 段收結
        uint32_t d = now_ms - s_lag_i_seg_start;
        if (d > s_lag_i_max_ms) s_lag_i_max_ms = d;
        s_lag_i_sum_ms += d;
        if (s_lag_i_n < 0xFFFF) s_lag_i_n++;
        s_lag_i_seg_start = 0;
        s_lag_i_trail_max = 0;
    }
}

// 讀出並把 max/avg/n 清零（一個 `[UI]` 窗口 = 一個統計窗口）。
// open_ms 係「未收結段已經飄咗幾耐」——即「慢半秒」嗰種情況：
// 目標一直變、滾動器一直追唔到，段永遠收唔到結。
// 數字 label 寫入 ⇒ 記低「佢屬於邊一幀資料」，等 flush 完成先結算。
void naviui_speed_lag_mark_75i(uint32_t arrival_ms)
{
    s_lag_i_pix_src  = arrival_ms;
    s_lag_i_pix_wait = (arrival_ms != 0);
}

// 一幀推完（`lv_disp_flush_ready` 之前）呼叫。只喺「真等到數字」先計，
//  冇等數字嘅幀（例如純呼吸點）唔應該污染分佈。
void naviui_speed_lag_pixel_75i(uint32_t now_ms)
{
    if (!s_lag_i_pix_wait) return;
    s_lag_i_pix_wait = false;
    if (s_lag_i_pix_src == 0 || (int32_t)(now_ms - s_lag_i_pix_src) < 0) return;
    uint32_t d = now_ms - s_lag_i_pix_src;
    if (d > 5000) return;                 // 熄屏／復出／millis 繞回：唔當樣本
    if (d > s_lag_i_pix_max) s_lag_i_pix_max = d;
    s_lag_i_pix_sum += d;
    if (s_lag_i_pix_n < 0xFFFF) s_lag_i_pix_n++;
}

void naviui_speed_lag_read_75i(uint32_t now_ms, uint32_t* max_ms, uint32_t* avg_ms,
                               uint16_t* n, uint16_t* trail, uint32_t* open_ms,
                               uint32_t* cad_ms, uint32_t* fsd_opa, uint32_t* tick_ms,
                               uint32_t* pix_ms, uint16_t* pix_n)
{
    *max_ms  = s_lag_i_max_ms;
    *avg_ms  = s_lag_i_n ? (s_lag_i_sum_ms / s_lag_i_n) : 0;
    *n       = s_lag_i_n;
    *trail   = s_lag_i_trail_max;
    *open_ms = (s_lag_i_seg_start && now_ms > s_lag_i_seg_start) ? (now_ms - s_lag_i_seg_start) : 0;
    *cad_ms  = s_fsd_min_update_ms;
    *fsd_opa = s_fsd_opa;
    *tick_ms = s_lag_i_tick_max;
    *pix_ms  = s_lag_i_pix_max;
    *pix_n   = s_lag_i_pix_n;
    s_lag_i_max_ms = 0;
    s_lag_i_sum_ms = 0;
    s_lag_i_n      = 0;
    s_lag_i_tick_max = 0;
    s_lag_i_pix_max  = 0;
    s_lag_i_pix_sum  = 0;
    s_lag_i_pix_n    = 0;
}
#endif  // HUD_DEBUG_UI

// 光毯繪製成本**直測**面
// 點解要加：`[UI]` 行淨係話到「有光毯嘅幀 143–227 ms、冇光毯嘅幀 53 ms」，即光毯本體
//   每幀食 90–170 ms，但**食喺邊一組圖元**係推測（20 個梯形？65 條線？定 130 個圓帽？）。
//   下一刀要削邊（削段數／削 round cap／削標尺）冇數就係亂猜，要有證據先改。
// 做法：喺 `fsd_carpet_draw_cb` 五組圖元各自 `micros` 包一圈，只累加唔印；
//   `main.cpp` 嘅 2 s 診斷窗讀一次並清零 ⇒ `[FSD86] cb=… quad=… edge=… ctr=… rul=… arr=… clip=…`。
// `arr=` 係尾部方向箭嘴獨立一組——新圖元嘅成本要同舊條數分開計，先至答得到
//   「加咗箭嘴會唔會更卡」，唔係靠「應該好平」嘅直覺。
// 代價：每幀 ~9 次 `micros`（每幀本身 100 ms 以上）⇒ 量測手可忽略。
// 出廠版（HUD_DEBUG_UI=0）成段唔進映像，行為逐位元不變。
#if HUD_DEBUG_UI
static uint32_t s_fsd86_cb_n    = 0;
static uint32_t s_fsd86_us_quad = 0;
static uint32_t s_fsd86_us_edge = 0;
static uint32_t s_fsd86_us_ctr  = 0;
static uint32_t s_fsd86_us_rul  = 0;
static uint32_t s_fsd86_us_arr  = 0;   // 尾部方向箭嘴（4 條 line）
static uint64_t s_fsd86_px_sum  = 0;   // 本窗口累積「clip 面積」＝光毯真係畫到嘅畫素

void naviui_fsd_draw_add_86(uint32_t quad_us, uint32_t edge_us, uint32_t ctr_us,
                            uint32_t rul_us, uint32_t arr_us, uint32_t clip_px)
{
    s_fsd86_us_quad += quad_us;
    s_fsd86_us_edge += edge_us;
    s_fsd86_us_ctr  += ctr_us;
    s_fsd86_us_rul  += rul_us;
    s_fsd86_us_arr  += arr_us;
    s_fsd86_px_sum  += clip_px;
    if (s_fsd86_cb_n < 0xFFFFFFFFu) s_fsd86_cb_n++;
}

// 讀出並清零（一個窗口 = 一段量測樣本）；µs→ms、px→kpx 方便同 `[UI]` 嘅 fps 對照。
void naviui_fsd_draw_read_86(uint32_t* cb_n, uint32_t* quad_ms, uint32_t* edge_ms,
                             uint32_t* ctr_ms, uint32_t* rul_ms, uint32_t* arr_ms,
                             uint32_t* clip_kpx)
{
    *cb_n     = s_fsd86_cb_n;
    *quad_ms  = s_fsd86_us_quad  / 1000u;
    *edge_ms  = s_fsd86_us_edge  / 1000u;
    *ctr_ms   = s_fsd86_us_ctr   / 1000u;
    *rul_ms   = s_fsd86_us_rul   / 1000u;
    *arr_ms   = s_fsd86_us_arr   / 1000u;
    *clip_kpx = (uint32_t)(s_fsd86_px_sum / 1000u);
    s_fsd86_cb_n    = 0;
    s_fsd86_us_quad = s_fsd86_us_edge = s_fsd86_us_ctr = s_fsd86_us_rul = s_fsd86_us_arr = 0;
    s_fsd86_px_sum  = 0;
}

// 讀窗口聯集外接矩形並清零（同 read_86 同一個 2 s 窗口，一齊讀一齊清）。
void naviui_fsd_geom_bbox_win_read(int16_t* x1, int16_t* y1, int16_t* x2, int16_t* y2)
{
    *x1 = (int16_t)s_fsd_geom_bbwin.x1;
    *y1 = (int16_t)s_fsd_geom_bbwin.y1;
    *x2 = (int16_t)s_fsd_geom_bbwin.x2;
    *y2 = (int16_t)s_fsd_geom_bbwin.y2;
    s_fsd_geom_bbwin.x1 = 0; s_fsd_geom_bbwin.y1 = 0;
    s_fsd_geom_bbwin.x2 = -1; s_fsd_geom_bbwin.y2 = -1;
}
#endif  // HUD_DEBUG_UI

// 目前（最後一次幾何重算）嘅光毯外接矩形。無條件編譯：§99-B 收細 canvas 之後
//   呢個數會直接決定 buffer 尺寸，出廠映像都要有。x2<x1 ⇒ 尚未算過（唔准當 0 面積）。
void naviui_fsd_geom_bbox(int16_t* x1, int16_t* y1, int16_t* x2, int16_t* y2)
{
    *x1 = (int16_t)s_fsd_geom_bb.x1;
    *y1 = (int16_t)s_fsd_geom_bb.y1;
    *x2 = (int16_t)s_fsd_geom_bb.x2;
    *y2 = (int16_t)s_fsd_geom_bb.y2;
}


// BLE 連線除錯面板的轉譯函式（定義於本檔後段，此處先宣告供 update 呼叫）
static void naviui_render_ble_debug(uint32_t now);

// BLE 連線除錯面板。內容為多行文字，只在整塊字串改變時才更新。
static lv_obj_t* s_ble_dbg_box = nullptr;
static lv_obj_t* s_ble_dbg_label = nullptr;
// 上一幀的面板文字，用於「內容真的變了才 set_text」的髒矩形防護
static char  s_ble_dbg_last[512] = {0};

// 版本 + 建置編號（新增）
// 來源是映像內的 app_desc.version 欄位，由 scripts/version_stamp.py 在**建置後**
// 寫入，格式 `<version>+b<build>`（例如 `1.0.0+b12`）。
// 為什麼讀 app_desc，而不是在程式碼裡寫死一個字串常數：
//  ① 寫死常數 ⇒ 每次改版都要動程式碼；而且建置編號無處可放（它每建置一次 +1）。
//  ② app_desc.version 位於**固定偏移 0x30**，可在建置後原地覆寫，
//  **映像大小完全不變**，內容指紋也能精準排除它（tools/diff_blocks.py）。
//  ③ 它是 ESP-IDF 的標準欄位 ⇒ 主機端 `python3 scripts/version_stamp.py --read`
//  讀得到，不必自創格式。
// 為什麼用 static 快取：該欄位在執行期不會改變，沒必要每次重新讀取。
//  本函式位於逐幀路徑（update → naviui_render_ble_debug，內部限速 1 秒一次），
//  遵守本專案「先讀回、比較、才設定」的效能紅線。
static const char* naviui_fw_version() {
    static const char* s_ver = nullptr;
    if (s_ver == nullptr) {
        const esp_app_desc_t* d = esp_ota_get_app_description();
        s_ver = (d != nullptr && d->version[0] != '\0') ? d->version : "unknown";
    }
    return s_ver;
}


static lv_obj_t* s_drive_mode_box = nullptr;    // R7 驅動模式徽章（C/S/I）
static lv_obj_t* s_drive_mode_label = nullptr;

// AP 自動輔助接管警告
static lv_obj_t* s_ap_warning_box = nullptr;
// §115② 改「單一漸變盒＋LV_DITHER_ORDERED」（s_aeb_layer 同款口徑）：
//   LVGL 8.3 漸變 stop 冇 alpha（`lv_gradient_stop_t { color; frac; }`），舊 §101⑥
//   因此用 10 條等高子帶逐條遞減 bg_opa 模擬遞淡，得不着 14px 一級嘅分段階梯感。
//   新做法：遞淡改喺**色域**做——頂 col、底 col×16/255（尾段相對開度照舊食
//   AP_BAND_FADE[9]=16 呢個刻度），整盒背景開度由 base 脈動統一承載；
//   LV_DITHER_ORDERED（零記憶體分配、唔會靜默 fallback）將漸變打散成細噪點，
//   喺黑底背景（屏底 LV_OPA_COVER 黑）上逐像素等價舊 alpha 遞淡，且慳走
//   9 個子物件＋每拍 10 次 style 寫入。
//   ⚠ 已知代價（枱架要盯）：底段係「近黑彩色」而唔係真透明 ⇒ 頂帶疊住
//   交通燈圓（D 檔低速）時，底段會比舊版暗少少嘅薄紗；舊 §101⑥ 判死嘅
//   grad=純黑 opa COVER 先係「拖暗」元兇，本版 base 恆 ≤LV_OPA_90 ⇒ 紗薄一半。
static lv_opa_t s_ap_base_opa = 0;   // 已寫入嘅盒背景開度（變更先寫）
static uint32_t s_ap_box_col  = 0;   // 已寫入嘅燈色（rgb32）

// 檔位與狀態 (底部單一檔位徽章)
static lv_obj_t* s_gear_box = nullptr;
static lv_obj_t* s_gear_label = nullptr;

// 車門／BSM／胎壓／AP 警報冇文字膠囊：資訊全部由視覺層承載——
//  車門 = 6 區紅弧 s_arc_door_*；BSM = 紅漸變帶 + 弧；胎壓 = 四角膠囊（見下）；
//  AP = 圓框閃動＋頂帶 s_ap_warning_box。
// 胎壓四角係**膠囊**：
//  [FL][36][PSI] 三段式，正常＝暗膠囊灰邊；過低/車機硬警旗＝紅膠囊 + 500ms 閃動；
//  過高＝琥珀膠囊常亮。數值口徑 raw×0.025 Bar，
//  只在**顯示層**換算成 PSI（×14.503774，四捨五入取整），門檻照用 Bar 原值
//  （<2.5 Bar ≈ 36 PSI／>3.2 Bar ≈ 46 PSI），零換算誤差。
static lv_obj_t* s_tpms_cap[4]    = {nullptr, nullptr, nullptr, nullptr};  // 膠囊底
static lv_obj_t* s_tpms_code[4]   = {nullptr, nullptr, nullptr, nullptr};  // FL/FR/RL/RR
static lv_obj_t* s_tpms_val[4]    = {nullptr, nullptr, nullptr, nullptr};  // PSI 數值
static lv_obj_t* s_tpms_unit[4]   = {nullptr, nullptr, nullptr, nullptr};  // "PSI"

#if HUD_GMETER
// §S3 G 值球：box＝靜態靶心（draw cb 畫圈＋十字，72×72 固定失效面積），
//  dot＝唯一動態物件（8×8，只喺整數像素位移變化時寫）。
static lv_obj_t* s_gm_box = nullptr;
static lv_obj_t* s_gm_dot = nullptr;
#endif  // HUD_GMETER

#if HUD_NAV_ANCS
// §S5 媒體面（功能一）：數據源只有一個＝`naviAmsLast()` 靜態快照（Core 0 寫、
//  Core 1 讀），本節冇任何 queue、冇新任務、亦唔准喺渲染路徑叫 NimBLE。
//  · D／N：一行歌名膠囊（5 s 全收起）
//  · P：黑膠盤＋進度弧＋唱針點（1 Hz），互斥取代車身剪影
// 全部 hidden 預設；每一次寫入都要過讀回比較閘門（紅線 2）。
static lv_obj_t* s_media_pill      = nullptr;   // 膠囊底（170×22）
static lv_obj_t* s_media_pill_lbl  = nullptr;   // 歌名一行
static bool      s_media_pill_on   = false;

static lv_obj_t* s_vinyl_disc      = nullptr;   // 碟面＋溝紋＋圓標（draw cb 自繪）
static lv_obj_t* s_vinyl_arc       = nullptr;   // 進度弧（INDICATOR 掃角）
static lv_obj_t* s_vinyl_dot       = nullptr;   // 唱針點 8×8
static lv_obj_t* s_vinyl_title     = nullptr;
static lv_obj_t* s_vinyl_artist    = nullptr;
static bool      s_vinyl_on        = false;     // 更新段算，bg_car 互斥見 update 段 `bg_car_on`
static int32_t   s_vinyl_prog_done = -1;        // 上次寫入嘅「弧＋針」key
static uint32_t  s_vinyl_seq_done  = 0;         // 上次寫入嘅「歌名＋歌手」seq

// §S5 盤底兩行寫入（歌名＋歌手）。呼叫時機有兩條，少㗎第二條就係本檔舊實碼嘅缺陷：
//   ①入場（hide→show）；②泊緊車但 `mseq` 升咗（切歌／Progress 推新）——呢種情況下
//   `vinyl_want` 由始至終係 true ⇒ 永遠路唔過 ①，舊歌名會留喺盤底。顯示嘅必須係
//   「目前呢首」，所以本函式由 seq 邊沿驅動（寫入紀律照守：冇變號就一次寫入都冇）。
//   歌手欄空 ⇒ 空字串＋HIDDEN，唔准留一粒空 label 佔失效面積（同 `brief_put_line`）。
static void vinyl_put_text(const NaviMedia& md) {
    navi_label_set_text(s_vinyl_title, md.title);
    brief_put_line(s_vinyl_artist, md.artist);
}

// §S6 車主簡報（功能三）：數據源＝`naviAncsBrief()` mailbox（Core 0 寫、Core 1 讀），
//   seq 變號＝有新簡報，UI 只讀 ⇒ 冇 queue、冇新任務。
// · 優先序寫死 **簡報 > 黑膠/膠囊 > 車圖**（拍板稿）⇒ 本節兩個旗標係 §S5 媒體段
//   同 bg_car 段嘅**入閘條件**，所以 S6 更新段必須喺 S5 之前跑。
// · D／N 唔起第三個物件：借 §S5 膠囊同一格（底＋label 都共用）。同一條帶唔准兩條
//   內容搶位 ⇒ 交接時舊主必須真正退場（見 update 段），唔准「隱形但仲於 flag」。
static lv_obj_t* s_brief_card    = nullptr;   // P 檔卡底（280×72）
static lv_obj_t* s_brief_line1   = nullptr;   // 天氣（卡內 y10..29）
static lv_obj_t* s_brief_line2   = nullptr;   // 行程（卡內 y36..55）
static bool      s_brief_card_on = false;     // P 卡於屏 ⇒ 黑膠／車圖讓位
static bool      s_brief_line_on = false;     // D/N 借膠囊位 ⇒ 歌名讓位
#endif  // HUD_NAV_ANCS

// 限速牌＋超速閃爍＋車內外溫度（raw76 有解碼，TeslaSerial.h 欄位齊）。
//  擺位：頂部中軸真空區——四角胎壓膠囊（dx ±115／dy −138、+125）之間 x±90 無物件，
//  最遠繪製像素 r≈192 < 215 安全半徑。全部 hidden 預設、write-only-on-change。
static lv_obj_t* s_limit_label = nullptr;
// §114 溫度膠囊（取代 §112 三段標籤）：藍膠囊＝車內（風扇圖標）、橙膠囊＝車外（太陽），
//   擺返頂帶 y−160；膠囊內文字仍食 §112 temp_band_color 色帶。
static lv_obj_t* s_temp_pill_in = nullptr;   // 藍（車內）
static lv_obj_t* s_temp_pill_out = nullptr;  // 橙（車外）
static lv_obj_t* s_temp_lbl_in = nullptr;
static lv_obj_t* s_temp_lbl_out = nullptr;
static bool      s_temp_grp_hidden = true;   // 頂帶閘（充電版面）成組可見態
static lv_obj_t* s_light_label = nullptr;   // 車燈文字指示（恆隱藏，圖形由 s_light_arc 承載）
static int s_light_last_pack = -1;          // bit2=HI bit1=LO bit0=FOG；-1＝未寫過
static lv_obj_t* s_light_arc = nullptr; // 車燈上方 90° 弧（3px 同色）
static lv_obj_t* s_brake_ring = nullptr;    // 煞車邊框環（踩煞紅框；粗細 = 減速度）
static lv_obj_t* s_brake_light_arc = nullptr; // brakeLightStatus 底部半圓指示（3px 紅弧）
static int16_t  s_limit_last = -1;         // 上次顯示嘅限速值（-1＝隱藏）；改變先重寫
static bool     s_limit_flash_on = false;  // 超速閃爍相位（紅白交替）
static uint32_t s_limit_flash_tick = 0;    // 上次轉相時間（lv_tick_get ms）
static int8_t   s_temp_in_last = INT8_MIN;  // 上次車內溫度整數 °C
static int8_t   s_temp_out_last = INT8_MIN; // 上次車外溫度整數 °C

// 加速／回收回饋用**小面積**載體：s_effort_bar（466×16 底部條帶，僅佔全幀畫素
//  ~3.4%）。整屏 amber/green 漸變要畫喺 s_bg_layer（466×466）⇒ 每次狀態跨越＝一次
//  整屏失效，而 s_bg_layer 係全屏失效最大單一來源（單次全屏 flush 27–170 ms）。
static lv_obj_t* s_effort_bar = nullptr;
static uint8_t s_effort_state = 0;  // 0 隱藏 / 1 加速(琥珀)/ 2 回收(綠)
// AP 冇文字膠囊（PAY ATTENTION / APPLY STEERING / AP IS QUITTING / TAKE OVER NOW /
//  AP SUSPENDED）：分派語義由視覺層表達——藍閃圓框 s_arc_ap、琥珀退出提醒、
//  s_ap_warning_box 紅帶、AEB 紅背景 s_aeb_layer。
// AEB：整片 466 圓背景層，
//  紅→近黑垂直漸變，只喺 fcwWarning 分級跨越／脈動相位變更先寫 bg_opa。
//  效能：全屏物件每次寫 opa＝一次整幀推送，故此層
//  只喺 AEB 情境存在（罕見、短促），閒時 bg_opa=TRANSP 且 HIDDEN，零寫入。
static lv_obj_t* s_aeb_layer = nullptr;

// 交通燈號誌背景圓（D 檔專屬：tcControlLightState + tcControlDistance）
static lv_obj_t* s_traffic_light_circle = nullptr;

// 油門開度嘅視覺載體＝下半屏綠色漸變層（唔係能耗條寬度）。
//  466×233 @ BOTTOM_MID(0,0)，垂直漸變「黑（屏中心）→ 綠（屏底）」，
//  底下就是純黑（D 檔 `s_bg_layer` 恒 TRANSP），所以「把綠色乘上開度」嘅不透明填充視覺上
//  等同半透明疊加，却行到 LVGL 嘅純填充快路徑。
//  效能紅線：呢個層一改寫就係一次整幀推送，故 §115② 起高度以 **2px 偶數**
//  對齊量化＋60 ms 節流（只有「熄」即時放行），閒時 HIDDEN ⇒ 零寫入。
//  z-order：一定要喺 s_aeb_layer 之後、其他內容之前建立（見 init），否則會盖住字。
static lv_obj_t* s_pedal_layer = nullptr;

// §109② 用家「功率和動能回收的漸變效果太亮，暗少少」：端色亮度 ×0.72
//   （§94④ 滿色口徑 255,149,10 輸出／6,210,120 回收）。
// ⚠ 只改端色、**唔改 bg_opa、唔改長度語義**：頂端本来就係純黑，縮端色
//   等比例壓低整條漸變 ⇒ 帶形同位置一字冇改，低功率照舊係一条清晰嘅帶
//   （§94④ 條紅線：唔准返轉用「深淺＝功率」；§115② 把長度由 pw_h[] 階梯改成
//   連續高度，呢條紅線照舊成立——功率仍然只由高度表達，端色恆全飽和）。
//   init 同 runtime 共用呢兩個常量 ⇒ 唔准兩處各寫一份數（會漂）。
static const lv_color_t PW_COL_OUTPUT = lv_color_make(184, 107, 7);
static const lv_color_t PW_COL_REGEN  = lv_color_make(4, 151, 86);
// §121 用家「綠燈嘅顏色暗少少」⇒ 原 (30,255,80) 一次性 ×0.72（§109② 同款手法）
static const lv_color_t TL_COL_GREEN  = lv_color_make(22, 184, 58);

// §95 哨兵告警：全屏閃動三次（視覺已就緒；**觸發閘未接**，見 NaviUI.h 嗰段）
//  466×466 覆蓋層，喺 lv_layer_top ⇒ 任何版面（D／R／P 充電／熄屏前告別圖）都蓋得住。
//  成本口徑：每次翻色＝一次全屏推送，3 閃 = 6 次翻色 = 6 幀；一次性告警可接受，
//  嚴禁逐幀寫 opa（故下面全部用「相位變咗先寫」）。
//  跨核紀律：`~SENT` 由 Core 1 嘅指令任務收到 ⇒ 只准置 `s_sentry_flash_req` 旗標，
//  真正改 LVGL 物件一律喺 TaskDisplay 嘅 update() 內做（同 main.cpp ~SEAM 同一口徑）。
static lv_obj_t* s_sentry_flash = nullptr;
static volatile bool s_sentry_flash_req = false;
static uint32_t s_sentry_flash_t0 = 0;      // 0 = 冇進行中嘅閃動

// 儀錶外圈指示光弧 (AP 藍環、轉向綠弧、6區車門紅弧、左右盲區琥珀色實心弧)
static lv_obj_t* s_arc_ap = nullptr;
static lv_obj_t* s_bsm_arc_l = nullptr;
static lv_obj_t* s_bsm_arc_r = nullptr;
// BSM 紅色漸變帶：
//  466×466 lv_arc 本身食唔到漸變（LVGL 8 嘅 arc 無 bg_grad），而紅線又唔准
//  逐幀動畫大弧 ⇒ 改用「細面積漸變帶」疊喺弧旁邊：每側一個 72×280 嘅自繪物件，
//  由屏緣向內 6 條帶遞淡（LVGL 只用矩形漸變，逐條 lv_draw_rect 一定係凸形，
//  唔觸犯非凸多邊形崩潰紅線）。帶體強度 s_bsm_band_* 只喺變化 ≥25 先失效重繪。
static lv_obj_t* s_bsm_band_l = nullptr;
static lv_obj_t* s_bsm_band_r = nullptr;
static uint8_t   s_bsm_band_l_v = 0;   // 0 = 隱形
static uint8_t   s_bsm_band_r_v = 0;
static uint8_t   s_bsm_band_l_lvl = 0; // 1 = 黃色，2 = 紅色
static uint8_t   s_bsm_band_r_lvl = 0;
// 左右轉向指示專屬局部繪圖盒 (72x280 局部視窗，徹底消除 442x442 巨型髒矩形)
static lv_obj_t* s_turn_l_box = nullptr;
static lv_obj_t* s_turn_r_box = nullptr;
static lv_obj_t* s_arc_door_fl_bg = nullptr;
static lv_obj_t* s_arc_door_fl = nullptr;
static lv_obj_t* s_arc_door_fr_bg = nullptr;
static lv_obj_t* s_arc_door_fr = nullptr;
static lv_obj_t* s_arc_door_rl_bg = nullptr;
static lv_obj_t* s_arc_door_rl = nullptr;
static lv_obj_t* s_arc_door_rr_bg = nullptr;
static lv_obj_t* s_arc_door_rr = nullptr;
static lv_obj_t* s_arc_door_frunk_bg = nullptr;
static lv_obj_t* s_arc_door_frunk = nullptr;
static lv_obj_t* s_arc_door_trunk_bg = nullptr;
static lv_obj_t* s_arc_door_trunk = nullptr;

static void fsd_carpet_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * draw_ctx = lv_event_get_draw_ctx(e);
    // P2:全域淡入淡出閘門 — 光毯整體透明度 0 時直接不繪製（不依賴 hidden 旗標，才能漸隱）
    if (s_fsd_opa == 0) return;
    // 四組圖元逐組計時（只累加，印由 main.cpp 2 s 窗口做）
#if HUD_DEBUG_UI
    const uint32_t t86_t0 = micros();
    uint32_t t86_a = 0, t86_b = 0, t86_c = 0;   // rul/arr 用局部 cumulative（t86_rul/t86_all）
#endif

    // 以 255 為基準把既有常數透明度等比縮放（s_fsd_opa 0..255 ⇒ 全組圖元同步淡入淡出）
    //  近端峰值：底帶 D 80／R 110、邊線 235、標尺 240；遠端一律 = 近端 × FSD_FAR_PCT%
    uint16_t scale = s_fsd_opa;  // 0..255
    auto scale_opa = [scale](lv_opa_t base) -> lv_opa_t {
        uint32_t v = ((uint32_t)base * scale + 127u) / 255u;
        return (lv_opa_t)(v > 255u ? 255u : v);
    };

    lv_draw_rect_dsc_t draw_dsc;
    lv_draw_rect_dsc_init(&draw_dsc);
    // 光毯沿行車方向**由深到淺**漸變 — 近車身最濃、越遠越淡。
    //   段序 i=0 恆為近端（R 檔坐標系已喺 updateFsdGeometry 反轉過），逐段線性降透明度。
    //   遠端一律 = 近端 × FSD_FAR_PCT%：近端峰值不變（守住「近→遠遞淡」嘅層次），
    //   尾端比例由 FSD_FAR_PCT 決定 ⇒ 底帶 80→40／R 110→55、邊線 235→117、標尺 240→120。
    //   要改成「絕對 255→128」就改呢個百分比同近端峰值。
    const uint8_t FSD_FAR_PCT = 50;
    const lv_opa_t opa_near = s_fsd_is_r ? 110 : 80;   // 近端峰值（R 比 D 濃）
    const lv_opa_t opa_far  = (lv_opa_t)((uint32_t)opa_near * FSD_FAR_PCT / 100u);
    const lv_color_t carpet_col = s_fsd_is_r ? lv_color_make(255, 30, 56)
                                             : lv_color_make(0x00, 0xD2, 0xFF);
    draw_dsc.bg_color = carpet_col;

    // 1. 半透明多邊形光毯
    //   呢度**唔准**合併成「一條 42 點封閉輪廓」去削幀成本：LVGL 8.3 嘅
    //   `lv_draw_sw_polygon` 只對**凸**多邊形正確（佢逐行用
    //   `i_next_left = i_prev_left + 1`／`i_next_right = i_prev_right - 1` 推遮罩，
    //   靠 `mask_cnt == point_cnt` 收工；非凸／自交嘅彎帶會一直加 mask 而 `mask_cnt`
    //   唔齊 ⇒ `mp_next` 寫出 `point_cnt` 份嘅 mem_buf 之外 ⇒ 函數指標被寫爆 ⇒
    //   Core 0 `Guru Meditation (InstrFetchProhibited)`）。光毯帶係彎的 ⇒ 天生非凸
    //   ⇒ 只有「每段一個凸梯形」先可以用呢條 API。
    //   已知未修嘅外觀偏差：相鄰兩段共用邊嘅 1 px 抗鋸齒被混合兩次 ⇒ 每 ~23 px
    //   一條較亮橫縫（模擬器 `visual.fsd_path` 用單條 path fill，canvas/SVG 支援非凸，
    //   所以呢條縫只喺實機睇到）。要消縫唔准改做單邊多邊形，要改就做「段與段之間
    //   預留內縮」之類仍然凸嘅畫法，再目視覆核。
    //   同時唔准用「為削延遲而關撕裂」嘅手法（紅線：full_refresh 必須留 1），
    //   亦唔准把光毯改成唔畫 —— 佢係 R 檔/低速引導功能本體。
    for (int i = 0; i < FSD_SAMPLES; i++) {
        lv_point_t quad[4];
        quad[0] = s_fsd_pts_l[i];
        quad[1] = s_fsd_pts_r[i];
        quad[2] = s_fsd_pts_r[i + 1];
        quad[3] = s_fsd_pts_l[i + 1];
        // 漸變：每段獨立 opa（仍係逐段凸梯形，唔觸犯  非凸崩潰紅線）
        draw_dsc.bg_opa = scale_opa((lv_opa_t)(opa_near -
            (uint32_t)(opa_near - opa_far) * (uint32_t)i / (uint32_t)(FSD_SAMPLES - 1)));
        lv_draw_polygon(draw_ctx, &draw_dsc, quad, 4);
    }
#if HUD_DEBUG_UI
    t86_a = micros() - t86_t0;                 // quad：20 個逐段凸梯形
#endif

    // 2. 兩側霓虹外邊緣線（與光毯完全同一坐標系，100% 貼合絕對不走位）
    //  線都逐段落 opa ⇒ 近端濃、遠端淡，同底帶用同一條插值曲線，視覺先連得埋。
    lv_draw_line_dsc_t edge_dsc;
    lv_draw_line_dsc_init(&edge_dsc);
    edge_dsc.width = 3;
    edge_dsc.round_start = 1;
    edge_dsc.round_end = 1;
    edge_dsc.color = s_fsd_is_r ? lv_color_make(255, 59, 48) : lv_color_make(0x00, 0xFF, 0xFF);

    // 邊線／標尺嘅遠端一律 = 近端 × FSD_FAR_PCT%（同底帶同一條曲線，先連得埋）
    const lv_opa_t edge_near = 235;
    const lv_opa_t edge_far  = (lv_opa_t)((uint32_t)edge_near * FSD_FAR_PCT / 100u);
    auto seg_opa = [](lv_opa_t near_v, lv_opa_t far_v, int i) -> lv_opa_t {
        return (lv_opa_t)(near_v - (uint32_t)(near_v - far_v) * (uint32_t)i / (uint32_t)(FSD_SAMPLES - 1));
    };

    for (int i = 0; i < FSD_SAMPLES; i++) {
        edge_dsc.opa = scale_opa(seg_opa(edge_near, edge_far, i));
        lv_draw_line(draw_ctx, &edge_dsc, &s_fsd_pts_l[i], &s_fsd_pts_l[i + 1]);
        lv_draw_line(draw_ctx, &edge_dsc, &s_fsd_pts_r[i], &s_fsd_pts_r[i + 1]);
    }
#if HUD_DEBUG_UI
    t86_b = micros() - t86_t0;                 // edge：40 條邊線（含 80 個 round cap）
    t86_c = t86_b;                             // 冇中心引導線圖元 ⇒ ctr 恆 0（欄位保留）
#endif

    // 3. 中心引導線：呢組圖元唔畫（無 lv_draw_line 呼叫）。
    //    `s_fsd_pts_c[]` 本身**唔准刪**：箭嘴嘅切線錨點同 `updateFsdGeometry` 嘅
    //    幾何都以中心線為軸 ⇒ 係「唔繪製」，唔係「唔存在」。
    //    `[FSD86]` 嘅 `ctr=` 欄位照留（恆 0）：「有呢欄但係 0」先係冇呢組圖元嘅正面證據，
    //    走數會同「後綴根本冇編譯入映像」嗰類假綠混淆。

    // 4. 5 道橫向距離標尺
    const lv_color_t r_colors[5] = {
        lv_color_make(255, 30, 56),
        lv_color_make(239, 68, 68),
        lv_color_make(245, 158, 11),
        lv_color_make(251, 191, 36),
        lv_color_make(56, 189, 248)
    };
    const lv_color_t d_colors[5] = {
        lv_color_make(0x00, 0xE5, 0xFF),
        lv_color_make(0x38, 0xBD, 0xF8),
        lv_color_make(0x00, 0xB4, 0xFF),
        lv_color_make(0x00, 0x90, 0xFF),
        lv_color_make(0x00, 0x66, 0xCC)
    };
    lv_draw_line_dsc_t cross_dsc;
    lv_draw_line_dsc_init(&cross_dsc);
    cross_dsc.round_start = 1;
    cross_dsc.round_end = 1;

    for (int k = 0; k < 5; k++) {
        cross_dsc.width = (k < 3) ? 2 : 1;
        cross_dsc.color = s_fsd_is_r ? r_colors[k] : d_colors[k];
        // 標尺都跟行車方向遞淡；：遠端一律 = 近端 × FSD_FAR_PCT%（240→120）
        cross_dsc.opa = scale_opa(seg_opa(240, (lv_opa_t)((uint32_t)240 * FSD_FAR_PCT / 100u),
                                          k * (FSD_SAMPLES - 1) / 4));
        lv_draw_line(draw_ctx, &cross_dsc, &s_fsd_cross_pts[k][0], &s_fsd_cross_pts[k][1]);
    }
#if HUD_DEBUG_UI
    const uint32_t t86_rul = micros() - t86_t0;  // rul 組累計到此
#endif

    // 5. ★：尾端兩層 **V 形箭嘴**
    //  指向行車方向。要點全部照紅線嚟：
    //  · 用 `lv_draw_line`（同邊線／中心線同一條 API）⇒ 天生凸、唔碰 `lv_draw_polygon`
    // 嗰個非凸崩潰路徑，亦唔把光毯改成唔畫（佢仍係 R／低速引導本體）。
    //  · 5 個錨點全部喺 `updateFsdGeometry` 預算（含圓幕回溯、切線方向、直行時頂點
    //  內縮 14px 免俾 y=0 嗰個切點削走）⇒ 呢度每幀只做 4 次 draw_line，零三角函數。
    //  · 前排 opa 150／後排 78（都經 `scale_opa` 跟淡入淡出）：比邊線近端 235 淡 ⇒
    // 「近→遠遞淡」嘅層次照守，只係喺最尾一格比條尾濃返嚟，先至讀到方向。
    //  · 成本獨立落 `[FSD86] arr=` 欄 ⇒「加咗箭嘴會唔會更卡」有數答，唔靠直覺。
    if (s_fsd_arrow_valid) {
        lv_draw_line_dsc_t arrow_dsc;
        lv_draw_line_dsc_init(&arrow_dsc);
        arrow_dsc.width = 6;
        arrow_dsc.round_start = 1;
        arrow_dsc.round_end = 1;
        arrow_dsc.color = s_fsd_is_r ? lv_color_make(255, 92, 84)
                                     : lv_color_make(0x7F, 0xE8, 0xFF);
        arrow_dsc.opa = scale_opa((lv_opa_t)200);
        const lv_point_t& t = s_fsd_arrow[0];
        lv_draw_line(draw_ctx, &arrow_dsc, &s_fsd_arrow[1], &t);
        lv_draw_line(draw_ctx, &arrow_dsc, &s_fsd_arrow[2], &t);
    }
#if HUD_DEBUG_UI
    // 五組圖元計時匯總（cumulative ⇒ 逐組相減先係各自成本）。
    // clip 面積 = LVGL 俾呢個物件嘅實際繪製窗口（之後喺 partial 場景先至有意義，
    //  full_refresh=1 之下恆等整屏，所以呢欄主要用嚟核對「光毯有幾多次真係畫到嘢」。）
    {
        const uint32_t t86_all = micros() - t86_t0;
        const lv_area_t* c86 = draw_ctx->clip_area;
        uint32_t px86 = 0;
        if (c86 && c86->x2 >= c86->x1 && c86->y2 >= c86->y1) {
            px86 = (uint32_t)(c86->x2 - c86->x1 + 1) * (uint32_t)(c86->y2 - c86->y1 + 1);
        }
        naviui_fsd_draw_add_86(t86_a,
                               t86_b - t86_a,
                               t86_c - t86_b,
                               t86_rul - t86_c,
                               t86_all - t86_rul,   // arr：尾部箭嘴（4 條 line）
                               px86);
    }
#endif
}

// ：BSM 漸變帶繪製（左/右共用，靠 user_data 分辨方向）。
//  6 條 12 px 寬豎帶，由屏緣向內遞淡；只使用 lv_draw_rect（凸形，安全）。
//  顏色跟級別：1 = 黃色，2 = 紅色。
static void bsm_band_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * draw_ctx = lv_event_get_draw_ctx(e);
    lv_obj_t * obj = lv_event_get_target(e);
    const bool left = (lv_event_get_user_data(e) != nullptr);
    const uint8_t v = left ? s_bsm_band_l_v : s_bsm_band_r_v;
    if (v == 0) return;                       // 冇盲區 ⇒ 完全唔畫（物件隱藏，呢度係雙保險）
    const uint8_t lvl = left ? s_bsm_band_l_lvl : s_bsm_band_r_lvl;

    const lv_coord_t w = lv_obj_get_width(obj);
    const lv_coord_t h = lv_obj_get_height(obj);
    const int BANDS = 6;
    const lv_coord_t bw = w / BANDS;          // 12 px

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.border_width = 0;
    dsc.shadow_width = 0;
    // 級別 1 = 橙（§117⑥），級別 2 = 紅色
    dsc.bg_color = (lvl >= 2) ? lv_color_make(255, 30, 56)
                              : lv_color_make(255, 165, 0);

    for (int i = 0; i < BANDS; i++) {
        // i=0 永遠係「最貼屏緣」嗰條：opa 最濃；向內逐條衰減 ⇒ 漸變由外到內
        const uint32_t fall = (uint32_t)v * (uint32_t)(BANDS - i) / (uint32_t)BANDS;
        if (fall == 0) continue;
        dsc.bg_opa = (lv_opa_t)(fall > 255u ? 255u : fall);
        lv_area_t area;
        lv_coord_t x0 = left ? (i * bw) : (w - (i + 1) * bw);
        area.x1 = obj->coords.x1 + x0;
        area.x2 = area.x1 + bw - 1;
        area.y1 = obj->coords.y1;
        area.y2 = obj->coords.y2;
        lv_draw_rect(draw_ctx, &dsc, &area);
    }
}

// 帶體強度改變才失效（≥25 死區）；細面積 ⇒ 唔會變成全螢幕重繪。
static void navi_set_bsm_band(bool left, uint8_t v, uint8_t lvl)
{
    uint8_t* cache   = left ? &s_bsm_band_l_v   : &s_bsm_band_r_v;
    uint8_t* cache_l = left ? &s_bsm_band_l_lvl : &s_bsm_band_r_lvl;
    lv_obj_t* obj    = left ? s_bsm_band_l       : s_bsm_band_r;
    if (!obj) return;
    bool changed = (abs((int)v - (int)*cache) >= 25 && (*cache == 0) == (v == 0)) ||
                   (lvl != *cache_l);
    if (!changed) return;
    *cache = v;
    *cache_l = lvl;
    if (v == 0) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else { navi_show(obj); lv_obj_invalidate(obj); }
}

// P 檔充電版面：環上漸變動態（流水點座標表已連同 6 粒點刪除）

static void updateFsdGeometry(float steeringAngleDeg, bool isR) {
    // §132 方案 A：260 做**曲率分母**（唔再兼做 clamp，見下面 §138）。舊口徑下
    //  `dx=(1−cos Kt)/K` 嘅 cos 平尾攤到 ±360 ⇒ 中段變薄——同式實算（S=12、D 檔、
    //  帶左緣 `x=233+dx−80·cos(Kt)`、逐 1° 差分）：
    //    · 舊 ±360：屏 mid（t=0.5）0.156–0.196 px/°、遠端（t=1）0.62–0.69 px/°；
    //      −360..−250 成 110° 行程 mid 處淨係郁 **11.7 px**（平均 0.106 px/°，即
    //      打多 10° 先跨得一粒像素）⇒ 用家所報「−360 至 −250 冇角度變化」係**幾何
    //      構造**問題，唔係渲染／卡幀。
    //    · 分母 260：mid 0.215–0.271 px/°、遠端 0.86–0.95 px/°（兩端都 ≈×1.4 且全段
    //      近似線性）；0..260 總位移 63.9 px ＝ 舊 0..360 嘅總位移 ⇒ 冇加幾何範圍，
    //      只係將晒範圍壓返入用得到嘅舵角區間。
    // §138（用家實測回報「270..360 光毯都冇郁」）：§132 連帶落嘅 ±260 clamp 把
    //  260..355 釘成**設計上嘅滿舵平台**，而實車 lock-to-lock 真係會打落呢段 ⇒ 喺用家
    //  眼入面就係死區（實算 0.000 px/°）。修法係**拆開兩件事**，唔係把 260 改大：
    //    · 260 繼續只做曲率分母 ⇒ 中段增益 0.217 px/° 一格唔郁（§132 戰果保留）；
    //    · `FSD_STEER_CEIL_DEG 360` 只做訊號衛生閘（防 corrupt 舵角把光毯彎到反轉），
    //      彎度照 260 條斜率一路長到 76.2°（360 處），260..360 唔再見頂。
    //  同式再量（圓幕可見域質心、arc-length 加權、400 段採樣）：
    //    · 0..260＝0.217 px/°（同 §132 逐位一致）；
    //    · 260..360＝**0.153 px/°、淨移 15.3 px、逐档單調** ⇒ 尾段由死區變返「薄但跟手」；
    //    · 360 處中心線遠端 x=−33.7（出圓幕），帶緣 39 個取樣點仍有 30 個可見、可見
    //      bbox x 39..239 全部喺屏內 ⇒ 出界只係最遠一格，冇新增push 面積風險。
    //  ⚠ 兩邊閘必須**同值同源**（本函數＋`update` 入面 `raw_angle` 嗰兩行）：目標空間窄過
    //    幾何空間 ⇒ 回舵頭 1–2 幀冇幾何變化，正正係 §132 立條規則嘅原因，唔准拆。
    //  歷史：±540（滿舵只得 66% 彎度）→ ±360（實測 lock-to-lock）→ §132 260（實用滿舵
    //    ＋死區）→ §138（260 留做斜率、360 留做範圍）。
    float angle = steeringAngleDeg;
    if (angle < -FSD_STEER_CEIL_DEG) angle = -FSD_STEER_CEIL_DEG;
    if (angle >  FSD_STEER_CEIL_DEG) angle =  FSD_STEER_CEIL_DEG;

    const float xCenter = 233.0f;
    const float yBottom = 466.0f;
    const float yTop = 0.0f;            // 上下完全貼邊，上方不留白
    const float height = 466.0f;        // 全屏高度
    const float halfW = 80.0f;          // 寬度 160.0f（66→80 加寬光毯）

    const float maxHeadingRad = 55.0f * 3.14159265f / 180.0f;   // 40→55，實車睇「彎度唔夠」
    // §138：本行斜率（55°/260°＝0.2115 °/°）係 §132 嘅全部成果，唔准郁；改咗嘅只係
    //  輸入範圍 ⇒ `maxHeadingRad` 而家嘅語義係「260° 處嘅彎度」，唔再係「滿舵最大彎」
    //  （360° 處實際 76.2°）。
    const float K = (angle / FSD_PRACTICAL_LOCK_DEG) * maxHeadingRad;

    for (int i = 0; i <= FSD_SAMPLES; i++) {
        float t = (float)i / (float)FSD_SAMPLES;
        float cx, cy, nx, ny;

        if (fabsf(K) < 0.001f) {
            cx = xCenter;
            cy = isR ? (yTop + t * height) : (yBottom - t * height);
            nx = -1.0f;
            ny = 0.0f;
        } else {
            float dx = (1.0f - cosf(K * t)) / K * height;
            float dy = sinf(K * t) / K * height;
            cx = xCenter + dx;
            cy = isR ? (yTop + dy) : (yBottom - dy);

            float tx = sinf(K * t);
            float ty = isR ? cosf(K * t) : -cosf(K * t);
            if (isR) {
                nx = -ty;
                ny = tx;
            } else {
                nx = ty;
                ny = -tx;
            }
        }

        s_fsd_pts_c[i].x = (lv_coord_t)roundf(cx);
        s_fsd_pts_c[i].y = (lv_coord_t)roundf(cy);
        s_fsd_pts_l[i].x = (lv_coord_t)roundf(cx + halfW * nx);
        s_fsd_pts_l[i].y = (lv_coord_t)roundf(cy + halfW * ny);
        s_fsd_pts_r[i].x = (lv_coord_t)roundf(cx - halfW * nx);
        s_fsd_pts_r[i].y = (lv_coord_t)roundf(cy - halfW * ny);
    }

    // 5 道橫向距離標尺
    // §130：舊硬編碼 {3,7,11,15,18}／反序係喺 FSD_SAMPLES=20 逐個手挑嘅位，
    //   12 樣下 15/18 直接出界。改食同渲染端（fsd_cv_line 嗰度）一致嘅比例式
    //   idx = 3 + k·(FSD_SAMPLES−1−3)/4 ⇒ D：{3,5,7,9,11}／R 倒轉。
    //   起點留 3（唔用 0/1）：近端頭兩格喺屏緣切點／圓幕削邊區，標尺擺落去會似斷咗。
    const int FSD_X_IDX_LAST = FSD_SAMPLES - 1;              // 11
    int cross_idx_d[5], cross_idx_r[5];
    for (int k = 0; k < 5; k++) {
        const int idx = 3 + k * (FSD_X_IDX_LAST - 3) / 4;
        cross_idx_d[k] = idx;
        cross_idx_r[4 - k] = idx;                            // R 檔倒轉（段序 i=0 恆近端）
    }
    const int* c_idx = isR ? cross_idx_r : cross_idx_d;
    for (int k = 0; k < 5; k++) {
        int idx = c_idx[k];
        s_fsd_cross_pts[k][0] = s_fsd_pts_l[idx];
        s_fsd_cross_pts[k][1] = s_fsd_pts_r[idx];
    }

    // 尾部方向箭嘴錨點（由遠端逐步回溯，直到成組箭嘴完全返入圓幕可繪區）。
    //  點解要回溯：圓幕唔係方幕——D 檔直行時遠端中心點本身就喺 y=0（`yBottom−height`），
    //  圓幕喺 y=0 得返 x=233 一個切點 ⇒ 直接擺頂點會俾人削走個尖；更大舵時（實測
    //  ±360° 遠端中心 r≈265 >233）成條尾已經出圈，箭嘴要嘛回溯到仲可見嘅段。
    //  取 r ≤ **226** 作門檻：面板半徑 233 減咗線寬 4／圓帽／抗鋸齒嘅 7px 餘裕，
    //  即「畫到嘅每一粒像素都真係喺屏上」，唔係「中心點啱好喺圈內」。
    //  枱架實算（舊 FSD_SAMPLES=20 口徑）：0°/90°/120° 都揀到 idx=20（maxArrow r 219–223），
    //  180°/240°/300° 退到 idx=19，360° 退到 idx=18（maxArrow r ≤ 204）⇒ 最細只係
    //  比光毯尾短一格，視覺上仍然係「條尾收喺一個箭嘴」。§130 落 12 後搜索域自動
    //  變 idx=12..3，同一門檻（r≤226）語義唔變——格數偏粗一格屬預期代價。
    s_fsd_arrow_valid = false;
    for (int idx = FSD_SAMPLES; idx >= 3; idx--) {
        float ux = (float)s_fsd_pts_c[idx].x - (float)s_fsd_pts_c[idx - 1].x;
        float uy = (float)s_fsd_pts_c[idx].y - (float)s_fsd_pts_c[idx - 1].y;
        float ulen = sqrtf(ux * ux + uy * uy);
        if (ulen < 0.5f) {                       // 兩點重合 ⇒ 退回行車軸向
            ux = 0.0f;
            uy = isR ? 1.0f : -1.0f;
            ulen = 1.0f;
        }
        ux /= ulen; uy /= ulen;                  // u = 行車方向（由近端指向外）
        const float vx = -uy, vy = ux;           // v = 橫向
        // 頂點沿切線內縮 14px（直行時就係「唔好黐住 y=0 嗰個切點」）
        const float tipx = (float)s_fsd_pts_c[idx].x - ux * 14.0f;
        const float tipy = (float)s_fsd_pts_c[idx].y - uy * 14.0f;
        lv_point_t cand[3];
        cand[0] = { (lv_coord_t)lroundf(tipx), (lv_coord_t)lroundf(tipy) };
        // 單層加大箭嘴：翼長 42px、張角 30px（舊兩層：26px/20px + 42px/17px）
        const float back = 42.0f;
        const float spread = 30.0f;
        cand[1] = {
            (lv_coord_t)lroundf(tipx - ux * back + vx * spread),
            (lv_coord_t)lroundf(tipy - uy * back + vy * spread) };
        cand[2] = {
            (lv_coord_t)lroundf(tipx - ux * back - vx * spread),
            (lv_coord_t)lroundf(tipy - uy * back - vy * spread) };
        bool fits = true;
        for (int p = 0; p < 3; p++) {
            const float ddx = (float)cand[p].x - 233.0f;
            const float ddy = (float)cand[p].y - 233.0f;
            if (sqrtf(ddx * ddx + ddy * ddy) > 226.0f) { fits = false; break; }
        }
        if (!fits) continue;
        for (int p = 0; p < 3; p++) s_fsd_arrow[p] = cand[p];
        s_fsd_arrow_valid = true;
        break;
    }

    // §99-B：光毯「實際佔咗幾多面積」嘅直測外接矩形。
    // 點解要算：而家 canvas 係 466×466（緩衝 651 KB，每次重繪 `memset` 成個 651 KB ⇒
    //   PSRAM 寫入本身就係 10+ ms 級），下一步收細 canvas／同充電環共用 buffer 要知
    //   收到邊個尺寸。**唔准靠估**（「halfW=80 所以好窄」呢類直觉冇計過滿舵彎曲後嘅
    //   遠端橫移，實測 K=55° 時遠端 cx≈439 已經贴住右邊）。
    // 口徑：所有會被 raster 嘅頂點（左右邊界 21×2 ＋ 箭嘴 3）外接矩形，外扩 3 px，
    //   再 clamp 落面板。成立原因：被畫嘅每一組圖元都係凸四邊形（梯形／由線寬生成嘅
    //   窄帶），而凸多邊形嘅外接矩形＝其頂點外接矩形 ⇒ 唔會漏畫素。
    //   3 px 餘裕 = 最寬圖元（箭嘴 6）之半 ＋ 端頭延長（§129 由 6 收窄：8×8 dither
    //   同圓端帽喺 3 px 內閉合；blit 面積 bbpx 係成幀瓶頸，每省 6 px 邊直接省 blit）。
    //   標尺（寬 2/1）嘅端點本嚟就係 s_fsd_pts_l/r 嘅取樣點 ⇒ 已被左右邊覆蓋。
    // 只算變更時一次（每次幾何重算 1 趟迴圈，~24 個點），逐幀成本可忽略。
    {
        int32_t bx1 = 1000000, by1 = 1000000, bx2 = -1000000, by2 = -1000000;
#define FSD_BB_ACC(px, py) do {                                  \
            const int32_t _ax = (px), _ay = (py);                \
            if (_ax < bx1) bx1 = _ax;                            \
            if (_ax > bx2) bx2 = _ax;                            \
            if (_ay < by1) by1 = _ay;                            \
            if (_ay > by2) by2 = _ay;                            \
        } while (false)
        for (int i = 0; i <= FSD_SAMPLES; i++) {
            FSD_BB_ACC(s_fsd_pts_l[i].x, s_fsd_pts_l[i].y);
            FSD_BB_ACC(s_fsd_pts_r[i].x, s_fsd_pts_r[i].y);
        }
        if (s_fsd_arrow_valid) {
            for (int p = 0; p < 3; p++) FSD_BB_ACC(s_fsd_arrow[p].x, s_fsd_arrow[p].y);
        }
#undef FSD_BB_ACC
        // clamp 到面板：出界嘅部分根本唔會顯示，唔准佢撐大 canvas 尺寸。
        //   y=466（D 檔近端中心喺屏外一格）就係典型——必須收成 465。
        bx1 -= 3; by1 -= 3; bx2 += 3; by2 += 3;   // §129：6→3
        if (bx1 < 0)   bx1 = 0;
        if (by1 < 0)   by1 = 0;
        if (bx2 > 465) bx2 = 465;
        if (by2 > 465) by2 = 465;
        s_fsd_geom_bb.x1 = (lv_coord_t)bx1;
        s_fsd_geom_bb.y1 = (lv_coord_t)by1;
        // 聯集都俾空矩形（bx2<bx1 ⇒ 屏外／尚未算過）佔住：收細只准喺有實數之後做。
        s_fsd_geom_bb.x2 = (lv_coord_t)(bx2 < bx1 ? -1 : bx2);
        s_fsd_geom_bb.y2 = (lv_coord_t)(bx2 < bx1 ? -1 : by2);
#if HUD_DEBUG_UI
        // 窗口聯集＝呢 2 秒内見過嘅最壞情況（收細 canvas 要按最壞，唔係按最斜角嘅一幀）
        if (s_fsd_geom_bb.x2 >= s_fsd_geom_bb.x1) {
            if (s_fsd_geom_bbwin.x2 < s_fsd_geom_bbwin.x1) s_fsd_geom_bbwin = s_fsd_geom_bb;
            else {
                if (s_fsd_geom_bb.x1 < s_fsd_geom_bbwin.x1) s_fsd_geom_bbwin.x1 = s_fsd_geom_bb.x1;
                if (s_fsd_geom_bb.y1 < s_fsd_geom_bbwin.y1) s_fsd_geom_bbwin.y1 = s_fsd_geom_bb.y1;
                if (s_fsd_geom_bb.x2 > s_fsd_geom_bbwin.x2) s_fsd_geom_bbwin.x2 = s_fsd_geom_bb.x2;
                if (s_fsd_geom_bb.y2 > s_fsd_geom_bbwin.y2) s_fsd_geom_bbwin.y2 = s_fsd_geom_bb.y2;
            }
        }
#endif
    }
}

// ============================ 光毯 lv_canvas 渲染器 ============================
// 點解要 canvas：舊 DRAW_MAIN cb 路徑下，光毯物件係 466×466 ⇒ **任何**其他 widget
//   （車速數字／標尺／倒數…）喺重疊區失效，LVGL 都会重新執行成個 cb（實測靜態幀
//   60–85 ms、變更幀 143–227 ms 大部分係光毯自己嘅圖元 raster）。canvas 模式：
//   光毯只喺「幾何／透明度變更」時先重畫 buffer（一次 scanline 直寫），其餘幂
//   LVGL 只做逐像素 alpha 混合 ⇒ cb 成本同「別人失效」嘅幀徹底脫鉤。
// 格式：LV_IMG_CF_TRUE_COLOR_ALPHA（RGB565＋u8 alpha，PSRAM 651 KB）——光毯係
//   半透明體，chroma-key（非黑即實色）表達唔到「半透明疊喺背景上面」，必須帶 alpha。
// 紅線照舊：full_refresh 必須留 1；唔准為削延遲關撕裂／唔畫光毯。
// 已知代價：無抗鋸齒／無圓端帽（邊緣線改以 1 px 端頭延長近似）⇒ 斜邊可能有
//   1 px 階梯；段間共邊唔再双重混合 ⇒ 舊「較亮橫縫」效應同時消失。
static uint32_t s_fsd_paint_px = 0;   // 本次 render 實際寫入像素（[FSD86] clip 欄）

// §107 空間維度：8×8 有序抖動（閾值矩陣同 LVGL lv_draw_sw_dither.c 完全同款，
//   全部元素 = 原矩陣 − 32 ⇒ factor ∈ [-32, 31]）。光毯係「分段定色＋逐段遞減
//   opa」嘅手寫漸變，段界喺 RGB565 量化後就係可見色帶；落 565 之前先按像素
//   真座標偏移，段界打散成細噪點。
//   ⚠ 只在**手寫**量化點用（LVGL 原生 bg_grad 已由 LV_DITHER_GRADIENT 處理）。
static const int8_t kDither8x8[64] = {
    -32,  16, -20,  28, -29,  19, -17,  31,
      0, -16,  12,  -4,   3, -13,  15,  -1,
    -24,  24, -28,  20, -21,  27, -25,  23,
      8,  -8,   4, -12,  11,  -5,   7,  -9,
    -30,  18, -18,  30, -31,  17, -19,  29,
      2, -14,  14,  -2,   1, -15,  13,  -3,
    -22,  26, -26,  22, -23,  25, -27,  21,
     10,  -6,   6, -10,   9,  -7,   5, -11
};

static inline uint8_t dither_clamp8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}
// 抖動後打包 RGB565（x,y 用真座標 ⇒ 同一像素喺任何段都食同一偏移，段界先至打得散）
static inline uint16_t rgb888_dither565(uint8_t r, uint8_t g, uint8_t b, int x, int y) {
    const int8_t f = kDither8x8[(((unsigned)y & 7u) << 3) | ((unsigned)x & 7u)];
    return (uint16_t)(((dither_clamp8((int)r + f) >> 3) << 11) |
                      ((dither_clamp8((int)g + f) >> 2) << 5)  |
                       (dither_clamp8((int)b + f) >> 3));
}

// §123A：色不變、只有 (x,y) 相位變嘅圖元（底帶）⇒ 64 個相位嘅 RGB565 預先算一次，
//   內層像素迴圈改查表，逐粒加減/clamp/位拼全消。輸出同 rgb888_dither565 逐位相同。
static inline void fsd_dither_lut(uint8_t r, uint8_t g, uint8_t b, uint16_t lut[64]) {
    for (int i = 0; i < 64; i++) {
        const int8_t f = kDither8x8[i];
        lut[i] = (uint16_t)(((dither_clamp8((int)r + f) >> 3) << 11) |
                            ((dither_clamp8((int)g + f) >> 2) << 5)  |
                             (dither_clamp8((int)b + f) >> 3));
    }
}

// §123A：src-over 入面兩條「變數除」改定點乘（/255 常數除 gcc 自己會轉乘移位）：
//   · div255：x ≤ 65792 時等同一整數四捨五入除 255（最壞 ±1 LSB，抖動窗口 ±31 吞冇）
//   · recip4096[v]=round(4096/v)，out=num/outA ⇒ (num*inv+2048)>>12（誤差 <1 LSB）
static inline uint32_t fsd_div255(uint32_t x) {
    const uint32_t y = x + 1u;
    return (y + (y >> 8)) >> 8;
}
// §126 順手還債（§123A 嘅 512 B 靜態 LUT 原本落 .bss＝DRAM）：lean env 而家 DRAM 吃緊，
// 呢表改編譯期 const ⇒ 入 flash（DROM），讀路徑經 cache 對純查表同速。值＝(4096+v/2)/v。
static const uint16_t FSD_RECIP4096_TBL[256] = {
    0x0000, 0x1000, 0x0800, 0x0555, 0x0400, 0x0333, 0x02ab, 0x0249, 0x0200, 0x01c7, 0x019a, 0x0174, 0x0155, 0x013b, 0x0125, 0x0111,
    0x0100, 0x00f1, 0x00e4, 0x00d8, 0x00cd, 0x00c3, 0x00ba, 0x00b2, 0x00ab, 0x00a4, 0x009e, 0x0098, 0x0092, 0x008d, 0x0089, 0x0084,
    0x0080, 0x007c, 0x0078, 0x0075, 0x0072, 0x006f, 0x006c, 0x0069, 0x0066, 0x0064, 0x0062, 0x005f, 0x005d, 0x005b, 0x0059, 0x0057,
    0x0055, 0x0054, 0x0052, 0x0050, 0x004f, 0x004d, 0x004c, 0x004a, 0x0049, 0x0048, 0x0047, 0x0045, 0x0044, 0x0043, 0x0042, 0x0041,
    0x0040, 0x003f, 0x003e, 0x003d, 0x003c, 0x003b, 0x003b, 0x003a, 0x0039, 0x0038, 0x0037, 0x0037, 0x0036, 0x0035, 0x0035, 0x0034,
    0x0033, 0x0033, 0x0032, 0x0031, 0x0031, 0x0030, 0x0030, 0x002f, 0x002f, 0x002e, 0x002e, 0x002d, 0x002d, 0x002c, 0x002c, 0x002b,
    0x002b, 0x002a, 0x002a, 0x0029, 0x0029, 0x0029, 0x0028, 0x0028, 0x0027, 0x0027, 0x0027, 0x0026, 0x0026, 0x0026, 0x0025, 0x0025,
    0x0025, 0x0024, 0x0024, 0x0024, 0x0023, 0x0023, 0x0023, 0x0022, 0x0022, 0x0022, 0x0022, 0x0021, 0x0021, 0x0021, 0x0021, 0x0020,
    0x0020, 0x0020, 0x0020, 0x001f, 0x001f, 0x001f, 0x001f, 0x001e, 0x001e, 0x001e, 0x001e, 0x001d, 0x001d, 0x001d, 0x001d, 0x001d,
    0x001c, 0x001c, 0x001c, 0x001c, 0x001c, 0x001b, 0x001b, 0x001b, 0x001b, 0x001b, 0x001b, 0x001a, 0x001a, 0x001a, 0x001a, 0x001a,
    0x001a, 0x0019, 0x0019, 0x0019, 0x0019, 0x0019, 0x0019, 0x0019, 0x0018, 0x0018, 0x0018, 0x0018, 0x0018, 0x0018, 0x0018, 0x0017,
    0x0017, 0x0017, 0x0017, 0x0017, 0x0017, 0x0017, 0x0017, 0x0016, 0x0016, 0x0016, 0x0016, 0x0016, 0x0016, 0x0016, 0x0016, 0x0015,
    0x0015, 0x0015, 0x0015, 0x0015, 0x0015, 0x0015, 0x0015, 0x0015, 0x0014, 0x0014, 0x0014, 0x0014, 0x0014, 0x0014, 0x0014, 0x0014,
    0x0014, 0x0014, 0x0014, 0x0013, 0x0013, 0x0013, 0x0013, 0x0013, 0x0013, 0x0013, 0x0013, 0x0013, 0x0013, 0x0013, 0x0012, 0x0012,
    0x0012, 0x0012, 0x0012, 0x0012, 0x0012, 0x0012, 0x0012, 0x0012, 0x0012, 0x0012, 0x0012, 0x0011, 0x0011, 0x0011, 0x0011, 0x0011,
    0x0011, 0x0011, 0x0011, 0x0011, 0x0011, 0x0011, 0x0011, 0x0011, 0x0011, 0x0010, 0x0010, 0x0010, 0x0010, 0x0010, 0x0010, 0x0010,
};
static inline const uint16_t* fsd_recip4096(void) {
    return FSD_RECIP4096_TBL;
}

static inline void fsd_cv_px(int x, int y, uint8_t r, uint8_t g, uint8_t b, uint16_t a) {
    if (a == 0 || x < 0 || x > 465 || y < 0 || y > 465) return;
    if (a > 255) a = 255;

    // §117①②：還返真 alpha（straight alpha）。§108 把顏色 pre-multiply 落純黑＋
    //   強制 alpha=255 ⇒ 成條光毯連最淡嘅底帶都係「實色黑像素」，blit 時完全唔透出
    //   背景圖——實車所見「背景唔係半透明」＋「撕裂」（半透明區變黑洞食穿背景，
    //   邊界睇落像整塊撕走）。LVGL software blend 嘅截斷色階由 §107 抖動繼續壓住。
    uint8_t* p = s_fsd_cbuf + ((size_t)y * 466u + (size_t)x) * 3u;
    const uint16_t da = p[2];
    if (da == 0) {                       // 目的透明 ⇒ 直接落色（fast path，絕大部分像素）
        const uint16_t c565 = rgb888_dither565(r, g, b, x, y);
        p[0] = (uint8_t)(c565 & 0xFFu);
        p[1] = (uint8_t)(c565 >> 8);
        p[2] = (uint8_t)a;
        s_fsd_paint_px++;
        return;
    }
    // 兩段重疊先會行到呢度：straight-alpha src-over
    //   outA = a + da·(1−a)；outC = (srcC·a + dstC·da·(1−a)) / outA
    // §123A：/255 用 fsd_div255、/outA 用 recip4096 定點乘取代硬除法（見上註解）
    const uint32_t ia   = 255u - a;
    const uint32_t wda  = fsd_div255((uint32_t)da * ia);       // da·(1−a)/255
    const uint32_t outA = a + wda;
    const uint16_t dc565 = (uint16_t)(p[0] | (p[1] << 8));
    const uint32_t dr = ((dc565 >> 11) * 255u + 15u) / 31u;
    const uint32_t dg = ((((dc565 >> 5) & 0x3Fu) * 255u + 31u) / 63u);
    const uint32_t db = ((dc565 & 0x1Fu) * 255u + 15u) / 31u;
    const uint32_t inv = fsd_recip4096()[outA > 255u ? 255u : outA];
    const uint32_t out_r = (((uint32_t)r * a + dr * wda + (outA >> 1)) * inv + 2048u) >> 12;
    const uint32_t out_g = (((uint32_t)g * a + dg * wda + (outA >> 1)) * inv + 2048u) >> 12;
    const uint32_t out_b = (((uint32_t)b * a + db * wda + (outA >> 1)) * inv + 2048u) >> 12;
    // §107：混色路徑照抖（段界主要出現喺呢度——兩段重疊先會行到 src-over）
    const uint16_t c565 = rgb888_dither565(dither_clamp8((int)out_r),
                                           dither_clamp8((int)out_g),
                                           dither_clamp8((int)out_b), x, y);
    p[0] = (uint8_t)(c565 & 0xFFu);
    p[1] = (uint8_t)(c565 >> 8);
    p[2] = (uint8_t)outA;
    s_fsd_paint_px++;
}

// 凸四邊形 scanline 填充（頂點像素中心 y+0.5 取交會；半開區間防重覆行）。
//   光毯梯形、邊線窄帶、標尺、箭嘴全部以凸四邊形表達 ⇒ 唔碰 lv_draw_sw_polygon
//   非凸崩潰路徑（呢度根本冇用 LVGL 圖元，純手寫）。
static void fsd_cv_poly(const lv_point_t pts[4], lv_color_t col, uint16_t a) {
    if (a == 0) return;
    int16_t ymin = pts[0].y, ymax = pts[0].y;
    for (int k = 1; k < 4; k++) {
        if (pts[k].y < ymin) ymin = pts[k].y;
        if (pts[k].y > ymax) ymax = pts[k].y;
    }
    if (ymax < ymin) return;
    const uint8_t r8 = (uint8_t)((col.ch.red * 255u + 15u) / 31u);
    const uint8_t g8 = (uint8_t)((col.ch.green * 255u + 31u) / 63u);
    const uint8_t b8 = (uint8_t)((col.ch.blue * 255u + 15u) / 31u);
    for (int y = ymin; y <= ymax; y++) {
        const float yc = (float)y + 0.5f;
        float xa = 1e9f, xb = -1e9f;
        for (int e = 0; e < 4; e++) {
            const lv_point_t& p = pts[e];
            const lv_point_t& q = pts[(e + 1) & 3];
            if ((p.y < yc && q.y >= yc) || (q.y < yc && p.y >= yc)) {
                const float t = (yc - (float)p.y) / ((float)q.y - (float)p.y);
                const float x = (float)p.x + t * ((float)q.x - (float)p.x);
                if (x < xa) xa = x;
                if (x > xb) xb = x;
            }
        }
        if (xa > xb) continue;
        const int x0 = (int)ceilf(xa - 0.5f);
        const int x1 = (int)floorf(xb - 0.5f);
        for (int x = x0; x <= x1; x++) fsd_cv_px(x, y, r8, g8, b8, a);
    }
}

// §123A：底帶專屬「純寫入」scanline（唔讀 PSRAM、唔做逐粒 RGB 運算）。
//   baseline 實數：ms/cb=32 入面底帶 quad=27ms——每粒像素都要先讀 3 -byte PSRAM 像素攞 da，
//   先至行到 da==0 快路；而底帶嘅 da==0 其實係**構造保證**，讀咗等於白讀：
//   ① 重畫前已對 `dirty_prev ∪ geom_bb` memset(0)；
//   ② 底帶頂點全部計入 geom_bb 外接矩形（凸多邊形像素覆蓋 ⊂ 頂點矩形 ⊂ clear 區）；
//   ③ 底帶係第一層圖元，同層段與段共邊用半開區間唔重疊。
//   ⇒ 前提任何一條被改（例如 clear 區收細、底帶改疊喺其他層上面），呢條快路必須廢。
//   內層只剩查表＋連續位址寫，一行寫完先累加一次 clip 計數。
static void fsd_cv_poly_wo(const lv_point_t pts[4], const uint16_t lut[64], uint8_t a) {
    if (a == 0) return;
    int16_t ymin = pts[0].y, ymax = pts[0].y;
    for (int k = 1; k < 4; k++) {
        if (pts[k].y < ymin) ymin = pts[k].y;
        if (pts[k].y > ymax) ymax = pts[k].y;
    }
    if (ymin < 0)   ymin = 0;
    if (ymax > 465) ymax = 465;
    if (ymax < ymin) return;
    for (int y = ymin; y <= ymax; y++) {
        const float yc = (float)y + 0.5f;
        float xa = 1e9f, xb = -1e9f;
        for (int e = 0; e < 4; e++) {
            const lv_point_t& p = pts[e];
            const lv_point_t& q = pts[(e + 1) & 3];
            if ((p.y < yc && q.y >= yc) || (q.y < yc && p.y >= yc)) {
                const float t = (yc - (float)p.y) / ((float)q.y - (float)p.y);
                const float x = (float)p.x + t * ((float)q.x - (float)p.x);
                if (x < xa) xa = x;
                if (x > xb) xb = x;
            }
        }
        if (xa > xb) continue;
        int x0 = (int)ceilf(xa - 0.5f);
        int x1 = (int)floorf(xb - 0.5f);
        if (x0 < 0)   x0 = 0;
        if (x1 > 465) x1 = 465;
        if (x1 < x0) continue;
        uint8_t* row = s_fsd_cbuf + ((size_t)y * 466u + (size_t)x0) * 3u;
        const unsigned yphase = ((unsigned)y & 7u) << 3;
        for (int x = x0; x <= x1; x++) {
            const uint16_t c = lut[yphase | ((unsigned)x & 7u)];
            row[0] = (uint8_t)(c & 0xFFu);
            row[1] = (uint8_t)(c >> 8);
            row[2] = a;
            row += 3;
        }
        s_fsd_paint_px += (uint32_t)(x1 - x0 + 1);
    }
}

// 寬度 w 嘅「線」⇒ 垂直偏移組成嘅窄四邊形；端頭各沿方向延長 1 px 近似圓帽。
static void fsd_cv_line(const lv_point_t* p0, const lv_point_t* p1, int w,
                        lv_color_t col, uint16_t a) {
    if (a == 0) return;
    float dx = (float)(p1->x - p0->x), dy = (float)(p1->y - p0->y);
    const float len = sqrtf(dx * dx + dy * dy);
    if (len < 0.5f) return;
    const float ux = dx / len, uy = dy / len;
    dx = p1->x + ux - p0->x + uy * 0.5f;      // 延長後嘅方向向量（含 0.5 半像素補償）
    dy = p1->y + uy - p0->y - ux * 0.5f;
    const float vx = -dy, vy = dx;            // 延長線嘅垂直向量（未歸一）
    const float vlen = sqrtf(vx * vx + vy * vy);
    if (vlen < 0.01f) return;
    const float hw = (float)w * 0.5f;
    const float ox = vx / vlen * hw, oy = vy / vlen * hw;
    const lv_point_t sx = { (lv_coord_t)(p0->x - ux), (lv_coord_t)(p0->y - uy) };
    const lv_point_t ex = { (lv_coord_t)(p1->x + ux), (lv_coord_t)(p1->y + uy) };
    const lv_point_t quad[4] = {
        { (lv_coord_t)lroundf((float)sx.x + ox), (lv_coord_t)lroundf((float)sx.y + oy) },
        { (lv_coord_t)lroundf((float)ex.x + ox), (lv_coord_t)lroundf((float)ex.y + oy) },
        { (lv_coord_t)lroundf((float)ex.x - ox), (lv_coord_t)lroundf((float)ex.y - oy) },
        { (lv_coord_t)lroundf((float)sx.x - ox), (lv_coord_t)lroundf((float)sx.y - oy) },
    };
    fsd_cv_poly(quad, col, a);
}

// 成幀重畫：順序／參數完全對齊 fsd_carpet_draw_cb（底帶→邊線→標尺→箭嘴；
//   中心引導線照舊唔畫）。只准喺「opa 或幾何變更」時呼叫。
static void fsd_canvas_render(void) {
    if (!s_fsd_cbuf || s_fsd_opa == 0) return;
    s_fsd_paint_px = 0;

    // §108 Step 1：局部 bbox 清零（取代全屏 651KB memset）
    // 點解要聯集：上一幀畫過嘅區域（s_fsd_dirty_prev）必須抹走先唔會有殘影；
    //   這一幀將會畫嘅區域（s_fsd_geom_bb）必須先清零先可以落新像素。
    //   只清 union ⇒ 大部分靜態幀只需清 132×466 ≈ 61KB（原 651KB 嘅 9.4%）。
    lv_area_t clear_bb = s_fsd_geom_bb;
    if (s_fsd_dirty_prev.x2 >= s_fsd_dirty_prev.x1) {
        if (s_fsd_dirty_prev.x1 < clear_bb.x1) clear_bb.x1 = s_fsd_dirty_prev.x1;
        if (s_fsd_dirty_prev.y1 < clear_bb.y1) clear_bb.y1 = s_fsd_dirty_prev.y1;
        if (s_fsd_dirty_prev.x2 > clear_bb.x2) clear_bb.x2 = s_fsd_dirty_prev.x2;
        if (s_fsd_dirty_prev.y2 > clear_bb.y2) clear_bb.y2 = s_fsd_dirty_prev.y2;
    }
    if (clear_bb.x2 >= clear_bb.x1 && clear_bb.y2 >= clear_bb.y1) {
        const int row_bytes = (clear_bb.x2 - clear_bb.x1 + 1) * 3;
        for (int y = clear_bb.y1; y <= clear_bb.y2; y++) {
            uint8_t* row = s_fsd_cbuf + ((size_t)y * 466u + (size_t)clear_bb.x1) * 3u;
            memset(row, 0, row_bytes);
        }
    }
#if HUD_DEBUG_UI
    const uint32_t t86_t0 = micros();
    uint32_t t86_a = 0, t86_b = 0, t86_c = 0, t86_rul = 0;
#endif
    const uint16_t scale = s_fsd_opa;
    auto scale_opa = [scale](lv_opa_t base) -> uint16_t {
        return (uint16_t)(((uint32_t)base * scale + 127u) / 255u);
    };
    const uint8_t FSD_FAR_PCT = 50;
    const lv_opa_t opa_near = s_fsd_is_r ? 110 : 80;
    const lv_opa_t opa_far = (lv_opa_t)((uint32_t)opa_near * FSD_FAR_PCT / 100u);
    const lv_color_t carpet_col = s_fsd_is_r ? lv_color_make(255, 30, 56)
                                             : lv_color_make(0x00, 0xD2, 0xFF);
    auto seg_opa = [](lv_opa_t near_v, lv_opa_t far_v, int i) -> lv_opa_t {
        return (lv_opa_t)(near_v - (uint32_t)(near_v - far_v) * (uint32_t)i / (uint32_t)(FSD_SAMPLES - 1));
    };

    // §123A：底帶色喺成幀內恆定（只有逐段 opa 變）⇒ 64 相位 dither LUT 每幀算一次
    const uint16_t carpet_r8 = (uint8_t)((carpet_col.ch.red * 255u + 15u) / 31u);
    const uint16_t carpet_g8 = (uint8_t)((carpet_col.ch.green * 255u + 31u) / 63u);
    const uint16_t carpet_b8 = (uint8_t)((carpet_col.ch.blue * 255u + 15u) / 31u);
    uint16_t carpet_lut[64];
    fsd_dither_lut((uint8_t)carpet_r8, (uint8_t)carpet_g8, (uint8_t)carpet_b8, carpet_lut);

    for (int i = 0; i < FSD_SAMPLES; i++) {           // 1. 底帶：FSD_SAMPLES 個逐段凸梯形（§130＝12）
        const lv_point_t quad[4] = { s_fsd_pts_l[i], s_fsd_pts_r[i],
                                     s_fsd_pts_r[i + 1], s_fsd_pts_l[i + 1] };
        fsd_cv_poly_wo(quad, carpet_lut,
                       (uint8_t)scale_opa(seg_opa(opa_near, opa_far, i)));
    }
#if HUD_DEBUG_UI
    t86_a = micros() - t86_t0;
#endif

    const lv_color_t edge_col = s_fsd_is_r ? lv_color_make(255, 59, 48)
                                           : lv_color_make(0x00, 0xFF, 0xFF);
    const lv_opa_t edge_near = 235;
    const lv_opa_t edge_far = (lv_opa_t)((uint32_t)edge_near * FSD_FAR_PCT / 100u);
    for (int i = 0; i < FSD_SAMPLES; i++) {           // 2. 兩側霓虹邊線（寬 3）
        const uint16_t a = scale_opa(seg_opa(edge_near, edge_far, i));
        fsd_cv_line(&s_fsd_pts_l[i], &s_fsd_pts_l[i + 1], 3, edge_col, a);
        fsd_cv_line(&s_fsd_pts_r[i], &s_fsd_pts_r[i + 1], 3, edge_col, a);
    }
#if HUD_DEBUG_UI
    t86_b = micros() - t86_t0;
    t86_c = t86_b;                                    // ctr 恆 0（中心線唔畫，欄位照留）
#endif

    const lv_color_t r_colors[5] = { lv_color_make(255, 30, 56), lv_color_make(239, 68, 68),
                                     lv_color_make(245, 158, 11), lv_color_make(251, 191, 36),
                                     lv_color_make(56, 189, 248) };
    const lv_color_t d_colors[5] = { lv_color_make(0x00, 0xE5, 0xFF), lv_color_make(0x38, 0xBD, 0xF8),
                                     lv_color_make(0x00, 0xB4, 0xFF), lv_color_make(0x00, 0x90, 0xFF),
                                     lv_color_make(0x00, 0x66, 0xCC) };
    for (int k = 0; k < 5; k++) {                     // 4. 五道橫向標尺（寬 2/1）
        const int w = (k < 3) ? 2 : 1;
        const uint16_t a = scale_opa(seg_opa(240, (lv_opa_t)((uint32_t)240 * FSD_FAR_PCT / 100u),
                                             k * (FSD_SAMPLES - 1) / 4));
        fsd_cv_line(&s_fsd_cross_pts[k][0], &s_fsd_cross_pts[k][1], w,
                    s_fsd_is_r ? r_colors[k] : d_colors[k], a);
    }
#if HUD_DEBUG_UI
    t86_rul = micros() - t86_t0;
#endif

    if (s_fsd_arrow_valid) {                          // 5. 尾部 V 形箭嘴（寬 6，單層加大）
        const lv_color_t arr_col = s_fsd_is_r ? lv_color_make(255, 92, 84)
                                              : lv_color_make(0x7F, 0xE8, 0xFF);
        const uint16_t a = scale_opa((lv_opa_t)200);
        fsd_cv_line(&s_fsd_arrow[1], &s_fsd_arrow[0], 6, arr_col, a);
        fsd_cv_line(&s_fsd_arrow[2], &s_fsd_arrow[0], 6, arr_col, a);
    }
#if HUD_DEBUG_UI
    const uint32_t t86_all = micros() - t86_t0;
    naviui_fsd_draw_add_86(t86_a, t86_b - t86_a, t86_c - t86_b, t86_rul - t86_c,
                           t86_all - t86_rul, s_fsd_paint_px);
#endif
}

// §129（用家直令）：拆分髒矩形提交——唔准再將「上一幀 ∪ 這一幀」合併成一個大聯集
//  提交。LVGL 收到兩條獨立髒矩形會自己管理（逐區 blit），合併聯集喺掃舵時會將
//  兩條帶中間嘅龐大空白區一併 blit（實測 bbpx 136–205 kpx＝成幀瓶頸）。
//  注意：canvas 內部清零（fsd_canvas_render）照舊要清「prev ∪ curr」兩條帶，
//  否則舊條變留殘影——拆嘅只係交俾 LVGL 嘅提交面積，唔係清零面積。
//  （lv_obj_invalidate_area 不會像 lv_obj_invalidate 那樣自動加 ext_draw_size，
//  餘裕已喺 updateFsdGeometry 內含 3 px，呢度唔使再加。）
static void navi_invalidate_fsd_carpet(void)
{
    if (s_fsd_carpet == nullptr) return;

    // canvas 路徑：緩衝區必須先換成新一幀，先至可以失效俾 LVGL blit。
    // （舊 DRAW_MAIN cb 路徑冇呢步：繪圖喺 invalidate 之後嘅 render 先發生。）
    if (s_fsd_cbuf != nullptr) fsd_canvas_render();

    // §108 Step 1：縮小掃描區——用實際幾何 bbox 取代全屏高度（0..465）
    // 點解：光毯只佔屏幕下半部（典型 y=200..465），全屏失效會令 LVGL 掃描成個 466×466
    //   髒矩形，即使大部分區域冇變更。用 s_fsd_geom_bb（已計好實際繪圖區域＋3 px 餘裕）
    //   可以將失效範圍收窄到真正需要更新嘅部分。
    if (s_fsd_geom_bb.x2 < s_fsd_geom_bb.x1) return;   // 幾何尚未算過

    // s_fsd_carpet 為 466x466 且置中於同尺寸的 s_drive_layer
    // ⇒ 物件座標即螢幕座標，可直接用螢幕絕對區域失效。
    // 兩條矩形各自 clamp 落面板（prev 可能含舊口徑 6 px 餘裕，超出嘅部分無害）。
    if (s_fsd_dirty_prev.x2 >= s_fsd_dirty_prev.x1) {  // 有上一筆先提交
        lv_area_t prev = s_fsd_dirty_prev;
        if (prev.x1 < 0)   prev.x1 = 0;
        if (prev.y1 < 0)   prev.y1 = 0;
        if (prev.x2 > 465) prev.x2 = 465;
        if (prev.y2 > 465) prev.y2 = 465;
        if (prev.x2 >= prev.x1 && prev.y2 >= prev.y1)
            lv_obj_invalidate_area(s_fsd_carpet, &prev);
    }
    lv_area_t cur = s_fsd_geom_bb;
    lv_obj_invalidate_area(s_fsd_carpet, &cur);
    s_fsd_dirty_prev = cur;
}


static void turn_l_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * draw_ctx = lv_event_get_draw_ctx(e);
    lv_point_t center = { TURN_ARC_CENTER_X, TURN_ARC_CENTER_Y };
    lv_obj_t* obj = lv_event_get_target(e);
    lv_opa_t opa = lv_obj_get_style_arc_opa(obj, LV_PART_MAIN);
    if (opa <= LV_OPA_MIN) return;

    // 13 px 芯（band r 220..233 ⇒ 外緣直接吃住圓幕邊）；「外框黑底」已刪（§100①）。
    // §101⑤：顏色改讀 MAIN arc_color ⇒ 由 navi_set_arc_color 決定「先琥珀、後綠」，
    //  呢度唔再寫死綠色（舊版寫死，琥珀相位根本無路可行）。
    lv_draw_arc_dsc_t fg_dsc;
    lv_draw_arc_dsc_init(&fg_dsc);
    fg_dsc.color = lv_obj_get_style_arc_color(obj, LV_PART_MAIN);
    fg_dsc.width = TURN_ARC_FG_WIDTH;
    fg_dsc.rounded = 0;
    fg_dsc.opa = opa;
    lv_draw_arc(draw_ctx, &fg_dsc, &center, TURN_ARC_FG_RADIUS, 145, 215);
}

static void turn_r_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * draw_ctx = lv_event_get_draw_ctx(e);
    lv_point_t center = { TURN_ARC_CENTER_X, TURN_ARC_CENTER_Y };
    lv_obj_t* obj = lv_event_get_target(e);
    lv_opa_t opa = lv_obj_get_style_arc_opa(obj, LV_PART_MAIN);
    if (opa <= LV_OPA_MIN) return;

    // 13 px 芯（band r 220..233，外緣吃住圓幕邊）；「外框黑底」已刪（同左側同款）。
    // §101⑤：顏色讀 MAIN arc_color（同 turn_l_draw_cb）。
    lv_draw_arc_dsc_t fg_dsc;
    lv_draw_arc_dsc_init(&fg_dsc);
    fg_dsc.color = lv_obj_get_style_arc_color(obj, LV_PART_MAIN);
    fg_dsc.width = TURN_ARC_FG_WIDTH;
    fg_dsc.rounded = 0;
    fg_dsc.opa = opa;
    lv_draw_arc(draw_ctx, &fg_dsc, &center, TURN_ARC_FG_RADIUS, 325, 395);
}

static void make_clean_box(lv_obj_t* obj) {
    if (!obj) return;
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_pad_all(obj, 0, 0);
}

// ============================================================================
// 修復 7（效能類）：指示弧改用「局部外接矩形 box ＋ 自繪 lv_draw_arc」
// ----------------------------------------------------------------------------
// 根因：466×466 嘅 `lv_arc` 只要 visible，每一幀都要行一次 217,156 px 嘅掩碼混合
//   （`HUD_FULL_REFRESH=1` 之下「改冇改都一幀整屏」⇒ 呢個係穩態成本，唔係事件成本；
//   `_lv_inv_area()` 將任何失效升格成成屏，見 lv_refr.c:236）。
// 依據（LVGL 8.3/8.4 源碼）：
//   · clip 用**物件座標 ∩ 歷代祖先座標**，唔係 content 區 ⇒ 細框唔需要 clip_corner
//     （lv_refr.c:141 `lv_obj_redraw`、lv_obj_pos.c:899 `lv_obj_area_is_visible`）。
//   · `lv_draw_arc` 收嘅係**螢幕绝对圆心＋外緣半徑＋角度（度）** ⇒ 圆心可以喺 box 之外，
//     照樣画得出同一條弧（本檔 `turn_l_draw_cb`／`bsm_band_draw_cb` 已係呢個做法）。
//   · 角度映射同 `lv_arc` 內部一致：x = cos(θ)·r、y = sin(θ)·r（y 向下、0°=3 點、順時針），
//     且 end>360 会被 LVGL 自己 wrap（`lv_draw_sw_arc.c:127`），所以 BSM 右嗰條
//     「rotation 310 ＋ 0..100」直接寫成绝对 310..410 就得。
//   ⇒ 外接矩形由幾何**算**出（1° 一步取 min/max，init 一次），唔靠手調 offset。
// 收益（實算，R=233）：車門弧 4.7k–20k px（−91%～−98%）、車燈／煞車環 23.6k（−89%）、
//   BSM 左右 37.5k／37.2k（−83%）。AP 弧（135..405，U 形，只能省 14%）同充電環／P  loading
//   弧（角度逐幀變、父层本身就係 466×466）保留原 `lv_arc`，見下方註解。
// ⚠ 呢招只削「渲染端逐物件 raster」，**唔削 434 KB 推送**（full_refresh 照舊一幀一筆）。
// ============================================================================

#define ARC_BAND_MAX        24    // 自繪弧框節點上限（車門 12＋車燈 1＋煞車 1＋BSM 2＝16）
#define ARC_BAND_SCREEN     466   // 圓幕邊長
#define ARC_BAND_CX         233   // 圆心（=ARC_BAND_SCREEN/2，同 TURN_ARC_CENTER_X/Y）
#define ARC_BAND_CY         233
#define ARC_BAND_R          233   // 墨跡外緣 = 圓幕半徑（筆畫帶 [R-w, R]，見 NaviUI.h 註解）
#define ARC_BAND_MARGIN     2     // 掩碼邊界餘量，避免剪走環緣

typedef struct {
    int16_t  start, end;              // 绝对角度（度，可 >360）
    lv_coord_t x1, y1, x2, y2;        // 外接矩形（已 clamp 到 0..465）
} arc_band_t;

// 靜態池：init 期一次性分配，跑動期零堆配置（同本檔其他 init-only 資源一致）。
static arc_band_t s_arc_bands[ARC_BAND_MAX];
static int s_arc_band_n = 0;

// 算出「角度 s..e × 半徑 [r-w, r]」點集嘅外接矩形
static void arc_band_calc_box(arc_band_t* g, lv_coord_t width)
{
    float a0 = (float)g->start, a1 = (float)g->end;
    int steps = (int)(a1 > a0 ? a1 - a0 : a0 - a1) + 1;
    if (steps < 2) steps = 2;

    float fmin = 1e9f, fmax = -1e9f;
    float gmin = 1e9f, gmax = -1e9f;
    const float k = acosf(-1.0f) / 180.0f;
    for (int i = 0; i <= steps; i++) {
        float t = (a0 + (a1 - a0) * (float)i / (float)steps) * k;
        float sx = cosf(t), sy = sinf(t);
        float xs[2] = { sx * (float)ARC_BAND_R, sx * (float)(ARC_BAND_R - width) };
        float ys[2] = { sy * (float)ARC_BAND_R, sy * (float)(ARC_BAND_R - width) };
        for (int j = 0; j < 2; j++) {
            float x = (float)ARC_BAND_CX + xs[j], y = (float)ARC_BAND_CY + ys[j];
            if (x < fmin) fmin = x;
            if (x > fmax) fmax = x;
            if (y < gmin) gmin = y;
            if (y > gmax) gmax = y;
        }
    }

    int32_t x1 = (int32_t)floorf(fmin) - ARC_BAND_MARGIN;
    int32_t x2 = (int32_t)ceilf(fmax) + ARC_BAND_MARGIN;
    int32_t y1 = (int32_t)floorf(gmin) - ARC_BAND_MARGIN;
    int32_t y2 = (int32_t)ceilf(gmax) + ARC_BAND_MARGIN;
    if (x1 < 0) x1 = 0;
    if (y1 < 0) y1 = 0;
    if (x2 > ARC_BAND_SCREEN - 1) x2 = ARC_BAND_SCREEN - 1;
    if (y2 > ARC_BAND_SCREEN - 1) y2 = ARC_BAND_SCREEN - 1;
    g->x1 = (lv_coord_t)x1;
    g->y1 = (lv_coord_t)y1;
    g->x2 = (lv_coord_t)x2;
    g->y2 = (lv_coord_t)y2;
}

// MAIN 層樣式（arc_opa／arc_color／arc_width）係唯一來源 ⇒ apply_indicator／
// navi_set_arc_color 對呢類 box 同對 lv_arc 完全一樣（轉向弧已驗證）。
static void arc_band_draw_cb(lv_event_t* e)
{
    lv_obj_t* o = lv_event_get_target(e);
    const arc_band_t* g = (const arc_band_t*)lv_event_get_user_data(e);
    if (!g) return;

    lv_opa_t opa = lv_obj_get_style_arc_opa(o, LV_PART_MAIN);
    if (opa <= LV_OPA_MIN) return;
    lv_coord_t w = lv_obj_get_style_arc_width(o, LV_PART_MAIN);
    if (w <= 0) return;

    lv_draw_arc_dsc_t dsc;
    lv_draw_arc_dsc_init(&dsc);
    dsc.color = lv_obj_get_style_arc_color(o, LV_PART_MAIN);
    dsc.width = w;
    dsc.rounded = 0;
    dsc.opa = opa;

    lv_point_t center = { ARC_BAND_CX, ARC_BAND_CY };
    lv_draw_arc(lv_event_get_draw_ctx(e), &dsc, &center, ARC_BAND_R, g->start, g->end);
}

// §105 外環帶弧註冊表：create_arc_helper 全部係 ARC_BAND_R=233 外環帶（車門／
//   BSM／轉向／大燈／煞車環…），同充電環帶 r224..232（§109① W=8）重疊。直寫路徑會蓋住佢哋
//   ⇒ **任何一粒可見 ⇒ 本幀退回 canvas 弄污路徑**（提示弧永遠贏，用家紅線）。
static lv_obj_t* s_band_box_pool[ARC_BAND_MAX];
static uint32_t  s_band_box_n = 0;
static bool ring_band_arc_visible(int* culprit_out = nullptr) {
    for (uint32_t i = 0; i < s_band_box_n; i++) {
        lv_obj_t* b = s_band_box_pool[i];
        // ⚠ 有啲弧靠 HIDDEN 收（車門／BSM／大燈），有啲**常駐靠 MAIN arc_opa 收**
        //   （煞車環 §修復7「切換靠 opa」）⇒ 單睇 HIDDEN 會將常駐透明弧當可見，
        //   令直寫推送永久退回弄污路徑。兩個都要食。
        if (b && !lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN)
            && lv_obj_get_style_arc_opa(b, LV_PART_MAIN) > LV_OPA_TRANSP) {
            if (culprit_out) *culprit_out = (int)i;
            return true;
        }
    }
    // AP 頂帶（466×140，蓋住環帶頂部弧段）：都係「提示贏」嘅一員。
    if (s_ap_warning_box && !lv_obj_has_flag(s_ap_warning_box, LV_OBJ_FLAG_HIDDEN)) {
        if (culprit_out) *culprit_out = -2;
        return true;
    }
    // §119：s_arc_ap 係直接 lv_arc_create、唔入 s_band_box_pool ⇒ 舊掃描嘅漏網物件。
    //  458 框（§116①）最寬 ring_width 14 時帶 [215,229]，同充電環 [226,232] 仍重疊
    //  226..229；行車期靠 gear 閘（AP=D／充電=P）結構性迴避，但佢唔入 pool ⇒ 冇逐像素
    //  遮蔽位可以登記（§130 之後連 boot 假訊號自檢都冇咗，呢度唔再靠「邊條路徑食唔食
    //  gear 閘」嚟自證）。判據照 pool 口徑：HIDDEN＋MAIN arc_opa 兩個都要食。
    if (s_arc_ap && !lv_obj_has_flag(s_arc_ap, LV_OBJ_FLAG_HIDDEN)
        && lv_obj_get_style_arc_opa(s_arc_ap, LV_PART_MAIN) > LV_OPA_TRANSP) {
        if (culprit_out) *culprit_out = -3;
        return true;
    }
    if (culprit_out) *culprit_out = -1;
    return false;
}

// §122：重建弧遮蔽表 s_ring_occ，並回報「硬閘」——回 true ⇒ 呢幀仍要退回
//   canvas 弄污路徑（語意同舊 §105 閘一致）。回 false ⇒ 直寫可繼續：
//   pool 入面**實色**（opa=COVER）嘅帶弧只遮蔽自身角度×徑向範圍嘅環像素，
//   其餘角度照舊 60 fps 直寫 ⇒「充電中開門唔再卡」。
//   硬閘保留給冇法逐像素讓位嘅物件：
//     · 半透明弧（煞車環 §分級 k_opa 110/190——環喺佢下面要透出嚟，唔係纯粹遮蔽）
//     · AP 頂帶盒（466×140 矩形，唔係環帶几何）
//     · s_arc_ap（§119 漏網物件，唔入 pool ⇒ 冇逐像素遮蔽位，帶 [215,229] 同環 [226,232] 重疊）
//   角度映射：LVGL 弧 0°=3 點鐘、順時針 ⇒ 環 deg（12 點鐘=0 順時針）= (lv+90)%360。
//   徑向：呢專案 lv_draw_arc 墨跡帶 = [ARC_BAND_R−w, ARC_BAND_R]（L1824 口徑）；
//   像素中心 r ≈ R_IN+cls+0.5 ⇒ 遮蔽阈值 cls ≥ ceil((R−w) − R_IN − 0.5)。
// ⚠ 只准喺充電直寫評估點逐幀呼叫（8630 px 都係逐幀扫，360 表重建唔使 5 µs 級）。
static bool ring_occ_rebuild() {
    for (int i = 0; i < 360; i++) s_ring_occ[i] = 7u;
    for (uint32_t i = 0; i < s_band_box_n; i++) {
        lv_obj_t* b = s_band_box_pool[i];
        if (!b || lv_obj_has_flag(b, LV_OBJ_FLAG_HIDDEN)) continue;
        const lv_opa_t opa = lv_obj_get_style_arc_opa(b, LV_PART_MAIN);
        if (opa <= LV_OPA_TRANSP) continue;
        if (opa < LV_OPA_COVER) return true;   // 半透明 ⇒ 硬閘（照舊弄污路徑）
        const lv_coord_t w = lv_obj_get_style_arc_width(b, LV_PART_MAIN);
        int thr = (int)ceilf((float)(ARC_BAND_R - w) - (float)CHARGE_RING_R_IN - 0.5f);
        if (thr < 0) thr = 0;
        if (thr > 7) thr = 7;                  // 弧冇食到環帶 ⇒ 呢條唔記遮蔽
        const arc_band_t* g = &s_arc_bands[i];
        int sweep = (int)g->end - (int)g->start;   // LVGL wrap 口徑（310..410 照單向掃）
        if (sweep < 0) sweep += 360;
        if (sweep > 358) sweep = 358;
        int d0 = ((int)g->start + 90) % 360;
        if (d0 < 0) d0 += 360;
        for (int s = -1; s <= sweep + 1; s++) {     // ±1° 裕量：食住 lv_draw_arc AA 羽化
            int d = d0 + s;
            d %= 360; if (d < 0) d += 360;
            if ((uint8_t)thr < s_ring_occ[d]) s_ring_occ[d] = (uint8_t)thr;
        }
    }
    if (s_ap_warning_box && !lv_obj_has_flag(s_ap_warning_box, LV_OBJ_FLAG_HIDDEN))
        return true;
    if (s_arc_ap && !lv_obj_has_flag(s_arc_ap, LV_OBJ_FLAG_HIDDEN)
        && lv_obj_get_style_arc_opa(s_arc_ap, LV_PART_MAIN) > LV_OPA_TRANSP) return true;
    return false;
}

// 取代舊 create_arc_helper：同角度／同寬同色，但物件只佔條弧嘅外接矩形。
// ⚠ width 之後若會變粗（BSM 12↔32），box 要按**最寬**嗰檔建立，否則會剪走環。
static lv_obj_t* create_arc_helper(int16_t start_angle, int16_t end_angle, uint8_t width, lv_color_t color) {
    if (s_arc_band_n >= ARC_BAND_MAX) {
        Serial.println("[UI] FATAL: arc band pool exhausted (修復7)");
        return nullptr;
    }
    arc_band_t* g = &s_arc_bands[s_arc_band_n++];
    g->start = start_angle;
    g->end = end_angle;
    arc_band_calc_box(g, width);

    lv_obj_t* box = lv_obj_create(lv_scr_act());
    make_clean_box(box);
    lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(box, 0, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(box, g->x1, g->y1);
    lv_obj_set_size(box, g->x2 - g->x1 + 1, g->y2 - g->y1 + 1);
    lv_obj_set_style_arc_width(box, width, LV_PART_MAIN);
    lv_obj_set_style_arc_color(box, color, LV_PART_MAIN);
    // MAIN arc_opa 唔喺度寫：預設 LV_OPA_COVER（lv_style.c:343），同舊 lv_arc 一致；
    // 需要「預設隱形」嘅弧（煞車環）自己寫 TRANSP。
    lv_obj_add_event_cb(box, arc_band_draw_cb, LV_EVENT_DRAW_MAIN, g);
    lv_obj_add_flag(box, LV_OBJ_FLAG_HIDDEN);
    s_band_box_pool[s_band_box_n++] = box;
    return box;
}

// §140 R 檔角標載體（根因與幾何口徑見 `r_corner_arrow_draw_cb` 檔頭）
static lv_obj_t* create_r_corner_arrow(lv_coord_t side, lv_align_t align, lv_coord_t x_ofs)
{
    lv_obj_t* o = lv_obj_create(s_drive_layer);
    lv_obj_set_size(o, 21, 23);
    make_clean_box(o);
    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(o, 0, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(o, (void*)(uintptr_t)side);
    lv_obj_add_event_cb(o, r_corner_arrow_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_align(o, align, x_ofs, 0);
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    return o;
}

// ============================================================================
// §115② AP 頂帶上色：單一漸變盒（col → col×16/255）＋ Ordered Dither
// ----------------------------------------------------------------------------
// 只准喺「燈色跨越」或「脈動相位反相」時寫，寫入紀律同舊版：
//   · 燈色只喺「睇得見」（base > LV_OPA_MIN）先寫，隱藏期間唔准更新 cache
//     ⇒ 下次開帶一定補到啱嘅色（舊 §101⑥ 語義原樣保留）。
//   · 舊版一拍最多 10 次 set_style_bg_opa；新版一拍最多 1 次 ⇒ 頂層遍歷＋
//     style 寫入成本同步減。髒區面積照舊 466×140、一次 flush。
// base_opa 係盒嘅背景開度（0 ⇒ 全透明，用嚟收帶），色域遞淡由 init 嘅
//   bg_grad_color（col×16/255）＋ LV_DITHER_ORDERED 承載（見常量區 §115② 註）。
// ============================================================================
static void navi_set_ap_band(lv_opa_t base_opa, lv_color_t col) {
    if (!s_ap_warning_box) return;
    const uint32_t rgb = lv_color_to32(col);
    if (rgb != s_ap_box_col && base_opa > LV_OPA_MIN) {
        s_ap_box_col = rgb;
        lv_obj_set_style_bg_color(s_ap_warning_box, col, 0);
        // 底段色 = 燈色 × 16/255（沿用舊 AP_BAND_FADE 尾段刻度，保色相唔落純黑）
        lv_obj_set_style_bg_grad_color(s_ap_warning_box,
            lv_color_make((uint8_t)((uint32_t)col.ch.red   * 16u / 255u),
                          (uint8_t)((uint32_t)col.ch.green * 16u / 255u),
                          (uint8_t)((uint32_t)col.ch.blue  * 16u / 255u)), 0);
    }
    if (base_opa != s_ap_base_opa) {
        s_ap_base_opa = base_opa;
        lv_obj_set_style_bg_opa(s_ap_warning_box, base_opa, 0);
    }
}

// ============================================================================
// §95 哨兵告警閃動：對外入口（宣告見 NaviUI.h）
// ----------------------------------------------------------------------------
// 只能置旗標：呼叫端係 Core 1 嘅指令任務（TeslaSerial::handleCommandChar）或
//   BLE host task，直接改 LVGL 物件會同 TaskDisplay 撞車。
// ============================================================================
void naviui_sentry_flash_request() {
    s_sentry_flash_req = true;
}

bool naviui_sentry_flash_active() {
    return s_sentry_flash_t0 != 0 || s_sentry_flash_req;
}

void NaviUI::init() {
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);
    // §99：屏底**必須顯式不透明**（呢行係花屏根因嘅解，唔係美化）。
    // 點解：full_refresh=0 時 LVGL 逐區渲染， buffer 嗰段 bytes 屬於**螢幕其他位置嘅舊像素**。
    //   髒區內凡係冇實色物件蓋住嘅像素，就會讀到啲「位置唔對嘅舊 bytes」⇒ 用家見到嘅
    //   「碎塊／雜色噪點（局部變花）」正正係呢個形態（full_refresh=1 每次畫成個屏，
    //   先至一直_mask_咗呢類問題）。
    // 做法：令屏底自帶一塊 LV_OPA_COVER 黑底 ⇒ **每個髒區都可以由零獨立重建**，
    //   唔再依賴「螢幕上已經有咩」。呢個係 §99 合併推送（HUD_MERGED_FLUSH）嘅前提條件之一，
    //   亦係唯一一处改動就能令「唔全刷」變安全嘅地方。
    // ⚠ 唔准改返 TRANSP：任何全屏透明層（s_bg_layer／AEB 層）都係「讓屏底露出」嘅設計，
    //   屏底一透明，透明區就變返「讀旧 bytes」。
    lv_obj_set_style_bg_opa(lv_scr_act(), LV_OPA_COVER, 0);
    make_clean_box(lv_scr_act());

    // 0. 全屏動態背景層
    s_bg_layer = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_bg_layer, 466, 466);
    make_clean_box(s_bg_layer);
    lv_obj_set_style_bg_opa(s_bg_layer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_bg_layer, 0, 0);
    lv_obj_set_style_radius(s_bg_layer, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(s_bg_layer);

    // ／：P 檔背景車身圖——§115 側視 neon Model Y 16:9（assets/neon_car_v3.png，
    //  2048×1152 黑底縮 465×262 原樣焗 TRUE_COLOR），擺 (BG_CAR_X,BG_CAR_Y)=(0,90)
    //  還原車身視覺位。建立位置喺 s_bg_layer 之後、s_aeb_layer 之前 ⇒ z 序永遠
    //  喺所有數字／圖形／AEB 紅底之下。
    // 466×466 物件，一次失效＝一次全幀推送（HUD_FULL_REFRESH=1）⇒ 只准喺**檔位
    //  切換**嗰下 show/hide（見更新段 s_bg_car_on），唔准逐幀寫座標或透明度。
    s_bg_car_img = lv_img_create(lv_scr_act());
    lv_img_set_src(s_bg_car_img, &lv_bg_neon_car);
    lv_obj_set_size(s_bg_car_img, lv_bg_neon_car.header.w, lv_bg_neon_car.header.h);
    make_clean_box(s_bg_car_img);
    lv_obj_set_pos(s_bg_car_img, BG_CAR_X, BG_CAR_Y);
    lv_obj_add_flag(s_bg_car_img, LV_OBJ_FLAG_HIDDEN);

    // AEB 紅色背景層（緊貼 s_bg_layer 之後建立 ⇒ 永遠喺所有數字/圖形**之下**，
    //   即「背景變紅色」而非前景遮罩）
    s_aeb_layer = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_aeb_layer, 466, 466);
    make_clean_box(s_aeb_layer);
    lv_obj_set_style_radius(s_aeb_layer, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_aeb_layer, 0, 0);
    lv_obj_set_style_bg_color(s_aeb_layer, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_bg_grad_color(s_aeb_layer, lv_color_make(24, 0, 4), 0);
    lv_obj_set_style_bg_grad_dir(s_aeb_layer, LV_GRAD_DIR_VER, 0);
    // §107b→§108：LVGL 8.3 嘅 dither 係**逐物件 style**（bg_dither_mode，預設 NONE）⇒
    //   光開 lv_conf.h 兩條 define「35」照樣橫紋。改用 LV_DITHER_ORDERED（零記憶體分配，
    //   100% 保證生效）取代 LV_DITHER_ERR_DIFF（動態分配 gradient error buffer 可能失敗）。
    //   Ordered dither 用 Bayer 矩陣逐像素加噪，雖然視覺略遜於 error diffusion，但
    //   保證唔會因為 heap 唔夠而靜默 fallback 返 LV_DITHER_NONE。
    lv_obj_set_style_bg_dither_mode(s_aeb_layer, LV_DITHER_ORDERED, 0);
    lv_obj_set_style_bg_opa(s_aeb_layer, LV_OPA_TRANSP, 0);
    lv_obj_center(s_aeb_layer);
    lv_obj_add_flag(s_aeb_layer, LV_OBJ_FLAG_HIDDEN);

    // 0.05 加速踏板下半屏綠色漸變層（z-order 口徑同 s_aeb_layer：永遠喺內容之下）
    s_pedal_layer = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_pedal_layer, 466, 233);
    make_clean_box(s_pedal_layer);
    lv_obj_set_style_border_width(s_pedal_layer, 0, 0);
    lv_obj_set_style_radius(s_pedal_layer, 0, 0);
    lv_obj_set_style_bg_color(s_pedal_layer, lv_color_black(), 0);            // 頂（屏中心）
    // §94④ 端色改成**滿功率實色**（原本隨功率變深淺）：功率語義由「漸變覆蓋幾高」承載，
    //   端色恒深 ⇒ 低功率都係一條清晰嘅紅（綠）→黑漸變帶，唔再係「睇唔到嘅淡色」。
    lv_obj_set_style_bg_grad_color(s_pedal_layer, PW_COL_OUTPUT, 0);  // 底（預設輸出）
    lv_obj_set_style_bg_grad_dir(s_pedal_layer, LV_GRAD_DIR_VER, 0);
    // §107b→§108：同上，改用 LV_DITHER_ORDERED（零記憶體分配，保證生效）
    lv_obj_set_style_bg_dither_mode(s_pedal_layer, LV_DITHER_ORDERED, 0);
    lv_obj_set_style_bg_opa(s_pedal_layer, LV_OPA_COVER, 0);
    lv_obj_align(s_pedal_layer, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(s_pedal_layer, LV_OBJ_FLAG_HIDDEN);

    // 交通燈號誌背景圓（D 檔專屬，z-order 喺 s_pedal_layer 之後 ⇒ 喺功率漸變之上）
    s_traffic_light_circle = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_traffic_light_circle, 100, 100);  // 初始細尺寸，update 動態調整
    make_clean_box(s_traffic_light_circle);
    lv_obj_set_style_radius(s_traffic_light_circle, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_traffic_light_circle, 0, 0);
    lv_obj_set_style_bg_color(s_traffic_light_circle, lv_color_make(255, 30, 30), 0);  // 初始紅色＝runtime 紅燈同值（§119 收斂 init/drift）
    lv_obj_set_style_bg_opa(s_traffic_light_circle, LV_OPA_50, 0);  // 半透明
    lv_obj_center(s_traffic_light_circle);
    lv_obj_add_flag(s_traffic_light_circle, LV_OBJ_FLAG_HIDDEN);

    // 0.1 遠光燈天幕／「HIGH BEAM」字樣冇物件：b26 bit4 非遠光語義、第一程恆 1
    //   ⇒ 實車「只開自動遠光都會長開」，語義閉環前唔渲染（見 s_r_border_flash 處註解）。

    // 0.15 AP 自動輔助接管警告
    // §115②：單一漸變盒＋LV_DITHER_ORDERED（取代 §101⑥ 10 條 14px 等高子帶）：
    //   頂 col、底 col×16/255（尾段開度刻度不變），整盒開度由 base 脈動承載；
    //   黑底背景上逐像素等價舊 alpha 遞淡，冇 14px 分段階梯、冇 9 個子物件。
    s_ap_warning_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_ap_warning_box, 466, 140);
    make_clean_box(s_ap_warning_box);
    lv_obj_set_style_border_width(s_ap_warning_box, 0, 0);
    lv_obj_set_style_radius(s_ap_warning_box, 0, 0);
    lv_obj_set_style_bg_color(s_ap_warning_box, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_bg_grad_color(s_ap_warning_box, lv_color_make(16, 1, 3), 0);  // 紅×16/255
    lv_obj_set_style_bg_grad_dir(s_ap_warning_box, LV_GRAD_DIR_VER, 0);
    // §108 口徑：LV_DITHER_ORDERED（零記憶體分配，唔會像 ERR_DIFF 般 heap 緊時
    //   靜默 fallback 冇抖動 ⇒ 又變返階梯）；同 s_aeb_layer／s_pedal_layer 同款。
    lv_obj_set_style_bg_dither_mode(s_ap_warning_box, LV_DITHER_ORDERED, 0);
    lv_obj_set_style_bg_opa(s_ap_warning_box, LV_OPA_TRANSP, 0);   // 未接管 ⇒ 全透明
    lv_obj_align(s_ap_warning_box, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_add_flag(s_ap_warning_box, LV_OBJ_FLAG_HIDDEN);
    s_ap_box_col = lv_color_to32(lv_color_make(255, 30, 56));     // init 已寫嘅燈色 cache
    s_ap_base_opa = LV_OPA_TRANSP;

    lv_obj_t* wheel_box = lv_obj_create(s_ap_warning_box);
    // 方向盤圖標盒：36x36 @ TOP_MID(0,20) ⇒ 實際繪製內容（30px 圓環）四角 r≈210.5，
    //   喺圓幕內（盒再大／再往上會貼住 r=215 嘅灰色地帶上限而出界）。純裝飾。
    lv_obj_set_size(wheel_box, 36, 36);
    lv_obj_set_style_bg_opa(wheel_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(wheel_box, 0, 0);
    lv_obj_align(wheel_box, LV_ALIGN_TOP_MID, 0, 20);

    lv_obj_t* wheel_ring = lv_obj_create(wheel_box);
    lv_obj_set_size(wheel_ring, 30, 30);
    lv_obj_set_style_radius(wheel_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(wheel_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(wheel_ring, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_border_width(wheel_ring, 4, 0);
    lv_obj_center(wheel_ring);

    lv_obj_t* wheel_hub = lv_obj_create(wheel_box);
    lv_obj_set_size(wheel_hub, 12, 12);
    lv_obj_set_style_radius(wheel_hub, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(wheel_hub, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_border_width(wheel_hub, 0, 0);
    lv_obj_center(wheel_hub);

    lv_obj_t* sp_l = lv_obj_create(wheel_box);
    lv_obj_set_size(sp_l, 10, 3);
    lv_obj_set_style_bg_color(sp_l, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_border_width(sp_l, 0, 0);
    lv_obj_align(sp_l, LV_ALIGN_CENTER, -8, 0);

    lv_obj_t* sp_r = lv_obj_create(wheel_box);
    lv_obj_set_size(sp_r, 10, 3);
    lv_obj_set_style_bg_color(sp_r, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_border_width(sp_r, 0, 0);
    lv_obj_align(sp_r, LV_ALIGN_CENTER, 8, 0);

    lv_obj_t* sp_b = lv_obj_create(wheel_box);
    lv_obj_set_size(sp_b, 3, 10);
    lv_obj_set_style_bg_color(sp_b, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_border_width(sp_b, 0, 0);
    lv_obj_align(sp_b, LV_ALIGN_CENTER, 0, 8);

    // 0.2 R 檔倒車雷達外框動態閃爍光環
    s_r_border_flash = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_r_border_flash, 466, 466);
    lv_obj_set_style_radius(s_r_border_flash, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_r_border_flash, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(s_r_border_flash, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_border_width(s_r_border_flash, 4, 0);
    lv_obj_center(s_r_border_flash);
    lv_obj_add_flag(s_r_border_flash, LV_OBJ_FLAG_HIDDEN);

    // 車燈環改「上方 90° 單弧」：225°→315°（LVGL 0°=3點方向、順時針）。
    //  3px 同色，只喺 pack 變更時寫樣式（紅線：466 物件 write-only-on-change）。
    //  修復 7：改用局部外接矩形自繪框（331×71 @ (66,0)）⇒ 每幀 raster 217k→23.6k px。
    //  可見性靠 HIDDEN 旗標＋arc_color 變更（行車期唔寫 opa），同舊 lv_arc 語義一致。
    {
        s_light_arc = create_arc_helper(225, 315, 3, lv_color_make(0xC7, 0xC7, 0xCC));
    }

    // 煞車效果環：踩腳煞 ⇒ 紅邊框即時亮起，鬆煞即收（狀態變更先寫）
    s_brake_ring = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_brake_ring, 466, 466);
    lv_obj_set_style_radius(s_brake_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_brake_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(s_brake_ring, lv_color_make(255, 59, 48), 0);
    lv_obj_set_style_border_width(s_brake_ring, 6, 0);
    lv_obj_center(s_brake_ring);
    lv_obj_add_flag(s_brake_ring, LV_OBJ_FLAG_HIDDEN);

    // brakeLightStatus 底部半圓指示（3px 紅弧，45°→135° = 下方 90°）
    //  修復 7：局部自繪框（331×71 @ (66,395)）；切換靠 MAIN opa 而唔係 HIDDEN
    //  （同舊 lv_arc 一樣常駐），所以初始要寫 TRANSP；cb 見 opa≤MIN 即返回。
    {
        s_brake_light_arc = create_arc_helper(45, 135, 3, lv_color_make(255, 59, 48));
        lv_obj_set_style_arc_opa(s_brake_light_arc, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_clear_flag(s_brake_light_arc, LV_OBJ_FLAG_HIDDEN);
    }

    // 1. AP 藍環 (270度，頂部封閉，底部開放，無圓角)
    // §106：466 框 ⇒ LVGL 弧外緣繪喺 y=−1（整數中心 232 + r 233）**出屏被裁**，
    //   弧頂留 1px 黑切口。464 框：中心 (233,233)、外緣 232 ⇒ 完全入屏。
    // §116① 464→458：外緣 232 同車燈弧（create_arc_helper ⇒ r=233／w=3 ⇒ 帶
    //   [230,233]）重疊，AP 環喺 rim 層壓住車燈弧 ⇒ 開 AP 就睇唔到車燈。458 框
    //   中心仍 (233,233)、外緣 229 ⇒ 最寬 ring_width 14 時帶 [215,229]，
    //   **230..233 永久係車燈專用道**（AP 同車燈結構上再唔會互遮）。
    s_arc_ap = lv_arc_create(lv_scr_act());
    lv_obj_set_size(s_arc_ap, 458, 458);
    lv_arc_set_angles(s_arc_ap, 135, 405);
    lv_arc_set_bg_angles(s_arc_ap, 135, 405);
    lv_obj_set_style_arc_width(s_arc_ap, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc_ap, lv_color_make(0x00, 0xA8, 0xFF), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(s_arc_ap, false, LV_PART_MAIN);
    lv_obj_remove_style(s_arc_ap, NULL, LV_PART_KNOB);
    lv_obj_remove_style(s_arc_ap, NULL, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(s_arc_ap, 0, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(s_arc_ap, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_add_flag(s_arc_ap, LV_OBJ_FLAG_HIDDEN);
    lv_obj_center(s_arc_ap);

    // 2. 盲區警報 BSM 左右加大實心區域（級別 1 = 黃色、級別 2 = 紅色，貼屏最外緣，平角無圓角）
    //  修復 7：局部自繪框。§124 用家「加長BSM顯示長度～因為會比方向燈擋住」：方向燈弧
    //   （L 145..215／R 325..395，同半徑 233、寬 13）會蓋住 BSM 同段 ⇒ 左右各端 +15°
    //   ⇒ 左 115..245、右 295..425（end>360 由 LVGL wrap，舊 310..410 已實證）；
    //   方向燈閃住時每邊仍剩 ~30° 可見。框按**最寬 32px** 由 arc_band_calc_box 自算。
    s_bsm_arc_l = create_arc_helper(115, 245, 32, lv_color_make(255, 165, 0));

    s_bsm_arc_r = create_arc_helper(295, 425, 32, lv_color_make(255, 165, 0));

    // ：紅色漸變帶（疊喺 BSM 弧內側，72×280 細面積自繪物件）。
    //  位置同轉向盒同款幾何（TURN_BOX_*），確保喺圓幕可見區內。
    for (int side = 0; side < 2; side++) {
        lv_obj_t* band = lv_obj_create(lv_scr_act());
        lv_obj_set_size(band, 72, 280);
        make_clean_box(band);
        lv_obj_set_style_bg_opa(band, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(band, 0, 0);
        lv_obj_set_ext_click_area(band, 0);
        lv_obj_add_flag(band, LV_OBJ_FLAG_HIDDEN);
        lv_obj_align(band, side == 0 ? LV_ALIGN_TOP_LEFT : LV_ALIGN_TOP_RIGHT, 0, 93);
        lv_obj_add_event_cb(band, bsm_band_draw_cb, LV_EVENT_DRAW_MAIN,
                            side == 0 ? (void*)1 : (void*)0);
        if (side == 0) s_bsm_band_l = band; else s_bsm_band_r = band;
    }

    // 2.1 左右轉向獨立局部視窗 (限制 LVGL 髒矩形只在左右 72x280 邊緣，徹底消除 442x442 重繪引發逐條掃瞄撕裂)
    s_turn_l_box = lv_obj_create(lv_scr_act());
    lv_obj_set_pos(s_turn_l_box, TURN_BOX_L_X, TURN_BOX_Y);
    lv_obj_set_size(s_turn_l_box, TURN_BOX_W, TURN_BOX_H);
    make_clean_box(s_turn_l_box);
    lv_obj_set_style_bg_opa(s_turn_l_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_turn_l_box, 0, 0);
    lv_obj_clear_flag(s_turn_l_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_turn_l_box, turn_l_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    // §101⑤：預設綠（打燈超過琥珀窗口後嘅常態色）；MAIN arc_color 係
    //  turn_l_draw_cb 唯一色源，寫入只影響呢個 72×280 局部視窗。
    lv_obj_set_style_arc_color(s_turn_l_box, lv_color_make(0x00, 0xFF, 0x66), LV_PART_MAIN);
    lv_obj_add_flag(s_turn_l_box, LV_OBJ_FLAG_HIDDEN);

    s_turn_r_box = lv_obj_create(lv_scr_act());
    lv_obj_set_pos(s_turn_r_box, TURN_BOX_R_X, TURN_BOX_Y);
    lv_obj_set_size(s_turn_r_box, TURN_BOX_W, TURN_BOX_H);
    make_clean_box(s_turn_r_box);
    lv_obj_set_style_bg_opa(s_turn_r_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_turn_r_box, 0, 0);
    lv_obj_clear_flag(s_turn_r_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_turn_r_box, turn_r_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_flag(s_turn_r_box, LV_OBJ_FLAG_HIDDEN);

    // ================= 圖層 A:正常行車圖層 =================
    s_drive_layer = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_drive_layer, 466, 466);
    make_clean_box(s_drive_layer);
    lv_obj_set_style_bg_opa(s_drive_layer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_drive_layer, 0, 0);
    lv_obj_center(s_drive_layer);

    // ================= 圖層 R:外框警示層（喺光毯之上）=================
    // §101④：光毯（s_fsd_carpet）係 s_drive_layer 嘅子物件，而外框元素全部喺
    //  drive 層**之前**建立 ⇒ 舊 z 序係「光毯蓋住 BSM／轉向／煞車／車燈環」，
    //  D 檔入光毯狀態時外框警報睇唔清楚（用家：「外框的圖層（如BSM等）在光毯前面」）。
    // 解法：起一個同屏同尺寸同原點嘅容器掛喺 drive 層之後，再將外框物件 set_parent
    //  入去。新舊 parent 都係「466×466 ＋ pad 0 ＋ 置中」⇒ 重排後座標逐個等價，
    //  自繪回調（arc_band_draw_cb／turn_*_draw_cb／bsm_band_draw_cb）用嘅係
    //  螢幕絕對座標或 obj->coords，一樣唔郁。
    // ⚠ 只搬「貼屏緣」呢批；交通燈圓／踏板層／AP 頂帶屬中央／頂部版面，唔係外框，
    //   冇一齊搬（避免改到行車數字同佢哋嘅遮蓋關係）。
    s_rim_layer = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_rim_layer, 466, 466);
    make_clean_box(s_rim_layer);
    lv_obj_set_style_bg_opa(s_rim_layer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_rim_layer, 0, 0);
    lv_obj_center(s_rim_layer);

    {
        // §116① rim 層 z 序重排（陣列順序 = 由底到頂）：
        //   s_arc_ap 由「蓋住車燈／煞車」降到煞車環之下、車燈弧由佢上邊搬走——
        //   配合 AP 弧內縮（464→458 ⇒ 外緣 229），230..233 由車燈弧獨佔；
        //   煞車環（帶 [227,233]）照舊贏過 AP 弧（重疊 3px 屬刻意：煞車優先級
        //   高於 AP，用家 LED 規格同款排序 AEB>brake>…>AP）。
        lv_obj_t* const rim[] = {
            s_r_border_flash, s_arc_ap, s_light_arc, s_brake_ring, s_brake_light_arc,
            s_bsm_arc_l, s_bsm_arc_r, s_bsm_band_l, s_bsm_band_r,
            s_turn_l_box, s_turn_r_box,
        };
        for (unsigned i = 0; i < sizeof(rim) / sizeof(rim[0]); i++) {
            if (rim[i]) lv_obj_set_parent(rim[i], s_rim_layer);
        }
    }

    // ================= 胎壓四角膠囊（PSI 口徑 + 無氣視覺）=================
    // 每輪一顆 82×28 圓角膠囊 = [輪位 12px 暗字][PSI 整數 18px][「PSI」12px 暗字]
    //  正常：暗膠囊（bg 12,14,18／邊框灰）＋白字 —— 低存在感的常態讀數
    //  過低／無氣：膠囊底色轉紅 + 白字 + 500ms 呼吸閃（唯一動起來嘅元素）
    //  過高：琥珀邊框＋琥珀數值，常亮唔閃（避免同「無氣」搶同一種警示）
    //  無資料（sentinel／從未收過）：整顆隱藏，絕唔顯示 0 或佔位值。
    // 擺位：四角 CENTER 對角 dx=±115；dy 前輪 −138／後輪 +125。
    //   字體幾何（解析 lv_font_uni_270）：line_height 197／base_line 3 ⇒ 基線 = y_num+193；
    //   '9' box_h 196、ofs_y −3 ⇒ 墨頂 = y_num+1、墨底 = y_num+197。
    //   上排 −138 ⇒ 膠囊 y 81..109：同 D 檔車速墨頂 137 留 28px、同 P 檔 Hero 墨頂 121
    //   留 12px；溫度帶 73..96 喺 x 203..263，同 FL/FR 嘅 x 77..159／307..389 冇橫向重疊。
    //   下排 +125 ⇒ 膠囊 y 344..372：甩咗車速墨底 334（頂留 10px），但同能耗條
    //   361..377（x 122..344）重疊 11 行（RL／RR 各一）——要理顺就要能耗條讓位或膠囊縮細。
    //   圓幕極值 r=hypot(156,152)=218：超過 215 慣例 3px，仍喺面板 233 之內
    //   （最外一列係圓弧切點，唔係被削）。
    {
        static const int16_t corner_dx[4] = {-115, 115, -115, 115};
        static const int16_t corner_dy[4] = {-138, -138, 125, 125};   // 前輪上移／後輪下移
        static const char* const corner_name[4] = {"FL", "FR", "RL", "RR"};  // 0=FL 1=FR 2=RL 3=RR
        for (int i = 0; i < 4; i++) {
            lv_obj_t* cap = lv_obj_create(lv_scr_act());
            lv_obj_set_size(cap, 82, 28);
            make_clean_box(cap);
            lv_obj_set_style_radius(cap, 14, 0);
            lv_obj_set_style_bg_color(cap, lv_color_make(12, 14, 18), 0);
            lv_obj_set_style_bg_opa(cap, 180, 0);
            lv_obj_set_style_border_color(cap, lv_color_make(58, 64, 74), 0);
            lv_obj_set_style_border_width(cap, 1, 0);
            lv_obj_set_style_pad_hor(cap, 7, 0);
            lv_obj_set_style_pad_ver(cap, 0, 0);
            lv_obj_set_flex_flow(cap, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(cap, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_column(cap, 4, 0);
            lv_obj_align(cap, LV_ALIGN_CENTER, corner_dx[i], corner_dy[i]);
            lv_obj_add_flag(cap, LV_OBJ_FLAG_HIDDEN);
            s_tpms_cap[i] = cap;

            lv_obj_t* code = lv_label_create(cap);
            lv_obj_set_style_text_font(code, &lv_font_montserrat_12, 0);
            lv_obj_set_style_text_color(code, lv_color_make(0x8A, 0x93, 0xA0), 0);
            lv_label_set_text(code, corner_name[i]);
            s_tpms_code[i] = code;

            lv_obj_t* val = lv_label_create(cap);
            lv_obj_set_style_text_font(val, &lv_font_montserrat_18, 0);
            lv_obj_set_style_text_color(val, lv_color_white(), 0);
            lv_label_set_text(val, "--");
            s_tpms_val[i] = val;

            lv_obj_t* unit = lv_label_create(cap);
            lv_obj_set_style_text_font(unit, &lv_font_montserrat_12, 0);
            lv_obj_set_style_text_color(unit, lv_color_make(0x8A, 0x93, 0xA0), 0);
            lv_label_set_text(unit, "PSI");
            s_tpms_unit[i] = unit;
        }
    }

    // =================  限速牌＋超速閃爍＋車內外溫度（頂部中軸真空區）=================
    // 數據源：car.speedLimitKmh（0＝無資料唔顯示）／car.speeding（閃爍閘）／
    //  car.insideTempC+insideTempValid／car.outsideTempC+outsideTempValid（SNA 唔顯示）。
    s_limit_label = lv_label_create(lv_scr_act());
    lv_obj_set_style_text_font(s_limit_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_limit_label, lv_color_white(), 0);
    lv_label_set_text(s_limit_label, "");
    lv_obj_align(s_limit_label, LV_ALIGN_CENTER, 0, -158);
    lv_obj_add_flag(s_limit_label, LV_OBJ_FLAG_HIDDEN);

    // §114 車內外溫度膠囊（參考圖雙色 pill）：藍＝車內（風扇＋「22°C」）喺左、
    //   橙＝車外（太陽＋「28°C」）喺右。圖標 CHROMA_KEYED（黑=透明）直接貼漸變底；
    //   膠囊內數字仍食 §112 temp_band_color 色帶（>25 紅／<18 冰藍／否則白）。
    //   幾何（§125 加長 72→88、中心 ∓40→∓48）：88×26 @ CENTER(∓48,−160)
    //   ⇒ x 左 141..229／右 237..325、y 60..86——中縫照舊 8 px；左緣開始壓住
    //   FL/FR 胎壓膠囊（x 77..159/307..389，y 81..109）~18 px，但 y 只重疊
    //   81..85 五行、又係圓角外緣，視覺輕微。P 槽（y312..337）純黑真空帶照常食。
    //   盒避開 AP 方向盤圖標；限速牌停用中，佢重開时要連同本行一併搬
    {
        auto make_temp_pill = [](lv_obj_t** lbl_out, const void* icon_src,
                                 lv_color_t bg1, lv_color_t bg2, lv_color_t bdr,
                                 int x_off) -> lv_obj_t* {
            lv_obj_t* pill = lv_obj_create(lv_scr_act());
            lv_obj_set_size(pill, TEMP_PILL_W, TEMP_PILL_H);
            make_clean_box(pill);
            lv_obj_set_style_radius(pill, TEMP_PILL_H / 2, 0);
            lv_obj_set_style_bg_color(pill, bg1, 0);
            lv_obj_set_style_bg_grad_color(pill, bg2, 0);
            lv_obj_set_style_bg_grad_dir(pill, LV_GRAD_DIR_HOR, 0);
            // §119（§107b 教過：LV_DITHER_GRADIENT 只係編譯開關，dither 係 per-object
            //  樣板、默認 NONE）：72px 橫漸變無呢行就有帶狀風險；aeb/pedal/ap 都有，
            //  §114 新加的膠囊當時漏咗。ORDERED＝固定 Bayer 矩陣、零動態分配。
            lv_obj_set_style_bg_dither_mode(pill, LV_DITHER_ORDERED, 0);
            lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
            lv_obj_set_style_border_color(pill, bdr, 0);
            lv_obj_set_style_border_width(pill, 2, 0);
            lv_obj_set_style_border_opa(pill, LV_OPA_COVER, 0);
            lv_obj_t* ic = lv_img_create(pill);
            lv_img_set_src(ic, icon_src);
            lv_obj_align(ic, LV_ALIGN_LEFT_MID, 5, 0);
            *lbl_out = lv_label_create(pill);
            lv_obj_set_style_text_font(*lbl_out, &lv_font_montserrat_16, 0);
            lv_obj_set_style_text_color(*lbl_out, lv_color_white(), 0);
            lv_label_set_text(*lbl_out, "");
            lv_obj_align(*lbl_out, LV_ALIGN_RIGHT_MID, -6, 0);
            lv_obj_align(pill, LV_ALIGN_CENTER, x_off, TEMP_PILL_Y_TOP);
            lv_obj_add_flag(pill, LV_OBJ_FLAG_HIDDEN);
            return pill;
        };
        s_temp_pill_in = make_temp_pill(
            &s_temp_lbl_in, &lv_ic_fan,
            lv_color_make(0x2A, 0x6E, 0xA6), lv_color_make(0x0E, 0x2E, 0x45),
            lv_color_make(0x8C, 0xC6, 0xF0), -TEMP_PILL_X_OFF);
        s_temp_pill_out = make_temp_pill(
            &s_temp_lbl_out, &lv_ic_sun,
            lv_color_make(0x4A, 0x2A, 0x08), lv_color_make(0xB9, 0x6A, 0x16),
            lv_color_make(0xF0, 0xB2, 0x67), TEMP_PILL_X_OFF);
    }

    // 車燈狀態指示圖標：pack 口徑 C==4 近光、y==1 遠光、T==1 前霧燈。
    //   擺位喺中軸帶右側（x 半寬 64，最遠像素 r≈183 <215）。
    s_light_label = lv_label_create(lv_scr_act());
    lv_obj_set_style_text_font(s_light_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_light_label, lv_color_make(0x30, 0xD1, 0x58), 0);
    lv_label_set_text(s_light_label, "");
    lv_obj_align(s_light_label, LV_ALIGN_CENTER, 64, -158);
    lv_obj_add_flag(s_light_label, LV_OBJ_FLAG_HIDDEN);

    // 能耗條：222×16 @ BOTTOM_MID(0,-89)。
    //   底部中軸帶（screen y）逐項量過嘅值：
    //     334..361  下排胎壓膠囊 RL/RR（82×28 @ CENTER ±115/+125）
    //     361..377  本條
    //     378..422  檔位徽章 s_gear_box（48×44 @ BOTTOM_MID(0,-44)，x 209..256）
    //   ⚠ 徽章嘅 -44 係**底緣**偏移（h=44 ⇒ 378 起），唔好當做頂緣 y=422：
    //     據錯誤數字行算落去 -64 會同徽章 x 209..256 重疊 49×16。
    //   真正嘅瓶頸唔喺本條，而喺「車速墨底 334 → 本條頂 361 只有 27px，而胎壓膠囊要 28px」
    //   （見上面擺位段）。
    //   滿格闊 222（半寬 111）：底部角 r＝√(111²+145²)≈183 ≤215 安全；再貼屏底就會出圓幕。
#if HUD_AUX_BADGES
    s_effort_bar = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_effort_bar, 222, 16);   // 滿格 222px（功率條上限同解碼層對齊）
    make_clean_box(s_effort_bar);
    lv_obj_set_style_bg_color(s_effort_bar, lv_color_make(0xFF, 0x95, 0x00), 0);
    lv_obj_set_style_bg_opa(s_effort_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_effort_bar, 0, 0);
    lv_obj_set_style_radius(s_effort_bar, 8, 0);
    lv_obj_align(s_effort_bar, LV_ALIGN_BOTTOM_MID, 0, -89);   // 維持 −89（一度落去 −64 會同檔位徽章重疊 49×16，已復原；見上面帶表）
    lv_obj_add_flag(s_effort_bar, LV_OBJ_FLAG_HIDDEN);
#endif  // HUD_AUX_BADGES（：能耗條預設唔渲染）

    // ================= FSD 3D 立體轉向引導光毯系統 =================
    // 優：lv_canvas（PSRAM 直寫緩衝，fsd_canvas_render 逐幀填像素）
    //   ⇒ 光毯唔再喺 DRAW_MAIN 逐圖元 raster，亦唔會俾其他 widget 失效拖行重畫。
    // 降：PSRAM 攞唔到 651 KB ⇒ 還原舊 466×466 box ＋ fsd_carpet_draw_cb 路徑。
    s_fsd_cbuf = (uint8_t *)heap_caps_malloc(FSD_CV_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_fsd_cbuf != nullptr) {
        memset(s_fsd_cbuf, 0, FSD_CV_BYTES);   // 全透明起手
        s_fsd_carpet = lv_canvas_create(s_drive_layer);
        lv_canvas_set_buffer(s_fsd_carpet, s_fsd_cbuf, 466, 466, LV_IMG_CF_TRUE_COLOR_ALPHA);
    } else {
        s_fsd_carpet = lv_obj_create(s_drive_layer);
        lv_obj_set_size(s_fsd_carpet, 466, 466);
        make_clean_box(s_fsd_carpet);
        lv_obj_set_style_bg_opa(s_fsd_carpet, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(s_fsd_carpet, 0, 0);
        lv_obj_add_event_cb(s_fsd_carpet, fsd_carpet_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    }
    lv_obj_center(s_fsd_carpet);
    lv_obj_add_flag(s_fsd_carpet, LV_OBJ_FLAG_HIDDEN);
    Serial.printf("[UI] fsd carpet path=%s psram_free=%lu\n",
                  s_fsd_cbuf ? "canvas" : "cb-fallback",
                  (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));



    // ================= §S3 D 檔：動態 G 值球（`HUD_GMETER`）=================
    // z 序：建立喺 s_speed_box **之前** ⇒ 車速數字永遠蓋喺球上面（球同三位數極端墨跡
    //   有約 12 px 角部摩擦，邊際摩擦由「數字優先」承擔，唔靠座標再挪）。
    // 預設 HIDDEN：閘門（D ∧ speed>25 ∧ 光毯收 ∧ 左後胎壓膠囊收）成立先上屏。
#if HUD_GMETER
    s_gm_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_gm_box, GM_BOX_SIZE, GM_BOX_SIZE);
    make_clean_box(s_gm_box);
    lv_obj_set_style_bg_opa(s_gm_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_gm_box, 0, 0);
    lv_obj_add_event_cb(s_gm_box, gmeter_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_align(s_gm_box, LV_ALIGN_CENTER, GM_BOX_DX, GM_BOX_DY);
    lv_obj_add_flag(s_gm_box, LV_OBJ_FLAG_HIDDEN);

    s_gm_dot = lv_obj_create(s_gm_box);
    lv_obj_set_size(s_gm_dot, GM_DOT_SIZE, GM_DOT_SIZE);
    make_clean_box(s_gm_dot);
    lv_obj_set_style_radius(s_gm_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_gm_dot, lv_color_make(0x4D, 0xD0, 0xE1), 0);
    lv_obj_set_style_bg_opa(s_gm_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_gm_dot, 0, 0);
    // 起手喺靶心原點（用 navi_set_pos ⇒ 同 update 段同一個讀回域：lv_obj_get_x/y）。
    navi_set_pos(s_gm_dot, (GM_BOX_SIZE - GM_DOT_SIZE) / 2, (GM_BOX_SIZE - GM_DOT_SIZE) / 2);
#endif  // HUD_GMETER

#if HUD_NAV_ANCS
    // ================= §S5 媒體面（D/N 膠囊＋P 檔黑膠）=================
    // 建立位置喺 s_speed_box **之前** ⇒ 車速數字永遠贏 z 序（紅線 1）；全部 HIDDEN
    //   起手、全部靜態定位（一次 align，update 段永不重寫座標）。
    // ⚠ 呢度加嘅 8 粒物件全部係「隱藏待命」：LVGL 唔會為 HIDDEN 物件繪製，
    //   所以穩態行車嘅每幀成本＝零（只有內容變更嗰一下先有寫入）。
    s_media_pill = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_media_pill, MEDIA_PILL_W, MEDIA_PILL_H);
    make_clean_box(s_media_pill);
    lv_obj_set_style_radius(s_media_pill, MEDIA_PILL_H / 2, 0);
    lv_obj_set_style_bg_color(s_media_pill, lv_color_make(12, 14, 18), 0);
    lv_obj_set_style_bg_opa(s_media_pill, LV_OPA_70, 0);
    lv_obj_set_style_border_width(s_media_pill, 1, 0);
    lv_obj_set_style_border_color(s_media_pill, lv_color_make(58, 64, 74), 0);
    lv_obj_set_style_border_opa(s_media_pill, LV_OPA_70, 0);
    lv_obj_align(s_media_pill, LV_ALIGN_BOTTOM_MID, MEDIA_PILL_DX, MEDIA_PILL_DY);
    lv_obj_add_flag(s_media_pill, LV_OBJ_FLAG_HIDDEN);

    s_media_pill_lbl = lv_label_create(s_media_pill);
    lv_obj_set_size(s_media_pill_lbl, MEDIA_PILL_TEXT_W, MEDIA_PILL_H - 2);
    make_clean_box(s_media_pill_lbl);
    lv_label_set_long_mode(s_media_pill_lbl, LV_LABEL_LONG_DOT);
    // §S7：歌名行食中文庫（本庫自帶 ASCII＋tabular 數字 ⇒「26°C 多雲」一行內混排唔使鏈）
    lv_obj_set_style_text_font(s_media_pill_lbl, &lv_font_cjk_16, 0);
    lv_obj_set_style_text_color(s_media_pill_lbl, lv_color_white(), 0);
    lv_obj_set_style_text_align(s_media_pill_lbl, LV_TEXT_ALIGN_CENTER, 0);
    navi_set_pos(s_media_pill_lbl, (MEDIA_PILL_W - MEDIA_PILL_TEXT_W) / 2, 1);
    lv_label_set_text(s_media_pill_lbl, "");

    // ---- P 檔黑膠：盤盒（靜態自繪）＋進度弧＋唱針點＋兩行文字 ----
    s_vinyl_disc = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_vinyl_disc, VINYL_BOX_SIZE, VINYL_BOX_SIZE);
    make_clean_box(s_vinyl_disc);
    lv_obj_set_style_bg_opa(s_vinyl_disc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_vinyl_disc, 0, 0);
    lv_obj_add_event_cb(s_vinyl_disc, vinyl_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_align(s_vinyl_disc, LV_ALIGN_CENTER, 0, VINYL_DY);
    lv_obj_add_flag(s_vinyl_disc, LV_OBJ_FLAG_HIDDEN);

    s_vinyl_arc = lv_arc_create(s_vinyl_disc);
    lv_obj_set_size(s_vinyl_arc, VINYL_ARC_SIZE, VINYL_ARC_SIZE);
    lv_obj_center(s_vinyl_arc);
    // KNOB 係 lv_arc 內建嘅拖曳手柄，呢度唔係 control ⇒ 成粒 style 移除（唔准靠
    //   「設透明」壓住，殘留 widget 仍會食失效面積）。
    lv_obj_remove_style(s_vinyl_arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(s_vinyl_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_bg_opa(s_vinyl_arc, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_arc_set_bg_angles(s_vinyl_arc, 0, 360);
    lv_arc_set_rotation(s_vinyl_arc, VINYL_ROT_DEG);   // 0% = 12 點鐘（同充電環口徑）
    lv_arc_set_angles(s_vinyl_arc, 0, 0);
    lv_obj_set_style_arc_width(s_vinyl_arc, VINYL_ARC_W, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_vinyl_arc, lv_color_make(28, 32, 40), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_vinyl_arc, VINYL_ARC_W, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_vinyl_arc, lv_color_make(0x4D, 0xD0, 0xE1), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_vinyl_arc, true, LV_PART_INDICATOR);
    lv_obj_add_flag(s_vinyl_arc, LV_OBJ_FLAG_HIDDEN);

    s_vinyl_dot = lv_obj_create(s_vinyl_disc);
    lv_obj_set_size(s_vinyl_dot, VINYL_DOT_SIZE, VINYL_DOT_SIZE);
    make_clean_box(s_vinyl_dot);
    lv_obj_set_style_radius(s_vinyl_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_vinyl_dot, lv_color_make(0x4D, 0xD0, 0xE1), 0);
    lv_obj_set_style_bg_opa(s_vinyl_dot, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_vinyl_dot, 0, 0);
    // 起手喺 0%（12 點鐘）：圓心取 `VINYL_DISC_C`（盒本地 68，同 `vinyl_draw_cb` 嘅碟心
    //   同 `lv_arc get_center()` 嘅弧心逐位一致）⇒ 針同弧頭永遠對得住，唔使等 update。
    //   12 點鐘 ⇒ x 置中、y 上移一個軌道半徑（cos270=0、sin270=−1）。
    navi_set_pos(s_vinyl_dot, VINYL_DISC_C - VINYL_DOT_SIZE / 2,
                 VINYL_DISC_C - VINYL_NEEDLE_R - VINYL_DOT_SIZE / 2);
    lv_obj_add_flag(s_vinyl_dot, LV_OBJ_FLAG_HIDDEN);

    s_vinyl_title = lv_label_create(s_drive_layer);
    lv_obj_set_size(s_vinyl_title, VINYL_TEXT_W, 19);   // lv_font_cjk_16 行高（§S7）
    make_clean_box(s_vinyl_title);
    lv_label_set_long_mode(s_vinyl_title, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s_vinyl_title, &lv_font_cjk_16, 0);
    lv_obj_set_style_text_color(s_vinyl_title, lv_color_white(), 0);
    lv_obj_set_style_text_align(s_vinyl_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_vinyl_title, LV_ALIGN_CENTER, 0, VINYL_TITLE_DY);
    lv_label_set_text(s_vinyl_title, "");
    lv_obj_add_flag(s_vinyl_title, LV_OBJ_FLAG_HIDDEN);

    s_vinyl_artist = lv_label_create(s_drive_layer);
    lv_obj_set_size(s_vinyl_artist, VINYL_TEXT_W, 15);  // lv_font_cjk_12 行高（§S7）
    make_clean_box(s_vinyl_artist);
    lv_label_set_long_mode(s_vinyl_artist, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s_vinyl_artist, &lv_font_cjk_12, 0);
    lv_obj_set_style_text_color(s_vinyl_artist, lv_color_make(176, 186, 198), 0);
    lv_obj_set_style_text_align(s_vinyl_artist, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_vinyl_artist, LV_ALIGN_CENTER, 0, VINYL_ARTIST_DY);
    lv_label_set_text(s_vinyl_artist, "");
    lv_obj_add_flag(s_vinyl_artist, LV_OBJ_FLAG_HIDDEN);

    // ================= §S6 車主簡報卡（280×72 圓心帶，12 s 收起）=================
    // 建立順序喺黑膠**之後**、s_speed_box **之前** ⇒ 同帶之內簡報贏 z 序（優先序
    //   寫死喺 NaviUI.h §S6），而車速數字永遠再贏過簡報（紅線 1）。
    // ⚠ 280>128 ⇒ 過唔到 `hudAnimAdmit()`：只准顯隱、唔准 lv_anim（紅線 2）。
    // ⚠ 卡內兩行用**固定槽**（BRIEF_LINE1_Y／LINE2_Y）：得返一行時另一行 HIDDEN，
    //   位置唔靠「得邊行」改座標 ⇒ 改座標就係第二份几何真相，會漂。
    s_brief_card = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_brief_card, BRIEF_CARD_W, BRIEF_CARD_H);
    make_clean_box(s_brief_card);
    lv_obj_set_style_radius(s_brief_card, 12, 0);
    lv_obj_set_style_bg_color(s_brief_card, lv_color_make(10, 12, 16), 0);
    lv_obj_set_style_bg_opa(s_brief_card, LV_OPA_80, 0);
    lv_obj_set_style_border_width(s_brief_card, 1, 0);
    lv_obj_set_style_border_color(s_brief_card, lv_color_make(58, 64, 74), 0);
    lv_obj_set_style_border_opa(s_brief_card, LV_OPA_70, 0);
    lv_obj_align(s_brief_card, LV_ALIGN_CENTER, 0, BRIEF_CARD_DY);
    lv_obj_add_flag(s_brief_card, LV_OBJ_FLAG_HIDDEN);

    // 兩行一律 `lv_font_cjk_16`（§S7 千字庫；同膠囊歌名同級別）：本庫**自帶** ASCII＋tabular
    //   數字 ⇒「26°C 多雲」呢類混排一行食晒，唔靠 LVGL fallback 鏈（落鏈要有兩粒 font 同時喺度，
    //   等於兩份行高真相，遲早分岔）。行高 19／base_line 5（montserrat_16 係 18／3）⇒ 成行墨跡
    //   比舊稿低 1 px，卡內仍淨 17 px 縫 ⇒ 座標照舊唔郁。缺字先至食 `LV_USE_FONT_PLACEHOLDER`。
    s_brief_line1 = lv_label_create(s_brief_card);
    lv_obj_set_size(s_brief_line1, BRIEF_TEXT_W, 19);   // lv_font_cjk_16 行高
    make_clean_box(s_brief_line1);
    lv_label_set_long_mode(s_brief_line1, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s_brief_line1, &lv_font_cjk_16, 0);
    lv_obj_set_style_text_color(s_brief_line1, lv_color_white(), 0);
    lv_obj_set_style_text_align(s_brief_line1, LV_TEXT_ALIGN_CENTER, 0);
    navi_set_pos(s_brief_line1, (BRIEF_CARD_W - BRIEF_TEXT_W) / 2, BRIEF_LINE1_Y);
    lv_label_set_text(s_brief_line1, "");
    lv_obj_add_flag(s_brief_line1, LV_OBJ_FLAG_HIDDEN);

    s_brief_line2 = lv_label_create(s_brief_card);
    lv_obj_set_size(s_brief_line2, BRIEF_TEXT_W, 19);
    make_clean_box(s_brief_line2);
    lv_label_set_long_mode(s_brief_line2, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_font(s_brief_line2, &lv_font_cjk_16, 0);
    lv_obj_set_style_text_color(s_brief_line2, lv_color_make(176, 186, 198), 0);
    lv_obj_set_style_text_align(s_brief_line2, LV_TEXT_ALIGN_CENTER, 0);
    navi_set_pos(s_brief_line2, (BRIEF_CARD_W - BRIEF_TEXT_W) / 2, BRIEF_LINE2_Y);
    lv_label_set_text(s_brief_line2, "");
    lv_obj_add_flag(s_brief_line2, LV_OBJ_FLAG_HIDDEN);
#endif  // HUD_NAV_ANCS

    // ================= D 檔：時速上下左右絕對幾何置中 (168px / 108px HOLD)=================
    s_speed_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_speed_box, 466, 466);
    make_clean_box(s_speed_box);
    lv_obj_set_style_bg_opa(s_speed_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_speed_box, 0, 0);
    lv_obj_center(s_speed_box);

    s_speed_label = lv_label_create(s_speed_box);
    lv_obj_set_style_text_font(s_speed_label, &lv_font_uni_280, 0);  // 車速主級字 280（兩位數）；三位數自動負字距，見 updateDriveLayer D 檔段
    lv_obj_set_style_text_color(s_speed_label, lv_color_white(), 0);
    lv_label_set_text(s_speed_label, "85");
    lv_obj_align(s_speed_label, LV_ALIGN_CENTER, 0, -7);  // 車速再上移 10px（3→−7）

    // §116⑤ 用家指令：呢個標籤由「MPH 停用 ⇒ 恆隱藏」嘅死物件改造成 D 檔**靜態
    //   單位錨**——字串恆定「km/h」，所以車速逐幀變化永遠同佢無關係（唔會跟住重繪）；
    //   可見性只由「D 檔 ∧ 非 HOLD ∧ 光毯唔喺屏」三個閘切換（見 updateDriveLayer D 段）。
    //   幾何：s_speed_box 係 466×466 置中 ⇒ CENTER 偏移即螢幕座標，y 233+112=345
    //   （ms18 墨跡 ≈345..363），喺主速數（uni_280，底 ≈330）之下、檔位徽章之上。
    s_kmh_label = lv_label_create(s_speed_box);
    lv_obj_set_style_text_font(s_kmh_label, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_color(s_kmh_label, lv_color_make(0x68, 0x70, 0x7C), 0);
    lv_label_set_text(s_kmh_label, "km/h");
    lv_obj_align(s_kmh_label, LV_ALIGN_CENTER, 0, 112);
    lv_obj_add_flag(s_kmh_label, LV_OBJ_FLAG_HIDDEN);

    // ================= D 檔：羅盤方位三角形指示器（根據 heading 移動到螢幕邊緣）=================
    // ★ 使用 lv_layer_top() 確保永遠在最上層，唔會被充電 UI 遮擋
    lv_obj_t* layer_top = lv_layer_top();
    s_heading_box = lv_obj_create(layer_top);
    lv_obj_set_size(s_heading_box, 40, 40);  // 三角形外框大小
    lv_obj_set_style_bg_opa(s_heading_box, LV_OPA_TRANSP, 0);  // 透明背景
    lv_obj_set_style_border_width(s_heading_box, 0, 0);
    lv_obj_clear_flag(s_heading_box, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_heading_box, heading_triangle_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_flag(s_heading_box, LV_OBJ_FLAG_HIDDEN);

    // ================= §95 哨兵告警閃動層（top layer，最後建立 ⇒ 蓋住一切）=================
    // 預設 HIDDEN＋opa=TRANSP：閒時零寫入、零渲染成本。
    s_sentry_flash = lv_obj_create(layer_top);
    lv_obj_set_size(s_sentry_flash, 466, 466);
    make_clean_box(s_sentry_flash);
    lv_obj_set_style_radius(s_sentry_flash, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_sentry_flash, 0, 0);
    lv_obj_set_style_bg_color(s_sentry_flash, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_bg_opa(s_sentry_flash, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(s_sentry_flash, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_sentry_flash, LV_OBJ_FLAG_HIDDEN);

    // 速度數字 tile 快速路徑——前置驗證全過才建立影像並啟用
    speed_tiles_init();

    // ================= P 檔：Loading 畫面（未連線時顯示）=================
    s_p_loading_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_p_loading_box, 466, 466);
    make_clean_box(s_p_loading_box);
    lv_obj_set_style_bg_opa(s_p_loading_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_p_loading_box, 0, 0);
    lv_obj_center(s_p_loading_box);
    lv_obj_add_flag(s_p_loading_box, LV_OBJ_FLAG_HIDDEN);

    // 464 框呼吸燈光環（§106：466 框弧外緣 y=−1 出屏被裁成頂部 1px 黑線 ⇒ 收 2px）
    s_p_loading_arc = lv_arc_create(s_p_loading_box);
    lv_obj_set_size(s_p_loading_arc, 464, 464);
    lv_arc_set_rotation(s_p_loading_arc, 0);
    lv_arc_set_bg_angles(s_p_loading_arc, 0, 360);
    lv_arc_set_angles(s_p_loading_arc, 0, 360);
    lv_obj_set_style_arc_width(s_p_loading_arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_p_loading_arc, lv_color_make(20, 30, 45), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(s_p_loading_arc, false, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_p_loading_arc, 8, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_p_loading_arc, lv_color_make(0x00, 0xE6, 0x76), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_p_loading_arc, false, LV_PART_INDICATOR);
    lv_obj_remove_style(s_p_loading_arc, NULL, LV_PART_KNOB);
    lv_obj_center(s_p_loading_arc);

    s_p_loading_lbl = lv_label_create(s_p_loading_box);
    lv_obj_set_style_text_font(s_p_loading_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_p_loading_lbl, lv_color_white(), 0);
    lv_obj_set_style_text_align(s_p_loading_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_p_loading_lbl, "CONNECTING");
    lv_obj_align(s_p_loading_lbl, LV_ALIGN_CENTER, 0, -128);

    s_p_loading_sub = lv_label_create(s_p_loading_box);
    lv_obj_set_style_text_font(s_p_loading_sub, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_p_loading_sub, lv_color_make(140, 170, 205), 0);
    lv_obj_set_style_text_align(s_p_loading_sub, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_p_loading_sub, "WAITING FOR VEHICLE");
    lv_obj_align(s_p_loading_sub, LV_ALIGN_CENTER, 0, -100);

    // BLE 連線除錯面板（獨立位於內框區域）
    // BLE 連線除錯面板：收進 HUD_DEBUG_UI（出廠版唔編譯）
#if HUD_DEBUG_UI
    s_ble_dbg_box = lv_obj_create(s_p_loading_box);
    lv_obj_set_size(s_ble_dbg_box, 340, 180);
    make_clean_box(s_ble_dbg_box);
    lv_obj_set_style_bg_color(s_ble_dbg_box, lv_color_make(10, 16, 26), 0);
    lv_obj_set_style_bg_opa(s_ble_dbg_box, LV_OPA_80, 0);
    lv_obj_set_style_border_width(s_ble_dbg_box, 1, 0);
    lv_obj_set_style_border_color(s_ble_dbg_box, lv_color_make(40, 60, 85), 0);
    lv_obj_set_style_radius(s_ble_dbg_box, 12, 0);
    lv_obj_set_style_pad_all(s_ble_dbg_box, 6, 0);
    lv_obj_align(s_ble_dbg_box, LV_ALIGN_CENTER, 0, 30);

    s_ble_dbg_label = lv_label_create(s_ble_dbg_box);
    lv_obj_set_width(s_ble_dbg_label, 328);
    lv_obj_set_style_text_font(s_ble_dbg_label, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_ble_dbg_label, lv_color_make(160, 220, 255), 0);
    lv_obj_set_style_text_line_space(s_ble_dbg_label, 2, 0);
    lv_obj_set_style_text_align(s_ble_dbg_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(s_ble_dbg_label, "BLE DEBUG");
    lv_obj_align(s_ble_dbg_label, LV_ALIGN_CENTER, 0, 0);
#endif  // HUD_DEBUG_UI

    // ================= P 檔：充電專屬版面 =================
    s_p_charging_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_p_charging_box, 466, 466);
    make_clean_box(s_p_charging_box);
    lv_obj_set_style_bg_opa(s_p_charging_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_p_charging_box, 0, 0);
    lv_obj_center(s_p_charging_box);
    lv_obj_add_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN);

    // 外環 = **SOC 進度環**：MAIN 係暗底滿環（100% 嘅軌跡），INDICATOR 由亮綠按
    //   實際 SOC 掃角度。
    //   §106：canvas 模式（正常）呢弧**全體 HIDDEN**，軌跡＋彗星全部由 LUT 自繪
    //   （外緣 r=232 全入屏）；466 框時佢 MAIN 外緣繪喺 y=−1 被面板邊裁走，
    //   就係用家見到嘅「頂部 1px 黑線」。降級模式（冇 PSRAM buffer）先放行，
    //   尺寸收 464 ⇒ 中心 (233,233)、外緣 232，同樣唔出屏。
    //   ⚠ lv_arc 改角度 = 全螢幕重繪，故角度**只在 SOC 變更時寫**。
    s_arc_charging = lv_arc_create(s_p_charging_box);
    lv_obj_set_size(s_arc_charging, 464, 464);
    // 起點 = 12 點鐘。LVGL 8 角度映射：0°=3 點、90°=6 點（螢幕 y 向下 ⇒ 值递增係
    //   順時針）⇒ 12 點鐘係 **270°**；寫 90° 會把 0% 推到正下方。
    lv_arc_set_rotation(s_arc_charging, CHARGE_RING_ROT);
    lv_arc_set_bg_angles(s_arc_charging, 0, 360);
    lv_arc_set_angles(s_arc_charging, 0, 0);
    // 線寬 CHARGE_RING_W：LVGL 嘅 arc radius 係**外緣**，筆畫帶 = [radius−width, radius]
    //   ⇒ 外緣黐面板邊；軌跡同進度同寬先係「粗框」而唔係「雙線」。
    lv_obj_set_style_arc_width(s_arc_charging, CHARGE_RING_W, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc_charging, lv_color_make(0x0b, 0x3a, 0x27), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(s_arc_charging, false, LV_PART_MAIN);
    // 本弧嘅 INDICATOR 讓位畀 canvas 漸變環（下方 s_charge_ring_cv）⇒ 寬 0 徹底消音，
    //   唔留第二層實色进度同漸變環撚花。
    lv_obj_set_style_arc_width(s_arc_charging, 0, LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_arc_charging, false, LV_PART_INDICATOR);
    lv_obj_remove_style(s_arc_charging, NULL, LV_PART_KNOB);
    lv_obj_center(s_arc_charging);

    // 漸變動態充電環＝lv_canvas 直寫（淘汰 12 段弧：每 tick 12×全屏 bbox 失效＋逐弧
    //   raster 會卡屏）。環帶 r∈(CHARGE_RING_R_IN,CHARGE_RING_R_OUT]、中心 232.5，
    //   同 arc radius 語義一致（寬一律食 CHARGE_RING_W ⇒ 軌跡同彗星帶同步幼，
    //   外緣照舊黐面板邊）；
    //   deg = 12 點鐘起順時針（CHARGE_RING_ROT=270 嘅 canvas 等價）。
    //   帶像素預列成 LUT ⇒ 每次重繪只寫 s_ring_px_n（§110③ W=6 時 ≈8,630），
    //   帶以外填 chroma key（純黑）⇒ canvas 混合時透明，唔蓋背景車身圖。
    do {
        const size_t buf_bytes = (size_t)466 * 466 * sizeof(uint16_t);
        s_ring_buf = (uint16_t*)heap_caps_malloc(buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_ring_buf) break;
        memset(s_ring_buf, 0, buf_bytes);
        const float cx = 232.5f, cy = 232.5f;
        uint32_t n = 0;
        for (int y = 0; y < 466; y++) {
            const float dy = y - cy;
            for (int x = 0; x < 466; x++) {
                const float dx = x - cx;
                const float r = sqrtf(dx * dx + dy * dy);
                if (r <= (float)CHARGE_RING_R_IN || r > (float)CHARGE_RING_R_OUT) continue;
                float a = atan2f(dy, dx) * 57.29577951308232f + 90.0f;  // 12 點=0，順時針+
                while (a < 0.0f) a += 360.0f;
                if (a >= 360.0f) a -= 360.0f;
                if ((uint32_t)a < 360u) n++;
            }
        }
        s_ring_px = (uint32_t*)heap_caps_malloc((size_t)n * sizeof(uint32_t),
                                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_ring_px) { heap_caps_free(s_ring_buf); s_ring_buf = nullptr; break; }
        uint32_t k = 0;
        for (int y = 0; y < 466; y++) {
            const float dy = y - cy;
            for (int x = 0; x < 466; x++) {
                const float dx = x - cx;
                const float r = sqrtf(dx * dx + dy * dy);
                if (r <= (float)CHARGE_RING_R_IN || r > (float)CHARGE_RING_R_OUT) continue;
                float a = atan2f(dy, dx) * 57.29577951308232f + 90.0f;
                while (a < 0.0f) a += 360.0f;
                if (a >= 360.0f) a -= 360.0f;
                const uint32_t deg = (uint32_t)a;
                if (deg >= 360u) continue;
                // §122：bits28..31 加徑向欄 cls = (int)r − R_IN（0..6，6 欄 × 1px），
                //   俺 repaint／composite 逐像素 O(1) 查弧遮蔽表，唔使開方。
                uint32_t cls = (uint32_t)r - (uint32_t)CHARGE_RING_R_IN;
                if (cls > 6u) cls = 6u;   // r 恰好 === R_OUT（理論唔會，鉗位防越界）
                s_ring_px[k++] = (cls << 28) | (deg << 18) | (uint32_t)(y * 466 + x);
            }
        }
        s_ring_px_n = k;
        for (int i = 0; i < 360; i++) s_ring_occ[i] = 7u;   // §122 初始＝全冇遮蔽
        // §109① 取證：環帶幾何一行落檔 ⇒ 用家唔使目測 2px 有冇生效。`px`＝LUT 条目
        //   數（正比於帶面積）：W 10→8 ⇒ r∈(222,232] 變 (232−8,232]=(224,232]，
        //   逐像素重算（同上面兩個循環同款數學）實得 **14324 → 11456**（−20.2%）。
        //   ⚠ 呢行喺 boot 早期、USB-CDC 未俾 host 接上嘅窗口入面，枱架通常睇唔到
        //   （開端口先 reset ⇒ reset 後首 ~2 s 嘅 print 會掉）；實車/後期接線先有用。
        Serial.printf("[CHGRING] w=%d r=%d..%d px=%u\n",
                      (int)CHARGE_RING_W, (int)CHARGE_RING_R_IN, (int)CHARGE_RING_R_OUT,
                      (unsigned)k);
        s_charge_ring_cv = lv_canvas_create(s_p_charging_box);
        lv_canvas_set_buffer(s_charge_ring_cv, s_ring_buf, 466, 466,
                             LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED);
        lv_obj_clear_flag(s_charge_ring_cv, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_center(s_charge_ring_cv);
        // §106：canvas 模式 ⇒ 軌跡由 LUT 自繪，466 框弧（外緣 233 出屏）退場。
        //   唔收：頂部「1px 黑線」就係佢 MAIN 軌跡被面板邊裁走嘅切口。
        lv_obj_add_flag(s_arc_charging, LV_OBJ_FLAG_HIDDEN);
    } while (false);
    if (!s_charge_ring_cv) {
        // PSRAM 削到攞唔起 buffer ⇒ 降級回單一實色 INDICATOR（有環好過冇環）
        lv_obj_set_style_arc_width(s_arc_charging, CHARGE_RING_W, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(s_arc_charging, lv_color_make(255, 149, 10), LV_PART_INDICATOR);
    }

    s_charge_val_label = lv_label_create(s_p_charging_box);
    // §92③ 充電 Hero 縮細：uni_105 → **uni_80**（line box 76→59）。上面要留位給時鐘、
    //   下面係背景車身圖 ⇒ 105 已係當刻最細嘅可用級數（uni 級距：80/105/166/226/270/297）。
    lv_obj_set_style_text_font(s_charge_val_label, &lv_font_uni_80, 0);
    lv_obj_set_style_text_color(s_charge_val_label, lv_color_white(), 0);
    lv_label_set_text(s_charge_val_label, "");

    // 閃電圖標（64x64 ARGB8888）。§121：版面改「在前、數字、%喺尾」。
    s_charge_lightning = lv_img_create(s_p_charging_box);
    lv_img_set_src(s_charge_lightning, &lv_icon_lightning_64);
    lv_obj_set_size(s_charge_lightning, 64, 64);

    // §121 用家指令：加回「%」，比 uni_80 數字細 ⇒ 獨立 montserrat_28 標籤。
    //   文字恆「%」（寫一次）、恆白（同 §110① 口徑）；顯隱跟 s_p_charging_box 成組。
    s_charge_pct_label = lv_label_create(s_p_charging_box);
    lv_obj_set_style_text_font(s_charge_pct_label, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_charge_pct_label, lv_color_white(), 0);
    lv_label_set_text(s_charge_pct_label, "%");

    // 狀態字：§139 用家「公里數同餘下充電時間兩行互換」⇒ NaviUI.h 兩個槽位值對調
    //   （CHG_Y_STATUS 346／CHG_Y_RANGE 382，後者 §141 再上移 20），本行喺上面、48px 續航行喺下面。文字只准來自
    //   `charge_label_75h` 已證取值＋剩餘時間 ⇒ COMPLETE／STOPPED／「0H31M LEFT」；
    //   "CHARGING" 要 `~CHG` 載體有實證先會出。
    //   幾何：ms_16 墨跡 ~346..366 喺上面寬帶，最長字串 "CHARGE COMPLETE"
    //   （ms_16＋letter_space 2）≈195 寬綽有餘（舊 402 位先至要計 r≈213）。
    s_charge_spec_label = lv_label_create(s_p_charging_box);
    lv_obj_set_style_text_font(s_charge_spec_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_letter_space(s_charge_spec_label, 2, 0);
    lv_obj_set_style_text_color(s_charge_spec_label, lv_color_make(0x00, 0xE6, 0x76), 0);
    lv_label_set_text(s_charge_spec_label, "");
    lv_obj_align(s_charge_spec_label, LV_ALIGN_TOP_MID, 0, CHG_Y_STATUS);  // §139：值已對調（346）

    // 時鐘：單段 montserrat_28「HH:MM」（Montserrat 有 ':' 字形，唔需要分段＋圓點）。
    //   擺頂帶，水平置中喺更新段按實際文字寬度計。
    s_charge_clock_lbl = lv_label_create(s_p_charging_box);
    lv_obj_set_style_text_font(s_charge_clock_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_charge_clock_lbl, lv_color_white(), 0);
    lv_label_set_text(s_charge_clock_lbl, "");

    // 續航里程：48px，擺 CHG_Y_RANGE；水平置中同样喺更新段按實際文字寬度計
    //   （呢度 set_pos 只係初始近似值），只喺變更時寫。
    s_charge_range_lbl = lv_label_create(s_p_charging_box);
    lv_obj_set_style_text_font(s_charge_range_lbl, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_charge_range_lbl, lv_color_white(), 0);
    lv_label_set_text(s_charge_range_lbl, "");
    lv_obj_set_pos(s_charge_range_lbl, 140, CHG_Y_RANGE);

    s_charge_km_lbl = lv_label_create(s_p_charging_box);
    lv_obj_set_style_text_font(s_charge_km_lbl, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_charge_km_lbl, lv_color_white(), 0);
    lv_label_set_text(s_charge_km_lbl, "km");
    // §111③：充電功率唔再設右側獨立標籤（s_charge_power_lbl 已撤），改併狀態行。

    // （6 粒流水點已刪除 ⇒ 充電動態全部由 canvas 漸變環承擔）

    // ================= R 檔：倒車超聲波雷達專屬版面 =================
    s_r_reverse_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_r_reverse_box, 466, 466);
    make_clean_box(s_r_reverse_box);
    lv_obj_set_style_bg_opa(s_r_reverse_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_r_reverse_box, 0, 0);
    lv_obj_center(s_r_reverse_box);
    lv_obj_add_flag(s_r_reverse_box, LV_OBJ_FLAG_HIDDEN);

    s_r_dist_label = lv_label_create(s_r_reverse_box);
    // R 檔車速同 D 檔統一：預設 uni_280（2 位數），3 位數時動態切換 uni_270
    lv_obj_set_style_text_font(s_r_dist_label, &lv_font_uni_280, 0);
    lv_obj_set_style_text_color(s_r_dist_label, lv_color_white(), 0);
    lv_label_set_text(s_r_dist_label, "0");   // §119⑥：init 抄 runtime 口徑（舊「0.5」係 METERS 時代遺留）
    lv_obj_align(s_r_dist_label, LV_ALIGN_CENTER, 0, -7);    // 與更新段同框

    s_r_unit_label = lv_label_create(s_r_reverse_box);
    lv_obj_set_style_text_font(s_r_unit_label, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_letter_space(s_r_unit_label, 2, 0);
    lv_obj_set_style_text_color(s_r_unit_label, lv_color_make(200, 210, 220), 0);
    lv_label_set_text(s_r_unit_label, "km/h");  // §119⑥：init＝runtime 值（舊「METERS」係早期 R 版設計殘留）
    // 量實：主字 @CENTER(0,-7)、label h=197 ⇒ 墨底緣約 y 324；
    //  本單位 @CENTER(0,112)、montserrat_18 lh≈24 ⇒ y 333..357 ⇒ 留約 9 行空、唔疊字。
    lv_obj_align(s_r_unit_label, LV_ALIGN_CENTER, 0, 112);

    s_r_corner_l = create_r_corner_arrow(0, LV_ALIGN_LEFT_MID, 25);
    s_r_corner_r = create_r_corner_arrow(1, LV_ALIGN_RIGHT_MID, -25);

    // 檔位標籤 (底部單一檔位顯示)
    // ★ 移到 lv_layer_top() 確保永遠可見，唔會被其他圖層遮擋
    s_gear_box = lv_obj_create(lv_layer_top());
    lv_obj_set_size(s_gear_box, 48, 44);
    make_clean_box(s_gear_box);
    lv_obj_set_style_radius(s_gear_box, 12, 0);
    lv_obj_set_style_border_width(s_gear_box, 1, 0);  // 2→1px：幼邊框
    lv_obj_align(s_gear_box, LV_ALIGN_BOTTOM_MID, 0, -44);

    s_gear_label = lv_label_create(s_gear_box);
    lv_obj_set_style_text_font(s_gear_label, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(s_gear_label, lv_color_white(), 0);
    // 初始空字串：UI 重建後快取可能唔再覆蓋建立時嘅文字 ⇒ 空字串保證首幀必定刷新。
    lv_label_set_text(s_gear_label, "");
    lv_obj_center(s_gear_label);

    // 警示一律走非文字層：車門 = 6 區紅弧、BSM = 紅漸變帶、胎壓 = 四角膠囊閃紅、
    //  AP = 圓框閃動、AEB = 紅背景。HUD 唔設跳框 alert 文字。


    // 驅動模式徽章：D 檔顯示單字 C/S/I（舒適/標準/狂暴）。
    //  位置幾何：BOTTOM_LEFT(80,-152) ⇒ 框 (80..124, 270..314)，最遠角 r≈174 < 215
    //  ⇒ 喺圓幕安全區內，唔會撞底部速度／胎壓／檔位帶。
#if HUD_AUX_BADGES
    s_drive_mode_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_drive_mode_box, 44, 44);
    lv_obj_set_style_radius(s_drive_mode_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_drive_mode_box, lv_color_make(0x14, 0x17, 0x1C), 0);
    lv_obj_set_style_bg_opa(s_drive_mode_box, LV_OPA_80, 0);
    lv_obj_set_style_border_width(s_drive_mode_box, 3, 0);
    lv_obj_set_style_border_color(s_drive_mode_box, lv_color_white(), 0);
    lv_obj_align(s_drive_mode_box, LV_ALIGN_BOTTOM_LEFT, 80, -152);  // x=+80（由左緣往右）；負值會使徽章整隻出屏
    lv_obj_add_flag(s_drive_mode_box, LV_OBJ_FLAG_HIDDEN);

    s_drive_mode_label = lv_label_create(s_drive_mode_box);
    lv_obj_set_style_text_font(s_drive_mode_label, &lv_font_montserrat_24, 0);
    lv_label_set_text(s_drive_mode_label, "S");
    lv_obj_center(s_drive_mode_label);
#endif  // HUD_AUX_BADGES

    // ================= 最頂層：車門紅弧（6 獨立區域）=================
    // 放喺 init 最尾 ⇒ Z-order 最高，唔會被充電框擋住。
    // 黑底邊框 16px，警戒紅芯 11px，完美對齊 simulator.html
    s_arc_door_frunk_bg = create_arc_helper(250, 290, 16, lv_color_black());
    s_arc_door_frunk    = create_arc_helper(250, 290, 11, lv_color_make(255, 30, 56));

    s_arc_door_fl_bg    = create_arc_helper(190, 240, 16, lv_color_black());
    s_arc_door_fl       = create_arc_helper(190, 240, 11, lv_color_make(255, 30, 56));

    s_arc_door_fr_bg    = create_arc_helper(300, 350, 16, lv_color_black());
    s_arc_door_fr       = create_arc_helper(300, 350, 11, lv_color_make(255, 30, 56));

    s_arc_door_rl_bg    = create_arc_helper(120, 170, 16, lv_color_black());
    s_arc_door_rl       = create_arc_helper(120, 170, 11, lv_color_make(255, 30, 56));

    s_arc_door_rr_bg    = create_arc_helper(10, 60, 16, lv_color_black());
    s_arc_door_rr       = create_arc_helper(10, 60, 11, lv_color_make(255, 30, 56));

    s_arc_door_trunk_bg = create_arc_helper(70, 110, 16, lv_color_black());
    s_arc_door_trunk    = create_arc_helper(70, 110, 11, lv_color_make(255, 30, 56));

#if HUD_GHOST_RADAR
    // 雷達角落儀表：建喺 init 最尾。佢係 104×104 @CENTER(−118,−118)，內緣離螢幕心
    // 166.9−52 = 114.9 px，而 P 檔 giant 車速字（uni_280）墨跡半寬約 100 px ⇒
    // 「疊字」構造上唔會發生，所以唔使像 gmeter 那樣爭建立順序（RadarUI.h 檔頭有
    // 完整幾何校驗）。預設 HIDDEN，未 `~RD=1` 武裝之前零繪製成本。
    radarUiInit();
#endif
}

// BLE 連線除錯面板的內容產生
// 設計要點
// 1. **只在整塊文字改變時才寫 label**。面板每幀都會被請求重繪（因為要顯示
//  「已停留多久」這種會走的數字），但整塊字串只有真的變了才 set_text ——
//  否則就是本專案明令禁止的「逐幀無條件寫 label」髒矩形風暴。
// 2. 顯示格式刻意用等寬感的固定欄位（`%-9s` 等），讓狀態名對齊，
//  這樣在車上用手機拍照後仍看得清楚。
// 3. 「停留時長」單獨顯示且會持續跳動，是刻意的 —— 它是判斷「卡死」
//  與「正在緩慢重試」的關鍵：若時長一直停在 0.x 秒但狀態反覆跳，
//  代表在死循環重試；若時長持續累加到幾十秒不動，代表卡死在該狀態。
// （bleStateNamePublic / bleFailNamePublic 已宣告於 TeslaSerial.h）

static void naviui_render_ble_debug(uint32_t now) {
    if (!s_ble_dbg_label) return;

    static uint32_t s_last_render_ms = 0;
    if (now - s_last_render_ms < 1000) return;
    s_last_render_ms = now;

    BleDiagnostics d = g_TeslaSerial.getBleDiag();

    // 時間戳：開機後 mm:ss（無小數 ⇒ 內容變化頻率低）。
    uint32_t secs = d.bootMs / 1000;

    char buf[512];
    int n = 0;

    // snprintf 回傳嘅係「若緩衝區夠大應該寫入」的長度，唔係實際寫入量；內容被截斷時
    //  n 會超過 sizeof(buf)，而 `sizeof(buf)- n` 係 size_t ⇒ 下溢成巨大值 ⇒ 下一次
    //  snprintf 直接寫出 buf[512] 以外（堆疊溢位）。本巨集保證 n ∈ [0,sizeof(buf)-1]，
    //  且 cap 為 0 時只形成合法嘅尾端指標。
    // 第一個參數**必須係字串字面值**（呼叫端只傳格式 + 參數）：
    //  巨集內部寫成 `"" fmt_literal` ⇒ 若有人誤傳 `buf + n`，
    //  `"" buf + n` 會**直接編譯失敗**（編譯期強制，不依賴人記得）；
    //  且格式仍是字面值 ⇒ 保留編譯器的 -Wformat 引數型別檢查。
#define NAVIUI_BUF_APPEND(fmt_literal, ...)                                        \
    do {                                                                           \
        size_t _cap = (n < (int)sizeof(buf)) ? (sizeof(buf) - (size_t)n) : 0u;     \
        int _w = snprintf(buf + n, _cap, "" fmt_literal, ##__VA_ARGS__);           \
        n += (_w < (int)_cap) ? _w : (((int)_cap > 0) ? (int)_cap - 1 : 0);        \
        if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;                    \
    } while (0)

    // 版本 + 建置編號 —— 放最上方，實車拍照回報時一眼可見：
    //  卡在 CONNECTING 時，呢一行回答「呢部裝置跑嘅係邊一版」。
    NAVIUI_BUF_APPEND("FW %s\n", naviui_fw_version());

    // 狀態機 + 停留時長（閘門 1 秒，秒數逐秒跳動）
    NAVIUI_BUF_APPEND(
                  "[%s] T+%u:%02u  %us\n",
                  bleStateNamePublic((uint8_t)d.state),
                  (unsigned)(secs / 60), (unsigned)(secs % 60),
                  (unsigned)(d.stateElapsedMs / 1000));

    // 目標 MAC
    NAVIUI_BUF_APPEND(
                  "tgt:%s\n",
                  d.targetMac[0] ? d.targetMac : "(none)");

    // 錯誤碼 + 重試
    NAVIUI_BUF_APPEND(
                  "ERR:%s  retry:%u/%u\n",
                  bleFailNamePublic((uint8_t)d.lastFail),
                  (unsigned)d.attempts, (unsigned)d.totalAttempts);

    // 掃描到的裝置（最多列 3 筆，含 RSSI 與是否命中）
    if (d.scanCount == 0) {
        NAVIUI_BUF_APPEND("scan: 0 devices\n");
    } else {
        NAVIUI_BUF_APPEND("scan:%u dev%s\n",
                      (unsigned)d.scanCount, d.scanCount > 1 ? "s" : "");
        uint8_t show = d.scanCount > 3 ? 3 : d.scanCount;
        for (uint8_t i = 0; i < show && n < (int)sizeof(buf) - 48; i++) {
            NAVIUI_BUF_APPEND(
                          " %s%.15s %ddBm%s\n",
                          d.scan[i].matched ? "*" : " ",
                          d.scan[i].name[0] ? d.scan[i].name : "(noname)",
                          (int)d.scan[i].rssi,
                          d.scan[i].matched ? " HIT" : "");
        }
        if (d.scanCount > show) {
            NAVIUI_BUF_APPEND(" ...+%u more\n",
                          (unsigned)(d.scanCount - show));
        }
    }

#undef NAVIUI_BUF_APPEND

    // 只有內容真的變了才寫 label（髒矩形紅線）
    if (strcmp(buf, s_ble_dbg_last) != 0) {
        strncpy(s_ble_dbg_last, buf, sizeof(s_ble_dbg_last) - 1);
        s_ble_dbg_last[sizeof(s_ble_dbg_last) - 1] = '\0';
        lv_label_set_text(s_ble_dbg_label, buf);
    }
}

void NaviUI::update(const TeslaCarStatus& car) {
    uint32_t now = millis();
#if HUD_DEBUG_UI
    naviui_speed_lag_tick_75i(now);   // 量 update 間距（幀距），同 lag= 一起歸因
#endif
    // §128：幀預算閘每幀先跑一次（壓力訊號＝上面嗰條 update 間距，唔另起計時器）。
    //  高優先級動態層用**上一幀**狀態：光毯未收（s_fsd_opa>0）或車速大數字 500 ms 內
    //  有寫過 ⇒ 呢兩項正正就係「本幀注定好貴」嘅證據。
    gov_tick(now, s_fsd_opa != 0 ||
                   (s_speed_digit_ms != 0u && (uint32_t)(now - s_speed_digit_ms) < 500u));
#if HUD_GHOST_RADAR
    // 雷達面自判 P 檔閘＋自節流（40 ms／未就緒 500 ms），唔食 gov 讓路：
    // 佢失效面積恆 104×104，同光毯／車速數字冇重疊，讓路只會變成「掃到嘢睇唔到」。
    radarUiUpdate(car);
#endif
    // 即時優先閘門：上游積壓排空、車機 ts 跳頭追上即時的瞬間，
    //  resyncEpoch +1。此時所有數字滾動一律直接對齊最新值——被取代嘅歷史中間值
    //  已經喺 TeslaSerial 層丟棄，這裡再逐格「補播」一次就係使用者抱怨嘅
    //  「一段一段顯示出嚟」。
    static uint32_t s_last_resync_epoch = 0xFFFFFFFF;
    if (car.resyncEpoch != s_last_resync_epoch) {
        s_last_resync_epoch = car.resyncEpoch;
        s_speed_roll.resync();
        s_r_speed_roll.resync();   // §優化#6：R 檔主字同一條命——「一段一段補播」唔該兩檔都唔准出現
    }

    // §130 用家指令：「開機全部外框亮幾秒」嘅假訊號自檢**取消**，調試版都唔跑。
    //   舊行為（`in_self_test = elapsed < 1500` ＋ 300 ms `fade_k` 淡出）會喺冇任何
    //   車況資料時把轉向弧／車門弧／BSM／胎壓膠囊一次過亮起，喺車上屬誤導性顯示；
    //   出廠版本已恆 false，而家連 `HUD_DEBUG_UI` 一齊熄 ⇒ 所有指示只跟真實訊號。

    // 1. 遠光燈：無顯示層。b26 bit4 非遠光語義、第一程恆 1
    //   ⇒「只開自動遠光亦長開」，語義閉環前唔渲染（見 s_r_border_flash 處註解）；
    //   isHighBeam 仍由上游解碼，仅供數據層使用。

    // D 檔能耗／動能回收回饋：速度差分推估加速度（功率條死區內的後備視覺）。
    //  car.powerBarPx 嚟自 battV×current（≤3kW 行駛／≤2kW 回充喺 codec 已歸 0）；
    //  死區內改以真車速差分推估 accel_state，只驅動既有背景／能耗條路徑，
    //  唔造新數值、唔顯示 kW 數字。
    // ⚠ speed 依 km/h 換算（/3.6）；若單位實為 mph，推估加速度會低估約 38%，
    //  ±0.8 / ±0.4 閾值要同步下修。
    int accel_state = 0;   // +1 加速態 / -1 回收・煞車態 / 0 無回饋（僅 D 檔且非 HOLD 時可能非 0）
    float accel_mag = 0.0f; // |a| 幅值 (m/s²)，供能耗條強度分級用
    {
        static float    s_accel_est   = 0.0f;   // EMA 平滑後的推估加速度 (m/s²)
        static int      s_accel_prev  = -1;     // 上次取樣時的 car.speed 原始值
        static uint32_t s_accel_tprev = 0;      // 上次取樣時間戳 (ms)
        static uint32_t s_accel_tchg  = 0;      // 最近一次「速度值變化」時間戳 (ms)
        static char     s_accel_gear  = 0;      // 上次取樣時的檔位
        static int      s_accel_hold  = 0;      // 滯現鎖存：0 / +1 / -1

        // 換檔即清空推估器：避免拿換檔前的舊速度算出假 dt／假加速度
        if (car.gear != s_accel_gear) {
            s_accel_gear  = car.gear;
            s_accel_prev  = -1;
            s_accel_est   = 0.0f;
            s_accel_hold  = 0;
            s_accel_tchg  = now;
        }

        if (car.gear == 'D' && !car.isHold) {
            // car.speed 為 int 原始值（每 10ms 佇列覆蓋；unitIsMph 只影響顯示、
            // 不影響 speed 本身）⇒ 一律用原始值，按 km/h → m/s 換算（/3.6）。
            float v_ms = (float)car.speed / 3.6f;
            if (s_accel_prev < 0) {
                s_accel_prev  = car.speed;
                s_accel_tprev = now;
                s_accel_tchg  = now;
            } else if (car.speed != s_accel_prev) {
                // 只在速度值真的變化時取樣；dt 鉤制 50–2000ms 防跳變
                //（佇列丟包／顯示幀率抖動都不得放大成假加速度）
                uint32_t dt = now - s_accel_tprev;
                if (dt < 50u) dt = 50u;
                else if (dt > 2000u) dt = 2000u;
                float v_prev = (float)s_accel_prev / 3.6f;
                float a_inst = (v_ms - v_prev) / ((float)dt / 1000.0f);
                s_accel_est += 0.3f * (a_inst - s_accel_est);   // EMA，新值權重 0.3
                s_accel_prev  = car.speed;
                s_accel_tprev = now;
                s_accel_tchg  = now;
            } else if (now - s_accel_tchg > 3000u) {
                // 速度 3 秒無變化 ⇒ 等速=無回饋：衰減至 0，避免等高殘值卡住狀態
                s_accel_est = 0.0f;
            }
            // 滯現（hysteresis）：|a| ≥ 0.8 進入、< 0.4 解除，防止臨界抖動背景翻閃
            if (s_accel_hold == 0) {
                if (s_accel_est >= 0.8f)       s_accel_hold = 1;
                else if (s_accel_est <= -0.8f) s_accel_hold = -1;
            } else if (s_accel_hold > 0) {
                if (s_accel_est < 0.4f)  s_accel_hold = 0;
            } else {
                if (s_accel_est > -0.4f) s_accel_hold = 0;
            }
            // perf：背景換色 = 一次 466x466 全螢幕失效
            //  。速度鋸齒/抖動會讓 hold 在 0↔±1 每幀
            //  翻轉 → 每秒十幾次全屏重繪 → fps 由 40+ 崩到 ~2。故新狀態必須
            //  連續穩定 ≥800ms 才放行給背景；0.8/0.4 滯現之上再加一層時間去抖。
            static int      s_accel_applied = 0;
            static int      s_accel_cand    = 0;
            static uint32_t s_accel_cand_ms = 0;
            if (s_accel_hold != s_accel_applied) {
                if (s_accel_cand != s_accel_hold) {
                    s_accel_cand    = s_accel_hold;
                    s_accel_cand_ms = now;
                } else if (now - s_accel_cand_ms >= 800u) {
                    s_accel_applied = s_accel_hold;
                }
            } else {
                s_accel_cand = s_accel_hold;
            }
            accel_state = s_accel_applied;
            accel_mag = fabsf(s_accel_est);
        } else {
            // HOLD／非 D 檔：回饋無意義，清空取樣（換檔旗標由上方 s_accel_gear 處理）
            s_accel_est  = 0.0f;
            s_accel_prev = -1;
        }
    }

    // 2. 全屏動態背景顏色：R 檔紅底隨雷達距離加深＋外框閃爍／N 檔灰底／其餘透明
    //  （加減速回饋由底部能耗條承載，唔再整屏換色）
    // 效能與防撕裂核心：僅在背景狀態實質改變時才設定樣式，嚴禁每幀重複呼叫造成 466x466 全屏持續失效！
    static uint8_t s_last_bg_type = 255;
    static uint8_t s_last_bg_r = 0, s_last_bg_b = 0, s_last_bg_opa = 0;
    static int8_t s_last_border_flash_on = -1;  // §115③：由 R 分支提出來，兩條隱藏路徑都要歸 -1
    static BlinkHold s_border_hold;   // §128：錨定狀態要跨三條分支（R 閃／R 停閃／非 R），故喺外層宣告
    bool flash_toggled = false;                  // R3：本 pass 有冇發生全屏翻色（合併錨點）
    uint8_t effort_state = 0; // 0 無回饋 / 1 加速 / 2 回收（僅驅動 466×16 能耗條）
    uint16_t effort_est_w = 0;  // 功率死區時用速度差分推估嘅條寬（0=用真功率）
    uint8_t current_bg_type = 0; // 0:TRANSP,1:N,4:REVERSE（加減速唔食全屏色）
    uint8_t cur_r = 0, cur_b = 0, cur_opa = LV_OPA_TRANSP;

    if (car.gear == 'R') {
        current_bg_type = 4;
        // R 檔深紅背景：基礎深紅＋雷達距離越近越亮紅
        // 雷達無資料（sentinel 0）時按「最遠 2.5m」處理——維持基礎深紅、
        //  唔好爆閃（否則一入 R 就俾人「撞牆」錯覺，同 STOP 誤報同源）。
        float d = car.radarValid ? car.radarDistanceM : 2.5f;
        if (d < 0.2f) d = 0.2f;
        if (d > 2.5f) d = 2.5f;
        float k = (2.5f - d) / 2.3f;
        // 基礎深紅 (80, 0, 0) + 動態範圍 (150, 12, 0)
        cur_r = 80 + (uint8_t)(150.0f * k);
        cur_b = (uint8_t)(12.0f * k);
        cur_opa = LV_OPA_60 + (uint8_t)((LV_OPA_COVER - LV_OPA_60) * k);

        // §115③ 觸發解封：raw76 冇泊車測距欄 ⇒ radarValid 恆 false，舊閘係死碼。
        //   新觸發＝倒車車速 ≥ 6 km/h 慢閃（雷達路徑保留：日後 radarValid 有數
        //   且 ≤2.0 m 照食距離 Ramp）。無雷達資料 ⇒ d 恆 2.5 ⇒ period≈1426 ms
        //   （約 1.4 s 一閃＝慢閃）；有測距時越近越快，floor 240 ms 紅線不變。
        const bool border_near   = car.radarValid && car.radarDistanceM <= 2.0f;
        const bool border_moving = car.speed >= 6;
        if (border_near || border_moving) {
            navi_show(s_r_border_flash);
            uint32_t period_ms = 120 + (uint32_t)(powf(fmaxf(0.0f, (d - 0.2f) / 1.8f), 1.3f) * 950.0f);
            // 這個圓框是 **466x466 的物件**，每次閃爍都是全螢幕失效一次
            //  。原本最低 120 ms ⇒ 極近距離時每秒
            //  8 次全螢幕重繪 ⇒ R 檔幾乎卡死。最短周期改成 240 ms：
            //  仍是明顯的急閃（每秒最多 4 次），全屏重繪負載直接減半。
            if (period_ms < 240) period_ms = 240;
            // §128：`now % period` 牆鐘取模改最小保持狀態機（口徑同 §127 Exp-B）。
            //   本檔 period_ms 係**完整一閃**（亮＋暗），翻相間隔＝period_ms/2。
            //   R 檔幀距可達 143–300 ms，正撞呢檔 ⇒ 舊口徑會整拍漏閃（越近越要漏）。
            const bool flash_on = blink_hold_step(s_border_hold, true, period_ms / 2u, now);
            if ((int8_t)flash_on != s_last_border_flash_on) {
                g_navi_fullinv[NAVI_FULLINV_FLASH]++;   // 466x466 邊框翻色＝整屏失效
                flash_toggled = true;                   // R3：本 pass 出現全屏錨點
                s_last_border_flash_on = flash_on;
                if (flash_on) {
                    lv_obj_set_style_border_opa(s_r_border_flash, LV_OPA_COVER, 0);
                    lv_obj_set_style_border_width(s_r_border_flash, 4, 0);
                } else {
                    lv_obj_set_style_border_opa(s_r_border_flash, LV_OPA_20, 0);
                    lv_obj_set_style_border_width(s_r_border_flash, 2, 0);
                }
            }
        } else {
            lv_obj_add_flag(s_r_border_flash, LV_OBJ_FLAG_HIDDEN);
            s_last_border_flash_on = -1;   // §115③：重新展示前強制重寫一次，防帶住舊樣式
            s_border_hold.was_active = false;   // §128：下次入場重錨定，第一拍必亮
        }
    } else {
        lv_obj_add_flag(s_r_border_flash, LV_OBJ_FLAG_HIDDEN);
        s_last_border_flash_on = -1;
        s_border_hold.was_active = false;       // §128：同上
        if (car.gear == 'N') {
            current_bg_type = 1;
            cur_opa = LV_OPA_70;
        } else if (car.gear == 'D' && (car.powerBarPx > 0 || accel_state != 0)) {
            // 能耗條食 **真功率**（battV×current）：dead zone ≤3kW 行駛／≤2kW 回充
            //  已喺 Raw76Codec 歸 0 ⇒ powerBarPx>0 先係「條該出現」。
            // 必須限 D 檔：P 檔充電功率 ~7–11kW 會過死區，令條喺充電畫面亂閃。
            // 功率死區內（<3kW 慢行／輕回收）用速度差分推估頂上——真功率優先。
            effort_state = car.powerIsRegen ? 2 : 1;   // 1 行駛(琥珀)／2 回充(綠)
            if (car.powerBarPx == 0) {
                // 踏板開度唔參與能耗條：佢嘅視覺語義由下半屏綠色漸變層承載
                //  （見下面 s_pedal_layer 段）⇒ 呢條只食真功率／速度差分。
                effort_state = (accel_state > 0) ? 1 : 2;
                // |a| 0→2.5 m/s² 映射 40→222px：最少 40px 先至喺圓屏睇得清
                float ke = accel_mag / 2.5f;
                if (ke > 1.0f) ke = 1.0f;
                effort_est_w = uint16_t(40.0f + 182.0f * ke);
            }
            current_bg_type = 0;
            cur_opa = LV_OPA_TRANSP;
        } else {
            current_bg_type = 0;
            cur_opa = LV_OPA_TRANSP;
        }
    }

    // 流暢度：R 檔紅底隨雷達距離**連續**加深，
    //  每一幀都算出新的 (r,b,opa)⇒ 每幀一次 466x466 全屏失效。
    //  [FLUSH_PERF] 實測全屏 flush 27–170 ms ⇒ 動態 fps 崩到 1.5–3。
    //  對策：①把連續漸變量化成有限階梯（40–100% 透明度的底色上，
    //  26/255 的色差肉眼難辨）；②顏色微調設 200 ms 最短間隔，
    //  全屏重繪上限壓到 5 次/秒。換檔（type 變更）是狀態改變，立即生效。
    cur_r   = (uint8_t)(cur_r   & ~0x1Fu);
    cur_b   = (uint8_t)(cur_b   & ~0x07u);
    cur_opa = (uint8_t)(cur_opa & ~0x1Fu);
    static uint32_t s_bg_apply_ms = 0;
    // 把「顏色 × 透明度」折進颜色本身（底下是純黑，故視覺等價），換取 OPA_COVER 的填充快路徑
    auto premul_bg = [](uint8_t c, lv_opa_t a) -> uint8_t {
        return (uint8_t)(((uint16_t)c * (uint16_t)a) / 255u);
    };
    const bool bg_type_changed  = (current_bg_type != s_last_bg_type);
    const bool bg_color_changed = (cur_r != s_last_bg_r || cur_b != s_last_bg_b ||
                                   cur_opa != s_last_bg_opa);
    // R3（合併失效，源自 .2：換檔窗口全屏 round 由 ≥2 壓到 1）：
    // 色階微調過咗  嘅 200 ms 節流後唔好即刻自己開多一次全屏 round——先掛起，
    //  若同 pass 有邊框翻色（flash_toggled）就搭同一 round 套用；最多再多掛 200 ms
    //  硬上限兜底（紅底漸深本身就係慢语义，200→400 ms 最壞滯後肉眼不可見）。
    //  換檔（type 變更）照舊即時生效：佢同 show/檔位框浮現本来就在同一 pass ⇒ 同 round。
    static bool s_bg_pending = false;
    static uint32_t s_bg_pending_ms = 0;
    if (bg_type_changed || !bg_color_changed)
        s_bg_pending = false;                    // 無需搭車／狀態已變 ⇒ 清掛起
    else if (bg_color_changed && (uint32_t)(now - s_bg_apply_ms) >= 200u && !s_bg_pending) {
        s_bg_pending = true;
        s_bg_pending_ms = now;
    }
    const bool bg_hold_expired = s_bg_pending && ((uint32_t)(now - s_bg_pending_ms) >= 200u);
    if (bg_type_changed || (s_bg_pending && (flash_toggled || bg_hold_expired))) {
        s_bg_pending = false;
        g_navi_fullinv[NAVI_FULLINV_BG]++;         // 歸因：一次底色套用＝一次全屏失效
        s_bg_apply_ms = now;
        s_last_bg_type = current_bg_type;
        s_last_bg_r = cur_r;
        s_last_bg_b = cur_b;
        s_last_bg_opa = cur_opa;

        if (current_bg_type == 4) {
            // 流暢度：s_bg_layer 是最底層、底下就是純黑螢幕（lv_scr_act
            //  於 setup 時已設 lv_color_black），所以「半透明底色」在視覺上
            //  完全等同「先把顏色乘上 alpha 的不透明顏色」。改成 OPA_COVER
            //  讓 LVGL 走純填充，而不是對 217,156 個像素逐筆点混合。
            lv_obj_set_style_bg_color(s_bg_layer, lv_color_make(premul_bg(cur_r, cur_opa), 0, premul_bg(cur_b, cur_opa)), 0);
            lv_obj_set_style_bg_grad_dir(s_bg_layer, LV_GRAD_DIR_NONE, 0);
            lv_obj_set_style_bg_opa(s_bg_layer, LV_OPA_COVER, 0);
        } else if (current_bg_type == 1) {
            lv_obj_set_style_bg_color(s_bg_layer, lv_color_make(premul_bg(65, cur_opa), premul_bg(70, cur_opa), premul_bg(80, cur_opa)), 0);
            lv_obj_set_style_bg_grad_dir(s_bg_layer, LV_GRAD_DIR_NONE, 0);
            lv_obj_set_style_bg_opa(s_bg_layer, LV_OPA_COVER, 0);
        } else {
            // 加減速唔使整屏換色：type 2（琥珀）／type 3（綠）無套用路徑，
            //  全屏失效只留俾 R 檔紅底／N 檔灰底；回饋由底部能耗條呈現。
            lv_obj_set_style_bg_opa(s_bg_layer, LV_OPA_TRANSP, 0);
        }
    }

    // → 能耗回饋條：狀態跨越時顯隱＋著色；顯示期間依強度連續分級：
    //  • 寬度 0..222px（真功率 powerBarPx；死區內改用速度差分推估 effort_est_w）；
    //  • k = w/222，k≥0.7 先開始混色：行駛 琥珀 #FF9500 → 紅橙 #FF3B30、
    //    回充 綠 #00C850 → 亮青綠 #30E678 線性混色。
    // 本條面積 ≤222×16（≈全幕 1.6%），逐值寫入只髒一個小框，成本可忽略，
    //  故唔量化、只做「值有變化先寫」的 dirty-check（讀回比較）。
#if HUD_AUX_BADGES
    if (effort_state != s_effort_state) {
        s_effort_state = effort_state;
        if (effort_state == 0) {
            lv_obj_add_flag(s_effort_bar, LV_OBJ_FLAG_HIDDEN);
        } else {
            navi_show(s_effort_bar);
        }
    }
    static uint16_t s_effort_w_last = 0xFFFF;
    static uint8_t s_effort_r_last = 0, s_effort_g_last = 0, s_effort_b_last = 0;
#if HUD_UI_SMOOTH
    // §優化#6：能耗條寬度本來係「解碼層整數 px 直落」，跳變位有兩個來源：
    //   ①`powerBarPx` 跨過死區（0 ↔ 40..222）一瞬间條由冇變到有；
    //   ②死區內改食速度差分 `effort_est_w`（:3530），兩個來源嘅量綱唔同 ⇒ 交接嗰下
    //     可以差幾十 px。本條只係 222×16（全幕 1.6%），插值嘅代價係「多幾個整數格
    //     被寫」，唔係「多幾筆推送」——合併推送之下同一幀內幾多次寫都還是一幀一筆，
    //     所以呢度係全檔最安全嘅平滑對象（髒區只長本條自己嘅高度）。
    //   寫入仍經原本嘅 `w != s_effort_w_last` 讀回閘 ⇒ 值冇變零寫入。
    static const float EF_W_HALF_MS = 70.0f;   // 同 pedal 帶同一個數（反解舊節奏，唔另起手感）
    static HudFollow   s_effort_w_follow;
    static uint32_t    s_effort_w_prev_ms = 0;
#endif
    if (s_effort_state != 0) {
        // 條長直接用 Raw76Codec 嘅 powerBarPx（0..222；222px＝108kW 行駛
        //  滿格／81kW 回充滿格；performance drivetrain 135kW 上限已喺解碼層處理）。
        // 功率死區（powerBarPx==0）時改用速度差分推估寬 effort_est_w，
        //  令輕加速／滑行回收都有視覺回饋。
        uint16_t w = (car.powerBarPx > 0) ? uint16_t(car.powerBarPx) : effort_est_w;
#if HUD_UI_SMOOTH
        // 未顯示過（s_effort_w_last==0xFFFF＝剛入場／上一輪收咗條）⇒ 直接對齊，
        //   唔准由零爬（同 pedal 帶「新會話首拍落 target」同一條口徑）。
        if (s_effort_w_last == 0xFFFF) {
            s_effort_w_follow.snap((float)w);
            s_effort_w_prev_ms = now;      // 入場重錨：下一拍嘅 dt 由呢一刻算起
        } else {
            s_effort_w_follow.step((float)w,
                                   hudFollowDt(now, s_effort_w_prev_ms, 200u),
                                   EF_W_HALF_MS);
        }
        w = (uint16_t)s_effort_w_follow.i();
        if (w > 222u) w = 222u;    // 跟隨器唔會衝過頭（指數逼近唔越界），呢度只兜底
#endif
        float k = w / 222.0f;   // 歸一化強度 0..1
        // 混色端點：行駛 琥珀(255,149,0)→紅橙(255,59,48)；回充 綠(0,200,80)→亮青綠(48,230,120)
        const lv_color_t c_lo = (s_effort_state == 1) ? lv_color_make(0xFF, 0x95, 0x00)
                                                      : lv_color_make(0x00, 0xC8, 0x50);
        const lv_color_t c_hi = (s_effort_state == 1) ? lv_color_make(0xFF, 0x3B, 0x30)
                                                      : lv_color_make(0x30, 0xE6, 0x78);
        float ck = (k >= 0.7f) ? (k - 0.7f) / 0.3f : 0.0f; // ≥70% 功率（≈76kW 行駛）起步混色
        if (ck > 1.0f) ck = 1.0f;
        uint8_t r = (uint8_t)(c_lo.ch.red + (c_hi.ch.red - c_lo.ch.red) * ck);
        uint8_t g = (uint8_t)(c_lo.ch.green + (c_hi.ch.green - c_lo.ch.green) * ck);
        uint8_t b = (uint8_t)(c_lo.ch.blue + (c_hi.ch.blue - c_lo.ch.blue) * ck);
        if (w != s_effort_w_last) {
            s_effort_w_last = w;
            lv_obj_set_width(s_effort_bar, w);   // BOTTOM_MID 對齊會隨寬度自動置中
        }
        if (r != s_effort_r_last || g != s_effort_g_last || b != s_effort_b_last) {
            s_effort_r_last = r; s_effort_g_last = g; s_effort_b_last = b;
            lv_obj_set_style_bg_color(s_effort_bar, lv_color_make(r, g, b), 0);
        }
    } else {
        s_effort_w_last = 0xFFFF;   // 下次顯示時強制重設寬度／顏色
#if HUD_UI_SMOOTH
        s_effort_w_prev_ms = 0;     // 收條 ⇒ dt 歸零（下次入場由 snap 重錨，唔食跨空窗嘅舊 dt）
#endif
    }
#endif  // HUD_AUX_BADGES（：能耗條渲染）

    // =================  輸出／回收功率 ⇒ 下半屏漸變【高度＝連續功率映射】=================
    //  視覺載體係輸出功率＋動能回收功率（唔係踏板開度），讀
    //  car.powerKw（Raw76Codec：電壓×電流，正＝輸出、負＝回收）：
    //  輸出＝紅橙→黑、回收＝綠→黑（端色**固定**），
    //  §94④ 功率由「漸變覆蓋幾高」承載（帶越長＝功率越大）。
    // ⚠ 點解唔再用深淺度：舊版把端色 × 增益（lvl1 得 50/255 ⇒ 深褐），
    //   低功率喺 AMOLED 上幾近睇唔到（用家實測回報）⇒ 端色恆滿色，功率只用高度。
    // §109② 用家「漸變效果太亮，暗少少」⇒ 兩個端色一次性 ×0.72（見 PW_COL_* 定義）。
    // §115② 用家指令：8 級階梯（每級跳 26–28px）改**連續高度**——
    //   h = |kW|／full × 233，鉗 [40, 233]（40px 最低可見門檻照留：圓幕底部
    //   弦長太窄，低於 40 基本睇唔到）、2px 偶數對齊（奇數零視覺增益，唔值得
    //   多一次整幀寫入）＋輕量 EMA（α=0.45／寫入拍，~2–3 拍收斂）。
    // 成本模型：量化＋60 ms 節流 ⇒ ≤16 次/秒且**只喺高度變咗 ≥2px 嗰下**先寫；
    //   閒時 HIDDEN 零寫入；歸零（鬆腳／停穩）即時 snap（唔食 EMA）。
    //  兩端滿刻度照 Raw76Codec.cpp:417–422 實測：輸出 135 kW／回收 81 kW。
    {
        const bool is_regen = (car.powerKw < 0.0f);
        const float mag = is_regen ? -car.powerKw : car.powerKw;
        // 目標高度：|kW| ≥ 1 先有帶（門檻照舊）；線性映射＋40px 下限＋233 上限＋偶數。
        uint16_t target_h = 0;
        if (car.gear == 'D' && mag >= 1.0f) {
            const float full = is_regen ? 81.0f : 135.0f;
            float h = mag * 233.0f / full;
            if (h < 40.0f) h = 40.0f;
            if (h > 233.0f) h = 233.0f;
            target_h = (uint16_t)(h + 0.5f);
            target_h &= (uint16_t)~1u;
        }
        static uint16_t s_pw_h_sent = 0xFFFF;   // 已寫屏高度（0＝隱藏）；0xFFFF＝未寫過
        static bool     s_pw_regen_last = false;
        static uint32_t s_pw_apply_ms = 0;
#if HUD_UI_SMOOTH
        // §優化#6：pedal 帶高度由「寫入拍 EMA」改做 wall-clock 指數跟隨（理由見
        //   `HudFollow` 段頭）。半衰期唔係新參數，係由舊 α 反解返嚟嘅同一個數：
        //   舊式每寫入拍誤差 ×(1−0.45)，寫入下限 60 ms
        //   ⇒ half = 60·ln2 / ln(1/0.55) ≈ 69.6 ms ⇒ 取 70 ms（手感逐位等價，
        //      差嘅只係「唔再俾幀距改寫收斂速度」）。
        static const float    PW_H_HALF_MS = 70.0f;
        static HudFollow      s_pw_h_follow;
        static uint32_t       s_pw_h_prev_ms = 0;
        // 步進**每幀**都做（同 §128 對交通燈跟隨器嘅要求一致）；放行嗰一幀一次過
        //   補返晒進度 ⇒ gov 降檔只係延後，唔係縮慢。dt 上限 200 ms：熄屏／UI 重建
        //   返嚟唔准由零爬一段舊數（嗰陣 s_pw_h_sent 已被重設，本來就該直接對齊）。
        const uint32_t pw_dt = hudFollowDt(now, s_pw_h_prev_ms, 200u);
        if (target_h == 0) {
            s_pw_h_follow.snap(0.0f);          // 歸零即時（鬆腳／停穩唔食跟隨器）
            s_pw_h_follow.release();           // ⇒ 下一條帶入場首拍直接落 target
        } else {
            s_pw_h_follow.step((float)target_h, pw_dt, PW_H_HALF_MS);
        }
#else
        static float    s_pw_h_ema  = 0.0f;    // A/B 基線：改動前寫入拍 EMA
#endif
        // 節流：加壓／回收最多 60 ms 一次；歸零（鬆腳／停穩）永遠即時放行。
        const bool throttled = (target_h != 0) && s_pw_h_sent != 0xFFFF &&
                               (uint32_t)(now - s_pw_apply_ms) < 60u;
        // §128 閘門（凍幾何唔凍色）：pedal 帶係 466×233 ⇒ 一次 set_height＋align 就係
        //  一條全寬帶；塞死期間由「每幀都試」壓到 GOV_LOWPRIO_MS 網格。**歸零永遠放行**
        //  （凍住一個「收唔到嘅紅帶」係安全問題，唔係流暢度問題）。
        const bool gov_block_geo = !gov_lowprio_due() && target_h != 0;
        if (gov_block_geo && !(target_h == 0 && s_pw_h_sent == 0) && !throttled) {
            gov_note_block();   // §128b：呢幀本来要改帶高，俾降檔壓住
        }
        if (!(target_h == 0 && s_pw_h_sent == 0) && !throttled && !gov_block_geo) {
            // 新會話首拍直接落 target（由零爬升無意義）；中途收斂先平滑。
            //   §優化#6：呢兩句嘅語義全部由 `HudFollow` 嘅 anchored/snap 承擔（上面
            //   每幀步進嗰段），呢度只係「把跟隨值取整＋落 2px 偶數格」。
#if !HUD_UI_SMOOTH
            // A/B 基線：舊寫法喺呢一度先算 EMA（即「寫入拍」先步進）＋歸零清零，
            //   兩句都要留低，先至同改動前逐位元一致。
            if (target_h == 0) s_pw_h_ema = 0.0f;
            else if (s_pw_h_ema < 40.0f) s_pw_h_ema = (float)target_h;
            else s_pw_h_ema += ((float)target_h - s_pw_h_ema) * 0.45f;
#endif
            uint16_t h = 0;
            if (target_h != 0) {
#if HUD_UI_SMOOTH
                h = (uint16_t)(s_pw_h_follow.v + 0.5f);
#else
                h = (uint16_t)(s_pw_h_ema + 0.5f);
#endif
                h &= (uint16_t)~1u;
                if (h < 40u) h = 40u;
                if (h > 232u) h = 232u;   // 233 係奇數：連續模式封頂取 232（偶數格）
            }
            const bool dir_changed = (is_regen != s_pw_regen_last);
            if (h != s_pw_h_sent || (dir_changed && h != 0)) {
                s_pw_h_sent = h;
                s_pw_regen_last = is_regen;
                s_pw_apply_ms = now;
                // 端色只分「輸出／回收」兩個固定值，功率大小一律由高度表達。
                //  §109②：兩個值抽成 PW_COL_* 常量（亮度 ×0.72），init 同呢度同一份數。
                const lv_color_t c = is_regen ? PW_COL_REGEN : PW_COL_OUTPUT;
                lv_obj_set_style_bg_grad_color(s_pedal_layer, c, 0);
                // BOTTOM_MID 唔係持久佈局：改高度一定要重新 align，
                //  否則物件由左上角長高 ⇒ 底緣跌出螢幕外（漸變帶睇唔到）。
                lv_obj_set_height(s_pedal_layer, h);
                lv_obj_align(s_pedal_layer, LV_ALIGN_BOTTOM_MID, 0, 0);
                if (h == 0) lv_obj_add_flag(s_pedal_layer, LV_OBJ_FLAG_HIDDEN);
                else navi_show(s_pedal_layer);
                g_navi_fullinv[NAVI_FULLINV_BG]++;   // 歸因：同底色同類（一次寫＝一次整幀）
            }
        }
    }

    // =================  交通燈號誌背景圓（D 檔專屬）=================
    // 數據源：car.trafficLightState (0無/1紅/2綠) + car.trafficLightDistance (m, 254/255=SNA)
    // 視覺：圓形背景，顏色隨燈號，尺寸隨距離反比（越近越大，最大 90% 螢幕 = 419px）
    // 特殊行為：紅燈→綠燈轉換時，綠燈閃爍兩次；車速=0 時直接最大尺寸
    // 車速 >25 km/h 時不顯示（高速時唔需要交通燈提示）
    {
        const bool tl_valid = (car.gear == 'D' && car.speed <= 25 &&
                               car.trafficLightDistance < 254 &&
                               car.trafficLightState >= 1 && car.trafficLightState <= 2);
        
        // 狀態追蹤（閃爍邏輯）
        static uint8_t s_tl_last_state = 0;
        static uint8_t s_tl_flash_count = 0;
        static uint32_t s_tl_flash_start_ms = 0;
        // §128：閃爍狀態要跨 `!tl_valid` 一路睇到，故同 BlinkHold 一齊擺喺外層
        //   （舊版只有 count／start_ms 喺外層，窗口判詞用 wall-clock 就因為冇人
        //   喺隱藏路徑 reset 時先至冇人發現佢哋會互相矛盾）。
        static bool      s_tl_flash_run = false;   // 雙閃進行中（= 尺寸凍結窗口）
        static BlinkHold s_tl_hold;                // 最小保持翻相狀態機
        static bool      s_tl_prev_on = false;     // 上一幀係咪亮拍（用嚟數「真上屏嘅亮拍」）
        static uint16_t s_tl_last_size = 0;
        static uint8_t s_tl_last_color_r = 0, s_tl_last_color_g = 0, s_tl_last_color_b = 0;
        static lv_opa_t s_tl_last_opa = 0;
        // §94⑧ 平滑跟隨器狀態（要喺 `if (!tl_valid)` **之前**宣告：隱藏嗰一路要把
        //  跟隨器复位，下次出現先至會直接對齊目標、而唔係由舊尺寸慢慢爬）。
        static const float TL_GROW_PX_PER_S = 150.0f;   // 100→419px 約 2.1 s 完成擴張
        static float    s_tl_size_cur = 0.0f;           // 0 = 未跟隨（下次直接對齊）
        static uint32_t s_tl_prev_ms = 0;
        static uint32_t s_tl_size_apply_ms = 0;
        
        // 檢測紅燈→綠燈轉換（觸發閃爍）
        if (tl_valid && car.trafficLightState == 2 && s_tl_last_state == 1) {
            s_tl_flash_count = 2;  // 閃爍兩次
            s_tl_flash_start_ms = now;
            s_tl_flash_run = true;
            s_tl_hold.was_active = false;   // §128：新會話 ⇒ 第一拍必亮（重錨定）
            s_tl_prev_on = false;
        }
        s_tl_last_state = tl_valid ? car.trafficLightState : 0;
        
        if (!tl_valid) {
            // 隱藏圓形
            if (!lv_obj_has_flag(s_traffic_light_circle, LV_OBJ_FLAG_HIDDEN)) {
                lv_obj_add_flag(s_traffic_light_circle, LV_OBJ_FLAG_HIDDEN);
            }
            s_tl_last_size = 0;
            s_tl_flash_count = 0;
            s_tl_flash_run = false;         // §128：入場／出場一律收返凍結窗口
            s_tl_hold.was_active = false;
            s_tl_prev_on = false;
            s_tl_size_cur = 0.0f;
            s_tl_prev_ms = 0;
        } else {
            // 顯示圓形
            navi_show(s_traffic_light_circle);
            
            // 計算尺寸：距離 0m → 最大 419px (90% of 466)，距離 100m+ → 最小 100px
            // 車速=0 時直接最大（唔理距離）
            uint16_t target_size;
            if (car.speed == 0) {
                target_size = 419;  // 車速=0 → 直接 90% 屏
            } else if (car.trafficLightDistance <= 0) {
                target_size = 419;
            } else if (car.trafficLightDistance >= 100) {
                target_size = 100;
            } else {
                // 線性插值：0m→419px, 100m→100px
                float k = (100.0f - car.trafficLightDistance) / 100.0f;
                target_size = uint16_t(100.0f + 319.0f * k);
            }

            // §118 閃爍凍結（用家：「轉燈號時成個圈唔係同時閃」）：舊版喺紅→綠
            //  1200 ms 閃爍窗口內，§94⑧ 跟隨器照樣每 60 ms 寫 set_size（變綠嗰刻
            //  通常正開始加速，speed>0 ⇒ 目標由 419 跌返距離值、圈以 150 px/s 縮）
            //  ⇒ 邊緣逐幀郁＋opa 閃疊埋一齊，視覺錯位。凍結期只容許顏色／透明度
            //  寫入 ⇒ 成個圈同時閃；閃完跟隨器狀態未清，自然續接連續收細。
            const uint32_t TL_FLASH_PERIOD_MS = 600u;   // 一下閃爍 = 300ms 亮 + 300ms 暗
            const uint32_t TL_FLASH_ON_MS     = TL_FLASH_PERIOD_MS / 2u;  // §128：翻相間隔（亮／暗各半）
            // §128：窗口判詞由「wall-clock 1200 ms」改「雙閃仲有拍未上屏」（s_tl_flash_run）。
            //   舊口徑喺慢幀（≥300 ms）下會喺第二下未畫之前就先過咗期 ⇒ 凍結提前放開，
            //   用家見到「黃綠唔係同時閃／閃完先郁大細」。run 旗標只喺兩下亮拍都真上屏、
            //   且暗拍收工嗰一刻清 ⇒ 凍結期同閃爍期結構上等長。
            const bool tl_flash_active = s_tl_flash_run;

            // §127 Exp-C：光毯活動時（s_fsd_opa>0）同樣凍結尺寸。理由同 §118：
            //   光毯 canvas 係全幅物件，交通燈每 60 ms 一次 set_size ⇒ 整屏失效
            //   ⇒ 低速轉彎接近燈號嗰陣兩者互相搶幀（雙方都卡）。凍尺寸唔凍色：
            //   顏色／opa 照寫，燈號緊急度仍然睇到，只係暫停「變大變細」。
            //   鬆手後跟隨器狀態未清（s_tl_size_cur 保留）⇒ 自然續接，唔會跳格。
            const bool tl_size_frozen = tl_flash_active || (s_fsd_opa > 0);

            // §94⑧ 平滑跟隨：`trafficLightDistance` 係**整數公尺**，舊版直接把佢換算成
            //  直徑 ⇒ 每跨 1 m 就跳 ~3.2px（用家形容「一格一格咁變大，感覺好卡」）。
            //  呢度加一個限速跟隨器：以 ≤TL_GROW_PX_PER_S 嘅速度連續逼近目標，
            //  把「整公尺跳級」變成「連續擴張／收細」。
            //  ⚠ 唔使擔心逐幀 set_size 嘅成本：full_refresh=1 之下任何失效都係一次
            //    全屏推送，舊版跳級同樣推全屏；差別只係「分攤到幾多幀」。所以另外加
            //    60 ms 最短間隔先寫，避免為咗平滑反而多開渲染窗口。
            const uint32_t tl_dt = (s_tl_prev_ms && (uint32_t)(now - s_tl_prev_ms) < 400u)
                                       ? (uint32_t)(now - s_tl_prev_ms) : 16u;
            s_tl_prev_ms = now;
            if (s_tl_size_cur <= 0.0f) {
                s_tl_size_cur = float(target_size);          // 進場/換檔：狀態改變即刻對齊
            } else if (!tl_size_frozen) {                    // §118＋§127：閃爍／光毯窗口內唔步進
                const float max_step = TL_GROW_PX_PER_S * (tl_dt / 1000.0f);
                float d = float(target_size) - s_tl_size_cur;
                if (d >  max_step) d =  max_step;
                if (d < -max_step) d = -max_step;
                s_tl_size_cur += d;
                // 步進已鉗喺 max_step 內 ⇒ 構造上唔會衝過頭；呢度只兜底整數誤差
                if ((d > 0.0f && s_tl_size_cur > float(target_size)) ||
                    (d < 0.0f && s_tl_size_cur < float(target_size)))
                    s_tl_size_cur = float(target_size);
            }
            uint16_t shown_size = uint16_t(s_tl_size_cur + 0.5f);
            if (shown_size < 100u) shown_size = 100u;
            if (shown_size > 419u) shown_size = 419u;
            
            // 閃爍邏輯：紅→綠轉換後先閃黃一次、再閃綠一次（每次 300ms 亮 + 300ms 暗 = 600ms × 2 = 1200ms）
            // §128：改最小保持狀態機（口徑同 §127 Exp-B）。三個舊缺陷一次收：
            //   ① 亮／暗邊界掛喺 wall-clock ⇒ 幀距 ≥600 ms 時第一下整段被跳過；
            //   ② 終止條件係 wall 1200 ms 窗口 ⇒ 慢幺下「第二下（綠）根本未上屏」就收工，
            //      用家只見到黃；新口徑以**真上屏嘅亮拍數**收口，兩下都画過先散会；
            //   ③ 凍結窗口（上面 tl_flash_active）跟緊嘅係同一個 wall 窗口 ⇒ 提前放開。
            //   翻相頻率結構上 ≤ 舊版 ⇒ §7 紅線 2（466×466 禁止逐幀動畫）唔會食多失效。
            bool flash_visible = true;
            bool flash_is_yellow = false;
            // 兜底：4× 理想窗口（1200 ms → 4800 ms）仍未收工 ⇒ 強制散會，
            //   唔容許任何路徑把尺寸凍結窗口拖成無限（s_tl_flash_start_ms 就係呢個用途）。
            if (s_tl_flash_run &&
                (uint32_t)(now - s_tl_flash_start_ms) > TL_FLASH_PERIOD_MS * 8u) {
                s_tl_flash_count = 0;
                s_tl_flash_run = false;
                s_tl_hold.was_active = false;
                s_tl_prev_on = false;
            }
            if (s_tl_flash_count > 0) {
                flash_visible = blink_hold_step(s_tl_hold, true, TL_FLASH_ON_MS, now);
                if (flash_visible && !s_tl_prev_on) s_tl_flash_count--;  // 呢一下真係上咗屏
                flash_is_yellow = (s_tl_flash_count >= 1u);              // 未閃第二下 ⇒ 而家係黃
                s_tl_prev_on = flash_visible;
                if (s_tl_flash_count == 0u && !flash_visible) {
                    s_tl_flash_run = false;      // 第二下嘅暗拍完 ⇒ 收工
                    s_tl_hold.was_active = false;
                    s_tl_prev_on = false;
                }
            } else {
                s_tl_hold.was_active = false;    // 非閃爍態：下次入場重錨定
                s_tl_prev_on = false;
            }
            
            // 決定顏色同透明度
            lv_color_t target_color;
            lv_opa_t target_opa;
            
            if (car.trafficLightState == 1) {
                // 紅燈（鮮豔紅色）
                target_color = lv_color_make(255, 30, 30);
                target_opa = flash_visible ? LV_OPA_60 : LV_OPA_20;
            } else if (flash_is_yellow) {
                // 閃爍第一下：黃色（高透明度）
                target_color = lv_color_make(255, 220, 0);
                target_opa = flash_visible ? LV_OPA_90 : LV_OPA_30;
            } else {
                // 綠燈（§121 用家「暗少少」⇒ TL_COL_GREEN 常量；常態＋閃爍第二下同一份數）
                target_color = TL_COL_GREEN;
                target_opa = flash_visible ? LV_OPA_90 : LV_OPA_30;
            }
            
            // write-only-on-change：避免每幀重複寫入；§94⑧ 平滑值另外加 60 ms 最短間隔
            // （150 px/s ÷ 16 fps ≈ 2.4 px/幀，60 ms 窗口 ≈ 最多一次全屏推送 9 px——
            //  對 100..419 呢個級別嘅圓形擴張肉眼仍然係連續，唔會返「跳一格」觀感）。
            // §128 幀預算閘：呢度係低優先級**幾何**寫入（466×466 全幅物件，一次 set_size
            //   ＝一次整屏失效），當光毯／車速大數字正食緊幀預算時降檔到 GOV_LOWPRIO_MS
            //   網格。跟隨器狀態（s_tl_size_cur）照舊每幀步進 ⇒ 放行嗰一幀一次過補返
            //   晒進度，睇落仍然連續，冇「降檔 = 縮慢」嘅副作用。
            //   顏色／opa 唔經呢個閘（凍幾何唔凍色，同 §118／§127 Exp-C 一口徑）。
            const bool tl_size_due = (shown_size != s_tl_last_size) &&
                                     ((uint32_t)(now - s_tl_size_apply_ms) >= 60u);
            if (tl_size_due && gov_lowprio_due()) {
                s_tl_last_size = shown_size;
                s_tl_size_apply_ms = now;
                lv_obj_set_size(s_traffic_light_circle, shown_size, shown_size);
            } else if (tl_size_due) {
                gov_note_block();   // §128b：呢幀本来要改尺寸，俾降檔壓住（跟隨器照步進）
            }
            
            uint8_t r = target_color.ch.red;
            uint8_t g = target_color.ch.green;
            uint8_t b = target_color.ch.blue;
            
            if (r != s_tl_last_color_r || g != s_tl_last_color_g || b != s_tl_last_color_b) {
                s_tl_last_color_r = r;
                s_tl_last_color_g = g;
                s_tl_last_color_b = b;
                lv_obj_set_style_bg_color(s_traffic_light_circle, target_color, 0);
            }
            
            if (target_opa != s_tl_last_opa) {
                s_tl_last_opa = target_opa;
                lv_obj_set_style_bg_opa(s_traffic_light_circle, target_opa, 0);
            }
        }
    }

    // =================  §95 哨兵告警：全屏閃動三次（視覺層；觸發閘見 NaviUI.h）============
    //  節奏：160 ms 亮 ＋ 140 ms 暗 ×3 ⇒ 全程 900 ms。
    //  ⚠ 只喺「相位翻轉」同「進／出場」嗰一刻寫 opa／HIDDEN ⇒ 最多 6＋2 次全屏推送，
    //    唔准逐幀寫（full_refresh=1 之下逐幀寫＝渲染迴圈被呢個告警霸晒）。
    //  §128：舊版 `el % 300 < 160` 係牆鐘相位 ⇒ 慢幀（143–300 ms）下暗拍會整段消失，
    //    急警告睇落變「長亮」。改食 `blink_hold_step`（真翻咗先重錨）。代價：狀態機只容
    //    得對稱半週期 ⇒ 160/140 收斂成 **150/150**（`SENTRY_CYCLE_MS/2`），視覺节奏不變，
    //    但**總時長由固定 900 ms 變成「≥900 ms、按實際成幀計」**——幀越慢告警拖越耐，
    //    呢個係正確取向（三次閃動要真睇到三次），舊版喺慢幀下其實閃唔夠三下。
    //    收場改由「暗拍累計到 3 下」判定，唔再靠 `el >= SENTRY_TOTAL_MS`。
    {
        const uint32_t SENTRY_ON_MS = 160u, SENTRY_OFF_MS = 140u, SENTRY_BLINKS = 3u;
        const uint32_t SENTRY_CYCLE_MS = SENTRY_ON_MS + SENTRY_OFF_MS;

        if (s_sentry_flash_req) {           // 由 Core 1 置嘅旗標，喺呢度（Core 0）先落地
            s_sentry_flash_req = false;
            s_sentry_flash_t0 = now;
            navi_show(s_sentry_flash);
        }
        if (s_sentry_flash_t0) {
            static BlinkHold s_sentry_hold;
            static uint8_t s_sentry_offs = 0;
            static bool s_sentry_last_on = false;   // false＝本輪未寫過亮拍（進場必寫一次 opa）

            const bool on = blink_hold_step(s_sentry_hold, true, SENTRY_CYCLE_MS / 2u, now);
            if (s_sentry_offs >= SENTRY_BLINKS) {   // 三下暗拍都已成個睇到 ⇒ 收場
                s_sentry_flash_t0 = 0;
                s_sentry_offs = 0;
                s_sentry_last_on = false;
                s_sentry_hold.was_active = false;
                lv_obj_set_style_bg_opa(s_sentry_flash, LV_OPA_TRANSP, 0);
                lv_obj_add_flag(s_sentry_flash, LV_OBJ_FLAG_HIDDEN);
                Serial.println("[UI] sentry flash end (3 blinks)");
            } else if (on != s_sentry_last_on) {
                s_sentry_last_on = on;
                if (!on) s_sentry_offs++;
                g_navi_fullinv[NAVI_FULLINV_FLASH]++;   // 歸因：全屏翻色
                lv_obj_set_style_bg_opa(s_sentry_flash,
                                        on ? LV_OPA_80 : LV_OPA_10, 0);
            }
        }
    }

    // ---- AP 分級判據（§116④d：由下面「AP 圓框／頂帶」段上移至此）-------------
    //  分派口徑（DBC 官方列舉，raw76 兩條欄已直通）：
    //   car.apHandsOnCode = DAS_autopilotHandsOnState
    //    3 REQD_VISUAL／4 CHIME_1 ⇒ 扶手／方向盤請求（藍閃圓框）
    //    5 CHIME_2／6 REQD_SLOWING ⇒ 最後警告（琥珀閃）
    //   car.apStateCode = DAS_autopilotState
    //    8 ABORTING ⇒ 退出中（琥珀）／14 FAULT ⇒ 立即接管（紅＋紅頂帶）
    //  點解要上移：溫度膠囊（下面段）需要「頂帶係咪 active」呢個條件，而頂帶渲染
    //  喺本函式**後面** ⇒ 讀 s_ap_warning_box 嘅 HIDDEN 旗標會慢一幀，判據先算先係正解。
    const bool ap_attention_need = (car.apHandsOnCode >= 3 && car.apHandsOnCode <= 4)
                                   || (car.apMainState >= 3 && car.apMainState <= 5);
    const bool ap_quit_soon = (car.apHandsOnCode >= 5) || (car.apStateCode == 8)
                              || (car.apMainState == 6);
    const bool ap_take_over = (car.apStateCode == 14) || (car.apMainState == 7);

    // =================  限速牌＋超速閃爍＋車內外溫度 =================
    // 小程序同款行為：有限速牌先顯示數字；超速（speed>=limit && speed>=60）紅白 250ms 交替閃。
    //  write-only-on-change：數值無變且閃爍相位未翻 → 零 LVGL 寫入（呢個尺寸 label
    //  失效只涉及自身小髒矩形，唔會觸發全屏 flush，但逐幀 set_text 仍會白費 CPU）。
    {
        // 充電版面唔顯示限速牌／車內外溫度——呢兩樣係行車元素，
        //  喺充電場面冇溝通價值 ⇒ 入 P 檔充電即隱藏。
        const bool charge_ui_topband_off = (car.gear == 'P' && charge_view_active(car));
        // 停用限速牌顯示 — lim 恆 -1 ⇒ 行下面隱藏分支，
        //  解碼鏈（car.speedLimitKmh/speeding）照留，要重啟只是删返一行。
        const int16_t lim = -1; (void)car.speedLimitKmh;
        if (lim <= 0 || charge_ui_topband_off) {
            if (s_limit_last != -1) {
                s_limit_last = -1;
                s_limit_flash_on = false;
                if (!lv_obj_has_flag(s_limit_label, LV_OBJ_FLAG_HIDDEN))
                    lv_obj_add_flag(s_limit_label, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            if (s_limit_last != lim) {
                s_limit_last = lim;
                char buf[8];
                snprintf(buf, sizeof(buf), "%d", lim);
                navi_label_set_text(s_limit_label, buf);
            }
            // 超速閃爍：250ms 紅↔白；非超速恆白
            bool flash_red = false;
            if (car.speeding) {
                uint32_t now = lv_tick_get();
                if (now - s_limit_flash_tick >= 250) {
                    s_limit_flash_tick = now;
                    s_limit_flash_on = !s_limit_flash_on;
                }
                flash_red = s_limit_flash_on;
            } else if (s_limit_flash_on) {
                s_limit_flash_on = false;   // 離開超速態要即刻返白（相位快取歸位）
            }
            lv_color_t want = flash_red ? lv_color_make(0xFF, 0x30, 0x38) : lv_color_white();
            if (lv_color_to32(lv_obj_get_style_text_color(s_limit_label, 0)) != lv_color_to32(want))
                lv_obj_set_style_text_color(s_limit_label, want, 0);
            navi_show(s_limit_label);
        }

        // §114 溫度膠囊：藍(車內)／橙(車外)兩粒，數字仍食 §112 temp_band_color 色帶；
        //   write-only-on-change：整數 °C 無變 → 零寫入。
        //   §116④c/④d 口徑嘅後續（§117④ 用家實車指令）：
        //   · P 檔**常駐**——泊車同充電中都顯示，槽位改 y312..338（車身圖墨跡底 304
        //     同續航行墨跡頂 346 之間嘅純黑真空帶）。
        //   · **D 檔一律唔顯示**（舊 §117 前只喺 AP 頂帶 active 時收，用家：行車中
        //     成日見到溫度冇意義）。R／N 檔照舊留頂槽 y60..85。
        //   槽位切換只喺 P↔非P 邊沿寫一次（每粒一次 align）；收放仍由 s_temp_grp_hidden
        //   成組記錄，個別顯隱只喺成組可見時先郁（保留 §112 write-only-on-change 語意）。
        //   §140b⑥：呢度**唔加**任何 clamp／回繞補救——`Raw76Codec.cpp:523+` 係溫度
        //   欄唯一寫入者，佢已保證不變量「`*TempValid ⇒ |°C| ≤ 127`」⇒ 下面嘅
        //   `(int8_t)lroundf()` 構造上唔可能回繞，亦唔可能撞入 `INT8_MIN` 呢個
        //   「冇效」sentinel 域。要改溫度取值範圍只准改寫入端嗰一條閘。
        int8_t tin  = car.insideTempValid  ? (int8_t)lroundf(car.insideTempC)  : INT8_MIN;
        int8_t tout = car.outsideTempValid ? (int8_t)lroundf(car.outsideTempC) : INT8_MIN;
        bool out_ok = (tout != INT8_MIN);
        bool in_ok  = (tin  != INT8_MIN);
        const bool use_p_slot = (car.gear == 'P');
        bool want_hidden = !(out_ok || in_ok) || (car.gear == 'D');
        // 槽位判定讀「物件自己嘅位置」而唔係靜態旗標：熄屏／UI 重建會重建頂槽膠囊，
        //  旗標會留低「已喺 P 槽」令新物件永遠唔落槽（同 §116③ 檔位徽章同一防線）。
#if HUD_UI_SMOOTH_ANIM
        // §優化#8 白名單 item 2：P↔非P 換槽由「瞬間跳」改做 120 ms ease_out 滑動。
        //   ⚠ gate 同 anim 全程食 **align 偏移域**（見 `hudAnimPillY` 上方嘅
        //     `lv_obj_pos.c:66-78`／`lv_obj_refr_pos:629-708` 說明），唔同於舊寫法
        //     用 `lv_obj_get_y()` 嘅絕對坐標域——兩域混用會令 gate 永遠唔齊、
        //     每一幀重新啟動 anim（呢個就係本次最難踩中嘅地雷）。
        //   ⚠ 終點必齊：`lv_anim_path_ease_out`（`lv_anim.c:241-253`）喺
        //     `act_time==time` 時 `lv_map`→1024、`lv_bezier3(1024,…)`（`lv_math.c:83-97`）
        //     逐項精確返 1024 ⇒ `end_value` 原值落地，gate 随住收口。
        //   ⚠ 慢幀自動降級：anim 值推进用牆鐘（`lv_anim.c:354`），而 exec 只喺
        //     `new_value != current_value` 先 call（:390）⇒ 幀距 137–153 ms（§141 實測）
        //     之下本動畫得返 1–2 格，視覺自然退回「舊嘅瞬間跳」，唔使另起閘門。
        //   成本（合併推送口徑）：每格髒框＝膠囊 26 px＋該格位移 ⇒ 全寬 rounder 之下
        //     約 (26+Δ)×466×2 B；只喺換檔邊沿發生，唔係逐幀常態。
        const lv_coord_t want_pill_off = use_p_slot ? TEMP_PILL_Y_P : TEMP_PILL_Y_TOP;
        const lv_coord_t cur_pill_off  = lv_obj_get_style_y(s_temp_pill_in, 0);
        if (cur_pill_off != want_pill_off) {
            // 兩粒必須同步 ⇒ 先齊齊過白名單閘；任何一粒唔合格 ⇒ 兩粒一齊退回舊寫法
            //  （唔准出现「一粒滑、一粒跳」）。
            const bool admit = hudAnimAdmit(s_temp_pill_in,  "temp pill slot") &&
                               hudAnimAdmit(s_temp_pill_out, "temp pill slot");
            // 已有一支飛緊、而且終點就係而家呢格 ⇒ 唔准重啟（每幀重啟＝永遠滑唔到尾）。
            const lv_anim_t* run = lv_anim_get(s_temp_pill_in, hudAnimPillY);
            const bool in_flight = (run != nullptr && run->end_value == want_pill_off);
            bool moved = false;
            if (admit && !in_flight) {
                // `from` 讀當前偏移而唔係舊槽位常數：中途反轉（P→R→P）要由而家嘅位置接手。
                moved = hudAnimTo(s_temp_pill_in,  hudAnimPillY, cur_pill_off, want_pill_off,
                                  HUD_PILL_SLOT_MS, 0u, lv_anim_path_ease_out, "temp pill slot in") &&
                        hudAnimTo(s_temp_pill_out, hudAnimPillY,
                                  lv_obj_get_style_y(s_temp_pill_out, 0), want_pill_off,
                                  HUD_PILL_SLOT_MS, 0u, lv_anim_path_ease_out, "temp pill slot out");
                if (!moved) {   // 第二粒啟動失敗（LV 堆唔夠）⇒ 收返第一粒，兩粒一齊即時落槽
                    lv_anim_del(s_temp_pill_in,  hudAnimPillY);
                    lv_anim_del(s_temp_pill_out, hudAnimPillY);
                }
            }
            if (!moved) {
                lv_obj_align(s_temp_pill_in,  LV_ALIGN_CENTER, -TEMP_PILL_X_OFF, want_pill_off);
                lv_obj_align(s_temp_pill_out, LV_ALIGN_CENTER,  TEMP_PILL_X_OFF, want_pill_off);
            }
        }
#else
        const lv_coord_t want_pill_y =
            233 + (use_p_slot ? TEMP_PILL_Y_P : TEMP_PILL_Y_TOP) - TEMP_PILL_H / 2;
        if (lv_obj_get_y(s_temp_pill_in) != want_pill_y) {
            lv_obj_align(s_temp_pill_in,  LV_ALIGN_CENTER, -TEMP_PILL_X_OFF,
                         use_p_slot ? TEMP_PILL_Y_P : TEMP_PILL_Y_TOP);
            lv_obj_align(s_temp_pill_out, LV_ALIGN_CENTER,  TEMP_PILL_X_OFF,
                         use_p_slot ? TEMP_PILL_Y_P : TEMP_PILL_Y_TOP);
        }
#endif
        if (tin != s_temp_in_last || tout != s_temp_out_last) {
            s_temp_in_last = tin;
            s_temp_out_last = tout;
            char buf[12];
            // ⚠ 「\xb0C」係陷阱：hex escape 貪食 ⇒ 解析成 0xB0C 越界（clang 直接報錯、
            //   xtensa-gcc 只 warning 並截低字节 0x0C），畫面睇落「24」冇度數。
            //   正寫法：字面量串接把 escape 斷開（§116④ 修 §114 殘留缺陷）。
            if (in_ok) {
                snprintf(buf, sizeof(buf), "%d\xb0" "C", (int)tin);
                navi_label_set_text(s_temp_lbl_in, buf);
                lv_color_t want = temp_band_color(tin);
                if (lv_color_to32(lv_obj_get_style_text_color(s_temp_lbl_in, 0)) != lv_color_to32(want))
                    lv_obj_set_style_text_color(s_temp_lbl_in, want, 0);
            }
            if (out_ok) {
                snprintf(buf, sizeof(buf), "%d\xb0" "C", (int)tout);
                navi_label_set_text(s_temp_lbl_out, buf);
                lv_color_t want = temp_band_color(tout);
                if (lv_color_to32(lv_obj_get_style_text_color(s_temp_lbl_out, 0)) != lv_color_to32(want))
                    lv_obj_set_style_text_color(s_temp_lbl_out, want, 0);
            }
            if (!want_hidden) {   // 成組可見才郁個別顯隱（充電態由下面成組閘統一收）
                if (in_ok) navi_show(s_temp_pill_in); else lv_obj_add_flag(s_temp_pill_in, LV_OBJ_FLAG_HIDDEN);
                if (out_ok) navi_show(s_temp_pill_out); else lv_obj_add_flag(s_temp_pill_out, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (want_hidden != s_temp_grp_hidden) {
            s_temp_grp_hidden = want_hidden;
            if (want_hidden) {
                lv_obj_add_flag(s_temp_pill_in, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_temp_pill_out, LV_OBJ_FLAG_HIDDEN);
            } else {
                if (in_ok) navi_show(s_temp_pill_in);
                if (out_ok) navi_show(s_temp_pill_out);
            }
        }

        // 車燈＝上方 90° 單弧：3px 同色；全熄 ⇒ 收弧。pack 不變 ⇒ 零寫入。
        //  FOG 冇官方邊框語義，保留細字文字提示。
        {
            const int pack = (car.isHighBeam ? 4 : 0) | (car.isLowBeam ? 2 : 0) |
                             (car.isFogLight ? 1 : 0);
            if (pack != s_light_last_pack) {
                s_light_last_pack = pack;
                if (pack & 6) {
                    const bool hi = (pack & 4);
                    lv_color_t want = hi ? lv_color_make(0x0A, 0x84, 0xFF)
                                         : lv_color_make(0xC7, 0xC7, 0xCC);
                    if (lv_color_to32(lv_obj_get_style_arc_color(s_light_arc, LV_PART_MAIN)) !=
                        lv_color_to32(want))
                        lv_obj_set_style_arc_color(s_light_arc, want, LV_PART_MAIN);
                    navi_show(s_light_arc);
                } else {
                    lv_obj_add_flag(s_light_arc, LV_OBJ_FLAG_HIDDEN);
                }
                // FOG 文字提示唔顯示 — s_light_label 恆隱藏（解碼鏈 isFogLight 照留）。
                if (!lv_obj_has_flag(s_light_label, LV_OBJ_FLAG_HIDDEN))
                    lv_obj_add_flag(s_light_label, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    // 煞車效果：踩腳煞 ⇒ 紅環亮起；**力度用車速斜率推估**（protocol 只有 1-bit
    //  driverBrakeApply，無連續煞車壓力 ⇒ 照 LedLink 硬煞同款方法：短窗 speed 降幅）。
    //  細力 ⇒ 3px 淡紅（opa 110）；大力 ⇒ 9px 亮紅（opa 255）。10Hz 更新、
    // 只喺粗細/亮度落檔先寫樣式（write-only-on-change）。
    {
        static bool s_brake_shown = false;
        static uint32_t s_brake_hist_ts = 0;
        static int s_brake_hist_speed = 0;
        static uint8_t s_brake_band = 0xFF;   // 0=淡細 1=中 2=粗亮；0xFF=未寫
        const bool want = car.driverBrake;
        if (want != s_brake_shown) {
            s_brake_shown = want;
            if (want) {
                s_brake_hist_ts = millis();
                s_brake_hist_speed = car.speed;
                s_brake_band = 0xFF;
                navi_show(s_brake_ring);
            } else {
                lv_obj_add_flag(s_brake_ring, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (want) {
            const uint32_t dt = (uint32_t)(millis() - s_brake_hist_ts);
            if (dt >= 300) {   // 每 300ms 取樣一次減速度
                const int drop = s_brake_hist_speed - car.speed;      // km/h 跌幅
                const float kphps = drop * 1000.0f / (float)(dt ? dt : 1); // km/h per s
                uint8_t band;                                          // 0.83 m/s²≈3km/h/s
                if (kphps >= 8.0f)      band = 2;   // 急煞 ⇒ 粗亮
                else if (kphps >= 3.0f) band = 1;   // 中
                else                    band = 0;   // 細力巡行煞
                if (band != s_brake_band) {
                    s_brake_band = band;
                    static const uint8_t k_w[3]   = { 3, 6, 9 };
                    static const uint8_t k_opa[3] = { 110, 190, 255 };
                    lv_obj_set_style_border_width(s_brake_ring, k_w[band], 0);
                    lv_obj_set_style_border_opa(s_brake_ring, k_opa[band], 0);
                }
                s_brake_hist_ts = millis();
                s_brake_hist_speed = car.speed;
            }
        }
    }

    // brakeLightStatus 底部半圓指示（3px 紅弧）
    {
        static bool s_brake_light_last = false;
        const bool brake_light_on = car.brakeLightOn;
        if (brake_light_on != s_brake_light_last) {
            s_brake_light_last = brake_light_on;
            lv_obj_set_style_arc_opa(s_brake_light_arc,
                                     brake_light_on ? LV_OPA_COVER : LV_OPA_TRANSP,
                                     LV_PART_MAIN);
        }
    }

    // ================= 指示弧線控制 (Indicator Arc Transition) =================
    // 過渡策略（效能優化，TASKS.md 待辦 ⑦）：**即時切換**，不做逐幀漸變。
    // 為什麼：門弧／BSM 弧／AP 弧的物件都是 **466x466**（create_arc_helper 固定尺寸），
    //  而 LVGL 只要 arc_opa 一變就失效**整個物件包圍盒** ⇒ 一次狀態變化要走 12 幀
    //  （±20/幀）全螢幕重繪，實測 flush 一次 ~28 ms ⇒ 約 340 ms。開一次門會動到
    //  6 條弧（含底色共 12 個物件）⇒ 連續約 1.8 s 卡頓；BSM 以 100 ms 週期爆閃時
    //  更是**常態性**滿屏重繪（這正是動態 FPS 只有 1.7–2.2 的原因之一）。
    // 依據：spec 對這些指示弧**沒有任何淡入淡出的定義** —— 全 spec 唯一記載的「呼吸」
    // 是 P 檔 charge_ring，且已於 移除 ⇒ 漸變屬「無原廠證據的自創行為」。
    // §130：連「開機 1.5 秒假訊號自檢」呢最後一個漸變用家都取消咗 ⇒ 本 lambda 得返
    //  一條行車路徑（舊 ① 漸變分支連 `in_self_test`／`fade_k`／`s_boot_time` 一齊刪）。
    //  口徑：呢度唔准再出現逐幀 opa 漸變。
    auto apply_indicator = [&](lv_obj_t* obj, bool car_active) {
        if (!obj) return;
        bool is_hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);

        if (car_active) {
            navi_show(obj);
            if (lv_obj_get_style_arc_opa(obj, LV_PART_MAIN) != LV_OPA_COVER) {
                g_navi_fullinv[NAVI_FULLINV_ARCOPA]++;
                lv_obj_set_style_arc_opa(obj, LV_OPA_COVER, LV_PART_MAIN);
            }
        } else {
            if (lv_obj_get_style_arc_opa(obj, LV_PART_MAIN) != LV_OPA_TRANSP) {
                g_navi_fullinv[NAVI_FULLINV_ARCOPA]++;
                lv_obj_set_style_arc_opa(obj, LV_OPA_TRANSP, LV_PART_MAIN);
            }
            if (!is_hidden) {
                lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
            }
        }
    };

    // 6 區車門紅弧 (含 16px 黑框底)
    apply_indicator(s_arc_door_fl_bg, car.doorDriverOpen);
    apply_indicator(s_arc_door_fl, car.doorDriverOpen);
    apply_indicator(s_arc_door_fr_bg, car.doorPassOpen);
    apply_indicator(s_arc_door_fr, car.doorPassOpen);
    apply_indicator(s_arc_door_rl_bg, car.doorRearLeftOpen);
    apply_indicator(s_arc_door_rl, car.doorRearLeftOpen);
    apply_indicator(s_arc_door_rr_bg, car.doorRearRightOpen);
    apply_indicator(s_arc_door_rr, car.doorRearRightOpen);
    apply_indicator(s_arc_door_frunk_bg, car.frunkOpen);
    apply_indicator(s_arc_door_frunk, car.frunkOpen);
    apply_indicator(s_arc_door_trunk_bg, car.trunkOpen);
    apply_indicator(s_arc_door_trunk, car.trunkOpen);

    // AP 圓環：所有「要駕駛做嘢」嘅分級用顏色＋閃動承載：
    //  接管級（FAULT／p[34]==7）⇒ 紅 250ms 閃動、粗 14px（最急）
    //  即退出級（CHIME_2／ABORTING／p[34]==6）⇒ 琥珀 400ms 閃動、粗 12px
    //  扶手級（REQD_VISUAL／CHIME_1）⇒ 藍 500ms 閃動、粗 12px
    //  ACC 巡航（apSteeringState==1）⇒ 灰常亮；AP 啟用 ⇒ 藍常亮
    // 分派口徑（DBC 官方列舉，raw76 兩條欄已直通）：
    //  car.apHandsOnCode = DAS_autopilotHandsOnState
    //  3 REQD_VISUAL／4 CHIME_1  ⇒ 扶手／方向盤請求（⑩ 藍閃）
    //  5 CHIME_2／6 REQD_SLOWING  ⇒ 最後警告，再唔理就退出（⑪ 琥珀閃）
    //  car.apStateCode  = DAS_autopilotState
    //  8 ABORTING  ⇒ AP 正喺退出程序（⑪ 琥珀閃）
    //  14 FAULT  ⇒ 系統故障需立即接管（紅閃＋紅頂帶）
    // 閃動節奏（250/400/500ms）係自創視覺參數：觸發條件有官方列舉根據，
    // 節奏無據 ⇒ 待實車同原廠機比對後校準（同 R9 口徑）。
    // 效能（紅線：466×466 弧禁止**逐幀**動畫）：閃動只在相位反相時經
    //  apply_indicator 寫 HIDDEN 旗標 ⇒ 最快 250ms 半週期＝每秒 4 次整屏失效，
    //  僅喺接管情境出現；500ms 情境同 BSM/胎壓收口節奏一致。
    // ⚠ 三條 AP 判據（ap_attention_need／ap_quit_soon／ap_take_over）已上移去
    //   「限速牌＋車內外溫度」段之前（§116④d：溫度膠囊要食「頂帶係咪active」，
    //   而頂帶渲染喺本段之後 ⇒ 唔准讀物件旗標，一律先算判據）。
    {
        lv_color_t ap_col;
        uint32_t flash_period = 0;        // 0＝唔閃（常亮）
        uint8_t  ring_width = 8;
        if (ap_take_over)       { ap_col = lv_color_make(255, 30, 56);  flash_period = 250; ring_width = 14; }
        else if (ap_quit_soon)  { ap_col = lv_color_make(255, 149, 0);  flash_period = 400; ring_width = 12; }
        else if (ap_attention_need) { ap_col = lv_color_make(0x00, 0xA8, 0xFF); flash_period = 500; ring_width = 12; }
        else if (car.apSteeringState == 1) { ap_col = lv_color_make(0x4F, 0x4F, 0x4F); ring_width = 7; }  // ACC 灰環
        else                            ap_col = lv_color_make(0x00, 0xA8, 0xFF);
        navi_set_arc_color(s_arc_ap, ap_col);
        static uint8_t s_ap_ring_w = 0xFF;
        if (ring_width != s_ap_ring_w) {
            s_ap_ring_w = ring_width;
            lv_obj_set_style_arc_width(s_arc_ap, ring_width, LV_PART_MAIN);
        }
        bool ring_on = ((car.apDisplayGate || car.apSteeringState == 1
                         || ap_quit_soon || ap_take_over)
                        && car.gear == 'D');
        // §127 Exp-B：閃爍由 wall-clock 取模改「最小保持狀態機」。
        //   舊口徑 `((now/flash_period)%2)==0` 有兩個構造性缺陷：
        //     ① 吞拍——幀距 ≈ 2×半週期時取樣次次落在同一相位（實測幀 143–300 ms
        //        vs 250 ms 半週期正撞呢檔），暗拍整段消失，急警告變成長亮；
        //     ② 跛腳——翻相時刻比實際成幀時刻最多遲一幀，亮/暗時長不對稱。
        //   狀態機以「真翻咗嗰幀」重錨：兩拍都確保食足 ≥ 一個半週期先翻；
        //   翻轉頻率構造上 ≤ 舊版（唔會多開失效窗口⇒ 466×466 逐幀動畫紅線照守）。
        //   重新進入閃爍（新會話）或分級切換（半週期改變）⇒ 落返亮拍，首幀可見。
        {
            static uint32_t s_ap_bl_period  = 0;
            static uint32_t s_ap_toggle_ms  = 0;
            static bool     s_ap_phase_on   = true;
            static bool     s_ap_was_blink  = false;
            const bool blink_active = ring_on && (flash_period != 0);
            if (blink_active) {
                if (!s_ap_was_blink || flash_period != s_ap_bl_period) {
                    s_ap_phase_on  = true;
                    s_ap_toggle_ms = now;
                    s_ap_bl_period = flash_period;
                } else if ((uint32_t)(now - s_ap_toggle_ms) >= flash_period) {
                    s_ap_phase_on  = !s_ap_phase_on;
                    s_ap_toggle_ms = now;
                }
                ring_on = s_ap_phase_on;
            }
            s_ap_was_blink = blink_active;
        }
        apply_indicator(s_arc_ap, ring_on);
    }

    // 盲區打燈避撞判定 (BSM Collision Hazard)
    // 轉向弧已改硬體同步（car.isTurn* 只喺「亮階段」為真），BSM 連動判據
    //  要食「打燈中」（turnLevel!=0，含暗階段）而唔係閃爍相位，否則 hazard 分支
    //  會喺暗階段跌入靜態分支令琥珀弧變常亮。
    bool turn_active_l = (car.turnLevelLeft != 0);
    bool turn_active_r = (car.turnLevelRight != 0);
    bool bsm_hazard_l = (turn_active_l && car.blindSpotLeft);
    bool bsm_hazard_r = (turn_active_r && car.blindSpotRight);
    // perf 紀錄（保留）：BSM 弧是 466×466 物件，每次翻色 = 一次全屏失效
    //  ⇒ 警示節奏以 500ms 半週期為下限。
    // 之後本行不再需要独立假時鐘（hazard 直接食 car.isTurn* 硬件相位）。

    //  ① 分級上色——L1（遠／弱）**橙 255,165,0**（§117⑥ 用家改回，撤 §100 鮮黃）、L2 或「打燈＋盲區」亮紅 255,30,56
    // （§100 曾要求鮮黃 255,230,0，實車後改返橙）；② 弧本體照規則只喺級別變更時寫
    // arc_width、只喺色變更時寫色（466×466 弧逐幀寫＝ 當機根因）；③「漸變」由
    // bsm_band_draw_cb 嘅 6 條帶外濃內淡負責（72×280 細面積，navi_set_bsm_band 有 ≥25 死區）。
    const uint8_t bsm_lvl_l = car.blindSpotLeft  ? (car.blindSpotLevelLeft  <= 2 ? car.blindSpotLevelLeft  : 2) : 0;
    const uint8_t bsm_lvl_r = car.blindSpotRight ? (car.blindSpotLevelRight <= 2 ? car.blindSpotLevelRight : 2) : 0;
    {
        static uint8_t s_bsm_lvl_l = 0xFF, s_bsm_lvl_r = 0xFF;
        if (bsm_lvl_l != s_bsm_lvl_l) {
            s_bsm_lvl_l = bsm_lvl_l;
            lv_obj_set_style_arc_width(s_bsm_arc_l, bsm_lvl_l == 1 ? 12 : 32, LV_PART_MAIN);
        }
        if (bsm_lvl_r != s_bsm_lvl_r) {
            s_bsm_lvl_r = bsm_lvl_r;
            lv_obj_set_style_arc_width(s_bsm_arc_r, bsm_lvl_r == 1 ? 12 : 32, LV_PART_MAIN);
        }
    }

    // 左側盲區：打燈＋盲區 ⇒ 與該側硬件轉向同相位閃；純盲區 ⇒ 恆亮跟級別
    {
        // 級別 1 = 橙（§117⑥），級別 2 / hazard = 紅色
        const lv_color_t col_l = (bsm_hazard_l || bsm_lvl_l >= 2) ? lv_color_make(255, 30, 56)
                                                                   : lv_color_make(255, 165, 0);
        navi_set_arc_color(s_bsm_arc_l, col_l);
        apply_indicator(s_bsm_arc_l, bsm_hazard_l ? car.isTurnLeft : car.blindSpotLeft);
        uint8_t band_l = 0;
        uint8_t band_l_lvl = 0;
        if (bsm_hazard_l)                  { band_l = car.isTurnLeft ? 255 : 80;  band_l_lvl = 2; }
        else if (car.blindSpotLeft)        { band_l = (bsm_lvl_l >= 2) ? 205 : 120; band_l_lvl = bsm_lvl_l; }
        navi_set_bsm_band(true, band_l, band_l_lvl);
    }

    // 右側盲區：同左側（L1 橙／L2·hazard 紅）
    {
        const lv_color_t col_r = (bsm_hazard_r || bsm_lvl_r >= 2) ? lv_color_make(255, 30, 56)
                                                                   : lv_color_make(255, 165, 0);
        navi_set_arc_color(s_bsm_arc_r, col_r);
        apply_indicator(s_bsm_arc_r, bsm_hazard_r ? car.isTurnRight : car.blindSpotRight);
        uint8_t band_r = 0;
        uint8_t band_r_lvl = 0;
        if (bsm_hazard_r)                  { band_r = car.isTurnRight ? 255 : 80;  band_r_lvl = 2; }
        else if (car.blindSpotRight)       { band_r = (bsm_lvl_r >= 2) ? 205 : 120; band_r_lvl = bsm_lvl_r; }
        navi_set_bsm_band(false, band_r, band_r_lvl);
    }

    // 左右轉向弧（黑框底已刪，見 turn_*_draw_cb）——
    // §117③ 用家實車指令：恢復跟訊號閃動（取代 §101⑤「常亮唔閃」）：
    //  · 單邊／雙閃一律食 `car.isTurn*`＝raw76 indicator==2（硬件亮階段）
    //    ⇒ 同車身原廠方向燈 100% 同相位（≈1.43 Hz 明滅），唔加軟體假時鐘。
    //  · 琥珀→綠嘅會話計時照舊用 turnLevel != 0（含暗階段），閃爍唔會重設琥珀窗口。
    {
        bool turn_l_active = car.isTurnLeft;
        bool turn_r_active = car.isTurnRight;
        apply_indicator(s_turn_l_box, turn_l_active);
        apply_indicator(s_turn_r_box, turn_r_active);

        // 琥珀→綠：只喺跨越（以及新会话開始）時寫色 ⇒ 每次寫入嘅都係 72×280 局部盒。
        static uint32_t s_turn_l_session_ms = 0, s_turn_r_session_ms = 0;
        static bool s_turn_l_prev = false, s_turn_r_prev = false;
        const bool l_session = (car.turnLevelLeft != 0) || car.isHazardActive;
        const bool r_session = (car.turnLevelRight != 0) || car.isHazardActive;
        if (l_session && !s_turn_l_prev) s_turn_l_session_ms = now;
        if (r_session && !s_turn_r_prev) s_turn_r_session_ms = now;
        s_turn_l_prev = l_session;
        s_turn_r_prev = r_session;
        const lv_color_t turn_green = lv_color_make(0x00, 0xFF, 0x66);
        const lv_color_t turn_amber = lv_color_make(255, 149, 0);
        navi_set_arc_color(s_turn_l_box,
            (l_session && (uint32_t)(now - s_turn_l_session_ms) < TURN_AMBER_MS)
                ? turn_amber : turn_green);
        navi_set_arc_color(s_turn_r_box,
            (r_session && (uint32_t)(now - s_turn_r_session_ms) < TURN_AMBER_MS)
                ? turn_amber : turn_green);
    }

    // 呢度原本係「車門與 BSM 盲區警報跳框文字」嘅 gate 彙總，膠囊已刪 ⇒ 只留註解。
    // 舊「車門/BSM 文字膠囊」嘅兩個 gate（door_opened / bsm_alert_active）
    //  隨膠囊一併退場——車門由 6 區紅弧、BSM 由紅漸變帶直接表達，唔再需要彙總旗標。
    //  ① 低壓門檻 2.2 → **2.5 Bar**（小程序出常量 `TIRE_PRESSURE_LOW_BAR=2.5`，同四角分級
    //  用同一個數；舊 2.2 係我哋自創，會漏報 2.2–2.5 這一段真異常）；
    //  ② 過高 **>3.2 Bar**（`TIRE_PRESSURE_HIGH_BAR=3.2`）納入膠囊警示層 —— 舊版只有低壓，
    // 而  刻度修正後（raw×0.025）正常值 2.78–2.88，過高讀數係真異常而非刻度垃圾；
    //  ③ **無數據唔報亦唔顯示**：該輪從未收過實測值（raw8=255 sentinel／開機未輪到）時
    //  一律跳過，絕唔准用 `tpms[4]` 嘅 2.9f 佔位值充數（App 同一條 null→無數據規則）。
    // TPMS **唔再出警告膠囊文字** — 警告直接喺四角
    //  胎壓數字本身體現：過低/車機旗標 ⇒ 紅色 500ms 閃動；過高 ⇒ 琥珀常亮。
    //  low/high 判據保留俾四角分級用（含 car.tpmsWarning 軟/硬旗標合併口徑）。
    bool tpms_low[4], tpms_high[4];
    for (int i = 0; i < 4; i++) {
        tpms_low[i]  = car.tpmsReceived[i] && (car.tpms[i] < 2.5f || car.tpmsWarning[i]);
        tpms_high[i] = car.tpmsReceived[i] && car.tpms[i] > 3.2f;
    }

    // 四角胎壓膠囊：讀數顯示 **PSI**，無氣警示由膠囊本身承擔（唔再有文字膠囊）
    // 數據口徑唔變：raw76 tpmsPressure × 0.025 Bar（三源＋ 官方四證）；
    //  換算只發生喺顯示層：PSI = Bar × 14.503774（四捨五入取整）。
    //  分級門檻仍用 Bar 原值比較（<2.5 Bar ≈ 36 PSI／>3.2 Bar ≈ 46 PSI）⇒ 零換算誤差。
    //  無資料（sentinel 255／從未收過）⇒ 整顆隱藏，絕唔顯示 0 亦絕唔用 2.9f 佔位值。
    //  效能紅線：以 **PSI 整數**做 dirty key（Bar 小數位嘅高頻抖動唔會觸發重繪）；
    //  分級跨越＋500ms 呼吸相位都係變更先寫，四輪共用同一相位 ⇒ 最多每秒 2 次推送。
    {
        static int s_tpms_psi[4]   = {-1, -1, -1, -1};   // 上次顯示嘅 PSI 整數
        static int s_tpms_band[4]  = {-1, -1, -1, -1};   // 0 正常 / 1 過低(無氣)/ 2 過高
        static int s_tpms_blink[4] = {-1, -1, -1, -1};   // 1 過低呼吸相位（-1＝唔閃）
        // §128：舊 `(now/500)%2` 係牆鐘相位 ⇒ 慢幀下「亮拍被拉長、暗拍整段跳咗」（aliasing），
        //  四角共用同一狀態機所以每次翻相仍係一次寫入（淨收益：節拍貼實際成幀）。
        static BlinkHold s_tpms_hold;
        const int blink_phase = blink_hold_step(s_tpms_hold, true, 500u, now) ? 0 : 1;
        // 四角 PSI 膠囊由「全部
        //  檔位常態」改成 **只喺 D 檔出現**（R／N／P 一律隱藏）。
        // 呢個閘門顺帶把 嘅充電版面難題化解咗：舊代碼要特別為「P＋充電」寫一條
        //  `tpms_hidden_by_charging`，係因為 P 檔本身要显示、只有充電版面擺唔落（時鐘
        //  278px 闊 > 兩膠囊之間 148px 真空）。而家 P 恒hidden ⇒ 充電版面自然亦唔會出膠囊，
        // 特例分支連同 `charge_view_active` 依賴一齊刪除。
        //  副作用登記：倒車（R）時四角唔再有胎壓——同 R 檔主視覺「車速＋光毯＋雷達紅框」
        // 嘅注意力分配一致，如果實車想 R 檔都睇胎壓，就要喺 .10 嗰條底部帶再讓位。
        const bool tpms_gear_ok = (car.gear == 'D');
        // §116⑥ 用家指令：入 D 檔頭 5000 ms 係「自檢窗口」——四角膠囊全部上屏
        //  （仍要該輪有實測值，`valid` 已含 tpmsReceived／量程閘），
        //  窗口過咗即回復「只報異常（過低／過高）」。邊沿計時：非 D→D 先重起，
        //  喺 D 檔長期行駛唔會循環重放。
        static char s_tpms_gear_last = '\0';
        static uint32_t s_tpms_d_enter_ms = 0;
        if (car.gear != s_tpms_gear_last) {
            s_tpms_gear_last = car.gear;
            if (car.gear == 'D') s_tpms_d_enter_ms = now;
        }
        const bool tpms_self_check =
            tpms_gear_ok && s_tpms_d_enter_ms != 0 &&
            (uint32_t)(now - s_tpms_d_enter_ms) < 5000u;
        for (int i = 0; i < 4; i++) {
            lv_obj_t* cap = s_tpms_cap[i];
            const float v = car.tpms[i];
            const bool valid = car.tpmsReceived[i]
                               && v > 0.0f && v <= 5.0f;
            const int psi = valid ? (int)(v * 14.503774f + 0.5f) : -1;
            if (psi != s_tpms_psi[i]) {
                s_tpms_psi[i] = psi;
                char tbuf[8];
                if (valid) snprintf(tbuf, sizeof(tbuf), "%d", psi);
                else snprintf(tbuf, sizeof(tbuf), "--");
                navi_label_set_text(s_tpms_val[i], tbuf);
            }
            const int band = valid ? (tpms_low[i] ? 1 : (tpms_high[i] ? 2 : 0)) : -1;
            if (band != s_tpms_band[i]) {
                s_tpms_band[i] = band;
                lv_color_t bg  = band == 1 ? lv_color_make(120, 8, 16) : lv_color_make(12, 14, 18);
                lv_color_t bd  = band == 1 ? lv_color_make(255, 30, 56)
                               : band == 2 ? lv_color_make(255, 149, 0)
                                           : lv_color_make(58, 64, 74);
                lv_color_t num = band == 2 ? lv_color_make(255, 190, 90) : lv_color_white();
                lv_obj_set_style_bg_color(cap, bg, 0);
                lv_obj_set_style_border_color(cap, bd, 0);
                lv_obj_set_style_text_color(s_tpms_val[i], num, 0);
            }
            // 無氣（過低／車機硬警旗）：膠囊底色 500ms 呼吸；其他分級恒 opa 180
            const int blink = (band == 1) ? blink_phase : -1;
            if (blink != s_tpms_blink[i]) {
                s_tpms_blink[i] = blink;
                lv_obj_set_style_bg_opa(cap, blink == 0 ? 215
                                       : blink == 1 ? 70 : 180, 0);
            }
            // 胎壓膠囊：正常氣壓平常唔掛四角，只喺**有問題**（過低／過高）先顯示；
            //  §116⑥ 入 D 檔 5 秒自檢窗口例外（四粒全顯，有實測值先上屏）。
            if (valid && tpms_gear_ok &&
                (tpms_self_check || tpms_low[i] || tpms_high[i])) navi_show(cap);
            else lv_obj_add_flag(cap, LV_OBJ_FLAG_HIDDEN);
        }
    }

#if HUD_GMETER
    // ================= §S3 D 檔動態 G 值球 =================
    // 數據口徑：全部由 raw76 推導，冇 IMU、冇 0–100 計時器（用家明文）。
    //   縱向 G_lon = Δv(m/s) / (Δt · 9.81)：v 係**整數 km/h** ⇒ 導數天生係階梯，
    //     所以一次樣本只當「衝量」，新鮮期（GM_SAMPLE_HOLD_MS）之後 target 歸零，
    //     點返唔返到中靠 HudFollow 半衰期決定，同幀距無關（§143 #6 口徑）。
    //     Δt 用「見到整數車速變化嘅拍」做 timestamp：兩邊都係同一個 wall-clock，
    //     唔使信車機 ts；但鉗 50..500 ms ⇒ 低於 50 算唔到導數、高於 500 係熄屏／
    //     長停頓嘅陳舊對，當「急加速」講就係假數據。
    //   橫向 G_lat = v² · tan(δ_front) / (L · 9.81)，δ_front = 舵角/齒比：連續量，
    //     每幀算、半衰期 250 ms 跟手。舵角上限複用 FSD_STEER_CEIL_DEG（訊號衛生，
    //     同一條規矩唔砌第二份），唔碰光毯幾何本體（紅線 3）。
    //   合成：|G|>1 時**整條向量等比縮落圓上**——鉗分量會畫出「斜但唔減速」嘅假角。
    // 閘門（紅線 1「唔准遮車速／光毯」）：D 檔 ∧ speed>25 ∧ s_fsd_opa==0 ∧
    //   左後胎壓膠囊（s_tpms_cap[2]，x77..159／y344..372）隱藏。
    //   ⚠ `s_fsd_opa` 呢度食嘅係**上一幀**值（光毯淡出段喺本段之後先跑），同
    //     gov_tick(:3496) 同一個口徑；淡出尾巴最多慢一幀讓位，唔係永久重疊。
    // 寫入紀律（紅線 2）：唯讀運算之外，本段只有一個可能嘅寫入＝點的整數位置；
    //   px/py 未跨整數格 ⇒ 一個 bit 都冇寫 ⇒ 球喺穩態行車時唔增加失效來源。
    {
        static HudFollow s_gm_lon;
        static HudFollow s_gm_lat;
        static uint32_t  s_gm_follow_prev_ms = 0;
        static int       s_gm_v_prev = -1;
        static uint32_t  s_gm_v_seen_ms = 0;
        static float     s_gm_lon_raw = 0.0f;
        static uint32_t  s_gm_lon_raw_ms = 0;
        static int       s_gm_px = 0;
        static int       s_gm_py = 0;
        static bool      s_gm_on = false;

        const bool gm_gate = (car.gear == 'D') && (car.speed > 25) &&
                             (s_fsd_opa == 0) &&
                             lv_obj_has_flag(s_tpms_cap[2], LV_OBJ_FLAG_HIDDEN);

        if (!gm_gate) {
            if (s_gm_on) {
                s_gm_on = false;
                lv_obj_add_flag(s_gm_box, LV_OBJ_FLAG_HIDDEN);
            }
            // 全部歸零＋釋放跟隨器：下次入場由「直接對齊」起手，唔准帶住舊行程嘅偏移
            s_gm_lon.release();
            s_gm_lat.release();
            s_gm_follow_prev_ms = 0;
            s_gm_v_prev = -1;
            s_gm_v_seen_ms = 0;
            s_gm_lon_raw = 0.0f;
            s_gm_lon_raw_ms = 0;
            s_gm_px = 0;
            s_gm_py = 0;
        } else {
            const lv_coord_t gm_home = (GM_BOX_SIZE - GM_DOT_SIZE) / 2;
            if (!s_gm_on) {
                s_gm_on = true;
                navi_show(s_gm_box);
                navi_set_pos(s_gm_dot, gm_home, gm_home);
                s_gm_px = 0;
                s_gm_py = 0;
            }

            // ---- 縱向：只喺整數車速變化嗰一刻取樣 ----
            if (car.speed != s_gm_v_prev) {
                if (s_gm_v_prev >= 0 && s_gm_v_seen_ms != 0) {
                    const uint32_t dt = (uint32_t)(now - s_gm_v_seen_ms);
                    if (dt >= GM_MIN_DT_MS && dt <= GM_MAX_DT_MS) {
                        const float dv = (float)(car.speed - s_gm_v_prev) / 3.6f;  // m/s
                        float g = dv / (((float)dt / 1000.0f) * 9.81f);
                        if (g > 1.0f) g = 1.0f;
                        else if (g < -1.0f) g = -1.0f;
                        s_gm_lon_raw = g;
                        s_gm_lon_raw_ms = now;
                    } else if (dt > GM_MAX_DT_MS) {
                        s_gm_lon_raw_ms = 0;    // 陳舊對：寧可當冇數據，唔造一個假 G
                    }
                }
                s_gm_v_prev = car.speed;
                s_gm_v_seen_ms = now;
            }
            const bool lon_fresh = (s_gm_lon_raw_ms != 0) &&
                ((uint32_t)(now - s_gm_lon_raw_ms) < GM_SAMPLE_HOLD_MS);

            const uint32_t dtf = hudFollowDt(now, s_gm_follow_prev_ms, 250u);
            s_gm_lon.step(lon_fresh ? s_gm_lon_raw : 0.0f, dtf, GM_LON_HALF_MS);

            // ---- 橫向：連續量，每幀算 ----
            float steer = (float)car.steeringAngle;                 // 1°/tic（刻度未收口，見 NaviUI.h §S3）
            if (steer > FSD_STEER_CEIL_DEG) steer = FSD_STEER_CEIL_DEG;
            else if (steer < -FSD_STEER_CEIL_DEG) steer = -FSD_STEER_CEIL_DEG;
            const float v_mps = (float)car.speed / 3.6f;
            // ⚠ 符號口徑待實車對調：枱架只能證「舵角＋⇒ 點向右」，實車先至證
            //   raw76 舵角符號係咪同駕駛員視角一致（§117⑦ 羅盤就係呢類翻轉取證）。
            const float delta_front = steer / GM_STEER_RATIO;       // 前輪角（度）
            float g_lat = (v_mps * v_mps) *
                          tanf(delta_front * 0.01745329252f) / (GM_WHEELBASE_M * 9.81f);
            if (g_lat > 1.0f) g_lat = 1.0f;
            else if (g_lat < -1.0f) g_lat = -1.0f;
            s_gm_lat.step(g_lat, dtf, GM_LAT_HALF_MS);

            // ---- 合成＋投影落圓 ----
            float gx = s_gm_lat.v;
            float gy = -s_gm_lon.v;            // 加速＝向前＝畫面上方
            const float mag = sqrtf(gx * gx + gy * gy);
            if (mag > 1.0f) {
                const float k = 1.0f / mag;
                gx *= k;
                gy *= k;
            }
            const int px = (int)lroundf(gx * (float)GM_RING_PX);
            const int py = (int)lroundf(gy * (float)GM_RING_PX);
            if (px != s_gm_px || py != s_gm_py) {
                s_gm_px = px;
                s_gm_py = py;
                navi_set_pos(s_gm_dot, (lv_coord_t)(gm_home + px), (lv_coord_t)(gm_home + py));
            }
#if HUD_DEBUG_UI
            // 1 Hz 取證：判「球郁唔郁／方向啱唔啱」唔靠眼，靠呢行同 g 值對帳。
            static uint32_t s_gm_log_ms = 0;
            if (s_gm_log_ms == 0 || (uint32_t)(now - s_gm_log_ms) >= 1000u) {
                s_gm_log_ms = now;
                Serial.printf("[GM] glon=%d glat=%d px=%d py=%d steer=%d v=%d dt=%u\n",
                              (int)(s_gm_lon.v * 100.0f), (int)(s_gm_lat.v * 100.0f),
                              px, py, (int)car.steeringAngle, car.speed, (unsigned)dtf);
            }
#endif  // HUD_DEBUG_UI
        }
    }
#endif  // HUD_GMETER

#if HUD_NAV_ANCS
    // ================= §S6 車主簡報（功能三：P 檔卡＋D/N 借膠囊位）=================
    // 順序紅線：本段**必須喺 §S5 媒體段之前**——優先序「簡報 > 黑膠/膠囊 > 車圖」
    //   要落地，S5 嗰段就要食本段本幀算出嘅 `s_brief_card_on`／`s_brief_line_on`。
    // 成本口徑（紅線 2）：
    //   · 12 s 視窗只係整數比較，冇寫入 ⇒ 穩態（冇新報）每幀成本＝零；
    //   · 文字一律 `navi_label_set_text`（讀回比較）⇒ 內容冇變就一個 bit 都唔寫；
    //   · 顯隱一律 bool 快取住邊沿（LVGL 8 `add_flag(HIDDEN)` 冇變更偵測）；
    //   · 280>128 ⇒ 唔准 lv_anim（紅線 2），收起即整卡 HIDDEN，唔准「淡出半成品」。
    // 計時口徑：倒數由 `naviAncsBriefUpdateMs()`（Core 0 落信箱嗰一刻嘅 millis）起算，
    //   UI 唔准自己攞「第一次睺到」嘅時間——跨檔位重入時兩者差好遠，會報舊聞。
    {
        static uint32_t s_brief_seq_last = 0;

        const NaviBrief& br = naviAncsBrief();
        const uint32_t bseq = naviAncsBriefSeq();
        const uint32_t bms  = naviAncsBriefUpdateMs();
        const bool has_brief = (bseq != 0) && (br.weatherHit || br.scheduleHit);
        const bool brief_new = (bseq != s_brief_seq_last);
        if (brief_new) s_brief_seq_last = bseq;

        // 冇「檔位邊沿」旗標：可見性由**視窗＋當前檔位**每次重算 ⇒ P→D 換檔時卡自動
        //   退、單行自動入，唔使第三份狀態（多一份狀態就多一份會漂的可能）。
        const bool alive = has_brief && ((int32_t)(now - (bms + BRIEF_HOLD_MS)) < 0);
        // AP 頂帶活躍 ⇒ 安全提示贏（同 §S5 膠囊一條規）
        const bool brief_ap_on = (s_ap_warning_box != nullptr) &&
                                 !lv_obj_has_flag(s_ap_warning_box, LV_OBJ_FLAG_HIDDEN);
        const bool card_want = alive && (car.gear == 'P');
        const bool line_want = alive && !brief_ap_on &&
                               (car.gear == 'D' || car.gear == 'N');

        // ---- P 檔 280×72 圓心卡 ----
        if (card_want != s_brief_card_on) {
            s_brief_card_on = card_want;
            if (card_want) {
                brief_put_line(s_brief_line1, br.weatherHit ? br.weather : "");
                brief_put_line(s_brief_line2, br.scheduleHit ? br.schedule : "");
                navi_show(s_brief_card);
            } else {
                lv_obj_add_flag(s_brief_card, LV_OBJ_FLAG_HIDDEN);
            }
        } else if (card_want) {
            // 卡喺度、內容又換咗（新報或得返一行）⇒ 只改字，座標一律唔郁。
            brief_put_line(s_brief_line1, br.weatherHit ? br.weather : "");
            brief_put_line(s_brief_line2, br.scheduleHit ? br.schedule : "");
        }

        // ---- D／N 借 §S5 膠囊同一格單行（底＋label 都係共用，唔起第三個物件）----
        if (line_want) {
            // 「天氣 · 行程」併一行的闊度上限係膠囊內文字 154 px：超出去由
            //   `LV_LABEL_LONG_DOT` 截（唔准縮字級、唔准自砌第二條帶）。
            static char join_buf[200];
            join_buf[0] = '\0';
            if (br.weatherHit && br.scheduleHit) {
                snprintf(join_buf, sizeof(join_buf), "%s%s%s",
                         br.weather, BRIEF_JOIN, br.schedule);
            } else if (br.weatherHit) {
                snprintf(join_buf, sizeof(join_buf), "%s", br.weather);
            } else {
                snprintf(join_buf, sizeof(join_buf), "%s", br.schedule);
            }
            navi_label_set_text(s_media_pill_lbl, join_buf);
        }
        if (line_want != s_brief_line_on) {
            s_brief_line_on = line_want;
            if (line_want) navi_show(s_media_pill);
            else lv_obj_add_flag(s_media_pill, LV_OBJ_FLAG_HIDDEN);
        }
#if HUD_DEBUG_UI
        if (brief_new && has_brief) {
            Serial.printf("[BRIEF] seq=%lu age=%lums card=%d line=%d "
                          "weather=\"%s\" schedule=\"%s\"\n",
                          (unsigned long)bseq, (unsigned long)(now - bms),
                          s_brief_card_on, s_brief_line_on,
                          br.weather, br.schedule);
        }
#endif  // HUD_DEBUG_UI
    }

    // ================= §S5 媒體面（功能一：D/N 膠囊＋P 檔黑膠）=================
    // 數據源只有一個＝`naviAmsLast()` 靜態快照（Core 0 的 BLE 回調寫、本段 Core 1 讀）
    //   ⇒ 冇 queue、冇新任務、渲染路徑零阻塞（§143 #7 嗰類根唔准再犯）。
    // 寫入紀律（紅線 2）：
    //   · 文字一律 `navi_label_set_text`（讀回比較）；顯隱一律 bool 快取住邊沿；
    //   · 弧角度＋唱針位置共用**同一個 key**（進度千分比）⇒ 一行資料最多一次
    //     `lv_arc_set_angles` ＋一次 `navi_set_pos`，而 iOS 側本來就係 1 Hz 推 Progress，
    //     冇推就一個 bit 都冇寫。1 Hz 一次 130×130 失效（≈全屏 3.8%）屬既有 TPMS/
    //     胎壓膠囊同級事件成本，唔准升做逐幀（§106 嗰條「動畫繞過 LVGL」只係為
    //     30 fps 彗星帶而設，呢度用唔著）。
    // 讓路（紅線 1）：黑膠**取代**車身剪影（同區 y167..303 互斥，見 :5258 bg_car 段）；
    //   膠囊坐 y356..377，車速墨底 334 ⇒ 几何上本就零重疊，加上 z 序輸畀速度。
    {
        static uint32_t s_pill_seq_last  = 0;
        static char     s_pill_gear_last = '\0';
        static uint32_t s_pill_off_ms    = 0;
        static bool     s_vinyl_paused   = false;

        const NaviMedia& md = naviAmsLast();
        const uint32_t mseq = naviAmsSeq();
        const bool has_media = (mseq != 0) && (md.title[0] != '\0');
        // AP 頂帶活躍 ⇒ 提示贏（§106 立嘅同一條規），呢 5 s 唔准彈歌名
        const bool ap_band_on = (s_ap_warning_box != nullptr) &&
                                !lv_obj_has_flag(s_ap_warning_box, LV_OBJ_FLAG_HIDDEN);
        const bool pill_gear = (car.gear == 'D' || car.gear == 'N');
        const bool gear_edge = (car.gear != s_pill_gear_last);
        if (gear_edge) s_pill_gear_last = car.gear;

        // ---- D／N 一行歌名膠囊：變號先露面，5 s 全收起（拍板④）----
        // §S6 入閘：簡報食同一條帶（優先序 簡報 > 膠囊）⇒ `s_brief_line_on` 喺度
        //   等於「呢個帶已經俾人借走」，本段只准記號數、唔准寫字唔准露面。
        if (pill_gear && has_media && !ap_band_on && !s_brief_line_on &&
            (mseq != s_pill_seq_last || gear_edge)) {
            s_pill_seq_last = mseq;
            navi_label_set_text(s_media_pill_lbl, md.title);
            if (!s_media_pill_on) {
                s_media_pill_on = true;
                navi_show(s_media_pill);
            }
            s_pill_off_ms = now + MEDIA_PILL_HOLD_MS;
        } else if (mseq != s_pill_seq_last) {
            // 變咗號但唔准露面（泊緊車切歌／AP 活躍／簡報借位／冇曲）⇒ 照記號數。
            //   冇呢一行會造出「返到車道先彈出半舊嘅歌」：舊內容唔應該有露面權。
            s_pill_seq_last = mseq;
        }
        const bool pill_expired = (s_pill_off_ms != 0) &&
                                  ((int32_t)(now - s_pill_off_ms) >= 0);
        if (s_media_pill_on &&
            (!pill_gear || !has_media || ap_band_on || s_brief_line_on || pill_expired)) {
            s_media_pill_on = false;
            s_pill_off_ms = 0;
            lv_obj_add_flag(s_media_pill, LV_OBJ_FLAG_HIDDEN);
        }

        // ---- P 檔黑膠：有曲就上盤 ----
        // §S6 入閘：簡報卡（280×72 @ 圓心）同盤（136×136 @ 圓心）食同一個帶 ⇒
        //   卡喺度就先讓位；卡收起（12 s 或換檔）即自動返嚟。
        const bool vinyl_want = (car.gear == 'P') && has_media && !s_brief_card_on;
        if (vinyl_want != s_vinyl_on) {
            s_vinyl_on = vinyl_want;
            if (vinyl_want) {
                vinyl_put_text(md);
                s_vinyl_seq_done = mseq;
                navi_show(s_vinyl_disc);
                navi_show(s_vinyl_arc);
                navi_show(s_vinyl_dot);
                navi_show(s_vinyl_title);
                s_vinyl_prog_done = -1;    // 入場強制重寫一次弧＋針（唔准帶住上程歌嘅進度）
                s_vinyl_paused = false;
            } else {
                lv_obj_add_flag(s_vinyl_disc, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_vinyl_arc, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_vinyl_dot, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_vinyl_title, LV_OBJ_FLAG_HIDDEN);
                lv_obj_add_flag(s_vinyl_artist, LV_OBJ_FLAG_HIDDEN);
            }
        }
        if (s_vinyl_on) {
            // ②泊車切歌：盤冇收過 ⇒ 靠 seq 邊沿換字（見 `vinyl_put_text` 頭註）。
            //   呢條閘同時涵蓋「歌手由冇變有／由有變冇」，唔使另起狀態。
            if (mseq != s_vinyl_seq_done) {
                s_vinyl_seq_done = mseq;
                vinyl_put_text(md);
            }
            // 進度千分比：duration 冇資料（-1）或 elapsed 未到 ⇒ 當 0%，唔准猜。
            int32_t key = -1;
            if (md.durationSec > 0 && md.elapsedSec >= 0) {
                int32_t frac = (int32_t)(((int64_t)md.elapsedSec * 1000) / (int64_t)md.durationSec);
                if (frac > 1000) frac = 1000;
                if (frac < 0) frac = 0;
                key = frac;
            }
            if (key != s_vinyl_prog_done) {
                s_vinyl_prog_done = key;
                const int32_t angle = (key < 0) ? 0 : (int32_t)((key * 360) / 1000);
                lv_arc_set_angles(s_vinyl_arc, 0, (uint16_t)angle);
                // 唱針點跟弧頭：LVGL 8 角度映射（NaviUI.h 充電環段實名記低）
                //   x = cos(a+rot)·r、y = sin(a+rot)·r，螢幕 y 向下 ⇒ 值遞增係順時針。
                const float rad = (float)(VINYL_ROT_DEG + angle) * 0.01745329252f;
                const lv_coord_t dx = (lv_coord_t)(VINYL_DISC_C + lroundf(cosf(rad) * (float)VINYL_NEEDLE_R)
                                                   - VINYL_DOT_SIZE / 2);
                const lv_coord_t dy = (lv_coord_t)(VINYL_DISC_C + lroundf(sinf(rad) * (float)VINYL_NEEDLE_R)
                                                   - VINYL_DOT_SIZE / 2);
                navi_set_pos(s_vinyl_dot, dx, dy);
            }
            // 暫停＝變暗（一次寫，唔係逐幀）：用 status 判，唔靠「有冇新 Progress」猜
            const bool paused = (md.status == 2);
            if (paused != s_vinyl_paused) {
                s_vinyl_paused = paused;
                const lv_opa_t opa = paused ? LV_OPA_40 : LV_OPA_COVER;
                lv_obj_set_style_arc_opa(s_vinyl_arc, opa, LV_PART_INDICATOR);
                lv_obj_set_style_bg_opa(s_vinyl_dot, paused ? LV_OPA_40 : LV_OPA_COVER, 0);
            }
#if HUD_DEBUG_UI
            static uint32_t s_media_log_seq = 0;
            if (has_media && mseq != s_media_log_seq) {
                s_media_log_seq = mseq;
                Serial.printf("[MEDIA] seq=%lu st=%u rate=%u el=%ld du=%ld cut=%d pill=%d vinyl=%d "
                              "title=\"%s\" artist=\"%s\"\n",
                              (unsigned long)mseq, (unsigned)md.status, (unsigned)md.rate,
                              (long)md.elapsedSec, (long)md.durationSec, md.truncated,
                              s_media_pill_on, s_vinyl_on, md.title, md.artist);
            }
#endif  // HUD_DEBUG_UI
        }
    }
#endif  // HUD_NAV_ANCS


    // 此處冇任何文字膠囊：安全警示／AP 狀態全部用視覺承載 ——
    //  AP 分級語義由 s_arc_ap 圓框 ＋ s_ap_warning_box 頂帶 ＋ AEB 紅背景表達，
    //  車門由 6 區紅弧表達，BSM 由紅漸變帶表達。
    //  D/N 檔恒用 uni_270（大字級別統一）。

    navi_show(s_drive_layer);

    // ================= FSD 3D 立體引導線體系 (D / R 檔即時舵角運算)=================
    // 規則：R 檔常駐；D 檔速度 <= 25 km/h 時顯示轉向引導，速度 > 25 km/h 自動隱藏
    // 效能與防撕裂優化：僅在舵角或顯示狀態實質改變時才重繪光毯，靜態停等時零重繪！
    static bool s_last_show_fsd = false;
    static bool s_last_fsd_r = false;
    static int16_t s_last_fsd_angle = 9999;
    // D 檔顯示閘門 15→25 km/h（§94⑤）—— 光毯定位係「泊車／慢速轉向引導」，
    //  用家要求 25 km/h 以下都要有引導線；超過 25 先收（重繪預算照舊由
    //  ±85／幀嘅淡入淡出＋3° 死區＋150 ms 節流守住）。
    //  ±10°→±5° 死區（§94⑤）。**§122 修訂（用家重申口徑）**：顯示閘照舊 **±5°**
    //  （中途曾改 ±3°，實車兩證：①細舵角時段重繪頻率上升 ⇒「光毯好卡」；②±3 邊沿
    //  變成新閃爍界 ⇒「古怪」）。退場 delay 語義按用家原話定案：
    //   「3 秒內在 ±5 範圍內維持顯示，但不是停止——超過 3 秒冇加大轉向角度就隱藏」
    //  ⇒ ① 舵角跨出 ±5°：即時顯示；② 退回 ±5° 內：唔即刻收，俾 FSD_EXIT_HOLD_MS
    //  窗口，**窗口內光毯照跟實時舵角郁（唔凍幀、唔凍色）**；③ 窗口內再跨過 ±5°
    //  （＝「加大轉向角度」）⇒ 倒數取消、無縫續命；④ 3 秒完都冇再跨過 ⇒ 即時隱藏。
    //  只有「D 檔＋速度仍 ≤25」先食 delay——速度跨 25／檔位離開 D ⇒ 即刻硬切唔拖。
    bool fsd_show_raw = (car.gear == 'R') ||
                        (car.gear == 'D' && car.speed <= 25 && abs((int)car.steeringAngle) > 5);
    static const uint32_t FSD_EXIT_HOLD_MS = 3000u;  // §122：±5° 退場窗口（用家：3 秒，唔係 5 秒）
    static bool s_fsd_exit_pending = false;          // 延遲倒數緊
    static uint32_t s_fsd_exit_t0 = 0;
    bool show_fsd;
    if (fsd_show_raw) {
        show_fsd = true;
        s_fsd_exit_pending = false;                  // 又跨出 ±5° ⇒ 取消倒數
    } else if (car.gear == 'D' && car.speed <= 25 && (s_fsd_opa != 0 || s_last_show_fsd)) {
        // 唯一令 show_raw 翻 false 嘅係舵角退返 ±5°（且而家仲顯示緊／上次幀顯示緊）
        if (!s_fsd_exit_pending) { s_fsd_exit_pending = true; s_fsd_exit_t0 = now; }
        show_fsd = ((uint32_t)(now - s_fsd_exit_t0) < FSD_EXIT_HOLD_MS);
        if (!show_fsd) s_fsd_exit_pending = false;   // 倒數完結 ⇒ 真・退場
    } else {
        show_fsd = false;
        s_fsd_exit_pending = false;                  // 轉檔／加速跨 25 ⇒ 即刻收，唔好拖
    }

    // P2:淡入淡出 — 每幀步進 ±85（約 3 幀即達滿； perf：原 ±17/幀 ×15 幀
    //  在光毯條帶單次重繪 67–128ms 的實測下 = 每次跨越 25km/h 連續卡頓 ~1.5s）。
    //  取代原本的硬切 hidden。
    //  必須在顯示狀態變化時就立刻更新幾何，否則漸顯過程中新幾何尚未算好會畫出舊軌跡。
    uint8_t fsd_target = show_fsd ? 255 : 0;
    uint8_t fsd_prev = s_fsd_opa;
    // fade 改按**牆鐘時間**推進（60 ms/步）。
    //  舊寫法每渲染幀步进 ±85，而 TaskDisplay 喺光毯重繪下實際得 ~1.4Hz
    //  ⇒ 淡出尾巴拖成 1–2 秒：跨過 15 km/h 後光毯仲逐幀重繪 95k px 條帶
    //  （使用者目視「17/24/25 km/h 都有問題、1–2 秒後正常」＋ FLUSH_STAT
    //  T+168/245/246  spd 16–17 仍見 80–95k flush，兩者吻合）。
    static uint32_t s_fsd_fade_ts = 0;
    // 淡出改為「即刻歸零」，淡入仍按 60 ms/步。
    //  為什麼要削掉淡出：尾巴期間 `s_fsd_opa != 0` 會同時做兩件壞事 ——
    // ①  tile 快速路徑嘅閘 `want_tile` 要求 `s_fsd_opa == 0`，淡出未完
    //  車速數字就繼續行「label 重繪」而非 tile 路徑；
    // ② 光毯仍然逐幀 invalidate，而佢單次重繪實測 50–130 ms。
    //  同車機對帳延遲嘅窗口正好係「加速跨過 15 km/h」嗰一刻 ⇒ 3 步 ×60 ms
    //  嘅淡出尾巴係可省嘅一段。代價：光毯由淡出變硬切 —— 光毯本體只是
    //  LV_OPA_20/30 薄霧（已量過），消失得乾淨屬可接受取捨。
    if (fsd_target == 0) {
        if (s_fsd_opa != 0) {
            s_fsd_opa = 0;
            s_fsd_fade_ts = now;
        }
    } else if (s_fsd_opa != fsd_target && (now - s_fsd_fade_ts) >= 60) {
        s_fsd_fade_ts = now;
        if (s_fsd_opa < fsd_target) {
            s_fsd_opa = (uint8_t)((s_fsd_opa + 85 > fsd_target) ? fsd_target : s_fsd_opa + 85);
        } else {
            s_fsd_opa = (uint8_t)((s_fsd_opa < 85 || s_fsd_opa - 85 < fsd_target) ? fsd_target : s_fsd_opa - 85);
        }
    }

    if (show_fsd) {
        bool cur_fsd_r = (car.gear == 'R');
        // 幾何重算條件（收緊：死區 1°→2°、並加 100 ms 最短更新間隔）
        // 為什麼要收緊：光毯物件是 **466x466**，`lv_obj_invalidate(s_fsd_carpet)` 等於
        // 讓整個螢幕進入髒矩形；而 draw_cb 會在該區域內做
        //  20 個半透明多邊形填色 + 65 條帶遮罩的線
        // （lv_draw_sw_polygon 內部是 `lv_draw_rect(dsc,poly_coords)` —— 對多邊形的
        //  **包圍盒**做遮罩填色，不是只填內部）。
        // 已實測：一次全螢幕遮罩填色 ≈ 87 ms，而 TaskDisplay 週期只有 16 ms。
        // 原條件 `abs(舵角差)>= 1` 在實車上幾乎每幀成立（舵角感測器抖動 + (int)截斷）
        // ⇒ 每幀一次全螢幕重繪 ⇒ CPU0 IDLE 餓死 ⇒ task_wdt ⇒ 不停重啟。
        // 這是「未接車時驗不到」的路徑：P 檔永遠不顯示光毯。
        // 舵角量化 5° 級距——
        //  只有**跨級**先重繪。根因：
        //  [FLUSH_STAT] full=0 但光毯單次 flush px_max 137–160k（≈70% 屏）、
        //  t_max 126 ms；舊「死區 2°」喺實車每秒舵角郁 2°+ 嘅情況下恆真
        //  ⇒ 每秒一次 126 ms 重繪 ⇒ fps 中位 1.0 ⇒ 使用者見到嘅「欄」狀撕裂。
        //  量化另有第二重收益：單步位移細（聯集條帶狲 ⇒ flush 面積約半）。
        // 與 教訓相容：s_last_fsd_angle 而家儲存**量化後**角度（sentinel 9999 保留）。
        const float FSD_ANGLE_DEADBAND_DEG = (float)hudCfg().fsd_deadband_cdeg * 0.1f;  // §108 Step 3：3°→1.5° 噪音閘（解鎖 22 fps 後跟手度提升）；§124：0.1°/tic 食 NVS `fsd_dead`，預設 15 ⇒ 1.5°
        // perf：100ms→300ms——光毯條帶一次重繪實測 50–130ms（面板頻寬上限），
        //  10Hz 舵角重繪會把整個顯示任務塞滿（等速 D 檔 fps 掉到 0.5）。
        //  3Hz 對引導線視覺仍連續。
        // （BASE/MAX 已升檔層，見本檔開頭  段）
        // 重繪節拍自適應 —— 渲染鏈有壓力即退避、無壓力先還原。
        // 壓力訊號用「NaviUI::update 之間嘅間隔」而唔係 flush 計數：主迴圈係
        //  vTaskDelayUntil(16 ms)，所以間隔 >16 ms 只可能是本迭代自己食咗時間
        //  ⇒ 間隔 ≥120 ms 就係「上一幀畀光毯重繪塞死」嘅直接證據。
        //  退避：×2（300→600→1200 封頂）；還原：連續 32 幀間隔 ≤40 ms 先 ÷2
        //  （≈0.5 s 確認無壓力，避免喺臨界點 300↔600 來回震盪）。
        // 呢度唔假設「少重繪 = 一定快」：退避只是用光毯更新頻率換車速數字嘅
        //  排隊時間，屬⑦實車驗證要同時睇 [FLUSH_STAT] t_max 與落後量先可以收口。
        static uint32_t s_fsd_frame_prev_ms = 0;
        static uint8_t  s_fsd_calm_frames = 0;
        static uint8_t  s_fsd_defer_runs = 0;
        // s_fsd_min_update_ms 已升做檔層靜態（量測面要讀），節拍邏輯見下面
        uint32_t fsd_frame_gap_ms = now - s_fsd_frame_prev_ms;
        const bool fsd_fresh_entry = (s_fsd_frame_prev_ms == 0) || !s_last_show_fsd;
        s_fsd_frame_prev_ms = now;
        if (fsd_fresh_entry) {
            // 新進入光毯 ⇒ 舊間隔屬於「上一段顯示／熄屏復出」，同本段無關；
            //  樣本同退避狀態一齊清返基數。舊寫法只清樣本、唔清狀態 ⇒ b244 枱架實測
            //  高車速段（光毯根本唔喺度）cad 升去 600 並一直帶落下次低車速。
            s_fsd_min_update_ms = FSD_MIN_UPDATE_MS_BASE;
            s_fsd_calm_frames = 0;
            s_fsd_defer_runs = 0;
        } else if (fsd_frame_gap_ms >= FSD_BACKOFF_GAP_MS) {
            // 舊寫法 `if (gap > 500)gap = 0` 把「最塞死嘅幀」當雜訊抹走
            //  ⇒ 越慢越唔退避。
            //  而家 >500 照計，而且一次退兩級：嗰啲幀唔係「稍為慢」，係渲染鏈塞死。
            // 退避門檻 120→300（起改名 FSD_BACKOFF_GAP_MS，值不變）。
            //  舊門檻 120 低於
            // 光毯幾何幀**本身嘅地板成本**（面板頻寬：本幀 lv_timer_handler 143/227 ms
            // ⇒ update 間隔實測 ~245 ms），所以「畫緊光毯」被誤判成「渲染鏈塞死」：每次
            //  光毯重繪都 ×2，還原又要連續 32 幀 <門檻（光毯幀自己就 >= 門檻）⇒ 返唔到嚟，
            //  cad 釘死喺 600/1200 ⇒ 低車速畫面每 0.6–1.2 s 先更新一次，睇落似半秒滯後。
            // 門檻改 300：正常光毯幀（~245 ms）唔再退避、cad 留喺節拍基數（：150）；
            //  只有真·塞死（超過 300 ms 預算，例如掃描／CDC 風暴 >500）先退避，安全閥保留。
            // 呢個 300 同「節拍基數」已經分家（基數 150）。改基數唔可以順手
            // 改呢個門檻——門檻一低於光毯幾何幀自身地板成本，嘅釘死循環就會重現。
            if (s_fsd_min_update_ms < FSD_MIN_UPDATE_MS_MAX) {
                s_fsd_min_update_ms *= (fsd_frame_gap_ms > 500) ? 4 : 2;
                if (s_fsd_min_update_ms > FSD_MIN_UPDATE_MS_MAX) s_fsd_min_update_ms = FSD_MIN_UPDATE_MS_MAX;
            }
            s_fsd_calm_frames = 0;
        } else if (++s_fsd_calm_frames >= 8) {
            // ／：「calm」= 冇喺上面嗰條 `>= FSD_BACKOFF_GAP_MS(300)` 退避分支
            //  入面，即間隔 < 300 ms（正常光毯幀 ~245 ms 都算 calm）。
            // §123C：32→8 幀快速恢復。baseline 實證枱架 c=45 全程冇退避
            //  （gap 175–205 ms < 300 門檻），但實車斷續扭舵（泊車）時 32 幀
            //  ≈ 6 s 先還原一級 ⇒ cad 一度升上去就長時間食住。8 幀 ≈1.6 s：
            //  仍比退避（單幀即 ×2/×4）慢得多 ⇒ 唔會 300↔門檻来回震盪；
            //  BACKOFF_GAP=300 唔郁（紅線：門檻唔准低於光毯幾何幀地板成本）。
            // （舊注：<40 ms 永遠成立唔到 ⇒ cad 永久釘死 600/1200； 把退避門檻抬到 300
            // 之後，光毯幀自己唔再觸發退避，cad 自然落返去  嘅基數 150。）
            s_fsd_calm_frames = 0;
            if (s_fsd_min_update_ms > FSD_MIN_UPDATE_MS_BASE) s_fsd_min_update_ms /= 2;
        }
        const uint32_t FSD_MIN_UPDATE_MS = s_fsd_min_update_ms;
        int raw_angle = (int)car.steeringAngle;
        // §132：插值目標空間同幾何空間必須同寬 ⇒ clamp 要喺**插值之前**，唔係只喺
        //  updateFsdGeometry 內（否則超程嘅 anim 余量會令回舵頭 1–2 幀冇幾何變化）。
        //  §138：呢個 clamp 由 260 改做 `FSD_STEER_CEIL_DEG`（360），同 updateFsdGeometry
        //  嗰兩行**同值**（呢度改咗唔改嗰度＝兩邊空間唔同寬，死區由幾何側搬返去回舵側）。
        //  ⚠ 只收本處目標，唔准收 `car.steeringAngle` 本身：§122 顯示閘（|舵角|>5）
        //  同其佢消費者仍然食原始值（見上面 fsd_show_raw 嗰行），刻度口徑唔歸本單管。
        //  §132③ 查過同 §130 追趕步長 `max(5°, |Δ|×0.65)` 有冇衝突：**冇，唔使再調增益**
        //  （§138 冇改斜率 ⇒ 5° 一步喺 mid 處仍然行 1.1–1.35 px、遠端 4.3–4.8 px；
        //   尾段 260..360 每 5° 行 0.77 px ⇒ 薄過 mid 但唔係死區，實測判詞見 README §2）。
        if (raw_angle >  (int)FSD_STEER_CEIL_DEG) raw_angle =  (int)FSD_STEER_CEIL_DEG;
        if (raw_angle < -(int)FSD_STEER_CEIL_DEG) raw_angle = -(int)FSD_STEER_CEIL_DEG;
        // →  收口：
        // 嘅方向啱（廢 10° 量化、改插值跟手），但死區收到 1° 係**代價被低估**：
        // 早已取證「實車舵角感測器抖動 + (int)截斷 ⇒ `abs(差)>= 1` 幾乎每幀成立」。
        //  1° 死區等於**用 3° 級距換咗返嚟**：R 檔就算揸住方向盘唔郁，光毯都每拍重繪一次，
        // 而每拍都得 143–227 ms⇒ 成個畫面被光毯霸住 ⇒ 「倒車好卡」。
        //  修法係**將死區当噪音閘用**，唔係当級距用：
        //  · 死區 3° > 實車抖動帶 ⇒ 直線倒車／停等 ⇒ `angle_moved` 恆假 ⇒ 零重繪，
        // 「靜態停等零重繪」契約恢復（幀距回到光毯靜態 60–85 ms）。
        //  · 真轉向唔會唔跟：`fsd_delta` 係同**插值角**比較，唔係同上一筆原始值比較，
        //  所以 1°/幀嘅慢轉會累積，跨 3° 就畫 ⇒ 最多延遲一拍。
        //  · `|Δ|<=4°` 一次到位（snap）⇒ 唔會留低永久幾何偏差（舊寫法 step 下限 3°
        //  配上 1° 死區，會永久差住 1–2°）。（§123B：snap 門檻 4°→6°、大舵加增益，見下面 step）
        // 已將節拍基數 300→150，真轉向段每幀都畫得起；呢度唔使再靠死區削頻。
        // 唔准改返「每幀都無條件重算幾何」：嘅 `vTaskDelay(1)` 已保證 IDLE 餵狗
        //  窗口（task_wdt 唔係呢度嘅風險），但 143–227 ms/幀係實打實嘅渲染預算，
        //  得唔到免費嘅流暢——流暢度只喺「唔郁嗰段真正唔畫」攞返嚟。
        static float s_fsd_anim_angle = 0.0f;
        static bool  s_fsd_anim_valid = false;
        if (!s_fsd_anim_valid || fsd_fresh_entry) {
            s_fsd_anim_angle = (float)raw_angle;   // 新進入：直接對齊，由零開始追
            s_fsd_anim_valid = true;
        }
        const float fsd_delta = (float)raw_angle - s_fsd_anim_angle;
        const bool angle_moved = (fabsf(fsd_delta) >= FSD_ANGLE_DEADBAND_DEG);
        bool rate_ok = (now - s_fsd_last_upd_ms >= FSD_MIN_UPDATE_MS);
        // 車速數字優先於光毯幾何（延遲優化②嘅主修）：
        //  b244-renderdiag 枱架取證（舵角掃描＝低速泊位載荷，17.9 幀/秒注入）：
        //  · 光毯幾何變更幀 lv_timer_handler = 143 / 227 ms
        //  · 光毯靜態幀  = 60–85 ms；無光毯（>15 km/h）= 53 ms
        //  數字等嘅係「佢排緊嘅嗰一次重繪」⇒ 兩個喺同一幀一齊做就要等 227 ms。
        //  做法：本幀數字真有變 且 上一幀已塞死(≥120 ms)⇒ 光毯幾何**讓一幀**，
        //  數字企用 60–85 ms 嘅細幀上屏。光毯唔係唔做：下一幀 anim 仍然未追上
        //  s_last_fsd_angle ⇒ 自然補數，無狀態洩漏。
        // 一定要夾 `s_fsd_defer_runs < 1`：真車 17.9 幀/秒下數字可以**每幀**都變，
        //  冇上限就會活鎖（光毯永遠唔更新）。最長讓一幀 ⇒ 光毯最慢半頻，屬可接受代價。
        int eff_speed_75j = car.unitIsMph ? (int)roundf(car.speed * 0.621371f) : car.speed;
        bool digit_will_move = (car.gear == 'D') && !car.isHold
                               && (eff_speed_75j != s_speed_roll.shown());
        // §123D：大舵角豁免讓幀——泊車減速時數字幾乎每幀都郁、而幀距恒 ≥120 ms，
        //  舊规则會穩定形成「畫一幀光毯、讓一幀」⇒ 有效光毯幀率腰斩。
        //  |Δ|>15° 代表司機正快速打舵（跟手度呢一刻比車速數字早一幀重要），
        //  直接豁免；細舵角照舊讓，數字優先嘅原始契约唔拆。
        bool defer_fsd = !fsd_fresh_entry && digit_will_move
                         && (fsd_frame_gap_ms >= 120) && (s_fsd_defer_runs < 1)
                         && (fabsf(fsd_delta) <= 15.0f);
        if (defer_fsd) s_fsd_defer_runs++; else s_fsd_defer_runs = 0;
        if (!s_last_show_fsd || cur_fsd_r != s_last_fsd_r || (angle_moved && rate_ok && !defer_fsd)) {
            s_last_fsd_r = cur_fsd_r;
            // 本拍行幾何 ⇒ 插值推进一步（未行重繪時 anim 唔郁，避免無效累積）
            // §130（用家直令，取代 §123B 三段增益 0.6/0.8）：清場實測物理幀率
            //  ~1–1.5 fps（瓶頸＝全寬 push，見 §129 判詞）⇒ 舊 0.8 增益下 40° 急舵
            //  要 2–3 幀 ≈1.5–3 s 先收，即「一格一格」嘅大階梯來源。新口徑：
            //  · 死區（噪音閘 `FSD_ANGLE_DEADBAND_DEG`，默認 1.5°）照守——唔郁唔畫；
            //  · |Δ|≤6° 一步 snap 到位（細舵零殘差，跨噪音帶即刻跟）；
            //  · |Δ|>6°：step = max(5°, |Δ|×0.65) 高增益追趕——60° 大舵 3 幀收
            //    （60→21→6.8→snap），下限 5° 保證最細一步都睇得到郁。
            //  方向／snap 語義／anim 對「插值角」比較（唔係對上一筆原始值）全部唔郁。
            float abs_d = fabsf(fsd_delta);
            float step = (abs_d <= 6.0f) ? abs_d
                                         : fmaxf(5.0f, abs_d * 0.65f);
            s_fsd_anim_angle += (fsd_delta >= 0.0f ? step : -step);
            s_last_fsd_angle = (int16_t)(s_fsd_anim_angle >= 0.0f
                                             ? s_fsd_anim_angle + 0.5f
                                             : s_fsd_anim_angle - 0.5f);
            s_fsd_is_r = cur_fsd_r;
            s_fsd_last_upd_ms = now;
            updateFsdGeometry(s_fsd_anim_angle, s_fsd_is_r);   // 幾何跟插值角，唔跟量化級距
            s_fsd_geom_dirty = true;
        }
#if HUD_FSD_GATE_PROBE
        // §134 取證手（純量測，唔准改任何決策）：每 2 s 一行 `[S134G]`，把「光毯申請重繪」
        //   呢條鏈上三個嫌疑閘一次攤開，唔再靠推理。
        // 緣起（2026-10-13 枱架）：default 一幀 145 ms（`refr` 113 ms＝blit 46＋copy 40＋push 27），
        //   `-sd` 收走 copy ⇒ 幀距 101 ms、`refr` 93 ms，**但 `[FSD86] cb` 得 1–2/s、fps 0.9–1.5**。
        //   即单幁成本已经不是瓶颈，瓶颈变成「有冇嘢递交俾 LVGL 畫」⇒ 要分得出：
        //     `rmove=` 死區擋（|delta| < 死區，含 §132 clamp 之後嘅平台段）
        //     `rcad=`  節拍擋（now - last < cad；cad 係退避後嘅實際值，唔係基數）
        //     `rdefer=` 讓車速數字擋（§123B）
        //   `clamp=` 係 §132 收口後實際進入插值嘅目標角 ⇒ 直接睇到 260 平台段有冇食咗幾多幀。
        //   `last_age=` 0 表示本幀啱啱行過幾何（gate 開咗）。
        {
            static uint32_t s_gp_t0 = 0, s_gp_upd = 0, s_gp_gate = 0, s_gp_rmove = 0;
            static uint32_t s_gp_rcad = 0, s_gp_rdefer = 0;
            const bool gp_pass = (angle_moved && rate_ok && !defer_fsd);
            s_gp_upd++;
            if (gp_pass) s_gp_gate++;
            else if (!angle_moved) s_gp_rmove++;
            else if (!rate_ok) s_gp_rcad++;
            else s_gp_rdefer++;
            if (now - s_gp_t0 >= 2000u) {
                s_gp_t0 = now;
                Serial.printf("[S134G] upd=%u gate=%u rmove=%u rcad=%u rdefer=%u "
                              "cad=%u gap=%u last_age=%u | raw=%d clamp=%d anim=%d db=%d opa=%u defer=%d digit=%d\n",
                              (unsigned)s_gp_upd, (unsigned)s_gp_gate,
                              (unsigned)s_gp_rmove, (unsigned)s_gp_rcad, (unsigned)s_gp_rdefer,
                              (unsigned)s_fsd_min_update_ms, (unsigned)fsd_frame_gap_ms,
                              (unsigned)(now - s_fsd_last_upd_ms),
                              (int)car.steeringAngle, (int)raw_angle,
                              (int)(s_fsd_anim_angle * 10.0f),   // ×10 ⇒ 一位小數，唔靠 %f
                              (int)(FSD_ANGLE_DEADBAND_DEG * 10.0f),
                              (unsigned)s_fsd_opa, (int)defer_fsd, (int)digit_will_move);
                s_gp_upd = s_gp_gate = s_gp_rmove = s_gp_rcad = s_gp_rdefer = 0;
            }
        }
#endif
        s_last_show_fsd = true;
        // 隱藏旗標交由透明度收尾統一處理；此處只要確保顯示中不被 hidden
        navi_show(s_fsd_carpet);
    } else {
        s_last_show_fsd = false;
    }

    // 光毯重繪：透明度或幾何任一有實質變化才 invalidate
    //  （靜態停等時 s_fsd_opa 穩定且舵角不變 → 零重繪，維持原效能契約）
    if (s_fsd_opa != fsd_prev || s_fsd_geom_dirty) {
        s_fsd_geom_dirty = false;
        if (s_fsd_opa == 0) {
            // 完全淡出後才隱藏，避免殘影
            lv_obj_add_flag(s_fsd_carpet, LV_OBJ_FLAG_HIDDEN);
            // §140b（用家 R 檔相片「光毯右邊生多左個殘影」）：舊寫法只把 `s_fsd_dirty_prev`
            //   清做空矩形就收工，**canvas 入面嗰一條帶冇人抹走** ⇒ 佢永遠留喺 651 KB 緩衝。
            //   下次進入時清零面積＝新幾何 bbox ∪ prev（已空）⇒ 舊條帶喺清零範圍之外，
            //   照樣複合上屏，睇落就係第二條完整光毯（自帶標尺同箭嘴，因為佢就係上一段
            //   畫嘅嘢）。`[INVCHK] ghost=0` 睇唔到呢件事係結構性必然：驗證器 A／B 兩份
            //   都從同一個 canvas 複合，canvas 內部嘅舊像素喺佢眼中等價於真相。
            //   呢度係唯一嘅「收毯」收口點（淡出已改即刻歸零 ⇒ 每次顯示會話行一次），
            //   所以清就喺呢度清：物件已 HIDDEN ⇒ 唔使再 invalidate（full_refresh 照複合背景）。
            //   成本＝每次收毯一次 651 KB PSRAM memset（~1–3 ms），唔涉及任何圖元繪製改動。
            if (s_fsd_cbuf) memset(s_fsd_cbuf, 0, FSD_CV_BYTES);
            s_fsd_dirty_prev.x1 = 0; s_fsd_dirty_prev.y1 = 0;
            s_fsd_dirty_prev.x2 = -1; s_fsd_dirty_prev.y2 = -1;
        } else {
            navi_invalidate_fsd_carpet();
        }
    }

    // 背景車身圖——只喺 P 檔出現（充電子視圖本身就住喺 `gear=='P'` 分支入面，
    //  所以一條條件已經覆蓋 P 檔 及 充電介面）。D／R／N 一律熄咗佢：
    //  光毯／巨型車速／胎壓膠囊都係前景，背景留黑先有對比。
    // 295×225 物件 ⇒ 一次展現＝一次全幀推送（HUD_FULL_REFRESH=1），故用 bool
    // 快取，只喺檔位邊沿寫一次；唔准每幀 clear/add flag（／ 同一條紅線）。
    {
#if HUD_NAV_ANCS
        // §S5 拍板④「P 黑膠替車圖」＋§S6「簡報 > 黑膠 > 車圖」：黑膠同車身剪影**食同一個帶**
        //   （y167..303）⇒ 有曲就上盤、車圖讓位；簡報卡（圓心 280×72）再蓋過盤，三者同帶
        //   永唔重疊。本段必須喺媒體段之後（s_vinyl_on／s_brief_card_on 係嗰段本幀算出嘅
        //   值）；無 ANCS 環境時兩個旗標恆 false ⇒ 逐位等舊行為。
        const bool bg_car_on = (car.gear == 'P') && !s_vinyl_on && !s_brief_card_on;
#else
        const bool bg_car_on = (car.gear == 'P');
#endif
        if (bg_car_on != s_bg_car_on) {
            s_bg_car_on = bg_car_on;
            if (bg_car_on) navi_show(s_bg_car_img);
            else lv_obj_add_flag(s_bg_car_img, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // ================= 檔位主視圖邏輯 (P:統一版面,D:車速,R:倒車車速,N:N字)=================
    if (car.gear == 'P') {
        lv_obj_add_flag(s_speed_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_heading_box, LV_OBJ_FLAG_HIDDEN);

        // P（未充電）同 P 充電共用充電版面——未充電只是少了流水動畫、
        //  唔顯示充電狀態字／「+」前綴。開機從未收到資料先會見到 Loading 層。
        lv_obj_add_flag(s_r_reverse_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);

        // P（未充電）同 P 充電共用充電版面——未充電只是少了流水動畫、
        //  唔顯示充電狀態字／「+」前綴。開機從未收到資料先會見到 Loading 層。
        static bool s_has_ever_linked = false;
        if (car.isLinked || car.batterySoc > 0) s_has_ever_linked = true;
        const bool p_main_view = s_has_ever_linked || charge_view_active(car);
        const bool charging_view = charge_view_active(car);

        if (p_main_view) {
            lv_obj_add_flag(s_p_loading_box, LV_OBJ_FLAG_HIDDEN);
            navi_show(s_p_charging_box);

            // ---- Hero：閃電＋SOC＋%（§121 次序）----
            char val_buf[16];
            snprintf(val_buf, sizeof(val_buf), "%d", car.batterySoc);
            const lv_font_t* soc_font = &lv_font_uni_80;
            navi_set_text_font(s_charge_val_label, soc_font);
            navi_label_set_text(s_charge_val_label, val_buf);
            // 「閃電＋數字＋%」成組中心化（§121 用家指令：閃電改放數字**前面**、
            //  加回比數字細嘅「%」）。⚠ 兩處都會令「睇落嘅縫」比個數大，要逐個扣返：
            //   ① `lv_txt_get_width` 返嘅係 **advance**（含右側 side bearing）⇒ 用最後一個
            //      字嘅**墨跡右緣**（`offset_x + box_w`）錨定；
            //   ② `lv_icon_lightning_64`（64×64）嘅閃電墨跡 **§102 重生成後實量 x=13..50**
            //      （左右各 13 px 全透明邊；舊版 15..48 係 premultiplied 缺席時嘅 LANCZOS
            //      halo 令外緣 alpha 過早衰減所致。tools/png_to_argb8888.py 現已走
            //      premultiply→LANCZOS→unpremultiply，花屏根因見 §102 commit note。）
            // 中心化用「墨跡對墨跡」嘅總寬，先至真係食到 icon_gap。
            lv_coord_t w_val = lv_txt_get_width(val_buf, strlen(val_buf), soc_font, 0, LV_TEXT_FLAG_NONE);
            const lv_coord_t icon_w = 64;
            const lv_coord_t icon_pad_x = 13;   // §102 premultiplied 素材墨跡左右透明邊
            const lv_coord_t icon_gap = 2;      // 8 → 2（且改食墨跡，唔食 advance）
            const lv_coord_t icon_ink_w = icon_w - 2 * icon_pad_x;  // 38（墨跡闊）
            const lv_coord_t pct_gap = 2;       // §121 數字墨跡右緣 →「%」
            lv_coord_t ink_right = w_val;       // 攞唔到字形 ⇒ 退回 advance（唔准算出負 gap）
            lv_font_glyph_dsc_t gd;
            if (lv_font_get_glyph_dsc(soc_font, &gd, (uint32_t)val_buf[strlen(val_buf) - 1], 0)) {
                const lv_coord_t last_adv = (lv_coord_t)(gd.adv_w >> 4);
                ink_right = w_val - last_adv + gd.ofs_x + (lv_coord_t)gd.box_w;
                if (ink_right <= 0 || ink_right > w_val + 8) ink_right = w_val;
            }
            const lv_coord_t pct_w = lv_txt_get_width("%", 1, &lv_font_montserrat_28, 0,
                                                      LV_TEXT_FLAG_NONE);
            // §116④b 用家指令：未插槍（`!isChargingNow && chargeStatusCode==0`）⇒
            //   64×64 閃電圖標冇意義（佢講緊「入緊電」），收埋並用「數字＋%」嘅墨跡
            //   寬重新置中；插槍即復原。位置／顯隱照舊經讀回比較閘門。
            const bool gun_plugged = !(car.chargeStatusCode == 0u && !car.isChargingNow);
            const lv_coord_t group_w = (gun_plugged ? icon_ink_w + icon_gap : 0)
                                       + ink_right + pct_gap + pct_w;
            lv_coord_t start_x = (466 - group_w) / 2;
            lv_coord_t x_num = start_x + (gun_plugged ? icon_ink_w + icon_gap : 0);
            lv_coord_t y_num = CHG_Y_SOC;
            navi_set_pos(s_charge_val_label, x_num, y_num);
            if (gun_plugged) {
                // 閃電改喺數字**前面**：要錨嘅係墨跡**右緣**（= object_x + (64−13)），
                //   令佢 = 數字位 − icon_gap ⇒ object_x = x_num − gap − (icon_w − icon_pad_x)。
                //   ⚠ 唔可以鏡像右擺時嘅「− icon_pad_x」（嗰邊錨墨跡左緣）——用 13 會令
                //   成幅 64 圖壓入數字 35+ px（§121 首版重疊教訓）。
                navi_set_pos(s_charge_lightning,
                             x_num - icon_gap - (icon_w - icon_pad_x), y_num);
                navi_show(s_charge_lightning);
            } else {
                lv_obj_add_flag(s_charge_lightning, LV_OBJ_FLAG_HIDDEN);
            }
            // 「%」基線對齊數字：label 原點→基線 = line_height − base_line
            //   （uni_80：59−1=58；montserrat_28：30−5=25 ⇒ 同 y 會移低 33 px）。
            navi_set_pos(s_charge_pct_label, x_num + ink_right + pct_gap,
                         y_num + (lv_font_uni_80.line_height - lv_font_uni_80.base_line)
                               - (lv_font_montserrat_28.line_height - lv_font_montserrat_28.base_line));

            // 「緊喺入電」用 `actively_charging` 而唔係 `isChargingNow`：後者
            //  COMPLETE(4)／STOPPED(5)都照樣 true，狀態字話「完成／停止」時動畫就要企住。
            // （6 粒流水點已取消：漸變環本身承担動態，格網解耦後環上已有連續滑行。）
            const bool actively_charging = car.isChargingNow && !car.chargeComplete &&
                                           (car.chargeStatusCode != 5u);

            // §110① 用家指令：充電百分比文字**恆白**——取消 §106 前低電量跳色
            //  （白／琥珀／紅）；分級語意由環色單獨承載。建立時已係白（2607 行
            //  lv_color_white），全檔冇其他地方改佢，呢度唔使再 set。

            // ---- 充電環 §106：40° 彗星帶連續掃圈＋直寫只推變化像素 ----
            //  頭基準 3 s 掃一圈（§111② 功率越大越快，4× 封頂）、無限循環（冇 GAP）；帶長 40°（§110④）、頭後即全軌跡 ⇒「掃過
            //  清走」。§105 冇取模嘅掃程（0→540°）掃過 12 點鐘 seam 就熄火剝落——
            //  用家實見嘅「去咗 180° 就停、之後全黑淨返環」係呢個 bug，唔係設計。
            //  動畫幀繞過 LVGL（full_refresh 下任何弄污＝整屏重組 217k px canvas
            //  混色 ⇒ §104 實測得 5.5–8.1 fps）：像素寫 s_ring_buf（真相源）＋
            //  鏡入「已推上屏」嘅全屏 draw buffer，再一筆推本幀變化像素嘅 bbox
            //  rect（20° 帶對角 ≤~100px ⇒ 推靚唔超過 1 ms，60fps 先至有可能）。
            //  ⚠ §122：外環帶弧唔再一票退回 canvas——**實色弧**（車門 6 區／BSM／
            //    轉向／大燈，opa=COVER）逐像素遮蔽：佢哋嘅角度×徑向內環像素唔准直寫，
            //    提示照贏、其餘角度環繼續 60 fps。只有硬閘（半透明煞車環／AP 頂帶盒／
            //    s_arc_ap）先退回 canvas 弄污路徑。
            //  降級路徑（PSRAM 攞唔起 buffer）：改寫 s_arc_charging 實色 INDICATOR 角度。
            {
                int soc_ring = car.batterySoc < 0 ? 0 : (car.batterySoc > 100 ? 100 : car.batterySoc);
                const uint16_t total_q4 = (uint16_t)((uint32_t)soc_ring * 4u * 360u / 100u); // 0..1440
                const bool comet = actively_charging && s_ring_px && s_charge_ring_cv;
                s_ring_animating = comet;
                // §106b：direct 模式＝環完全由直寫路徑＋flush 時 composite 負責，
                //   canvas 由 LVGL 摘走 ⇒ 整屏重組唔再 blit 217k px canvas 混色
                //   （實測每次要 ~116 ms，即係每秒 2 次「環跳 14°」嘅元兇）。
                // §122：遮蔽表要喺每次直寫評估前重建（弧opa／角度本幀可能已變，
                //   apply_indicator 喺上面跑完先至到呢度 ⇒ 同幀一致）。
                bool ring_hard = true;
                if (comet && s_ring_direct) ring_hard = ring_occ_rebuild();
                const bool direct_now = comet && s_ring_direct && !ring_hard;
                if (direct_now != s_ring_cv_direct) {
                    s_ring_cv_direct = direct_now;
                    if (direct_now) {
                        lv_obj_add_flag(s_charge_ring_cv, LV_OBJ_FLAG_HIDDEN);
                    } else {
                        lv_obj_clear_flag(s_charge_ring_cv, LV_OBJ_FLAG_HIDDEN);
                        lv_obj_invalidate(s_charge_ring_cv);  // 交還畀 LVGL：即刻重畫返環
                    }
                }
#if HUD_DEBUG_UI   // §105 臨時探針：comet 邊個條件假（狀態變更時才印，唔洗量 fps）
                {
                    static uint32_t dbg_last = 0xFFFFFFFFu;
                    const bool fb_ok = (s_ring_direct != nullptr && s_ring_direct->fb != nullptr
                                        && s_ring_direct->fb() != nullptr);
                    int culprit = -9;
                    const bool arcs_vis = ring_band_arc_visible(&culprit);
                    const lv_obj_t* cub = (culprit >= 0 && (uint32_t)culprit < s_band_box_n)
                                          ? s_band_box_pool[culprit] : nullptr;
                    const uint32_t dbg_bits = (uint32_t)actively_charging
                        | ((uint32_t)(s_ring_buf != nullptr) << 1)
                        | ((uint32_t)(s_ring_px != nullptr) << 2)
                        | ((uint32_t)(s_charge_ring_cv != nullptr) << 3)
                        | ((uint32_t)(s_ring_direct != nullptr) << 4)
                        | ((uint32_t)arcs_vis << 5)
                        | ((uint32_t)fb_ok << 6)
                        | ((uint32_t)(culprit + 3) << 8);
                    if (dbg_bits != dbg_last) {
                        dbg_last = dbg_bits;
                        Serial.printf("[RINGDBG] avl=%d buf=%d px=%d cv=%d dir=%d arcsVis=%d"
                                      " culprit=%d(%d,%d %dx%d) fb=%d"
                                      " | isChg=%d comp=%d code=%u\n",
                                      (int)actively_charging, (int)(s_ring_buf != nullptr),
                                      (int)(s_ring_px != nullptr), (int)(s_charge_ring_cv != nullptr),
                                      (int)(s_ring_direct != nullptr), (int)arcs_vis,
                                      culprit,
                                      cub ? (int)lv_obj_get_x(cub) : -1,
                                      cub ? (int)lv_obj_get_y(cub) : -1,
                                      cub ? (int)lv_obj_get_width(cub) : -1,
                                      cub ? (int)lv_obj_get_height(cub) : -1,
                                      (int)fb_ok, (int)car.isChargingNow, (int)car.chargeComplete,
                                      (unsigned)car.chargeStatusCode);
                    }
                }
#endif
                uint16_t head_q4 = 0u;
                if (comet) {
                    // §106：連續循環，頭位 = 360°×4；帶靠 repaint 嘅 mod dist 跟頭，
                    //  掃過嘅位置自然還軌跡 ⇒ 冇 GAP、冇停頓。
                    // §111② 功率越大掃越快：**相位累積**（取代 now%SWEEP——週期一變
                    //   modulo 就跳相）。倍率 f = 1 + kW/10（9.6 kW ⇒ ~2×、750 ms/圈封頂 4×）。
                    static float    s_ring_phase_deg = 0.0f;   // 0..360
                    static uint32_t s_ring_phase_ms  = 0u;
                    if (!s_charge_ring_anim) {                 // 靜態→動畫：由 12 點鐘重新起掃
                        s_ring_phase_deg = 0.0f;
                        s_ring_phase_ms  = now;
                    }
                    uint32_t dt = now - s_ring_phase_ms;
                    s_ring_phase_ms = now;
                    if (dt > 250u) dt = 250u;                  // 長復組/停頓鉗位，唔跨圈跳
                    float f = 1.0f + car.chargingPowerKw * 0.1f;
                    if (f > 4.0f) f = 4.0f;
                    const float sweep_ms = (float)CHARGE_RING_SWEEP_MS / f;
                    s_ring_phase_deg += 360.0f * (float)dt / sweep_ms;
                    while (s_ring_phase_deg >= 360.0f) s_ring_phase_deg -= 360.0f;
                    head_q4 = (uint16_t)(s_ring_phase_deg * 4.0f);
                    if (head_q4 >= 1440u) head_q4 = 1439u;
                }
                const bool state_changed = (soc_ring != s_charge_ring_soc
                                            || comet != s_charge_ring_anim
                                            || head_q4 != s_charge_ring_head_q4);
#if HUD_DEBUG_UI   // §106 臨時探針：head 前進步（q4，(−720,720]）；負數＝時間倒帶
                const uint16_t rg_prev = (s_charge_ring_head_q4 < 1440u)
                                         ? s_charge_ring_head_q4 : head_q4;
                int rg_dh_q4 = (int)head_q4 - (int)rg_prev;
                if (rg_dh_q4 < -720) rg_dh_q4 += 1440; else if (rg_dh_q4 > 720) rg_dh_q4 -= 1440;
#endif
                if (state_changed) {
                    s_charge_ring_soc     = soc_ring;
                    s_charge_ring_anim    = comet;
                    s_charge_ring_head_q4 = head_q4;
                    if (s_charge_ring_cv) {
                        uint16_t* fb = nullptr;
                        int bbox[4] = { 466, 466, -1, -1 };
                        if (direct_now) {
                            fb = s_ring_direct->fb();
                        }
#if HUD_DEBUG_UI
                        s_rg_probe_n = 0;
                        uint32_t n_changed = 0;
                        charge_ring_repaint(soc_ring, comet, head_q4, total_q4,
                                            fb, fb ? bbox : nullptr, &n_changed);
#else
                        charge_ring_repaint(soc_ring, comet, head_q4, total_q4,
                                            fb, fb ? bbox : nullptr, nullptr);
#endif
                        if (fb) {
                            if (bbox[1] <= bbox[3]) {   // 本幀冇像素變 ⇒ 唔推
                                // §106e 安全外擴 2px：帶頭/帶尾量化喺整 degree，±1px
                                //   邊界像素（尤其 6 點鐘方向弧線近水平、Y 步距細）好易
                                //   擦少一至兩列 ⇒ 殘亮梳齒。外擴像素取自 fb（唔變嘅像素
                                //   fb 本来就等喺真相）⇒ 多推都係啱嘅內容，零副作用。
                                const int bx0 = bbox[0] > 2 ? bbox[0] - 2 : 0;
                                const int by0 = bbox[1] > 2 ? bbox[1] - 2 : 0;
                                const int bx1 = bbox[2] < 463 ? bbox[2] + 2 : 465;
                                const int by1 = bbox[3] < 463 ? bbox[3] + 2 : 465;
                                s_ring_direct->push_rect(bx0, by0, bx1, by1);
                                s_ring_push_n++;
                                const int w = bx1 - bx0 + 1;
                                const int h = by1 - by0 + 1;
                                const uint32_t side = (uint32_t)(w > h ? w : h);
                                if (side > s_ring_push_rows_max) s_ring_push_rows_max = side;
#if HUD_DEBUG_UI   // §106 臨時探針：睇 rect 推送嘅真實 bbox＋改變像素數（commit 前刪）
                                if (side > 110u || rg_dh_q4 < 0 || (s_ring_push_n & 0x7Fu) == 1u) {
                                    Serial.printf("[RGBOX] n=%u x=%d..%d y=%d..%d w=%d h=%d"
                                                  " chg=%u head=%u dh=%d t=%u px=[%d,%d %d,%d %d,%d]\n",
                                                  (unsigned)s_ring_push_n,
                                                  bbox[0], bbox[2], bbox[1], bbox[3],
                                                  w, h, (unsigned)n_changed,
                                                  (unsigned)head_q4,
                                                  (int)rg_dh_q4, (unsigned)(now % 3000u),
                                                  s_rg_probe_n >= 2 ? s_rg_probe[0] : -1,
                                                  s_rg_probe_n >= 2 ? s_rg_probe[1] : -1,
                                                  s_rg_probe_n >= 4 ? s_rg_probe[2] : -1,
                                                  s_rg_probe_n >= 4 ? s_rg_probe[3] : -1,
                                                  s_rg_probe_n >= 6 ? s_rg_probe[4] : -1,
                                                  s_rg_probe_n >= 6 ? s_rg_probe[5] : -1);
                                }
#endif
                            }
                        } else {
                            lv_obj_invalidate(s_charge_ring_cv);
                        }
#if HUD_DEBUG_UI   // §106e 探針：帶离开 6 點鐘方向（166°..204°）後計殘留像素——
                   //   buf_stale>0 ⇒ 尾部擦除邏輯少算（內容 bug）；
                   //   fb_stale>0 而 buf_stale=0 ⇒ s_ring_buf 啱但 fb/面板追唔上（推送漏）。
                   //   两者皆 0 ⇒ 底部光點係動態瞬閃（掃描赛跑），並非殘留。（commit 前刪）
                        if (fb && comet) {
                            static uint32_t rg_tm_n = 0;
                            if ((++rg_tm_n & 31u) == 0u &&
                                (head_q4 < 640u || head_q4 > 840u)) {
                                uint32_t sb = 0, sf = 0;
                                const uint16_t trk = charge_ring_track_color(soc_ring).full;  // §110② 基準跟 tier
                                for (uint32_t k = 0; k < s_ring_px_n; k++) {
                                    const uint32_t v = s_ring_px[k];
                                    const uint32_t deg = (v >> 18) & 0x3FFu;
                                    const uint32_t degq = deg * 4u;
                                    if (degq < 664u || degq > 816u) continue;
                                    // §122：遮蔽位嘅 fb 本來就係弧像素，唔算「推送漏」
                                    if (((v >> 28) & 0xFu) >= s_ring_occ[deg]) continue;
                                    const uint32_t idx = v & 0x3FFFFu;
                                    if (s_ring_buf[idx] != trk) sb++;
                                    if (fb[idx] != trk) sf++;
                                }
                                Serial.printf("[RGBTM] buf_stale=%u fb_stale=%u head=%u\n",
                                              (unsigned)sb, (unsigned)sf, (unsigned)head_q4);
                            }
                        }
#endif
                    } else {
                        // 降級路徑（冇 canvas）：實色 INDICATOR 都要食同一套分級色
                        //（呢度要嘅係 INDICATOR 層，唔可以使 navi_set_arc_color ⇒ 佢寫 MAIN）
                        lv_arc_set_angles(s_arc_charging, 0,
                                          (uint16_t)((uint32_t)soc_ring * 360u / 100u));
                        lv_obj_set_style_arc_color(s_arc_charging, charge_ring_color(soc_ring),
                                                   LV_PART_INDICATOR);
                        // §110②：降級路徑嘅 MAIN 軌跡都要跟 tier 暗色
                        lv_obj_set_style_arc_color(s_arc_charging, charge_ring_track_color(soc_ring),
                                                   LV_PART_MAIN);
                    }
                }
            }

            // ---- 狀態字：只喺充電語意下有意義（：P 檔未充電呢行恆空）----
            // §111③ 用家指令：充電功率并入呢行（「x.xkW 2H50M LEFT」，綠 ms16 置中），
            //   即「續航數字上面」（§139 兩行互換後口徑）。⚠ COMPLETE/STOPPED 時功率已由 §111① 歸零 ⇒ 唔會
            //   拼出「7.2kW CHARGE COMPLETE」撐爆底帶可用寬 221（最長組合 ~198px）。
            const char* charge_base_lbl = "";
            if (!charging_view)                  charge_base_lbl = "";
            else if (car.chargeComplete)         charge_base_lbl = "CHARGE COMPLETE";
            else if (car.chargeStatusCode == 5u) charge_base_lbl = "CHARGE STOPPED";
            else if (car.isChargingNow && car.chargeRemainMin > 0) {
                static char remain_buf[16];
                const int mins = (int)car.chargeRemainMin;
                snprintf(remain_buf, sizeof(remain_buf), "%dH%02dM LEFT", mins / 60, mins % 60);
                charge_base_lbl = remain_buf;
            }
            static char charge_lbl_buf[40];
            const char* charge_lbl = charge_base_lbl;
            if (car.chargingPowerKw > 0.05f) {
                char kw_part[12];
                if (car.chargingPowerKw >= 100.0f)
                    snprintf(kw_part, sizeof(kw_part), "%.0fkW", (double)car.chargingPowerKw);
                else
                    snprintf(kw_part, sizeof(kw_part), "%.1fkW", (double)car.chargingPowerKw);
                if (charge_base_lbl[0] != '\0')
                    snprintf(charge_lbl_buf, sizeof(charge_lbl_buf), "%s %s",
                             kw_part, charge_base_lbl);
                else
                    snprintf(charge_lbl_buf, sizeof(charge_lbl_buf), "%s", kw_part);
                charge_lbl = charge_lbl_buf;
            }
            navi_label_set_text(s_charge_spec_label, charge_lbl);
            // §116④a 用家指令：`CHARGE STOPPED`（插咗槍但停止入電＝異常態）改琥珀
            //   #FF9500，同「進行中／完成」嘅綠 #00E676 分級；寫入經讀回比較閘門
            //   ⇒ 狀態唔變零寫入（本 label 喺 466 寬 TOP_MID 行，寫一次＝一條全寬帶）。
            {
                const lv_color_t want =
                    (charging_view && car.chargeStatusCode == 5u)
                        ? lv_color_make(0xFF, 0x95, 0x00)
                        : lv_color_make(0x00, 0xE6, 0x76);
                if (lv_color_to32(lv_obj_get_style_text_color(s_charge_spec_label, 0))
                    != lv_color_to32(want))
                    lv_obj_set_style_text_color(s_charge_spec_label, want, 0);
            }

            // ---- 底帶：續航數字 48px 置中＋「KM」細字在旁 ----
            {
                char rng_buf[16];
                snprintf(rng_buf, sizeof(rng_buf), "%d", car.remainRangeKm);
                navi_label_set_text(s_charge_range_lbl, rng_buf);
                lv_coord_t w_rng = lv_txt_get_width(rng_buf, strlen(rng_buf),
                                                    &lv_font_montserrat_48, 0,
                                                    LV_TEXT_FLAG_NONE);
                const lv_coord_t km_gap = 6;
                lv_coord_t rng_x = (466 - (w_rng + km_gap + 40)) / 2;  // 40 ≈ "KM" width
                navi_set_pos(s_charge_range_lbl, rng_x, CHG_Y_RANGE);
                navi_set_pos(s_charge_km_lbl, rng_x + w_rng + km_gap,
                             CHG_Y_RANGE + lv_font_montserrat_48.line_height
                                          - lv_font_montserrat_28.line_height - 3);
                // §111③：kW 已併入狀態行（§139 起喺續航行上面），呢度唔再畫右側標籤。
                // 時鐘改單段「HH:MM」montserrat_28（縮細），幾何置中。
                char clk_buf[8];
                snprintf(clk_buf, sizeof(clk_buf), "%02d:%02d", car.hour, car.minute);
                navi_label_set_text(s_charge_clock_lbl, clk_buf);
                lv_coord_t w_clk = lv_txt_get_width(clk_buf, strlen(clk_buf),
                                                    &lv_font_montserrat_28, 0,
                                                    LV_TEXT_FLAG_NONE);
                navi_set_pos(s_charge_clock_lbl, (466 - w_clk) / 2, CHG_Y_CLOCK);
            }
        } else {
            // 開機未連線→ Loading 動畫層（科技感＋CONNECTING）。
            //  一旦攞到真實車況即锁定就緒，避免 P 檔怠速短暫間隔或偶發丟包時反覆跳動。
            lv_obj_add_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN);
            navi_show(s_p_loading_box);
#if HUD_DEBUG_UI
            // BLE 連線除錯面板：卡在 CONNECTING 時唯一能看見的診斷輸出
            naviui_render_ble_debug(now);
#endif
        }
    } else if (car.gear == 'R') {
        lv_obj_add_flag(s_speed_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_heading_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_p_loading_box, LV_OBJ_FLAG_HIDDEN);
        // 入 R 之前 s_speed_box 俾隱藏 ⇒ D 檔支滾動器收工。佢嘅「上次邊檔」旗標
        //   （s_last_gear_in_speed_box）只喺 speed_box 分支更新，R 檔成段唔行 ⇒
        //   R 返 D 時 `gear_just_switched` 結構上永遠 false ⇒ 舊數字會由入 R 前嗰格
        //   慢慢滾返嚟。補一條 resync（零寫入、只改下一拍直接對齊）。
        s_speed_roll.resync();
        // R 檔主字入場重錨：由 reverse_box 嘅**實際** HIDDEN 旗標判邊沿（唔用靜態
        //   旗標 ⇒ 熄屏／UI 重建之後新物件一律當「第一次入場」，同 §116③／溫度槽位
        //   嗰兩條防線同一個道理）。
        const bool r_enter = lv_obj_has_flag(s_r_reverse_box, LV_OBJ_FLAG_HIDDEN);
        navi_show(s_r_reverse_box);

        // R 檔車速字體同 D 檔統一：2 位數 uni_280，3 位數 uni_270
        {
            int r_shown = car.speed;
            bool r_digit_wrote = true;      // #else 分支：每次都交俾讀回閘判（＝改動前行為）
#if HUD_UI_SMOOTH
            if (!s_r_speed_roll_init) {
                s_r_speed_roll.init(200, 24, 1);   // 參數逐字抄 D 檔 :5268（上限／步距／步長）
                s_r_speed_roll_init = true;
            }
            if (r_enter) s_r_speed_roll.resync();
            // 「差 >6 直跳」同 D 檔同一條理由：巨型數字區一次重繪 40–130 ms，
            //   逐格滾實則每步都要排一場大面積重繪 ⇒ 落後實速數秒。
            if (abs(car.speed - s_r_speed_roll.shown()) > 6) s_r_speed_roll.jumpTo(car.speed);
            else s_r_speed_roll.update(car.speed, now);
            r_shown = s_r_speed_roll.shown();
            r_digit_wrote = s_r_speed_roll.changed();   // 效能紅線：冇變就唔碰 label
#endif
            char sp_buf[8];
            snprintf(sp_buf, sizeof(sp_buf), "%d", r_shown);
            if (r_digit_wrote) {
                navi_label_set_text(s_r_dist_label, sp_buf);
#if HUD_UI_SMOOTH
                // R 檔主字同 D 檔一樣係 uni_280/270 巨型數字 ⇒ 一次重繪 40–130 ms，
                //   理應算入 gov 嘅「高優先級動態層」訊號（:3401 嗰條）。
                //   ⚠ 只喺平滑面唔報返基線：`#else` 分支逐幀都「寫」（r_digit_wrote 恆真），
                //   若呢度照報就等於偷偷把 gov 嘅入口喺 R 檔打開 ⇒ A/B 會一次量到兩件事。
                s_speed_digit_ms = now;
#endif
            }
            navi_label_set_text(s_r_unit_label, "km/h");
            navi_set_text_color(s_r_unit_label, lv_color_make(200, 210, 220));

            // 字體選擇同 D 檔邏輯（§119：改經 navi_set_text_font 讀回閘——舊版每幀
            //  無條件 set_style_text_font ⇒ 倒車期間每幀 refresh_style＋layout dirty，
            //  同紅線①「寫只變更」矛盾；D 檔本段由頭就用 helper，呢度係漏網）。
            //  ⚠ 位數判定食 **r_shown**（畫面實際嗰格）而唔係 car.speed：滾動期間
            //   字級一定要同已顯示嘅數字一致，否則「97 未齊就縮成三位數級」會切字。
            const bool three_digit = (r_shown >= 100);
            const lv_font_t* r_speed_font = three_digit ? &lv_font_uni_270 : &lv_font_uni_280;
            navi_set_text_font(s_r_dist_label, r_speed_font);
            lv_coord_t want_ls = three_digit ? -10 : 0;
            if (lv_obj_get_style_text_letter_space(s_r_dist_label, 0) != want_ls)
                lv_obj_set_style_text_letter_space(s_r_dist_label, want_ls, 0);
        }
        navi_align(s_r_dist_label, LV_ALIGN_CENTER, car.speed >= 100 ? -12 : 0, -7);
        navi_align(s_r_unit_label, LV_ALIGN_CENTER, 0, 112);

        // 底部「REV | n km/h」速度膠囊已整條刪除（物件＋呢段更新一併移除）。
        // 理由見建立段：速度由主字承載、檔位由徽章承載，
        //  而佢 30px 高嘅盒子喺「主字 334／單位 343..366／胎壓膠囊 334..361／徽章
        //  378..422」排滿嘅底部帶入面已經冇位——留低就係張相嗰種重疊。

        // 左右角障礙 ◀▶（§115④ 觸發解封）：raw76 冇角雷達欄 ⇒ cornerRadarLeft/Right
        //   恆 false（舊閘死碼）。改食舵角：|θ|>90° ⇒ 光毯彎邊佢就指邊
        //   （同 updateFsdGeometry 一致：θ>0 ⇒ 毯朝 +x ⇒ ▶）。遲滯：90° 入、75° 出；
        //   「而家開緊」直接讀物件 HIDDEN flag ⇒ P/D/N 分支每幀隱藏都自然入帳，
        //   唔會有跟蹤器同物件狀態漂移嘅問題。
        //   ⚠ §140：本段語義（觸發／遲滯／顯隱）一字冇改——改嘅係**載體**，
        //     由 `lv_label`「◀／▶」換做自繪實心三角（根因見 `r_corner_arrow_draw_cb`）。
        {
            const int ang = (int)car.steeringAngle;
            const bool l_cur = !lv_obj_has_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);
            const bool r_cur = !lv_obj_has_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);
            const bool l_want = l_cur ? (ang <= -75) : (ang < -90);
            const bool r_want = r_cur ? (ang >=  75) : (ang >  90);
            if (l_want != l_cur) {
                if (l_want) navi_show(s_r_corner_l);
                else lv_obj_add_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);
            }
            if (r_want != r_cur) {
                if (r_want) navi_show(s_r_corner_r);
                else lv_obj_add_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);
            }
        }

    } else if (car.gear == 'D') {
        navi_show(s_speed_box);
        lv_obj_add_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_p_loading_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_reverse_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);

        // D 檔：羅盤方位黃色小三角（§136；跟隨 heading 移動到螢幕邊緣）
        navi_show(s_heading_box);
        // §119：move_foreground 只在「入 D 邊沿」做一次（舊版每幀執行＝每幀改
        //  child order，同 docs §5.13「每次入 D」宣稱不符）。
        static char s_heading_fg_last_gear = '\0';
        if (s_heading_fg_last_gear != car.gear) {
            s_heading_fg_last_gear = car.gear;
            lv_obj_move_foreground(s_heading_box);  // 確保在最上層
        }
        if (car.vehicleHeading != s_heading_last) {
            s_heading_last = car.vehicleHeading;
            heading_update_position(s_heading_box, car.vehicleHeading);
        }

        // 巨型時速純白置中；HOLD 模式改用 uni_105 細一級
        // 滾動插值：時速是連續量，直接 set_text_fmt 會「整格閃一下」。
        // - HOLD 分支顯示的是字串 "HOLD"，不是數字 → 每次進入都必須 resync，
        //  否則回到數字時會從上一筆時速滾過來（例如 HOLD@0 → 復行 85 要滾 85 步）。
        // - 同理 N 檔分支顯示 "N"，離開時也要 resync。
        // - 首次使用前要 init（設上限），否則預設上限 999 會讓離群偵測失效。
        static char s_last_gear_in_speed_box = 0;
        static bool s_was_hold = false;
        bool gear_just_switched = (s_last_gear_in_speed_box != car.gear);
        s_last_gear_in_speed_box = car.gear;

        // 本段嘅樣式／標籤寫入（font、"HOLD"、align ×2）全部經 navi_* 「先讀回、
        //  比較、才寫」閘門：無條件逐幀寫會令每幀 refresh_style ⇒ 全螢幕 layout
        //  dirty ＋ label 文字重測（obj_align 一次等於三個樣式寫入）。
        if (car.isHold) {
            s_was_hold = true;
            s_speed_roll.resync();
            if (car.speed == 0) {
                // §137（用家直令）：HOLD 狀態下先至「0 變 H」——係 0 呢個显示位嘅
                //   替換，唔係「H＝0」嘅符號等價：非 HOLD 嘅 0 照行數字路徑顯示「0」，
                //   H 只喺 isHold ∧ 速 0 成立時出現。字階跟返正常兩位速數（uni_280，
                //   glyph 集含 H）、置中口徑同速度數字同一條（0,−7），视觉上就係
                //   「嗰個 0 換咗做 H」。HOLD 而速數非 0（蠕行）照食
                //   舊口徑 uni_105「HOLD」——細字先唔會同外圍帶撞位。
                navi_set_text_font(s_speed_label, &lv_font_uni_280);
                navi_label_set_text(s_speed_label, "H");
                navi_align(s_speed_label, LV_ALIGN_CENTER, 0, -7);
            } else {
                navi_set_text_font(s_speed_label, &lv_font_uni_105);
                navi_label_set_text(s_speed_label, "HOLD");
                navi_align(s_speed_label, LV_ALIGN_CENTER, 0, -5);  // HOLD 同步上移 10px（5→−5）
            }
        } else {
            // 介面唔顯示 MPH ⇒ 主速數唔做 mph 換算，恆顯 km/h（car.speed 內部本來就係 km/h）。
            int effective_speed = car.speed;
            if (!s_speed_roll_init) {
                s_speed_roll.init(200, 24, 1);
                s_speed_roll_init = true;
            }
            if (s_was_hold || gear_just_switched) {
                s_was_hold = false;
                s_speed_roll.jumpTo(effective_speed);
            } else if (abs(effective_speed - s_speed_roll.shown()) > 6) {
                // 巨型數字區一次重繪 40–130 ms，24 ms/步「滾動」實則每步都要排一場大面積重繪，
                //  持續加速時速度表會落後實速數秒。差 >6 直跳，±6 以內才滾（平滑區間）。
                s_speed_roll.jumpTo(effective_speed);
            } else {
                s_speed_roll.update(effective_speed, now);
            }
            if (s_speed_roll.changed()) {
                lv_label_set_text_fmt(s_speed_label, "%d", s_speed_roll.shown());
                s_speed_digit_ms = now;   // §128：高優先級訊號（大數字區一次重繪 40–130 ms）
#if HUD_DEBUG_UI
                // 呢個數要等到佢真係推上屏先結算 ⇒ mark 嘅零點係「嗰幀資料抵達」
                naviui_speed_lag_mark_75i(car.lastUpdateMs);
#endif
            }
#if HUD_DEBUG_UI
            // 純計數，唔印 log（印 log 會把本幀拖長，量測手污染被測對象）
            //  data_ms = 帶住呢個新時速嗰幀嘅抵達時刻 ⇒ 量到嘅係端到端（佇列＋滾動）
            naviui_speed_lag_sample_75i(effective_speed, s_speed_roll.shown(), now,
                                        car.lastUpdateMs);
#endif
            // 主字 343→300＋自動縮級——
            //  ① 三位數（≥100）最闊 "100" 文字盒 ≈506px > 圓幕直徑 466，必出界；
            //  ② MPH 模式 MPH 標籤要留 344–362，而 300 字 line box 底 ≈348，無位置。
            // 兩者退回 229（已驗證版面）。字體寫入仍經 navi_set_text_font
            // 嘅  先讀回比較閘門——只有字數／單位切換先會真正寫一次。
            // 三級字階——<100 公制且無 AP 膠囊 →300 級；<100 且有 AP/MPH →229 級；
            //  ≥100 →168 級（229 級印 "100" 墨跡出圓 174px、x 429..448 被圓幕削邊，
            //  ink_audit 實測；168 級全字盒 125..341 complete 圓內）。
            // 三級實際改用 Universal Sans 等寬版，size 按墨跡等高對應
            //  297 / 226 / 166（2 位數寬 346/264/194，比 Montserrat 398/304/222
            // 各窄 ~52px ⇒ 與 MPH 後綴／底部膠囊帶嘅間距全面改善；限速牌已隨 刪除）。
            // 三位數改用同一 297 級＋負字距 −24px 收窄
            //  （"100"@297 字盒 ≈506px，2×(−24)⇒ ≈458 < 466 圓內），2↔3 位視覺等大；
            //  字距只喺位數切換時寫一次（經讀回比較閘門）。
            // 三位數改用同一主級字＋負字距收窄，2↔3 位視覺等大。
            // 主級字 297→270（tools/gen_font_resample.py 重採樣烘焙）。
            //  "100"@270 字盒 = 3×157.3 ≈ 472px，2×(−10)⇒ ≈452 < 466 圓內。
            const bool three_digit = (s_speed_roll.shown() >= 100);
            const lv_font_t* speed_font = three_digit ? &lv_font_uni_270 : &lv_font_uni_280;
            navi_set_text_font(s_speed_label, speed_font);
            {
                lv_coord_t want_ls = three_digit ? -10 : 0;
                if (lv_obj_get_style_text_letter_space(s_speed_label, 0) != want_ls)
                    lv_obj_set_style_text_letter_space(s_speed_label, want_ls, 0);
            }
            navi_align(s_speed_label, LV_ALIGN_CENTER, three_digit ? -12 : 0, -7);  // 車速上移 10px（3→−7）；三位數向左 12px 補負字距
        }

        // §116⑤ 單位錨收放（唯一寫點，D 檔分支末端）：HOLD 同光毯上屏時收起 ——
        //  HOLD 嘅「H」（§137，速 0）／「HOLD」字本身已係完整語意、光毯會壓住 y 345 一带。
        {
            const bool kmh_want = !car.isHold && s_fsd_opa == 0;
            if (kmh_want) navi_show(s_kmh_label);
            else lv_obj_add_flag(s_kmh_label, LV_OBJ_FLAG_HIDDEN);
        }


        // D 檔 10–99、無光毯、非 HOLD → 數字改由 tile 路徑繪製。
        //  進入/退出只在模式切換時做一次顯隱；期間上方 label 寫入仍按
        //  「讀回比較才寫」節奏餵值（隱藏中零失效），退回時内容即最新。
        {
            int shown = s_speed_roll.shown();
            bool want_tile = s_tiles_ready && !car.isHold &&
                             s_fsd_opa == 0 &&
                             shown >= 10 && shown <= 99;
            if (want_tile != s_speed_img_mode) {
                if (want_tile) {
                    s_speed_img_mode = true;
                    lv_obj_add_flag(s_speed_label, LV_OBJ_FLAG_HIDDEN);
                    navi_show(s_speed_img);
                    s_tile_txt[0] = '\0';                 // 強制整框合成
                    speed_tiles_render(shown);
                } else {
                    speed_tiles_release();
                }
            } else if (want_tile) {
                speed_tiles_render(shown);
            }
        }

    } else { // 'N'
        speed_tiles_release();   // N 檔「N」字必須交還 label，否則與 strip 影像疊字
        navi_show(s_speed_box);
        lv_obj_add_flag(s_heading_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_p_loading_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_reverse_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);

        // 顯示的是字串 "N" 而非數字 → 要求下次回到數字時直接對齊，不從舊時速滾過來
        s_speed_roll.resync();
        // N 檔單字； ：統一 uni_270（AP 膠囊顯示期間亦唔再縮級）
        navi_set_text_font(s_speed_label, &lv_font_uni_270);
        navi_label_set_text(s_speed_label, "N");
        navi_set_text_color(s_speed_label, lv_color_white());
        navi_align(s_speed_label, LV_ALIGN_CENTER, 0, -7);  // N 檔「N」字同步上移
    }

    // 底部單一檔位徽章
    // 效能：整段改為「檔位真的變化才更新」。
    //  原本 label 與 4 個 style 每幀無條件寫入；且 gear_buf 是**每幀不同的堆疊位址**
    //  ⇒ LVGL 一定重新配置字串並失效徽章區域，違反本專案「先讀回、比較、才設定」紅線。
    // 兩項修正：
    //  ① 充電版面唔顯示檔位徽章（P 檔充電時唯一要睇嘅係電量／狀態，徽章屬行車元素）；
    //  ② 快取條件加「label 實際文字」核對——舊快取只比 char 靜態變數，若 UI 重建
    //  （熄屏重開）後靜態值殘留，新 label 保留創建時嘅「D」再唔會刷新，
    //  正正解釋實測「P 檔卻顯示 D」。
    const bool gear_badge_hide = (car.gear == 'P');   // P 檔唔顯示檔位徽章
    if (gear_badge_hide) {
        lv_obj_add_flag(s_gear_box, LV_OBJ_FLAG_HIDDEN);   // add_flag 對已隱藏物件零成本
    } else {
        navi_show(s_gear_box);
    }
    static char s_gear_badge_shown = '\0';
    const char gear_txt_now = s_gear_label ? lv_label_get_text(s_gear_label)[0] : '\0';
    if (car.gear != s_gear_badge_shown || car.gear != gear_txt_now) {
        s_gear_badge_shown = car.gear;
        char gear_buf[4] = {car.gear, '\0'};
        lv_label_set_text(s_gear_label, gear_buf);
        if (car.gear == 'R') {
            lv_obj_set_style_bg_color(s_gear_box, lv_color_make(0x32, 0x0A, 0x0F), 0);
            lv_obj_set_style_bg_opa(s_gear_box, LV_OPA_80, 0);
            lv_obj_set_style_border_color(s_gear_box, lv_color_make(0xFF, 0x1E, 0x38), 0);
            lv_obj_set_style_text_color(s_gear_label, lv_color_make(0xFF, 0x64, 0x78), 0);
        } else if (car.gear == 'N') {
            lv_obj_set_style_bg_color(s_gear_box, lv_color_make(0x28, 0x19, 0x05), 0);
            lv_obj_set_style_bg_opa(s_gear_box, LV_OPA_80, 0);
            lv_obj_set_style_border_color(s_gear_box, lv_color_make(0xFF, 0x95, 0x00), 0);
            lv_obj_set_style_text_color(s_gear_label, lv_color_make(0xFF, 0xB4, 0x32), 0);
        } else if (car.gear == 'P') {
            lv_obj_set_style_bg_color(s_gear_box, lv_color_make(0x0A, 0x19, 0x3C), 0);
            lv_obj_set_style_bg_opa(s_gear_box, LV_OPA_80, 0);
            lv_obj_set_style_border_color(s_gear_box, lv_color_make(0x00, 0x70, 0xFF), 0);
            lv_obj_set_style_text_color(s_gear_label, lv_color_make(0x40, 0xA0, 0xFF), 0);
        } else { // 'D'
            lv_obj_set_style_bg_color(s_gear_box, lv_color_make(0x05, 0x28, 0x14), 0);
            lv_obj_set_style_bg_opa(s_gear_box, LV_OPA_80, 0);
            lv_obj_set_style_border_color(s_gear_box, lv_color_make(0x00, 0xE6, 0x76), 0);
            lv_obj_set_style_text_color(s_gear_label, lv_color_make(0x00, 0xE6, 0x76), 0);
        }
    }

    // P3:檔位徽章縮放彈出 — 切檔瞬間觸發 150ms 彈出動畫（256→320→256）
    // §117⑤ 用家實車指令：恢復常駐外框——§116③「2 秒後退底＋落 y−14 淨低彩色字」
    //   喺實車睇落係「檔位冇咗外框」，整個撤銷；徽章恆 y−44、bg_opa=80、1px 邊框
    //   （樣式由 init 寫死＋上面切檔塊重寫，呢度只保留彈出動畫）。
    {
        static char s_last_gear = '\0';
#if HUD_UI_SMOOTH_ANIM
        // §優化#8（白名單第 1 項）：切檔彈出由「牆鐘手工斜坡」改做 `lv_anim_t`。
        //   舊寫法三處結構問題一次收：
        //   ① 兩段直線（0–75 升、75–150 降）到頂嗰下冇減速 ⇒ 觀感係「放大咗又縮返」，
        //      唔係「彈」；`ease_out` ＋ LVGL 內建 playback（`lv_anim.c:440` 對調
        //      start/end 同 time，回程終值構造上必等 256）先至有真正嘅緩衝落定。
        //   ② 斜坡以「本幀」取樣 ⇒ 幀距 93–153 ms（§141 實數）下 150 ms 窗口得唔到
        //      幾個樣本，有陣時成段彈出只畫到兩格；anim 用 `lv_tick_elaps` 推值
        //      （:354）⇒ 幾貴嘅幀都照食真實時間。
        //   ③ 舊寫法 `gear_elapsed<150` 每幀都叫一次 `set_style_transform_zoom`
        //      （冇讀回閘！LVGL 每次 set 都 refresh_style＋invalidate）；
        //      anim 側「值冇變唔 call」（:390）＝同紅線 1 同一口徑。
        //   ⚠ 唔准把呢條搬到任何大物件：`transform_zoom` 行 `LV_LAYER_TYPE_TRANSFORM`
        //     ⇒ 每拍開一塊物件面積嘅 temp layer；48×44 ≈ 4.2 KB 先係可接受嘅原因。
        static uint32_t s_gear_anim_ts = 0;   // 只俾 HUD_DEBUG_UI 嘅自檢窗口讀（下面）
        if (car.gear != s_last_gear) {
            s_last_gear = car.gear;
            s_gear_anim_ts = now;
            if (!hudAnimTo(s_gear_box, hudAnimGearZoom, 256, 320, 75u, 75u,
                           lv_anim_path_ease_out, "gear pop")) {
                lv_obj_set_style_transform_zoom(s_gear_box, 256, 0);   // 唔合格 ⇒ 恆 256（無彈出）
            }
        }
#if HUD_DEBUG_UI
        // 4 秒自檢兜底：開機第一幀必然觸發上面嘅邊沿（s_last_gear='\\0'），若 anim
        //   俾人 del（UI 重建／lv_anim_del）而 zoom 停喺非 256 ⇒ 徽章會永久放大。
        //   呢度喺窗口外強制歸位一次；窗口內唔郁，唔該同 anim 搶同一個樣式。
        if (s_gear_anim_ts != 0u && (uint32_t)(now - s_gear_anim_ts) >= 4000u) {
            s_gear_anim_ts = 0;
            if (lv_anim_get(s_gear_box, hudAnimGearZoom) == nullptr &&
                lv_obj_get_style_transform_zoom(s_gear_box, 0) != 256) {
                lv_obj_set_style_transform_zoom(s_gear_box, 256, 0);
            }
        }
#endif
#else
        static uint32_t s_gear_anim_ts = 0;
        if (car.gear != s_last_gear) {
            s_last_gear = car.gear;
            s_gear_anim_ts = now;
        }
        uint32_t gear_elapsed = now - s_gear_anim_ts;
        if (gear_elapsed < 150) {
            // 彈出：0-75ms 放大到 320，75-150ms 縮回 256
            int16_t zoom = (gear_elapsed < 75)
                ? (int16_t)(256 + (320 - 256) * (float)gear_elapsed / 75.0f)
                : (int16_t)(320 - (320 - 256) * (float)(gear_elapsed - 75) / 75.0f);
            lv_obj_set_style_transform_zoom(s_gear_box, zoom, 0);
        } else if (gear_elapsed < 160) {
            // 動畫結束，恢復正常
            lv_obj_set_style_transform_zoom(s_gear_box, 256, 0);
        }
#endif
    }

    // AP 頂帶（紅色／琥珀漸變 466×140 + 方向盤圖形）
    // 修正：舊條件讀取 payload[33] 的 bit1／bit2，該位元欄位模型已被證偽
    //  （p[33] 是列舉，見 TeslaSerial.h 的證據）。
    //  本版改用「需駕駛動作」為準：p[33] == 6（原廠用它把 APPLY STEERING 升級為 PAY ATTENTION）
    //  或 p[34] == 7（TAKE OVER NOW）。此為行為對映，非原廠視覺角色的直接證據 ——
    // 原廠並未提供可直接引用的單一旗標，見 docs/AP_STATE_MACHINE.md 。
    // p[34]==6（原廠 AP IS QUITTING 檔）
    //  自此有自己嘅視覺層 —— **琥珀色頂帶常亮**（溫和一級＝「即將退出，準備接管」），
    //  p[34]==7 先係紅色 250ms 脈動（立即接管）。
    // apAttention（扶手／方向盤請求）由「紅帶＋文字」降級為**只用藍色閃動圓框**，
    //  頂帶讓給真正要接管嘅兩檔，避免警示疲勞。
    {
        static BlinkHold s_apband_hold;     // §128：250 ms 脈動改最小保持（見 helper 块註解）
        const bool band_take_over = ap_take_over;   // 接管級：FAULT／p[34]==7
        const bool band_quit      = ap_quit_soon;   // 即退出級：CHIME_2／ABORTING／p[34]==6
        const bool band_on = ((band_take_over || band_quit) && car.gear == 'D');
        if (band_on) {
            navi_show(s_ap_warning_box);
            const int col = band_quit ? 1 : 0;                    // 0 紅 / 1 琥珀
            const lv_color_t band_col = col == 1 ? lv_color_make(255, 149, 0)
                                                 : lv_color_make(255, 30, 56);
            lv_opa_t base;
            if (band_take_over) {
                // P0:高優先級警示脈動 — 250ms 交替 OPA_90/OPA_40（頂帶最濃嗰條嘅開度）
                //  呢層 466×140 ⇒ 每次翻相都係一條全寬帶；navi_set_ap_band 有變更偵測，
                //  所以只有真翻相先有寫入（紅線 2）。
                base = blink_hold_step(s_apband_hold, true, 250u, now) ? LV_OPA_90 : LV_OPA_40;
            } else {
                s_apband_hold.was_active = false;     // 交返下一輪重新錨定
                base = LV_OPA_50;                     // 琥珀檔：常亮
            }
            navi_set_ap_band(base, band_col);
        } else {
            // 收起：先把開度歸零（cache 化 ⇒ 只寫一次），先至隱藏，避免下次開帶
            //  時「上一檔嘅濃度」喺隱藏前一刻仲掛喺屏上。
            s_apband_hold.was_active = false;
            navi_set_ap_band(LV_OPA_TRANSP,
                             lv_color_make(255, 30, 56));
            lv_obj_add_flag(s_ap_warning_box, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // 前撞／AEB 分級驱动 s_aeb_layer
    // 數據源：raw76 `forwardCollisionWarning`（bit224,2bit ⇒ 0..3），经  補嘅
    //  Raw76Snapshot 欄位直通 car.fcwWarning（舊版呢條鏈斷咗，codec 有解但 car 端無人食）。
    //  分級口徑：
    // 0／1 ⇒ 唔顯示（1 係「系統偵測到但風險未成立」，按  口徑唔報無數據以外嘅保守檔）
    //  2  ⇒ 紅背景常亮 LV_OPA_40（預警）
    //  3  ⇒ 紅背景 300ms 脈動 LV_OPA_40↔LV_OPA_90（AEB 觸發／即將觸發）
    //  效能：全屏層每次寫 bg_opa＝一次整屏推送 ⇒ 只喺分級跨越或相位反相時寫，
    //  閒時 bg_opa=TRANSP ＋ HIDDEN（零寫入）；層永遠喺最底（緊貼 s_bg_layer 建立）。
    {
        static uint8_t s_aeb_state = 0xFF;      // 0 無 / 2 預警 / 3 觸發
        static int     s_aeb_phase = -1;
        static BlinkHold s_aeb_hold;            // §128：300 ms 脈動改最小保持
        const uint8_t st = (car.fcwWarning >= 3 ? 3 : (car.fcwWarning >= 2 ? 2 : 0));
        if (st != s_aeb_state) {
            s_aeb_state = st;
            s_aeb_phase = -1;
            s_aeb_hold.was_active = false;
            if (st == 0) {
                lv_obj_set_style_bg_opa(s_aeb_layer, LV_OPA_TRANSP, 0);
                lv_obj_add_flag(s_aeb_layer, LV_OBJ_FLAG_HIDDEN);
            } else {
                navi_show(s_aeb_layer);
                lv_obj_set_style_bg_opa(s_aeb_layer, LV_OPA_40, 0);
            }
        } else if (st == 3) {
            // 舊 `(now/300)%2`：全屏層喺慢幀下暗拍會整段消失（急警告變長亮）⇒ 同一口徑。
            const int ph = blink_hold_step(s_aeb_hold, true, 300u, now) ? 0 : 1;
            if (ph != s_aeb_phase) {
                s_aeb_phase = ph;
                lv_obj_set_style_bg_opa(s_aeb_layer, ph == 0 ? LV_OPA_90 : LV_OPA_40, 0);
            }
        } else {
            s_aeb_hold.was_active = false;      // 預警常亮檔：唔食脈動狀態機
        }
    }


    // R7 驅動模式徽章：僅 D 檔顯示；C=舒適(藍)S=標準(白)I=狂暴(紅)。
    //  dirty-check：模式與顯示狀態不變時零寫入（PROCESS_RULES 讀回比較）。
    // D 檔「C」徽章刪除 — show 恆 false，下面 else
    //  分支即收框；pedalMap 解碼鏈照留，要重啟只是改返 show 判詞。
#if HUD_AUX_BADGES
    {
        static uint8_t s_dm_last = 0xFF;
        static bool s_dm_shown = false;
        bool show = false; (void)car.gear; (void)car.driveMode;
        if (show) {
            uint8_t m = car.driveMode;
            if (m != s_dm_last || !s_dm_shown) {
                s_dm_last = m;
                // 名稱跟官方 `UI_pedalMap` 列舉（0 CHILL／1 SPORT／2 PERFORMANCE）；
                //  舊「I」＝Insane 係廠牌舊文案，官方對應值叫 PERFORMANCE ⇒ 徽章改印「P」。
                // 呢個字母只喺 HUD_AUX_BADGES 輔助徽章（D 檔先顯示），唔係檔位「P」介面。
                navi_label_set_text(s_drive_mode_label, (m == 2) ? "P" : (m == 1 ? "S" : "C"));

                navi_set_text_color(s_drive_mode_label,
                    (m == 2) ? lv_color_make(0xFF, 0x3B, 0x30)
                             : ((m == 1) ? lv_color_white() : lv_color_make(0x64, 0xD2, 0xFF)));
                lv_color_t ring = (m == 2) ? lv_color_make(0xFF, 0x3B, 0x30)
                              : ((m == 1) ? lv_color_make(0xB0, 0xB7, 0xC0)
                                          : lv_color_make(0x64, 0xD2, 0xFF));
                lv_color_t ring_now = lv_obj_get_style_border_color(s_drive_mode_box, 0);
                if (ring_now.ch.red != ring.ch.red || ring_now.ch.green != ring.ch.green ||
                    ring_now.ch.blue != ring.ch.blue)
                    lv_obj_set_style_border_color(s_drive_mode_box, ring, 0);
            }
            if (!s_dm_shown) { s_dm_shown = true; navi_show(s_drive_mode_box); }
        } else if (s_dm_shown) {
            s_dm_shown = false;
            lv_obj_add_flag(s_drive_mode_box, LV_OBJ_FLAG_HIDDEN);
        }
    }
#endif  // HUD_AUX_BADGES
}


// 逐物件渲染畫素分析器（實作；宣告見 NaviUI.h）
#if HUD_DRAW_STATS
#include <stdio.h>

// 計的是「這一秒這個物件被叫去畫時，LVGL 交給它的 clip 面積」總和。
// 這是**上界**：arc 只真的塗到自己的楔形、label 只塗到字，
// 但 clip 面積 = 物件框 ∩ 髒矩形。用它來找「框最大、最常被叫到」的兇手。
// 修正：舊版只掛在 lv_scr_act 的**直接子節點**，而本 UI 的元件
//  絕大多數（63 個 create 點）都在容器裡面 ⇒ 舊版量到的是空容器，
//  且 attach 時機在第一次 layout 之前，座標全是 0x0@0,0。
//  現在：①整樹遞迴掛勾；②座標／型別／depth 一律在**回報當下**讀活物件；
//  ③ .bss 只留 12 B/列（內部 SRAM 閘門 32 KB；24 B x 256 與 12 B x 256 都曾 FAIL）；
// ④：同一層有**好幾個 466x466 的透明圖層**座標完全相同，用座標當鍵會把它們合併
//  成一行（舊版只看到 2 行 box，分不清是 bg_layer／drive_layer／border_flash／fsd_carpet）
// ⇒ 改用**樹路徑**當鍵，並在首輪（已 layout）dump 整棵樹對回 init 的建立順序；
//  ⑤ 同時印 bgOpa：透明容器的 clip 只是「在重繪路徑上」，並不代表它填了畫素。

enum { NAVI_DS_MAX = 128, NAVI_DS_TOP = 16 };    // 全樹節點上限／每秒列印名次數
typedef struct {
    lv_obj_t* obj;                              // 存活指標；DELETE 時置 NULL
    uint32_t  n;                                // 這一秒被 DRAW_MAIN 命中幾次
    uint32_t  px;                               // ∑ clip 面積（畫素）
} navi_ds_row_t;

static navi_ds_row_t s_ds[NAVI_DS_MAX] = {};
static int  s_ds_n        = 0;
static bool s_ds_attached = false;
static bool s_ds_trunc    = false;

static const char* naviui_ds_cls(lv_obj_t* o)
{
    // LVGL 8.3.x 的 `lv_obj_class_t` 沒有 name 欄位 ⇒ 用型別檢查換一個短名。
    if(o == NULL)                            return "gone";
    if(lv_obj_check_type(o, &lv_arc_class))   return "arc";
    if(lv_obj_check_type(o, &lv_label_class)) return "label";
    if(lv_obj_check_type(o, &lv_img_class))   return "img";
    if(lv_obj_check_type(o, &lv_btn_class))   return "btn";
    return "box";
}

// 這個物件在 parent 的 children 陣列裡排第幾（0 = 最早建立＝最底層）
static int naviui_ds_index(lv_obj_t* o)
{
    lv_obj_t* p = lv_obj_get_parent(o);
    if(!p) return 0;
    const uint32_t cnt = lv_obj_get_child_cnt(p);
    for(uint32_t i = 0; i < cnt; i++) if(lv_obj_get_child(p, i) == o) return (int)i;
    return -1;
}

// 由 scr 往下寫出 "3.1.0" 這種路徑；層深上限 8
static void naviui_ds_path(lv_obj_t* o, char* out, size_t outn)
{
    out[0] = '\0';
    lv_obj_t* chain[8];
    int n = 0;
    while(o && n < 8) { chain[n++] = o; o = lv_obj_get_parent(o); }
    size_t used = 0;
    for(int i = n - 2; i >= 0; i--) {          // chain[n-1] 是 scr，不進路徑
        const int pos = naviui_ds_index(chain[i]);
        int w = snprintf(out + used, used < outn ? outn - used : 0, used ? ".%d" : "%d", pos);
        if(w < 0 || used + (size_t)w >= outn) break;
        used += (size_t)w;
    }
    if(used == 0) snprintf(out, outn, "scr");
}

static void naviui_ds_cb(lv_event_t* e)
{
    const int idx = (int)(uintptr_t)lv_event_get_user_data(e);
    if(idx < 0 || idx >= s_ds_n) return;
    if(lv_event_get_code(e) == LV_EVENT_DELETE) { s_ds[idx].obj = NULL; return; }

    // lv_refr.c 送 LV_EVENT_DRAW_MAIN 時 param 就是 draw_ctx；clip_area 已是「物件 ∩ 髒矩形」
    lv_draw_ctx_t* dc = (lv_draw_ctx_t*)lv_event_get_param(e);
    const lv_area_t* c = dc->clip_area;
    s_ds[idx].n++;
    s_ds[idx].px += (uint32_t)lv_area_get_width(c) * (uint32_t)lv_area_get_height(c);
}

static void naviui_ds_walk(lv_obj_t* parent, uint8_t depth)
{
    const uint32_t cnt = lv_obj_get_child_cnt(parent);
    for(uint32_t i = 0; i < cnt; i++) {
        if(s_ds_n >= NAVI_DS_MAX) { s_ds_trunc = true; return; }
        lv_obj_t* o = lv_obj_get_child(parent, i);
        const int idx = s_ds_n++;
        s_ds[idx].obj = o;
        s_ds[idx].n   = 0;
        s_ds[idx].px  = 0;
        lv_obj_add_event_cb(o, naviui_ds_cb, LV_EVENT_DRAW_MAIN, (void*)(uintptr_t)idx);
        lv_obj_add_event_cb(o, naviui_ds_cb, LV_EVENT_DELETE,    (void*)(uintptr_t)idx);
        naviui_ds_walk(o, (uint8_t)(depth + 1));
        LV_UNUSED(depth);
    }
}

void naviui_attach_draw_stats()
{
    s_ds_n = 0;
    naviui_ds_walk(lv_scr_act(), 0);
    s_ds_attached = true;
    Serial.printf("[DRAWSTAT] attached %d objects (全樹遞迴, 每秒印一行)%s\n",
                  s_ds_n, s_ds_trunc ? " [已截斷]" : "");
}

void naviui_draw_stats_tick(uint32_t now_ms)
{
    if(!s_ds_attached) return;
    static uint32_t s_last = 0;
    if(s_last == 0) { s_last = now_ms; return; }
    const uint32_t span = now_ms - s_last;
    if(span < 1000u) return;
    s_last = now_ms;

    // top-K 選擇（棧佔用 128 B；不再複製整表）
    struct hit_t { uint32_t px; int idx; };
    hit_t top[NAVI_DS_TOP];
    int n_top = 0, n_alive = 0;
    uint32_t tot = 0;
    for(int i = 0; i < s_ds_n; i++) {
        const uint32_t px = s_ds[i].px;
        if(px == 0) continue;                  // 這一秒完全沒被畫到（含被 HIDDEN 的）
        n_alive++;
        tot += px;
        int j = n_top < NAVI_DS_TOP ? n_top++ : NAVI_DS_TOP;
        while(j > 0 && (j == NAVI_DS_TOP || top[j - 1].px < px)) {
            if(j < NAVI_DS_TOP) top[j] = top[j - 1];
            j--;
        }
        if(j < NAVI_DS_TOP) top[j].px = px, top[j].idx = i;
        else                top[NAVI_DS_TOP - 1].px = px, top[NAVI_DS_TOP - 1].idx = i;
    }
    // 前 3 秒 dump 整棵樹（路徑 → init 建立順序）。
    // 為什麼不只印一次：這行在開機 ~1 s 就印完了，外接的腳本一定錯過去 ⇒ 印 3 輪。
    static uint8_t s_dumped = 0;
    if(s_dumped < 3) {
        s_dumped++;
        for(int i = 0; i < s_ds_n; i++) {
            lv_obj_t* o = s_ds[i].obj;
            if(!o) continue;
            lv_area_t a;
            lv_obj_get_coords(o, &a);
            char path[24];
            naviui_ds_path(o, path, sizeof(path));
            Serial.printf("[DRAWSTAT] tree %2d p=%-9s %-5s %4dx%4d @%4d,%4d bgOpa=%3u kids=%u\n",
                          i, path, naviui_ds_cls(o),
                          (int)lv_area_get_width(&a), (int)lv_area_get_height(&a), (int)a.x1, (int)a.y1,
                          (unsigned)lv_obj_get_style_bg_opa(o, LV_PART_MAIN),
                          (unsigned)lv_obj_get_child_cnt(o));
        }
    }
    Serial.printf("[DRAWSTAT] ---- span=%u ms 渲染畫素=%u (=> %.0f kpx/s, %d/%d 個物件有畫到)%s ----\n",
                  (unsigned)span, (unsigned)tot, tot / (span / 1000.0f) / 1000.0f,
                  n_alive, s_ds_n, s_ds_trunc ? " [截斷]" : "");
    for(int i = 0; i < n_top; i++) {
        lv_obj_t* o = s_ds[top[i].idx].obj;
        int x1 = 0, y1 = 0, w = 0, h = 0;
        char txt[10] = "";
        if(o) {
            lv_area_t a;
            lv_obj_get_coords(o, &a);
            x1 = a.x1; y1 = a.y1;
            w  = (int)lv_area_get_width(&a);
            h  = (int)lv_area_get_height(&a);
            if(lv_obj_check_type(o, &lv_label_class)) {
                const char* s = lv_label_get_text(o);
                if(s) snprintf(txt, sizeof(txt), "%s", s);
            }
        }
        char path[24];
        naviui_ds_path(o, path, sizeof(path));
        Serial.printf("[DRAWSTAT] #%2d p=%-9s %-5s %4ux%-4u @%4d,%4d n=%3u px=%8u (%2u%%) bg=%3u [%s]\n",
                      i + 1, path, naviui_ds_cls(o), w, h, x1, y1,
                      (unsigned)s_ds[top[i].idx].n, (unsigned)top[i].px,
                      (unsigned)(tot ? top[i].px * 100u / tot : 0),
                      o ? (unsigned)lv_obj_get_style_bg_opa(o, LV_PART_MAIN) : 0u, txt);
    }
    for(int i = 0; i < s_ds_n; i++) { s_ds[i].n = 0; s_ds[i].px = 0; }
}
#endif   // HUD_DRAW_STATS
