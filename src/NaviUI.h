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
// §101⑤：打燈後先琥珀、呢段窗口過完先轉綠常亮（取消閃動）。
//  窗口以「會話邊沿」計時（turnLevel 由 0 變非 0 嗰一刻），唔係閃爍邊沿 ⇒
//  雙閃之下亦唔會每拍重新計時。400 ms ≈ 原厂方向燈一拍嘅一半，夠睇清又唔拖慢。
#define TURN_AMBER_MS        400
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
#define CHARGE_RING_W        (hudCfg().ring_w)              // 預設 6（18→16→14→10→8→6）
#define CHARGE_RING_R_IN     ((int)hudCfg().ring_r_out - (int)hudCfg().ring_w)  // 內緣 = R_OUT − W（預設 226）
#define CHARGE_RING_ROT     270   // 0% 起點 = 12 點鐘（順時針掃到 SOC%）
#define CHARGE_RING_R_OUT   ((int)hudCfg().ring_r_out)      // 墨跡外緣（預設 232 = 屏半徑）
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
// P 檔版面 ＋ 背景車身圖
// ----------------------------------------------------------------------------
// §113→§115 · P 檔背景車身圖＝側視 neon Model Y（assets/neon_car_v3.png，
//   原 2048×1152 黑底 16:9 ⇒ 縮 465×262 原樣焗 TRUE_COLOR，綠光地面帶屬畫面一部分）。
//   車身墨帶喺畫布 y76..239 ⇒ 擺 (0,90) 還原返 §113 時嘅車身視覺位（166..304）。
//   .rodata = 243,660 B（舊 374×138 版 103,224 B；由 465×262 無純黑邊可削）。
// · 版面中軸（充電＝P 檔共用介面）：
//   時鐘（ms_28）→ SOC＋%（uni_80＋ms_28）→ 車身 → 續航（ms_48）→ 狀態（ms_16）
// ----------------------------------------------------------------------------
#define BG_CAR_X            0    // §115 16:9 畫布 465×262 滿闊，唔使橫向補償
#define BG_CAR_Y            90
// §114 溫度膠囊（藍=車內／橙=車外）：88×26（§125 用家「溫度顯示加長」：72→88，
//   icon→text 縫 5→21 px；中心距 96 保持舊 8 px 中縫 ⇒ 槽位 x 隨之外扩 8 px/邊）
// §116④c 槽位口徑（用家確認）：
//   · P 檔 → TEMP_PILL_Y_P：**常駐**（泊車／充電中都顯示）。真空槽實量：車身圖
//     §115 畫布 y90..351 嘅**墨跡**只到 304（車身＋地面光帶），下面到續航行
//     ms48 墨跡頂 346 之間係純黑 ⇒ 膠囊 y312..338，兩邊各 ~8px 縫；
//     同時修掉 §114 bug（舊閘只喺「充電中」收膠囊，P 未充電時佢哋坐 y60..86
//     直接壓住時鐘 ms28 墨跡 44..77）。
//   · D／R 檔 → TEMP_PILL_Y_TOP：維持頂槽（y60..86），但 D 檔 AP 頂帶
//     （466×140 @TOP_MID）active 時收埋（§116④d）。
#define TEMP_PILL_W         88    // §125（舊 72）：加長膠囊，圖標＋數碼之間留 ~21 px 縫
#define TEMP_PILL_H         26
#define TEMP_PILL_X_OFF     48    // §125（舊 ∓40）：W=88 先至保持中縫 8 px（左 141..229／右 237..325）
#define TEMP_PILL_Y_TOP     (-160)  // @CENTER 偏移：盒 60..85
#define TEMP_PILL_Y_P       92      // @CENTER 偏移：盒 312..337
#define CHG_Y_CLOCK         44    // 時鐘行（ms_28），同 SOC 帶留縫
#define CHG_Y_SOC           92
// §139 用家「公里數同餘下充電時間兩行互換」⇒ 兩個槽位值對調，常數名照語義：
//   CHG_Y_RANGE（續航行 ms_48）而家喺 382（§141 再上移 20）；CHG_Y_STATUS（狀態字 ms_16）喺 346。
#define CHG_Y_RANGE         382   // §139：346→402；§141 用家「P 擋公里數向上 20px」：402→382（ms_48 墨跡 382..434；極值角 r=√(65²+201²)≈211 <233 ✓，同狀態行 366 留 16 px 縫）
#define CHG_Y_STATUS        346   // §139：402→346（ms_16 墨跡 ~346..366，帶內寬綽；kW 照併本行 §111③）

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
// §S5 媒體面（功能一：AMS Now Playing ⇒ P 檔黑膠＋D/N 音樂膠囊）
// ----------------------------------------------------------------------------
// ⚠ 呢節全部只喺 `HUD_NAV_ANCS=1` 編譯（數據源唯一係 `naviAmsLast()`）；出廠
//   env 一個 bit 冇改。
//
// 【D/N 膠囊】170×22 @ BOTTOM_MID(+30, −88) ⇒ 盒 x178..348／y356..377。
//   拍板時嘅 224×22 @ (0,−88)（x121..345）**同 §S3 G 值球（x96..168／y316..387）
//   重疊 47×22**——嗰份座標寫喺「G 球 54×54 側翼」方案仲存活嘅時候，用家③拍板
//   改 C 位之後冇人重量過。呢度揀「縮膠囊、唔郁球」：球係用家為行車動態而設、
//   膠囊係 5 s 自動收起嘅次要資訊，代價由後者付。
//   帶表（本檔 :3046 能耗條段實量）：344..372 下排胎壓膠囊／361..377 能耗條死位／
//   378..422 檔位徽章（x209..256）⇒ 膠囊 y356..377 企能耗條死位、下緣距徽章 1 px。
//   圓幕校驗：右下角 (348−233, 377−233)＝(115,144) r≈184 <213 ✓。
//   ⚠ 同 RL/RR 胎壓膠囊（x77..159／x307..389）嘅 x307..348 一段屬**已知共存**：
//     胎壓膠囊只喺自檢窗（入 D 頭 5 s）或異常先上屏，警告贏 ⇒ 閘門照收膠囊。
//   5 s 收起口徑（拍板④「全收起」）：內容變號（切歌／播放狀態轉）先重新露面，
//     倒數完即 HIDDEN；唔做「縮短定濃縮」。224>128 ⇒ 本物件永遠唔准接 lv_anim。
//
// 【P 黑膠】盤 136×136 @ CENTER(0, +2) ⇒ 盒 x165..301／y167..303，正正坐喺
//   §115 車身剪影墨帶（y166..304）⇒「播歌就換走車圖」係同區互斥，唔係加新位置。
//   圓幕校驗：盒角 (±68, 2±68) ⇒ 最遠 r＝√(68²+70²)≈98 <213 ✓（離屏緣好遠）；
//   盤底兩行文字（闊 200 ⇒ x133..333）最遠角＝√(100²+108²)≈147 ✓。
//   文字**冇放盤心**：拍板稿寫「中央 r=26 圓標（歌名 16px＋歌手 12px）」——r=26 ⇒
//   闊 52 px，16 px 中文只放得落 3 字，歌名無意義。改成**盤心純裝飾圓標＋文字落盤底**：
//     歌名 montserrat_16 @ CENTER(0, 82) ⇒ 墨 306..324；歌手 12 @ (0, 101) ⇒ 327..341；
//     上唔頂盤緣 303、下唔頂狀態行 346（5 px 縫）；兩條闊 200 px、long mode `LONG_DOT`。
//   ⚠ 呢係對拍板稿嘅**公開偏離**，用家如唔 acceptance，唯一合法改法係把歌名縮到
//     3–4 字（唔准靠 lv_anim 滾字：逐幀 set_text 係 §143 明令嘅堆配置路徑）。
//   進度：lv_arc 130×130、筆畫帶 [59,65]、INDICATOR 按 elapsed/duration 掃角；
//     唱針點 8×8 食同一個角度行喺 r=62。兩者 1 Hz 且**整數像素／整度有變先寫**
//     （iOS 本身就係 1 s 推一次 Progress；冇推 ⇒ 一個 bit 都冇寫）。
//     ⚠ 整盤唔准旋轉（136>128 ⇒ 過唔到 hudAnimAdmit，而逐幀轉又係整區重繪）。
// ============================================================================
#define MEDIA_PILL_W         170
#define MEDIA_PILL_H         22
#define MEDIA_PILL_DX        30
#define MEDIA_PILL_DY        (-88)
#define MEDIA_PILL_TEXT_W    154   // 170 − 兩側 pad 8
#define MEDIA_PILL_HOLD_MS   5000u // 拍板④：5 s 後全收起
#define MEDIA_PILL_PAD       8

