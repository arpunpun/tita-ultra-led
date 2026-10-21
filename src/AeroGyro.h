// ============================================================================
//  AeroGyro.h — D 檔「深淵階梯色塊同心圓」（編譯期閘：HUD_AERO_GYRO）
//  ----------------------------------------------------------------------------
//  定位：§180 用家直令「G force 改為 深淵階梯色塊同心圓」（規格書＝
//    esp32_466x466_hud.html 嘅 `drawMode1SteppedWells()` ＋ `getLayerGeometry()`，
//    本檔全部常數逐條對住嗰度抄，唔准凭印象）。形態＝**五塊實心圓盤**由大細落、
//    偏心各自平移，越中心越暗（`wellSteps()` 把 steps[] 反轉 ⇒ 亮度跌入中心）：
//      · 橫向 G ⇒ 成場**沿 X 平移**（HTML `lx = cx − gX·maxShift·parallax`）；
//      · 縱向 G ⇒ 成場**沿 Y 平移**（HTML `ly = cy + gY·maxShift·parallax`）；
//      · 每層平移量乘 `parallax = ((i+1)/5)^1.35` ⇒ 內層行得過外層（偽景深）；
//      · |G| ⇒ 調色盤翻檔（HTML `getTonalPalette()` 四格 auto：回收綠／高 G 紅金／
//        重電紫／其餘青）；**車速構造上唔係輸入**（mode 1 冇食 speed）。
//    ⇒ 呢度唔係「另一个粒子場」：無池、無隨機、無逐粒狀態、無旋轉，全部形態係
//      f(vx, vy, fam, built) 四粒輸入嘅**純函數** ⇒ 凭證只係兩份形態＋一條行帶（24 B，
//      見下方 §182 二批；粒子池 1.46 KB 已死）。
//
//  ⚠ 兩段式敏感度（用家拍板「0–0.25 G 用 140 px/G，之上退回 55 px/G」）：
//    徑向位移幅度 S(gMag) 只准食 gMag（唔准逐軸各計 ⇒ 對角 G 會超位移、
//    而對角超位移會**破壞圓盤嵌套**）：S = 140·g（g ≤ 0.25）／55·g + 21.25（g > 0.25）。
//    兩段喺 0.25 G 同值（140·0.25 == 55·0.25 + 21.25 == 35 px）⇒ **C0 連續、構造上冇跳位**，
//    所以呢度唔使遲滞；真嘅跳位只有翻色嗰下（成五格色一齊換）⇒ 0.88/0.92 遲滞落喺嗰度。
//    gMag 要開根號：本檔用**逐幀一次**整數 isqrt（唔係 sqrtf、唔落逐格路徑）。
//    [紅線] 鐵律 2 禁嘅係「逐格開根號」，唔係「成檔唔准有整數開根號」；
//    host 閘釘死每幀 isqrt 呼叫 ≤ 1 次，逐格路徑仍然全部平方比較。
//
//  ⚠ 嵌套閘（呢條決定 S 上限，唔係审美調參）：相鄰層圓心距 = Δpar·S ≤ (256−189)·103>>8
//    = 26 px < 半徑距 27 px ⇒ 內盤構造上永遠喺外盤之內。S 一旦過 104 px，最內兩層會
//    戳穿外盤 ⇒ 色帶順序翻轉（睇落似 bug，實為幾何坍塌）。`AG_WELL_SHIFT_CAP_PX` 就係呢條數。
//
//  ⚠ 寫入閘改成「**擁有權**」而唔係「黑像素先寫」（場由 5 格實色組成，唔再係黑底線稿）：
//    每格先計「呢格應該嘅色」`col_new`（新幾何）同「面板而家應該係嘅色」`col_panel`
//    （**二狀態凭證**復原，見下方 §182 二批），只有 `*px == 0 || *px == col_panel` 先落筆。
//    前景墨 ⇒ `*px != col_panel` ⇒ 構造上覆蓋唔到；入場第一幀 col_panel == 0x0000
//    ⇒ 退化返做「黑像素先寫」，舊紅線冇被 weakening。
//
//  ⚠ self-erase（§152 家族）：擦唔係「還原做黑」，係「重畫返外層色／黑」。同繪製食
//    **同一個** `ag_well_px()`（只差 new/panel 兩份幾何）⇒ 對稱性構造上成立。
//    紀律照守：擦除幀唔准讀任何會郁嘅全域（`vx/vy/fam/built` 一律從凭證復原）。
//    收斂紅線照守：宣稱嘅行帶必鬚**恒等**於「面板已經等於本幀」嗰段（唔准多亦唔准少）；
//    退 D 檔照推一次把殘影清清。
//
//  ⚠ §182 二批＝**二狀態凭證**（cur 行帶＋prev 全場），收「半途窗」呢條死鎖：
//    面板模型由「一份全場形態」升做「cur 覆蓋 [clo..chi] 呢段、其餘歸 prev」 ⇒
//    「画咗幾多就宣稱幾多」，窄窗因此可以**逐格渐进起場**，唔使再靠謊凭證。
//    旧 16 B 單狀態形喺半途窗下面構造上只能二選一，兩邊都紅過：
//      ① 照實記 ⇒ 細 slice 永遠食「帶冇食晒」⇒ 一格都唔畫（host ⑤⑨ 實測 peak=0、環帶 0/5）；
//      ② 把成條帶記做「已畫晒」⇒ 凭證講大話 ⇒ 帶外每格對唔住凭證（要嘛 `cn == cp` 早退、
//         要嘛外來墨食擁有權閘永久拒絕）⇒ 72,122 格凍結＋推送帶縮唔返 ⇒ `present()` 恆推
//         （舊版 host ⑩ 實測 60/60、pushes 1192／3278 幀）。
//    落點：`erase_only`（半途窗只准擦黑唔准畫新）已死、`ag_cred_mark(y0,y1)` 取證帳已死
//    ⇒ 換做 `ag_cred_paint()`／`ag_cred_settle()` 兩條宣稱，全部經 `ag_panel_colour()` 答色。
//    三條規則收晒喺 `ag_paint_slice()`：窗食唔到上一件留低嘅半成品帶 ⇒ 延後；窗同差集冇交集
//    ⇒ 唔郁亦唔宣稱；新行同舊帶唔相鄰 ⇒ 延後（模型只有一條帶）。延後唔係漏：板上由
//    `present()` 每幀補一次全帶收口（推送帶構造上包含未接手嘅帶 ⇒ 一定食到）。
//    ⚠ 正解唔係放寬擁有權閘（例如「凡盤上係本場 20 色之一就准覆寫」）：嗰條喺 host
//    閘②（前景保護）構造上必綠——測試自己嘅前景 mask 唔會同調色盤撞色；落板就係
//    「前景色值恰好重叠 ⇒ 被人抹走」嘅假綠。放寬判據一律唔算收口。
//
//  ⚠ 增量重畫（呢度係成本嘅全部來源，唔准退回「每幀重畫五塊盤」）：
//    五塊實心盤面積合 ≈ 157,000 px ⇒ 全場重畫 ≈ 每幀几十 ms，板上構造上跑唔起。
//    正解＝**行內區間差集**：某層圓心由 c_old 郁到 c_new（位移 Δ），呢層喺第 y 行就係
//      一個閉區間 [cx−w(y), cx+w(y)]，w(y)=max{w: w²+dy²≤r²}（由上一行增量跟，全整數、冇開根號）。
//      變更格＝舊區間 △ 新區間（行窗取兩圓並集 ⇒ 端點行自然包晒「一邊冇到」嗰啲行）。
//    ⚠ 舊版用「圓周界掃 1 px 線段」做包絡，離線逐格核數證斜向位移每幀漏 13–21% 變更格：
//      漏格留低舊墨 ⇒ 擁有權閘之後永遠 refuse ⇒ 殘影累積成環（見 §182）。已死，唔准返生。
//    成本 ≈ 2r·|Δ|／層（線性於位移）＋行窗 O(r)，圓心冇郁 ⇒ **零格**；唔係常數開銷。
//
//  ⚠ 推送治理（§106g 紅線）：X 恆 0..465 全寬，只准 Y 收窄。帶 = 「待擦 ∪ 待畫」，
//    而圓心冇郁嘅幀構造上帶為空 ⇒ 唔推（舊版姿態環係**每幀恆 413 行** ≈ 24.8 ms，
//    呢度靜態 0 行、動態最多 5 塊盤嘅行包絡 ⇒ 只准話「唔貴過舊版」，實數要上板重量）。
//
//  ⚠ 入/退場＝**分行建場**（唔係淡入色階）：本場冇 alpha 混合（鐵律 4），要「唔准突現突冇」
//    就得把 16 級當 16 段行窗（`AG_STAGE_ROWS`·16 = 480 ≥ 466 ⇒ 最後一級必然起晒場）：
//    入場由頂行往下逐段建，退場由底行往上逐段拆。每段 ≈ 30·466 = 13,980 格 ⇒
//    8 級/秒 ⇒ 每秒 ≈ 112,000 格光柵，全部喺入退場嗰 2 秒內摊分，穩態照上文＝零。
//
//  ⚠ 中央淨空：mode 1 冇中央死區閘（HTML `useCenterIsland` 預設關）。速度數字係前景
//    自己落墨，本模組靠**擁有權閘**保佢哋，唔准喺呢度蓋黑島（蓋黑＝把前景抹走）。
//
//  ⚠ 未收口（只能上板答，唔准當已證）：
//    · 總線 `accelLateral` 正負未對過駕駛員視角 ⇒ `AG_LAT_SIGN` 係符號 A/B 旋鈕；
//    · 兩段敏感度嘅槓桿點 0.25 G 係用家口述，未同板上 20–30 km/h 彎道對過數；
//    · 分色翻檔閘值（−0.30／+0.55／0.92 G）全係 HTML `auto` 口徑，唔係車嘅事實；
//    · 入場由頂往底「抹」落嚟嘅觀感係分幀建場嘅副產品，用家啱唔啱要睇板。
// ============================================================================
#ifndef TITA_AERO_GYRO_H
#define TITA_AERO_GYRO_H

