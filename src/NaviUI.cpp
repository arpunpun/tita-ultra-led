#include "NaviUI.h"
#include "NaviRoll.h"
#include "TeslaSerial.h"
// §71(b)：§70 換 Universal Sans 之後，8 支 mont/montbd 巨型字體已無人引用。
//   以實際連結檔查證：`firmware.map` 對 mont_108/168/176/229/300/343.c.o 與
//   montbd_108/168.c.o 全部 kept **0 bytes**（discarded 1,238,268）⇒ linker
//   --gc-sections 早就丟光，佢哋只佔 repo 行數、唔佔 flash。
//   故連 include 一齊移除（回溯請用 git 歷史，§70 之前嘅截圖基線唔會再可就地重建）。
// §70（使用者指令「UniversalSans 車速改為使用這個字體，要等寬」）：全部巨型數字
//   （車速／HOLD／P 檔電量／充電／R 檔測距）改由 Universal Sans Display 渲染，
//   數字 0-9 於產生階段烘焙等寬（tabular）。size 用「墨跡等高」對應值：
//   300→297、229→226、168→166、108→105（同 nominal size 下 Universal Sans 比
//   Montserrat 高 ~2%，會溢出 P 檔 214px 數字帶）。
//   ⚠ 此字型為 Trial 授權（EULA 3.1(d) 禁商業使用／嵌入發佈），公開版本前須購正授權。
//   ⚠ Universal Sans 冇「%」字符，電量百分比仍用 lv_font_montserrat_48。
//   產生：python3 tools/gen_font_universal.py --verify（預設 297/226/166/105，純 PIL）。
#include "lv_font_uni_297.h"
#include "lv_font_uni_270.h"
#include "lv_font_uni_226.h"
#include "lv_font_uni_105.h"
#include "lv_font_uni_80.h"    // §91②：充電版面時鐘字級（tools/gen_font_universal.py --size 80）
#include "lv_bg_modely3d.h"    // §91③：P 檔／充電背景圖（tools/png_to_lvgl565.py 焗 RGB565）
#include "draw/lv_draw_triangle.h"
#include "draw/lv_draw_line.h"
#include "draw/lv_draw_arc.h"
#include <math.h>
#include <string.h>   // §82 車燈圖標 strncat
// 版本／建置編號：讀取映像內 app_desc.version（由 scripts/version_stamp.py 寫入，
// 固定偏移 0x30，格式 `<version>+b<build>`）。用於 BLE 連線除錯面板最上方那一行。
#include "esp_ota_ops.h"
#include "esp_heap_caps.h"   // §62c：tile strip 以 heap_caps_malloc(SPIRAM) 配置
// ============================================================================
// ★ 2026-09-22 §37 修：LVGL「顯示」旗標的無條件失效陷阱（實機看門狗當機根因）
// ----------------------------------------------------------------------------
// lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN) 的實作是：
//     obj->flags &= ~LV_OBJ_FLAG_HIDDEN;
//     if(f & LV_OBJ_FLAG_HIDDEN) lv_obj_invalidate(obj);        // ← 無條件！
// 而 lv_obj_invalidate → lv_obj_invalidate_area → lv_obj_area_is_visible()，
// 該函式第一行就是：
//     if(lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) return false;
// ⇒ **物件「已可見」時，clear_flag 仍會真的失效整個物件面積。**
//   反之 lv_obj_add_flag(obj, HIDDEN) 對已隱藏物件是免費的（被同一行擋掉）。
//   lv_obj_add_flag 的原始碼註解自己寫明了這件事：
//     "We must invalidate the area occupied by the object before we hide it
//      as calls to invalidate hidden objects are ignored"
//
// ⇒ 四格真值表（f = LV_OBJ_FLAG_HIDDEN）：
//     add_flag   ，已隱藏 → 不失效 ✅ 免費（每次呼叫都安全）
//     add_flag   ，可見   → 失效     ✅ 一次性（正確用途）
//     clear_flag ，隱藏   → 失效     ✅ 一次性（正確用途）
//     clear_flag ，已可見 → 失效     ❌ **每幀全螢幕重繪** ← 本專案踩的坑
//
// 本檔的 update() 由 TaskDisplay 以 16 ms 週期逐幀呼叫，因此任何一行
// 「無條件 clear_flag」都會讓該物件的整個面積每幀失效。s_drive_layer /
// s_p_normal_box / s_speed_box / s_r_reverse_box 都是 466x466
// ⇒ 失效區域 = 整個螢幕 ⇒ 所有相交物件陪著重畫（探針實測：22 個頂層物件中
//   19 個同為 redraw=8/秒）⇒ lv_timer_handler 145–165 ms（週期只有 16 ms）
// ⇒ CPU0 的 IDLE 任務永遠排不到 ⇒ task_wdt 逾時 abort ⇒ 每 ~15.3 秒重啟一次。
//
// ★ 通則（本專案鐵律「先讀回、比較、才設定」的 LVGL 特例）：
//   **顯示一個物件一律走 navi_show()，不要直接呼叫
//     lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN)。**
//   （本檔 :1147 的 apply_indicator 早就用了正確寫法，只是未全檔套用。）
//   隱藏物件用 lv_obj_add_flag 即可，它天生免費，不必包裝。
// ============================================================================
static inline void navi_show(lv_obj_t* obj)
{
    if (obj && lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) {
        if (lv_obj_get_width(obj) >= 466 && lv_obj_get_height(obj) >= 466)
            g_navi_fullinv[NAVI_FULLINV_SHOW]++;   // §51 歸因：這次展現會掃到整屏
        lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    }
}

// ============================================================================
// ★ 2026-09-22 §43：LVGL「樣式／標籤寫入」沒有變更偵測 —— §37 同一族的坑
// ----------------------------------------------------------------------------
// 依據（.pio/libdeps/.../lvgl/src/core/lv_obj_style.c，LVGL 8.4.0 原始碼）：
//
//   void lv_obj_set_local_style_prop(lv_obj_t * obj, lv_style_prop_t prop,
//                                    lv_style_value_t value, lv_style_selector_t selector)
//   {
//       lv_style_t * style = get_local_style(obj, selector);
//       lv_style_set_prop(style, prop, value);        // ← 回傳值被丟棄
//       lv_obj_refresh_style(obj, selector, prop);    // ← **無條件執行**
//   }
//
// 它**不會**因為「新值 == 舊值」而提早返回（lv_style_set_prop 的 LV_RES_INV 被忽略）。
// 而 lv_obj_refresh_style() 會做：
//     lv_obj_invalidate(obj) ×2
//     lv_obj_mark_layout_as_dirty(obj)     ← 連帶把 **整個螢幕** 標為 layout dirty
//     lv_event_send(obj, LV_EVENT_STYLE_CHANGED)
// 最後一項對 label 會走進 lv_label_refr_text()（用 168px 字型重量測文字 + 重算自體尺寸）。
//
// ★ 最貴的是 lv_obj_align()：它是**三個**樣式寫入
//     LV_STYLE_ALIGN + LV_STYLE_TRANSLATE_X + LV_STYLE_TRANSLATE_Y
//   三者皆 LV_STYLE_PROP_LAYOUT_REFR，後兩者還帶 PARENT_LAYOUT_REFR
//   ⇒ 一次 align = 三次 refresh_style。
// ★ lv_label_set_text*() 同族：LVGL 會 free 舊字串再 malloc 新字串
//   ⇒ 逐幀呼叫 = 逐幀堆積配置（本機內部 SRAM 只剩 ~36 KB）。
//
// ⇒ 通則：**凡「值可能不變」的樣式／標籤寫入，一律先讀回、比較、才寫。**
//   這是本專案鐵律「先讀回、比較、才設定」在 LVGL 上的直接推論，
//   與 navi_show() 處理 HIDDEN 旗標是同一個道理（見 §37 的長註解）。
//
// ⚠ 為什麼 §37 的 9.3 分鐘實機驗證沒抓到這一族：
//   當時**沒有接車**，而 TeslaCarStatus::gear 預設 'P'（TeslaSerial.h:188）
//   ⇒ P 檔以外的分支（D/N 速度框、FSD 光毯、R 檔測距）從未在實機上執行過。
//   「在 P 檔不重啟」不等於「在 D 檔不重啟」。
// ============================================================================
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
//   實際座標才是 ground truth —— 不論該物件是被 lv_obj_set_pos 還是 lv_obj_align 定位，
//   只要它已經在目標位置上就不必再寫（寫了只是多一次 refresh_style）。
//   本檔所有容器的 pad 皆為 0（make_clean_box），故相對座標與設定值一致。
static inline void navi_set_pos(lv_obj_t* obj, lv_coord_t x, lv_coord_t y)
{
    if (!obj) return;
    if (lv_obj_get_x(obj) == x && lv_obj_get_y(obj) == y) return;
    lv_obj_set_pos(obj, x, y);
}

// ★★ 2026-09-23 §46 實機定案：比對欄位必須是 lv_obj_align 的**實際存放處**。
//   LVGL 8.3 的實作（lv_obj_pos.c）：
//       lv_obj_align(o, align, x, y)  ==  set_style_align(o, align) + lv_obj_set_pos(o, x, y)
//       lv_obj_set_pos → set_x/set_y → 寫入 **LV_STYLE_X / LV_STYLE_Y**（不是 TRANSLATE！）
//   本 helper 最早誤用 get_style_translate_x/y 做讀回比對 —— translate 永遠讀回 0，
//   而 offset 常非 0（如速度框的 y=8）⇒ 比對**永遠失敗** ⇒ 每幀 set_style_align
//   ⇒ 每幀 refresh_style（ invalidate×2 ＋ label 重量文字 ＋ layout dirty）。
//   實測（b20＋INVDIAG 探測）：D 檔穩定態每幀 3 次 invalidate、align 寫入 27 次/秒
//   ⇒ 全專案所有經 navi_align 定位的標籤都在逐幀重繪 —— 這是 §43 之後剩下的
//   「D 檔重繪風暴＋task_wdt 重啟」的真正根因。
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

// ============================================================================
// §71(b) 生產／調試面開關：HUD_DEBUG_UI（調試面）、HUD_AUX_BADGES（F6/F7 版面取捨）
//   旗標本體同預設值喺 src/HudFeatures.h（含「點解要預設 1」嘅教訓）。
// ============================================================================
#include "HudFeatures.h"

NaviUI g_NaviUI;
uint32_t g_navi_fullinv[NAVI_FULLINV_N] = {};

// 1. 動態全屏背景層 (R檔紅底 / N檔灰閃 / 加速白漸變 / 回收綠漸變)
static lv_obj_t* s_bg_layer = nullptr;

// 1.05 §91③：Model Y 車身背景圖（P 檔／充電介面专用，最底 layer）。
//   建立位置就在 s_bg_layer 之後、s_aeb_layer 之前 ⇒ z 序永遠喺所有內容之下。
static lv_obj_t* s_bg_car_img = nullptr;
static bool      s_bg_car_on  = false;

// 2. 遠光燈頂部藍色天幕／HIGH BEAM 字樣：§59（2026-09-25 使用者指令＋§3f 翻案）
//   已整組移除渲染 —— b26 bit4 實測第一程恆 1（車上自動遠光即「長開」），且
//   原廠語義已翻案（＝車門主/副駕側旗標，見 VERIFY_2026-09-24 §3f）。語義未
//   閉環前按「寧缺勿誤」零渲染消費者；p[26] 仍解碼並入 [TS$ PKT] 日誌（數據層）。
//   R 檔外框閃爍環保留：
static lv_obj_t* s_r_border_flash = nullptr;

// 3. 圖層 A: 正常駕駛狀態
static lv_obj_t* s_drive_layer = nullptr;

// D 檔：時速上下左右絕對置中 (168px 巨型數字 / 108px HOLD)
static lv_obj_t* s_speed_box = nullptr;
static lv_obj_t* s_speed_label = nullptr;
static lv_obj_t* s_kmh_label = nullptr;

// 數字滾動插值器（見 src/NaviRoll.h）。上限取 spec ranges.speed.max。
// 只用於「顯示連續變化的整數」，且一律在 update() 內以 millis() 手動積分，
// 不使用 lv_anim / lv_timer（本專案效能紅線）。
static NaviRoll s_speed_roll;   // s_speed_label：時速
static bool     s_speed_roll_init = false;

// P 檔：正常駐車版面 (§63④：300px 巨型電量（跟車速）+ 48px % 右側垂直置中 + PARKED 膠囊 + 時間·里程副文字)
static lv_obj_t* s_p_normal_box = nullptr;
static lv_obj_t* s_p_battery_val = nullptr;
static lv_obj_t* s_p_battery_pct = nullptr;
// 電量數字的「變更偵測器」。上限 100（SOC 百分比）。
// ★ 2026-09-22：**不做滾動**（使用者指定 P 檔電量直接顯示、取消 0→XX% 動畫）。
//   保留 NaviRoll 物件是為了它的兩個既有能力：① 只在值真的改變時才設 changed()
//   （效能紅線：禁止逐幀寫 label）② max=100 離群值防護。
//   做法是呼叫端每幀先 resync()（見 P 檔分支的說明），spec 登錄 rolling: false。
static NaviRoll s_soc_roll;
static bool     s_soc_roll_init = false;
static lv_obj_t* s_p_badge = nullptr;
static lv_obj_t* s_p_dot = nullptr;
static lv_obj_t* s_p_parked_lbl = nullptr;
static lv_obj_t* s_p_battery_sub = nullptr;
// ============================================================================
// §85 需求③（2026-10-09 用家：「P 檔／P 檔充電版面太奇怪、冇科技感」）：
//   新視覺元件一律用**小面積物件**，避免踩 §37 紅線（466×466 lv_arc／obj 寫一次
//   ＝全螢幕重繪 27–35 ms，逐幀寫必當機）。
//   · P 檔：SOC 分段能量條 12 格（26×8/格，只在「填滿格數」變化時寫）。
//   · 充電：能量流動三粒點（12 px，250 ms 相位，只在相位變化時寫）。
// §91②（2026-10-10 用家：「框加入充電流水線的動畫效果／中間加入閃電符號／
//   時間顯示縮少／充電量百分比縮少／充電框加粗／改為上方為 0%」）升級：
//   · 流水：3 粒橫排廢，改做 6 粒**沿環 chased**（10 px，喺 18 px 帶中心 r=224），
//     12 格圓周／250 ms 步进 ⇒ 3 s 一圈。節拍同 §85 完全一樣（每 250 ms 一次失效
//     ＝全幀推送一次），**冇新增刷新成本**；圓周座標喺建立段用 cosf/sinf 預算入
//     `s_charge_flow_slot[]`，更新段只讀表 ⇒ 逐幀零三角函數（同 §88 箭嘴同一手法）。
//   · 閃電：自畫 `lv_draw_line` 三段（**唔准 polygon**——§75s 非凸崩潰紅線），
//     68×104 細盒、只有顏色／有冇入電先失效。
//   · 字級：時鐘 uni_105→**uni_80**（新烘，line box 59）、SOC 270→uni_166（121，
//     §91③ 再收做 uni_105 ⇒ 166 已唔入映像，見下面 Hero 段）。
// ============================================================================
static lv_obj_t* s_p_seg[12] = {nullptr};
static int       s_p_seg_filled = -1;      // 已填格數快取（-1＝尚未寫過）
static lv_obj_t* s_charge_flow[CHARGE_FLOW_N] = {nullptr};
static int       s_charge_flow_phase = -1; // 亮點相位快取（-1＝未入電／靜態；建立段已按靜態態摆好）
// §91② 圓周 12 格嘅**盒左上角**座標（建立段預算；r = 233 − 18/2 = 224 = 帶中心）
static lv_point_t s_charge_flow_slot[CHARGE_FLOW_SLOTS];
static bool      s_charge_flow_slot_ready = false;
static lv_obj_t* s_p_loading_box = nullptr;
static lv_obj_t* s_p_loading_arc = nullptr;
static lv_obj_t* s_p_loading_lbl = nullptr;
static lv_obj_t* s_p_loading_sub = nullptr;

// P 檔：充電專屬版面 (綠色呼吸環 + 168px 電量 + 充電功率 + 剩餘時間)
static lv_obj_t* s_p_charging_box = nullptr;
static lv_obj_t* s_arc_charging = nullptr;
static lv_obj_t* s_charge_val_label = nullptr;
// §82c（2026-10-08 用家實車拍板）：充電 Hero 嘅「%」整條刪除——
//   大細字混排（uni_297 + montserrat_48）嘅 y_pct 補償式永远對唔齊基線，
//   實車回報「97 同 % 走位」；小程序充電畫面 SOC 亦只顯示數字。
static lv_obj_t* s_charge_spec_label = nullptr;
// §82d：s_charge_time_row（flex row）真刪——時間升做頂帶、里程獨立底帶，冇共排物件
static lv_obj_t* s_charge_range_lbl = nullptr;
static lv_obj_t* s_charge_clock_lbl = nullptr;   // §82d：時鐘「HH」（uni_105）
static lv_obj_t* s_charge_clock_lbl2 = nullptr;  // §82d：時鐘「MM」
static lv_obj_t* s_charge_clock_dot1 = nullptr;  // §82d：冒號上點
static lv_obj_t* s_charge_clock_dot2 = nullptr;  // §82d：冒號下點
static int       s_charge_ring_soc = -1;   // 進度環快取（-1 = 未寫過；只准喺變更時寫）
// §91②：中軸閃電符號（自畫 line，顏色／可見度喺更新段先寫一次，寫完先 invalidate 細盒）。
//   `s_charge_bolt_opa==0` ⇒ draw cb 直接唔畫（未入電＝唔講「緊喺充電」）。
static lv_obj_t* s_charge_bolt = nullptr;
static lv_color_t s_charge_bolt_col = LV_COLOR_MAKE(0x00, 0xE6, 0x76);
static lv_opa_t  s_charge_bolt_opa = 0;

// §75h（2026-10-06，需求①）：進入「充電版面」嘅唯一判準，AP 膠囊上移同主視圖分派共用。
//   舊寫法 `(car.isChargingPlugged || car.isChargingNow)` 入唔到充電版面：
//     ① `isChargingPlugged` 喺 §65 已否證（TS$ 冇插槍載體，恆 false）；
//     ② `isChargingNow` 要車主落 `~CHG=<byte>:<bit>` 先會郁（§75g）。
//   ⇒ 未鎖定載體時，充電 UI 結構上永遠睇唔到，需求① 無法喺車上驗證。
//   新判準改用「官方 `BMS_uiChargeStatus` 非零域（1–5）」作為**有充電語意**嘅證據，
//   但只夠讓畫面入場；畫面文字仍按已證程度分派（"CHARGING" 只由 §75g 載體驅動，
//   b37 只承載 COMPLETE／STOPPED 呢兩個有同載體實證嘅宣稱）。
static inline bool charge_view_active(const TeslaCarStatus& car) {
    return car.isChargingNow || (car.chargeStatusCode >= 1u && car.chargeStatusCode <= 5u);
}

// R 檔：§84 起主視覺為車速（uni_270 白字 + km/h 標籤）；raw76 無測距欄位
//        §87⑥：「REV | n km/h」膠囊已整條真刪（見建立段 tombstone）
static lv_obj_t* s_r_reverse_box = nullptr;
static lv_obj_t* s_r_dist_label = nullptr;
static lv_obj_t* s_r_unit_label = nullptr;
// §87：s_r_speed_pill / s_r_pill_rev / s_r_pill_spd 三個靜態指針連同物件一併真刪
//       （§71(d) 先例：結構上重複＋幾何上無位嘅物件要刪，唔留恆隱藏死碼）。
static lv_obj_t* s_r_corner_l = nullptr;
static lv_obj_t* s_r_corner_r = nullptr;

// ============================================================================
// ★ 2026-09-25 §62c（R2）：D 檔速度數字「tile 合成 + raw copy」快速路徑
// ----------------------------------------------------------------------------
// R1 實測（b121，D/30 恆速 20s ＋ 1Hz ±1 滾動 40s）：恆速時 dflush=0（閒置零成本），
//   每一次 ±1 數字變化 = 恰好一次渲染 + 一次 flush，髒區 = label 新舊雙包圍盒
//   （§61b 300px 下 ≈15–16 萬 px），且 LVGL 對 300px 4bpp 字形逐像素 lv_color_mix。
//   §62a 裁定：渲染回合越長、無 vsync 的多區推送＝撕裂窗口。
// R2 對策：把數字繪製從「label 排版＋4bpp 混合」換成——
//   ① CPU 端把字形 mask（flash XIP，lv_font_get_glyph_bitmap）經 16 級 565 LUT
//      合成進 PSRAM strip 緩衝（LUT 值＝lv_color_mix(color, black, n*17)，
//      與 label 繪字在同一個純黑底上逐像素**位元相同**）；
//   ② LVGL 側用 lv_img（LV_IMG_CF_TRUE_COLOR、無遮罩／無變換／OPA COVER）
//      整行 lv_memcpy 進渲染緩衝（lv_draw_sw_img.c TRUE_COLOR 快路徑）；
//   ③ 每次只失效「新舊已繪區聯集」單框。
// 佈局與 label 完全同位：x 累加用 lv_font_get_glyph_width(含 kern class)、
//   置中 off 复刻 label 實際座標（见 speed_tiles_off：(466−w)/2 − (233−ADVMAX)）。
//   任何前提不滿足（kern 越界／字框重疊／PSRAM 配置失敗／MPH／三位數／
//   光毯顯現／HOLD／10 以下）→ 回落 label 路徑，「寧缺勿誤」（§57 教訓）。
// ============================================================================
static lv_obj_t*        s_speed_img = nullptr;      // strip 影像（預設隱藏）
static lv_img_dsc_t     s_speed_img_dsc;
static uint16_t*        s_speed_strip = nullptr;    // PSRAM：2×ADVMAX × LH 的 565 緩衝
static lv_coord_t       s_tile_advmax = 0;          // 全數字對中最大 advance
static lv_coord_t       s_tile_lh = 0;              // line box 高度（uni_297＝216；mont_300 時代＝214）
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
    const uint8_t* map = lv_font_get_glyph_bitmap(&lv_font_uni_270, (uint32_t)('0' + digit));
    if (map == nullptr) return;
    const lv_coord_t gx = x0 + g->ofs_x;
    const lv_coord_t gy = (s_tile_lh - lv_font_uni_270.base_line) - g->box_h - g->ofs_y;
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
            // 側邊距）必須與 LVGL 同式：lv_color_mix(color, dst, n*17)
            if (dst[px] == 0) dst[px] = lut[nib];
            else {
                lv_color_t dd; dd.full = dst[px];
                dst[px] = lv_color_mix(s_tile_fg, dd, (uint8_t)(nib * 17)).full;
            }
        }
    }
}

// 前置驗證全過才啟用；任何一項不過＝s_tiles_ready 保持 false（走 label）
//   label 置中數學（复刻用）：obj.x1 = (466 − w)/2（lv_obj center layout，向下取整），
//   影像 x1_img = (466 − stride)/2 = 233 − ADVMAX ⇒ off = (466 − w)/2 − (233 − ADVMAX)。
static inline lv_coord_t speed_tiles_off(lv_coord_t w)
{
    return (466 - w) / 2 - (233 - s_tile_advmax);
}

#define TILES_DISABLE(reason) do { \
    Serial.printf("[TILES] \u00a762c DISABLED (%s) \u2192 label path\n", reason); \
    s_tiles_ready = false; return; } while (0)

static void speed_tiles_init(void)
{
    const lv_font_t* f = &lv_font_uni_270;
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
    // LUT：與 label 在純黑底逐像素 lv_color_mix(color, black, n*17) 完全同式
    s_tile_fg = lv_color_white();
    for (int n = 0; n < 16; n++)
        s_tile_lut[n] = lv_color_mix(s_tile_fg, lv_color_black(), (uint8_t)(n * 17)).full;
    // 幾何驗證：每個 pair simulate label 佈局，檢查兩字框都在 strip 界內。
    //   ⚠ Montserrat 數字非等寬，相鄰字框可重疊（例：11）——這**不是**拒絕條件：
    //   LVGL label 本来就是 a→b 依序把 mask 混合進同一畫布（a 的像素在 b 的
    //   透明處保留、不透明處被覆蓋），本模組同序合成 ⇒ 重疊仍逐像素等價。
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
    // §63②：黑底改为 chroma-key 透明（key=純黑，見 lv_conf.h），消除對指揮燈弧
    //   末端（x≈32..60／406..434）與 accel/regen 底色漸層的遮擋；label 路徑本來
    //   就無黑底，此舉令 tile 路徑與其在任何底色下逐像素一致。
    s_speed_img_dsc.header.cf = LV_IMG_CF_TRUE_COLOR_CHROMA_KEYED;
    s_speed_img_dsc.header.w = (uint32_t)stride;
    s_speed_img_dsc.header.h = (uint32_t)s_tile_lh;
    s_speed_img_dsc.data_size = (uint32_t)bytes;
    s_speed_img_dsc.data = (const uint8_t*)s_speed_strip;
    lv_img_set_src(s_speed_img, &s_speed_img_dsc);   // auto-size＝header 尺寸（同下 set_size）
    lv_obj_set_size(s_speed_img, stride, s_tile_lh);
    lv_obj_align(s_speed_img, LV_ALIGN_CENTER, 0, 3);      // 與 s_speed_label 完全同框
    lv_obj_add_flag(s_speed_img, LV_OBJ_FLAG_HIDDEN);
    s_tiles_ready = true;
    Serial.printf("[TILES] \u00a762c ENABLED advmax=%d lh=%d strip=%dx%d (%u KB PSRAM)\n",
                  (int)s_tile_advmax, (int)s_tile_lh, (int)stride, (int)s_tile_lh,
                  (unsigned)(bytes / 1024));
}

