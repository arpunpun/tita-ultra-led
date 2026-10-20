#pragma once
#include <lvgl.h>
#include "TeslaSerial.h"
// ⚠ 本頭檔用 `#if HUD_DEBUG_UI`／`#if HUD_DRAW_STATS` 閂調試欄位嘅宣告，
//   所以一定要 include 定義呢啲旗標嘅 HudFeatures.h：C/C++ 對「未定義巨集」
//   喺 `#if` 之下靜靜當 0 ⇒ 漏咗呢個 include，任何只 include 本檔嘅 TU（= main.cpp）
//   睇到嘅 HUD_DEBUG_UI 永遠係 0，調試欄位會**看似存在但从未編譯入映像**。
//   HudFeatures.h 檔頭亦寫明同类陷阱：一條忘記帶 -D 嘅新 env 就會令成輪測試假綠／全紅。
#include "HudFeatures.h"
#include "HudConfig.h"   // §124：充電環幾何／分級／光毯節拍嘅預設喺 HudConfig.cpp，呢度只係取值口徑

// ==============================================================================
// 轉向指示燈局部髒矩形常數規格 (72x280 局部繪圖盒，消除 442x442 全屏重繪撕裂)
// ⚠ LVGL 8 弧嘅 `radius` 參數係**墨跡外緣**，唔係筆畫中心線：
//   `.pio/.../lvgl/src/draw/sw/lv_draw_sw_arc.c:85–95`：
//       area_out = center ± radius            ← radius 係墨跡外緣
//       area_in  = area_out 四邊各縮 dsc->width ← 筆畫帶 = [radius−width, radius]
//   ⇒ 想弧貼住 466 圓屏邊，外緣直接 = 屏幕半徑 233：x1=233−233=0、
//      x2=233+233−1=465（LVGL 嘅 −1 係因為中心列已屬左／下），左右恰好各佔最外一列，
//      盒尺寸／髒矩形面積完全唔變。盒邊界（L 0..71／R 394..465）唔制約呢條弧：
//      `make_clean_box` 已 `pad_all 0`，且 LVGL clip 用**物件座標**而唔係 content 區
//      ⇒ padding／margin 對弧零影響。
#define TURN_BOX_W           72
#define TURN_BOX_H           280
#define TURN_BOX_Y           93
#define TURN_BOX_L_X         0
#define TURN_BOX_R_X         394
#define TURN_ARC_CENTER_X    233
#define TURN_ARC_CENTER_Y    233
#define TURN_ARC_FG_WIDTH    13
#define TURN_ARC_FG_RADIUS   233  // 綠芯外緣 = 屏半徑 233（筆畫帶 220..233）
// §101⑤ 引入「打燈後先琥珀、之後綠常亮」；§144②（用家「方向燈第一次閃會係橙色」）改口徑：
//  窗口唔再係 wall-clock（舊 `TURN_AMBER_MS 400` 已刪，因為佢量嘅係「推桿後 400 ms」而唔係
//  「第一閃」——推桿嗰刻硬件常先俾暗階段，第一閃未開始窗口就過晒，顏色變成俾相位抽籤）。
//  現行：新會話邊沿起計，到第一次「亮→滅」完成為止恒琥珀，第二拍先轉綠（見 NaviUI.cpp 轉向弧段）。
//  ⚠ 雙閃（hazard）下會話邊沿＝isHazardActive，唔會每拍重設；閃爍只負責結算「第一閃完咗未」。
// ⚠ 「外框黑底」弧（舊 TURN_ARC_RADIUS 233／TURN_ARC_BG_WIDTH 19 ⇒ 帶 214..233）已按
//   用家要求刪除：佢喺綠芯內側留咗 6 px 黑框。車門紅弧嘅黑底（create_arc_helper）冇動。

