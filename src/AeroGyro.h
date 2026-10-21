// ============================================================================
//  AeroGyro.h — D 檔「戰鬥機陀螺儀姿態環」（編譯期閘：HUD_AERO_GYRO）
//  ----------------------------------------------------------------------------
//  定位：§172 用家直令「賽博粒子流全面刪除，G force 改為 html 中嘅戰鬥機陀螺儀姿態環」。
//    規格書＝ /Users/arpunpun/Downloads/esp32_466x466_g_force_hud.html 嘅
//    `drawMode7AeroGyro()`（本檔全部常數逐條對住嗰度抄，唔准凭印象），三段分工：
//      · 橫向 G ⇒ 成個刻度盤**繞圓心旋轉**（bank = −g_lat·0.45 rad，HTML 滑桿範圍 ±1.5 G）；
//      · 縱向 G ⇒ 俯仰梯**沿旋轉後嘅豎軸平移**（pitch = g_lon·55 px）；
//      · |G| ⇒ 色表翻檔（HTML auto 口徑：gMag>0.95 紅、gY<−0.45 綠、gMag>0.55 琥珀、
//        否則青）；**車速構造上唔係輸入**（mode 7 冇食 speed，唯一食車速嘅係
//        foreground 嗰條 240° 外圈弧，唔属本模組，亦未喺本批實裝）。
//    ⇒ 呢度唔係「另一个粒子場」：無池、無隨機、無逐粒狀態，全部形態係
//      f(bank, pitch, level, fam) 嘅**純函數** ⇒ 憑證只需 16 B（唔係 CS 嘅 1.46 KB）。
//
//  ⚠ 中央淨空由兩條獨立閘夾住，唔係靠「畫咗再遮」：
//    ① 几何淨空：HTML `innerClearance = 86` ⇒ 俯仰梯一律由 |x| ≥ 86 先起手，
//      中央數字區構造上永遠冇呢度嘅墨（HTML 嗰邊用輻射漸層暗遮罩做呢件事，
//      我哋冇 alpha 混合、亦唔准喺 fb 上蓋黑 ⇒ 只能用幾何）；
//    ② 黑像素先寫：目標非 0x0000 ⇒ 跳過（前景任何墨落過都唔會俾本模組覆蓋）。
//
//  ⚠ 渲染路徑照倉內已證口徑（同 CyberStarfield／BleGalaxyRadar／ChargeEnergyField 一樣，
//    唔重複辯護）：零 LVGL 物件、零浮點、零 malloc、零 sqrt、零三角函數呼叫
//    （弦值一律食 `src/HudSincos.h` 嗰條全倉唯一 1024 點 Q14 表——§170 抽表嘅第二個消費者）。
//    寫入由 flush 三掛鉤 `composite()` 搭順風車，閒置幀由 `present()` 用同一對
//    fb()/push_rect()（hudRingFb／hudRingPushRect）自主補推。
//
//  ⚠ self-erase（§152 家族；fb 直寫冇第二條路）：hudRingFb 係**持久 shadow**，LVGL 只重繪
//    髒區 ⇒ 上一幀嘅環／梯唔會有人清。本模組嘅擦法＝**回放參數**：凭證存
//    (bank, pitch, level, fam) 四粒繪製輸入，擦除幀用同一個 `ag_render()` 以 erase=1
//    重跑一遍，逐格條件 `*px == 復原出嘅色` 先清。
//    ⚠ 紀律同 CS 一樣硬：**唔准喺擦除嗰幀讀任何會郁嘅全域狀態**（全域 bank 一旦跨幀，
//      成圈刻度全部擦錯格 ⇒ 永遠留渣）；要嘅嘢一律喺落筆嗰幀 capture 落凭證。
//    ⚠ 收斂紅線照守：上幀一筆未成件結清 ⇒ 呢幀唔准畫新（present() 嘅帶必然包含待擦
//      範圍 ⇒ 下一幀必然收口）；退 D 檔（level→0）照推一次把殘影擦清。
//
//  ⚠ 落筆次序＝**亮者先行**（由黑像素閘「先到先得」決定）：地平線＋粗刻度（tier 100）→
//    梯翼（55）→ 外圈環（45）→ 幼刻度（具名暗灰）。粗刻度外端同環喺 r=205 疊位 ⇒
//    先畫刻度，環嗰粒暗墨自然食閘，屏上留低嘅就係 HTML「刻度壓喺環之上」嗰個讀感。
//    擦除回放同一份次序＋同一份色 ⇒ 對稱性構造上成立（繪製／擦除係同一個 ag_render）。
//
//  ⚠ 推送治理（§106g 紅線）：X 恆 0..465 全寬，只准 Y 收窄。本模組嘅圓環恆喺
//    r=205..206 ⇒ 待畫帶行範圍**恆等** [233−206, 233+206]＝27..439（413 行 ⇒
//    ×0.06 ms/行（§131 模型）≈ 24.8 ms/推送），同 CS（413..461）／CF（345..427）同級；
//    呢條賬係構造性嘅，唔係調參調出嚟 ⇒ 要收緊只能收細半徑或者降頻，唔准改 X。
//
//  ⚠ 未收口（只能上板答，唔准當已證）：
//    · 總線 `accelLateral` 正負未對過駕駛員視角 ⇒ `AG_LAT_SIGN` 係符號 A/B 旋鈕；
//    · ±1.5 G 顯示鉗位（HTML 滑桿範圍）係唔係用家想要嘅工作點——1.0 G 已經傾 25.8°；
//    · 俯仰極端（|g_lon|>1.0 G）時 step ±3 嘅外端會俾圓盤閘（r≤212）切短：呢條係
//      **圓盤面板 vs HTML 方畫布**嘅結構差異，唔係 bug，但视觉上要唔要改用
//      「照 HTML |ladderY|>188 整條唔畫」係用家拍板；
//    · 0 G 巡航成個環係靜嘅（姿態儀本職）⇒ 「想要動效」只可以靠加減速推俯仰，
//      唔准喺呢度私自加第二條車速賬。
// ============================================================================
#ifndef TITA_AERO_GYRO_H
#define TITA_AERO_GYRO_H