// 數字有變才合成＋失效；與 s_speed_roll 共用 §43 節奏
static void speed_tiles_render(int shown)
{
    if (!s_tiles_ready || shown < 10 || shown > 99) return;
    char buf[4];
    lv_snprintf(buf, sizeof(buf), "%d", shown);
    if (strcmp(buf, s_tile_txt) == 0) return;                     // 零寫入零失效
    const lv_coord_t stride = s_tile_advmax * 2;
    const lv_font_t* f = &lv_font_uni_270;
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

// FSD 3D 立體引導軌跡系統 (半透明梯形光毯 + 兩側霓虹光軌 + 5道橫向距離標尺)
#define FSD_SAMPLES 20
static lv_point_t s_fsd_pts_c[FSD_SAMPLES + 1];
static lv_point_t s_fsd_pts_l[FSD_SAMPLES + 1];
static lv_point_t s_fsd_pts_r[FSD_SAMPLES + 1];
static lv_point_t s_fsd_cross_pts[5][2];
// §88（2026-10-09，用家：「光毯尾部加入方向箭頭」）：尾部箭嘴錨點。
//   [0]=頂、[1]/[2]=前排兩翼、[3]/[4]=後排兩翼（後排再長一格 ⇒ 「»」方向感）。
//   喺 `updateFsdGeometry` 一併算好（每次幾何變更先算），繪製端只讀 5 個點 ⇒
//   每幀零三角函數；圓幕裁剪嘅回溯都放喺度，唔喺 draw cb 度逐幀搜索。
static lv_point_t s_fsd_arrow[5];
static bool       s_fsd_arrow_valid = false;

static lv_obj_t* s_fsd_carpet = nullptr;
static bool s_fsd_is_r = false;
// P2: 光毯淡入淡出 — 0..255 積分變數，切換時 ±步進而非硬切 hidden 旗標
static uint8_t s_fsd_opa = 0;
// 幾何已重算、需重繪（舵角變更但透明度已滿時，仍須 invalidate 才看得到新軌跡）
static bool s_fsd_geom_dirty = false;
// 光毯幾何上次重算的時間（§43 節流用；0 = 尚未重算過）
static uint32_t s_fsd_last_upd_ms = 0;
// 上一幀已失效的光毯條帶（§43：新舊取聯集，否則舊條帶會留殘影）
static lv_area_t s_fsd_dirty_prev = {0, 0, -1, -1};
// §75c 自適應節拍的目前值（300/600/1200 ms）。§75i 量測面要同讀呢個數先至分得出
//   「數字慢係因為本幀畀光毯重繪塞死」定「係滾動器追得慢」，故由 function-local
//   升到檔層；行為完全不變（只有 §75c 嗰段喺度讀寫）。
//   ⚠ BASE/MAX 一齊升檔層：如果留返 function-local const，檔層初值就得抄一次 300，
//     是「改一處忘一處」嘅漂移源頭。
// ★ §86②（2026-10-09，用家：「倒車時會 hang 機／光毯還是卡，有冇其他方案」）：
//   「節拍目標」同「退避門檻」原本係同一個數（300），呢個耦合係光毯喺 R 檔卡嘅
//   第二個元兇——用家真正轉舵嗰段，300 ms 先補一格的彎度（一格一格），而 150 ms
//   先至係渲染鏈實際負擔得起嘅節奏（光毯靜態幀 60–85 ms、變更幀 143–227 ms，
//   §75j 取證）。而家拆開：
//     · FSD_MIN_UPDATE_MS_BASE = 150 ⇒ 有得畫就尽量畫（跟手、同 §85④ 插值一齊用
//       先會「流暢」；舊 300 係用「唔郁」換流暢度，得不償失）。
//     · FSD_BACKOFF_GAP_MS = 300     ⇒ 退避訊號門檻維持 §75l 嘅結論：**唔准低於光毯
//       幾何幀本身嘅地板成本**（~245 ms），否則「畫緊光毯」會被誤判成渲染鏈塞死，
//       cad 釘死 600/1200（§75l 教訓）。即係話退避照舊要真·塞死先觸發。
//   ⚠ 呢個拆分只解決「跟手度」；R 檔嘅**卡**主要靠 §86① 嘅舵角噪音閘（停等零重繪）。
static const uint32_t FSD_MIN_UPDATE_MS_BASE = 150;
static const uint32_t FSD_MIN_UPDATE_MS_MAX  = 1200;
static const uint32_t FSD_BACKOFF_GAP_MS     = 300;
static uint32_t s_fsd_min_update_ms = FSD_MIN_UPDATE_MS_BASE;

#if HUD_DEBUG_UI
// ============================================================================
// §75i（需求②嘅量測面）：車速「資料到 → 畫面跳數」延遲計數器
// ----------------------------------------------------------------------------
// 為什麼要寫喺固件而入面：用家回報「<=15 km/h 有時慢半秒」，而現有 `[UI]` 行（2 s
// 一次）印嘅係 `car.speed`＝**原始資料**，唔係畫面實際顯示嘅值 ⇒ 冇任何一行 log 可以
// 證明「跳數慢幾多毫秒」。逐幀印「顯示值變更」雖然直接，但一次變更 = 一次 USB 寫入，
// 量測手本身會拖慢被測對象（光毯段幀已經好慢），所以改做**純計數**：
//   段（episode）＝「目標變咗」到「顯示值追返齊」之間嘅時段；
//   每段收結時記下 `now - 段起點`（= 使用者看到啱數嘅時刻 − 資料變嘅時刻）。
// ⚠ 段起點必須用 **`car.lastUpdateMs`（資料抵達嘅時刻）**，唔准用「本幀嘅 now」：
//   b242 枱架第一次量到 `lag=0` 但 fps 只有 1.5–2.0，暴露咗用幀計時嘅盲點——
//   §75 補步距之后滾動器喺慢幀下一幀就追齊（roll 分量真的 = 0），於是「資料喺度等
//   緊下一幀」呢一段完全唔見，判詞會把「渲染 loop 1.5 fps」呢個真凶讀成「零延遲」。
//   用資料抵達時刻做起點，先至係用家眼裡嘅端到端延遲（＝佇列等待 + 滾動）。
// ★ §75k（2026-10-06）：`lag`（抵達→模型追齊）加 `p`（幀距）仍然**唔等於**用家見到
//   嘅延遲，因為「模型追齊」≠「像素上屏」。b244 嘅教訓：§75j 把光毯幾何讓一幀之後 `p`
//   冇變（221→235 ms）⇒ 用呢兩個數去推「上屏時間」係猜。故加第三條**直測**：
//     `q` = 數字 label 寫入嗰一刻（零點取該幀資料抵達時刻）→ 嗰個數真係推完上屏
//     （flush 尾區 `lv_disp_flush_ready`）嘅毫秒數。呢個先係用家眼裡嘅端到端延遲。
//   呼叫端：NaviUI 寫 label ⇒ mark；main.cpp 幀完成 ⇒ pixel。兩者純計數、零 USB 寫入。
// ★ b250 直測修正常態（`hw_speed_lag --settle 34` 清走開機風暴，逐窗 raw log）：`q` 係**雙峰**。
//   已連結嘅**行車**窗：高車速 `q≈80–127 ms`、低車速（有光毯）`q≈228 ms`，S7/S8 全綠 ⇒ 半秒
//   **唔喺行車路徑**；`>500 ms` spikes 只出現喺**未連結**（開機／連結翻轉）時嘅 `connectTransmitter()`
//   阻塞＋§45.8 每 5 s 主動掃描風暴（`pScan->start(3)`，TeslaSerial:2003/2163；`isLinked` 要 12 s 內
//   有 data 先壓到掃描，:1988）。低−高個差＝光毯幀重繪成本（§60／§67 full_refresh 地板）＋FSD 退避
//   `cad`→600，唔係滾動計數器 ⇒ 再削低車速要削光毯幀成本，而呢個受制於 §67（唔准為削延遲關撕裂）。
// 出廠版（HUD_DEBUG_UI=0）呢段完全唔進映像 ⇒ 產品行為逐位元不變。
// ============================================================================
static int      s_lag_i_last_raw  = -1;    // 上幀目標時速（effective，含 mph 換算）；-1 = 未收過資料
static uint32_t s_lag_i_seg_start = 0;     // 0 = 目前收斂（冇未收結段）
static uint32_t s_lag_i_sum_ms    = 0;
static uint32_t s_lag_i_max_ms    = 0;
static uint16_t s_lag_i_n         = 0;
static uint16_t s_lag_i_trail_max = 0;     // 目前段內最大落後格數（視覺上「差幾個數」）
static uint32_t s_lag_i_tick_prev = 0;
static uint32_t s_lag_i_tick_max  = 0;     // 本窗口內 `NaviUI::update()` 之間最大間隔
// §75k：資料抵達 → 上屏（真・端到端）
static uint32_t s_lag_i_pix_src   = 0;     // 等待上屏嗰個數字所屬幀嘅抵達時刻
static bool     s_lag_i_pix_wait  = false;
static uint32_t s_lag_i_pix_max   = 0;
static uint32_t s_lag_i_pix_sum   = 0;
static uint16_t s_lag_i_pix_n     = 0;

// ⚠ 為什麼要單獨量 update 間距：b243 枱架量到 `lag=36ms` 但 `fps=0.5..1.0`，兩者互相
//   矛盾 ⇒ 真相係 BLE 注入同渲染喺**同一個 iteration** 被排空（decode 先、update 後），
//   所以「資料抵達→本幀畫出」根本只包含幀內幾十毫秒，而真正嘅等待發生喺「上一幀到
//   下一幀」之間。呢個計數器把幀距直接擺落 `[UI]` 行，先至分得開「滾動慢」定「loop 慢」。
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
// open_ms 係「未收結段已經飄咗幾耐」——呢個先係用家講「慢半秒」嗰種情況：
// 目標一直變、滾動器一直追唔到，段永遠收唔到結。
// §75k：數字 label 寫入 ⇒ 記低「佢屬於邊一幀資料」，等 flush 完成先結算。
void naviui_speed_lag_mark_75i(uint32_t arrival_ms)
{
    s_lag_i_pix_src  = arrival_ms;
    s_lag_i_pix_wait = (arrival_ms != 0);
}

// §75k：一幀推完（`lv_disp_flush_ready` 之前）呼叫。只喺「真等到數字」先計，
//   冇等數字嘅幀（例如純呼吸點）唔應該污染分佈。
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

// ============================================================================
// §86③（2026-10-09）：光毯繪製成本**直測**面
// ----------------------------------------------------------------------------
// 點解要加：`[UI]` 行得悉「有光毯嘅幀 143–227 ms、冇光毯嘅幀 53 ms」，即光毯本體
// 每幀食 90–170 ms，但**食喺邊一組圖元**從來只係推測（20 個梯形？65 條線？定 130 個
// 圓帽？）。下一刀要削邊（削段數／削 round cap／削標尺）冇數就係亂猜，而用家嘅要求
// 係「有證據先改」。
// 做法：喺 `fsd_carpet_draw_cb` 五組圖元各自 `micros()` 包一圈，只累加唔印；
//   `main.cpp` 嘅 2 s 診斷窗讀一次並清零 ⇒ `[FSD86] cb=… quad=… edge=… ctr=… rul=… arr=… clip=…`。
//   §88 加 `arr=`：尾部方向箭嘴獨立一組——新圖元嘅成本要同舊條數分開計，先至答得到
//   「加咗箭嘴會唔會更卡」，唔係靠「應該好平」嘅直覺。
// ⚠ 代價：每幀 ~9 次 `micros()`（每幀本身 100 ms 以上）⇒ 量測手可忽略。
// ⚠ 出廠版（HUD_DEBUG_UI=0）成段唔進映像，行為逐位元不變。
// ============================================================================
#if HUD_DEBUG_UI
static uint32_t s_fsd86_cb_n    = 0;
static uint32_t s_fsd86_us_quad = 0;
static uint32_t s_fsd86_us_edge = 0;
static uint32_t s_fsd86_us_ctr  = 0;
static uint32_t s_fsd86_us_rul  = 0;
static uint32_t s_fsd86_us_arr  = 0;   // §88：尾部方向箭嘴（4 條 line）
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

// 讀出並清零（一個窗口 = 一段取證）；µs→ms、px→kpx 方便同 `[UI]` 嘅 fps 對帳。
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
#endif  // HUD_DEBUG_UI


// BLE 連線除錯面板的轉譯函式（定義於本檔後段，此處先宣告供 update() 呼叫）
static void naviui_render_ble_debug(uint32_t now);

// BLE 連線除錯面板（2026-09-20）。內容為多行文字，只在整塊字串改變時才更新。
static lv_obj_t* s_ble_dbg_box = nullptr;
static lv_obj_t* s_ble_dbg_label = nullptr;
// 上一幀的面板文字，用於「內容真的變了才 set_text」的髒矩形防護
static char  s_ble_dbg_last[512] = {0};

// ----------------------------------------------------------------------------
// 版本 + 建置編號（2026-09-22 新增）
// ----------------------------------------------------------------------------
// 來源是映像內的 app_desc.version 欄位，由 scripts/version_stamp.py 在**建置後**
// 寫入，格式 `<version>+b<build>`（例如 `1.0.0+b12`）。
//
// 為什麼讀 app_desc，而不是在程式碼裡寫死一個字串常數：
//   ① 寫死常數 ⇒ 每次改版都要動程式碼；而且建置編號無處可放（它每建置一次 +1）。
//   ② app_desc.version 位於**固定偏移 0x30**，可在建置後原地覆寫，
//      **映像大小完全不變**，內容指紋也能精準排除它（tools/diff_blocks.py）。
//   ③ 它是 ESP-IDF 的標準欄位 ⇒ 主機端 `python3 scripts/version_stamp.py --read`
//      讀得到，不必自創格式。
//
// ⚠ 為什麼用 static 快取：該欄位在執行期不會改變，沒必要每次重新讀取。
//   本函式位於逐幀路徑（update → naviui_render_ble_debug，內部限速 1 秒一次），
//   遵守本專案「先讀回、比較、才設定」的效能紅線。
static const char* naviui_fw_version() {
    static const char* s_ver = nullptr;
    if (s_ver == nullptr) {
        const esp_app_desc_t* d = esp_ota_get_app_description();
        s_ver = (d != nullptr && d->version[0] != '\0') ? d->version : "unknown";
    }
    return s_ver;
}


static lv_obj_t* s_drive_mode_box = nullptr;    // §55 R7 驅動模式徽章（C/S/I）
static lv_obj_t* s_drive_mode_label = nullptr;

// AP 自動輔助接管警告
static lv_obj_t* s_ap_warning_box = nullptr;

// 檔位與狀態 (底部單一檔位徽章)
static lv_obj_t* s_gear_box = nullptr;
static lv_obj_t* s_gear_label = nullptr;

// §85①（2026-10-09 用家：「檢查仲有咩地方會顯示 alert message，全部取消」）：
//   舊「車門/BSM 文字膠囊」（s_door_warning_box + label + 呼吸紅點）整條退場。
//   資訊並無損失：車門 = 6 區紅弧 s_arc_door_*；BSM = §85⑧ 紅漸變帶 + 弧；
//   胎壓 = 四角膠囊（見下）；AP = §85⑩⑪ 圓框閃動／頂帶。
// §85⑥（同批）：胎壓四角由「16px 灰文字 Bar 讀數」重新設計成**膠囊**：
//   [FL][36][PSI] 三段式，正常＝暗膠囊灰邊；過低/車機硬警旗＝紅膠囊 + 500ms 閃動；
//   過高＝琥珀膠囊常亮。數值口徑仍係 raw×0.025 Bar（§65/§74 四證），
//   只在**顯示層**換算成 PSI（×14.503774，四捨五入取整），門檻照用 Bar 原值
//   （<2.5 Bar ≈ 36 PSI／>3.2 Bar ≈ 46 PSI），零換算誤差。
static lv_obj_t* s_tpms_cap[4]    = {nullptr, nullptr, nullptr, nullptr};  // 膠囊底
static lv_obj_t* s_tpms_code[4]   = {nullptr, nullptr, nullptr, nullptr};  // FL/FR/RL/RR
static lv_obj_t* s_tpms_val[4]    = {nullptr, nullptr, nullptr, nullptr};  // PSI 數值
static lv_obj_t* s_tpms_unit[4]   = {nullptr, nullptr, nullptr, nullptr};  // "PSI"

// §82（2026-10-08 小程序 ground truth 對帳新增顯示群組）：限速牌＋超速閃爍＋車內外溫度。
//   呢三項 raw76 一路解到（TeslaSerial.h 欄位齊），但舊 NaviUI 從未建過對應 label
//   （grep 證實 speedLimit/speeding/TempC 零匹配）⇒ 由零起，跟小程序同款內容補完。
//   擺位：頂部中軸真空區——四角落胎壓（±128,±128）之間 x±90 無物件，
//   最遠繪製像素 r≈192 < 215 安全半徑。全部 hidden 預設、write-only-on-change。
static lv_obj_t* s_limit_label = nullptr;
static lv_obj_t* s_temp_label = nullptr;
static lv_obj_t* s_light_label = nullptr;   // §82 車燈指示（§83 起只留 FOG 文字）
static int s_light_last_pack = -1;          // bit2=HI bit1=LO bit0=FOG；-1＝未寫過
static lv_obj_t* s_light_arc[3] = {nullptr, nullptr, nullptr}; // §84 車燈上方 90° 弧（3 段：HI 藍漸變／LO 灰白實）
static lv_obj_t* s_brake_ring = nullptr;    // §83 煞車邊框環（踩煞紅框；§84 粗細=減速度）
static int16_t  s_limit_last = -1;         // 上次顯示嘅限速值（-1＝隱藏）；改變先重寫
static bool     s_limit_flash_on = false;  // 超速閃爍相位（紅白交替）
static uint32_t s_limit_flash_tick = 0;    // 上次轉相時間（lv_tick_get ms）
static int8_t   s_temp_in_last = INT8_MIN;  // 上次車內溫度整數 °C
static int8_t   s_temp_out_last = INT8_MIN; // 上次車外溫度整數 °C

// §54（2026-09-23）流暢度：§4D-候選②「加速／回收背景漸變改小面積」。
//   舊實作把 amber/green 畫在 s_bg_layer（466×466）⇒ 每次狀態跨越＝一次整屏失效
//   （§51 實測 bg 為全屏失效最大單一來源）。實測單次全屏 flush 27–170 ms，
//   而底部條帶 466×16 僅佔全幀畫素 ~3.4%。原版 V3.23 亦無整屏呼吸背景（§4D-1）。
static lv_obj_t* s_effort_bar = nullptr;
static uint8_t s_effort_state = 0;  // 0 隱藏 / 1 加速(琥珀) / 2 回收(綠)
// §85①：AP 文字膠囊（PAY ATTENTION / APPLY STEERING / AP IS QUITTING / TAKE OVER NOW /
//   AP SUSPENDED）整條退場 —— 分派語義改由視覺層表達（⑩ 藍閃圓框、⑪ 琥珀退出提醒、
//   下方 s_ap_warning_box 紅帶、⑫ AEB 紅背景）。
// §85⑫（2026-10-09 用家：「AEB 預警，背景變紅色」）：整片 466 圓背景層，
//   紅→近黑垂直漸變，只喺 fcwWarning 分級跨越／脈動相位變更先寫 bg_opa。
//   ⚠ 效能：全屏物件每次寫 opa＝一次整幀推送（§51/§71(c) 口徑），故此層
//   只喺 AEB 情境存在（罕見、短促），閒時 bg_opa=TRANSP 且 HIDDEN，零寫入。
static lv_obj_t* s_aeb_layer = nullptr;

// ★ §90（2026-10-09，用家：「加速踏板改為下半屏漸變綠色」）：油門開度由能耗條寬度
//   **改嫁**下半屏綠色漸變層。466×233 @ BOTTOM_MID(0,0)，垂直漸變「黑（屏中心）→ 綠（屏底）」，
//   底下就是純黑（D 檔 `s_bg_layer` 恒 TRANSP），所以「把綠色乘上開度」嘅不透明填充視覺上
//   等同半透明疊加，却行到 LVGL 嘅純填充快路徑（§47 同一招）。
//   ⚠ 效能紅線：呢個層一改寫就係一次整幀推送（§51 口徑），故踏板 0..255 先量化成
//     **5 級**、再加 120 ms 節流（只有「熄」即時放行），閒時 HIDDEN ⇒ 零寫入。
//   ⚠ z-order：一定要喺 s_aeb_layer 之後、其他內容之前建立（見 init()），否則會盖住字。
static lv_obj_t* s_pedal_layer = nullptr;

// 儀錶外圈指示光弧 (AP 藍環、轉向綠弧、6區車門紅弧、左右盲區琥珀色實心弧)
static lv_obj_t* s_arc_ap = nullptr;
static lv_obj_t* s_bsm_arc_l = nullptr;
static lv_obj_t* s_bsm_arc_r = nullptr;
// ============================================================================
// §85 需求⑧（2026-10-09 用家：「BSM 改為紅時漸變」）：
//   466×466 lv_arc 本身食唔到漸變（LVGL 8 嘅 arc 無 bg_grad），而 §37 紅線又唔准
//   逐幀動畫大弧 ⇒ 改用「細面積漸變帶」疊喺弧旁邊：每側一個 72×280 嘅自繪物件，
//   由屏緣向內 6 條帶遞淡（LVGL 只用矩形漸變，逐條 lv_draw_rect 一定係凸形，
//   唔觸犯 §75s 非凸多邊形崩潰紅線）。帶體強度 s_bsm_band_* 只喺變化 ≥25 先失效重繪。
// ============================================================================
static lv_obj_t* s_bsm_band_l = nullptr;
static lv_obj_t* s_bsm_band_r = nullptr;
static uint8_t   s_bsm_band_l_v = 0;   // 0 = 隱形
static uint8_t   s_bsm_band_r_v = 0;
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

// 開機自檢時間戳
static uint32_t s_boot_time = 0;

static void fsd_carpet_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * draw_ctx = lv_event_get_draw_ctx(e);
    // P2: 全域淡入淡出閘門 — 光毯整體透明度 0 時直接不繪製（不依賴 hidden 旗標，才能漸隱）
    if (s_fsd_opa == 0) return;
    // §86③：四組圖元逐組計時（只累加，印由 main.cpp 2 s 窗口做）
#if HUD_DEBUG_UI
    const uint32_t t86_t0 = micros();
    uint32_t t86_a = 0, t86_b = 0, t86_c = 0;   // §88：rul/arr 用局部 cumulative（t86_rul/t86_all）
#endif

    // 以 255 為基準把既有常數透明度等比縮放，維持原本的視覺層次
    //   D 檔航向：bg LV_OPA_20 (51/255)、R 檔倒車：bg LV_OPA_30 (76/255)
    //   edge LV_OPA_90、center LV_OPA_70
    uint16_t scale = s_fsd_opa;  // 0..255
    auto scale_opa = [scale](lv_opa_t base) -> lv_opa_t {
        uint32_t v = ((uint32_t)base * scale + 127u) / 255u;
        return (lv_opa_t)(v > 255u ? 255u : v);
    };

    lv_draw_rect_dsc_t draw_dsc;
    lv_draw_rect_dsc_init(&draw_dsc);
    // §84（2026-10-09）：光毯沿行車方向**由深到淺**漸變 — 近車身最濃、越遠越淡。
    //   段序 i=0 恆為近端（R 檔坐標系已喺 updateFsdGeometry 反轉過），逐段線性降透明度。
    // ★ §90（2026-10-09，用家：「漸變效果改為 100% - 50%」）：遠端唔再「淡到睇唔見」，
    //   一律收返成 **近端 × FSD_FAR_PCT%**。舊值係各組自己寫死遠端（底帶 80→8＝10%、
    //   邊線 235→45＝19%、標尺 240→55＝23%）⇒ 條毯遠半截直接消失。而家近端峰值一個都
    //   冇改（§84「近→遠遞淡」嘅層次照守），只把尾端抬到 50%：底帶 80→40／R 110→55、
    //   邊線 235→117、標尺 240→120。要改返成「絕對 255→128」就改呢個百分比同近端峰值。
    const uint8_t FSD_FAR_PCT = 50;
    const lv_opa_t opa_near = s_fsd_is_r ? 110 : 80;   // 近端（D 舊值 51 / R 76 → 加大）
    const lv_opa_t opa_far  = (lv_opa_t)((uint32_t)opa_near * FSD_FAR_PCT / 100u);
    const lv_color_t carpet_col = s_fsd_is_r ? lv_color_make(255, 30, 56)
                                             : lv_color_make(0x00, 0xD2, 0xFF);
    draw_dsc.bg_color = carpet_col;

    // 1. 半透明多邊形光毯
    // ★ §75s（2026-10-06）：呢度**唔准**合併成「一條 42 點封閉輪廓」去削幀成本。
    //   試過、上機崩潰：LVGL 8.3 嘅 `lv_draw_sw_polygon` 只對**凸**多邊形正確
    //   （佢逐行用 `i_next_left = i_prev_left + 1`／`i_next_right = i_prev_right - 1`
    //   推遮罩，靠 `mask_cnt == point_cnt` 收工；非凸／自交嘅彎帶會一直加 mask 而
    //   `mask_cnt` 唔齊 ⇒ `mp_next` 寫出 `point_cnt` 份嘅 mem_buf 之外 ⇒ 函數指標被
    //   寫爆）。b258 枱架實測：注入 17.9 幀/秒＋舵角掃描 ⇒ Core 0
    //   `Guru Meditation (InstrFetchProhibited)`，backtrace 死喺
    //   `fsd_carpet_draw_cb` → `lv_draw_polygon` → `lv_draw_sw_polygon` → `draw_bg`，
    //   同一條 backtrace 重複 5 次（5 次重啟）。光毯帶係彎的 ⇒ 天生非凸 ⇒ 只有
    //   「每段一個凸梯形」先可以用呢條 API。
    //   ⚠ 已知未修嘅外觀偏差（呢個教訓嘅一半）：相鄰兩段共用邊嘅 1 px 抗鋸齒被混合
    //     兩次 ⇒ 每 ~23 px 一條較亮橫縫；模擬器 `visual.fsd_path` 係單條 path fill
    //     （canvas/SVG 支援非凸），所以縫只喺實機睇到。要消縫唔准改做單邊多邊形，
    //     要改就做「段與段之間預留內縮」之類仍然凸嘅畫法，再目視覆核。
    //   ⚠ 同時唔准用「為削延遲而關撕裂」嘅手法（§67 紅線：full_refresh 必須留 1），
    //     亦唔准把光毯改成唔畫 —— 佢係 R 檔/低速引導功能本體。
    for (int i = 0; i < FSD_SAMPLES; i++) {
        lv_point_t quad[4];
        quad[0] = s_fsd_pts_l[i];
        quad[1] = s_fsd_pts_r[i];
        quad[2] = s_fsd_pts_r[i + 1];
        quad[3] = s_fsd_pts_l[i + 1];
        // §84 漸變：每段獨立 opa（仍係逐段凸梯形，唔觸犯 §75s 非凸崩潰紅線）
        draw_dsc.bg_opa = scale_opa((lv_opa_t)(opa_near -
            (uint32_t)(opa_near - opa_far) * (uint32_t)i / (uint32_t)(FSD_SAMPLES - 1)));
        lv_draw_polygon(draw_ctx, &draw_dsc, quad, 4);
    }
#if HUD_DEBUG_UI
    t86_a = micros() - t86_t0;                 // quad：20 個逐段凸梯形
#endif

    // 2. 兩側霓虹外邊緣線（與光毯完全同一坐標系，100% 貼合絕對不走位）
    // ★ §85 需求⑤（用家：「光毯中間有漸變，但左右邊線同中間線冇漸變」）：
    //   線都逐段落 opa ⇒ 近端濃、遠端淡，同底帶用同一條插值曲線，視覺先連得埋。
    lv_draw_line_dsc_t edge_dsc;
    lv_draw_line_dsc_init(&edge_dsc);
    edge_dsc.width = 3;
    edge_dsc.round_start = 1;
    edge_dsc.round_end = 1;
    edge_dsc.color = s_fsd_is_r ? lv_color_make(255, 59, 48) : lv_color_make(0x00, 0xFF, 0xFF);

    // §90：邊線／標尺嘅遠端一律 = 近端 × FSD_FAR_PCT%（同底帶同一條曲線，先連得埋）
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
    t86_c = t86_b;                             // §90：中心引導線已刪 ⇒ ctr 恆 0（欄位保留）
#endif

    // 3. ★ §90（2026-10-09，用家：「光毯刪除中間橫線」）：第 3 組圖元「中心引導線」
    //   （20 條 `lv_draw_line`、width 2、D 青／R 琥珀、逐段 ctr_near→ctr_far 遞淡）
    //   **整組刪除**（§71(d) 先例：留碑唔留碼）。删咗仲攞著數：呢組係 §86③ 實測
    //   `ctr=2 ms`、40 個 round cap 嘅來源，而且佢同底帶／邊線共用同一條曲線 ⇒ 視覺
    //   冇「少咗一层資訊」只有清爽。
    //   ⚠ `s_fsd_pts_c[]` 本身**唔准刪**：§88 箭嘴嘅切線錨點同 `updateFsdGeometry` 嘅
    //     幾何都以中心線為軸 ⇒ 只刪除繪製，唔刪除資料。
    //   ⚠ `[FSD86]` 嘅 `ctr=` 欄位照留（恆 0）：「有呢欄但係 0」先係刪除生效嘅正面證據，
    //     走數會同 §86④「後綴根本冇編譯入映像」嗰類假綠混淆。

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
        // §85⑤：標尺都跟行車方向遞淡；§90：遠端一律 = 近端 × FSD_FAR_PCT%（240→120）
        cross_dsc.opa = scale_opa(seg_opa(240, (lv_opa_t)((uint32_t)240 * FSD_FAR_PCT / 100u),
                                          k * (FSD_SAMPLES - 1) / 4));
        lv_draw_line(draw_ctx, &cross_dsc, &s_fsd_cross_pts[k][0], &s_fsd_cross_pts[k][1]);
    }
#if HUD_DEBUG_UI
    const uint32_t t86_rul = micros() - t86_t0;  // rul 組累計到此