// ============================================================================
// P 檔充電環常量 —— 角度／半徑語義要讀實現，唔准照直覺擰數
// ----------------------------------------------------------------------------
// 角度語義：`.pio/.../lvgl/src/draw/lv_draw_arc.c:84–89`（invalidation）同
//   `.pio/.../lvgl/src/draw/sw/lv_draw_arc.c:237–241`（畫筆）都用同一組映射：
//       x_offset = sin(angle + 90) · r = cos(angle) · r
//       y_offset = sin(angle) · r            （螢幕 y 向下）
//   ⇒ 0° = 3 點鐘、**90° = 6 點鐘**、180° = 9 點、270° = 12 點，角度值递增＝順時針。
//   ⚠ 「0° 喺 3 點鐘 ⇒ +90 使起點落 12 點」係錯：+90 只係把 0% 推到
//   **6 點鐘（正下方）**。0% 起點喺 12 點鐘嘅正確旋轉 = **270**。
//   半徑語義同轉向弧：`lv_arc.c:777–791 get_center()` ⇒ r = min(w,h)/2 − pad = 233，
//   而筆畫帶 = [r−width, r] ⇒ 外緣照舊黐面板邊，只有內緣跟 CHARGE_RING_W 郁。
// §109① 用家「充電和充電動畫減 2px」：環寬 10→8。單一旋钮同時收兩邊 ⇒
//   MAIN 暗軌跡（lv_arc 筆畫帶 = [r−width, r]）＋ canvas 彗星帶 LUT（r∈(R_IN, R_OUT]）
//   食同一個 CHARGE_RING_W，所以「充電環」同「充電動畫」一定同步幼 2px，唔會分化。
//   （§109①／② 兩項係 §102 嗰批口頭清單嘅尾數：§102–§108 個號已被素材修復／
//    充電環重做／推送模式／光毯用晒 ⇒ 呢度先至記 §109，唔係新需求。）
// §124：以下四項（環寬／外緣／彗星帶長度／分級閾）由 `#define` 升做 NVS 設定，
//   預設值逐項括號標明；數值來源＋範圍单一真相喺 HudConfig.cpp。
//   ⚠ 只喺**開機**套用：LUT（s_ring_px）喺 NaviUI::init 按當時幾何一次砌好，
//     行中改寬會搞到筆畫帶同 LUT 不一致（§109 嗰類切口）。config 頁 save→重啟。
//   ⚠ ring_w 上限 7：LUT 條目嘅徑向欄 cls 只有 4 bit，且弧遮蔽表 s_ring_occ 得 7 槽。
// §170 用家三層規格：SOC 進度環落 **R 218..224**（預設 ring_r_out 232→224）——外緣唔再黐
//   屏邊，同時同充電背景場嘅外緣閘 216（src/ChargeEnergyField.h `CF_R_OUT`）留 2 px 縫 ⇒
//   兩邊幾何構造上唔重疊（唔使靠閘先至睇得清）。
//   ⚠ ring_r_out 改到 <224 就會把環帶壓入場帶之內：main.cpp 三掛鉤嘅次序係「環複寫 → 場
//     複寫 → 寫回」，黑像素先寫閘會令場喺環度讓位 ⇒ 睇到，但呢個重疊形態唔當支援；
//     要改就連 `CF_R_OUT` 一齊改，唔准喺渲染層各自夾位（兩份幾何就係兩個真相）。
#define CHARGE_RING_W        (hudCfg().ring_w)              // 預設 6（18→16→14→10→8→6）
#define CHARGE_RING_R_IN     ((int)hudCfg().ring_r_out - (int)hudCfg().ring_w)  // 內緣 = R_OUT − W（§170 預設 218）
#define CHARGE_RING_ROT     270   // 0% 起點 = 12 點鐘（順時針掃到 SOC%）
#define CHARGE_RING_R_OUT   ((int)hudCfg().ring_r_out)      // 墨跡外緣（§170 預設 224 ⇒ 環帶 218..224；舊預設 232＝黐屏半徑）
// 充電環分色（§92①）：`soc > GREEN_ABOVE` 綠／`soc > RED_ABOVE` 橙／否則紅。
// ⚠ 用家原文「>50 綠／21-49 橙／0-20 紅」冇交代 50 ⇒ 依上述式 50 歸**橙**（保守）。
#define CHARGE_RING_SOC_GREEN_ABOVE (hudCfg().soc_green_above)   // 預設 50
#define CHARGE_RING_SOC_RED_ABOVE   (hudCfg().soc_red_above)     // 預設 20
// §110② 用家指令：未點亮軌跡唔再恆定暗綠，食同一 tier 嘅暗色版（見
//   `charge_ring_track_color`）⇒ 漸變終點同色相，橙/紅 tier 唔再撚入暗綠。
// 充電環動態（§106 用家重定義，取代 §105 嘅「180° 帶＋540° 掃＋空環 GAP」）＝
//   **40° 漸變彗星帶無限循環**：頭在最前全綠、向後 40° 線性漸暗至軌跡色，
//   帶後全部清空（只剩暗綠軌跡環）；頭 12 點鐘起順時針**連續**掃，3 s 一圈，
//   冇停頓、冇空檔、唔會「去到 180° 停低再全部熄黑」。
//   ⚠ §105 bug 實錄：dist=head−deg **冇模 360° wrap** ⇒ 頭過 12 點縫後點亮窗口
//   成塊錯位（視覺＝停低＋倒卷＋清空）。而家 dist 以 `+1440` 歸一化到 [0,1440)。
//   未充電／完成／停止＝靜態 SOC 弧實色（呢個先係承載「進度到 SOC%」嘅形態）。
// §106 推送口徑（用家：「每次推屏幕應該推唔到 100px」）：
//   full_refresh 下 LVGL 任何弄污＝整屏重組＋434 KB 推送（§105 實測 5.5–8.1 fps），
//   所以動畫幀繞過 LVGL：像素直寫 s_ring_buf（真相源）＋鏡入已推送全屏 draw
//   buffer，然後**只推本幀改變咗嘅像素嘅最小包圍矩形**（彗星帶幾何 ⇒ 對角
//   ≤~100px ⇒ 每幀 ≤~20 KB ⇒ 亞毫秒級推送）。常規事件（時鐘／SOC 脈動）照走
//   LVGL 整屏重組，屆時 canvas 由 s_ring_buf 重新 blit ⇒ 內容恆一致。
//   ⚠ 頂層外環帶弧（ARC_BAND 232：車門／BSM／轉向／煞車環）任何一粒可見 ⇒
//     該幀退回 canvas 弄污路徑：提示弧永遠贏過充電環，唔准遮（用家紅線）。
#define CHARGE_RING_TAIL_DEG   (hudCfg().ring_tail_deg)   // §110④ 彗星帶長度（度）：預設 40（原 20° 用家話太短）
#define CHARGE_RING_SWEEP_MS   hudCfgRingSweepMs()        // 頭掃一圈基準時長（0 kW，預設 3000）；§111② 實際週期 = 基準/(1+kW/10)，4× 封頂（≥30 kW ⇒ 750 ms）
// （§103–§105 嘅 90°/180° 帶、FILL/HOLD/FADE 三段、540° 掃法同 GAP 全部淘汰；旧注見 git。）

