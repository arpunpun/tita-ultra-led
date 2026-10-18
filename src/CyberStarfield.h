// ============================================================================
//  CyberStarfield.h — D 檔背景「賽博空間粒子流」（編譯期閘：HUD_CYBERSTAR）
//  ----------------------------------------------------------------------------
//  定位：全屏背景星場，車速輻射穿梭＋**總線真值 G**（raw76 accelLongitudinal/
//    accelLateral，§149 起唔再推算）驅動嘅三種視覺：加速拉絲、煞車/動能回收
//    反衝（琥珀→紅）、彎道消失點偏移。純整數，冇浮點、冇三角函數、冇 sqrt。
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
//   ① 中央禁區：投影後 r² < 20²（或 r² > 226²）嘅像素**唔寫**——§152 起死區收到
//     極小圓心（防輻射中心過曝），閱讀區保護全部交俾②；嫌密就得回調 CS_R_IN；
//   ② 黑像素才寫：目標像素非 0x0000 ⇒ 跳過。AMOLED 背景恆黑，前景任何墨
//     （數字／弧／環軌跡／光毯）落筆後一定非黑 ⇒ 呢條先係「粒子永遠喺最底」
//     嘅真正載體；佢係**讀取＋條件寫入**，唔係 alpha RMW（鐵律 4）。
//   ③ §152 self-erase：shadow 係**持久鏡像**（hudRingFb＝s_panelShadow，LVGL 只重繪
//     髒區）⇒ 舊星像素唔會有人清，而②又令新星畫唔過舊星頭上＝條碼堆積根因。
//     每幀繪製前先把「上幀實際寫入嘅線」逐像素擦回 0（條件 *px==上幀色，精確
//     匹配）；present() 推送帶＝「待擦 ∪ 待畫」聯集；退 D 檔（level→0）照推一次
//     把殘影擦清。②③合體先至係完整閉環：②保前景，③保自己唔留痕。
//
//  ⚠ 推送治理（本板紅線，§106g 實證）：一切直寫推送 X 必須 0..465 全寬，
//     只准 Y 收窄。present() 就係咁做（帶高＝本幀可見粒子 y 聯集）。
//
//  ⚠ 未收口（上板先至答得到，唔准當已證）：
//   · 總線 G 刻度／符號（§149 換來源後嘅新懸案）：÷30≈G 係 2026-10-10 一日實車單樣本，
//     accelLateral 正負方向未對過駕駛員視角 ⇒ CS_LAT_SIGN/CS_LON_SIGN 只做符號 A/B 旋鈕，
//     枱架用 hud_simulator 兩粒 G-Force 滑桿＋ [CS] rl=/rr= 行校對；
//   · 全帶推送嘅行數成本：環帶鋪滿 ⇒ 聯集行數可能 ~300+（甚至接近全屏 453 行），推送時間
//     照 §131 模型 ~0.06 ms/行 ⇒ 單次 present ≈ 20 ms。若枱架測到拖累前景，
//     落刀次序照倉內口徑：CS_PUSH_MIN_MS 降頻 → CS_MAX_PARTICLES 減粒 →
//     先量 [FRAMESTAT]/[FLUSH_STAT] 再改，唔准憑目測拍板。
//     §155 已將呢筆賬變成**板上可直讀**：[CS] 行加 `ext= rows= px=` ⇒ 未接
//     [FRAMESTAT]（佢只喺 -rdiag 系存在）都可以先算「帶高×0.06 ms」同「光柵粒/秒」，
//     再由用家決定有冇必要加 `-cs-rdiag` 交叉量 p50；**本批唔燒錄**，全部待上板。
//   · §155 抬高地基嘅代價：LUT 級 0 已經係肉眼級亮度 ⇒ 「淡入 2 s」嘅頭半秒唔再係
//     由黑慢慢升，而係「暗但已經見到」；呢個係用家判詞「很不明顯」嘅直接取態，
//     收口要枱架睺（唔准當已證）。
// ============================================================================
#ifndef CYBER_STARFIELD_H
#define CYBER_STARFIELD_H

