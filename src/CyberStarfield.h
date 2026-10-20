// ============================================================================
//  CyberStarfield.h — D 檔背景「賽博空間粒子流」（編譯期閘：HUD_CYBERSTAR）
//  ----------------------------------------------------------------------------
//  定位：全屏背景粒子流，車速驅動**場的流速**、總線真值 G（raw76
//    accelLongitudinal/accelLateral，§149 起唔再由 Δv／舵角推算）驅動**丝長／色調／
//    剪切**。純整數，冇浮點、冇三角函數、冇 sqrt。
//
//  §158 幾何改口徑（用家實機判詞＋兩張參考圖像素級測量）：
//   · 判詞：「在螢幕上看，粒子流幾乎冇『由中心向外加速爆射穿梭』嘅流動感，反而好似
//     一張**固定嘅放射狀圖案**跟著消失點做整體平移」；
//   · 鏡像實測（host，44 粒池、30 幀均值）：現行徑向模型 corr(丝長, 距中心半徑) =
//     **+0.92**（丝長∝半徑 ⇒ 構造上就係一張放射圖案），而用家俾嘅參考圖量落嚟
//     corr = **+0.09**、全部丝條偏垂直 **2.4°** ⇒ 參考目標根本唔係透視徑向場，而係
//     **平行剪切場**（穿梭感嚟自「成排长丝掃過屏幕」，唔係「由中心爆出去」）；
//   · 第三條根（兩邊都冇講到、鏡像先捉到）：舊 `CS_STREAK_V_SHIFT` 條**速度加性底**
//     令 0 G 都已經拉丝（實測巡航 len p50 = 22 px）⇒ 屏上永遠係嗰舊放射图案，
//     「油門→拉丝」根本無從分辨。參考圖 0 G 係**純圓點**。
//   ⇒ 本版：① 刪透視投影（z／焦距／反推出生半徑成條路徑）；② 流速只食車速（+G 加流）、
//     **丝長只食 |G|**（0 G ⇒ 圓點）；③ 彎道用整數**剪切**取代消失點偏移 ⇒ 「剛體
//     平移」呢條賬構造上消失（成個場本身就係平移，冇第二幾何俾佢跟住郁）。
//   ⚠ 未收口（要枱架目測，唔准當已證）：`CS_HOT_ON_POS_G`（加速食唔食熱表）、
//     `CS_FLOW_K_Q8`／`CS_LEN_K1/K2`（流速／丝長刻度）、剪切符號 `CS_LAT_SIGN`。
//
//  ⚠ 點解唔行 LVGL 物件路（呢個係本倉用實證換嚟嘅結論，唔係風格偏好）：
//   · 每粒粒子一個 lv_obj ⇒ 撐爆物件樹＋排版（用家鐵律 1）；
//   · 就算只用「一粒全屏物件＋DRAW_MAIN 回調」，每幀 invalidate 全屏層 ⇒
//     LVGL 每幀重組＋full_refresh 推送 ⇒ 本板實測呢條路係 ~116 ms/幀
//     （§106／§122 充電環舊弄污路徑就係死喺呢度，先至改做 fb 直寫）；
//   · 60 fps 前景（車速／檔位／光毯／轉向）嘅前提係「粒子只寫進已被推送嘅
//     draw buffer，唔參與 LVGL 排版」。⇒ 本模組採**複寫路徑**：同
//     naviui_ring_composite_rows（§106b／§107）食同一個「行距 466 切片」口徑，
//     由 main.cpp 嘅 flush 掛鉤餵 buffer；閒置幀由 present() 用同一對
//     fb()/push_rect()（§106 環直寫 API，hudRingFb/hudRingPushRect）自主補推。
//
//  ⚠ 前景安全雙閘＋自擦除（誰先誰後都有意義，全部都要守）：
//   ① 環帶外沿：投影後 r² > 226² 嘅像素**唔寫**（§158 起中央禁區 CS_R_IN 歸零——
//     平行場冇輻射中心，「防中心過曝」呢條存在理由一齊消失，參考圖 r<60 係有點嘅）；
//     閱讀區保護全部交俾②；
//   ② 黑像素才寫：目標像素非 0x0000 ⇒ 跳過。AMOLED 背景恆黑，前景任何墨
//     （數字／弧／環軌跡／光毯）落筆後一定非黑 ⇒ 呢條先係「粒子永遠喺最底」
//     嘅真正載體；佢係**讀取＋條件寫入**，唔係 alpha 混合（鐵律 4）。
//   ③ §152 self-erase：shadow 係**持久鏡像**（hudRingFb＝s_panelShadow，LVGL 只重繪
//     髒區）⇒ 舊星像素唔會有人清，而②又令新星畫唔過舊星頭上＝條碼堆積根因。
//     每幀繪製前先把「上幀實際寫入嘅一筆」逐像素擦回 0（條件 *px==上幀色，精確
//     匹配）；present() 推送帶＝「待擦 ∪ 待畫」聯集；退 D 檔（level→0）照推一次
//     把殘影擦清。②③合體先至係完整閉環：②保前景，③保自己唔留痕。
//     ⚠ §156 嗰條紀律照守並升級：擦除所需嘅**一切**（頭位／線長／線寬／色階／表號／
//       剪切）全部要存入憑證，唔准喺擦除嗰幀重算。尤其剪切 `pshear` 必存**逐粒**值
//       而唔准食全域變數——updateTelemetry 與 composite/present 嘅呼叫次數配對唔係
//       本模組可以假設嘅事，全域值一旦跨幀，擦除就會擦錯列 ⇒ 斜线永遠留渣。
//
//  ⚠ 推送治理（本板紅線，§106g 實證）：一切直寫推送 X 必須 0..465 全寬，
//     只准 Y 收窄。present() 就係咁做（帶高＝本幀可見粒子 y 聯集）。
//     §158 加粗一律只向 **X**（線寬 2..4 px 同行生長）⇒ 帶聯集／containment 一字唔改，
//     構造上多唔到一行推送。
//
//  ⚠ 未收口（上板先至答得到，唔准當已證）：
//   · 總線 G 刻度／符號：÷30≈G 係 2026-10-10 一日實車單樣本，accelLateral 正負方向
//     未對過駕駛員視角 ⇒ CS_LAT_SIGN 只做符號 A/B 旋鈕；
//   · 全帶推送嘅行數成本：場鋪滿 ⇒ 聯集行數接近全屏 466（推送 ~28 ms，§131 模型
//     0.06 ms/行）。§155 起呢筆賬板上可直讀：[CS] 行 `sf= ext= rows= px=` ⇒
//     rows×0.06 ms 就係本模組嘅推送賬、px/s ÷ 幀率＝每幀光柵嘗試粒數；
//     若拖累前景，落刀次序照倉內口徑：CS_PUSH_MIN_MS 降頻 → CS_MAX_PARTICLES 減粒 →
//     先量 [FRAMESTAT]/[FLUSH_STAT] 再改，唔准憑目測拍板。
//   · 本批（§158）**未量 render p50 A/B** ⇒ 只准講「光柵賬同推送賬嘅鏡像數」，
//     唔准講「冇代价」。
// ============================================================================
#ifndef CYBER_STARFIELD_H
#define CYBER_STARFIELD_H