// ============================================================================
// P 檔版面 ＋ 溫度膠囊
// ----------------------------------------------------------------------------
// 2026-10-19 用家「P 檔刪除中間車的圖片」⇒ §113→§115 側視 neon Model Y 背景車身圖
//   （assets/neon_car_v3.png 465×262 @ (0,90)、BG_CAR_X/Y）成組刪除，P 檔背景留純黑。
//   代價登記：舊車身墨帶（y166..304）係溫度膠囊 P 槽嘅視覺靠山，而家 P 槽下面只係
//   純黑帶，膠囊位置唔郁（照住續航行 ms48 墨跡頂 346 嗰條界）。
//   flash 成本：0—— asset 檔保留但冇咗消費者，gc-sections 實測削走 243,660 B
//   （firmware.bin 2,687,264 → 2,443,360，2026-10-19 查 firmware.map Discarded 區）。
// · 版面中軸（充電＝P 檔共用介面）§170 三層規格：
//   頂帶 時鐘（ms_48）→ 功率副行（ms_22＋16px 閃電，DC 冰青／AC 霓虹綠＝顏色標記）
//   中央 hero 閃電＋SOC＋%（uni_80＋ms_28，規格 145..295）
//   底帶 續航（ms_48＋ms_28「km」食 accent 色）→ 剩餘時間（ms_22）
// ----------------------------------------------------------------------------
// §114 溫度膠囊（藍=車內／橙=車外）：88×26（§125 用家「溫度顯示加長」：72→88，
//   icon→text 縫 5→21 px；中心距 96 保持舊 8 px 中縫 ⇒ 槽位 x 隨之外扩 8 px/邊）
// §116④c 槽位口徑（用家確認）：
//   · P 檔 → TEMP_PILL_Y_P：**常駐**（泊車／充電中都顯示）。
//   · D 檔 → 一律唔顯示（§117④）；**R 檔 → 一律唔顯示**（用家 2026-10-18，同 D
//     同一口徑）。N 檔 → TEMP_PILL_Y_TOP：維持頂槽（y60..86）。
// §157b 用家「P 檔顯示溫度嘅文字加大」：字 16→22、膠囊 88×26→96×30
//   （icon 20 px 喺 h30 直放仍留 5 px 上下縫；最長「-10°C」ms22 ≈72 px，
//    icon 20＋左 6＋縫 → 96 夠放；中心距 96→104 保持中縫 ~9 px）。
// §170 槽位重排（三層規格）：舊 P 槽 y313..343 嘅靠山係「車身圖墨跡底 304 同續航行
//   墨跡頂 346 之間嘅真空帶」——車身圖已喺 2026-10-19 刪除、而續航行照規格升到
//   ms48 盒頂 332 ⇒ 嗰條真空帶構造上唔存在。膠囊上移 10 px 落喺 hero（icon 盒底
//   255）同續航行（332）之間嘅新真空帶 300..330：**常駐語意唔變**（§117④ 用家指令
//   「泊車／充電中都顯示」照守），只係條界改咗載體。極值角 r=√(100²+97²)=139 ✓。
#define TEMP_PILL_W         96    // §157b（舊 88←§125 舊 72）：配合 ms22 加寬
#define TEMP_PILL_H         30    // §157b（舊 26）：ms22 line box 唔俾 26 裁
#define TEMP_PILL_X_OFF     52    // §157b（舊 48←§125 舊 40）：W=96 先至保持中縫 ~9 px
#define TEMP_PILL_Y_TOP     (-160)  // @CENTER 偏移：盒 58..88（§157b H 26→30）
#define TEMP_PILL_Y_P       82      // §170 @CENTER 偏移：盒 300..330（舊 92 ⇒ 313..343 撞續航行）
#define CHG_Y_CLOCK         30    // §170 頂帶第 1 行：ms_48 line box 30..82（規格 32..82；「18:35」≈120 寬，y30 弦半寬 114 ⇒ x 119..347 夠）
#define CHG_Y_POWER         84    // §170 頂帶第 2 行：功率副行 ms_22 line box 84..108（閃電 16 喺字前，食 accent 色）
#define CHG_Y_SOC           191   // §170 中央 hero：uni_80 line box 191..250 ⇒ 數字墨跡 ~194..249（規格中心帶 145..295、行中心 220 ≈ 規格 220）；64 閃電同 y ⇒ 盒 191..255
#define CHG_Y_RANGE         332   // §170 底帶第 1 行：ms_48 line box 332..384（規格 Y≈355 ⇒ 行中心 358；「382 km」≈122 寬 ⇒ 極值角 r≈162 ✓）
#define CHG_Y_TIME          392   // §170 底帶第 2 行：剩餘時間 ms_22 line box 392..416（規格 Y≈395 ⇒ 行中心 404；最長「1 hr 15 min remaining」≈205 寬 ⇒ 極值角 r≈209 ✓，呢條界先至係本行唔准用 ms_28 嘅理由）