#define VINYL_BOX_SIZE       136   // 盤盒（draw cb 一次畫完碟面＋溝紋＋圓標）
// 盤盒「本地圓心」：`vinyl_draw_cb` 用 `a.x1 + lv_area_get_width/2` ⇒ 136/2 = **68**；
//   `lv_arc.c:777-790 get_center()` 同樣係 `coords.x1 + (130/2)`，而弧置中後 x1 = 盒內 +3
//   ⇒ 3 + 65 = **68**。兩條路徑必須落在同一個點，唱針先至永遠喺弧頭上（舊寫法食 67
//   ⇒ 針同弧中心線差 1 px，枱架睇到係「針冇插喺弧嗰度」）。
#define VINYL_DISC_C         (VINYL_BOX_SIZE / 2)
#define VINYL_DY             2     // @CENTER：盤心 (233,235)
#define VINYL_ARC_SIZE       130   // 進度弧（筆畫帶 [59,65]，喺盤盒之內）
#define VINYL_ARC_W          6
#define VINYL_ROT_DEG        270   // 0% 起點 = 12 點鐘（同充電環 CHARGE_RING_ROT 一個口徑）
#define VINYL_NEEDLE_R       62    // 唱針點軌道半徑（弧筆畫中心線）
#define VINYL_DOT_SIZE       8
#define VINYL_TEXT_W         200
#define VINYL_TITLE_DY       82    // lv_font_cjk_16（行高 19）⇒ label 盒 y305..323
#define VINYL_ARTIST_DY      101   // lv_font_cjk_12（行高 15）⇒ label 盒 y326..340

