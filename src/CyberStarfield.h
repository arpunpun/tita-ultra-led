//  CyberStarfield.h — D 檔背景「賽博空間粒子流」（編譯期閘：HUD_CYBERSTAR）
//  全屏背景粒子流：車速驅動場的流速、總線真值 G（raw76 accelLongitudinal/
//    accelLateral，§149 起唔再由 Δv／舵角推算）驱动丝長／色調／剪切。
//  純整數，冇浮點、冇三角函數、冇 sqrt。場＝平行剪切場（唔係透視徑向場）。
// [紅線] 唔行 LVGL 物件路（每粒一 lv_obj 撐爆物件樹＋排版；每幀 invalidate 全屏層 →
//   本板 ~116 ms/幀，§106／§122 舊弄污路徑死喺呢度）。改 fb 直寫複寫路徑：粒子只寫進
//   「已被推送嘅 draw buffer」、唔參與 LVGL 排版＝60fps 前景前提；main.cpp flush 掛鉤餵
//   buffer（同 naviui_ring_composite_rows 食「行距 466 切片」口徑），閒置幀 present() 補推。
// [紅線] 前景安全：① 環帶外沿 r²>226² 唔寫；② 目標像素非 0x0000 跳過（黑先至寫，
//   讀+條件寫入、唔係 alpha 混合）＝粒子永遠最底；③ self-erase（shadow 係持久鏡像
//   hudRingFb）：每幀繪前把上幀實際寫入嗰筆逐像素擦回 0（條件 *px==上幀色），present
//   推「待擦∪待畫」聯集，退 D 檔照推一次擦清。
// [紅線] self-erase 所需一切（頭位／線長／寬／色階／表號／剪切）存入憑證，唔准喺
//   擦除嗰幀重算；pshear 必存**逐粒**值唔准食全域（跨幀即擦錯列＝斜線留渣）。
// [紅線] 推送治理：直寫 push X 恒 0..465 全寬、只准 Y 收窄（present 帶高＝本幀可見 y 聯集）；
//   加粗只向 X、橫移只跟流速 Y 分量（`vx=|dy|·shear/256`）⇒ 構造上唔多推一行；圓點帶 3/5/7
//   使單粒 footprint +1 行（`rows=` 係 y 聯集未必升）。成本直讀 [CS] `sf= ext= rows= px=`
//   （rows×0.06ms＝推送賬、px/s÷幀率＝每幀光柵嘗試粒）；拖累前景落刀次序 CS_PUSH_MIN_MS 降頻
//   → CS_MAX_PARTICLES 減粒 → 先量 [FRAMESTAT]/[FLUSH_STAT]，唔准目測；只准講鏡像數唔准講冇代价。
// [紅線] 未收口（上板先答到、唔准當已證）：G 刻度／符號（÷30 一日單樣本，CS_LAT_SIGN／
//   CS_ACCEL_LAT_SIGN 只做 A/B 旋鈕）；CS_HOT_ON_POS_G／CS_FLOW_K_Q8／CS_LEN_K1/K2 刻度；
//   全帶推送≈466 行成本；raw76 唔足時 set_g_fallback 推算兜底，取大閘 CS_FB_MIN_Q8，
//   唔准相加／平均；G 球（HUD_GMETER）食純推算、冇混入 raw76（兩邊口徑唔同屬已知取態）。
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
//   每粒粒子得三樣嘢：頭列 x（會漂——`x_q8` 累積橫向位移、由剪切推）、頭行 y（每幀 +vy·dt）、
//   深度 dq。dq 單調同向決定「快／長／粗／亮／圆點大」五件事 ⇒ 唔使五條旋鈕互相扯皮。
#define CS_MAX_PARTICLES 52         // §158：44→52。host 端口實測（整數逐字對抄 .cpp）on-panel/幀：
                                    //   巡航 35 粒、+1.35 G 38 粒 ⇒ 對齊參考圖 33 粒；
                                    //   DRAM 52×28 B＝1.46 KB（舊 44×48＝2.11 KB，**反而減**，
                                    //   因為唔再存世界座標；sizeof 由 .cpp static_assert 鎖死）
#define CS_DQ_MIN_Q8    128         // 最遠 0.5×（Q8）
#define CS_DQ_MAX_Q8    640         // 最近 2.5× ⇒ 跨度 5×，就係場嘅「深度感」本體
#define CS_RAIL         298         // 重生平面 = CS_R_OUT + CS_LEN_MAX（頭未入帶就唔畫，
                                    //   但尾已經可以落帶 ⇒ 帶閘自然裁切，唔准開第二判據）

