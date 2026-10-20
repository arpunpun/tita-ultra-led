// ============================================================================
//  ChargeEnergyField.h — 充電背景「能量向心匯聚粒子流」（編譯期閘：HUD_CHARGE_FIELD）
//  粒子由 r≈212 出生、沿螺旋吸向核心 r=90；純整數，冇浮點/sqrt/三角函數。
//  [紅線 §106g] 一切直寫推送 X 必須 0..465 全寬，只准 Y 收窄；本場只郁角度＋半徑，唔開第二條推送路。
//  複寫路徑（唔行 LVGL 物件路）：同 naviui_ring_composite_rows 食「行距 466 切片」口徑，flush 掛鉤餵 buffer；閒置幀由 present() 用同一對 hudRingFb／hudRingPushRect 自主補推。
//
//  口徑分工（一數一載體，唔准互相插手）：kW→v_r／v_t／尾跡格數（單調）；r→色階（li=(CF_R_OUT−r)>>3）；時間→只推核心呼吸環（±2px），唔推粒子形態。
//    [紅線] kW 唔准推色表以外第二條顏色路；AC／DC 只由 CF_DC_KW_Q8 一刀揀表，色表切換唔准逐粒自主揀。
//
//  [紅線] 前景安全雙閘（兩條都要守）：
//    ① 幾何環帶閘：只在 90² ≤ r² ≤ 216² 落筆 ⇒ 中央 hero(R<88)＋SOC 環(218..224)構造上碰唔到；
//    ② 黑像素先寫閘：目標像素非 0x0000 ⇒ 無條件跳過 ⇒ 前景一筆墨落咗，場就喺嗰格讓位；呢條先係「前景 100% 唔會被蓋」嘅真載體，係讀取＋條件寫入，唔係 alpha 混合（鐵律 4）。
//    ③ self-erase（§152）：s_panelShadow 係持久鏡像、舊粒子冇人清而②又令新墨畫唔過舊粒 ⇒ 每幀繪製前先把「上幀實際寫入嘅一筆」逐格擦回 0（條件 *px == 上幀由同一份憑證復原嘅色）。
//  [紅線 §156] 擦除嗰幀只准食憑證：頭半徑／頭角／每格角距／格數／亮度級／表號全部逐粒存入，任何一項改食全域狀態，跨幀就擦錯格 ⇒ 螺旋永遠留渣（尤其 pdth 每格角距係逐粒值）。
//  [紅線 §168] 跨模組色值零重疊：本場 32 格 LUT 一旦同 CS／BG 任何表或 NaviUI 前景色有同值格，就會喺檔位交替淡入淡出窗口擦走別人像素。
//    故 DC 末格由規格書 0x47FF 改 0x4FFF（0x47FF==CS 青表末格）；同值與否由 tools/hud_simulator_v2.py [CF] 色閘逐格對帳，唔准靠目測。
//  [紅線] 收斂載體係 present()：佢嘅帶照「待擦 ∪ 待畫」聯集計，構造上包住每一粒待擦筆；細 slice（LVGL 脏區）只能延後收口、唔准要求佢獨力收口（一筆尾跡最長 ~29px 高過任何脏區）。
//  推送代價（唔准講冇代价）：present() 帶鋪满環帶 ⇒ 每推送食 ~1/3 幀距；落刀次序 CF_PUSH_MIN_MS 降頻 → CF_MAX_PARTICLES 減粒 → CF_TAIL_* 收短，改前先在板上量 [FRAMESTAT]/[FLUSH_STAT]。
//  未收口（上板先答，唔准當已證）：CF_V_R_*／CF_V_T_*／CF_TAIL_* 三組刻度、CF_DC_KW_Q8 條 AC／DC 代理線（總線冇載體，見 HudFeatures 檔頭）。
// ============================================================================
#ifndef TITA_CHARGE_ENERGY_FIELD_H
#define TITA_CHARGE_ENERGY_FIELD_H

#include <stdint.h>
#include "HudFeatures.h"

#if HUD_CHARGE_FIELD