#include <stdint.h>
#include "HudFeatures.h"

#if HUD_AERO_GYRO

// ---- 面板／幾何（鐵律 2：全部平方比較，唔開根號）----
#define AG_SCREEN      466
#define AG_C           233          // 圓心（HTML CENTER = NATIVE_SIZE/2 = 233，同板同制）
#define AG_R_OUT       212          // 落筆閘：HTML 最外筆（環 206＋線寬）之外留 21 px 俾外圈 UI
#define AG_R_OUT2   (212 * 212)

// ---- 外圈陀螺環（HTML arc(0,0, r-28)，lineWidth 2）----
#define AG_R_RING      205          // 233−28；圓環係旋轉不變量 ⇒ 唔食 bank，唔使弦表
#define AG_R_RING2     206          // lineWidth 2 ⇒ 整數只能兩圈（205/206），唔准開第三圈
                                    //   繪製用中點圓（Bresenham）逐格落筆：r=205 周長 ~1288 px
                                    //   ⇒ 1024 格弦表取樣構造上會有缺口，弦表只俾刻度／梯級用

// ---- 角度刻度（HTML：每 15°、每 45° 做粗；rIn 193/199、rOut 205）----
#define AG_TH_PER_DEG_Q16 182u      // 65536/360=182.04 ⇒ 每度誤 0.04 格 = 0.022°，
                                    //   細過弦表本身嘅 0.352° 量子 ⇒ 唔係第二份誤差源
#define AG_TICK_DEG      15         // 24 條（HTML 360/15）
#define AG_TICK_MAJOR_DEG 45        // 8 條粗（HTML deg%45==0）
#define AG_R_TICK_OUT     205       // 粗細共用外端（=環半徑，刻度由環向內生）
#define AG_R_TICK_IN_MAJ  193       // 233−40 ⇒ 粗刻度跨 12 px
#define AG_R_TICK_IN_MIN  199       // 233−34 ⇒ 幼刻度跨 6 px
#define AG_TICK_W_MAJ       2       // 幼一律 1 px（HTML lineWidth 2/1 原樣）

// ---- 俯仰梯（HTML：step −3..3、每格 36 px、中央淨空 86、外端 155）----
#define AG_LAD_N        7           // −3..3（HTML for step=-3..3）
#define AG_LAD_STEP_PX 36           // 梯級距
#define AG_LAD_IN_MAJ   86          // innerClearance：地平線線（step=0）內端
#define AG_LAD_IN_WNG   98          // 86+12：一般梯級內端（HTML innerClearance+12）
#define AG_LAD_OUT_HOR 173          // 155+18：地平線外端
#define AG_LAD_OUT     155          // outerLadder：一般梯級外端基准
#define AG_LAD_TAPER   10           // 外端隨 |step| 縮 10 px/級（越遠越短）
#define AG_LAD_DROP      7           // 內端 7 px 指向地平線嘅短豎（HTML ±7）
#define AG_LAD_SKIP    188          // |ladderY| > 233−45 ⇒ 呢一級唔畫（HTML 原條閘）
#define AG_LAD_W_HOR     2          // HTML 2.5/1.5 ⇒ 整數只能 2/1（對比 1.67× 保留）
#define AG_LAD_W_WNG     1