#include <stdint.h>
#include "HudFeatures.h"

#if HUD_CYBERSTAR

// ---- 面板／禁區幾何（鐵律 2）----
#define CS_SCREEN      466
#define CS_C           233          // 圓心（0..465 制，同 main.cpp SCREEN_WIDTH 口徑）
#define CS_R_IN        20           // §152：105→80→20——前景自保全部交俾②黑像素，死區只留極小圓心
#define CS_R_IN2       (20 * 20)    // 距離判定一律平方比較（鐵律 3：唔准 sqrt）
#define CS_R_OUT       226          // §150：對齊設計稿 R_OUTER_LIMIT（圓邊多 2 px 保護帶）
#define CS_R_OUT2      (226 * 226)  // 51076（即設計稿 R_OUTER_SQ）
//   §155 **重生半徑帶**（本檔最實質的一條密度槓桿，數值唔係估）：舊路徑粒子一律喺
//     z=FAR 平面、以「環帶內隨機方向」重生 ⇒ 出生屏幕半徑 r∈[20,226] 按**面積**分佈
//     （平均 r≈152），而 off∝1/z ⇒ 佢哋一生行到 r=226 就出帶，可見寿命 ∝ (1−r/226)。
//     host 鏡像（逐粒照抄固件整數路徑：xorshift32＋C 截斷除法，40 km/h、600 幀穩定態）實測：
//       出生帶 20..226 ⇒ **屏上只有 15.9 粒**（仲要係已修亮度映射之後）；
//       出生帶 20..90  ⇒ **33.4 粒**（同 44 粒池、同推送帶高）；20..60 ⇒ 36.8 粒但全部
//       擠在內圈出生 ⇒ 觀感差過 90，取 90。
//     ⚠ 呢條先至係「量太少」嘅主根：加粒（28→44）只由 10.1→15.9，**收窄出生帶**由
//     15.9→33.4。舊映像喺 40 km/h 實際每幀得 **3.1 粒**（面積分佈＋舊亮度映射雙殺），
//     再加 §155d 嘅 pdrawn 永久卡死 ⇒ 跑到最後係 **0 粒**（host 鏡像重現：1800 幀後
//     屏上亮粒歸零）。33.4 係「舊尾=上一幀位」模型嘅下限；徑向尾（§155c）會令
//     head 出帶而 tail 仍在帶 ⇒ 實際食到嘅密度更高。
#define CS_R_SPAWN_OUT   90
#define CS_R_SPAWN_OUT2  (90 * 90)

// ---- 粒子池（鐵律 5：編譯期常數、DRAM 靜態、零 malloc）----
//   §155：28→44。用家判詞「粒子太細、量太少」⇒ 「太少」有**三條**根，加粒係最弱嗰條
//     （40 km/h 穩定態實測屏上粒數，見上面 CS_R_SPAWN_OUT 段）：
//       舊映像 3.1 粒 → 修亮度映射（li 唔再變負，見 .cpp 光柵段）10.1 → 加粒至 44 15.9
//       → 收窄出生帶 33.4。⇒ 本批三條一齊落，缺一條就仍然係「睇唔到」。
//   成本口徑（呢條先算清，唔係估）：推送帶高 = min∪max y，舊 28 粒已鋪滿環 ⇒
//     帶本已 ~335 行（峰值 466＝全屏高），**加粒／加粗都唔加推送行**，只加光柵嘗試。
//     host 鏡像實測（44 粒、40 km/h、ext=2、1800 幀穩定態）：每幀 **2092 粒落筆**
//     ＋1330 粒俾黑像素閘剔走 ⇒ ~0.3 ms 級（240 MHz、每粒 read+compare+write）；
//     呢筆係**新增**賬，但細過一條全屏幀（§134：refr 111–136 ms）三個数量級。
//     ⚠ 真正嘅大頭一向係「帶高 466 行 ≈ 28 ms 推送」呢條（§155 冇令佢變差，
//     亦冇幫佢收口）⇒ 收口靠 -cs-rdiag 量 [FRAMESTAT] p50 A/B。DRAM：44×~40 B ≈ 1.8 KB。
#define CS_MAX_PARTICLES 44