#endif

    // 5. ★ §88（2026-10-09，用家：「光毯尾部加入方向箭頭」）：尾端兩層 **V 形箭嘴**
    //   指向行車方向。要點全部照紅線嚟：
    //   · 用 `lv_draw_line`（同邊線／中心線同一條 API）⇒ 天生凸、唔碰 `lv_draw_polygon`
    //     嗰個非凸崩潰路徑（§75s），亦唔把光毯改成唔畫（佢仍係 R／低速引導本體）。
    //   · 5 個錨點全部喺 `updateFsdGeometry` 預算（含圓幕回溯、切線方向、直行時頂點
    //     內縮 14px 免俾 y=0 嗰個切點削走）⇒ 呢度每幀只做 4 次 draw_line，零三角函數。
    //   · 前排 opa 150／後排 78（都經 `scale_opa` 跟淡入淡出）：比邊線近端 235 淡 ⇒
    //     §84「近→遠遞淡」嘅層次照守，只係喺最尾一格比條尾濃返嚟，先至讀到方向。
    //   · 成本獨立落 `[FSD86] arr=` 欄 ⇒「加咗箭嘴會唔會更卡」有數答，唔靠直覺。
    if (s_fsd_arrow_valid) {
        lv_draw_line_dsc_t arrow_dsc;
        lv_draw_line_dsc_init(&arrow_dsc);
        arrow_dsc.width = 4;
        arrow_dsc.round_start = 1;
        arrow_dsc.round_end = 1;
        arrow_dsc.color = s_fsd_is_r ? lv_color_make(255, 92, 84)
                                     : lv_color_make(0x7F, 0xE8, 0xFF);
        for (int layer = 0; layer < 2; layer++) {
            arrow_dsc.opa = scale_opa(layer == 0 ? (lv_opa_t)150 : (lv_opa_t)78);
            const lv_point_t& t = s_fsd_arrow[0];
            lv_draw_line(draw_ctx, &arrow_dsc, &s_fsd_arrow[1 + layer * 2], &t);
            lv_draw_line(draw_ctx, &arrow_dsc, &s_fsd_arrow[2 + layer * 2], &t);
        }
    }
#if HUD_DEBUG_UI
    // §86③：五組圖元計時匯總（cumulative ⇒ 逐組相減先係各自成本）。
    //   clip 面積 = LVGL 俾呢個物件嘅實際繪製窗口（§86② 之後喺 partial 場景先至有意義，
    //   full_refresh=1 之下恆等整屏，所以呢欄主要用嚟核對「光毯有幾多次真係畫到嘢」。）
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
                               t86_all - t86_rul,   // §88 arr：尾部箭嘴（4 條 line）
                               px86);
    }
#endif
}

// §85 需求⑧：BSM 紅色漸變帶繪製（左/右共用，靠 user_data 分辨方向）。
//   6 條 12 px 寬豎帶，由屏緣向內遞淡；只使用 lv_draw_rect（凸形，安全）。
static void bsm_band_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * draw_ctx = lv_event_get_draw_ctx(e);
    lv_obj_t * obj = lv_event_get_target(e);
    const bool left = (lv_event_get_user_data(e) != nullptr);
    const uint8_t v = left ? s_bsm_band_l_v : s_bsm_band_r_v;
    if (v == 0) return;                       // 冇盲區 ⇒ 完全唔畫（物件隱藏，呢度係雙保險）

    const lv_coord_t w = lv_obj_get_width(obj);
    const lv_coord_t h = lv_obj_get_height(obj);
    const int BANDS = 6;
    const lv_coord_t bw = w / BANDS;          // 12 px

    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.border_width = 0;
    dsc.shadow_width = 0;
    dsc.bg_color = lv_color_make(255, 30, 56);   // §85⑧：BSM 統一紅（舊琥珀 255,149,0 廢）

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
static void navi_set_bsm_band(bool left, uint8_t v)
{
    uint8_t* cache = left ? &s_bsm_band_l_v : &s_bsm_band_r_v;
    lv_obj_t* obj  = left ? s_bsm_band_l   : s_bsm_band_r;
    if (!obj) return;
    if (abs((int)v - (int)*cache) < 25 && (*cache == 0) == (v == 0)) return;
    *cache = v;
    if (v == 0) lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else { navi_show(obj); lv_obj_invalidate(obj); }
}

// ============================================================================
// §91②（2026-10-10）P 檔充電版面：閃電符號＋環上流水
// ----------------------------------------------------------------------------
// 閃電用**三條線段**自畫（只用 `lv_draw_line`）：§75s 白紙黑字——非凸多邊形喺 sw
//   renderer 會 Guru Meditation 崩潰，而 ⚡ 本身就係非凸；§88 光毯箭嘴已用同一手法
//   實證得通。寬 10＋兩端圓帽 ⇒ 墨跡會超出端點 5 px，所以四个端點全部內縮 ≥6 px。
//   盒 68×104 @ (199,106)：墨跡 x 199+1..199+63 ⇒ 視覺中心 ≈231（≈屏中心 233）；
//   角落極端 r=hypot(34,127)=131 < 環內緣 215 ⇒ 永不壓環、亦唔會俾圓幕削。
static void charge_bolt_draw_cb(lv_event_t * e) {
    if (s_charge_bolt_opa == 0) return;          // 未入電 ⇒ 唔宣稱「緊喺充電」
    lv_draw_ctx_t* draw_ctx = lv_event_get_draw_ctx(e);
    lv_obj_t* obj = lv_event_get_target(e);
    const lv_coord_t ox = obj->coords.x1;
    const lv_coord_t oy = obj->coords.y1;
    // 盒內座標（上→中橫折→下）：斜—橫—斜，即通用 ⚡ 筆劃。
    // §91③：改「千分比 × 盒尺寸」而唔係死像素 ⇒ 同一個回呼喺 68×104（舊中軸）同
    //   30×46（現行，續航行左側）都啱；只畫 line，唔准 polygon（§75s 凸四邊形紅線）。
    static const lv_coord_t kx[4] = {853, 294, 647,  88};   // ÷68
    static const lv_coord_t ky[4] = { 58, 500, 500, 942};   // ÷104
    const lv_coord_t bw = lv_obj_get_width(obj);
    const lv_coord_t bh = lv_obj_get_height(obj);
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.color = s_charge_bolt_col;
    dsc.width = bw >= 55 ? 10 : 4;
    dsc.opa = s_charge_bolt_opa;
    dsc.round_start = 1;
    dsc.round_end = 1;
    for (int i = 0; i < 3; i++) {
        lv_point_t a = { (lv_coord_t)(ox + kx[i] * bw / 1000),
                         (lv_coord_t)(oy + ky[i] * bh / 1000) };
        lv_point_t b = { (lv_coord_t)(ox + kx[i + 1] * bw / 1000),
                         (lv_coord_t)(oy + ky[i + 1] * bh / 1000) };
        lv_draw_line(draw_ctx, &dsc, &a, &b);
    }
}

// 顏色／可見度只在**變更時**寫：opa==0 用 HIDDEN（連繪製都慳）；否则 show＋invalidate
// （68×104 細盒，但 HUD_FULL_REFRESH=1 ⇒ 一次＝一次全幀推送，所以只能喺邊沿發生）。
static void navi_set_charge_bolt(lv_color_t col, lv_opa_t opa)
{
    if (!s_charge_bolt) return;
    const uint32_t c32 = lv_color_to32(col);
    const uint32_t l32 = lv_color_to32(s_charge_bolt_col);
    if (c32 == l32 && opa == s_charge_bolt_opa) return;
    s_charge_bolt_col = col;
    s_charge_bolt_opa = opa;
    if (opa == 0) {
        if (!lv_obj_has_flag(s_charge_bolt, LV_OBJ_FLAG_HIDDEN))
            lv_obj_add_flag(s_charge_bolt, LV_OBJ_FLAG_HIDDEN);
    } else {
        if (lv_obj_has_flag(s_charge_bolt, LV_OBJ_FLAG_HIDDEN)) navi_show(s_charge_bolt);
        lv_obj_invalidate(s_charge_bolt);
    }
}

// 環上 12 格座標：建立段預算一次，更新段只讀表（逐幀零三角函數；同 §88 箭嘴同手法）。
// 角度映射照 lv_draw_arc.c:84–89 ＋ sw/lv_draw_arc.c:237–241：x=cos(θ)·r、y=sin(θ)·r
// （螢幕 y 向下）⇒ 0°=3 點、**递增＝順時針**，12 點鐘＝270°。slot 0 擺喺 12 點，
// k 递增即順時針行進 ⇒ 流水方向同進度環填充方向一致（都係 0%→100% 嗰個方向）。
static void chargeFlowSlotsInit(void)
{
    if (s_charge_flow_slot_ready) return;
    const float cx = 233.0f, cy = 233.0f;
    const float r = (float)(CHARGE_RING_R_OUT - CHARGE_RING_W / 2);   // 帶中心 = 233−9 = 224
    const float half = (float)(CHARGE_FLOW_DOT / 2);
    for (int k = 0; k < CHARGE_FLOW_SLOTS; k++) {
        const float a = (270.0f + 360.0f / (float)CHARGE_FLOW_SLOTS * (float)k)
                        * (3.14159265f / 180.0f);
        s_charge_flow_slot[k].x = (lv_coord_t)(cx + r * cosf(a) - half);
        s_charge_flow_slot[k].y = (lv_coord_t)(cy + r * sinf(a) - half);
    }
    s_charge_flow_slot_ready = true;
}

static void updateFsdGeometry(float steeringAngleDeg, bool isR) {
    // §82e-2（2026-10-08 USB 實抓）：lock-to-lock 兩邊對稱飽和 −355…+356（1°/tic，
    //   訊號連續無抖）⇒ 實車全行程 ≈ ±360，唔係 §74 推嘅 ±540。±540 刻度下滿舵
    //   只得 66% 彎度，中途视觉上就係「郁咗停」。clamp／分母統一跟實測 ±360。
    float angle = steeringAngleDeg;
    if (angle < -360.0f) angle = -360.0f;
    if (angle > 360.0f) angle = 360.0f;

    const float xCenter = 233.0f;
    const float yBottom = 466.0f;
    const float yTop = 0.0f;            // 上下完全貼邊，上方不留白
    const float height = 466.0f;        // 全屏高度
    const float halfW = 66.0f;          // 寬度 132.0f

    const float maxHeadingRad = 55.0f * 3.14159265f / 180.0f;   // §83：40→55，實車睇「彎度唔夠」
    const float K = (angle / 360.0f) * maxHeadingRad;   // §82e-2：滿舵 = 最大彎（分母跟 clamp）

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
    const int cross_idx_d[5] = {3, 7, 11, 15, 18};
    const int cross_idx_r[5] = {18, 15, 11, 7, 3};
    const int* c_idx = isR ? cross_idx_r : cross_idx_d;
    for (int k = 0; k < 5; k++) {
        int idx = c_idx[k];
        s_fsd_cross_pts[k][0] = s_fsd_pts_l[idx];
        s_fsd_cross_pts[k][1] = s_fsd_pts_r[idx];
    }

    // §88：尾部方向箭嘴錨點（由遠端逐步回溯，直到成組箭嘴完全返入圓幕可繪區）。
    //   點解要回溯：圓幕唔係方幕——D 檔直行時遠端中心點本身就喺 y=0（`yBottom−height`），
    //   圓幕喺 y=0 得返 x=233 一個切點 ⇒ 直接擺頂點會俾人削走個尖；更大舵時（實測
    //   ±360° 遠端中心 r≈265 >233）成條尾已經出圈，箭嘴要嘛回溯到仲可見嘅段。
    //   取 r ≤ **226** 作門檻：面板半徑 233 減咗線寬 4／圓帽／抗鋸齒嘅 7px 餘裕，
    //   即「畫到嘅每一粒像素都真係喺屏上」，唔係「中心點啱好喺圈內」。
    //   枱架實算（同呢段代碼逐位元同式）：0°/90°/120° 都揀到 idx=20（maxArrow r 219–223），
    //   180°/240°/300° 退到 idx=19，360° 退到 idx=18（maxArrow r ≤ 204）⇒ 最細只係
    //   比光毯尾短一格，視覺上仍然係「條尾收喺一個箭嘴」。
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
        lv_point_t cand[5];
        cand[0] = { (lv_coord_t)lroundf(tipx), (lv_coord_t)lroundf(tipy) };
        for (int layer = 0; layer < 2; layer++) {
            const float back = 26.0f + (float)layer * 16.0f;    // 翼長
            const float spread = 20.0f - (float)layer * 3.0f;   // 張角
            cand[1 + layer * 2] = {
                (lv_coord_t)lroundf(tipx - ux * back + vx * spread),
                (lv_coord_t)lroundf(tipy - uy * back + vy * spread) };
            cand[2 + layer * 2] = {
                (lv_coord_t)lroundf(tipx - ux * back - vx * spread),
                (lv_coord_t)lroundf(tipy - uy * back - vy * spread) };
        }
        bool fits = true;
        for (int p = 0; p < 5; p++) {
            const float ddx = (float)cand[p].x - 233.0f;
            const float ddy = (float)cand[p].y - 233.0f;
            if (sqrtf(ddx * ddx + ddy * ddy) > 226.0f) { fits = false; break; }
        }
        if (!fits) continue;
        for (int p = 0; p < 5; p++) s_fsd_arrow[p] = cand[p];
        s_fsd_arrow_valid = true;
        break;
    }
}

// ------------------------------------------------------------------------------
// ★ §43：光毯失效區域 —— 只失效「光毯實際佔用的垂直條帶」，不要整個 466x466
// ------------------------------------------------------------------------------
// 為什麼：lv_obj_invalidate(s_fsd_carpet) 讓 466x466（= 整個螢幕）進髒矩形，
//   而 flush 面積 = 髒矩形面積（實測全螢幕 flush ≈ 28 ms，且 QSPI 傳輸量
//   466*466*2 B ≈ 434 KB @ 80 MHz 本身就是 ~43 ms 的硬下限）。
//   光毯本體只有 132 px 寬（halfW = 66），即使舵角打到 40° 滿舵，
//   整體 x 佔用仍遠窄於 466 px。
// ★ 必須取「上一幀條帶 ∪ 這一幀條帶」：只失效新條帶會讓舊條帶留下殘影
//   （殘影在這種「大面積移動圖形」上是最容易發生的視覺缺陷）。
// ★ 餘裕 6 px：邊緣線寬 3 px + 圓端帽 + 抗鋸齒。
//   （lv_obj_invalidate_area 不會像 lv_obj_invalidate 那樣自動加 ext_draw_size，
//     所以餘裕必須自己給足。）
static void navi_invalidate_fsd_carpet(void)
{
    if (s_fsd_carpet == nullptr) return;

    lv_coord_t x1 = 466, x2 = -1;
    for (int i = 0; i <= FSD_SAMPLES; i++) {
        if (s_fsd_pts_l[i].x < x1) x1 = s_fsd_pts_l[i].x;
        if (s_fsd_pts_l[i].x > x2) x2 = s_fsd_pts_l[i].x;
        if (s_fsd_pts_r[i].x < x1) x1 = s_fsd_pts_r[i].x;
        if (s_fsd_pts_r[i].x > x2) x2 = s_fsd_pts_r[i].x;
    }
    if (x2 < x1) return;                 // 幾何尚未算過
    x1 -= 6; x2 += 6;
    if (x1 < 0) x1 = 0;
    if (x2 > 465) x2 = 465;

    lv_area_t cur = {x1, 0, x2, 465};
    lv_area_t uni = cur;
    if (s_fsd_dirty_prev.x2 >= s_fsd_dirty_prev.x1) {   // 有上一筆才聯集
        if (s_fsd_dirty_prev.x1 < uni.x1) uni.x1 = s_fsd_dirty_prev.x1;
        if (s_fsd_dirty_prev.x2 > uni.x2) uni.x2 = s_fsd_dirty_prev.x2;
    }
    s_fsd_dirty_prev = cur;

    // s_fsd_carpet 為 466x466 且置中於同尺寸的 s_drive_layer
    // ⇒ 物件座標即螢幕座標，可直接用螢幕絕對區域失效。
    lv_obj_invalidate_area(s_fsd_carpet, &uni);
}