#include <stdint.h>
#include "HudFeatures.h"

#if HUD_CYBERSTAR

// ---- 面板／環帶幾何（鐵律 2）----
#define CS_SCREEN      466
#define CS_C           233          // 圓心（0..465 制，同 main.cpp SCREEN_WIDTH 口徑）
#define CS_R_IN          0          // §158：20→0——平行場冇輻射中心 ⇒ 死區理由消失（見檔頭①）
#define CS_R_IN2      (0)           // 保留閘形（cs_in_band 一條判據，唔准開第二份）
#define CS_R_OUT       226          // 外沿閘：圓半徑 233 − 226 ＝ 7 px 保護帶（留低俾環／前景 edge 抗鋸齒）
#define CS_R_OUT2   (226 * 226)     // 51076

// ---- 場嘅幾何（§158：平行剪切場，冇 z、冇焦距、冇透視除法）----
//   每粒粒子只有三樣嘢：列 x（重生後恆定）、頭行 y（每幀 +flow·dt）、深度 dq。
//   深度一粒決定五件事，全部單調同向 ⇒ 「近嘢行得快、画得長、画得粗、画得亮、圆點画得大」
//   一次過成立，唔使五條旋鈕互相扯皮（參考圖逐粒長短 17..60 px、峰亮 73..248 嘅散布就係呢度嚟；
//   §158d 補返第五條，因為舊版 0 G 圓點嘅大細構造上同 dq 脫鈐）。
#define CS_MAX_PARTICLES 52         // §158：44→52。host 端口實測（整數逐字對抄 .cpp）on-panel/幀：
                                    //   巡航 35 粒、+1.35 G 38 粒 ⇒ 對齊參考圖 33 粒；
                                    //   DRAM 52×28 B＝1.46 KB（舊 44×48＝2.11 KB，**反而減**，
                                    //   因為唔再存世界座標；sizeof 由 .cpp static_assert 鎖死）