// ---- Q8.8 定點（鐵律 3：每幀迴圈內冇 float／sin／cos／sqrt／浮點除法）----
//   全部 Q8 常量直接寫死整數（7221＝2.875·9.81·256 之类喺旁邊註明換算），
//   編譯期同運行期都唔准出现浮點。
#define CS_UNQ8(v)     ((v) >> 8)

// 世界係純透視投影：屏幕偏移(px_q8) = x_q8 * CS_FOCAL_Q8 / z_q8（整數除法，
//   每粒每幀兩次，44 粒 ⇒ 可接受；亮度照 z 喺 [NEAR,FAR) 全值線性分 16 格（§155，
//   舊 2^k 分桶會令 z≥16384 嗰一段構造上畫唔出），全程整數、唔使開根號）。
#define CS_Z_NEAR_Q8   512          // 2.0 世界單位（近裁剪：越界即重生）
#define CS_Z_FAR_Q8    24576        // 96.0（重生平面）
#define CS_FOCAL_Q8    1024         // 焦距 4.0：off = x*1024/z（z=512 時 ×2、z=24576 時 ÷24）
//   投影 overflow 邊界：x_q8 ≤ 226*6144＝1,388,544；×CS_FOCAL_Q8＝1.42e9 < 2^31 ✓（構造上撞唔到）

// ---- 物理口徑（§149：G 直接食 raw76 真·加速度總線欄位，唔再由 Δv／舵角推算）----
//   accelLongitudinal 8s@432／accelLateral 8s@440，刻度＝實車經驗 **÷30 ≈ G**
//   （Raw76Codec.cpp:266-268：加速 ~+25／回收 ~−19／橫向 ~±17）⇒
//   g_q8 = raw·256/30 = raw·128/15（整數 expr 恰好整除至 0.02 G 誤差內）。
//   ⚠ 刻度只有一日實車單樣本做據 ⇒ 枱架用 hud_simulator 兩粒 G-Force 滑桿跑 [CS]
//     rl=/rr= 對帳；唔啱就只准郁 CS_ACCEL_NUM_Q8/CS_ACCEL_DEN 一pair，唔准加第二條來源。
#define CS_ACCEL_NUM_Q8 128           // raw·128/15 ≡ raw/30 G
#define CS_ACCEL_DEN    15
#define CS_G_CEIL_Q8       768      // ±3.0G 鉗位（訊號衛生；raw ±127 ⇒ 理論 ±4.2G）
#define CS_TAU_LON_MS      180      // 縱向 EMA 時間常数（液壓感）
#define CS_TAU_LAT_MS      90       // 橫向 EMA 時間常数（跟手）
#define CS_BRAKE_HOLD_MS   500u     // 紅/琥珀調保持窗（最後一次負 G 樣本之後）

// ---- 視覺增益（A/B 旋鈕；符號未收口，見檔頭）----
#define CS_VZ_BASE_Q8  256          // v=0 時嘅漂浮速度 1.0 wu/s
#define CS_VZ_GAIN_Q8  384          // vz = base + v(m/s Q8)*1.5
#define CS_BRAKE_K_Q8  320          // −G 對輻射速度嘅拖累（每 1G 減 1.25 wu/s，下限 0.4）
#define CS_VP_LAT_GAIN 55           // 彎道消失點橫向偏移 px/G（符號＝枱架 A/B 旋鈕）
#define CS_VP_LON_GAIN 55           // 加減速時消失點纵向偏移 px/G（符號同上）
#define CS_LAT_SIGN    (+1)         // 未收口：實車證向心方向前先當 +1，A/B 只准郁呢粒
#define CS_LON_SIGN    (+1)         // 同上