// §170 充電上限刻記色（頂帶 accent 之外唯一新增前景色）：RGB888 #E0FAFA → 565 0xE7BF。
//   ⚠ 揀色嘅理由唔係审美，係 §168 self-erase 硬閘：呢粒一定唔准同 CF 兩張表／
//     CS 青＋hot／BG 五張品牌表＋脈衝＋掃描＋TIER_RING＋激發白任何一格同值，
//     否則直寫場喺淡入淡出窗口會認啱色、擦走呢粒像素（逐格核對見 commit note）。
#define CHG_LIMIT_RGB       0xE0FAFA
// §170 accent（DC 冰青 #00E5FF＝0x073F／AC 霓虹綠 #00E676＝0x072E）：兩粒同樣逐格核過
//   零重疊；綠沿用倉內既有 #00E676（§110①／檔位徽章同一支），唔另發第二種綠。
#define CHG_DC_RGB          0x00E5FF
#define CHG_AC_RGB          0x00E676

// ============================================================================
// §S3 D 檔動態 G 值球（`HUD_GMETER`；Porsche Sport Chrono 口徑，冇 0–100 計時器）
// ----------------------------------------------------------------------------
// 擺位：左下 C 位 72×72，@CENTER 偏移 (−101, +119) ⇒ 盒 x 96..167／y 316..387。
//   圓幕校驗：球心 (132,352) 距屏心 r=√(101²+119²)≈156，加半徑 36 ⇒ 最外墨 192 <213 ✓。
//   同下排左胎壓膠囊（RL x77..159／y344..372）重疊 ⇒ 唔係 coincidence：膠囊可見即讓位
//   （見 update 段閘門）。同車速三位數極端墨跡（底 334／左 128）約 12 px 角部摩擦，
//   由「數字優先」承擔：球建立喺 s_speed_box 之前，z 序永遠輸俾速度。
// 物理口徑：方向盤角（car.steeringAngle，1°/tic）÷ 齒比 10.3 得前輪角；
//   G_lat = v² · tan(δ_front) / (L · 9.81)，L 用 Tesla 軸距 2.875 m。
//   ⚠ 舵角刻度仍未同實車 app 對數（TeslaSerial.h:267 登記），球先按 1°/tic 落；
//     訊號衛生閘複用 FSD_STEER_CEIL_DEG（360°），唔另砌第二個上限。
// ============================================================================
#define GM_BOX_SIZE        72     // 靶心盒（靜態面全部喺 draw cb 一次畫完）
#define GM_BOX_DX          (-101) // @CENTER x 偏移
#define GM_BOX_DY          119    // @CENTER y 偏移
#define GM_DOT_SIZE        8      // 動態點（唯一會逐幀郁嘅物件）
#define GM_RING_PX         28     // 1.0 G ↔ 28 px（28+4=32 < 36 ⇒ 點永遠唔出圈）
#define GM_STEER_RATIO     10.3f  // 方向盤齒比
#define GM_WHEELBASE_M     2.875f // 軸距（Model 3/Y）
#define GM_LON_HALF_MS     400.0f // 縱向跟隨器半衰期（積分器效應：衝量退得慢）
#define GM_LAT_HALF_MS     250.0f // 橫向跟隨器半衰期（連續量，跟手為先）
#define GM_SAMPLE_HOLD_MS  400u   // 一次 Δv 樣本嘅新鮮期，過咗 target 歸零
#define GM_MIN_DT_MS       50u    // Δt 下限：低於呢度算唔到導數（10 Hz 枱架＝100 ms）
#define GM_MAX_DT_MS       500u   // Δt 上限：隔太耐嘅兩格唔准當「急加速」