// ---- 姿態映射（HTML bankAngle=-gx*0.45、pitchPx=gy*55）----
#define AG_ROLL_K_Q16 4694          // 0.45 rad 換 Q16 角（65536/(2π)×0.45=4693.5）⇒ 1 G 傾 25.8°
#define AG_PITCH_PX_PER_G 55        // pitch_px = (g_q8·55)>>8 ⇒ 1 G 落 55 px（HTML 逐字）
#define AG_LAT_SIGN  (+1)           // 未收口：accelLateral 正負未對過駕駛員視角 ⇒ A/B 只准郁呢粒
#define AG_DISP_CEIL_Q8 384         // 姿態顯示鉗 ±1.5 G（HTML 兩粒滑桿嘅範圍，唔係總線鉗位）
#define AG_G2_RED_Q16   59148       // |G|>0.95 ⇒ 紅（0.95²×65536；平方比較，唔開 sqrt）
#define AG_G2_AMBER_Q16 19828       // |G|>0.55 ⇒ 琥珀（0.55²×65536）
#define AG_REGEN_Q8      (-115)     // g_lon<−0.45 G ⇒ 綠（回收；HTML gY<-0.45 嗰格）

// ---- 訊號衛生（同 CS／GM 一份口徑：raw76 真值 int8 tic，÷30≈G）----
#define AG_ACCEL_NUM_Q8 128         // raw·128/15 ≡ raw/30 G
#define AG_ACCEL_DEN     15
#define AG_G_CEIL_Q8    768         // ±3.0 G 總線鉗位（raw ±127 ⇒ 理論 ±4.2 G）
#define AG_TAU_LON_MS    90         // 一階整數 EMA τ（照 §157 CS_TAU 90 ms ⇒ 城市 0–60 跟手）
#define AG_TAU_LAT_MS    90

// ---- §159 訊號來源（由 CyberStarfield 继承，唔隨佢死）----
//   用家板上拍板：「raw76 真值優先＋推算兜底」。實車判詞②「只有向前加速有 G force 反應」
//   ＋判詞③「20–30 km/h 轉彎完全冇反應」兩條講嘅係 raw76 橫向嗰欄構造上近零，
//   同 G 視覺係邊個無關 ⇒ 承接者必須食同一份仲裁，否则就係把板上已證嘅決定改返走（屬回歸）。
#define AG_FB_MIN_Q8          8     // 仲裁閘：|raw76 g_q8| < 呢格（≈0.03 G，raw ±0.94）⇒ 食兜底
                                    //   唯一槓桿：抬到 32 ⇒ raw76 有 +4 tic 就唔俾兜底搶；
                                    //   降到 0 ⇒ 永不食兜底（枱架 A/B 用）
#define AG_FB_MIN_SPEED_KMH  20     // 餵方閘（NaviUI 姿態環段用）：車速 < 呢度 ⇒ 橫向兜底餵 0。
                                    //   ⚠ 唔准設喺 30：判詞③要求嘅就係 20–30 km/h 彎道
                                    //   （20 km/h＋滿舵 360° 先 0.77 G，屬幾何上合法嘅低速大舵）

// ---- 亮度分檔（HTML 三檔 alpha ⇒ 我哋只有「查表位置」，鐵律 4 唔准混合）----
//   li = ((level−1)·tier)/100 ⇒ tier 就係 HTML 嗰個 alpha 數（0.45/0.55/1.0），
//   淡入由 level 逐級抬上限，同 CS 一樣構造上越唔過頭。
#define AG_TIER_RING   45           // 外圈環 rgba(primary,0.45)
#define AG_TIER_WING   55           // 梯翼 rgba(primary,0.55)
#define AG_TIER_BAR   100           // 地平線＋粗刻度＝primary 實色
#define AG_MINOR_MIN_LEVEL 8        // 幼刻度嗰粒具名暗灰（HTML 0.25 白）喺淡入过半先至有

// ---- 淡入/淡出＋推送節流 ----
#define AG_LEVELS      16           // 色表長度（四張家族表全部 16 格，static_assert 鎖死）
#define AG_FADE_STEP_PER_S 8        // 每秒 8 級 ⇒ 入/退場 2 s（同 CS 一樣唔准突現突冇）
#define AG_PUSH_MIN_MS 33u          // 自主補推 ≈30 Hz 節流