// ---- 面板／環帶幾何（鐵律 2：一律平方比較，唔開根號）----
#define CF_SCREEN      466
#define CF_C           233          // 圓心（0..465 制，同 main.cpp SCREEN_WIDTH 口徑）
#define CF_R_IN          90         // 內緣閘＝核心吸收半径（用家規格 90 px）
#define CF_R_IN2    (90 * 90)       // 8100
#define CF_R_OUT        216         // 外緣閘 ⇒ 同 SOC 環內緣 218 留 2 px 縫（唔准重疊）
#define CF_R_OUT2   (216 * 216)     // 46656
#define CF_R_SPAWN_MIN  195         // 重生帶（用家規格 195..214）
#define CF_R_SPAWN_MAX  214

// ---- 池（鐵律 5：DRAM 靜態，sizeof 由 .cpp static_assert 鎖死）----
#define CF_MAX_PARTICLES 40         // 40×28 B = 1,120 B DRAM（＋共用弦表 2 KB）

// ---- 物理口徑（全部 Q8 px/s；dt 一律鉗 8..250 ms，同 §106 環／CS 口徑）----
//   徑向：v_r = 10 px/s + kW·7/32 ⇒ 11 kW(慢充) ≈ 12 px/s、250 kW ≈ 65 px/s
//         ⇒ 124 px 路程 250 kW 行 ~2 s（「吸落核心」嘅節奏），11 kW 行 ~10 s（慢而活）
#define CF_V_R_BASE_Q8  2560
#define CF_V_R_NUM         7
#define CF_V_R_DEN        32
//   切向：v_t = 20 px/s + kW·3/8 ⇒ 250 kW ≈ 116 px/s；ω = v_t/r ⇒ **1/r 渦流**
//         （r=216 疏、r=90 密：同一粒越近核心轉得越急，就係規格書嗰句「越接近越急」）
#define CF_V_T_BASE_Q8  5120
#define CF_V_T_NUM         3
#define CF_V_T_DEN         8
//   逐粒徑向速度散布 ×0.78..×1.22（Q8 200..312）：冇呢粒就係一圈圈同心環同時到站
#define CF_JIT_MIN_Q8    200
#define CF_JIT_MAX_Q8    312

// ---- 尾跡（用家規格 10..28 px；§156 紀律：長度定義喺 **px**，唔食幀距 ⇒
//     枱架 10 Hz 同板 30 Hz 畫出一樣長嘅尾，判詞先對得齊）----
#define CF_TAIL_BASE      10        // 0 kW 都有嘅細尾
#define CF_TAIL_MAX       28        // 封頂 ⇒ 光柵步數有界
#define CF_TAIL_NUM        9        // +18 px @ 250 kW（9/32000 × kw_q8）
#define CF_TAIL_DEN    32000
#define CF_TAIL_CELL_PX    2        // 一格 = 2 px 路程（徑向 2 px ＋ 弧長 2 px）
#define CF_TAIL_CELLS_MAX (CF_TAIL_MAX / CF_TAIL_CELL_PX)   // 14 格

// ---- 亮度（色階由半徑單調推出，唔開逐粒旋鈕）----
#define CF_LEVELS       16
#define CF_LI_SHIFT      3          // li = (CF_R_OUT − r) >> 3 ⇒ 216→0、90→15
#define CF_HEAD_CORE_BOOST 2        // 頭部 2×2 星核抬呢多級（淡入封頂要預留）
#define CF_DRAW_MIN_LI     1        // 唔准落 LUT[0]：0 格係「地板預留」，落筆最低 1 級
#define CF_FADE_STEP_PER_S 8        // 每秒 8 級 ⇒ 入場/退場 ≈ 2 s

// ---- AC／DC 一刀（總線冇載體 ⇒ 功率代理，見檔頭紅字）----
//   ⚠ 閾值本體喺 HudFeatures.h `HUD_DC_PROXY_KW`：前景功率副行／「km」／刻記顏色
//     食同一粒 ⇒ 場色同字色構造上唔會分岔（呢度只負責換成 Q8）。
#define CF_DC_KW_Q8  (HUD_DC_PROXY_KW * 256)  // ≥ 25 kW 用 DC 冰青表，否則 AC 霓虹綠表
#define CF_KW_CEIL_Q8 (350 * 256)   // 訊號衛生鉗位（v3 DC 峰 250 kW，留頭數）