#include <stdint.h>
#include "HudFeatures.h"

#if HUD_AERO_GYRO

// ---- 面板 ----
#define AG_SCREEN      466
#define AG_C           233          // HTML CENTER = NATIVE_SIZE/2 = 233，同板同制

// ---- 五塊盤（HTML `lr = 224 − i*27`，i=0 最外；`wellSteps()` 反轉 ⇒ 越中心越暗）----
#define AG_WELL_LAYERS      5
#define AG_WELL_R_OUT     224       // 最外盤半徑（233−224 = 9 px 留俾圓幕邊）
#define AG_WELL_R_STEP     27       // 逐層縮 27 px（同心環帶闊 27 px）
//   視差 `((i+1)/5)^1.35` 換 Q8（HTML 逐字計出，唔准手写似數）：
#define AG_WELL_PAR0_Q8    29       // 0.2^1.35 = 0.1139
#define AG_WELL_PAR1_Q8    74       // 0.4^1.35 = 0.2903
#define AG_WELL_PAR2_Q8   128       // 0.6^1.35 = 0.5018
#define AG_WELL_PAR3_Q8   189       // 0.8^1.35 = 0.7399
#define AG_WELL_PAR4_Q8   256       // 1.0^1.35 = 1.0000（最內層行满）
#define AG_WELL_SHIFT_CAP_PX 103    // 嵌套閘：(256−189)·103>>8 = 26 < 27（見檔頭）