static lv_obj_t* create_arc_helper(int16_t start_angle, int16_t end_angle, uint8_t width, lv_color_t color) {
    lv_obj_t* arc = lv_arc_create(lv_scr_act());
    lv_obj_set_size(arc, 466, 466);
    lv_arc_set_angles(arc, start_angle, end_angle);
    lv_arc_set_bg_angles(arc, start_angle, end_angle);
    lv_obj_set_style_arc_width(arc, width, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, color, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, false, LV_PART_MAIN);
    lv_obj_remove_style(arc, NULL, LV_PART_KNOB);
    lv_obj_remove_style(arc, NULL, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(arc, 0, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(arc, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_add_flag(arc, LV_OBJ_FLAG_HIDDEN);
    lv_obj_center(arc);
    return arc;
}

static void turn_l_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * draw_ctx = lv_event_get_draw_ctx(e);
    lv_point_t center = { TURN_ARC_CENTER_X, TURN_ARC_CENTER_Y };
    lv_opa_t opa = lv_obj_get_style_arc_opa(lv_event_get_target(e), LV_PART_MAIN);
    if (opa <= LV_OPA_MIN) return;

    // 1. 外框黑底 (19px，§89：LVGL radius=外緣 ⇒ band r 214..233，最外列 x=0 貼屏邊)
    lv_draw_arc_dsc_t bg_dsc;
    lv_draw_arc_dsc_init(&bg_dsc);
    bg_dsc.color = lv_color_black();
    bg_dsc.width = TURN_ARC_BG_WIDTH;
    bg_dsc.rounded = 0;
    bg_dsc.opa = opa;
    lv_draw_arc(draw_ctx, &bg_dsc, &center, TURN_ARC_RADIUS, 145, 215);

    // 2. 亮綠內芯 (13px，§89：band r 220..233 ⇒ 外緣同黑框齊平、直接吃住圓幕邊)
    lv_draw_arc_dsc_t fg_dsc;
    lv_draw_arc_dsc_init(&fg_dsc);
    fg_dsc.color = lv_color_make(0x00, 0xFF, 0x66);
    fg_dsc.width = TURN_ARC_FG_WIDTH;
    fg_dsc.rounded = 0;
    fg_dsc.opa = opa;
    lv_draw_arc(draw_ctx, &fg_dsc, &center, TURN_ARC_FG_RADIUS, 145, 215);
}

static void turn_r_draw_cb(lv_event_t * e) {
    lv_draw_ctx_t * draw_ctx = lv_event_get_draw_ctx(e);
    lv_point_t center = { TURN_ARC_CENTER_X, TURN_ARC_CENTER_Y };
    lv_opa_t opa = lv_obj_get_style_arc_opa(lv_event_get_target(e), LV_PART_MAIN);
    if (opa <= LV_OPA_MIN) return;

    // 1. 外框黑底 (19px，§89：band r 214..233 ⇒ 最外列 x=465 貼屏邊)
    lv_draw_arc_dsc_t bg_dsc;
    lv_draw_arc_dsc_init(&bg_dsc);
    bg_dsc.color = lv_color_black();
    bg_dsc.width = TURN_ARC_BG_WIDTH;
    bg_dsc.rounded = 0;
    bg_dsc.opa = opa;
    lv_draw_arc(draw_ctx, &bg_dsc, &center, TURN_ARC_RADIUS, 325, 395);

    // 2. 亮綠內芯 (13px，§89：band r 220..233，外緣吃住圓幕邊)
    lv_draw_arc_dsc_t fg_dsc;
    lv_draw_arc_dsc_init(&fg_dsc);
    fg_dsc.color = lv_color_make(0x00, 0xFF, 0x66);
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

void NaviUI::init() {
    lv_obj_set_style_bg_color(lv_scr_act(), lv_color_black(), 0);
    make_clean_box(lv_scr_act());
    s_boot_time = millis();

    // 0. 全屏動態背景層
    s_bg_layer = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_bg_layer, 466, 466);
    make_clean_box(s_bg_layer);
    lv_obj_set_style_bg_opa(s_bg_layer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_bg_layer, 0, 0);
    lv_obj_set_style_radius(s_bg_layer, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(s_bg_layer);

    // §91③（2026-10-10 用家：「在P檔 及 充電 介面加入背景圖在最底layer」＋mockup）：
    //   車身渲染圖。建立位置就喺 s_bg_layer 之後、s_aeb_layer 之前 ⇒ z 序永遠喺
    //   所有數字／圖形／AEB 紅底**之下**，唔需要任何 move_background 手法。
    //   ⚠  295×225，一次失效＝一次全幀推送（HUD_FULL_REFRESH=1）⇒ 只准喺**檔位
    //     切換**嗰下 show/hide（見更新段 s_bg_car_on），唔准逐幀寫座標或透明度。
    //   座標／縮放 derivation 全部喺 NaviUI.h §91③（純 PIL 逐像素實測，唔係睇圖估）。
    s_bg_car_img = lv_img_create(lv_scr_act());
    lv_img_set_src(s_bg_car_img, &lv_bg_modely3d);
    lv_obj_set_size(s_bg_car_img, lv_bg_modely3d.header.w, lv_bg_modely3d.header.h);
    make_clean_box(s_bg_car_img);
    lv_obj_set_pos(s_bg_car_img, BG_CAR_X, BG_CAR_Y);
    lv_obj_add_flag(s_bg_car_img, LV_OBJ_FLAG_HIDDEN);

    // §85⑫ AEB 紅色背景層（緊貼 s_bg_layer 之後建立 ⇒ 永遠喺所有數字/圖形**之下**，
    //   正係用家要嘅「背景變紅色」而非前景遮罩）
    s_aeb_layer = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_aeb_layer, 466, 466);
    make_clean_box(s_aeb_layer);
    lv_obj_set_style_radius(s_aeb_layer, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(s_aeb_layer, 0, 0);
    lv_obj_set_style_bg_color(s_aeb_layer, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_bg_grad_color(s_aeb_layer, lv_color_make(24, 0, 4), 0);
    lv_obj_set_style_bg_grad_dir(s_aeb_layer, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_aeb_layer, LV_OPA_TRANSP, 0);
    lv_obj_center(s_aeb_layer);
    lv_obj_add_flag(s_aeb_layer, LV_OBJ_FLAG_HIDDEN);

    // 0.05 §90 加速踏板下半屏綠色漸變層（z-order 口徑同 s_aeb_layer：永遠喺內容之下）
    s_pedal_layer = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_pedal_layer, 466, 233);
    make_clean_box(s_pedal_layer);
    lv_obj_set_style_border_width(s_pedal_layer, 0, 0);
    lv_obj_set_style_radius(s_pedal_layer, 0, 0);
    lv_obj_set_style_bg_color(s_pedal_layer, lv_color_black(), 0);            // 頂（屏中心）
    lv_obj_set_style_bg_grad_color(s_pedal_layer, lv_color_black(), 0);       // 底（首次套用先改綠）
    lv_obj_set_style_bg_grad_dir(s_pedal_layer, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_pedal_layer, LV_OPA_COVER, 0);
    lv_obj_align(s_pedal_layer, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_add_flag(s_pedal_layer, LV_OBJ_FLAG_HIDDEN);

    // 0.1 遠光燈天幕＋「HIGH BEAM」字樣：§59 已移除（根因見 s_r_border_flash 處註解：
    //   b26 bit4 非遠光語義、第一程恆 1 ⇒ 實車「只開自動遠光都長開」；使用者指令
    //   取消提示文字）。重建前提：第二程 A2/A3 閃燈實驗定案遠光位後再恢復渲染。

    // 0.15 AP 自動輔助接管警告
    s_ap_warning_box = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_ap_warning_box, 466, 140);
    lv_obj_set_style_border_width(s_ap_warning_box, 0, 0);
    lv_obj_set_style_radius(s_ap_warning_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_ap_warning_box, lv_color_make(255, 30, 56), 0);
    lv_obj_set_style_bg_grad_color(s_ap_warning_box, lv_color_black(), 0);
    lv_obj_set_style_bg_grad_dir(s_ap_warning_box, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_ap_warning_box, LV_OPA_80, 0);
    lv_obj_align(s_ap_warning_box, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_add_flag(s_ap_warning_box, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t* wheel_box = lv_obj_create(s_ap_warning_box);
    // ★ 2026-09-23 任務#5（circle_fit 核實）：原 46x46 @TOP_MID(0,14) 上角 r=220.2
    //   貼著灰色地帶上限；縮為 36x36 並下移 6px → 實際繪製內容（30px 圓環）
    //   四角 r≈210.5，回到圓內。純裝飾收斂，造型與層級不變。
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

    // §84（2026-10-09）車燈環改「上方 90° 三段弧」：225°→315°（LVGL 0°=3點方向、順時針）。
    //   高燈 ⇒ 藍 #0A84FF 由中間最亮向兩端漸變（opa 90/255/90）；大燈 ⇒ 灰白 #C7C7CC 實色。
    //   只喺 pack 變更時寫樣式（§37 紅線：466 物件 write-only-on-change）。
    {
        static const uint16_t k_seg[3][2] = {{225, 255}, {255, 285}, {285, 315}};
        for (int i = 0; i < 3; i++) {
            s_light_arc[i] = lv_arc_create(lv_scr_act());
            lv_obj_set_size(s_light_arc[i], 466, 466);
            lv_arc_set_bg_angles(s_light_arc[i], k_seg[i][0], k_seg[i][1]);
            lv_arc_set_angles(s_light_arc[i], 0, 0);
            lv_obj_remove_style(s_light_arc[i], NULL, LV_PART_KNOB);
            lv_obj_remove_style(s_light_arc[i], NULL, LV_PART_INDICATOR);
            lv_obj_set_style_arc_width(s_light_arc[i], 0, LV_PART_INDICATOR);
            lv_obj_set_style_arc_width(s_light_arc[i], 3, LV_PART_MAIN);
            lv_obj_set_style_arc_color(s_light_arc[i], lv_color_make(0xC7, 0xC7, 0xCC), LV_PART_MAIN);
            lv_obj_set_style_arc_rounded(s_light_arc[i], false, LV_PART_MAIN);
            lv_obj_center(s_light_arc[i]);
            lv_obj_add_flag(s_light_arc[i], LV_OBJ_FLAG_HIDDEN);
        }
    }

    // §83 煞車效果環：踩腳煞 ⇒ 紅邊框即時亮起，鬆煞即收（狀態變更先寫）
    s_brake_ring = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_brake_ring, 466, 466);
    lv_obj_set_style_radius(s_brake_ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_brake_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_color(s_brake_ring, lv_color_make(255, 59, 48), 0);
    lv_obj_set_style_border_width(s_brake_ring, 6, 0);
    lv_obj_center(s_brake_ring);
    lv_obj_add_flag(s_brake_ring, LV_OBJ_FLAG_HIDDEN);

    // 1. AP 藍環 (270度，頂部封閉，底部開放，貼屏最外緣，無圓角)
    s_arc_ap = lv_arc_create(lv_scr_act());
    lv_obj_set_size(s_arc_ap, 466, 466);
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

    // 2. 盲區警報 BSM 左右加大實心區域 (無漸變，32px 實心高飽和琥珀色 #ff9500，貼屏最外緣，平角無圓角)
    s_bsm_arc_l = lv_arc_create(lv_scr_act());
    lv_obj_set_size(s_bsm_arc_l, 466, 466);
    lv_arc_set_angles(s_bsm_arc_l, 130, 230);
    lv_arc_set_bg_angles(s_bsm_arc_l, 130, 230);
    lv_obj_remove_style(s_bsm_arc_l, NULL, LV_PART_KNOB);
    lv_obj_remove_style(s_bsm_arc_l, NULL, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(s_bsm_arc_l, 0, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(s_bsm_arc_l, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(s_bsm_arc_l, 32, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_bsm_arc_l, lv_color_make(255, 149, 0), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(s_bsm_arc_l, false, LV_PART_MAIN);
    lv_obj_add_flag(s_bsm_arc_l, LV_OBJ_FLAG_HIDDEN);
    lv_obj_center(s_bsm_arc_l);

    s_bsm_arc_r = lv_arc_create(lv_scr_act());
    lv_obj_set_size(s_bsm_arc_r, 466, 466);
    lv_arc_set_rotation(s_bsm_arc_r, 310);
    lv_arc_set_angles(s_bsm_arc_r, 0, 100);
    lv_arc_set_bg_angles(s_bsm_arc_r, 0, 100);
    lv_obj_remove_style(s_bsm_arc_r, NULL, LV_PART_KNOB);
    lv_obj_remove_style(s_bsm_arc_r, NULL, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(s_bsm_arc_r, 0, LV_PART_INDICATOR);
    lv_obj_set_style_arc_opa(s_bsm_arc_r, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_arc_width(s_bsm_arc_r, 32, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_bsm_arc_r, lv_color_make(255, 149, 0), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(s_bsm_arc_r, false, LV_PART_MAIN);
    lv_obj_add_flag(s_bsm_arc_r, LV_OBJ_FLAG_HIDDEN);
    lv_obj_center(s_bsm_arc_r);

    // §85 需求⑧：紅色漸變帶（疊喺 BSM 弧內側，72×280 細面積自繪物件）。
    //   位置同轉向盒同款幾何（TURN_BOX_*），確保喺圓幕可見區內。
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

    // 3. 車門紅弧 (6 獨立區域：黑底邊框 16px，警戒紅芯 11px，完美對齊 simulator.html)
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

    // ================= 圖層 A: 正常行車圖層 =================
    s_drive_layer = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_drive_layer, 466, 466);
    make_clean_box(s_drive_layer);
    lv_obj_set_style_bg_opa(s_drive_layer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_drive_layer, 0, 0);
    lv_obj_center(s_drive_layer);

    // ================= §85⑥ 胎壓四角膠囊（重新設計：PSI 口徑 + 無氣視覺） =========
    // 舊版：四條 16px 灰文字「FL 2.85」+ 過低時文字閃紅 ⇒ 讀數同警示混在一起、
    //   無「實壓/無氣」層次，且 Bar 小數兩位對行車判讀無意義（用家指定改 PSI）。
    // 新版：每輪一顆 82×28 圓角膠囊 = [輪位 12px 暗字][PSI 整數 18px][「PSI」12px 暗字]
    //   正常  ：暗膠囊（bg 12,14,18／邊框灰）＋白字 —— 低存在感的常態讀數
    //   過低／無氣：膠囊底色轉紅 + 白字 + 500ms 呼吸閃（唯一動起來嘅元素）
    //   過高  ：琥珀邊框＋琥珀數值，常亮唔閃（避免同「無氣」搶同一種警示）
    //   無資料（sentinel／從未收過）：整顆隱藏，絕唔顯示 0 或佔位值。
    // 擺位：四角 CENTER 對角 dx=±115；dy 由 §90 用家指令定為前輪 −138／後輪 +125
    //   （舊 §87：上 −128／下 +115）。極值見下面嘅 r 計算，唔再係「估 ±128」。
    // §87（2026-10-09，用家實拍「UI 好多重疊」）：上排由 −115 改 −128（P 檔嗰張相）。
    //   點解上排要搬：主字由 166 升去 uni_270 之後，Hero 墨跡唔再係舊註估嘅「line box
    //   頂＋若干」。實測（解析 lv_font_uni_270.c）：line_height 197／base_line 3 ⇒
    //   基線 = y_num+193；'9' box_h 196、ofs_y −3 ⇒ 墨頂 = y_num+1、墨底 = y_num+197。
    //   y_num=120 ⇒ 墨 121..317。舊 dy=−115 時上排膠囊底緣 = 233−115+14 = **132**
    //   ⇒ 同墨頂重疊 11px（相入「9」頂同「FL」框黐埋一齊，就係張相上面嗰條）。
    //   ⚠ §90 之後呢個分析只對「如果 P 檔重新顯示膠囊」先有作用（而家 P 恒隱藏）：
    //     −138 ⇒ 膠囊 y 81..109，同 D 檔車速墨頂 137 有 28px 縫，同 P 檔 Hero 墨頂 121
    //     有 12px 縫 ⇒ 兩檔位都安全；圓角極值 r=hypot(156,152)=**218**（>215 慣例、<233 面板）。
    //   **下排 §90 照用家指令落 +125（向下 10px）**——⚠ 呢一改把 §87 登記嘅「27px 真空」
    //   從「貼 1 行」升級成「撞能耗條 11 行」。底部帶實測數（§87 逐項量過，唔准再用「≈」）：
    //     D 檔車速（§84b 用家指定 CENTER dy=3 唔准郁）uni_270 label h=197 ⇒ y=137、墨底 **334**
    //     能耗條 222×16 @ BOTTOM_MID(0,-89) ⇒ **361..377**（x 122..344）
    //     檔位徽章 48×44 @ -44 ⇒ 378..422（x 209..256）
    //   ⇒ 膠囊 +125 ⇒ y 344..372：甩咗車速（頂留 10px），但同能耗條重疊 37×11（RL／RR 各一）。
    //   後果已登記 README §5.10／§5.13（揀：能耗條讓位／膠囊縮 2／接受重疊），代碼照明示執行。
    //   上排 −138（向上 10px）無新衝突：膠囊 y 81..109，溫度帶 73..96 喺 x 203..263
    //   （同 FL/FR 嘅 x 77..159／307..389 冇橫向重疊）；圓幕極值 r=hypot(156,152)=**218**
    //   ⇒ 超過 215 慣例 3px，但仍然喺面板 233 之內（最外一列係圓弧切點，唔係被削）。
    {
        static const int16_t corner_dx[4] = {-115, 115, -115, 115};
        static const int16_t corner_dy[4] = {-138, -138, 125, 125};   // §90：前輪↑10／後輪↓10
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

    // ================= §82 限速牌＋超速閃爍＋車內外溫度（頂部中軸真空區） =================
    // 數據源：car.speedLimitKmh（0＝無資料唔顯示）／car.speeding（閃爍閘）／
    //   car.insideTempC+insideTempValid／car.outsideTempC+outsideTempValid（SNA 唔顯示）。
    s_limit_label = lv_label_create(lv_scr_act());
    lv_obj_set_style_text_font(s_limit_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_limit_label, lv_color_white(), 0);
    lv_label_set_text(s_limit_label, "");
    lv_obj_align(s_limit_label, LV_ALIGN_CENTER, 0, -158);
    lv_obj_add_flag(s_limit_label, LV_OBJ_FLAG_HIDDEN);

    s_temp_label = lv_label_create(lv_scr_act());
    lv_obj_set_style_text_font(s_temp_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_temp_label, lv_color_make(0x8A, 0x93, 0x9E), 0);
    lv_label_set_text(s_temp_label, "");
    lv_obj_align(s_temp_label, LV_ALIGN_CENTER, 0, -160);   // §87：−182→−160（舊 y 39..61 同 AP 方向盤圖標 20..55 撞 37×15；新 y 61..83。限速牌已喺 §84⑦ 恆隐藏，呢格先至空出嚟——他日重開限速顯示要連同本行一併搬）
    lv_obj_add_flag(s_temp_label, LV_OBJ_FLAG_HIDDEN);

    // §82 計劃補完：車燈狀態指示圖標（小程序地面真相 b24：C==4 近光、y==1 遠光、
    //   T==1 前霧燈）。擺位喺限速牌右側同一中軸帶（x 半寬 64，最遠像素 r≈183 <215）。
    s_light_label = lv_label_create(lv_scr_act());
    lv_obj_set_style_text_font(s_light_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_light_label, lv_color_make(0x30, 0xD1, 0x58), 0);
    lv_label_set_text(s_light_label, "");
    lv_obj_align(s_light_label, LV_ALIGN_CENTER, 64, -158);
    lv_obj_add_flag(s_light_label, LV_OBJ_FLAG_HIDDEN);

    // §82（2026-10-08 小程序對帳＋§82b 量位）：222×16 @ BOTTOM_MID(0,-89)。
    //   底部中軸帶（screen y）——§87（2026-10-09）逐項**量過**嘅值：
    //     334..361  下排胎壓膠囊 RL/RR（82×28 @ CENTER ±115/+115）
    //     361..377  ★ 本條
    //     378..422  檔位徽章 s_gear_box（48×44 @ BOTTOM_MID(0,-44)，x 209..256）
    //   ⚠ §87 自我修正：呢度一度寫咗「徽章喺 418..462」⇒ 係**錯**（將 -44 當咗做
    //     頂緣 y=422，其實佢係底緣；h=44 ⇒ 378 起）。據呢個錯數字試過落去 -64
    //     （386..402），結果同徽章喺 x 209..256 重疊 49×16 —— 比原本想修嘅 1px 更差，
    //     故本條**復原 -89**。真正嘅瓶頸唔喺本條，而喺「車速墨底 334 → 本條頂 361
    //     只有 27px 而膠囊要 28px」：詳見上面 §87 擺位段＋README §5.10。
    //   舊位 -36 係為 148px 闊條量嘅；§82 把滿格加闊到 222（半寬 111），
    //   底部角 (±111, r_y≈200) r≈226 貼出邊框 ⇒ 底部帶對 222 闊條幾何上已死，
    //   改嵌入胎壓膠囊（334..361）同檔位徽章（378..422）之間嘅槽。
    //   角 r＝√(111²+145²)≈183 ≤215 安全。
#if HUD_AUX_BADGES
    s_effort_bar = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_effort_bar, 222, 16);   // §82：滿格 222px（功率條上限同解碼層對齊）
    make_clean_box(s_effort_bar);
    lv_obj_set_style_bg_color(s_effort_bar, lv_color_make(0xFF, 0x95, 0x00), 0);
    lv_obj_set_style_bg_opa(s_effort_bar, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_effort_bar, 0, 0);
    lv_obj_set_style_radius(s_effort_bar, 8, 0);
    lv_obj_align(s_effort_bar, LV_ALIGN_BOTTOM_MID, 0, -89);   // §87：維持 −89（一度落去 −64 會同檔位徽章重疊 49×16，已復原；見上面帶表）
    lv_obj_add_flag(s_effort_bar, LV_OBJ_FLAG_HIDDEN);
#endif  // HUD_AUX_BADGES（§71b：能耗條預設唔渲染）

    // ================= FSD 3D 立體轉向引導光毯系統 =================
    s_fsd_carpet = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_fsd_carpet, 466, 466);
    make_clean_box(s_fsd_carpet);
    lv_obj_set_style_bg_opa(s_fsd_carpet, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_fsd_carpet, 0, 0);
    lv_obj_center(s_fsd_carpet);
    lv_obj_add_event_cb(s_fsd_carpet, fsd_carpet_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_flag(s_fsd_carpet, LV_OBJ_FLAG_HIDDEN);



    // ================= D 檔：時速上下左右絕對幾何置中 (168px / 108px HOLD) =================
    s_speed_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_speed_box, 466, 466);
    make_clean_box(s_speed_box);
    lv_obj_set_style_bg_opa(s_speed_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_speed_box, 0, 0);
    lv_obj_center(s_speed_box);

    s_speed_label = lv_label_create(s_speed_box);
    lv_obj_set_style_text_font(s_speed_label, &lv_font_uni_270, 0);  // §84b：車速主級字 270（原 297）；三位數自動負字距，見 updateDriveLayer D 檔段
    lv_obj_set_style_text_color(s_speed_label, lv_color_white(), 0);
    lv_label_set_text(s_speed_label, "85");
    lv_obj_align(s_speed_label, LV_ALIGN_CENTER, 0, 3);  // §59c：229 字實際 line box 164px，置中偏移維持 8

    s_kmh_label = lv_label_create(s_speed_box);
    lv_label_set_text(s_kmh_label, "");
    lv_obj_add_flag(s_kmh_label, LV_OBJ_FLAG_HIDDEN);

    // §62c：速度數字 tile 快速路徑——前置驗證全過才建立影像並啟用
    speed_tiles_init();

    // ================= P 檔：正常駐車版面 =================
    s_p_normal_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_p_normal_box, 466, 466);
    make_clean_box(s_p_normal_box);
    lv_obj_set_style_bg_opa(s_p_normal_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_p_normal_box, 0, 0);
    lv_obj_center(s_p_normal_box);
    lv_obj_add_flag(s_p_normal_box, LV_OBJ_FLAG_HIDDEN);

    s_p_battery_val = lv_label_create(s_p_normal_box);
    // §85 需求②（用家：「P檔／P檔充電／R擋車速／N檔字大小都統一 270」）：
    //   297→270，同 D 檔車速主級字完全一致；三位數（SOC=100）用負字距收窄，
    //   唔再退回小一級字（旧 166 退回令「同一格電兩個大細」，見更新段）。
    lv_obj_set_style_text_font(s_p_battery_val, &lv_font_uni_270, 0);
    lv_obj_set_style_text_color(s_p_battery_val, lv_color_make(0x00, 0xE6, 0x76), 0);
    lv_label_set_text(s_p_battery_val, "68");

    s_p_battery_pct = lv_label_create(s_p_normal_box);
    lv_obj_set_style_text_font(s_p_battery_pct, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_p_battery_pct, lv_color_make(0x00, 0xE6, 0x76), 0);
    lv_label_set_text(s_p_battery_pct, "");  // §82c：用家拍板刪除 % 符；物件保留但恆空字＋隱形
    lv_obj_add_flag(s_p_battery_pct, LV_OBJ_FLAG_HIDDEN);

    s_p_badge = lv_obj_create(s_p_normal_box);
    lv_obj_set_size(s_p_badge, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_clear_flag(s_p_badge, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(s_p_badge, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_bg_color(s_p_badge, lv_color_make(10, 10, 20), 0);
    lv_obj_set_style_bg_opa(s_p_badge, 160, 0);
    lv_obj_set_style_border_color(s_p_badge, lv_color_make(255, 255, 255), 0);
    lv_obj_set_style_border_opa(s_p_badge, 50, 0);
    lv_obj_set_style_border_width(s_p_badge, 1, 0);
    lv_obj_set_style_radius(s_p_badge, 20, 0);
    lv_obj_set_style_pad_hor(s_p_badge, 14, 0);
    lv_obj_set_style_pad_ver(s_p_badge, 5, 0);
    lv_obj_set_flex_flow(s_p_badge, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_p_badge, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_p_dot = lv_obj_create(s_p_badge);
    lv_obj_set_size(s_p_dot, 9, 9);
    lv_obj_set_style_radius(s_p_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_p_dot, lv_color_make(0x00, 0xE6, 0x76), 0);
    lv_obj_set_style_border_width(s_p_dot, 0, 0);

    s_p_parked_lbl = lv_label_create(s_p_badge);
    lv_obj_set_style_text_font(s_p_parked_lbl, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(s_p_parked_lbl, lv_color_white(), 0);
    lv_label_set_text(s_p_parked_lbl, "PARKED");
    lv_obj_align(s_p_badge, LV_ALIGN_TOP_MID, 0, 92);

    s_p_battery_sub = lv_label_create(s_p_normal_box);
    lv_obj_set_style_text_font(s_p_battery_sub, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(s_p_battery_sub, lv_color_make(255, 255, 255), 0);
    lv_obj_set_style_text_letter_space(s_p_battery_sub, 2, 0);
    lv_label_set_text(s_p_battery_sub, "16:25  -  327 km");
    // §85 需求③：副行下移讓位給新能量條（334→356；uni_270 數字墨底 ≈308，條 320..328）
    // §87（2026-10-09）：356→**366**。原因有兩層：
    //   ① 舊註嘅「墨底 ≈308」係錯：uni_270 line_height 197／base_line 3 ⇒ 基線 317、
    //      墨底 **321**，所以 356 嗰陣條（320..328）已經壓咗落數字尾巴。
    //   ② 真正嘅「重疊」係 RL/RR 膠囊（y 334..361，x 77..159／307..389）同副行
    //      （寬 ≈247 ⇒ x 110..357）撞成一片——即用家相入「43 - 612」被兩顆胎壓膠囊
    //      食咗頭尾。副行要嘛收窄、要嘛落去膠囊下面；呢度揀「落下面」：
    //      y=366 ⇒ 墨跡 370..391，同膠囊底 361 留 4 行空位；極值角 (357,391) ⇒
    //      r = |(124,158)| ≈ **201 < 215** ✓（唔出圓幕）。
    lv_obj_align(s_p_battery_sub, LV_ALIGN_TOP_MID, 0, 366);

    // §85 需求③：SOC 分段能量條 —— 12 格 26×8、間距 4（總寬 356，y=320 處圓內半寬 ≈221，安全）。
    //   細物件 ⇒ 單格重繪 ≈26×8 px；只喺「填滿格數」改變時寫顏色（見更新段 s_p_seg_filled）。
    for (int i = 0; i < 12; i++) {
        lv_obj_t* seg = lv_obj_create(s_p_normal_box);
        lv_obj_set_size(seg, 26, 8);
        make_clean_box(seg);
        lv_obj_set_style_radius(seg, 4, 0);
        lv_obj_set_style_border_width(seg, 0, 0);
        lv_obj_set_style_bg_color(seg, lv_color_make(255, 255, 255), 0);
        lv_obj_set_style_bg_opa(seg, 25, 0);           // 空槽：極淡白
        lv_obj_align(seg, LV_ALIGN_TOP_MID, -165 + i * 30, 320);
        s_p_seg[i] = seg;
    }

    // 開機未連線 Loading 動畫層 (取代 80% 預設假電量)
    s_p_loading_box = lv_obj_create(s_p_normal_box);
    lv_obj_set_size(s_p_loading_box, 466, 466);
    make_clean_box(s_p_loading_box);
    lv_obj_set_style_bg_opa(s_p_loading_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_p_loading_box, 0, 0);
    lv_obj_center(s_p_loading_box);
    lv_obj_add_flag(s_p_loading_box, LV_OBJ_FLAG_HIDDEN);

    // 466x466 螢幕極致最外框呼吸燈光環 (滿版 360 度，貼合 466 圓形面板最外緣邊界)
    s_p_loading_arc = lv_arc_create(s_p_loading_box);
    lv_obj_set_size(s_p_loading_arc, 466, 466);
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

    // ======================================================================
    // BLE 連線除錯面板（獨立位於內框區域，與 436 全屏外環零重疊）
    // ----------------------------------------------------------------------
    // 圓形屏適應：框體寬 340px、高 180px，位於 r=192px 內側區域，
    // 與外圍 r=210px 的加載光環完全分層獨立，重繪開銷 < 1.5ms。
    // ======================================================================
    // BLE 連線除錯面板：§71(b) 收進 HUD_DEBUG_UI（出廠版唔編譯）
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

    // ★ §75h（2026-10-06，需求①「P 檔＋充電 UI 重新設計」）：外環由「裝飾滿環」改做
    //   **SOC 進度環** —— MAIN 係暗底滿環（表示 100% 嘅軌跡），INDICATOR 由亮綠按
    //   實際 SOC 掃角度。舊寫法把 INDICATOR 整條 remove 掉、MAIN 用亮綠畫死 360°，
    //   等於用一條訊息量恆為零嘅環扮「充電中」。
    //   ⚠ 466x466 lv_arc 改角度 = 全螢幕重繪（§37 條文），故角度**只在 SOC 變更時寫**，
    //     唔准逐幀寫（見更新段 s_charge_ring_soc 快取）。
    s_arc_charging = lv_arc_create(s_p_charging_box);
    lv_obj_set_size(s_arc_charging, 466, 466);
    // §91②：起點語義**修正**（用家「改為上方為 0%」）。LVGL 8 角度映射：0°=3 點、
    //   90°=6 點（螢幕 y 向下 ⇒ 值递增係順時針）⇒ 12 點鐘係 **270°**。舊註「+90 使
    //   起點落 12 點」用咗錯模型，實際把 0% 推到正下方，所以用家一直見到「0% 喺底」。
    lv_arc_set_rotation(s_arc_charging, CHARGE_RING_ROT);
    lv_arc_set_bg_angles(s_arc_charging, 0, 360);
    lv_arc_set_angles(s_arc_charging, 0, 0);
    // §91②：加粗 8→CHARGE_RING_W(18)。照 §89 已證語義「筆畫帶=[radius−width, radius]」
    //   ⇒ 外緣仍黐面板邊（r 215..233），軌跡同進度同寬先睇到「粗框」而唔係「雙線」。
    lv_obj_set_style_arc_width(s_arc_charging, CHARGE_RING_W, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_arc_charging, lv_color_make(0x0b, 0x3a, 0x27), LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(s_arc_charging, false, LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_arc_charging, CHARGE_RING_W, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(s_arc_charging, lv_color_make(0x00, 0xE6, 0x76), LV_PART_INDICATOR);
    lv_obj_set_style_arc_rounded(s_arc_charging, false, LV_PART_INDICATOR);
    lv_obj_remove_style(s_arc_charging, NULL, LV_PART_KNOB);
    lv_obj_center(s_arc_charging);

    // §91②：閃電符號（自畫 line 段；opa 0 ⇒ 一開始唔畫亦唔佔位）。
    //   §91③ 改位：由「中軸 68×104、時鐘之下 SOC 之上」搬到**續航行左側**（30×46），
    //   即 mockup 嗰條「⚡ +612 km」。x/y 每幀按文字寬度重算太貴 ⇒ 同續航一樣
    //   只喺內容/顏色變更時寫（見更新段 navi_set_charge_bolt + navi_set_pos）。
    s_charge_bolt = lv_obj_create(s_p_charging_box);
    lv_obj_set_size(s_charge_bolt, CHARGE_BOLT_W, CHARGE_BOLT_H);
    make_clean_box(s_charge_bolt);
    lv_obj_set_style_bg_opa(s_charge_bolt, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_charge_bolt, 0, 0);
    lv_obj_set_pos(s_charge_bolt, 120, CHG_Y_RANGE + 3);
    lv_obj_add_flag(s_charge_bolt, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s_charge_bolt, charge_bolt_draw_cb, LV_EVENT_DRAW_MAIN, nullptr);

    s_charge_val_label = lv_label_create(s_p_charging_box);
    // §91③（照用家 mockup）：充電 Hero 由 uni_270→**uni_105**——上面要留位給時鐘、
    //   下面係背景車身（y=200 起），197 高嘅 270 級字放唔落。呢度唔係「縮細就收」：
    //   uni_166 先試過（§91②），但佢要额外拉 101,620 B 字模入映像，而 166 嘅墨底
    //   233 已經插進車身帶 ⇒ 105 先係「放得落＋唔多食 flash」嘅唯一檔位。
    lv_obj_set_style_text_font(s_charge_val_label, &lv_font_uni_105, 0);
    lv_obj_set_style_text_color(s_charge_val_label, lv_color_make(0x00, 0xE6, 0x76), 0);
    lv_label_set_text(s_charge_val_label, "");
    // §82c：s_charge_pct_label（48px「%」）已整條刪除——用家實車拍板「刪除%符號」，
    //   混排基線補償式（y_pct=y_num+lh/2−26）喺 uni_297 下始终走位，真刪較修補誠實（§71(d) 先例）。

    // §75h：狀態字。§82d：由頂帶 y=95 遷到**底部**（頂帶讓給 48px 大時鐘）。
    //   文字只准來自 `charge_label_75h` 已證取值＋剩餘時間；"CHARGING" 三字經
    //   用家拍板刪除（§82d），只剩 COMPLETE／STOPPED／「0H31M LEFT」。
    // §87（2026-10-09）：394→**398**。上面嗰條 48px 續航（montserrat_48 line_height 52
    //   @ TOP_MID y=344）墨跡到 **395**，而本行 16px 盒子 394 起 ⇒ 兩者重疊 394..395
    //   兩行（「+391 km」底俾綠色小字咬咗一啲，就係用家相入嗰種「黐埋」）。落 4 行後
    //   本行 398..415，同續航留 3 行空位；極值角 (55,182) ⇒ r≈190 <215 ✓。
    s_charge_spec_label = lv_label_create(s_p_charging_box);
    lv_obj_set_style_text_font(s_charge_spec_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_letter_space(s_charge_spec_label, 2, 0);
    lv_obj_set_style_text_color(s_charge_spec_label, lv_color_make(0x00, 0xE6, 0x76), 0);
    lv_label_set_text(s_charge_spec_label, "");
    // §91③：398→CHG_Y_STATUS(392)。上面條續航行（336..388）要騰俾「⚡＋續航」組合，
    //   本行墨跡 392..412；y=412 帶內半寬 √(215²−179²)=119 ⇒ 可用寬 238，
    //   最長字串 "CHARGE COMPLETE"（ms_16＋letter_space 2）≈195 ✓。
    lv_obj_align(s_charge_spec_label, LV_ALIGN_TOP_MID, 0, CHG_Y_STATUS);

    // §75h：s_charge_kw_label 整條刪走。`chargingPowerKw` 喺 TS$ 45-byte 冇純量載體
    //   （TeslaSerial.h 明寫「固定 0，暫不驅動 UI」），留一個永遠隱藏嘅 label 係死碼；
    //   §71(d) 已立「結構上做不到嘅嘢要真刪」嘅先例。
    // ★ §82d 充電版面重排（用家實車拍板「重新設計」）：
    //   ① 時間由 16px 副行小字升做**頂帶主角**（48px，擺喺原 CHARGING 位置）；
    //   ② 里程 28→48px 放大；
    //   ③ 舊 flex row（s_charge_time_row）連同「+391 km 22:23」挤一行嘅設計真刪。
    // §82d：時鐘重新設計——用家拍板「大過下面個 +391km(48px)」＋「仲係太小」兩輪。
    //   LVGL 8.3 內置 Montserrat 上限 48、uni 數碼字冇冒號 ⇒ 方案：HH／MM 兩段
    //   uni_80（§91② 用家「時間顯示縮少」：76→59 line box，仍大過 48px 續航行），
    //   冒號以兩粒 10×10 圓點補。位置 y=40：圓幕頂帶可用半寬 ≈130px，時鐘組總寬 222px 安全。
    s_charge_clock_lbl = lv_label_create(s_p_charging_box);
    lv_obj_set_style_text_font(s_charge_clock_lbl, &lv_font_uni_80, 0);
    lv_obj_set_style_text_color(s_charge_clock_lbl, lv_color_white(), 0);
    lv_label_set_text(s_charge_clock_lbl, "");

    s_charge_clock_lbl2 = lv_label_create(s_p_charging_box);
    lv_obj_set_style_text_font(s_charge_clock_lbl2, &lv_font_uni_80, 0);
    lv_obj_set_style_text_color(s_charge_clock_lbl2, lv_color_white(), 0);
    lv_label_set_text(s_charge_clock_lbl2, "");

    s_charge_clock_dot1 = lv_obj_create(s_p_charging_box);
    s_charge_clock_dot2 = lv_obj_create(s_p_charging_box);
    for (lv_obj_t* d : { s_charge_clock_dot1, s_charge_clock_dot2 }) {
        lv_obj_set_size(d, 10, 10);
        make_clean_box(d);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(d, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(d, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(d, 0, 0);
    }

    s_charge_range_lbl = lv_label_create(s_p_charging_box);
    lv_obj_set_style_text_font(s_charge_range_lbl, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(s_charge_range_lbl, lv_color_white(), 0);
    lv_label_set_text(s_charge_range_lbl, "");
    // §91③：344→CHG_Y_RANGE(336)，而且唔再用 TOP_MID 置中——左邊要多一粒閃電，
    //   成組（閃電＋文字）先中心化，否則文字會偏右（§82c 同一條坑）。座標喺更新段
    //   按實際文字寬度計，只喺變更時寫。
    lv_obj_set_pos(s_charge_range_lbl, 140, CHG_Y_RANGE);

    // §91②：§85 嗰三粒「能量流動」橫排（y=316）廢——用家要嘅係「**框**加入充電流水線」，
    //   所以動畫 belongs 喺環度，唔喺文字同續航之間插多一行（嗰行正係 §87 重疊嘅源頭）。
    //   現行：6 粒 10 px 白點沿環 12 格追逐（頭亮尾淡），250 ms 一格 ⇒ 3 s 一圈。
    //   成本：同 §85 完全一樣（一個相位＝一次失效＝一次全幀推送），只係多啲物件；
    //   未入電 ⇒ 全淡並均匀分佈（照「有冇入電」呢條第二視覺通道，§85③ 語義保留）。
    chargeFlowSlotsInit();
    for (int i = 0; i < CHARGE_FLOW_N; i++) {
        lv_obj_t* d = lv_obj_create(s_p_charging_box);
        lv_obj_set_size(d, CHARGE_FLOW_DOT, CHARGE_FLOW_DOT);
        make_clean_box(d);
        lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(d, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(d, 40, 0);
        lv_obj_set_style_border_width(d, 0, 0);
        const int slot = (i * 2) % CHARGE_FLOW_SLOTS;      // 靜態態：60° 均匀
        lv_obj_set_pos(d, s_charge_flow_slot[slot].x, s_charge_flow_slot[slot].y);
        s_charge_flow[i] = d;
    }

    // ================= R 檔：倒車超聲波雷達專屬版面 =================
    s_r_reverse_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_r_reverse_box, 466, 466);
    make_clean_box(s_r_reverse_box);
    lv_obj_set_style_bg_opa(s_r_reverse_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_r_reverse_box, 0, 0);
    lv_obj_center(s_r_reverse_box);
    lv_obj_add_flag(s_r_reverse_box, LV_OBJ_FLAG_HIDDEN);

    s_r_dist_label = lv_label_create(s_r_reverse_box);
    // §85 需求②：R 檔車速同 D/P/N 統一 uni_270（舊 uni_166 ⇒ 倒車先至最細一個級）
    lv_obj_set_style_text_font(s_r_dist_label, &lv_font_uni_270, 0);
    lv_obj_set_style_text_color(s_r_dist_label, lv_color_white(), 0);
    lv_label_set_text(s_r_dist_label, "0.5");
    lv_obj_align(s_r_dist_label, LV_ALIGN_CENTER, 0, 3);

    s_r_unit_label = lv_label_create(s_r_reverse_box);
    lv_obj_set_style_text_font(s_r_unit_label, &lv_font_montserrat_18, 0);
    lv_obj_set_style_text_letter_space(s_r_unit_label, 2, 0);
    lv_obj_set_style_text_color(s_r_unit_label, lv_color_make(200, 210, 220), 0);
    lv_label_set_text(s_r_unit_label, "METERS");
    // §85 需求②連動：主字升做 270 ⇒ 单位由 91 退到 122 先唔會疊字。
    //   §87 量實（舊註「墨底緣 ≈y 100」係錯）：主字 @CENTER(0,3) label h=197 ⇒ y=137、
    //   墨跡 138..334；本單位 @CENTER(0,122) montserrat_18 lh≈24 ⇒ y=343..366 ⇒ 留 9 行空。
    lv_obj_align(s_r_unit_label, LV_ALIGN_CENTER, 0, 122);

    // §87（2026-10-09）：**R 檔「REV | n km/h」速度膠囊整條刪除**（原 1845–1868）。
    //   唔係嫌佢醜，係佢同自己嘅邻居喺幾何上無解：
    //     · 主字升 uni_270（§85②）⇒ 墨底緣到 y 334，單位「km/h」要退落 122（y 343..366）
    //     · 膠囊喺 BOTTOM_MID −106 ⇒ y 330..359、x 160..305
    //     ⇒ 膠囊**同時**壓住單位（56×16）同主字腳（145×4），同 RR 膠囊再撞 18×23。
    //     底部帶已經俾「主字 334／單位 343..366／胎壓膠囊 334..361／檔位徽章 378..422」
    //     排滿，30px 高嘅膠囊喺圓幕上搵唔到第二格。
    //   資訊層面佢亦係純重複：速度已經係 R 檔主字（§84 收口：raw76 冇測距欄位 ⇒ R 主
    //   視覺＝車速），「R」本身由檔位徽章承載 ⇒ 照 §71(d)「結構上多餘嘅嘢要真刪」先例
    //   刪除，唔留恆隱藏死物件。

    s_r_corner_l = lv_label_create(s_drive_layer);
    lv_obj_set_style_text_font(s_r_corner_l, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(s_r_corner_l, lv_color_make(255, 149, 0), 0);
    lv_label_set_text(s_r_corner_l, "◀");
    lv_obj_align(s_r_corner_l, LV_ALIGN_LEFT_MID, 25, 0);
    lv_obj_add_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);

    s_r_corner_r = lv_label_create(s_drive_layer);
    lv_obj_set_style_text_font(s_r_corner_r, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(s_r_corner_r, lv_color_make(255, 149, 0), 0);
    lv_label_set_text(s_r_corner_r, "▶");
    lv_obj_align(s_r_corner_r, LV_ALIGN_RIGHT_MID, -25, 0);
    lv_obj_add_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);

    // 檔位標籤 (底部單一檔位顯示)
    s_gear_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_gear_box, 48, 44);
    make_clean_box(s_gear_box);
    lv_obj_set_style_radius(s_gear_box, 12, 0);
    lv_obj_set_style_border_width(s_gear_box, 2, 0);
    lv_obj_align(s_gear_box, LV_ALIGN_BOTTOM_MID, 0, -44);

    s_gear_label = lv_label_create(s_gear_box);
    lv_obj_set_style_text_font(s_gear_label, &lv_font_montserrat_22, 0);
    lv_obj_set_style_text_color(s_gear_label, lv_color_white(), 0);
    // §82c：初始文字由「D」改空字串——舊寫法係實測「P 檔顯示 D」嘅其中一半根源
    //   （UI 重建後快取殘留 ⇒ 創建時嘅 "D" 再冇被覆蓋）。空字串令首幀必定刷新。
    lv_label_set_text(s_gear_label, "");
    lv_obj_center(s_gear_label);

    // §85①：車門/BSM/TPMS 文字警示膠囊（s_door_warning_box + 紅點 + label）與
    //   AP 狀態文字膠囊（s_ap_status_box + 藍點 + label）**整組刪除** —— 用家指令
    //   「仲有咩地方會顯示 alert message，全部取消」。語義由非文字層接手：
    //   車門 6 區紅弧、BSM 紅漸變帶（⑧）、胎壓四角膠囊閃紅（⑥）、
    //   AP 圓框閃動（⑩⑪）、AEB 紅背景（⑫）。


    // §55 R7 驅動模式徽章（item 7：driveMode 早已解析但 HUD 無任何呈現）：
    //   D 檔顯示單字 C/S/I（舒適/標準/狂暴）。
    //   位置幾何：BOTTOM_LEFT(-80,-152) → 框 (80..124, 256..300)，
    //   最遠角 r≈167 ≤215 圓內。
    //   ⚠ §71(d)：原本寫「左下角鏡像限速牌／與右側限速牌 (328..386) 對稱」——限速牌
    //   已跟高德導航整條刪除，對稱參照物唔再存在；座標本身唔改（仍然圓內、仍唔撞帶）。
#if HUD_AUX_BADGES
    s_drive_mode_box = lv_obj_create(s_drive_layer);
    lv_obj_set_size(s_drive_mode_box, 44, 44);
    lv_obj_set_style_radius(s_drive_mode_box, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(s_drive_mode_box, lv_color_make(0x14, 0x17, 0x1C), 0);
    lv_obj_set_style_bg_opa(s_drive_mode_box, LV_OPA_80, 0);
    lv_obj_set_style_border_width(s_drive_mode_box, 3, 0);
    lv_obj_set_style_border_color(s_drive_mode_box, lv_color_white(), 0);
    lv_obj_align(s_drive_mode_box, LV_ALIGN_BOTTOM_LEFT, 80, -152);  // §64 修正：-80→80，原值使徽章整隻出屏（circle_fit r=323 FAIL）
    lv_obj_add_flag(s_drive_mode_box, LV_OBJ_FLAG_HIDDEN);

    s_drive_mode_label = lv_label_create(s_drive_mode_box);
    lv_obj_set_style_text_font(s_drive_mode_label, &lv_font_montserrat_24, 0);
    lv_label_set_text(s_drive_mode_label, "S");
    lv_obj_center(s_drive_mode_label);
#endif  // HUD_AUX_BADGES（§71b：C/S/I 徽章預設唔渲染）
}

// ==============================================================================
// BLE 連線除錯面板的內容產生（2026-09-20）
// ------------------------------------------------------------------------------
// 設計要點
// --------
// 1. **只在整塊文字改變時才寫 label**。面板每幀都會被請求重繪（因為要顯示
//    「已停留多久」這種會走的數字），但整塊字串只有真的變了才 set_text ——
//    否則就是本專案明令禁止的「逐幀無條件寫 label」髒矩形風暴。
//
// 2. 顯示格式刻意用等寬感的固定欄位（`%-9s` 等），讓狀態名對齊，
//    這樣在車上用手機拍照後仍看得清楚。
//
// 3. 「停留時長」單獨顯示且會持續跳動，是刻意的 —— 它是判斷「卡死」
//    與「正在緩慢重試」的關鍵：若時長一直停在 0.x 秒但狀態反覆跳，
//    代表在死循環重試；若時長持續累加到幾十秒不動，代表卡死在該狀態。
// ==============================================================================
// （bleStateNamePublic / bleFailNamePublic 已宣告於 TeslaSerial.h）

static void naviui_render_ble_debug(uint32_t now) {
    if (!s_ble_dbg_label) return;

    static uint32_t s_last_render_ms = 0;
    if (now - s_last_render_ms < 1000) return;
    s_last_render_ms = now;

    BleDiagnostics d = g_TeslaSerial.getBleDiag();

    // 時間戳：以「開機後 mm:ss」表示（§45.8：去掉 .d，降低內容變化頻率）。
    uint32_t secs = d.bootMs / 1000;

    char buf[512];
    int n = 0;

    // ★ §43：原本 9 處一律寫成 `n += snprintf(buf + n, sizeof(buf) - n, ...)`。
    //   snprintf 回傳的是「**若緩衝區夠大應該寫入**的長度」，不是實際寫入量；
    //   內容被截斷時 n 會超過 sizeof(buf)，而 `sizeof(buf) - n` 是 size_t
    //   ⇒ 下溢成巨大值 ⇒ 下一個 snprintf 直接寫到 buf[512] 之外（**堆疊溢位**）。
    //    §41 新增的 "FW %s" 一行把總長度往上推，讓這個潛在缺陷更容易被觸發。
    //   本巨集保證 n ∈ [0, sizeof(buf)-1]，且 cap 為 0 時只形成合法的尾端指標。
    //   ★ 2026-09-22 §45：第一個參數**必須是字串字面值**（呼叫端只傳格式 + 參數）。
    //     巨集內部寫成 `"" fmt_literal` ⇒ 若有人誤傳 `buf + n`，
    //     `"" buf + n` 會**直接編譯失敗**（編譯期強制，不依賴人記得）；
    //     且格式仍是字面值 ⇒ 保留編譯器的 -Wformat 引數型別檢查。
    //     ⚠ §43 的回歸：巨集定義改了，9 個呼叫端卻仍留著舊的
    //       `buf + n, sizeof(buf) - n,` 前綴 ⇒ 格式字串變成 buf 自己
    //       ⇒ 面板整塊字顯示不出來（編譯器不會警告：格式不是字面值）。
#define NAVIUI_BUF_APPEND(fmt_literal, ...)                                        \
    do {                                                                           \
        size_t _cap = (n < (int)sizeof(buf)) ? (sizeof(buf) - (size_t)n) : 0u;     \
        int _w = snprintf(buf + n, _cap, "" fmt_literal, ##__VA_ARGS__);           \
        n += (_w < (int)_cap) ? _w : (((int)_cap > 0) ? (int)_cap - 1 : 0);        \
        if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;                    \
    } while (0)

    // ⓪ 版本 + 建置編號 —— 放最上方，實車拍照回報時一眼可見。
    //    卡在 CONNECTING 時，這一行回答「這台裝置跑的是哪一版」，
    //    是排查「改了卻沒生效」的第一個問題。
    NAVIUI_BUF_APPEND("FW %s\n", naviui_fw_version());

    // ① 狀態機 + 停留時長（§45.8：去掉 .d；閘門 1 秒，秒數逐秒跳動）
    NAVIUI_BUF_APPEND(
                  "[%s] T+%u:%02u  %us\n",
                  bleStateNamePublic((uint8_t)d.state),
                  (unsigned)(secs / 60), (unsigned)(secs % 60),
                  (unsigned)(d.stateElapsedMs / 1000));

    // ② 目標 MAC（§80：CH9141 HW/RX/TX/波特率欄位隨 TS$ 鏈路刪除）
    NAVIUI_BUF_APPEND(
                  "tgt:%s\n",
                  d.targetMac[0] ? d.targetMac : "(none)");

    // ③ 錯誤碼 + 重試
    NAVIUI_BUF_APPEND(
                  "ERR:%s  retry:%u/%u\n",
                  bleFailNamePublic((uint8_t)d.lastFail),
                  (unsigned)d.attempts, (unsigned)d.totalAttempts);

    // （④ AT 回應行已隨 §80 CH9141 刪除；編號留空不重排）
    // ⑤ 掃描到的裝置（最多列 3 筆，含 RSSI 與是否命中）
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
    naviui_speed_lag_tick_75i(now);   // §75i：量 update 間距（幀距），同 lag= 一起歸因
#endif
    // ★ §68（2026-09-26）即時優先閘門：上游積壓排空、車機 ts 跳頭追上即時的瞬間，
    //   resyncEpoch +1。此時所有數字滾動一律直接對齊最新值——被取代嘅歷史中間值
    //   已經喺 TeslaSerial 層丟棄，這裡再逐格「補播」一次就係使用者抱怨嘅
    //   「一段一段顯示出嚟」。
    static uint32_t s_last_resync_epoch = 0xFFFFFFFF;
    if (car.resyncEpoch != s_last_resync_epoch) {
        s_last_resync_epoch = car.resyncEpoch;
        s_speed_roll.resync();
        s_soc_roll.resync();
    }

    uint32_t elapsed = now - s_boot_time;
#if HUD_DEBUG_UI
    bool in_self_test = (elapsed < 1500);
#else
    // §71(b)：出廠版唔跑「開機 1.5 秒假訊號自檢」。呢個計時器會令轉向弧／
    //   車門弧／BSM／TPMS 全部喺無任何車況資料時亮一次，喺車上屬於誤導性
    //   顯示（駕駛可能以為真嘅有盲區警示），而且佢係「假資料入到真實渲染
    //   路徑」——枱架要覆核燈號時先至用開發環境重啟。
    bool in_self_test = false;
#endif
    float fade_k = 0.0f;
    if (elapsed >= 1500 && elapsed < 1800) {
        fade_k = 1.0f - (float)(elapsed - 1500) / 300.0f;
    }

    // 1. 遠光燈渲染：§59 整組移除（bar＋「HIGH BEAM」字樣＋200ms 淡入淡出）。
    //    isHighBeam 仍由 TeslaSerial 解碼（數據層，供 [TS$ PKT] 與第二程 A2/A3
    //    仲裁用），但显示層零消費者 —— 見 NaviUI 顶部 s_r_border_flash 處註解。

    // ★ 2026-09-23 §47 設計評審 #1：能耗／動能回收回饋（D 檔）——速度差分推估器
    //   背景事實：powerKw 與 chargingPowerKw 因協定 mux 通道（payload[41]/[42]）
    //   索引↔語意尚未還原而**恆為 0**（證據：TeslaSerial.cpp §12.1「功率欄位：來源
    //   未定，不臆測 → s_car.powerKw = 0;」、TeslaSerial.h 欄位註解、TASKS.md
    //   §12.9）⇒ 下方 `car.powerKw > 25 / < -10` 的加速/回收背景分支是**死代碼，
    //   從不觸發**——駕駛行車中得不到任何能耗回饋＝痛點。
    //   取捨：寧可用真實車速差分「推估」加速度、驅動既有背景漸變路徑（不造新假
    //   數值、不顯示 kW 數字），也不放死代碼；powerKw 條件原樣保留（|| 併入），
    //   協定還原後自動接管。
    //   ⚠ 待實機驗證：speed 單位尚未定案（TeslaSerial.h open_questions[SPEED_UNIT]）
    //   ——此處依 km/h 換算（/3.6）；若實測為 mph，推估加速度會低估約 38%，
    //   需連帶下修 ±0.8 / ±0.4 閾值。
    int accel_state = 0;   // +1 加速態 / -1 回收・煞車態 / 0 無回饋（僅 D 檔且非 HOLD 時可能非 0）
    float accel_mag = 0.0f; // §55：|a| 幅值 (m/s²)，供能耗條強度分級用（item 4）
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
            // §47 perf（實機量測 2026-09-23）：背景換色 = 一次 466x466 全螢幕失效
            //   （一次 flush 實測 86–147ms）。速度鋸齒/抖動會讓 hold 在 0↔±1 每幀
            //   翻轉 → 每秒十幾次全屏重繪 → fps 由 40+ 崩到 ~2。故新狀態必須
            //   連續穩定 ≥800ms 才放行給背景；0.8/0.4 滯現之上再加一層時間去抖。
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

    // 2. 全屏動態背景顏色 (R檔紅底隨測距加深 + 外框閃爍 / N檔灰底 / 加速琥珀漸變(§47#1 速度推估) / 回收綠漸變)
    // 效能與防撕裂核心：僅在背景狀態實質改變時才設定樣式，嚴禁每幀重複呼叫造成 466x466 全屏持續失效！
    static uint8_t s_last_bg_type = 255;
    static uint8_t s_last_bg_r = 0, s_last_bg_b = 0, s_last_bg_opa = 0;
    bool flash_toggled = false;                  // §62f R3：本 pass 有冇發生全屏翻色（合併錨點）
    uint8_t effort_state = 0; // §54：0 無回饋 / 1 加速 / 2 回收（僅驅動 466×16 能耗條）
    uint16_t effort_est_w = 0;  // §83：功率死區時用速度差分推估嘅條寬（0=用真功率）
    uint8_t current_bg_type = 0; // 0: TRANSP, 1: N, 2: ACCEL(§54 起由能耗條取代), 3: REGEN(同), 4: REVERSE
    uint8_t cur_r = 0, cur_b = 0, cur_opa = LV_OPA_TRANSP;

    if (car.gear == 'R') {
        current_bg_type = 4;
        // §56：雷達無資料（sentinel 0）時按「最遠 2.5m」處理——維持基礎紅底、
        //   唔好深紅、唔好爆閃（否則一入 R 就俾人「撞牆」錯覺，同 STOP 誤報同源）。
        float d = car.radarValid ? car.radarDistanceM : 2.5f;
        if (d < 0.2f) d = 0.2f;
        if (d > 2.5f) d = 2.5f;
        float k = (2.5f - d) / 2.3f;
        cur_r = 55 + (uint8_t)(175.0f * k);
        cur_b = (uint8_t)(12.0f * k);
        cur_opa = LV_OPA_40 + (uint8_t)((LV_OPA_COVER - LV_OPA_40) * k);

        if (car.radarValid && car.radarDistanceM <= 2.0f) {
            navi_show(s_r_border_flash);
            uint32_t period_ms = 120 + (uint32_t)(powf(fmaxf(0.0f, (d - 0.2f) / 1.8f), 1.3f) * 950.0f);
            // ★ §47：這個圓框是 **466x466 的物件**，每次閃爍都是全螢幕失效一次
            //   （單次 flush 實測 27–166 ms）。原本最低 120 ms ⇒ 極近距離時每秒
            //   8 次全螢幕重繪 ⇒ R 檔幾乎卡死。最短周期改成 240 ms：
            //   仍是明顯的急閃（每秒最多 4 次），全屏重繪負載直接減半。
            if (period_ms < 240) period_ms = 240;
            bool flash_on = ((now % period_ms) < (period_ms / 2));
            static int8_t s_last_flash_on = -1;
            if ((int8_t)flash_on != s_last_flash_on) {
                g_navi_fullinv[NAVI_FULLINV_FLASH]++;   // §51：466x466 邊框翻色＝整屏失效
                flash_toggled = true;                   // §62f R3：本 pass 出現全屏錨點
                s_last_flash_on = flash_on;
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
        }
    } else {
        lv_obj_add_flag(s_r_border_flash, LV_OBJ_FLAG_HIDDEN);
        if (car.gear == 'N') {
            current_bg_type = 1;
            cur_opa = LV_OPA_70;
        } else if (car.gear == 'D' && (car.powerBarPx > 0 || accel_state != 0)) {
            // §82（2026-10-08 小程序對帳）：能耗條改食 **真功率**（battV×current；
            //   dead zone ≤3kW 行駛／≤2kW 回充已喺 Raw76Codec 歸 0 ⇒ powerBarPx>0
            //   即「條該出現」。舊觸發 `powerKw>25 || accel_state` 係功率欄位
            //   未還原年代嘅後備推估；地面真相（小程序）淨係用功率 ⇒ 跟返。
            // ★ 必須限 D 檔：P 檔充電功率 ~7–11kW 會過死區令條喺充電畫面亂閃。
            // §83（用家回報「加減速顯示唔明顯」）：功率條死區內（<3kW 慢行／輕回收）
            //   補返速度差分推估做後備視覺——真功率優先，推估只喺功率條唔出時頂上。
            effort_state = car.powerIsRegen ? 2 : 1;   // 1 行駛(琥珀)／2 回充(綠)
            if (car.powerBarPx == 0) {
                // ★ §90（用家：「加速踏板改為下半屏漸變綠色」）：踏板開度由呢度**退出**
                //   ——舊 §84 係用 `max(速度差分, 踏板開度)` 撑闊能耗條，而家踏板嘅視覺語義
                //   交俗下半屏綠色漸變層（見下面 s_pedal_layer 段）。能耗條還原成**純功率／
                //   純速度差分**，同 §82「條食真功率」嘅地面真相一致。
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

    // ★ §47 流暢度（實測 2026-09-23）：R 檔紅底隨雷達距離**連續**加深，
    //   每一幀都算出新的 (r,b,opa) ⇒ 每幀一次 466x466 全屏失效。
    //   [FLUSH_PERF] 實測全屏 flush 27–170 ms ⇒ 動態 fps 崩到 1.5–3。
    //   對策：①把連續漸變量化成有限階梯（40–100% 透明度的底色上，
    //   26/255 的色差肉眼難辨）；②顏色微調設 200 ms 最短間隔，
    //   全屏重繪上限壓到 5 次/秒。換檔（type 變更）是狀態改變，立即生效。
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
    // §62f R3（合併失效，源自 §62.2：換檔窗口全屏 round 由 ≥2 壓到 1）：
    //   色階微調過咗 §47 嘅 200 ms 節流後唔好即刻自己開多一次全屏 round——先掛起，
    //   若同 pass 有邊框翻色（flash_toggled）就搭同一 round 套用；最多再多掛 200 ms
    //   硬上限兜底（紅底漸深本身就係慢语义，200→400 ms 最壞滯後肉眼不可見）。
    //   換檔（type 變更）照舊即時生效：佢同 show/檔位框浮現本来就在同一 pass ⇒ 同 round。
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
        g_navi_fullinv[NAVI_FULLINV_BG]++;         // §51 歸因：一次底色套用＝一次全屏失效
        s_bg_apply_ms = now;
        s_last_bg_type = current_bg_type;
        s_last_bg_r = cur_r;
        s_last_bg_b = cur_b;
        s_last_bg_opa = cur_opa;

        if (current_bg_type == 4) {
            // ★ §47 流暢度：s_bg_layer 是最底層、底下就是純黑螢幕（lv_scr_act
            //   於 setup 時已設 lv_color_black），所以「半透明底色」在視覺上
            //   完全等同「先把顏色乘上 alpha 的不透明顏色」。改成 OPA_COVER
            //   讓 LVGL 走純填充，而不是對 217,156 個像素逐筆点混合。
            lv_obj_set_style_bg_color(s_bg_layer, lv_color_make(premul_bg(cur_r, cur_opa), 0, premul_bg(cur_b, cur_opa)), 0);
            lv_obj_set_style_bg_grad_dir(s_bg_layer, LV_GRAD_DIR_NONE, 0);
            lv_obj_set_style_bg_opa(s_bg_layer, LV_OPA_COVER, 0);
        } else if (current_bg_type == 1) {
            lv_obj_set_style_bg_color(s_bg_layer, lv_color_make(premul_bg(65, cur_opa), premul_bg(70, cur_opa), premul_bg(80, cur_opa)), 0);
            lv_obj_set_style_bg_grad_dir(s_bg_layer, LV_GRAD_DIR_NONE, 0);
            lv_obj_set_style_bg_opa(s_bg_layer, LV_OPA_COVER, 0);
        } else {
            // §54：原 type 2（整屏琥珀加速）／type 3（整屏綠回收）已刪除——
            // 那兩條路每次套用都是一次 466×466 整屏失效，改由底部能耗條呈現。
            lv_obj_set_style_bg_opa(s_bg_layer, LV_OPA_TRANSP, 0);
        }
    }

    // §54→§55 能耗回饋條：狀態跨越時顯隱＋著色；顯示期間依 |a| 連續分級
    //   （item 4「加減速應該有強度之分」）：
    //   • 條長 48→148px 隨 |a| 線性增長（|a|≥3 m/s² 為滿格＝急加速）；
    //   • 急加速（|a|≥2.2）再加濃：琥珀 #FF9500 → 紅橙 #FF3B30 線性混色；
    //   • 回收走綠色同套邏輯。
    //   ⚠ 原 §54 只有二值（亮／熄）＋色帶感來自整屏路徑的 &~0x1F 量化；
    //   本條面積 ≤148×16（≈全幕 2.4%），改連續寫入只髒一個小框，成本可忽略，
    //   故這裡不做量化、僅做「值有變化才寫」的 dirty-check（PROCESS_RULES 讀回比較）。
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
    if (s_effort_state != 0) {
        // §82：條長直接用 Raw76Codec 嘅 powerBarPx（0..222；222px＝108kW 行駛
        //   滿格／81kW 回充滿格；performance drivetrain 135kW 上限已喺解碼層處理）。
        // §83：功率死區（powerBarPx==0）時改用速度差分推估寬 effort_est_w，
        //   令輕加速／滑行回收都有視覺回饋（用家：「加減速顯示唔明顯」）。
        uint16_t w = (car.powerBarPx > 0) ? uint16_t(car.powerBarPx) : effort_est_w;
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
    }
#endif  // HUD_AUX_BADGES（§71b：能耗條渲染）

    // ================= §90 加速踏板 ⇒ 下半屏綠色漸變 =================
    // 用家：「加速踏板改為下半屏漸變綠色」⇒ 踏板開度嘅視覺載體由「撐闊底部能耗條」
    //   （舊 §84 嘅 max(速度差分, 踏板) ）改成**成个下半屏嘅綠→黑垂直漸變**，踩得越深
    //   綠得越濃。呢度同 §54「刪咗整屏琥珀／綠兩條路」唔矛盾：§54 刪嘅係**逐幀連續**
    //   寫入嘅全屏漸層（每幀一次 466×466 失效），本層靠**量化 5 級＋120 ms 節流**把
    //   更新頻率封死喺 ≤8 次/秒，而且只在踏板真係郁時存在，閒時 HIDDEN 零寫入。
    //   判詞（交用家實機）：拖 simulator 嘅 accelPedal slider 由 0 推上 255 ⇒ 下半屏由
    //   屏中心向下慢慢「著綠」，放腳即刻退返黑；行車時唔准睇到一格一格嘅跳色（5 級
    //   之間嘅亮度差係照 pedal_gain 表等距分，喺 AMOLED 上屬剛可分辨）。
    {
        static const uint8_t pedal_gain[6] = {0, 60, 110, 165, 215, 255};
        uint8_t lvl = 0;
        if (!in_self_test && car.gear == 'D' && car.accelPedalRaw > 0) {
            // 0..255 → 1..5 級（+51 做四捨五入，唔使整數除法截走晒頭段行程）
            uint16_t q = (uint16_t)((car.accelPedalRaw * 5u + 51u) / 255u);
            lvl = (uint8_t)(q < 1u ? 1u : (q > 5u ? 5u : q));
        }
        static uint8_t s_pedal_lvl_last = 0xFF;
        static uint32_t s_pedal_apply_ms = 0;
        // 節流：加壓最多 120 ms 一次；退踏（lvl 歸 0）永遠即時放行（安全語義唔准拖）。
        const bool throttled = (lvl != 0) && s_pedal_lvl_last != 0xFF &&
                               (uint32_t)(now - s_pedal_apply_ms) < 120u;
        if (lvl != s_pedal_lvl_last && !throttled) {
            s_pedal_lvl_last = lvl;
            s_pedal_apply_ms = now;
            const uint8_t g = pedal_gain[lvl];
            // 頂黑＋底「綠×開度」再配 OPA_COVER ⇒ 純填充，唔逐像素混合（§47 同款）
            lv_obj_set_style_bg_grad_color(s_pedal_layer,
                                           lv_color_make((uint8_t)(6u * g / 255u),
                                                         (uint8_t)(210u * g / 255u),
                                                         (uint8_t)(120u * g / 255u)), 0);
            if (lvl == 0) lv_obj_add_flag(s_pedal_layer, LV_OBJ_FLAG_HIDDEN);
            else navi_show(s_pedal_layer);
            g_navi_fullinv[NAVI_FULLINV_BG]++;   // §51 歸因：同底色同類（一次寫＝一次整幀）
        }
    }

    // ================= §82 限速牌＋超速閃爍＋車內外溫度 =================
    // 小程序同款行為：有限速牌先顯示數字；超速（speed>=limit && speed>=60）紅白 250ms 交替閃。
    //   write-only-on-change：數值無變且閃爍相位未翻 → 零 LVGL 寫入（呢個尺寸 label
    //   失效只涉及自身小髒矩形，唔會觸發全屏 flush，但逐幀 set_text 仍會白費 CPU）。
    {
        // §82d：充電版面唔顯示限速牌／車內外溫度——呢兩樣係行車元素（用家實車問
        //   「60 22|28 是什麼」即證佢哋喺充電場面冇溝通價值），入 P 檔充電即隱藏。
        const bool charge_ui_topband_off = (car.gear == 'P' && charge_view_active(car));
        // §84（2026-10-09 用家指示）：停用限速牌顯示 — lim 恆 -1 ⇒ 行下面隱藏分支，
        //   解碼鏈（car.speedLimitKmh/speeding）照留，要重啟只是删返一行。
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

        // 車內外溫度：各自有 Valid 閘（raw∈{0,2047}=SNA 唔顯示）；其中一邊有效就顯示。
        //   write-only-on-change：整數 °C 無變 → 零寫入；Valid 消失 → 隱藏。
        int8_t tin  = car.insideTempValid  ? (int8_t)lroundf(car.insideTempC)  : INT8_MIN;
        int8_t tout = car.outsideTempValid ? (int8_t)lroundf(car.outsideTempC) : INT8_MIN;
        bool any_valid = (tin != INT8_MIN) || (tout != INT8_MIN);
        bool want_hidden = !any_valid || charge_ui_topband_off;   // §82d：充電時隱藏溫度
        bool is_hidden = lv_obj_has_flag(s_temp_label, LV_OBJ_FLAG_HIDDEN);
        if (tin != s_temp_in_last || tout != s_temp_out_last) {
            s_temp_in_last = tin;
            s_temp_out_last = tout;
            if (any_valid) {
                char buf[24];
                if (tin != INT8_MIN && tout != INT8_MIN)
                    snprintf(buf, sizeof(buf), "%d\xb0|%d\xb0", (int)tin, (int)tout);
                else if (tin != INT8_MIN)
                    snprintf(buf, sizeof(buf), "%d\xb0", (int)tin);
                else
                    snprintf(buf, sizeof(buf), "%d\xb0", (int)tout);
                navi_label_set_text(s_temp_label, buf);
            }
        }
        if (want_hidden != is_hidden) {
            if (want_hidden) lv_obj_add_flag(s_temp_label, LV_OBJ_FLAG_HIDDEN);
            else navi_show(s_temp_label);
        }

        // §84 車燈＝上方 90° 三段弧：高燈 ⇒ 藍 #0A84FF 中間最亮、兩端漸淡（opa 90/255/90）；
        //   只有大燈（近光）⇒ 灰白 #C7C7CC 三段實色；全熄 ⇒ 收弧。pack 不變 ⇒ 零寫入（§37）。
        //   FOG 冇官方邊框語義，保留細字文字提示。
        {
            const int pack = (car.isHighBeam ? 4 : 0) | (car.isLowBeam ? 2 : 0) |
                             (car.isFogLight ? 1 : 0);
            if (pack != s_light_last_pack) {
                s_light_last_pack = pack;
                if (pack & 6) {
                    const bool hi = (pack & 4);
                    lv_color_t want = hi ? lv_color_make(0x0A, 0x84, 0xFF)
                                         : lv_color_make(0xC7, 0xC7, 0xCC);
                    static const lv_opa_t k_opa_hi[3]  = { 90, 255, 90 };  // 藍：中段漸變
                    static const lv_opa_t k_opa_lo[3]  = { 255, 255, 255 };// 灰白：實色
                    for (int i = 0; i < 3; i++) {
                        if (lv_color_to32(lv_obj_get_style_arc_color(s_light_arc[i], LV_PART_MAIN)) !=
                            lv_color_to32(want))
                            lv_obj_set_style_arc_color(s_light_arc[i], want, LV_PART_MAIN);
                        lv_obj_set_style_arc_opa(s_light_arc[i],
                                                 hi ? k_opa_hi[i] : k_opa_lo[i], LV_PART_MAIN);
                        navi_show(s_light_arc[i]);
                    }
                } else {
                    for (int i = 0; i < 3; i++)
                        lv_obj_add_flag(s_light_arc[i], LV_OBJ_FLAG_HIDDEN);
                }
                // §84（2026-10-09 用家指示）：FOG 文字提示刪除 — 霧燈無邊框語義、
                //   用家唔要，s_light_label 恆隱藏（解碼鏈 isFogLight 照留）。
                if (!lv_obj_has_flag(s_light_label, LV_OBJ_FLAG_HIDDEN))
                    lv_obj_add_flag(s_light_label, LV_OBJ_FLAG_HIDDEN);
            }
        }
    }

    // §84 煞車效果：踩腳煞 ⇒ 紅環亮起；**力度用車速斜率推估**（protocol 只有 1-bit
    //   driverBrakeApply，無連續煞車壓力 ⇒ 照 LedLink 硬煞同款方法：短窗 speed 降幅）。
    //   細力 ⇒ 3px 淡紅（opa 110）；大力 ⇒ 9px 亮紅（opa 255）。10Hz 更新、
    //   只喺粗細/亮度落檔先寫樣式（§37 write-only-on-change）。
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

    // ================= 開機自檢與指示弧線控制 (Cluster Self-Test & Smooth Transition) =================
    // 過渡策略（2026-09-22 效能優化，TASKS.md 待辦 ⑦）：
    //   ① 開機自檢階段（in_self_test / fade_k）→ **保留**原本的 ±20/幀淡入淡出，
    //      這是 §28 開機動畫的一部分（有文件依據）。
    //   ② 行車階段 → **即時切換**，不做逐幀漸變。
    // 為什麼要改：門弧／BSM 弧／AP 弧的物件都是 **466x466**（create_arc_helper 固定尺寸），
    //   而 LVGL 只要 arc_opa 一變就失效**整個物件包圍盒** ⇒ 一次狀態變化要走 12 幀
    //   （±20/幀）全螢幕重繪，實測 flush 一次 ~28 ms ⇒ 約 340 ms。開一次門會動到
    //   6 條弧（含底色共 12 個物件）⇒ 連續約 1.8 s 卡頓；BSM 以 100 ms 週期爆閃時
    //   更是**常態性**滿屏重繪（這正是動態 FPS 只有 1.7–2.2 的原因之一）。
    // 依據：spec 對這些指示弧**沒有任何淡入淡出的定義** —— 全 spec 唯一記載的「呼吸」
    //   是 P 檔 charge_ring，且已於 §37 移除 ⇒ 行車階段的漸變屬「無原廠證據的自創行為」。
    // 守衛：tools/check_consistency.py 的 check_indicator_fade_scope()
    auto apply_indicator = [&](lv_obj_t* obj, bool car_active) {
        if (!obj) return;
        bool is_hidden = lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN);

        // ── ① 開機自檢／淡出階段：保留原本的漸變 ──────────────────────
        if (in_self_test || fade_k > 0.001f) {
            lv_opa_t cur = lv_obj_get_style_arc_opa(obj, LV_PART_MAIN);
            lv_opa_t target = (in_self_test || fade_k < 0.001f) ? LV_OPA_COVER
                              : (lv_opa_t)(LV_OPA_COVER * fade_k);
            if (cur < target) {
                cur = (cur + 20 > target) ? target : cur + 20;
            } else if (cur > target) {
                cur = (cur < 20 || cur - 20 < target) ? target : cur - 20;
            }
            navi_show(obj);   // 先讀回旗標，避免對已可見物件無條件失效
            if (cur != lv_obj_get_style_arc_opa(obj, LV_PART_MAIN)) {
                g_navi_fullinv[NAVI_FULLINV_ARCOPA]++;  // §51：弧是 466x466 物件
                lv_obj_set_style_arc_opa(obj, cur, LV_PART_MAIN);
            }
            return;
        }

        // ── ② 行車階段：即時切換（一次重繪，不再逐幀漸變）─────────────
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

    // AP 圓環 —— §85⑩⑪（2026-10-09 用家：「加 AP 扶手提醒，用藍色閃動圓框」
    //   「加入 AP 即退出提醒」）：舊版圓環只分「灰=ACC／藍=AP」兩色常亮，
    //   所有「要駕駛做嘢」嘅分級全部寫死喺已刪除嘅文字膠囊上面 ⇒ 如今用顏色＋閃動承載：
    //     接管級（FAULT／p[34]==7）              ⇒ 紅 250ms 閃動、粗 14px（最急）
    //     即退出級（CHIME_2／ABORTING／p[34]==6）⇒ 琥珀 400ms 閃動、粗 12px
    //     扶手級（REQD_VISUAL／CHIME_1）          ⇒ 藍 500ms 閃動、粗 12px
    //     ACC 巡航（apSteeringState==1）          ⇒ 灰常亮；AP 啟用 ⇒ 藍常亮
    //   分派口徑（§74 DBC 官方列舉，raw76 兩條欄已直通）：
    //     car.apHandsOnCode = DAS_autopilotHandsOnState
    //        3 REQD_VISUAL／4 CHIME_1        ⇒ 扶手／方向盤請求（⑩ 藍閃）
    //        5 CHIME_2／6 REQD_SLOWING       ⇒ 最後警告，再唔理就退出（⑪ 琥珀閃）
    //     car.apStateCode   = DAS_autopilotState
    //        8 ABORTING                     ⇒ AP 正喺退出程序（⑪ 琥珀閃）
    //        14 FAULT                       ⇒ 系統故障需立即接管（紅閃＋紅頂帶）
    //   （TS$ 舊 p[34] 6/7 階梯一併兼容；本韌體只行 raw76，舊寫法會永遠等唔到 6/7。）
    //   ⚠ 閃動節奏（250/400/500ms）係自創視覺參數：觸發條件有官方列舉根據，
    //   節奏無據 ⇒ 待實車同原廠機比對後校準（同 §55 R9 口徑）。
    //   ⚠ 效能（§37 紅線：466×466 弧禁止**逐幀**動畫）：閃動只在相位反相時經
    //   apply_indicator 寫 HIDDEN 旗標 ⇒ 最快 250ms 半週期＝每秒 4 次整屏失效，
    //   僅喺接管情境出現；500ms 情境同 BSM/胎壓收口節奏一致。
    const bool ap_attention_need = (car.apHandsOnCode >= 3 && car.apHandsOnCode <= 4)
                                   || (car.apMainState >= 3 && car.apMainState <= 5);
    const bool ap_quit_soon = (car.apHandsOnCode >= 5) || (car.apStateCode == 8)
                              || (car.apMainState == 6);
    const bool ap_take_over = (car.apStateCode == 14) || (car.apMainState == 7);
    {
        lv_color_t ap_col;
        uint32_t flash_period = 0;        // 0＝唔閃（常亮）
        uint8_t  ring_width = 8;
        if (ap_take_over)       { ap_col = lv_color_make(255, 30, 56);  flash_period = 250; ring_width = 14; }
        else if (ap_quit_soon)  { ap_col = lv_color_make(255, 149, 0);  flash_period = 400; ring_width = 12; }
        else if (ap_attention_need) { ap_col = lv_color_make(0x00, 0xA8, 0xFF); flash_period = 500; ring_width = 12; }
        else if (car.apSteeringState == 1) ap_col = lv_color_make(0x9A, 0xA0, 0xAB);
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
        if (ring_on && flash_period != 0) {
            ring_on = ((now / flash_period) % 2) == 0;   // 閃動＝亮相位先可見
        }
        apply_indicator(s_arc_ap, ring_on);
    }

    // 盲區打燈避撞判定 (BSM Collision Hazard)
    // §82：轉向弧已改硬體同步（car.isTurn* 只喺「亮階段」為真），BSM 連動判據
    //   要食「打燈中」（turnLevel!=0，含暗階段）而唔係閃爍相位，否則 hazard 分支
    //   會喺暗階段跌入靜態分支令琥珀弧變常亮。
    bool turn_active_l = (car.turnLevelLeft != 0);
    bool turn_active_r = (car.turnLevelRight != 0);
    bool bsm_hazard_l = (turn_active_l && car.blindSpotLeft);
    bool bsm_hazard_r = (turn_active_r && car.blindSpotRight);
    // §47 perf 紀錄（保留）：BSM 弧是 466×466 物件，每次翻色 = 一次全屏失效
    //   （實測單次 flush 100–170ms）⇒ 警示節奏以 500ms 半週期為下限。
    //   §85⑧ 之後本行不再需要独立假時鐘（hazard 直接食 car.isTurn* 硬件相位）。

    // ==========================================================================
    // §85 需求⑧（用家：「BSM 改為紅時漸變」）：
    //   ① 顏色由琥珀改**紅**——L1（遠／弱）深紅 190,20,40、L2 或「打燈＋盲區」亮紅
    //      255,30,56；② 弧本體照 §84 規則只喺級別變更時寫 arc_width、只喺色變更時寫色
    //      （466×466 弧逐幀寫＝§37 當機根因）；③「漸變」由 bsm_band_draw_cb 嘅
    //      6 條帶外濃內淡負責（72×280 細面積，navi_set_bsm_band 有 ≥25 死區）。
    // ==========================================================================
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
        const lv_color_t col_l = (bsm_hazard_l || bsm_lvl_l >= 2) ? lv_color_make(255, 30, 56)
                                                                  : lv_color_make(190, 20, 40);
        navi_set_arc_color(s_bsm_arc_l, col_l);
        apply_indicator(s_bsm_arc_l, bsm_hazard_l ? car.isTurnLeft : car.blindSpotLeft);
        uint8_t band_l = 0;
        if (bsm_hazard_l)                  band_l = car.isTurnLeft ? 255 : 80;
        else if (car.blindSpotLeft)        band_l = (bsm_lvl_l >= 2) ? 205 : 120;
        navi_set_bsm_band(true, band_l);
    }

    // 右側盲區：同左側
    {
        const lv_color_t col_r = (bsm_hazard_r || bsm_lvl_r >= 2) ? lv_color_make(255, 30, 56)
                                                                  : lv_color_make(190, 20, 40);
        navi_set_arc_color(s_bsm_arc_r, col_r);
        apply_indicator(s_bsm_arc_r, bsm_hazard_r ? car.isTurnRight : car.blindSpotRight);
        uint8_t band_r = 0;
        if (bsm_hazard_r)                  band_r = car.isTurnRight ? 255 : 80;
        else if (car.blindSpotRight)       band_r = (bsm_lvl_r >= 2) ? 205 : 120;
        navi_set_bsm_band(false, band_r);
    }

    // 左右轉向綠弧 (含黑框底) —— §82 計劃重大修復：Raw76Codec 已收口「indicator==2
    //   先係亮階段」（小程序地面真相），isTurn* 本身即硬件閃爍相位 ⇒ 舊 `now/500`
    //   軟體假時鐘整條刪除，HUD 綠弧同車身原廠方向燈 100% 物理同步；
    //   雙閃由 codec 以 hazardLightRequest 把兩側同步到同一個亮滅相位。
    bool turn_l_active = in_self_test || car.isTurnLeft;
    bool turn_r_active = in_self_test || car.isTurnRight;
    apply_indicator(s_turn_l_box, turn_l_active);
    apply_indicator(s_turn_r_box, turn_r_active);

    // §85①：呢度原本係「車門與 BSM 盲區警報跳框文字」嘅 gate 彙總，膠囊已刪 ⇒ 只留註解。
    // §85①：舊「車門/BSM 文字膠囊」嘅兩個 gate（door_opened / bsm_alert_active）
    //   隨膠囊一併退場——車門由 6 區紅弧、BSM 由紅漸變帶直接表達，唔再需要彙總旗標。
    // ★ §65（2026-09-25 對外部取證文檔《TITA-TS訊號解碼文檔》§10 後，三項跟 App 實證對齊）：
    //   ① 低壓門檻 2.2 → **2.5 Bar**（小程序出常量 `TIRE_PRESSURE_LOW_BAR=2.5`，同四角分級
    //      用同一個數；舊 2.2 係我哋自創，會漏報 2.2–2.5 這一段真異常）；
    //   ② 過高 **>3.2 Bar**（`TIRE_PRESSURE_HIGH_BAR=3.2`）納入膠囊警示層 —— 舊版只有低壓，
    //      而 §65 刻度修正後（raw×0.025）正常值 2.78–2.88，過高讀數係真異常而非刻度垃圾；
    //   ③ **無數據唔報亦唔顯示**：該輪從未收過實測值（raw8=255 sentinel／開機未輪到）時
    //      一律跳過，絕唔准用 `tpms[4]` 嘅 2.9f 佔位值充數（App 同一條 null→無數據規則）。
    // §84（2026-10-09 用家指示）：TPMS **唔再出警告膠囊文字** — 警告直接喺四角
    //   胎壓數字本身體現：過低/車機旗標 ⇒ 紅色 500ms 閃動；過高 ⇒ 琥珀常亮。
    //   low/high 判據保留俾四角分級用（含 car.tpmsWarning 軟/硬旗標合併口徑）。
    bool tpms_low[4], tpms_high[4];
    for (int i = 0; i < 4; i++) {
        tpms_low[i]  = car.tpmsReceived[i] && (car.tpms[i] < 2.5f || car.tpmsWarning[i]);
        tpms_high[i] = car.tpmsReceived[i] && car.tpms[i] > 3.2f;
    }

    // §85⑥ 四角胎壓膠囊：讀數顯示 **PSI**，無氣警示由膠囊本身承擔（唔再有文字膠囊）
    //   數據口徑唔變：raw76 tpmsPressure × 0.025 Bar（§65 三源＋§74 官方四證）；
    //   換算只發生喺顯示層：PSI = Bar × 14.503774（四捨五入取整）。
    //   分級門檻仍用 Bar 原值比較（<2.5 Bar ≈ 36 PSI／>3.2 Bar ≈ 46 PSI）⇒ 零換算誤差。
    //   無資料（sentinel 255／從未收過）⇒ 整顆隱藏，絕唔顯示 0 亦絕唔用 2.9f 佔位值。
    //   效能紅線：以 **PSI 整數**做 dirty key（Bar 小數位嘅高頻抖動唔會觸發重繪）；
    //   分級跨越＋500ms 呼吸相位都係變更先寫，四輪共用同一相位 ⇒ 最多每秒 2 次推送。
    {
        static int s_tpms_psi[4]   = {-1, -1, -1, -1};   // 上次顯示嘅 PSI 整數
        static int s_tpms_band[4]  = {-1, -1, -1, -1};   // 0 正常 / 1 過低(無氣) / 2 過高
        static int s_tpms_blink[4] = {-1, -1, -1, -1};   // 1 過低呼吸相位（-1＝唔閃）
        const int blink_phase = (int)((now / 500) % 2);
        // ★ §90（2026-10-09，用家：「胎壓顯示只在 D 檔顯示」）：四角 PSI 膠囊由「全部
        //   檔位常態」改成 **只喺 D 檔出現**（R／N／P 一律隱藏）。
        //   呢個閘門顺帶把 §87⑧ 嘅充電版面難題化解咗：舊代碼要特別為「P＋充電」寫一條
        //   `tpms_hidden_by_charging`，係因為 P 檔本身要显示、只有充電版面擺唔落（時鐘
        //   278px 闊 > 兩膠囊之間 148px 真空）。而家 P 恒hidden ⇒ 充電版面自然亦唔會出膠囊，
        //   特例分支連同 `charge_view_active()` 依賴一齊刪除（README §5.9 已標「自動收口」）。
        //   副作用登記：倒車（R）時四角唔再有胎壓——同 R 檔主視覺「車速＋光毯＋雷達紅框」
        //   嘅注意力分配一致，如果實車想 R 檔都睇胎壓，就要喺 §5.10 嗰條底部帶再讓位。
        const bool tpms_gear_ok = (car.gear == 'D');
        for (int i = 0; i < 4; i++) {
            lv_obj_t* cap = s_tpms_cap[i];
            const float v = car.tpms[i];
            const bool valid = !in_self_test && car.tpmsReceived[i]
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
            if (valid && tpms_gear_ok) navi_show(cap);
            else lv_obj_add_flag(cap, LV_OBJ_FLAG_HIDDEN);
        }
    }


    // §85①：此處原有兩條文字膠囊 —— 「車門/BSM 安全警示膠囊」＋「AP 狀態文字膠囊」
    //   （PAY ATTENTION / APPLY STEERING / AP IS QUITTING / TAKE OVER NOW / AP SUSPENDED）。
    //   按用家指令全部取消；AP 分級語義改由 s_arc_ap 圓框（⑩⑪）＋ s_ap_warning_box
    //   頂帶＋AEB 紅背景（⑫）表達，車門由 6 區紅弧表達，BSM 由紅漸變帶表達。
    //   §64 嘅「AP 膠囊顯示期間大字退回 229 級」互動閘門一併退場 ⇒ D/N 檔恒用 uni_270
    //   （同 §85②「字大小統一 270」方向一致）。

    navi_show(s_drive_layer);

    // ================= FSD 3D 立體引導線體系 (D / R 檔即時舵角運算) =================
    // 規則：R 檔常駐；D 檔速度 <= 25 km/h 時顯示轉向引導，速度 > 25 km/h 自動隱藏
    // 效能與防撕裂優化：僅在舵角或顯示狀態實質改變時才重繪光毯，靜態停等時零重繪！
    static bool s_last_show_fsd = false;
    static bool s_last_fsd_r = false;
    static int16_t s_last_fsd_angle = 9999;
    // ★ §60（2026-09-25 使用者指令）：D 檔顯示閘門 25→15 km/h —— 光毯定位是
    //   「泊車／慢速轉向引導」，行車速度下唔應該霸住 70% 屏嘅重繪預算。
    bool show_fsd = (car.gear == 'R') || (car.gear == 'D' && car.speed <= 15);

    // P2: 淡入淡出 — 每幀步進 ±85（約 3 幀即達滿；§47 perf：原 ±17/幀 ×15 幀
    //   在光毯條帶單次重繪 67–128ms 的實測下 = 每次跨越 25km/h 連續卡頓 ~1.5s）。
    //   取代原本的硬切 hidden。
    //   必須在顯示狀態變化時就立刻更新幾何，否則漸顯過程中新幾何尚未算好會畫出舊軌跡。
    uint8_t fsd_target = show_fsd ? 255 : 0;
    uint8_t fsd_prev = s_fsd_opa;
    // ★ §60d（2026-09-25，b118 實測歸因）：fade 改按**牆鐘時間**推進（60 ms/步）。
    //   舊寫法每渲染幀步进 ±85，而 TaskDisplay 喺光毯重繪下實際得 ~1.4Hz
    //   ⇒ 淡出尾巴拖成 1–2 秒：跨過 15 km/h 後光毯仲逐幀重繪 95k px 條帶
    //   （使用者目視「17/24/25 km/h 都有問題、1–2 秒後正常」＋ FLUSH_STAT
    //   T+168/245/246  spd 16–17 仍見 80–95k flush，兩者吻合）。
    static uint32_t s_fsd_fade_ts = 0;
    // ★ §75b（2026-10-05，延遲優化②）：淡出改為「即刻歸零」，淡入仍按 60 ms/步。
    //   為什麼要削掉淡出：尾巴期間 `s_fsd_opa != 0` 會同時做兩件壞事 ——
    //     ① §62c tile 快速路徑嘅閘 `want_tile` 要求 `s_fsd_opa == 0`，淡出未完
    //        車速數字就繼續行「label 重繪」而非 tile 路徑；
    //     ② 光毯仍然逐幀 invalidate，而佢單次重繪實測 50–130 ms（§47/§60 取證）。
    //   用家同車機對帳延遲嘅窗口正好係「加速跨過 15 km/h」嗰一刻 ⇒ 3 步 ×60 ms
    //   嘅淡出尾巴係可省嘅一段。代價：光毯由淡出變硬切 —— 光毯本體只是
    //   LV_OPA_20/30 薄霧（spec turn_zorder_69 已量過），消失得乾淨屬可接受取捨。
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
        // 幾何重算條件（§43 收緊：死區 1°→2°、並加 100 ms 最短更新間隔）
        // ------------------------------------------------------------------
        // 為什麼要收緊：光毯物件是 **466x466**，`lv_obj_invalidate(s_fsd_carpet)` 等於
        // 讓整個螢幕進入髒矩形；而 draw_cb 會在該區域內做
        //   20 個半透明多邊形填色 + 65 條帶遮罩的線
        // （lv_draw_sw_polygon 內部是 `lv_draw_rect(dsc, poly_coords)` —— 對多邊形的
        //   **包圍盒**做遮罩填色，不是只填內部）。
        // §36 已實測：一次全螢幕遮罩填色 ≈ 87 ms，而 TaskDisplay 週期只有 16 ms。
        // 原條件 `abs(舵角差) >= 1` 在實車上幾乎每幀成立（舵角感測器抖動 + (int) 截斷）
        // ⇒ 每幀一次全螢幕重繪 ⇒ CPU0 IDLE 餓死 ⇒ task_wdt ⇒ 不停重啟。
        // ⚠ 這是「未接車時驗不到」的路徑：P 檔永遠不顯示光毯。
        // ★ §60（2026-09-25 使用者確認之修正 package ①）：舵角量化 5° 級距——
        //   只有**跨級**先重繪。根因（b117 枱架 325 幀 stress 回放實測）：
        //   [FLUSH_STAT] full=0 但光毯單次 flush px_max 137–160k（≈70% 屏）、
        //   t_max 126 ms；舊「死區 2°」喺實車每秒舵角郁 2°+ 嘅情況下恆真
        //   ⇒ 每秒一次 126 ms 重繪 ⇒ fps 中位 1.0 ⇒ 使用者見到嘅「欄」狀撕裂。
        //   量化另有第二重收益：單步位移細（聯集條帶狲 ⇒ flush 面積約半）。
        //   ⚠ 與 §43 教訓相容：s_last_fsd_angle 而家儲存**量化後**角度（sentinel 9999 保留）。
        const int FSD_ANGLE_DEADBAND_DEG = 3;  // §86①：1°→3° 噪音閘（見下面 §86 插值段）
        // §47 perf：100ms→300ms——光毯條帶一次重繪實測 50–130ms（面板頻寬上限），
        //   10Hz 舵角重繪會把整個顯示任務塞滿（等速 D 檔 fps 掉到 0.5）。
        //   3Hz 對引導線視覺仍連續。
        //   （BASE/MAX 已升檔層，見本檔開頭 §75i 段）
        // ★ §75c（延遲優化②）：重繪節拍自適應 —— 渲染鏈有壓力即退避、無壓力先還原。
        //   壓力訊號用「NaviUI::update() 之間嘅間隔」而唔係 flush 計數：主迴圈係
        //   vTaskDelayUntil(16 ms)，所以間隔 >16 ms 只可能是本迭代自己食咗時間
        //   ⇒ 間隔 ≥120 ms 就係「上一幀畀光毯重繪塞死」嘅直接證據。
        //   退避：×2（300→600→1200 封頂）；還原：連續 32 幀間隔 ≤40 ms 先 ÷2
        //   （≈0.5 s 確認無壓力，避免喺臨界點 300↔600 來回震盪）。
        //   ⚠ 呢度唔假設「少重繪 = 一定快」：退避只是用光毯更新頻率換車速數字嘅
        //     排隊時間，屬⑦實車驗證要同時睇 [FLUSH_STAT] t_max 與落後量先可以收口。
        static uint32_t s_fsd_frame_prev_ms = 0;
        static uint8_t  s_fsd_calm_frames = 0;
        static uint8_t  s_fsd_defer_runs = 0;
        // s_fsd_min_update_ms 已升做檔層靜態（§75i 量測面要讀），節拍邏輯見下面 §75j
        uint32_t fsd_frame_gap_ms = now - s_fsd_frame_prev_ms;
        const bool fsd_fresh_entry = (s_fsd_frame_prev_ms == 0) || !s_last_show_fsd;
        s_fsd_frame_prev_ms = now;
        if (fsd_fresh_entry) {
            // §75j(c)：新進入光毯 ⇒ 舊間隔屬於「上一段顯示／熄屏復出」，同本段無關；
            //   樣本同退避狀態一齊清返基數。舊寫法只清樣本、唔清狀態 ⇒ b244 枱架實測
            //   高車速段（光毯根本唔喺度）cad 升去 600 並一直帶落下次低車速。
            s_fsd_min_update_ms = FSD_MIN_UPDATE_MS_BASE;
            s_fsd_calm_frames = 0;
            s_fsd_defer_runs = 0;
        } else if (fsd_frame_gap_ms >= FSD_BACKOFF_GAP_MS) {
            // §75j(b)：舊寫法 `if (gap > 500) gap = 0` 把「最塞死嘅幀」當雜訊抹走
            //   ⇒ 越慢越唔退避（b244：p 最大 221 ms 而 cad 恆 300，壓力訊號形同虛設）。
            //   而家 >500 照計，而且一次退兩級：嗰啲幀唔係「稍為慢」，係渲染鏈塞死。
            // ★ §75l（需求②）：退避門檻 120→300（§86② 起改名 FSD_BACKOFF_GAP_MS，值不變）。
            //   舊門檻 120 低於
            //   光毯幾何幀**本身嘅地板成本**（§67 面板頻寬：本幀 lv_timer_handler 143/227 ms
            //   ⇒ update() 間隔實測 ~245 ms），所以「畫緊光毯」被誤判成「渲染鏈塞死」：每次
            //   光毯重繪都 ×2，還原又要連續 32 幀 <門檻（光毯幀自己就 >= 門檻）⇒ 返唔到嚟，
            //   cad 釘死喺 600/1200 ⇒ 低車速畫面每 0.6–1.2 s 先更新一次 = 用家嘅「有時半秒」。
            //   門檻改 300：正常光毯幀（~245 ms）唔再退避、cad 留喺節拍基數（§86②：150）；
            //   只有真·塞死（超過 300 ms 預算，例如掃描／CDC 風暴 >500）先退避，安全閥保留。
            //   ⚠ §86②：呢個 300 同「節拍基數」已經分家（基數 150）。改基數唔可以順手
            //   改呢個門檻——門檻一低於光毯幾何幀自身地板成本，§75l 嘅釘死循環就會重現。
            if (s_fsd_min_update_ms < FSD_MIN_UPDATE_MS_MAX) {
                s_fsd_min_update_ms *= (fsd_frame_gap_ms > 500) ? 4 : 2;
                if (s_fsd_min_update_ms > FSD_MIN_UPDATE_MS_MAX) s_fsd_min_update_ms = FSD_MIN_UPDATE_MS_MAX;
            }
            s_fsd_calm_frames = 0;
        } else if (++s_fsd_calm_frames >= 32) {
            // §75j(b')／§75l：「calm」= 冇喺上面嗰條 `>= FSD_BACKOFF_GAP_MS(300)` 退避分支
            //   入面，即間隔 < 300 ms（正常光毯幀 ~245 ms 都算 calm）。連續 32 幀先 ÷2 還原。
            //   （舊注：<40 ms 永遠成立唔到 ⇒ cad 永久釘死 600/1200；§75l 把退避門檻抬到 300
            //   之後，光毯幀自己唔再觸發退避，cad 自然落返去 §86② 嘅基數 150。）
            s_fsd_calm_frames = 0;
            if (s_fsd_min_update_ms > FSD_MIN_UPDATE_MS_BASE) s_fsd_min_update_ms /= 2;
        }
        const uint32_t FSD_MIN_UPDATE_MS = s_fsd_min_update_ms;
        int raw_angle = (int)car.steeringAngle;
        // ==========================================================================
        // ★ §85 需求④ → §86① 收口（2026-10-09 用家：「倒車時會 hang 機／光毯還是卡」）：
        //   §85④ 嘅方向啱（廢 10° 量化、改插值跟手），但死區收到 1° 係**代價被低估**：
        //   §43 早已取證「實車舵角感測器抖動 + (int) 截斷 ⇒ `abs(差) >= 1` 幾乎每幀成立」。
        //   1° 死區等於**用 3° 級距換咗返嚟**：R 檔就算用家揸住唔郁，光毯都每拍重繪一次，
        //   而每拍都得 143–227 ms（§75j 取證）⇒ 成個畫面被光毯霸住 ⇒ 「倒車好卡」。
        //   修法係**將死區当噪音閘用**，唔係当級距用：
        //     · 死區 3° > 實車抖動帶 ⇒ 直線倒車／停等 ⇒ `angle_moved` 恆假 ⇒ 零重繪，
        //       §60「靜態停等零重繪」契約恢復（幀距回到光毯靜態 60–85 ms）。
        //     · 真轉向唔會唔跟：`fsd_delta` 係同**插值角**比較，唔係同上一筆原始值比較，
        //       所以 1°/幀嘅慢轉會累積，跨 3° 就畫 ⇒ 最多延遲一拍。
        //     · `|Δ|<=4°` 一次到位（snap）⇒ 唔會留低永久幾何偏差（舊寫法 step 下限 3°
        //       配上 1° 死區，會永久差住 1–2°）。
        //   ⚠ §86② 已將節拍基數 300→150，真轉向段每幀都畫得起；呢度唔使再靠死區削頻。
        //   ⚠ 唔准改返「每幀都無條件重算幾何」：§46 嘅 `vTaskDelay(1)` 已保證 IDLE 餵狗
        //     窗口（task_wdt 唔係呢度嘅風險），但 143–227 ms/幀係實打實嘅渲染預算，
        //     得唔到免費嘅流暢——流暢度只喺「唔郁嗰段真正唔畫」攞返嚟。
        static float s_fsd_anim_angle = 0.0f;
        static bool  s_fsd_anim_valid = false;
        if (!s_fsd_anim_valid || fsd_fresh_entry) {
            s_fsd_anim_angle = (float)raw_angle;   // 新進入：直接對齊，由零開始追
            s_fsd_anim_valid = true;
        }
        const float fsd_delta = (float)raw_angle - s_fsd_anim_angle;
        const bool angle_moved = (fabsf(fsd_delta) >= (float)FSD_ANGLE_DEADBAND_DEG);
        bool rate_ok = (now - s_fsd_last_upd_ms >= FSD_MIN_UPDATE_MS);
        // §75j(a) 車速數字優先於光毯幾何（延遲優化②嘅主修）：
        //   b244-renderdiag 枱架取證（舵角掃描＝低速泊位載荷，17.9 幀/秒注入）：
        //     · 光毯幾何變更幀 lv_timer_handler = 143 / 227 ms
        //     · 光毯靜態幀    = 60–85 ms；無光毯（>15 km/h）= 53 ms
        //   數字等嘅係「佢排緊嘅嗰一次重繪」⇒ 兩個喺同一幀一齊做就要等 227 ms。
        //   做法：本幀數字真有變 且 上一幀已塞死(≥120 ms) ⇒ 光毯幾何**讓一幀**，
        //   數字企用 60–85 ms 嘅細幀上屏。光毯唔係唔做：下一幀 anim 仍然未追上
        //   s_last_fsd_angle ⇒ 自然補數，無狀態洩漏。
        //   ⚠ 一定要夾 `s_fsd_defer_runs < 1`：真車 17.9 幀/秒下數字可以**每幀**都變，
        //   冇上限就會活鎖（光毯永遠唔更新）。最長讓一幀 ⇒ 光毯最慢半頻，屬可接受代價。
        int eff_speed_75j = car.unitIsMph ? (int)roundf(car.speed * 0.621371f) : car.speed;
        bool digit_will_move = (car.gear == 'D') && !car.isHold
                               && (eff_speed_75j != s_speed_roll.shown());
        bool defer_fsd = !fsd_fresh_entry && digit_will_move
                         && (fsd_frame_gap_ms >= 120) && (s_fsd_defer_runs < 1);
        if (defer_fsd) s_fsd_defer_runs++; else s_fsd_defer_runs = 0;
        if (!s_last_show_fsd || cur_fsd_r != s_last_fsd_r || (angle_moved && rate_ok && !defer_fsd)) {
            s_last_fsd_r = cur_fsd_r;
            // §85④：本拍行幾何 ⇒ 插值推进一步（未行重繪時 anim 唔郁，避免無效累積）
            // §86①：|Δ|<=4° 直接 snap（消除 3° 死區留低嘅永久偏差）
            float abs_d = fabsf(fsd_delta);
            float step = (abs_d <= 4.0f) ? abs_d
                                         : (abs_d / 3.0f < 3.0f ? 3.0f : abs_d / 3.0f);
            s_fsd_anim_angle += (fsd_delta >= 0.0f ? step : -step);
            s_last_fsd_angle = (int16_t)(s_fsd_anim_angle >= 0.0f
                                             ? s_fsd_anim_angle + 0.5f
                                             : s_fsd_anim_angle - 0.5f);
            s_fsd_is_r = cur_fsd_r;
            s_fsd_last_upd_ms = now;
            updateFsdGeometry(s_fsd_anim_angle, s_fsd_is_r);   // §85④：幾何跟插值角，唔跟量化級距
            s_fsd_geom_dirty = true;
        }
        s_last_show_fsd = true;
        // 隱藏旗標交由透明度收尾統一處理；此處只要確保顯示中不被 hidden
        navi_show(s_fsd_carpet);
    } else {
        s_last_show_fsd = false;
    }

    // 光毯重繪：透明度或幾何任一有實質變化才 invalidate
    //   （靜態停等時 s_fsd_opa 穩定且舵角不變 → 零重繪，維持原效能契約）
    if (s_fsd_opa != fsd_prev || s_fsd_geom_dirty) {
        s_fsd_geom_dirty = false;
        if (s_fsd_opa == 0) {
            // 完全淡出後才隱藏，避免殘影
            lv_obj_add_flag(s_fsd_carpet, LV_OBJ_FLAG_HIDDEN);
            s_fsd_dirty_prev.x1 = 0; s_fsd_dirty_prev.y1 = 0;
            s_fsd_dirty_prev.x2 = -1; s_fsd_dirty_prev.y2 = -1;
        } else {
            navi_invalidate_fsd_carpet();
        }
    }

    // §91③：背景車身圖——只喺 P 檔出現（充電子視圖本身就住喺 `gear=='P'` 分支入面，
    //   所以一條條件已經覆蓋用家講嘅「P檔 及 充電介面」）。D／R／N 一律熄咗佢：
    //   光毯／巨型車速／胎壓膠囊都係前景，背景留黑先有對比。
    //   ⚠ 295×225 物件 ⇒ 一次展現＝一次全幀推送（HUD_FULL_REFRESH=1），故用 bool
    //     快取，只喺檔位邊沿寫一次；唔准每幀 clear/add flag（§37／§43 同一條紅線）。
    {
        const bool bg_car_on = (car.gear == 'P');
        if (bg_car_on != s_bg_car_on) {
            s_bg_car_on = bg_car_on;
            if (bg_car_on) navi_show(s_bg_car_img);
            else lv_obj_add_flag(s_bg_car_img, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // ================= 檔位主視圖邏輯 (P: 300px電量§63④, D: 300px時速/108px HOLD, R: 168px測距, N: N字) =================
    if (car.gear == 'P') {
        lv_obj_add_flag(s_speed_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_reverse_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);

        if (charge_view_active(car)) {  // §75h：判準抽成 helper（同 AP 膠囊上移共用一條規則）

            lv_obj_add_flag(s_p_normal_box, LV_OBJ_FLAG_HIDDEN);
            navi_show(s_p_charging_box);

            // ---- Hero：SOC ----
            // §91③（用家 mockup：「參考這個建議～但不要加入中文文字」）：版面跟
            //   「時鐘 → SOC → 車身 → ⚡＋續航 → 狀態」一條中軸，車身由 y=200 開始，
            //   所以 Hero 必须收喺 112..188。uni_105 line box 76／數字 adv 61
            //   ⇒ 三位數「100」寬 183，y=112 帶內半寬 √(215²−121²)=177.7 ⇒ 可用 355 ✓。
            //   ⚠ 為咗 105 而唔再引 uni_166：166 嗰支字模要 101,620 B flash（§91② 實測
            //     linker 先至拉佢入場），而 166 墨底 233 已經插落車身帶 ⇒ 又靚又平嘅
            //     檔位只有 105（P 檔／車速嘅 270 一 byte 冇改）。
            char val_buf[16];
            snprintf(val_buf, sizeof(val_buf), "%d", car.batterySoc);
            const lv_font_t* soc_font = &lv_font_uni_105;
            navi_set_text_font(s_charge_val_label, soc_font);
            navi_label_set_text(s_charge_val_label, val_buf);
            // §82c：% 符刪除後，置中只計數字本身（舊式連 gap+w_pct 一齊中心化，
            //   令數字主體偏左 ⇒ 用家所見「走位」）。
            lv_coord_t w_val = lv_txt_get_width(val_buf, strlen(val_buf), soc_font, 0, LV_TEXT_FLAG_NONE);
            lv_coord_t start_x = (466 - w_val) / 2;
            lv_coord_t y_num = CHG_Y_SOC;             // §91③：車身頂 200 之上、時鐘底 107 之下
            navi_set_pos(s_charge_val_label, start_x, y_num);

            // §91②：環上流水——6 粒沿 12 格追逐（頭亮尾淡），250 ms 走一格。
            //   只喺相位改變時寫 ⇒ 成本同一個 0.25 s 一次失效（§85③ 完全一樣），
            //   圓周座標喺建立段已預算。未入電 ⇒ 6 粒均匀分佈＋全淡（靜態）。
            //   ⚠ 「緊喺入電」用 `actively_charging` 而唔係 `isChargingNow`：後者係
            //     `chargeStatus>=2`（Raw76Codec.cpp:406），COMPLETE(4)／STOPPED(5) 都照樣
            //     true ⇒ 舊流水喺「CHARGE COMPLETE」嗰陣仲郁。同一句說話唔好講兩份：
            //     狀態字話「完成／停止」，環同閃電就要企住。
            const bool actively_charging = car.isChargingNow && !car.chargeComplete &&
                                           (car.chargeStatusCode != 5u);
            {
                const int phase = actively_charging
                                      ? int((now / 250u) % CHARGE_FLOW_SLOTS) : -1;
                if (phase != s_charge_flow_phase) {
                    s_charge_flow_phase = phase;
                    static const lv_opa_t kTailOpa[CHARGE_FLOW_N] = {255, 190, 140, 95, 60, 40};
                    for (int i = 0; i < CHARGE_FLOW_N; i++) {
                        if (!s_charge_flow[i]) continue;
                        int slot;
                        lv_opa_t opa;
                        if (phase < 0) {
                            slot = (i * 2) % CHARGE_FLOW_SLOTS;   // 靜態態：同建立段一致
                            opa = 40;
                        } else {
                            slot = ((phase - i) % CHARGE_FLOW_SLOTS + CHARGE_FLOW_SLOTS)
                                   % CHARGE_FLOW_SLOTS;           // 逆頭方向＝尾巴拖喺後面
                            opa = kTailOpa[i];
                        }
                        navi_set_pos(s_charge_flow[i], s_charge_flow_slot[slot].x,
                                     s_charge_flow_slot[slot].y);
                        lv_obj_set_style_bg_opa(s_charge_flow[i], opa, 0);
                    }
                }
            }

            // 低電量上色跟 P 檔 §47#6 嗰條規則（綠只承載「電量正常」語意）
            {
                lv_color_t soc_col = car.batterySoc <= 10 ? lv_color_make(255, 30, 56)
                                 : (car.batterySoc <= 25 ? lv_color_make(255, 149, 0)
                                                         : lv_color_make(0x00, 0xE6, 0x76));
                navi_set_text_color(s_charge_val_label, soc_col);
                // §91②：閃電符號——只喺「真係入緊電」先出現（COMPLETE／STOPPED／未插槍
                //   ⇒ opa 0＋HIDDEN，唔好宣稱緊喺充電）；顏色跟主字同一條分級，跳紅跳琥珀
                //   嗰陣一齊跳，視覺先連得埋。寫一次＝invalidate 一次，只喺邊沿發生。
                navi_set_charge_bolt(soc_col, actively_charging ? LV_OPA_COVER : (lv_opa_t)0);
            }

            // ---- 進度環：角度 = 真實 SOC，只喺數值變更時寫（§37：466 弧唔准逐幀動畫）----
            {
                int soc_ring = car.batterySoc < 0 ? 0 : (car.batterySoc > 100 ? 100 : car.batterySoc);
                if (soc_ring != s_charge_ring_soc) {
                    s_charge_ring_soc = soc_ring;
                    lv_arc_set_angles(s_arc_charging, 0, (uint16_t)((uint32_t)soc_ring * 360u / 100u));
                }
            }

            // ---- 狀態字（§82d 遷到底部 y=370）："CHARGING"／"PLUGGED IN" 經用家
            //   拍板刪除——充電中呢個事實由綠環＋kw 數據自己講，唔使文字重複。
            //   4=COMPLETE／5=STOPPED 有同載體實證（原廠 OTA 文字消費者 rec+37==4/==5）
            //   ⇒ 照直講；充電中如有剩餘時間，呢行改顯示「0H31M LEFT」。
            const char* charge_lbl = "";
            if (car.chargeComplete)                    charge_lbl = "CHARGE COMPLETE";
            else if (car.chargeStatusCode == 5u)       charge_lbl = "CHARGE STOPPED";
            else if (car.isChargingNow && car.chargeRemainMin > 0) {
                static char remain_buf[16];
                const int mins = (int)car.chargeRemainMin;
                snprintf(remain_buf, sizeof(remain_buf), "%dH%02dM LEFT", mins / 60, mins % 60);
                charge_lbl = remain_buf;
            }
            navi_label_set_text(s_charge_spec_label, charge_lbl);

            // ---- 底帶：真實續航（§82d 放大到 48px，獨立一行）；頂帶：48px 大時鐘 ----
            {
                char rng_buf[24];
                // §84：介面唔顯示英里單位（用家指示）— 續航恆顯 km。
                snprintf(rng_buf, sizeof(rng_buf), "+%d km", car.remainRangeKm);
                navi_label_set_text(s_charge_range_lbl, rng_buf);
                // §91③（mockup）：「⚡  續航」成組中心化——淨係把文字 TOP_MID 置中、
                //   閃電掛喺左邊，會令成組視覺偏右（§82c 同一條坑）。寬度用實測值，
                //   只喺 x/y 真的郁先寫（navi_set_pos 讀回比對）。
                {
                    lv_coord_t w_rng = lv_txt_get_width(rng_buf, strlen(rng_buf),
                                                       &lv_font_montserrat_48, 0,
                                                       LV_TEXT_FLAG_NONE);
                    lv_coord_t grp = CHARGE_BOLT_W + CHG_BOLT_GAP + w_rng;
                    lv_coord_t gx = (466 - grp) / 2;
                    navi_set_pos(s_charge_bolt, gx, CHG_Y_RANGE + 3);
                    navi_set_pos(s_charge_range_lbl, gx + CHARGE_BOLT_W + CHG_BOLT_GAP,
                                 CHG_Y_RANGE);
                }
                // §82d：時鐘 HH／MM 兩段 uni_105 ＋ 兩粒圓點冒號，整組幾何置中。
                //   位置每幀重算（同 §63④ 規則：寬度隨內容變，內容受 changed 管制）。
                char clk_h[4], clk_m[4];
                snprintf(clk_h, sizeof(clk_h), "%02d", car.hour);
                snprintf(clk_m, sizeof(clk_m), "%02d", car.minute);
                navi_label_set_text(s_charge_clock_lbl, clk_h);
                navi_label_set_text(s_charge_clock_lbl2, clk_m);
                {
                    // §91②：uni_105→**uni_80**（用家「時間顯示縮少」）。新烘字級
                    //   （`tools/gen_font_universal.py --size 80`：line box 59、數字 adv 47）。
                    //   59 仍然大過下面 48px 續航行嘅 line box 52 ⇒ §82d「大過 +391km」
                    //   一條規則冇被打破；總寬 94+12+10+12+94=222，喺 y=40 圓幕顶帶可用
                    //   寬 260 之內（實算 half-width=√(233²−193²)=130）。
                    // §91③：y 40→48、冒號兩側 12→8 ⇒ 總寬 214。原因唔係美觀，係
                    //   r<215 呢條硬閘：舊寫法 222 寬 @y=40 ⇒ 角 r=hypot(111,193)=222
                    //   已經咬入充電環筆畫帶（215..233）；收啲 gap 之後 y=48 帶內半寬
                    //   √(215²−185²)=109.5 > 107 ✓，同時留低 107→112 俾 SOC。
                    lv_coord_t w_h = lv_txt_get_width(clk_h, 2, &lv_font_uni_80, 0, LV_TEXT_FLAG_NONE);
                    lv_coord_t w_m = lv_txt_get_width(clk_m, 2, &lv_font_uni_80, 0, LV_TEXT_FLAG_NONE);
                    const lv_coord_t colon_w = 10, colon_gap = CHG_COLON_GAP;
                    lv_coord_t clk_y = CHG_Y_CLOCK;
                    lv_coord_t total = w_h + colon_gap + colon_w + colon_gap + w_m;
                    lv_coord_t cx = (466 - total) / 2;
                    navi_set_pos(s_charge_clock_lbl, cx, clk_y);
                    lv_coord_t dot_x = cx + w_h + colon_gap;
                    navi_set_pos(s_charge_clock_lbl2, dot_x + colon_w + colon_gap, clk_y);
                    // 冒號兩粒 10×10：uni_80 行高 59 ⇒ 光學中心 ≈29.5，點距留 8 px
                    navi_set_pos(s_charge_clock_dot1, dot_x, clk_y + 16);
                    navi_set_pos(s_charge_clock_dot2, dot_x, clk_y + 34);
                }
            }

            // ★ 2026-09-22 §37 修：移除 466x466 充電綠環的逐幀呼吸。
            //   原實作「每幀無條件」呼叫 lv_obj_set_style_arc_opa（60 次/秒，連門檻都沒有），
            //   比 s_p_loading_arc 更兇 —— 同一類看門狗當機根因（見下方 loading 弧的長註解）。
            //   §75h 把環改做 SOC 進度環之後，呢條規則升級為「只准喺 SOC 變更時寫角度」，
            //   見上面 s_charge_ring_soc 快取。
        } else {
            navi_show(s_p_normal_box);
            lv_obj_add_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN);

            // 開機首次連線鎖定（Latch）：開機尚未收到實車數據前，顯示科技感 Loading 動畫；
            // 一旦開機成功連線取得真實車況，即鎖定就緒，避免 P 檔怠速短暫間隔或偶發丟包時反覆跳動閃爍。
            static bool s_has_ever_linked = false;
            if (car.isLinked || car.batterySoc > 0) {
                s_has_ever_linked = true;
            }

            static bool s_loading_ui_shown = false;

            if (!s_has_ever_linked) {
                // 開機未連線：隱藏電量/膠囊，僅在切換狀態時設定旗標，避免每幀重設引發 466x466 滿屏髒矩形暴增
                if (!s_loading_ui_shown) {
                    s_loading_ui_shown = true;
                    lv_obj_add_flag(s_p_battery_val, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_add_flag(s_p_battery_pct, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_add_flag(s_p_badge, LV_OBJ_FLAG_HIDDEN);
                    lv_obj_add_flag(s_p_battery_sub, LV_OBJ_FLAG_HIDDEN);
                    for (int i = 0; i < 12; i++) if (s_p_seg[i]) lv_obj_add_flag(s_p_seg[i], LV_OBJ_FLAG_HIDDEN);  // §85③
                    navi_show(s_p_loading_box);
                }

                // ==========================================================
                // ★ 2026-09-22 §37 修：移除 466x466 呼吸燈（實機看門狗當機根因）
                // ----------------------------------------------------------
                // 原實作以正弦波每幀改本弧的 arc_opa（門檻 >=4 ⇒ 約 46 次/秒）。
                // 但 lv_arc_draw 會把「弧的包圍盒」當矩形背景去畫：
                //   lv_arc_draw → lv_draw_arc → lv_draw_sw_arc → lv_draw_rect
                //     → draw_bg → lv_draw_mask_apply → lv_memset
                // 466x466 的弧 ⇒ 包圍盒 = 整個螢幕 ⇒ 每次都觸發全螢幕重繪。
                // 實測 lv_timer_handler 87–166 ms（TaskDisplay 週期只有 16 ms）、
                // flush area=(0,0,465,465) 27–35 ms ⇒ CPU0 IDLE 永遠排不到
                // ⇒ task_wdt abort，每 ~15.3 秒重啟一次（§36 取證：實機 7/7）。
                //
                // ⇒ 通則：**任何 466x466 的 lv_arc 都不可逐幀動畫**。
                // 本弧改為靜態：INDICATOR 的 arc_opa 用預設 LV_OPA_COVER，
                // 版面與原本完全一致，只是不再脈動。
                // ⚠ 不要「為了保留呼吸感」而只降低更新頻率 —— 單次重繪仍是 ~150 ms。
                //    要便宜的動態效果，請改為「小面積物件」並先量測 flush 面積。
                // ==========================================================

                // 靜態標籤 CONNECTING (不帶點，保持 -140 上方置中)
                // BLE 連線除錯面板：卡在 CONNECTING 時唯一能看見的診斷輸出
                // ★ §45.8 診斷：恢復呼叫，限速從 100ms 放寬（後定為 2000ms），
                //   並去掉時間戳的十分之一秒；2026-09-23 調整為 1000ms 讓秒數逐秒跳。
            #if HUD_DEBUG_UI
    naviui_render_ble_debug(now);
#endif
            } else {
                // 已就緒：隱藏 Loading 動畫，穩定顯示真實電量與車況
                if (s_loading_ui_shown) {
                    s_loading_ui_shown = false;
                    lv_obj_add_flag(s_p_loading_box, LV_OBJ_FLAG_HIDDEN);
                    navi_show(s_p_battery_val);
                    // §82c：% 符已刪除（空字＋隱形），呢度唔准再 show 返佢
                    lv_obj_add_flag(s_p_battery_pct, LV_OBJ_FLAG_HIDDEN);
                    navi_show(s_p_badge);
                    navi_show(s_p_battery_sub);
                    for (int i = 0; i < 12; i++) if (s_p_seg[i]) navi_show(s_p_seg[i]);  // §85③
                }

                // 300px 巨型電量數字（§63④ 統一跟車速）+ 48px % 右側垂直置中
                //
                // ★ 2026-09-22 使用者指定：P 檔電量**直接顯示**，取消 0→XX% 的滾動動畫。
                //   成因：`s_has_ever_linked` 一成立就顯示電量，但那一刻 `car.batterySoc`
                //   還是 0（實車第一幀資料還沒到）；等真正的 68 進來時 NaviRoll 便從 0
                //   滾到 68（24 ms/步 → 約 1.6 秒），看起來像一段沒人要求的「充電動畫」。
                //   ⇒ 每幀先 `resync()`，讓 update() 走「對齊幀」分支：直接對齊目標值，
                //     且**只在值真的改變時**才設 changed() —— 效能紅線（禁止逐幀寫 label）
                //     與 max=100 的離群值防護都完整保留，只是永不滾動。
                //   ⚠ **不要移除這行 `resync()`**：spec `features.number_roll.counters.soc`
                //     已登錄 `rolling: false`，守衛 `check_roll_wiring()` 會檢查它存在。
                //     移掉不會有任何編譯或測試錯誤，但電量會悄悄恢復成從 0 滾上來。
                //
                //   置中位置陷阱（與滾動無關，仍然適用）：`start_x` 由**實測文字寬度**算出，
                //   寬度隨位數改變（100 → 99 少一位數）。故**位置一律重算**，只有 label
                //   內容受 changed() 管制；否則 99 會留在 100 的置中位置上（看起來偏右）。
                if (!s_soc_roll_init) {
                    s_soc_roll.init(100, 24, 1);
                    s_soc_roll_init = true;
                }
                s_soc_roll.resync();
                s_soc_roll.update(car.batterySoc, now);

                // §63④ 巨型電量數字 300px（跟車速）＋ 48px % 右側垂直置中
                //   ⚠ 與 168 時代的兩點連動改動：
                //   ① 置中帶：数字須留在 PARKED 膠囊底（y≈120）與副文字 top（334）
                //     之間（213px 帶＝mont_300 line box 214 的極限），故
                //     y_num = 120 + (214−lh)/2：300→120（基線 332 < 334 ✓）、
                //     229 退回→145；舊值 147/262 作废。
                //   ② % 位置：舊 y_pct = y_num+lh−5（右下角貼底），300px 下「68」
                //     寬 ≈384，右下角 (413..440, 343..395) 角點 r≈263 **出圓幕**；
                //     改垂直置中於数字帶右側 (r≈208 < 215 安全半徑，circle_fit 同則)。
                char val_buf[16];
                snprintf(val_buf, sizeof(val_buf), "%d", s_soc_roll.shown());
                // §85 需求②：P 檔 Hero 統一 uni_270（同 D 檔車速／充電／N／R 完全等大）。
                //   三位數（SOC=100）唔再退回小字級，改用負字距 −10 收窄：
                //   "100"@270 字盒 3×157 ≈ 472，2×(−10) ⇒ ≈452 < 466 圓內（同 §84b 車速規則）。
                const bool soc_three = (s_soc_roll.shown() >= 100);
                const lv_font_t* soc_font = &lv_font_uni_270;
                const lv_coord_t soc_ls = soc_three ? -10 : 0;
                navi_set_text_font(s_p_battery_val, soc_font);
                if (lv_obj_get_style_text_letter_space(s_p_battery_val, 0) != soc_ls)
                    lv_obj_set_style_text_letter_space(s_p_battery_val, soc_ls, 0);
                lv_coord_t w_val = lv_txt_get_width(val_buf, strlen(val_buf), soc_font, soc_ls, LV_TEXT_FLAG_NONE);
                // §82c：置中只計數字本身（舊式連 gap+w_pct 中心化 ⇒ 數字主體偏左「走位」）
                lv_coord_t start_x = (466 - w_val) / 2;
                // §85 需求③版面：uni_270 line box 197 ⇒ y_num=124（墨底緣 ≈304），
                //   下方依序係 12 格能量條（320）、時間·續航副行（356）。
                // §87（2026-10-09 實測翻案）：上面嗰兩個「≈」全部係估嘅，估錯 ⇒ 三處
                //   重疊（上排膠囊壓字頂、能量條壓字底、副行同 RL/RR 膠囊重疊）。真實
                //   幾何（解析 lv_font_uni_270.c：line_height 197／base_line 3；'9'
                //   box_h 196／ofs_y −3）：墨頂 = y_num+1、墨底 = y_num+197。
                //   ⇒ y_num=120 ⇒ 墨 121..317；能量條 320..328（字底留 2 行）；下排膠囊
                //   334..361（條留 5 行）；副行 366..395（膠囊留 4 行）。四行全部有縫。
                lv_coord_t y_num = 120;

                // 值改變才動 label 內容；但位置一律重算（見上方說明）
                if (s_soc_roll.changed()) {
                    navi_label_set_text(s_p_battery_val, val_buf);
                }
                navi_set_pos(s_p_battery_val, start_x, y_num);

                // §47 review #6：SOC 閾值上色——綠色只承載「電量正常」語意，
                //   低電量仍顯示綠會誤導。≤10% 紅、≤25% 琥珀（與警示系統同盤：
                //   (255,30,56)/(255,149,0)），否則 #00E676。navi_set_text_color
                //   先讀回才寫，無逐幀成本。
                {
                    lv_color_t soc_col = car.batterySoc <= 10 ? lv_color_make(255, 30, 56)
                                     : (car.batterySoc <= 25 ? lv_color_make(255, 149, 0)
                                                             : lv_color_make(0x00, 0xE6, 0x76));
                    navi_set_text_color(s_p_battery_val, soc_col);
                }

                // §85 需求③：12 格 SOC 能量條 —— 只在「填滿格數」改變時整排寫一次
                //   （每 8.3% 先變一格 ⇒ 远低于逐幀節奏；單格 26×8 px 細面積，
                //    同 §37「466 級物件唔准逐幀動畫」無衝突）。上色同 Hero 閾值一致。
                {
                    int soc_pct = car.batterySoc < 0 ? 0 : (car.batterySoc > 100 ? 100 : car.batterySoc);
                    int filled = (soc_pct * 12 + 50) / 100;
                    if (filled != s_p_seg_filled) {
                        s_p_seg_filled = filled;
                        lv_color_t seg_col = car.batterySoc <= 10 ? lv_color_make(255, 30, 56)
                                       : (car.batterySoc <= 25 ? lv_color_make(255, 149, 0)
                                                               : lv_color_make(0x00, 0xE6, 0x76));
                        for (int i = 0; i < 12; i++) {
                            if (!s_p_seg[i]) continue;
                            if (i < filled) {
                                lv_obj_set_style_bg_color(s_p_seg[i], seg_col, 0);
                                lv_obj_set_style_bg_opa(s_p_seg[i], 210, 0);
                            } else {
                                lv_obj_set_style_bg_color(s_p_seg[i], lv_color_make(255, 255, 255), 0);
                                lv_obj_set_style_bg_opa(s_p_seg[i], 25, 0);
                            }
                        }
                    }
                }

                // * PARKED 圓角膠囊 (呼吸綠點) - y=84（置於上方，絕不遮擋居中數字）
                //   §85①：頂帶警示文字膠囊已整組退場 ⇒ 舊「有車門/盲區警告就讓位隱藏
                //   PARKED」嘅互斥邏輯一併刪除，P 檔恆常顯示。
                {
                    navi_show(s_p_badge);
                    navi_align(s_p_badge, LV_ALIGN_TOP_MID, 0, 84);  // §64：92→84，避開 300px 電量數字頂緣（原削 ~1px 墨跡）
                    static uint32_t s_last_dot_ms = 0;
                    static uint8_t s_last_dot_opa = 255;
                    if (now - s_last_dot_ms >= 100) {   // §71(c)：40→100 ms，同理（每次 opa 寫入＝全幀推送）
                        s_last_dot_ms = now;
                        uint8_t dot_opa = car.isLinked
                            ? (100 + (uint8_t)(155 * (0.5f + 0.5f * sinf(now / 250.0f))))
                            : 120; // 待機時微弱常亮，不閃爍
                        if (abs((int)dot_opa - (int)s_last_dot_opa) >= 8) {
                            s_last_dot_opa = dot_opa;
                            lv_obj_set_style_bg_opa(s_p_dot, dot_opa, 0);
                        }
                    }
                }

                // 副文字 16:25 - 327 km / mi - y=334 (置於下方，清晰不衝突)
                {
                    char sub_buf[40];
                    // §84：介面唔顯示英里單位 — P 檔副行恆顯 km。
                    snprintf(sub_buf, sizeof(sub_buf), "%02d:%02d  -  %d km", car.hour, car.minute, car.remainRangeKm);
                    navi_label_set_text(s_p_battery_sub, sub_buf);
                }
                // §87：呢行就係張相入面「43 - 612 俾 RL/RR 膠囊食咗頭尾」嘅**真兇**。
                //   建立段（line ~1620）明明 align 去 356，但每次 update 都用 334 覆返
                //   —— 即「建立時嘅版面」喺運行期根本唔存在（同 §86④ 嗰種「以為有數」
                //   一樣嘅錯，只係一次過喺兩個地方改版面）。而家兩邊統一 366。
                navi_align(s_p_battery_sub, LV_ALIGN_TOP_MID, 0, 366);
            }
        }
    } else if (car.gear == 'R') {
        lv_obj_add_flag(s_speed_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_p_normal_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN);
        navi_show(s_r_reverse_box);

        // §84（2026-10-09 用家指示）：raw76 全 608 bit 冇超聲波測距欄位（park assist
        //   取證已收口）⇒ R 檔主視覺由「測距（永遠 --）」改做**車速**：uni_166 巨型
        //   白字＋km/h 單位。舊 "--"/STOP/BRAKE 分支連同誤報風險一併移除。
        {
            char sp_buf[8];
            snprintf(sp_buf, sizeof(sp_buf), "%d", car.speed);
            navi_label_set_text(s_r_dist_label, sp_buf);
            navi_label_set_text(s_r_unit_label, "km/h");
            navi_set_text_color(s_r_unit_label, lv_color_make(200, 210, 220));
        }
        navi_align(s_r_dist_label, LV_ALIGN_CENTER, 0, 3);
        navi_align(s_r_unit_label, LV_ALIGN_CENTER, 0, 122);   // §85②：主字 270 ⇒ 單位由 91 退到 122

        // §87：底部「REV | n km/h」速度膠囊已整條刪除（物件＋呢段更新一併移除）。
        //   理由見建立段（NaviUI.cpp §87 tombstone）：速度由主字承載、檔位由徽章承載，
        //   而佢 30px 高嘅盒子喺「主字 334／單位 343..366／胎壓膠囊 334..361／徽章
        //   378..422」排滿嘅底部帶入面已經冇位——留低就係張相嗰種重疊。

        // 左右角障礙
        if (car.cornerRadarLeft) navi_show(s_r_corner_l);
        else lv_obj_add_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);

        if (car.cornerRadarRight) navi_show(s_r_corner_r);
        else lv_obj_add_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);

    } else if (car.gear == 'D') {
        navi_show(s_speed_box);
        lv_obj_add_flag(s_p_normal_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_reverse_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);

        // 168px 巨型時速純白置中；HOLD 模式使用 108px 特斯拉原生置中字體
        //
        // 滾動插值（P3-9）：時速是連續量，直接 set_text_fmt 會「整格閃一下」。
        //   - HOLD 分支顯示的是字串 "HOLD"，不是數字 → 每次進入都必須 resync()，
        //     否則回到數字時會從上一筆時速滾過來（例如 HOLD@0 → 復行 85 要滾 85 步）。
        //   - 同理 N 檔分支顯示 "N"，離開時也要 resync()。
        //   - 首次使用前要 init()（設上限），否則預設上限 999 會讓離群偵測失效。
        static char s_last_gear_in_speed_box = 0;
        static bool s_was_hold = false;
        bool gear_just_switched = (s_last_gear_in_speed_box != car.gear);
        s_last_gear_in_speed_box = car.gear;

        // ★ §43：本段原本有 4 個「每幀無條件」的樣式／標籤寫入
        //   （set_style_text_font、label_set_text("HOLD")、obj_align、obj_align）
        //   —— 這就是使用者回報的「D 檔的速度框」。
        //   每一個都走 lv_obj_refresh_style ⇒ 全螢幕 layout dirty + label 文字重測；
        //   obj_align 一次等於三個樣式寫入。全部改為「先讀回、比較、才寫」。
        if (car.isHold) {
            s_was_hold = true;
            s_speed_roll.resync();
            navi_set_text_font(s_speed_label, &lv_font_uni_105);
            navi_label_set_text(s_speed_label, "HOLD");
            navi_align(s_speed_label, LV_ALIGN_CENTER, 0, 5);
            lv_obj_add_flag(s_kmh_label, LV_OBJ_FLAG_HIDDEN);
        } else {
            // §84（用家指示）：介面唔顯示 MPH ⇒ 主速數唔再做 mph 換算，恆顯 km/h。
            //   （car.speed 內部本來就係 km/h，舊碼只係「為配合 MPH 字樣」先除返 0.62。）
            int effective_speed = car.speed;
            if (!s_speed_roll_init) {
                s_speed_roll.init(200, 24, 1);
                s_speed_roll_init = true;
            }
            if (s_was_hold || gear_just_switched) {
                s_was_hold = false;
                s_speed_roll.jumpTo(effective_speed);
            } else if (abs(effective_speed - s_speed_roll.shown()) > 6) {
                // §47 perf: 168px 數字區一次重繩 40–130ms，24ms/步「滾動」實則每步都要排一場大面積重繩，
                //   持續加速時速度表會落後實速數秒。差 >6 直跳，±6 以內才滾（平滑區間）。
                s_speed_roll.jumpTo(effective_speed);
            } else {
                s_speed_roll.update(effective_speed, now);
            }
            if (s_speed_roll.changed()) {
                lv_label_set_text_fmt(s_speed_label, "%d", s_speed_roll.shown());
#if HUD_DEBUG_UI
                // §75k：呢個數要等到佢真係推上屏先結算 ⇒ mark 嘅零點係「嗰幀資料抵達」
                naviui_speed_lag_mark_75i(car.lastUpdateMs);
#endif
            }
#if HUD_DEBUG_UI
            // §75i：純計數，唔印 log（印 log 會把本幀拖長，量測手污染被測對象）
            //   data_ms = 帶住呢個新時速嗰幀嘅抵達時刻 ⇒ 量到嘅係端到端（佇列＋滾動）
            naviui_speed_lag_sample_75i(effective_speed, s_speed_roll.shown(), now,
                                        car.lastUpdateMs);
#endif
            // §61b（使用者指令「字體又好似太大～縮番細少少」）：主字 343→300＋自動縮級——
            //   ① 三位數（≥100）最闊 "100" 文字盒 ≈506px > 圓幕直徑 466，必出界；
            //   ② MPH 模式 MPH 標籤要留 344–362，而 300 字 line box 底 ≈348，無位置。
            //   兩者退回 229（§59c 已驗證版面）。字體寫入仍經 navi_set_text_font
            //   嘅 §43 先讀回比較閘門——只有字數／單位切換先會真正寫一次。
            // §64：三級字階——<100 公制且無 AP 膠囊 →300 級；<100 且有 AP/MPH →229 級；
            //   ≥100 →168 級（229 級印 "100" 墨跡出圓 174px、x 429..448 被圓幕削邊，
            //   ink_audit 實測；168 級全字盒 125..341 complete 圓內）。
            // §70：三級實際改用 Universal Sans 等寬版，size 按墨跡等高對應
            //   297 / 226 / 166（2 位數寬 346/264/194，比 Montserrat 398/304/222
            //   各窄 ~52px ⇒ 與 MPH 後綴／底部膠囊帶嘅間距全面改善；限速牌已隨 §71(d) 刪除）。
            // §84（用家：3 位數跳得太細）：三位數改用同一 297 級＋負字距 −24px 收窄
            //   （"100"@297 字盒 ≈506px，2×(−24) ⇒ ≈458 < 466 圓內），2↔3 位視覺等大；
            //   字距只喺位數切換時寫一次（經讀回比較閘門）。
            // §84（用家：3 位數跳得太細）：三位數改用同一主級字＋負字距收窄，2↔3 位視覺等大。
            // §84b（用家：「改為 270」）：主級字 297→270（tools/gen_font_resample.py 重採樣烘焙）。
            //   "100"@270 字盒 = 3×157.3 ≈ 472px，2×(−10) ⇒ ≈452 < 466 圓內。
            const bool three_digit = (s_speed_roll.shown() >= 100);
            const lv_font_t* speed_font = &lv_font_uni_270;   // §85①②：AP 膠囊退場 ⇒ 300 級版面恒用 270
            navi_set_text_font(s_speed_label, speed_font);
            {
                lv_coord_t want_ls = three_digit ? -10 : 0;
                if (lv_obj_get_style_text_letter_space(s_speed_label, 0) != want_ls)
                    lv_obj_set_style_text_letter_space(s_speed_label, want_ls, 0);
            }
            navi_align(s_speed_label, LV_ALIGN_CENTER, three_digit ? -12 : 0, 3);  // §61b：300 line box 214px（134–348）；229 退回時同偏移（底 323）；§84b：§84b：三位數向左 12px＋全部車速上移 5px（8→3，用家指示）

            // §84：MPH 字樣停用（用家指示），單位標籤恆隱藏。
            lv_obj_add_flag(s_kmh_label, LV_OBJ_FLAG_HIDDEN);
        }


        // §62c（R2）：D 檔 10–99、公制、無光毯、非 HOLD → 數字改由 tile 路徑繪製。
        //   進入/退出只在模式切換時做一次顯隱；期間上方 label 寫入仍按
        //   「讀回比較才寫」節奏餵值（隱藏中零失效），退回時内容即最新。
        {
            int shown = s_speed_roll.shown();
            // §64：+!ap_pill_shown——tile 條屬 297 級版面，AP 膠囊顯示期間退回 label+226
            //   路徑。（§70 換字：mont_300 時代條寬 402x214、底緣 ≈348 壓膠囊帶 326；
            //   uni_297 等寬後 346x216、底緣 ≈349，結論不變。）
            //   300px 級版面，AP 膠囊顯示期間退回 label+229 路徑。
            bool want_tile = s_tiles_ready && !car.isHold &&
                             s_fsd_opa == 0 &&
                             shown >= 10 && shown <= 99;   // §84：!unitIsMph 條件隨 MPH 停用移除；§85①：AP 膠囊退場 ⇒ !ap_pill_shown 閘門一併移除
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
        speed_tiles_release();   // §62c：N 檔「N」字必須交還 label，否則與 strip 影像疊字
        navi_show(s_speed_box);
        lv_obj_add_flag(s_p_normal_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_p_charging_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_reverse_box, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_l, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(s_r_corner_r, LV_OBJ_FLAG_HIDDEN);

        // 顯示的是字串 "N" 而非數字 → 要求下次回到數字時直接對齊，不從舊時速滾過來
        s_speed_roll.resync();
        // §61b：N 檔單字；§85 需求②：統一 uni_270（AP 膠囊顯示期間亦唔再縮級）
        navi_set_text_font(s_speed_label, &lv_font_uni_270);
        navi_label_set_text(s_speed_label, "N");
        navi_set_text_color(s_speed_label, lv_color_white());
        navi_align(s_speed_label, LV_ALIGN_CENTER, 0, 3);
    }

    // 底部單一檔位徽章
    // 2026-09-22 效能：整段改為「檔位真的變化才更新」。
    //   原本 label 與 4 個 style 每幀無條件寫入；且 gear_buf 是**每幀不同的堆疊位址**
    //   ⇒ LVGL 一定重新配置字串並失效徽章區域，違反本專案「先讀回、比較、才設定」紅線。
    // ★ §82c 兩項修正（實車拍攝：充電畫面底部出現藍框「D」）：
    //   ① 充電版面唔顯示檔位徽章（P 檔充電時唯一要睇嘅係電量／狀態，徽章屬行車元素）；
    //   ② 快取條件加「label 實際文字」核對——舊快取只比 char 靜態變數，若 UI 重建
    //     （熄屏重開）後靜態值殘留，新 label 保留創建時嘅「D」再唔會刷新，
    //     正正解釋實測「P 檔卻顯示 D」。
    const bool gear_badge_hide = (car.gear == 'P');   // §82c：用家拍板「P 檔唔應該顯示檔位徽章」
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

    // P3: 檔位徽章縮放彈出 — 切檔瞬間觸發 150ms 彈出動畫（256→320→256）
    {
        static char s_last_gear = '\0';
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
    }

    // AP 頂帶（紅色／琥珀漸變 466×140 + 方向盤圖形）
    //   ⚠ 2026-09-17 修正：舊條件讀取 payload[33] 的 bit1／bit2，該位元欄位模型已被證偽
    //      （p[33] 是列舉，見 TeslaSerial.h 的證據）。
    //      本版改用「需駕駛動作」為準：p[33] == 6（原廠用它把 APPLY STEERING 升級為 PAY ATTENTION）
    //      或 p[34] == 7（TAKE OVER NOW）。此為行為對映，非原廠視覺角色的直接證據 ——
    //      原廠並未提供可直接引用的單一旗標，見 docs/AP_STATE_MACHINE.md §7。
    //   §85⑪（2026-10-09 用家：「加入 AP 即退出提醒」）：p[34]==6（原廠 AP IS QUITTING 檔）
    //      自此有自己嘅視覺層 —— **琥珀色頂帶常亮**（溫和一級＝「即將退出，準備接管」），
    //      p[34]==7 先係紅色 250ms 脈動（立即接管）。
    //   §85⑩：apAttention（扶手／方向盤請求）由「紅帶＋文字」降級為**只用藍色閃動圓框**，
    //      頂帶讓給真正要接管嘅兩檔，避免警示疲勞。
    {
        const bool band_take_over = ap_take_over;   // 接管級：FAULT／p[34]==7
        const bool band_quit      = ap_quit_soon;   // 即退出級：CHIME_2／ABORTING／p[34]==6
        const bool band_on = ((band_take_over || band_quit) && car.gear == 'D' && !in_self_test);
        if (band_on) {
            navi_show(s_ap_warning_box);
            static int s_band_col = -1;                    // 0 紅 / 1 琥珀
            const int col = band_quit ? 1 : 0;
            if (col != s_band_col) {
                s_band_col = col;
                lv_obj_set_style_bg_color(s_ap_warning_box,
                    col == 1 ? lv_color_make(255, 149, 0) : lv_color_make(255, 30, 56), 0);
            }
            if (band_take_over) {
                // P0: 高優先級警示脈動閃爍 — 250ms 交替 OPA_90/OPA_40（§55 R9：節奏自創，待實車校準）
                bool ap_flash_on = ((now / 250) % 2 == 0);
                static bool s_last_ap_flash = false;
                if (ap_flash_on != s_last_ap_flash) {
                    s_last_ap_flash = ap_flash_on;
                    lv_obj_set_style_bg_opa(s_ap_warning_box, ap_flash_on ? LV_OPA_90 : LV_OPA_40, 0);
                }
            } else {
                static bool s_last_quit_opa = false;       // 琥珀檔：只寫一次常亮值
                if (!s_last_quit_opa) {
                    s_last_quit_opa = true;
                    lv_obj_set_style_bg_opa(s_ap_warning_box, LV_OPA_50, 0);
                }
            }
        } else {
            lv_obj_add_flag(s_ap_warning_box, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // §85⑫（2026-10-09 用家：「AEB 預警，背景變紅色」）：前撞／AEB 分級驱动 s_aeb_layer
    //   數據源：raw76 `forwardCollisionWarning`（bit224, 2bit ⇒ 0..3），经 §85 補嘅
    //   Raw76Snapshot 欄位直通 car.fcwWarning（舊版呢條鏈斷咗，codec 有解但 car 端無人食）。
    //   分級口徑（⚠ 行為對映，非原廠視覺證據；待實車同小程序比對後校準）：
    //     0／1 ⇒ 唔顯示（1 係「系統偵測到但風險未成立」，按 §65 口徑唔報無數據以外嘅保守檔）
    //     2    ⇒ 紅背景常亮 LV_OPA_40（預警）
    //     3    ⇒ 紅背景 300ms 脈動 LV_OPA_40↔LV_OPA_90（AEB 觸發／即將觸發）
    //   效能：全屏層每次寫 bg_opa＝一次整屏推送 ⇒ 只喺分級跨越或相位反相時寫，
    //   閒時 bg_opa=TRANSP ＋ HIDDEN（零寫入）；層永遠喺最底（緊貼 s_bg_layer 建立）。
    {
        static uint8_t s_aeb_state = 0xFF;      // 0 無 / 2 預警 / 3 觸發
        static int     s_aeb_phase = -1;
        const uint8_t st = in_self_test ? 0
            : (car.fcwWarning >= 3 ? 3 : (car.fcwWarning >= 2 ? 2 : 0));
        if (st != s_aeb_state) {
            s_aeb_state = st;
            s_aeb_phase = -1;
            if (st == 0) {
                lv_obj_set_style_bg_opa(s_aeb_layer, LV_OPA_TRANSP, 0);
                lv_obj_add_flag(s_aeb_layer, LV_OBJ_FLAG_HIDDEN);
            } else {
                navi_show(s_aeb_layer);
                lv_obj_set_style_bg_opa(s_aeb_layer, LV_OPA_40, 0);
            }
        } else if (st == 3) {
            const int ph = (int)((now / 300) % 2);
            if (ph != s_aeb_phase) {
                s_aeb_phase = ph;
                lv_obj_set_style_bg_opa(s_aeb_layer, ph == 0 ? LV_OPA_90 : LV_OPA_40, 0);
            }
        }
    }


    // §55 R7 驅動模式徽章：僅 D 檔顯示；C=舒適(藍) S=標準(白) I=狂暴(紅)。
    //   dirty-check：模式與顯示狀態不變時零寫入（PROCESS_RULES 讀回比較）。
    // §84（2026-10-09 用家指示）：D 檔「C」徽章刪除 — show 恆 false，下面 else
    //   分支即收框；pedalMap 解碼鏈照留，要重啟只是改返 show 判詞。
#if HUD_AUX_BADGES
    {
        static uint8_t s_dm_last = 0xFF;
        static bool s_dm_shown = false;
        bool show = false; (void)car.gear; (void)car.driveMode;
        if (show) {
            uint8_t m = car.driveMode;
            if (m != s_dm_last || !s_dm_shown) {
                s_dm_last = m;
                // ★ §74：名稱跟官方 `UI_pedalMap` 列舉（0 CHILL／1 SPORT／2 PERFORMANCE）；
                //   舊「I」＝Insane 係廠牌舊文案，官方對應值叫 PERFORMANCE ⇒ 徽章改印「P」。
                //   ⚠ 呢個字母只喺 HUD_AUX_BADGES 輔助徽章（D 檔先顯示），唔係檔位「P」介面。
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


// ============================================================================
// §52 逐物件渲染畫素分析器（實作；宣告見 NaviUI.h）
// ============================================================================
#if HUD_DRAW_STATS
#include <stdio.h>

// 計的是「這一秒這個物件被叫去畫時，LVGL 交給它的 clip 面積」總和。
// 這是**上界**：arc 只真的塗到自己的楔形、label 只塗到字，
// 但 clip 面積 = 物件框 ∩ 髒矩形。用它來找「框最大、最常被叫到」的兇手。
//
// §52b 修正：舊版只掛在 lv_scr_act() 的**直接子節點**，而本 UI 的元件
//   絕大多數（63 個 create 點）都在容器裡面 ⇒ 舊版量到的是空容器，
//   且 attach 時機在第一次 layout 之前，座標全是 0x0@0,0。
//   現在：①整樹遞迴掛勾；②座標／型別／depth 一律在**回報當下**讀活物件；
//   ③ .bss 只留 12 B/列（內部 SRAM 閘門 32 KB；24 B x 256 與 12 B x 256 都曾 FAIL）；
//   ④ §52c：同一層有**好幾個 466x466 的透明圖層**座標完全相同，用座標當鍵會把它們合併
//     成一行（舊版只看到 2 行 box，分不清是 bg_layer／drive_layer／border_flash／fsd_carpet）
//     ⇒ 改用**樹路徑**當鍵，並在首輪（已 layout）dump 整棵樹對回 init() 的建立順序；
//   ⑤ 同時印 bgOpa：透明容器的 clip 只是「在重繪路徑上」，並不代表它填了畫素。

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
    // 前 3 秒 dump 整棵樹（路徑 → init() 建立順序）。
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