// ---- 核心呼吸能量環（中點圓，零三角函數；只郁半徑 ⇒ 帶聯集同粒子一樣算法）----
#define CF_HALO_R         93        // 基準半徑（91..95 全部落喺 90² 閘內，唔准貼 90）
#define CF_HALO_AMP_PX     2        // 呼吸幅度 ±2 px
#define CF_HALO_PERIOD_MS 2600u     // 一呼一吸
#define CF_HALO_LI_BASE    8        // 收縮時最亮（li = BASE − off ⇒ off=−2 ⇒ 10）

// ---- 推送節流（鐵律：唔准拖累前景；量完先可以收緊）----
#define CF_PUSH_MIN_MS  33u         // 自主補推最小間隔 ≈ 30 Hz（閒置幀先至用佢）

class ChargeEnergyField {
public:
    // 同 §106 環直寫（NaviUIRingDirect）／CyberStarfield::Port 完全同形：
    //   main.cpp 嗰對 hudRingFb／hudRingPushRect 直接复用，唔另開第二條推送路。
    struct Port {
        uint16_t* (*fb)(void);
        void (*push_rect)(int x0, int y0, int x1, int y1);
    };

    static void init();
    static void attach(const Port* p);

    // 每幀一次（充電版面嗰段，全檔唯一呼叫點，唔准第二處）：
    //   吃 dt 做徑向／切向積分＋色表＋尾長，寫入「本幀幾何」，唔碰 framebuffer。
    //   ⚠ power_kw_q8 係 Q8 整數千瓦（由呼叫端一次性喺總線 float 邊界轉好，
    //     本模組逐幀路徑零浮點）；on = 充电版面而家係咪要場（NaviUI 語意，本檔唔猜）。
    static void updateField(int32_t power_kw_q8, int on, uint32_t now_ms);

    // flush 掛鉤：buf 係「行距 466、第 0 行對應絕對 y_first」嘅切片，只複寫 [y_first, y_last]。
    static void composite(uint16_t* buf, int y_first, int y_last);

    // 閒置幀自主補推（X 恆 0..465 全寬，只准 Y 收窄——§106g）；帶高＝「待擦 ∪ 待畫」聯集。
    static bool present(uint32_t now_ms);

    // ---- 取證（HUD_DEBUG_UI 印 [CF] 行用）：真相只有 .cpp 嗰啲檔案靜態，呢度唔存第二份 ----
    static int  level();            // 淡入/淡出閘 0..15（0＝完全不畫，但仍要擦）
    static bool isActive();         // level > 0
    static int  vrQ8();             // 本幀徑向速度 Q8 px/s（[CF] vr=）
    static int  vtQ8();             // 本幀切向速度 Q8 px/s（[CF] vt=）
    static int  tailPx();           // 本幀尾長 px（[CF] tail=，10..28）
    static int  haloR();            // 本幀呼吸環半徑 px（[CF] halo=）
    static bool isDc();             // 而家食邊張表（1=DC 冰青／0=AC 綠）
    static int  lastBandRows();     // 上一次 cf_active_band() 計到嘅帶高（×0.06 ms＝推送賬）
    static uint32_t drainPixelStat();// 自上次讀取以來光柵嘗試格數（讀後歸零 ⇒ 1 Hz 印即 px/s）

    // ---- 收斂驗收专用（host 真碼 harness ＋ 板上 [CF] pend= 兩邊食同一個 getter）----
    //   判「退場 residue == 0」要睇成個池有冇未結清嘅憑證＋淡出係咪真係收到零；
    //   呢兩粒唔係第二份狀態，只係將檔案靜態包一層（CS 嗰套 getter 同一道理）。
    static int  pendingDrawn();     // 仲有幾多粒 pdrawn=1（含呼吸環；收斂後必須 0）
    static int  poolBytes();        // DRAM 帳：池＋弦表，回報用
};

#endif  // HUD_CHARGE_FIELD
#endif  // TITA_CHARGE_ENERGY_FIELD_H