#define CS_DQ_MIN_Q8    128         // 最遠 0.5×（Q8）
#define CS_DQ_MAX_Q8    640         // 最近 2.5× ⇒ 跨度 5×，就係場嘅「深度感」本體
#define CS_RAIL         298         // 重生平面 = CS_R_OUT + CS_LEN_MAX（頭未入帶就唔畫，
                                    //   但尾已經可以落帶 ⇒ 帶閘自然裁切，唔准開第二判據）

// ---- 流速（只食車速；+G 加流。參考圖 111 km/h 都有 ~240 px/s 嘅「雨」，唔准凍成壁紙）----
#define CS_FLOW_BASE_Q8 10240       // 40 px/s 漂移（v=0 都郁：D 檔停紅燈都係活嘅場）
#define CS_FLOW_K_Q8     1760       // 斜率 6.875·(m/s)＋base ⇒ **實算** 111 km/h 252 px/s、
                                    //   160 km/h 346 px/s（同參考圖 240@111 同量級、略快）
#define CS_FLOW_G_SHIFT     9       // +G：flow += flow·g/512 ⇒ 1.35 G 再 ×1.68（581 px/s，穿梭感主載體）
#define CS_FLOW_MIN_Q8   5120       // 20 px/s 下限（−G 拖慢之後都要郁）

// ---- 丝長（只食 |G|；0 G ⇒ 圓點。§157 折線形狀原樣搬過嚟）----
//   ⚠ 速度**唔准**再入呢條數（舊 CS_STREAK_V_SHIFT 條加性底就係「放射图案永遠喺度」
//     嘅真兇）：速度已經通過流速決定「掃幾快」，丝長只負責「右腳踩幾深」。
//   host 端口實測（深度 1.0 時嘅 L＝[CS] sf=）：0.12 G→5 px、0.5 G→14 px、1.35 G→23 px；
//   再乘 dq（0.5..2.5×）⇒ 1.35 G 全場丝長 p50 29／p90 49／max 53 px，同參考圖
//   p50 27／p90 39／max 60 同量級；0 G 全場落返 dot ⇒ 35 粒 6 px 圓粒（參考圖 33 粒 5–6 px）。
#define CS_LEN_K1          46       // 低段斜率（g_q8 ≤ KNEE＝0.25 G，日常城市帶）
#define CS_LEN_KNEE_Q8     64       // 轉折點 0.25 G（raw +8 tic）；0 ⇒ 退回單段斜率
#define CS_LEN_K2          11       // 高段斜率（>0.25 G 收斂，唔准一踩就頂死）
#define CS_LEN_MAX         72       // 封頂 ⇒ 光柵步數有界（每粒 ≤72 列）＋ RAIL 定義
#define CS_DOT_LEN          2       // ln ≤ 呢格 ⇒ 畫圓點唔畫線（參考圖 0 G 全場圓點）

// ---- 逐粒形態（全部由 dq 單調推出，唔另開旋鈕）----
#define CS_LW_BASE          2       // 線寬 = 2 + dq>>8 ⇒ 2..4 px（參考實測 2.1..4.8）
#define CS_LI_BASE          5       // 頭部亮度級 = 5 + dq>>6 ⇒ 7..15（參考峰 73..248）
#define CS_DOT_CORE_BOOST   3       // 圓點核心抬級（2×2 核心 vs 4×4 盒）＝「亮核＋暈」
                                    //   ⚠ §158d：最遠帶（t=0）無盒無臂 ⇒ 構造上唔食呢條抬級，
                                    //   否则會「遠嘅細但最亮」，深度判詞直接反轉。