// ---- 流速（§159：**向量**，唔再係恆正純量。大小照食車速；方向食 G 反號）----
//   分工：|flow| 嘅**大小**只食車速（參考圖 111 km/h ~240 px/s 嘅「雨」，唔准凍成壁紙）；
//   縱向 G 決定**大小加成同方向**（+G 加流、−G 唔再係「拖慢咗就算」而係**反轉向上掃**）；
//   橫向 G 唔入大小，只經剪切決定 X 分量（見彎道剪切段 ⇒ vx = |dy|·shear/256）。
#define CS_FLOW_BASE_Q8 10240       // 40 px/s 漂移（v=0 都郁：D 檔停紅燈都係活嘅場）
#define CS_FLOW_K_Q8     1760       // 斜率 6.875·(m/s)＋base ⇒ **實算** 111 km/h 252 px/s、
                                    //   160 km/h 346 px/s（同參考圖 240@111 同量級、略快）
#define CS_FLOW_G_SHIFT     9       // |G|：|flow| += |flow|·|g|/512 ⇒ 1.35 G 再 ×1.68（581 px/s，
                                    //   穿梭感主載體）。§159：呢條斜率**只食大小**，符號由
                                    //   vy 嗰邊決定 ⇒ 落煞唔係「慢啲落嚟」而係「向上掃」
#define CS_FLOW_MIN_Q8   5120       // 20 px/s **大小**下限（§159：反轉向上掃之後都要郁，
                                    //   唔准凍屏；管嘅係 |vy|，唔係 vy 本身）

// ---- 丝長（§159：食**合矢量** |G|；0 G ⇒ 圓點。§157 折線形狀原樣搬過嚟）----
//   ⚠ 速度唔准入呢條數（舊 CS_STREAK_V_SHIFT 加性底＝「放射图案永遠喺度」真兇）：丝長只食 |G| 合矢量整數近似、0 G⇒圓點。
//   實算（深度 1.0 嘅 L＝[CS] sf=，K1=60/K2=11）：0.25G→15、1.35G→30px；×dq（0.5..2.5×）⇒全場 max 72 封頂。
#define CS_LEN_K1          60       // §159：46→60（低段斜率，日常城市帶 0–0.25 G 加敏 ≈30%）
#define CS_LEN_KNEE_Q8     64       // 轉折點 0.25 G（raw +8 tic）；0 ⇒ 退回單段斜率
#define CS_LEN_K2          11       // 高段斜率（>0.25 G 收斂，唔准一踩就頂死）——照守
#define CS_LEN_MAX         72       // 封頂 ⇒ 光柵步數有界（每粒 ≤72 列）＋ RAIL 定義
#define CS_DOT_LEN          2       // ln ≤ 呢格 ⇒ 畫圓點唔畫線（參考圖 0 G 全場圓點）
#define CS_G_MAG_SHIFT      2       // §159 合矢量整數近似 |G| ≈ max + (min>>2)（八角形家族）。
                                    //   誤差（閉式 f(t)=(1+t/4)/√(1+t²)，t=min/max∈[0,1]）：單軸 0%、最大高估 +6.1%（t=0.25）、等分量 45° −11.6%
                                    //   ⇒ 城市彎道（tic 4/4）差 ≈0.03 G 屬調參級唔係錯誤；唔准改 sqrt、唔准落浮點（鐵律 2）

// ---- 逐粒形態（全部由 dq 單調推出，唔另開旋鈕）----
#define CS_LW_BASE          2       // 線寬 = 2 + dq>>8 ⇒ 2..4 px（參考實測 2.1..4.8）
#define CS_LI_BASE          5       // 頭部亮度級 = 5 + dq>>6 ⇒ 7..15（參考峰 73..248）
#define CS_DOT_CORE_BOOST   3       // 圓點「亮核＋暈」抬級（只准食喺有核心嘅帶）
                                    //   ⚠ §159：判據由舊 `lw != 0` 改做 **t ≥ 2**——而家 t=0
                                    //   （3×3）同 t=1（5×5）都係無核心嘅實心盒，兩帶構造上
                                    //   唔食抬級，否則「遠／中嘅一粒」變全場最亮＝深度判詞反轉。