// ============================================================================
// §S6 車主簡報卡（功能三：上車自動報天氣／行程）
// ----------------------------------------------------------------------------
// 來源＝iOS 捷徑合成 `[HUD] <天氣> | <行程>` 通知，經 ANCS Data Source 解析後寫
//   `naviAncsBrief()` mailbox ⇒ UI 只讀（冇 queue、冇新任務）。
// · **P 檔 280×72 圓心帶，12 s 自動收起**（拍板稿）：
//     盒 @CENTER(0, 2) ⇒ x93..372／y199..270（同 §115 車身剪影帶完全同區 ⇒ 簡報
//     係「蓋住車圖嘅一張卡」，唔係第三個位置）。極端角 (139, 37) r≈144 <213 ✓。
//     行序：天氣 lv_font_cjk_16（行高 19）喺卡內 y10..28、行程同級別喺 y36..54，
//     行闊 256（280 − 兩側 12）⇒ 山 12 px 條 x105..361，角 r≈√(128²+33²)≈132 ✓；
//     得返一行時照置中：喺有嗰行先清 HIDDEN，位置唔靠「得邊行」改座標。
//     ⚠ 280>128 ⇒ 唔准 lv_anim（紅線 2）；12 s 後整卡 HIDDEN，唔准留「淡出半成品」。
// · **D／N 借 §S5 膠囊位單行**（170×22 @ BOTTOM_MID(+30,−88)）：
//     同帶唔准有兩行字 ⇒ 邊個贏要寫死：**簡報 > 黑膠/膠囊 > 車圖**（拍板口徑）。
//     一行內含「天氣 · 行程」（BRIEF_JOIN 分隔），12 s 一樣收起。
//     ⚠ 冇自砌第二個帶：佢食嘅係 §S5 量過嘅同一格，座標只有一份真相。
// · 計時口徑：倒數由 `naviAncsBriefUpdateMs()`（Core 0 寫嘅 millis）起算，UI 只讀；
//   跨任務讀單個 uint32 係原子（同 ANCS 取證欄位同一個口徑）。
// · 優先序落到實碼：簡報在屏 ⇒ 膠囊唔准露面、黑膠唔准露面（見 update 段
//   `brief_on` 入閘），收起之後自動還返。
// ============================================================================
#define BRIEF_CARD_W        280   // P 檔卡闊（x93..372）
#define BRIEF_CARD_H        72    // 盒 y199..270
#define BRIEF_CARD_DY       2     // @CENTER y 偏移
#define BRIEF_TEXT_W        256   // 280 − 兩側 12
#define BRIEF_LINE1_Y       10    // 卡內本地 y（天氣行，lv_font_cjk_16 行高 19 ⇒ label 盒 10..28）
#define BRIEF_LINE2_Y       36    // 卡內本地 y（行程行，同上 ⇒ label 盒 36..54）
#define BRIEF_HOLD_MS       12000u
#define BRIEF_JOIN          " · " // D/N 單行時嘅段分隔（ASCII，唔使 CJK 字庫）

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