// ---- §155 視覺強度旋鈕（只食 v_q8／g_lon_q8 呢兩粒**已算好**嘅數，物理段一字冇改）----
//   根因（用家判詞「日常好似會急加速＝等於冇效果」）：舊 `ext` 閘係 200/512 Q8
//   ＝ 0.78 G／2 G，而倉內實車參考值（Raw76Codec.cpp:266-268）係「加速 ~+25 tic
//   ≈0.83 G」⇒ 日常急加速**恰好貼住閘邊**，EMA 一 retard 就成日食 ext=0（冇拉絲）。
//   改做四檔階梯＋速度基本拖尾（行車即有輻射線，G 先至係「加長」而唔係「有／冇」）：
//     ext 0..4 ⇒ 拖尾沿射線朝消失點回縮 f = ext·CS_STREAK_STEP_Q8（Q8），
//     絲長 px = off·f/(256+f) ⇒ off=100 px 時 12.8／23.8／31.9／38.5 px（ext 1..4），
//     外圈 off=200 自動加倍。⚠ §155c：尾唔再食「上一幀位置」⇒ 絲長同幀距脫鈎
//     （枱架 10 Hz 同板 30 Hz 行同一條物理會畫出一樣長嘅絲，判詞先至對得齊）。
//   煞車（負 G）拖尾收回 0 檔，同 vz 減速同向。
#define CS_TAIL_V1_Q8   512         // v_q8 ≥ 512 ⇒ 7.2 km/h：有基本拖尾（行車即見）
#define CS_TAIL_V2_Q8  2048         // v_q8 ≥ 2048 ⇒ 28.8 km/h：巡航 3× 拉絲
#define CS_EXT_G1_Q8    96          // +0.375 G（≈+11 tic）⇒ 4×：日常急加速必然食到
#define CS_EXT_G2_Q8   320          // +1.25 G（≈+38 tic）⇒ 5×：launch／地板油
#define CS_EXT_MAX      4           // 階梯上限（钳死，唔准無限加長 ⇒ 光柵步數有界）
#define CS_STREAK_STEP_Q8 40        // 每檔加長幾多（Q8）；出廠 40 ⇒ ext4 峰 38.5 px@off100

//   粒子粗細：舊 1 px（near2 先至補一列 y+1）喺 466 ppi 圓屏等於「睇唔到」嘅主因之一。
//   §155 一律畫 2×2 方粒。點解唔逐粒變寬（近大遠小）：self-erase 要擦**上一幀實際
//   畫過嘅 footprint**，逐粒寬度就要再存一份憑證＋收斂證明 ⇒ 本檔採**常數寬度**，
//   擦除路徑自動對稱（§152 閉環零改動）。深度線索全部交俾亮度（LUT），唔交俾尺寸。
//   ⚠ 治理紅線照守：寬度只加喺 X＋一列 y+1；帶聯集早食咗 +1 行 ⇒ **唔多推一行**。
#define CS_PX_WIDE      2           // 1＝單粒（舊行為）；2＝2×2 方粒（§155 出廠）

// ---- 推送節流（鐵律：唔准拖累前景；量完先可以收緊）----
#define CS_PUSH_MIN_MS 33u          // 自主補推最小間隔 ≈ 30 Hz（閒置幀先至用佢）

// ---- 淡入/淡出（唔准 alpha 混合 ⇒ 用 LUT 上限逐級收：16→0）----
#define CS_LEVELS      16
#define CS_FADE_STEP_PER_S 8        // 每秒 8 級 ⇒ 入場/退場 ≈ 2 s