// §158d 圓點尺寸帶（用家判詞「快嘅大粒、慢嘅細粒，做到有遠近之分」）：0 G 巡航逐粒外接高
//   實測 `p50/p90/max = 6/6/6` ⇒ 舊版成場一樣大，遠近淨餘亮度。三帶一律**只食 dq**（同快／
//   長／粗／亮同一條來源，唔開第六條旋鈕）：t=0 核心 2×2／t=1 4×4 盒／t=2 4×4＋四支暗暈臂
//   （照舊）。口徑：near 帶几何一字唔改 ⇒ 唔係「把場縮細」，係「把遠嘅收返」；host 端口
//   實算巡航 ink 700→428 px/幀（−39%）、推送帶 441→438 行、五條退場路 residual 全 0。
#define CS_DOT_T1_Q8      256       // dq < 呢格 ⇒ 最遠帶（占 dq 跨度 128..640 嘅 1/4）
#define CS_DOT_T2_Q8      512       // dq ≥ 呢格 ⇒ 最近帶（跨 6 px，同 §158 原版一樣）

// ---- 彎道剪切（取代消失點偏移：整場斜切，零三角函數、零除法）----
//   shear_q8 = (g_lat·CS_TILT_K)>>8 嘅「每下行 1 px 橫移幾多 Q8 px」⇒ 線越長越斜。
//   實算（每 px 行橫移 shear/256；斜角＝atan(shear/256)，72 px 丝嘅橫移＝72·tanθ）：
//   LAT 0.05 G ⇒ 0.9°（橫移 1 px）、0.5 G ⇒ 10.0°（13 px）、1.0 G ⇒ 19.4°（25 px）、
//   ≥1.42 G ⇒ 鉗到 ±0.5 px/px＝26.6°（36 px）。
//   ⚠ 參考圖「偏垂直 2.4°」出自 160 km/h @ +1.35 G 嗰張截圖，而**本模型縱向 G 唔推斜度**
//     （只推丝長＋色）⇒ 嗰 2.4° 冇橫向 G 佐證：佢只能係「該幀另有 ~0.05 G 橫向」（本斜率
//     喺 0.05 G 畀 0.9° ⇒ 細 2.6×）或者「參考圖丝條本身唔嚴格垂直」，兩樣都未定 ⇒ 0.05 G
//     呢档唔准當已對齊，CS_TILT_K 留做枱架 A/B 旋鈕（大彎 1.0 G 已 19.4°、≥1.42 G 鉗死）。
#define CS_TILT_K          90
#define CS_TILT_MAX       128       // 鉗 ±0.5 px/px（≈27°）：唔准橫向 G 把場扳到橫躺
#define CS_LAT_SIGN      (+1)       // 未收口：枱架 A/B 只准郁呢粒

// ---- 色調（參考圖 +1.35 G 係紅／琥珀 ⇒ 同 §148「只有回收先紅」衝突，做掣唔做辯論）----
#define CS_HOT_MIN_Q8      32       // |G| ≥ 0.125 先切熱表（0 G 必須留返青點）
#define CS_HOT_ON_POS_G     1       // 1=加速都食熱表（照參考圖）；0=退回 §148 口徑

// ---- 物理口徑（§149：G 直接食 raw76 真·加速度總線欄位，唔再由 Δv／舵角推算）----
//   accelLongitudinal 8s@432／accelLateral 8s@440，刻度＝實車經驗 **÷30 ≈ G**
//   ⇒ g_q8 = raw·256/30 = raw·128/15。⚠ 刻度只有一日實車單樣本做據 ⇒ 枱架用
//   hud_simulator 兩粒 G-Force 滑桿跑 [CS] rl=/rr= 對帳；唔啱就只准郁
//   CS_ACCEL_NUM_Q8/CS_ACCEL_DEN 一pair，唔准加第二條來源。
#define CS_ACCEL_NUM_Q8 128           // raw·128/15 ≡ raw/30 G
#define CS_ACCEL_DEN    15
#define CS_G_CEIL_Q8       768      // ±3.0G 鉗位（訊號衛生；raw ±127 ⇒ 理論 ±4.2G）
#define CS_TAU_LON_MS      90       // §157：180→90（城市 0–60 緩速要 0.36 s 落定）
#define CS_TAU_LAT_MS      90       // 橫向同 τ ⇒ 入彎剪切唔准慢半拍
#define CS_BRAKE_HOLD_MS   500u     // 熱調保持窗（最後一次負 G 樣本之後）

// ---- §156 紀律照守：丝長同幀距**脫鈐**（尾唔食「上一幀位置」）----
//   ⇒ 枱架 10 Hz 同板 30 Hz 行同一條物理會畫出一樣長嘅丝，判詞先至對得齊。
//   ⚠ s_ext_ladder 保留做 [CS] ext= 取證，語義＝丝長桶 s_streak_f/CS_LEN_EXT_STEP；
//     前端/工具冇人 parse ext=（§156 grep 實證），改口徑安全；文書要跟（§10 紅線 8）。
#define CS_LEN_EXT_STEP    12       // [CS] ext= 取證桶寬（sf px /12 ⇒ 0..6）