// ---- 兩段式徑向增益（用家拍板；S 只食 gMag，見檔頭「對角 G 會破嵌套」）----
#define AG_GAIN_LO_PX_PER_G  140    // 0–0.25 G：140 px/G（輕微 G 都要睇到＝§159 判詞③嗰條）
#define AG_GAIN_SEAM_Q8       64    // 0.25 G（Q8）＝兩段交接點
#define AG_GAIN_HI_PX_PER_G   55    // >0.25 G：退回 55 px/G（1.5 G 唔准飛出屏）
#define AG_GAIN_HI_BIAS_Q8  5440    // (35 − 55·0.25)·256 = 21.25·256 ⇒ 交接處 S 連續 = 35 px
#define AG_DISP_CEIL_Q8      384    // 姿態顯示鉗 ±1.5 G（HTML 兩粒滑桿範圍，唔係總線鉗位）
#define AG_LAT_SIGN  (+1)           // 未收口：accelLateral 正負未對過駕駛員視角 ⇒ A/B 只准郁呢粒

// ---- 翻檔閘（HTML `getTonalPalette()` auto 四格；平方比較，鐵律 2）----
#define AG_G2_GOLD_ON_Q16  55483    // |G| > 0.92 ⇒ 紅金（0.92²·65536）
#define AG_G2_GOLD_OFF_Q16  50623   // |G| < 0.88 先退返（0.88²·65536）⇒ 翻色遲滞呢度先有需要
#define AG_REGEN_Q8          (-77)  // g_lon ≤ −0.30 G ⇒ 綠（回收；HTML gY < −0.3）
#define AG_THRUST_Q8          141   // g_lon ≥ +0.55 G ⇒ 紫（重電；HTML gY > 0.55）