// ---- RGB565 亮度 LUT（鐵律 4：實色查表，背景純黑 ⇒ 查得嘅色直接即「光暈」）----
//   §155 兩張表全部**抬高地基**（用家：「在屏上看很不明顯」）＋索引口徑改：
//   · 舊映射 `li = 15 − (z>>10)`：z≥16384（FAR=24576 重生起計一段）⇒ li<0 ⇒ **成粒
//     唔畫**，而且只有 z<1024 先至食到最亮格 ⇒ 屏上永遠得一半密度、全部偏暗；
//   · 新映射：li 照 z 喺 [CS_Z_NEAR_Q8, CS_Z_FAR_Q8) **全值域線性**分 16 格
//     （整數乘除，粒粒有級，近粒先至係亮格）。
//   巡航/加速：0x02CC（G22/B12，肉眼級暗青）→ 0x07FF 亮青＋末段加 R 做白熱頭。
//   減速/動能回收：0x6880 暗火 → 0xFD40 琥珀峰（級 7）→ 0xF806 警示紅（G 回落）。
//   兩張表全部焗死喺 .cpp（DRAM_ATTR），唔准運行期砌。

class CyberStarfield {
public:
    // 同 §106 環直寫（NaviUIRingDirect）完全同形：main.cpp 嗰對
    //   hudRingFb／hudRingPushRect 直接复用，唔另開第二條推送路。
    struct Port {
        uint16_t* (*fb)(void);                    // 而家推上屏嗰塊 466×466 draw buffer
        void (*push_rect)(int x0, int y0, int x1, int y1);
    };

    static void init();                            // boot 呼叫一次（spawn 粒子池）
    static void attach(const Port* p);             // 環直寫 attach 之後順手掛

    // 每幀一次（喺 naviui 渲染段、同 gmeter 同一個 tick 呼叫，唔准第二處叫）：
    //   吃 dt 做粒子積分＋G 值合成＋投影，寫入「本幀幾何」，唔碰 framebuffer。
    //   ⚠ §149：G 來源改食 raw76 總線真值（int8 tic，÷30≈G）——steering 推算路徑已刪，
    //     本模組再冇「自己砌第二份物理」；speed 只驅動輻射速度 vz。
    static void updateTelemetry(uint16_t speed_kmh, uint8_t gear, uint32_t now_ms,
                                int8_t accel_lon, int8_t accel_lat);

    // flush 掛鉤（同 naviui_ring_composite_rows 同款口徑）：buf 係「行距 466、
    //   第 0 行對應絕對 y_first」嘅切片，只複寫 [y_first, y_last] 內嘅粒子像素。
    static void composite(uint16_t* buf, int y_first, int y_last);

    // 自主補推（冇其他髒區嘅閒置幀）：把本幀 y 聯集鎖成全寬帶推上去；
    //   內部已食 CS_PUSH_MIN_MS 節流。回 true＝呢次真係推咗。
    static bool present(uint32_t now_ms);

    // 取證（HUD_DEBUG_UI 印行用／§146 G 球交接判詞用）——真相只有 .cpp 一份，
    //   呢度唔准存第二份狀態：
    static int  gLonQ8();
    static int  gLatQ8();
    static int  level();
    static bool isActive();
    // §155 成本取證（判「有冇拖累前景」唔准目測；HUD_DEBUG_UI 先食）：
    //   extLadder()   = 本幀拖尾檔位（0..CS_EXT_MAX），同 [CS] lon= 對帳即知閘啱唔啱；
    //   lastBandRows()= 上一次 cs_active_band() 計到嘅帶高（推送成本 ∝ 行數，§131 模型
    //                   0.06 ms/行 ⇒ rows×0.06 ms 就係本模組嘅推送賬）；
    //   drainPixelStat() = 自上次讀取以來嘅**光柵嘗試粒數**（讀後歸零 ⇒ 1 Hz 印即「粒/秒」；
    //                   閘門剔走嘅唔計，量嘅係實際做嘅工）。
    static int  extLadder();
    static int  lastBandRows();
    static uint32_t drainPixelStat();
};

#endif  // HUD_CYBERSTAR
#endif  // CYBER_STARFIELD_H