// 圓點尺寸帶：三帶一律**只食 dq**（同快／長／粗／亮同一條來源，唔開第六條旋鈕）——
//   t=0 盒3×3／t=1 盒5×5（核3×3＋外圈收一級）／t=2 盒5×5＋四支暗暈臂（外接7×7）。帶界 CS_DOT_T1/T2=192/384。
// [紅線] span 比例（遠12.5／中37.4／近50.1%）係**池（dq 抽樣）**口徑、唔係屏上口徑：屏上比例
//   要再乘停留時間（∝1/dq）⇒ 唔准引用池比例做板上判詞（量法 tools/cs_field_port.py gate ①b）。
// [紅線] 嫌近帶稀唯一合法槓桿＝池數／CS_DQ_MIN_Q8（抬高最慢格＝壓縮 dq 跨度，同時收窄遠近對比⇒唔准當免費）；
//   唔准另開「近帶密度」旋鈕（＝判據有第二份）。每帶 footprint +1 行，收口判據／推送帶聯集／鏡像閘
//   7d 一律食同一份 cs_foot_y，唔准兩邊各寫 ±1。
#define CS_DOT_T1_Q8      192       // dq < 呢格 ⇒ 最遠帶（盒 3×3）
#define CS_DOT_T2_Q8      384       // dq ≥ 呢格 ⇒ 最近帶（5×5 盒＋四支暗暈臂，外接 7×7）

// ---- 彎道剪切（整場斜切，零三角函數、零除法）＋ §159 頭位橫向累積 ----
//   shear_q8=(g_lat·CS_TILT_K)>>8 ⇒ 每郁 1px（|dy|）橫移幾多 Q8px；唔止係丝條斜度，而係**成場
//   X 速度分量**（x_q8 += |dy_q8|·shear_q8>>8，只食 |dy| 唔食 sgn⇒煞車橫漂唔准反號）。
// [紅線] 丝條斜度＝頭位實際行過路徑（第 i 格落 (x − shear·i/256, y − sgn·i)＝s 幀前頭位）⇒ self-erase
//   『一筆復原』構造上唔破＝x 由恆定改累積嘅唯一合法寫法；另砌一條唔跟 |dy| 嘅 vx 就留渣。
//   ⚠ CS_TILT_MAX=128 同時係斜度上限＋橫速上限（vx≤半速），耦合刻意（斜過45°=橫雨）；唔准抬佢（=一齊抬斜度、違反單變量A/B），要更狠只抬 CS_TILT_K。
#define CS_TILT_K         140       // §159：90→140（0.1–0.3 G 城市彎道斜度／橫漂加敏 ≈55%）
#define CS_TILT_MAX       128       // 鉗 ±0.5 px/px（≈27°）：唔准橫向 G 把場扳到橫躺
#define CS_LAT_SIGN      (-1)       // §159 出廠 −1＝「場行虛擬力方向」（右彎＝橫 G＋ ⇒ 場向左
                                    //   飄＋丝向右斜）；用家拍板口徑「粒子行 G 嘅反方向」
                                    //   ⚠ 未收口：枱架 A/B 只准郁呢粒（佢管**落屏**嘅橫向符號：
                                    //     斜度同 vx 一齊反；raw76 本身另有 CS_ACCEL_LAT_SIGN）

// ---- 色調（參考圖 +1.35 G 係紅／琥珀 ⇒ 同 §148「只有回收先紅」衝突，做掣唔做辯論）----
#define CS_HOT_MIN_Q8      16       // §159：32→16 ⇒ 熱表門檻由 0.125 G 落到 0.0625 G（判詞③
                                    //   「輕微 G 都要有反應」）。⚠ 呢條同時加劇 §8.3 懸案
                                    //   （raw +2 tic 就成場轉紅）⇒ 嫌太紅只准郁呢粒或
                                    //   CS_HOT_ON_POS_G=0，唔准順手改丝長／唔准兩邊都改
#define CS_HOT_ON_POS_G     1       // 1=加速都食熱表（照參考圖）；0=退回 §148 口徑