// ---- 訊號衛生（同 CS／GM／舊環一份口徑：raw76 真值 int8 tic，÷30≈G）----
//   ⚠ 上面六粒**名同值一律唔准改**：佢哋係 `hud_simulator_v2.py`／`inject_scenarios.py`
//     逐格對數嘅鏡像錨點，亦係 `fw_view_mirror_vs_firmware()` 核對嘅對象；改名或改值
//     都屬「為咗過閘拆工具帳」。
//   ⚠ §182（EMA 積分器升 Q12）點解要升：Q8 下 `step = (Δ·α_q8)>>8` 喺低 G 區構造上
//     截斷成 0（dt=16、τ=90 ⇒ α_q8≈38；Δ=1 格＝1/256 G ⇒ step=0），只能靠 ±1 微步
//     每幀挪 1 格 ⇒ 30 Hz 下 1 tic 嘅目標要 ~90 幀（3 s）先爬到，正正係「0.1 G 級
//     彎道睇唔到反應」呢個形態。做法＝狀態用 Q12（目標由 Q8 ×`AG_EMA_Q12_PER_Q8`
//     升刻度），**下游成條律照食 Q8**（顯示鉗／gMag／兩段增益／調色盤一格刻度冇郁）
//     ⇒ 本檔唔新增任何具名物理常數，鏡像帳零漂移。
#define AG_ACCEL_NUM_Q8 128         // raw·128/15 ≡ raw/30 G（Q8＝鏡像帳／仲裁閘／下游律口徑）
#define AG_ACCEL_DEN     15
#define AG_G_CEIL_Q8    768         // ±3.0 G 總線鉗位（raw ±127 ⇒ 理論 ±4.2 G）
#define AG_TAU_LON_MS    90         // 一階整數 EMA τ（§157 定低嘅 90 ms，原值搬嚟）
#define AG_TAU_LAT_MS    90
#define AG_EMA_Q12_PER_Q8  16       // Q8→Q12 積分器刻度（2^12/2^8，唔係物理量、唔入鏡像帳）

// ---- §159 訊號來源（用家板上拍板：raw76 真值優先＋推算兜底；唔隨模組換內容而死）----
#define AG_FB_MIN_Q8          8     // 仲裁閘：|raw76 g_q8| < 呢格（≈0.03 G）⇒ 食兜底
#define AG_FB_MIN_SPEED_KMH  20     // 餵方閘（NaviUI 段用）：車速 < 呢度 ⇒ 橫向兜底餵 0
                                    //   ⚠ 唔准設喺 30：判詞③要求嘅就係 20–30 km/h 彎道