// ============================================================================
// 全屏失效來源計數（取證用；成本＝每次觸發一次自增，無分支無 I/O）
// ----------------------------------------------------------------------------
// 為什麼需要：`[FLUSH_STAT]` 只能告訴我們「這一秒推了幾次全螢幕」，答不了
//   「是誰讓整屏變髒」。已知的逐幀寫入全部係先讀回先寫；剩低嘅
//   全屏失效必須**先歸因再優化**（未取證就先改，會改錯方向）。
// 計數點＝「會讓 466x466 物件整體失效」的那幾條路徑，呼叫端自己 +1：
//   BG    : s_bg_layer 的底色／漸變套用（已有 200 ms 節流）
//   SHOW  : navi_show() 真的清掉 HIDDEN、且該物件本身是滿屏尺寸
//   FLASH : R 檔邊框急閃翻色（466x466 物件）
//   ARCOPA: 指示弧 arc_opa 變更（門弧／AP／BSM 皆 466x466）
// 由 main.cpp 的 [FLUSH_STAT] 每秒印出並清零（src=bgN,showN,flashN,arcN）。
// ============================================================================
enum NaviFullInvSrc {
    NAVI_FULLINV_BG = 0,
    NAVI_FULLINV_SHOW,
    NAVI_FULLINV_FLASH,
    NAVI_FULLINV_ARCOPA,
    NAVI_FULLINV_N
};
extern uint32_t g_navi_fullinv[NAVI_FULLINV_N];

// ============================================================================
// 逐物件「渲染畫素」分析器（只在量測 env 編譯：-DHUD_DRAW_STATS=1）
// ---------------------------------------------------------------------------
// 為什麼需要：`[FLUSH_STAT]` 話「渲染佔大頭」＋全屏失效歸因完，都答不了
//   「**呢啲畫素係邊啲物件畫出嚟**」。LVGL 每刷新一次髒矩形，就會把**所有相交物件**
//   依 z 序重畫一遍（裁剪到髒矩形）——所以真正要減的是「物件數 × 相交面積」，
//   而這個只能逐物件量。
// 做法：給每個頂層物件掛 `LV_EVENT_DRAW_MAIN`（`lv_refr.c:148` 送這個事件時
//   param 直接就是 `lv_draw_ctx_t*`），在回呼裡累加 `clip_area` 的面積。
//   ⇒ 印出來的就是「這個物件這一秒被真的畫了多少畫素」，與 [FLUSH_STAT] 嘅
//     px_sum 同源可對照。
// 代價：只在量測 env 存在；交付版 `#if` 關掉後不進映像。
// ============================================================================
#if HUD_DRAW_STATS
void naviui_attach_draw_stats();                 // 於 NaviUI::init() 之後呼叫一次
void naviui_draw_stats_tick(uint32_t now_ms);    // TaskDisplay 每幀呼叫（內部每秒印一行）
#endif