// ---- 物理口徑（§149：G 直接食 raw76 真·加速度總線欄位；§159 加**推算兜底**，但只准一條仲裁）----
//   accelLongitudinal 8s@432／accelLateral 8s@440，刻度÷30≈G ⇒ g_q8=raw·256/30=raw·128/15。⚠ 刻度一日單樣本
//   ⇒ hud_simulator 跑 [CS] rl=/rr= 對帳；唔啱只准郁 CS_ACCEL_NUM_Q8/CS_ACCEL_DEN 一pair，唔准加第二條來源。
//   ⚠ 真值優先照守＋推算兜底（呼叫端餵舵角＋車速推算值），本檔一次取大：|raw76 g_q8|<CS_FB_MIN_Q8⇒食兜底。
//     唔准相加（雙重計數）／加權平均（拖慢跟手）／喺本檔自己推算（零浮點、零 tanf）。
#define CS_ACCEL_NUM_Q8 128           // raw·128/15 ≡ raw/30 G
#define CS_ACCEL_DEN    15
#define CS_G_CEIL_Q8       768      // ±3.0G 鉗位（訊號衛生；raw ±127 ⇒ 理論 ±4.2G）
#define CS_FB_MIN_Q8         8      // §159 仲裁閘：|raw76 g_q8| ≤ 呢格（≈0.03 G，raw ±0.94）
                                    //   ⇒ 當呢軸冇真值、食兜底。呢粒係「兜底有幾多上場」
                                    //   嘅唯一槓桿：抬到 32 ⇒ raw76 有 +4 tic 就唔俾兜底搶；
                                    //   降到 0 ⇒ raw76 一個 tic 都贏（枱架 A/B 用）
#define CS_FB_MIN_SPEED_KMH   20    // §159 餵方閘（NaviUI 星場段用）：車速 < 呢度 ⇒ 橫向兜底
                                    //   餵 0。⚠ 呢條閘**唔准**設喺 30：用家判詞③要求嘅就係
                                    //   20–30 km/h 彎道（20 km/h＋滿舵 360° 先 0.77 G，屬幾何上
                                    //   合法嘅極端，唔係假數）⇒ 20 以下先至係「泊位／倒車扭盡
                                    //   舵」嗰種唔使有反應。
                                    //   ⚠ 冇「舵角新鮮窗」呢條槓桿：穩態過彎＝舵角恆定，
                                    //     用「有冇變化」判新唔新鮮會構造上誤殺入彎段。
// raw76 落屏符號（出廠全 +1=食總線原樣、未實車對過⇒唔准當已證；語義唯一真相寫死 .cpp updateTelemetry/cs_stroke）：
//   sgn=(g_lon<0)?−1:+1, y+=sgn·|dy| ⇒ 縱向正=加速=場向下掃、落煞=向上；shear=CS_LAT_SIGN·(g_lat·K), x+=|dy|·shear/256
//   ⇒LAT_SIGN=−1⇒橫向正(右彎)=場向左飄+丝向右斜；兩條都係「行虛擬力方向=G 反方向」。
//   raw76 兩粒符號只要同推算兜底套一致就 +1，實車反就改 −1（改完必重燒：兩粒都係裸 #define、串口改唔到）。
#define CS_ACCEL_LON_SIGN      (+1) // 未收口 A/B：raw76 縱向落屏符號
#define CS_ACCEL_LAT_SIGN      (+1) // 未收口 A/B：raw76 橫向落屏符號
#define CS_TAU_LON_MS      90       // §157：180→90（城市 0–60 緩速要 0.36 s 落定）
#define CS_TAU_LAT_MS      90       // 橫向同 τ ⇒ 入彎剪切唔准慢半拍
#define CS_BRAKE_HOLD_MS   500u     // 熱調保持窗（最後一次負 G 樣本之後）

// ---- 丝長同幀距脫鈐（尾唔食上一幀位置）⇒ 10Hz/30Hz 行同一物理會畫一樣长嘅丝 ----
//   ⚠ s_ext_ladder 留做 [CS] ext= 取證（=s_streak_f/CS_LEN_EXT_STEP）；冇人 parse ext=⇒改口徑安全，文書要跟。
#define CS_LEN_EXT_STEP    12       // [CS] ext= 取證桶寬（sf px /12 ⇒ 0..6）

// ---- 推送節流（鐵律：唔准拖累前景；量完先可以收緊）----
#define CS_PUSH_MIN_MS 33u          // 自主補推最小間隔 ≈ 30 Hz（閒置幀先至用佢）

// ---- 淡入/淡出（唔准 alpha 混合 ⇒ 用 LUT 上限逐級收：16→0）----
#define CS_LEVELS      16
#define CS_FADE_STEP_PER_S 8        // 每秒 8 級 ⇒ 入場/退場 ≈ 2 s