// ---- 分幀建場（16 級＝16 段行窗，唔係色階；見檔頭「入/退場」）----
#define AG_LEVELS          16
#define AG_STAGE_ROWS      30       // 16·30 = 480 ≥ 466 ⇒ 第 16 級必然起晒最後一行
#define AG_FADE_STEP_PER_S  8       // 每秒 8 段 ⇒ 入/退場 2 s
#define AG_PUSH_MIN_MS     33u      // 自主補推 ≈30 Hz 節流

class AeroGyro {
public:
    // 同 §106 環直寫／BG／CF 完全同形：复用 hudRingFb／hudRingPushRect。
    struct Port {
        uint16_t* (*fb)(void);
        void (*push_rect)(int x0, int y0, int x1, int y1);
    };

    static void init();
    static void attach(const Port* p);

    // 每幀一次（NaviUI.cpp 本檔唯一呼叫點，唔准第二處）：只推幾何、唔碰 framebuffer。
    //   ⚠ 冇 speed 參數——HTML mode 1 唔食車速（見檔頭分工），唔准為咗「接線似啲」補粒假輸入。
    static void updateTelemetry(uint8_t gear, uint32_t now_ms,
                                int8_t accel_lon, int8_t accel_lat);

    // §159 推算兜底餵口（呼叫端＝NaviUI 段，本檔唯一來源；每幀喺 updateTelemetry
    //   **之前**叫一次，唔准第二處）。單位同 raw76 兩欄完全一致（tic，÷30≈G）。
    //   ⚠ 呢度只存「輸入」，仲裁（|raw76| < AG_FB_MIN_Q8 ⇒ 食兜底）一次取大、
    //     唔准相加（雙重計數）／唔准加權平均（拖慢跟手）／亦唔准喺本檔自己推算。
    static void set_g_fallback(int8_t fb_lon_tic, int8_t fb_lat_tic);

    // flush 掛鉤：buf 行距恆 466，buf[0] 對應絕對行 y_first，只複寫 [y_first, y_last]。
    static void composite(uint16_t* buf, int y_first, int y_last);

    // 閒置幀自主補推：全寬、只收窄 Y（§106g）；帶 = 「待擦 ∪ 待畫」。
    static bool present(uint32_t now_ms);

    // 取證（[AG] 1 Hz 行；真相只有 .cpp 嗰份，呢度唔准存第二份狀態）：
    static int  gLonQ8();
    static int  gLatQ8();
    // §159 仲裁取證（全部讀現成檔案靜態，唔准另存第二份狀態）：仲裁**之後**、EMA **之前**。
    static int  effLonQ8();
    static int  effLatQ8();
    static int  level();
    static bool isActive();
    //   ⚠ 舊版呢兩欄係 bankQ16()／pitchPx()（姿態環嘅旋轉＋平移）。mode 1 冇旋轉、
    //     冇梯級 ⇒ 繪製輸入換做基準位移向量（par=1 嗰條），逐軸符號照 HTML 已折入。
    static int  shiftX();     // 本幀 X 基準位移 px（橫向 G ⇒ 負向）
    static int  shiftY();     // 本幀 Y 基準位移 px（縱向 G ⇒ 正向）
    static int  family();     // 0=青 1=綠（回收）2=紫（重電）3=紅金（高 G）
    static int  builtHi();    // 已建場嘅最後一行（−1 = 未起場；入/退場進度）
    static int  lastBandRows(); // 上次 ag_active_band() 帶高（×0.06 ms＝推送賬）
    static uint32_t drainPixelStat();  // 落筆格數（只計真寫落嘅格；讀後歸零 ⇒ 「格/秒」）
    static uint32_t drainIsqrtCalls(); // 逐幀 isqrt 次數（鐵律 2 守門；讀後歸零）

    // host 收斂驗收（tools/gyro_ring_host.cpp）专用，唔俾 [AG] 行食：
    static int  pendingDrawn(); // 面板上有冇未結清嘅半成品帶（成件結清／退場後必須 0）
    static int  poolBytes();    // DRAM 帳：色表＋幾何＋憑證＋狀態（回報用）
};

#endif  // HUD_AERO_GYRO
#endif  // TITA_AERO_GYRO_H