// ============================================================================
// §106 充電環直寫推送 API（理由見上 CHARGE_RING 段）
// ----------------------------------------------------------------------------
// main.cpp 於 display＋NaviUI init 完成、且確證「全屏雙緩衝＋full_refresh」後
// attach 一次；未 attach（或 PSRAM 攞唔起）⇒ 充電環自動退回 canvas 弄污路徑。
//   fb()       = 而家**推上屏**嗰塊 466×466 draw buffer（= 面板所見，行距 466）；
//   push_rect()= 把 fb 嘅 [x0..x1]×[y0..y1] 一筆推上面板。§106 用家指令：推
//     **變化咗嘅像素**（20° 帶每幀聯集 bbox ≤~100px），唔准由上推到落。
//     行距 466 ≠ rect 寬 ⇒ 行內連續、逐行 writePixels（§99 形態 B）。
// ============================================================================
struct NaviUIRingDirect {
    uint16_t* (*fb)(void);
    void (*push_rect)(int x0, int y0, int x1, int y1);
};
void naviui_attach_ring_direct(const NaviUIRingDirect* api);
// §106b 撕裂修補：main.cpp 喺**整屏推送之前**呼叫，把 s_ring_buf（環嘅真相源）
//   複寫入呢幀 draw buffer 嘅環像素 ⇒ 推上屏嘅幀永遠帶住環嘅最新位置，唔會
//   用幾百 ms 前嘅舊環位扯走而家嘅帶（用家相片所見嘅黑凹口／撕裂）。
//   充電版面唔喺屏（canvas 連父盒唔可見）⇒ 回 false，唔准塗改別嘅版面。
bool naviui_ring_composite(uint16_t* buf);
// §107：區間版 composite。buf 係「行距 466、起點 (0, y_first)」嘅切片（mf 局部刷新
//   模式下，rounder 已把每個髒區鎖成全寬 ⇒ 區 buffer 天然係全屏布局嘅一段行）。
//   只複寫 [y_first, y_last] 內嘅環像素 ⇒ 抄陰影之前環內容唔會俾冇環嘅背景抹走。
bool naviui_ring_composite_rows(uint16_t* buf, int y_first, int y_last);
// §106c A/B 探針（`~RG=0/1`，main.cpp 實裝）：關掉 60Hz rect 直寫推送，
//   環改由整屏 composite 更新（~2 fps，內容照舊啱）⇒ 用家目測區分
//   「rect 推送同面板掃描赛跑」定「帶嘅像素內容本身錯」。临时，commit 前刪。
void hudRingPushSetEnabled(bool on);
// §106f 掃描線閘 A/B（`~SL=0/1`，main.cpp 實裝）：ON⇒rect 推送前等 CO5300 0x45
//   掃描行离开 rect Y 區先開寫窗（封頂 34 ms 強推）；OFF⇒唔讀直接推（§106e 行為）。
void hudRingScanGateSetEnabled(bool on);
// §106f 幀格式掃描（`~SLF=<hdrcmd hex>,<addrmode 0..3>,<dummy bits>`）：即時改
//   CO5300 0x45 讀幀組合並 rearm（dead/計數清零），免逐組合重燒。临时，定案後刪。
void hudRingScanGateSetFraming(uint8_t cmd, uint8_t addrmode, uint8_t dummy, uint8_t dcs);
// §106g 全幀漸進推送 A/B（`~RG=2`，main.cpp 實裝）：rect push 改推整屏一筆
//   （行-major、WRMC 自增，同 LVGL 整屏 flush 同路）；~RG=1 返 bbox 模式。
void hudRingPushSetFullframe(bool on);
// §106h 推送模式總入口（`~RG=0..3`）：0 off／1 bbox／2 全幀漸進／3 全寬 Y-band
//   （X 鎖 0..465、只裁變動 Y 區 ⇒ 內存段直接推、免 staging，預算 5–7 ms/幀）。
void hudRingPushSetMode(uint8_t m);
// 充電環而家係咪真係郁緊（彗星帶掃緊）⇒ main.cpp 用嚟豁免 60 fps 檔。
bool naviui_charge_ring_animating();
// 量測面（HUD_DEBUG_UI）：本窗口直寫推送次數／單次最大推送**邊長**（喂 [UI] rg=）。
//   §106b 第三輸出＝composite 執行次數（臨時探針，commit 前連同參數一齊刪）。
void naviui_ring_stat(uint32_t* push_n, uint32_t* push_rows_max,
                      uint32_t* comp_n = nullptr);