// ---- RGB565 亮度 LUT（鐵律 4：實色查表，背景純黑 ⇒ 查得嘅色直接即「光暈」）----
//   [紅線] 地基唔准降返落「從純黑無感浮現」嗰三格（最低格為「底唔准黑到睇唔到」而設）。
//   青表 0x02CC 暗青→0x47FF 亮青＋末段加 R 白熱頭；熱表 深紅→中段→頭段琥珀白（琥珀只佔頂兩級⇒「紅雨」非「橙霧」）。
class CyberStarfield {
public:
    // 同 §106 環直寫 NaviUIRingDirect 同形：复用 main.cpp hudRingFb/hudRingPushRect，唔另開第二條推送路。
    struct Port {
        uint16_t* (*fb)(void);                    // 而家推上屏嗰塊 466×466 draw buffer
        void (*push_rect)(int x0, int y0, int x1, int y1);
    };

    static void init();                            // boot 呼叫一次（鋪場粒子池）
    static void attach(const Port* p);             // 環直寫 attach 之後順手掛

    // 每幀一次（naviui 渲染段、同 gmeter 同一個 tick 叫，唔准第二處）：食 dt 做流速積分＋G 合成＋形態，寫「本幀幾何」唔碰 framebuffer。
    //   速度只驅動流速、|G|（合矢量）只驅動丝長；流速食向量（vy 方向＝虛擬力方向＝縱向 G 反方向）、剪切推 X 頭位累積。
    //   accel_* 兩欄落屏前先食 CS_ACCEL_LON/LAT_SIGN，再同 set_g_fallback 推算值一次取大（CS_FB_MIN_Q8 仲裁）。
    static void updateTelemetry(uint16_t speed_kmh, uint8_t gear, uint32_t now_ms,
                                int8_t accel_lon, int8_t accel_lat);

    // 推算兜底餵口（呼叫端＝NaviUI 星場段，本檔唯一來源；每幀喺 updateTelemetry 之前叫一次，唔准第二處）：
    //   單位同 raw76 兩欄（tic，÷30≈G ⇒ 同 CS_ACCEL_NUM_Q8/DEN 刻度）。fb_lon＝車速導數（鉗 ±127）；fb_lat＝v²·tanδ/L 同式。
    //   ⚠ 訊號衛生屬**餵方**職責：低速扭盡舵≈1G（幾何合法但泊位用）⇒ CS_FB_MIN_SPEED_KMH 閘；縱向衝量過新鮮期（GM_SAMPLE_HOLD_MS）餵 0，唔准把一個 Δv 講成持續 G。
    //   ⚠ 呢度唔係第二份物理：G 球（HUD_GMETER）另食純推算、冇混入 raw76，兩邊口徑唔同屬已知取態，見檔尾 INTEGRATION。
    static void set_g_fallback(int8_t fb_lon_tic, int8_t fb_lat_tic);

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
    //                   §159 起佢食**合矢量** |G| ⇒ 台階測試要睇 sf 跟 max(|rl|,|rr|) 連續爬
    //                   （橫滑桿單獨推都有數——呢條先係「彎道冇反應」收口嘅證據欄）；
    //   extLadder()   = streakF()/CS_LEN_EXT_STEP 取證桶（0..6）；
    //   lastBandRows()= 上一次 cs_active_band() 計到嘅帶高（×0.06 ms ＝推送賬）；
    //   drainPixelStat() = 自上次讀取以來嘅**光柵嘗試粒數**（讀後歸零 ⇒ 1 Hz 印即「粒/秒」）。
    // §159 新增四欄（全部係「仲裁／方向」取證，唔准存第二份狀態）：
    //   flowMagQ8()/vyQ8() = |flow| 同帶號 Y 流速（行號 space：vy>0＝向下掃、vy<0＝向上掃＝落煞；
    //     判「G 反方向」有冇生效唔靠眼，睇落煞嗰一刻 vy 有冇反號）；
    //   effLonQ8()/effLatQ8() = 仲裁**之後**嘅目標 tic（[CS] el=/er= ⇒ 一眼睇到呢一幀係咪
    //                            兜底頂上去，定 raw76 自己食住；改 CS_FB_MIN_Q8 就睇呢兩欄）
    static int  streakF();
    static int  extLadder();
    static int  lastBandRows();
    static uint32_t drainPixelStat();
    static int  flowMagQ8();
    static int  vyQ8();
    static int  effLonQ8();
    static int  effLatQ8();
};

#endif  // HUD_CYBERSTAR
#endif  // CYBER_STARFIELD_H