// ---- 具名色（四張家族 LUT 嘅末格就係 HTML auto 調色盤四粒主色）----
#define AG_MINOR_COLOR 0x4208       // rgba(255,255,255,0.25) 量化＝(64,64,64)；
                                    //   本模組構造上永遠唔會寫純白 ⇒ 撞唔到前景數字

class AeroGyro {
public:
    // 同 §106 環直寫／CS／BG／CF 完全同形：复用 hudRingFb／hudRingPushRect。
    struct Port {
        uint16_t* (*fb)(void);
        void (*push_rect)(int x0, int y0, int x1, int y1);
    };

    static void init();
    static void attach(const Port* p);

    // 每幀一次（NaviUI.cpp 本檔唯一呼叫點，唔准第二處）：只推幾何、唔碰 framebuffer。
    //   ⚠ 冇 speed 參數——HTML mode 7 唔食車速（見檔頭分工），唔准為咗「接線似啲」補粒假輸入。
    static void updateTelemetry(uint8_t gear, uint32_t now_ms,
                                int8_t accel_lon, int8_t accel_lat);

    // §159 推算兜底餵口（呼叫端＝NaviUI 姿態環段，本檔唯一來源；每幀喺 updateTelemetry
    //   **之前**叫一次，唔准第二處）。單位同 raw76 兩欄完全一致（tic，÷30≈G ⇒ 同
    //   AG_ACCEL_NUM_Q8/AG_ACCEL_DEN 嗰條刻度），本檔唔使知推算點嚟：
    //   fb_lon＝車速導數（鉗 ±127，有 GM_SAMPLE_HOLD_MS 新鮮期）；
    //   fb_lat＝v²·tanδ/L（連續量，低速由 AG_FB_MIN_SPEED_KMH 閘住）。
    //   ⚠ 呢度只存「輸入」，仲裁（|raw76| < AG_FB_MIN_Q8 ⇒ 食兜底）一次取大、
    //     唔准相加（雙重計數）／唔准加權平均（拖慢跟手）／亦唔准喺本檔自己推算（零浮點、零 tanf）。
    static void set_g_fallback(int8_t fb_lon_tic, int8_t fb_lat_tic);

    // flush 掛鉤：buf 行距恆 466，buf[0] 對應絕對行 y_first，只複寫 [y_first, y_last]。
    static void composite(uint16_t* buf, int y_first, int y_last);

    // 閒置幀自主補推：全寬、只收窄 Y（§106g）；帶＝「待擦 ∪ 待畫」。
    static bool present(uint32_t now_ms);

    // 取證（[AG] 1 Hz 行；真相只有 .cpp 嗰份，呢度唔准存第二份狀態）：
    static int  gLonQ8();
    static int  gLatQ8();
    // §159 仲裁取證（兩欄全部讀現成檔案靜態，唔准另存第二份狀態）：
    //   仲裁**之後**、EMA **之前**嘅目標 g_q8 ⇒ [AG] el=/er= 一眼睇到呢一幀係咪兜底頂上去
    //   （el≈rl ⇒ raw76 食住；el 同 rl 冇關 ⇒ 兜底上位；改 AG_FB_MIN_Q8 就睇呢兩欄）。
    static int  effLonQ8();
    static int  effLatQ8();
    static int  level();
    static bool isActive();
    static int  bankQ16();      // 本幀盤面旋轉角（Q16 環形，0..65535 ≡ 0°..360°）
    static int  pitchPx();      // 本幀俯仰偏移 px（±AG_DISP_CEIL_Q8·55/256 ⇒ ±82）
    static int  family();       // 0=青 1=綠 2=琥珀 3=紅（|G| 平方閘揀出）
    static int  lastBandRows(); // 上次 ag_active_band() 帶高（×0.06 ms＝推送賬）
    static uint32_t drainPixelStat();  // 光柵嘗試格數（讀後歸零；÷幀率＝每幀賬）

    // host 收斂驗收（tools/gyro_ring_host.cpp）专用，唔俾 [AG] 行食：
    //   ⚠ 退場判詞「fb 上除前景之外冇任何非零格」係由 host 直接掃面板得出（比呢欄強），
    //     呢欄只答「簿記有冇未結清」——兩者都-zero 先至係收口；簿記 zero 而盤上有渣
    //     ＝§170 案底②（清咗帳但冇擦）嘅形態。
    static int  pendingDrawn(); // 上幀痕跡有冇未結清（收斂後必須 0）
    static int  poolBytes();    // DRAM 帳：四張 LUT＋憑證＋狀態（回報用）
};

#endif  // HUD_AERO_GYRO
#endif  // TITA_AERO_GYRO_H
