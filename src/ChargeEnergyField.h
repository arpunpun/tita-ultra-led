// ============================================================================
//  ChargeEnergyField.h — 充電狀態背景「能量向心匯聚粒子流」（編譯期閘：HUD_CHARGE_FIELD）
//  ----------------------------------------------------------------------------
//  定位：只喺**充電版面**跑嘅全屏背景場。粒子由 r≈212 出生、沿螺旋被吸向核心 r=90，
//    同 D 檔星場（平行剪切「向外穿梭」）同 P 檔雷達（同心軌道漂浮）三者形態互斥 ⇒
//    用家一眼分得開「入緊電／行緊車／泊緊車」。純整數，冇浮點、冇 sqrt、冇三角函數。
//
//  口徑分工（一條賬一個載體，唔准互相插手）：
//    · **功率 kW** 推三樣：徑向流速 v_r（吸得快）、切向速度 v_t（渦得密）、尾跡格數
//      （10..28 px）——全部單調；
//    · **半徑 r** 推色階（越近核心越亮：li = (CF_R_OUT − r) >> 3 ⇒ 216→0、90→15）。
//    · §171：核心呼吸環（r93±2 中點圓）已按用家口徑刪走 ⇒ **時間唔推任何形態**；
//      刪佢唔係刪美觀，係刪一條會掩蓋「粒子根本畫唔到」嘅單一載體（見 .cpp cf_polar 案底）。
//    ⚠ kW 唔准推色表以外嘅第二條顏色路（AC／DC 只由 CF_DC_KW_Q8 一刀揀表）；
//      色表切換唔准逐粒自主揀 ⇒ 成場一個顏色語義先至讀得落。
//
//  ⚠ 點解唔行 LVGL 物件路（照 CyberStarfield 檔頭同一份實證，唔重複辯護）：
//    40 粒 = 40 個 lv_obj ⇒ 撐爆物件樹；一粒全屏物件＋invalidate ⇒ 本板 ~116 ms/幀。
//    ⇒ 本模組採**複寫路徑**：同 naviui_ring_composite_rows（§106b／§107）食同一個
//      「行距 466 切片」口徑，由 main.cpp flush 掛鉤餵 buffer；閒置幀由 present() 用
//      同一對 fb()/push_rect()（hudRingFb／hudRingPushRect）自主補推。
//
//  ⚠ 前景安全雙閘（用家規格，兩條都要守）：
//    ① 幾何環帶閘：只在 90² ≤ r² ≤ 216² 落筆 ⇒ 中央 hero（R<88 嘅閃電＋SOC＋%）
//      構造上永遠碰唔到，外圈 SOC 環（218..224）同埋屏邊同理；
//    ② 黑像素先寫閘：目標像素非 0x0000 ⇒ 無條件跳過 ⇒ 時鐘／續航／剩餘時間／狀態字
//      任何一筆墨落咢，場就喺嗰格讓位。呢條先係「前景 100% 唔會被蓋住」嘅真載體，
//      而且係**讀取＋條件寫入**，唔係 alpha 混合（鐵律 4）。
//    ③ §152 self-erase：s_panelShadow 係**持久鏡像** ⇒ 舊粒子像素冇人清，而②又令新墨
//      畫唔過舊粒頭上 ⇒ 唔收口就係條碼堆積。每幀繪製前先把「上幀實際寫入嘅一筆」
//      逐格擦回 0（條件 *px == 上幀由同一份憑證復原出嘅色，精確匹配）；
//      present() 推送帶 = 「待擦 ∪ 待畫」聯集；退場（level→0）照推一次把殘影擦清
//      ⇒ 退出充電版面時 residue = 0、pdrawn = 0（host 真碼收斂驗收，見檔尾判詞）。
//      ⚠ 擦除嗰幀**只准食憑證**：頭半徑／頭角／每格角距／格數／亮度級／表號全部逐粒
//        存入（§156 紀律）。任何一項改食全域狀態，跨幀就擦錯格 ⇒ 螺旋永遠留渣。
//
//  ⚠ 跨模組色值零重疊（§168 硬閘，唔係审美）：self-erase 認「色對得上先擦」⇒ 本模組
//    32 格 LUT 一旦同 CyberStarfield／BleGalaxyRadar 任何一張表、同埋 NaviUI 前景色
//    有同值格，就會喺檔位交替嘅淡入淡出窗口擦走別人嘅像素。故 DC 末格由規格書嘅
//    0x47FF 改 **0x4FFF**（0x47FF 正好 == CS 青表末格）；同值與否由
//    tools/hud_simulator_v2.py 嘅 [CF] 色閘逐格對帳，唔准靠目測。
//
//  ⚠ 推送治理（本板紅線，§106g 實證）：一切直寫推送 X 必須 0..465 全寬，只准 Y 收窄。
//    本模組嘅形態一律只喺**角度＋半徑**郁 ⇒ Y 聯集只由幾何決定，唔開第二條推送路。
//
//  ⚠ 未收口（上板先至答得到，唔准當已證）：
//    · CF_V_R_*／CF_V_T_*／CF_TAIL_* 三組刻度：250 kW ⇒ 65 px/s 徑向＋116 px/s 切向
//      係算出来嘅目標，枱架用 [CF] vr=/vt=/tail= 同屏上流速對數；
//    · CF_DC_KW_Q8 = 25 kW 呢條 AC／DC 代理線（總線冇載體，見 HudFeatures 檔頭）。
//
//  ── host 真碼實測（tools/charge_field_host.sh；六條劇本＋確定性重跑 × 八條閘全過）──
//    ⚠ 以下全部係 §171 修好 cf_polar 位移之後嘅數。§170 嗰版（514 px／183..189 行）係
//      「粒子構造上畫唔到、屏上淨返一圈呼吸環」量出来嘅，已經成帳作廢，唔准再引用。
//    DRAM 帳：池 40×28 = 1,120 B ＋ 兩張 LUT 64 B ＋ 共用弦表 2,048 B = **3,232 B**
//             （呼吸環嗰 7 粒檔案靜態 ~20 B 隨 §171 一齊刪走；BG 嗰邊因為搬表唔再持有
//              2 KB，成倉淨增量係 LUT＋池 ≈ 1.2 KB）；
//    落筆賬：每幀光柵嘗試 356.9 格（§170 舊帳 548 全部係嗰圈環）、盤上亮格峰值 **582 px**
//             （全幀路徑；細 slice(16) 316／細 slice(7) 271＝每幀只畫到入刀嗰截，屬路徑
//             形態唔係故障，故 host 閘⑧ 下限食最窄嗰條路＝200 格＋5 條半徑帶）；
//    推送賬：present() 每條帶 345..427 行（均 382.3）×0.06 ms（§131）= **22.9 ms/推送**
//             ⇒ 30 Hz 满帶食咗成個幀距。呢筆先係「場鋪满環帶 ⇒ 聯集接近成個環」嘅真代價
//             （CS 星場 port gate ⑦ 同口徑 p50=413／p95=443 ⇒ 同量級，而且兩場構造上唔會
//             同場：CF 只喺 P＋充電、CS 只喺 D），唔准講「冇代价」。落刀次序照倉內口徑：
//               CF_PUSH_MIN_MS 降頻 → CF_MAX_PARTICLES 減粒 → CF_TAIL_* 收短；
//               改之前要先喺板上量 [FRAMESTAT]/[FLUSH_STAT]，唔准憑目測拍板。
//    ⚠ 收斂保證嘅載體係 present()：佢條帶照「待擦 ∪ 待畫」計，構造上包住每一粒待擦筆。
//      細 slice（LVGL 脏區）**只能延後收口、唔准要求佢獨力收口**——一筆尾跡最長 ~29 px，
//      比任何脏區都高；host 有兩條劇本正係用嚟釘呢條界線（細 slice 入場 → present 退場
//      ⇒ residue 必返 0）。萬一板上將嚟只行脏區路徑而冇 present，本模組會越睇越冇嘢。
//    呢度捉到過三條構造性故障（留低做案底，唔准改口徑時忘記）：
//      ① 呼吸環（§171 已刪）冇食 §168「上幀未成條結清 ⇒ 本幀唔准畫新筆」紅線 ⇒ 半圈擦
//         唔走就被人覆蓋憑證，退場留低成圈 y139..327 殘影 1,994 格而 pendingDrawn()=0
//         （簿記自以為清淨）。佢仲有第二重案底：粒子全數画唔到嗰陣，佢係屏上唯一嘢 ⇒
//         閘⑧照綠、板上照見一圈 ⇒ 而家條閘改食半徑分佈，唔准再食总格數；
//      ② footprint 聯集計咗環帶外嘅格（重生 214 ＋ 尾 28 ⇒ r=242 > 面板）⇒ 推送帶被人鉗到
//         0..465，每刀都係全帶兼帶高假賬；現只計通過①環帶閘嘅格（帶高見上面實測）；
//      ③ §171：cf_polar 位移寫做 >>20（正確係先 >>8 再 >>14）⇒ 半徑 ×4 ⇒ 成班粒全部喺環帶
//         外，被閘① 100% 拒收，而 self-erase 簿記／rows／px 全部照樣「正常」——因為 px=
//         只計**真係寫落去**嘅格，寫唔落就连計都唔計。案底要義：「有簿記」≠「有畫嘢」，
//         收斂閘一定要有一條「屏上有墨、而且墨有分佈」嘅正向閘先至捉得到失敗。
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
    static bool isDc();             // 而家食邊張表（1=DC 冰青／0=AC 綠）
    static int  lastBandRows();     // 上一次 cf_active_band() 計到嘅帶高（×0.06 ms＝推送賬）
    static uint32_t drainPixelStat();// 自上次讀取以來光柵嘗試格數（讀後歸零 ⇒ 1 Hz 印即 px/s）

    // ---- 收斂驗收专用（host 真碼 harness ＋ 板上 [CF] pend= 兩邊食同一個 getter）----
    //   判「退場 residue == 0」要睇成個池有冇未結清嘅憑證＋淡出係咪真係收到零；
    //   呢兩粒唔係第二份狀態，只係將檔案靜態包一層（CS 嗰套 getter 同一道理）。
    static int  pendingDrawn();     // 仲有幾多粒 pdrawn=1（收斂後必須 0）
    static int  poolBytes();        // DRAM 帳：池＋弦表，回報用
};

#endif  // HUD_CHARGE_FIELD
#endif  // TITA_CHARGE_ENERGY_FIELD_H