// ============================================================================
// 車速顯示延遲計數器（量測面，只在 HUD_DEBUG_UI=1 存在）
// ----------------------------------------------------------------------------
// `[UI]` 行印嘅 `speed=` 係**原始資料**，睇唔到畫面實際跳去幾個數 ⇒ 「慢半秒」呢類
// 回報只能靠肉眼。呢幾支函式把「目標變咗 → 顯示追返齊」量成 ms，由 `[UI]` 行帶出，
// 主機端注入測試先至做到 15 km/h 上下嘅對照。出廠版不進映像。
// ============================================================================
#if HUD_DEBUG_UI
void naviui_speed_lag_sample_75i(int target, int shown, uint32_t now_ms, uint32_t data_ms);
void naviui_speed_lag_tick_75i(uint32_t now_ms);       // NaviUI::update() 開頭呼叫（量幀距）
// `lag`／`p` 都推算唔到「幾時真係上屏」⇒ 直接量 `q`（抵達→推完上屏）。
//   mark 喺數字 label 寫入時 call；pixel 喺 flush 尾區完成時 call。
void naviui_speed_lag_mark_75i(uint32_t arrival_ms);
void naviui_speed_lag_pixel_75i(uint32_t now_ms);
void naviui_speed_lag_read_75i(uint32_t now_ms, uint32_t* max_ms, uint32_t* avg_ms,
                               uint16_t* n, uint16_t* trail, uint32_t* open_ms,
                               uint32_t* cad_ms, uint32_t* fsd_opa, uint32_t* tick_ms,
                               uint32_t* pix_ms, uint16_t* pix_n);
// 光毯繪製成本直測：`fsd_carpet_draw_cb` 逐組累加，main.cpp 2 s 窗口讀出＋清零。
//   add 只喺 NaviUI.cpp 內部用，read 俾 main.cpp 印 `[FSD86]`。
//   `arr_ms`＝尾部方向箭嘴（4 條 line）——箭嘴成本要同「邊線／段數」分開計，
//   先至答得到「加咗箭嘴會唔會更卡」。
void naviui_fsd_draw_read_86(uint32_t* cb_n, uint32_t* quad_ms, uint32_t* edge_ms,
                             uint32_t* ctr_ms, uint32_t* rul_ms, uint32_t* arr_ms,
                             uint32_t* clip_kpx);
// §99-B 取數：光毯几何外接矩形嘅「2 s 窗口聯集」（讀出後清零）。
//   `bb=` 係最後一幀、`bbw=` 係窗口內最壞；收細 canvas 按 `bbw=`，唔准按一幀。
void naviui_fsd_geom_bbox_win_read(int16_t* x1, int16_t* y1, int16_t* x2, int16_t* y2);
// §128b 幀預算閘取數（枱架實證後改口徑）：回 **本 2 s 窗內降檔幀數**（唔係 instant 旗標——
//   舊版印「印行嗰一刻」⇒ 三條場景全部假死 gov=0）；`gap_ms`=窗口最壞 update 間距、
//   `blocked`=窗口內被降檔壓住嘅低優先級幾何寫入數。三者讀後清零。
//   `[UI]` 行格式：`gov=<降檔幀>/<壓住寫入數> gap=<ms>`。
uint32_t naviui_gov_stat_128(uint32_t* gap_ms, uint32_t* blocked);
#endif

// §99-B：目前光毯幾何外接矩形（含 6 px 餘裕、已 clamp 到 0..465）。
//   無條件可用：呢个数之後直接決定 canvas buffer 尺寸（466×466 → 實際幾何）。
//   x2 < x1 ⇒ 幾何尚未重算過（例如光毯未上屏），唔准當零面積。
//   只准喺 TaskDisplay（渲染執行緒）讀；寫入喺 updateFsdGeometry。
void naviui_fsd_geom_bbox(int16_t* x1, int16_t* y1, int16_t* x2, int16_t* y2);
// ============================================================================
// §95 哨兵告警：全屏閃動三次（視覺就緒／觸發閘待定案）
// ----------------------------------------------------------------------------
// 狀態：raw76 `sentryModeState`（3u@bit104）已提取到 `TeslaCarStatus.sentryModeState`
//   ＋1 Hz `[RAW76] sentry=` 取證行，但**冇接渲染**——已證得嘅只有
//   0=關閉／行車中、1=武裝待命（Armed/Standby）；「被觸發／警報」係邊一格**未實證**。
//   用家决定：先收實車 log 分清楚兩格語義，先准把閃動接到訊號閘。
// 所以呢兩個入口現階段只俾枱架／注入測試用（`~SENT`），效果＝全屏紅閃 3 下
//   （§128 起：150ms 亮／150ms 暗**最小保持**，全程 ≥900ms——每拍錨喺實際成幀，
//    慢幀下告警拖長但三下都睇到；舊版 wall-clock 取模喺 143–300 ms 幀距下會漏閃。
//    lv_layer_top 覆蓋層，寫 opa 只喺相位翻轉嗰下）。
// 跨核：`request()` 只置旗標，實際改物件喺 TaskDisplay 嘅 `NaviUI::update()` 內。
// ============================================================================
void naviui_sentry_flash_request();
bool naviui_sentry_flash_active();