// ---- 推送節流（鐵律：唔准拖累前景；量完先可以收緊）----
#define CS_PUSH_MIN_MS 33u          // 自主補推最小間隔 ≈ 30 Hz（閒置幀先至用佢）

// ---- 淡入/淡出（唔准 alpha 混合 ⇒ 用 LUT 上限逐級收：16→0）----
#define CS_LEVELS      16
#define CS_FADE_STEP_PER_S 8        // 每秒 8 級 ⇒ 入場/退場 ≈ 2 s

// ---- RGB565 亮度 LUT（鐵律 4：實色查表，背景純黑 ⇒ 查得嘅色直接即「光暈」）----
//   §155 條規照守：地基唔准降返落「從純黑無感浮現」嗰三格（用家判詞「很不明顯」）。
//   青表：0x02CC 暗青（肉眼級）→ 0x47FF 亮青，末段加 R 做白熱頭。
//   熱表（§158 重建）：由用家參考圖**逐粒取色**反推——body 深紅（48,12,8）→
//     中段（120,44,40）→（168,60,48）→ 只有頭段先至到琥珀白（248,208,144）；
//     實測峰 73..248／底 ~50 ⇒ 最低一格 (48,12,8) 就係為咇住「底唔准黑到睇唔到」，
//     而琥珀只佔頂兩級 ⇒ 成場讀落係「紅雨」唔係「橙霧」。
class CyberStarfield {
public:
    // 同 §106 環直寫（NaviUIRingDirect）完全同形：main.cpp 嗰對
    //   hudRingFb／hudRingPushRect 直接复用，唔另開第二條推送路。
    struct Port {
        uint16_t* (*fb)(void);                    // 而家推上屏嗰塊 466×466 draw buffer
        void (*push_rect)(int x0, int y0, int x1, int y1);
    };

    static void init();                            // boot 呼叫一次（鋪場粒子池）
    static void attach(const Port* p);             // 環直寫 attach 之後順手掛

    // 每幀一次（喺 naviui 渲染段、同 gmeter 同一個 tick 呼叫，唔准第二處叫）：
    //   吃 dt 做流速積分＋G 值合成＋場形態，寫入「本幀幾何」，唔碰 framebuffer。
    //   ⚠ §149：G 來源＝raw76 總線真值；§158：速度只驅動流速、|G| 只驅動丝長。
    static void updateTelemetry(uint16_t speed_kmh, uint8_t gear, uint32_t now_ms,
                                int8_t accel_lon, int8_t accel_lat);

    // flush 掛鉤：buf 係「行距 466、第 0 行對應絕對 y_first」嘅切片，只複寫 [y_first, y_last]。
    static void composite(uint16_t* buf, int y_first, int y_last);

    // 自主補推（冇其他髒區嘅閒置幀）：把本幀 y 聯集鎖成全寬帶推上去；CS_PUSH_MIN_MS 節流。
    static bool present(uint32_t now_ms);

    // 取證（HUD_DEBUG_UI 印行用）——真相只有 .cpp 一份，呢度唔准存第二份狀態：
    static int  gLonQ8();
    static int  gLatQ8();
    static int  level();
    static bool isActive();
    // §155 成本取證（判「有冇拖累前景」唔准目測；HUD_DEBUG_UI 先食）：
    //   streakF()     = §158 起＝**深度 1.0 時嘅丝長 px**（0..CS_LEN_MAX，[CS] sf=）；
    //                   台階測試睇有冇跟 |rl| 連續爬（而唔係跟車速）；
    //   extLadder()   = streakF()/CS_LEN_EXT_STEP 取證桶（0..6）；
    //   lastBandRows()= 上一次 cs_active_band() 計到嘅帶高（×0.06 ms ＝推送賬）；
    //   drainPixelStat() = 自上次讀取以來嘅**光柵嘗試粒數**（讀後歸零 ⇒ 1 Hz 印即「粒/秒」）。
    static int  streakF();
    static int  extLadder();
    static int  lastBandRows();
    static uint32_t drainPixelStat();
};

#endif  // HUD_CYBERSTAR
#endif  // CYBER_STARFIELD_H