class NaviUI {
public:
    void init();
    void update(const TeslaCarStatus& car);
};

extern NaviUI g_NaviUI;

// ============================================================================
// 撕裂「移動縫」光學探針（由 `~SEAM` 指令啟動，實作喺 src/main.cpp）
// ----------------------------------------------------------------------------
// 為什麼需要：`full_refresh=1` 已經把「軟件套接」結構性消除（枱架計數器可判），
//   但「一筆全屏推送（實測 95–102 ms）喺寫 GRAM 途中俾面板掃描 cross 過」呢種
//   縫**軟件判唔到**（本板無 TE 指令／無 TE 腳位／QSPI 無讀原語）。
//   只剩光學一條路；而行車 UI 大半係靜態黑底，真係有縫都可能睇唔漏 ⇒ 判詞
//   敏感度不足。探針把測試變成「一条高對比亮線由上掃落」：正常應該見到**一條**；
//   只要寫入途中有掃描，亮線會**斷成兩條**（新舊兩份畫面各一條），冇可能睇唔到。
// 為什麼用掃描線而唔用全屏黑白交替：後者雖然最敏感，但 6–10 Hz 全螢幕閃爍有
//   光敏感癲癇風險，違反本專案「安全紅線優先」；掃描線係靜態亮度、無閃爍。
// 為什麼佢測到嘅就係目標路徑：`full_refresh=1` 之下任何失效都升格成整屏推送
//   ⇒ 探針每幀都行緊「一筆 217,156 畫素」呢條路，同實車畫面同一條路徑。
// 安全：只有 P 檔且車速 0 時允許；一旦非 P／有車速即**即時自動退出**；到時
//   自動收工（預設 20 s，最長 60 s）。
// @param dur_ms 0 = 用預設時長；1..60000 會被鉗位。
// @return true = 探針已啟動（畫面會見到由上掃落嘅白色亮線）。
bool hudSeamProbeStart(uint32_t dur_ms);
void hudSeamProbeStop(const char* why);   // 冪等：未啟動時啥都不做
bool hudSeamProbeActive();

// ============================================================================
// §96 落車告別圖（實作喺 src/main.cpp，由熄屏政策喺「動作」呢一步接駁）
// ----------------------------------------------------------------------------
// 規格：熄屏嘅**決定**（四條證據＋raw76 `displayOn` 閘）一字冇改；只係將「落
//   0x51=0 ＋ 0x28」延後 `HUD_FAREWELL_MS`（5 秒），期間喺 top layer 擺一張
//   純黑底 ＋ `lv_bg_farewell`（§101③ 放大：365×446，擺位 (50,9)＝縮後畫布 596×596
//   嘅 crop 起點 (116,130)；舊版 281×344 擺 (93,104)）。
// 方向性：只准**延後**熄屏。期間出現任何喚醒證據（`screen_off` 變 false：開門／
//   封包先返／檔位郁／§95 哨兵閃動）⇒ `hudFarewellStop()` 即刻取消、交返正式 UI。
// 安全：佢只喺「已经判定要熄屏」之後出現，而熄屏本身有「行車中永不熄屏」紅線
//   ⇒ 行車中結構上睇唔到告別圖。一次「亮→熄」只 show 一次（武裝旗），完結後
//   照原路徑熄屏 ⇒ 唔會循環重show 把面板永久拖喺亮（AMOLED 烙印＋耗電）。
// ============================================================================
void hudFarewellStart(uint32_t now_ms);   // 冪等：已喺階段中唔會重置倒數
void hudFarewellStop(const char* why);    // 冪等：未武装時啥都不做
bool hudFarewellActive();
void hudFarewellPreview();                // `~BYE`：台架預覽 5 秒，唔改熄屏判定

