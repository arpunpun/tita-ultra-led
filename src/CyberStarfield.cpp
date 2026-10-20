// ============================================================================
//  CyberStarfield.cpp — §158 平行剪切場「warp rain」（全部逐幀路徑零浮點、零 malloc、零 LVGL 物件）
//  口徑與設計理由見 CyberStarfield.h 檔頭；本檔只寫實現，唔重複辯護。
// ============================================================================
#include "CyberStarfield.h"

#if HUD_CYBERSTAR

#include <stddef.h>                 // size_t（成條透視路徑刪走之後舊 <string.h> 嗰份唔再遞俾）
#include "esp_attr.h"

// §158：透視投影成條刪走（z／焦距／反推出生半徑／消失點偏移全部唔再存在）⇒ 逐幀路徑
//   得返移位同一次除法，連 Bresenham 都唔使（丝就係豈列 ＋ 整數剪切）。

// ----------------------------------------------------------------------------
// 16 級實色 LUT（鐵律 4：查表即色，冇混合）。索引 0＝最暗、15＝最亮。
//   §155 條規照守：地基唔准降返落「從純黑無感浮現」嗰三格（用家判詞「在屏上看很不明顯」）。
//   青表：0x02CC 暗青（G22/B12，肉眼級）→ 0x47FF 亮青，級 12..15 加 R 做白熱頭。
//   熱表（§158 由用家參考圖**逐粒取色**反推；錨點 (48,12,8)→(120,44,40)→(168,62,52)→
//     (248,208,150) 線性插值後量化 RGB565，亮度梯 22..214 單調）：最低一格 (48,12,8)
//     就係為咇住「底唔准黑到睇唔到」，琥珀白只佔頂兩級 ⇒ 成場讀落係「紅雨」唔係「橙霧」。
//   ⚠ self-erase 認「上幀色 ＋ 上幀表號 plut」兩樣 ⇒ 兩張表就算有同值格都唔會互相擦錯；
//     表長必須 == CS_LEVELS（下面 static_assert 鎖死）。
// ----------------------------------------------------------------------------
static DRAM_ATTR uint16_t s_lut_cyan[CS_LEVELS] = {
    0x02CC, 0x032D, 0x036F, 0x03D0, 0x0431, 0x0492, 0x04D4, 0x0535,
    0x0596, 0x05F7, 0x0639, 0x069A, 0x16FB, 0x275C, 0x379E, 0x47FF
};
static DRAM_ATTR uint16_t s_lut_hot[CS_LEVELS] = {
    0x3061, 0x3081, 0x38A2, 0x40C2, 0x48E3, 0x5103, 0x6124, 0x6944,
    0x7965, 0x8985, 0x99C6, 0xA9E6, 0xBA87, 0xD348, 0xE4ED, 0xFE92
};
static_assert(CS_LEVELS == 16, "LUTs are 16-entry by construction");

// ----------------------------------------------------------------------------
// 粒子池（DRAM 靜態；鐵律 5）。§158 每粒只有三樣幾何：列 x（重生後恆定）、
//   頭行 y（Q8，每幀 +flow·dt·dq）、深度 dq；其餘形態全部由呢三樣單調推出。
//   —— §152 self-erase 憑據（§156 紀律、§158 升級）——
//   shadow buffer 係持久鏡像（hudRingFb＝s_panelShadow），LVGL 只重繪髒區 ⇒ 舊星像素
//   永遠留低，而黑像素閘又令新墨畫唔過舊星頭上 ⇒ 條碼堆積係構造問題，唔係調參問題。
//   ⚠ 本版存嘅係**繪製輸入**（頭位／丝長／線寬／亮度級／表號／剪切）而唔係色值：
//     cs_stroke 係「輸入 → 逐格色」嘅純函數，而所有輸入嘅浮動源（s_level／s_hot／L／
//     shear）已經喺落筆嗰幀 capture ⇒ 擦除嗰幀重算必然得出同一個色。旧 §156 要存三色
//     係因為嗰陣幾何（mid）可以重算、色值唔可以。同一條規兩版都係：
//     **唔准喺擦除嗰幀讀任何會郁嘅全域狀態。**
//   ⚠ pshear 必存**逐粒**值而唔准食全域：全域剪切一旦跨幀變（入彎中右腳郁），斜線每一列
//     都會擦錯一位 ⇒ 永遠留渣。
// ----------------------------------------------------------------------------
struct CsParticle {
    int32_t  y_q8;          // 頭行 y（Q8 px 絕對坐標；flow 恆正 ⇒ 單調向下）
    uint32_t phid;          // 上幀實際繪製所屬嘅 s_frame_id（同幀多區 composite 唔准重複擦）
    int16_t  x;             // 列（重生後恆定＝平行場嘅「軌道」；加粗只喺 X ⇒ 零推送賬）
    int16_t  phx, phy;      // 上幀頭位（憑證）
    int16_t  pshear;        // 上幀剪切 Q8（憑證，見上面紅字）
    uint16_t dq;            // 深度 Q8.8（CS_DQ_MIN_Q8..CS_DQ_MAX_Q8）＝形態嘅唯一來源
    uint8_t  ln;            // 本幀丝長 px = min(L·dq, CS_LEN_MAX)
    uint8_t  visible;       // 頭或尾有任何一粒像素落喺盤內
    uint8_t  pln, plw, pli; // 上幀丝長／線寬（圆點時＝尺寸帶 0/1/2，見 cs_dot_tier）／亮度級（憑證）
    uint8_t  plut;          // 上幀用邊張表（0=青 1=熱）
    uint8_t  pdrawn;        // 有未結清嘅繪製痕跡（1＝要擦）
};
static DRAM_ATTR CsParticle s_p[CS_MAX_PARTICLES];
static_assert(sizeof(CsParticle) == 28, "DRAM 帳：52 粒 × 28 B = 1.46 KB（舊 44×48 = 2.11 KB）");

static DRAM_ATTR uint32_t s_rng = 0x9E3779B9u;   // xorshift32（零分配、可重現）

// —— 遙測/物理狀態 ——
static int32_t  s_g_lon_q8 = 0;        // EMA 後縱向 G（+加速／−煞車；來源＝raw76 總線真值）
static int32_t  s_g_lat_q8 = 0;        // EMA 後橫向 G（同上）
static uint32_t s_brake_hold_until = 0;
static uint32_t s_last_now_ms = 0;
static uint32_t s_last_push_ms = 0;
static uint32_t s_frame_id = 1;   // 每次 updateTelemetry 遞增；phid 用黎防同幀多區重複擦除
static int      s_level = 0;           // 淡入/淡出閘（0＝完全不畫）
static int      s_shear = 0;           // 本幀剪切 Q8（繪製輸入；擦除食逐粒 pshear）
static int      s_hot = 0;             // 本幀用唔用熱表
static const CyberStarfield::Port* s_port = nullptr;
// —— 成本/行為取證（只俾 HUD_DEBUG_UI 嗰行 [CS] 食；唔係第二份物理狀態）——
static int      s_streak_f = 0;      // §158：深度 1.0 時嘅丝長 px（0..CS_LEN_MAX）
static int      s_ext_ladder = 0;    // = s_streak_f/CS_LEN_EXT_STEP 嘅取證桶（0..6）
static int      s_band_rows = 0;     // 上一次 cs_active_band() 計到嘅帶高（推送成本指標）
static volatile uint32_t s_stat_px = 0; // 光柵嘗試粒數累計（drain 後歸零）

// ----------------------------------------------------------------------------
// 工具：全整數、全無分支炸裂。
// ----------------------------------------------------------------------------
static inline uint32_t cs_rng32(void) {
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;
    return s_rng;
}

static inline int cs_clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// 環帶判定（鐵律 2：平方比較，唔開根號）。§158 起 CS_R_IN=0 ⇒ 只剩外沿閘，但判據形式
//   唔准開第二份；中央閱讀區保護全部交俾「黑像素先寫」閘。
static inline bool cs_in_band(int x, int y) {
    const int dx = x - CS_C, dy = y - CS_C;
    const int32_t r2 = dx * dx + dy * dy;
    return (r2 >= CS_R_IN2) && (r2 <= CS_R_OUT2);
}

// 重生：喺**盤內**抽一個格（列 dx ＋ 驗收用嘅 dy，只用平方比較），由盤頂外面重新入場。
//   dx 嘅邊緣分佈 ∝ 弦長（dy 喺方內均勻、只有盤內先收）⇒ 中心密、邊緣疏，同參考圖嘅
//   密度梯度對齊；唔准改做「dx 直接均勻」，否則兩側會過密成柵欄。
//   深度 dq 逐粒重新擲 ⇒「近嘢快／長／粗／亮」四條一次過跟 dq，唔使另開旋鈕。
//   8 次全唔中嘅兜底係中心列（miss 機率 (1−π/4)^8 < 4e-6）——寧願犧牲均勻度都唔准浮點歸一化。
static void cs_respawn(CsParticle& p) {
    int dx = 0;
    for (int tries = 0; tries < 8; tries++) {
        const int ax = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        const int ay = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        if (ax * ax + ay * ay <= CS_R_OUT2) { dx = ax; break; }
        if (tries == 7) dx = 0;
    }
    p.x = (int16_t)(CS_C + dx);
    p.y_q8 = (int32_t)(CS_C - CS_RAIL) << 8;      // 頭喺盤頂外面：丝由「冇」慢慢伸入帶
    p.dq = (uint16_t)(CS_DQ_MIN_Q8 + (cs_rng32() % (CS_DQ_MAX_Q8 - CS_DQ_MIN_Q8 + 1)));
    p.ln = 0;
    p.visible = 0;
}

// ----------------------------------------------------------------------------
// init / attach
// ----------------------------------------------------------------------------
void CyberStarfield::init() {
    s_rng = 0x9E3779B9u;
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        cs_respawn(s_p[i]);
        // 開機分佈：y 喺成條軌道 [頂, 底] 均勻（唔准粒粒由頂邊排成一支隊落嚟）
        s_p[i].y_q8 = ((int32_t)(CS_C - CS_RAIL) + (int32_t)(cs_rng32() % (2u * CS_RAIL))) << 8;
        s_p[i].pdrawn = 0;                 // 池係靜態零初始化，呢行只係把意圖寫明（起錨安全）
    }
    s_g_lon_q8 = 0; s_g_lat_q8 = 0;
    s_level = 0;
    s_last_now_ms = 0; s_last_push_ms = 0;
    s_frame_id = 1;
    s_shear = 0; s_hot = 0;
    s_streak_f = 0; s_ext_ladder = 0; s_band_rows = 0; s_stat_px = 0;
    s_brake_hold_until = 0;
}

void CyberStarfield::attach(const Port* p) { s_port = p; }

// ----------------------------------------------------------------------------
// 每幀：dt → G 合成（同 §S3 同款訊號衛生）→ 流速／丝長／剪切／色表 → 逐粒推進＋形態
//   ⚠ 呢度只推幾何、唔碰 framebuffer（寫入由 composite/present 兩條路負責）。
// ----------------------------------------------------------------------------
void CyberStarfield::updateTelemetry(uint16_t speed_kmh, uint8_t gear, uint32_t now_ms,
                                     int8_t accel_lon, int8_t accel_lat) {
    uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
    s_last_now_ms = now_ms;
    s_frame_id++;                                 // 幀號（self-erase 判「同幀唔准重擦」）
    dt = cs_clampi((int)dt, 8, 250);              // 幀距鉗位（同 §106 環口徑）

    // —— 淡入/淡出（非 D ⇒ 只郁 level，唔算物理 ⇒ 省電）——
    const bool want_on = (gear == 'D');
    if (want_on) {
        if (s_level < CS_LEVELS) {
            // 每秒 CS_FADE_STEP_PER_S 級：用 dt 累積，唔靠幀數（§143 #6 口徑）
            static uint32_t acc = 0;
            acc += dt;
            while (acc >= 1000u / CS_FADE_STEP_PER_S && s_level < CS_LEVELS) {
                acc -= 1000u / CS_FADE_STEP_PER_S;
                s_level++;
            }
        }
    } else if (s_level > 0) {
        static uint32_t acc_off = 0;
        acc_off += dt;
        while (acc_off >= 1000u / CS_FADE_STEP_PER_S && s_level > 0) {
            acc_off -= 1000u / CS_FADE_STEP_PER_S;
            s_level--;
        }
        if (s_level == 0) {                        // 完全退場：釋放跟隨器（下次入場由零起手）
            s_g_lon_q8 = 0; s_g_lat_q8 = 0;
            s_brake_hold_until = 0;
            s_hot = 0; s_shear = 0;                // 呢兩粒只俾「畫」用；擦除食逐粒憑證
        }
    }
    if (s_level == 0) return;                      // 退場中照樣要推多一次擦殘影（present 嗰邊計）

    // —— §149：G 直接食 raw76 總線真值（int8 tic，÷30≈G ⇒ Q8 = raw·128/15）——
    //   推算路徑（Δv/Δt 同 v²·tanδ/L）成條移除：判據只准有一份，而且真值唔使造假。
    const int32_t lon_target_q8 = cs_clampi(((int32_t)accel_lon * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                            -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
    const int32_t lat_raw_q8    = cs_clampi(((int32_t)accel_lat * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                            -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
    if (accel_lon < 0) s_brake_hold_until = now_ms + CS_BRAKE_HOLD_MS;   // 熱調保持窗

    // —— 一階整數 EMA：e += (t − e)·α，α_q8 = 256·dt/(dt+τ)（整數除法，每幀各一次）——
    //   §151 微步補償：step 被 >>8 截斷成 0 而仍未達目標 ⇒ 行 1 Q8（0.004 G）慢步。
    //   符號由 target 比較決定 ⇒ 構造上過唔咗頭；液壓感（α）一字冇改。
    {
        const int32_t a_lon = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LON_MS);
        int32_t step = ((lon_target_q8 - s_g_lon_q8) * a_lon) >> 8;
        if (step == 0 && lon_target_q8 != s_g_lon_q8) step = (lon_target_q8 > s_g_lon_q8) ? 1 : -1;
        s_g_lon_q8 += step;
        const int32_t a_lat = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LAT_MS);
        step = ((lat_raw_q8 - s_g_lat_q8) * a_lat) >> 8;
        if (step == 0 && lat_raw_q8 != s_g_lat_q8) step = (lat_raw_q8 > s_g_lat_q8) ? 1 : -1;
        s_g_lat_q8 += step;
    }

    // —— 流速：**只食車速**（+G 加流、−G 拖慢，下限 CS_FLOW_MIN_Q8 ⇒ 停紅燈都係活嘅場）——
    //   ⚠ 速度唔准再入丝長嗰條數：舊 CS_STREAK_V_SHIFT 條**加性底**令 0 G 都已經拉丝
    //     （實測巡航 len p50 = 22 px）⇒ 屏上永遠係嗰舊放射图案、「油門→拉丝」無從分辨。
    //     新版分工：速度決定「掃幾快」，|G| 決定「踩幾深」⇒ 0 G 圓點／+G 紅雨先至分得開。
    const int32_t v_q8 = ((int32_t)speed_kmh * 640) / 9;          // km/h→m/s 嘅 Q8（×256/3.6）
    int32_t flow = CS_FLOW_BASE_Q8 + ((v_q8 * CS_FLOW_K_Q8) >> 8);
    if (s_g_lon_q8 > 0) flow += (flow * s_g_lon_q8) >> CS_FLOW_G_SHIFT;
    else if (s_g_lon_q8 < 0) flow -= (flow * (-s_g_lon_q8)) >> CS_FLOW_G_SHIFT;
    if (flow < CS_FLOW_MIN_Q8) flow = CS_FLOW_MIN_Q8;

    // —— 丝長：**只食 |G|**（0 G ⇒ 圓點），§157 折線形狀原樣搬嚟（低段斜、高段收斂）——
    //   轉折點 CS_LEN_KNEE_Q8（0.25 G）＝日常城市帶上界；逐粒再乘 dq ⇒ 長短有散布
    //   （參考圖 p10 17／p50 27／p90 39，唔係一齊長一齊短）。
    const int32_t ag = (s_g_lon_q8 < 0) ? -s_g_lon_q8 : s_g_lon_q8;
    const int32_t lo_seg = (ag < CS_LEN_KNEE_Q8) ? ag : CS_LEN_KNEE_Q8;
    const int32_t hi_seg = (ag > CS_LEN_KNEE_Q8) ? (ag - CS_LEN_KNEE_Q8) : 0;
    int L = (int)(((lo_seg * CS_LEN_K1) + (hi_seg * CS_LEN_K2)) >> 8);
    L = cs_clampi(L, 0, CS_LEN_MAX);
    s_streak_f = L;                               // §158 真相：深度 1.0 時嘅丝長 px（[CS] sf=）
    s_ext_ladder = L / CS_LEN_EXT_STEP;

    // —— 彎道剪切（取代消失點偏移）：整場斜切，零三角函數、零逐粒除法 ——
    //   ⚠ **只准郁 X**：Y 方向嘅形態就係推送賬（§131 0.06 ms/行），X 恆全寬 0..465（§106g）。
    //   符號 CS_LAT_SIGN 係枱架 A/B 旋鈕（accelLateral 正負未對過駕駛員視角，未收口）。
    s_shear = cs_clampi(CS_LAT_SIGN * ((s_g_lat_q8 * CS_TILT_K) >> 8), -CS_TILT_MAX, CS_TILT_MAX);

    // —— 色調表：一刀決定成場係「青」定「紅雨」（逐粒形態唔再揀表 ⇒ 唔留第二份口徑）——
    //   ⚠ CS_HOT_ON_POS_G=1 係跟用家參考圖（160 km/h @ +1.35 G 係紅），同 §148「只有回收
    //     先紅」衝突 ⇒ 做掣唔做辯論，枱架目測先收口；煞車保持窗照 §155 口徑食熱表。
    const bool brake_hold = ((uint32_t)s_last_now_ms < s_brake_hold_until);
    s_hot = ((ag >= CS_HOT_MIN_Q8 && (CS_HOT_ON_POS_G || s_g_lon_q8 < 0)) || brake_hold) ? 1 : 0;

    // —— 逐粒推進＋形態（每粒三次移位乘法、零除法 ⇒ 52 粒全幀 <0.02 ms 級別）——
    const int32_t base_q8 = (flow * (int32_t)dt) / 1000;          // 深度 1.0 每幀 px（Q8）
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        p.y_q8 += (base_q8 * (int32_t)p.dq) >> 8;
        // flow 恆正 ⇒ 只可能由底邊出場（頂邊出場構造上唔存在 ⇒ 唔使寫第二條分支）
        if ((int)(p.y_q8 >> 8) > CS_C + CS_RAIL) { cs_respawn(p); continue; }

        int ln = (int)((L * (int32_t)p.dq) >> 8);
        if (ln > CS_LEN_MAX) ln = CS_LEN_MAX;                     // 封頂 ⇒ 光柵步數有界
        p.ln = (uint8_t)ln;

        const int hy = (int)(p.y_q8 >> 8);
        // 可見性＝頭或尾任何一點落喺盤內（帶閘喺光柵段逐格自然裁切 ⇒ 丝出邊係**縮短**，
        //   唔係「一離帶就成粒消失」；推送帶聯集統一由 cs_active_band 計，唔喺呢度積 y）
        p.visible = (cs_in_band(p.x, hy) || cs_in_band(p.x, hy - (ln > 0 ? ln - 1 : 0))) ? 1 : 0;
    }
}

// ----------------------------------------------------------------------------
// 光柵化：實色逐格寫入；逐像素雙閘（外沿帶閘＋黑像素先寫）＋ §152 self-erase。
//   擦除條件係「*px == 上幀由同一份憑證復原出嘅色」（精確匹配）⇒ 前景同色像素最多被
//   誤擦一格，而前景（數字／光毯／徽章）每幀都會被 LVGL／NaviUI 重畫 ⇒ 構造上傷唔到前景。
//   level==0（退 D 檔）照擦，否則面板永久留低星場殘影。
//   slice：行距恆 466，buf[0] 對應絕對行 y_base。
// ----------------------------------------------------------------------------
static inline void cs_put(uint16_t* buf, int y_base, int y_first, int y_last,
                          int x, int y, uint16_t col, int erase) {
    if ((uint32_t)x >= CS_SCREEN) return;                    // 一次比較食晒 x<0／x≥466
    if (y < y_first || y > y_last || (uint32_t)y >= CS_SCREEN) return;
    if (!cs_in_band(x, y)) return;                           // 外沿閘（§158：R_IN=0）
    uint16_t* px = &buf[(size_t)(y - y_base) * CS_SCREEN + x];
    if (erase) {
        if (*px == col) { *px = 0; s_stat_px++; }            // 只認得上幀自己寫嘅色
        return;
    }
    if (*px == 0) { *px = col; s_stat_px++; }                // 黑像素先寫（前景墨自保）
}

// §158d：圓點尺寸帶——**只食已存在嘅 dq**（唔新開逐粒旋鈕）。深度已經管緊快／長／粗／亮，
//   呢度補返佢漏咗嘅第五樣：0 G 圓點形態嘅**大細**。鏡像實測（§158 原版）0 G 巡航
//   逐粒外接高 `p50/p90/max = 6/6/6` ⇒ 成場一樣大，「遠近」淨餘亮度 ⇒ 用家先會讀做
//   「一張固定圖案」。三帶幾何全部落在原本嘅 footprint 預算之內（far 縮、near 照舊）：
//     t=0（最遠 1/4）核心 2×2、t=1（中）4×4 盒、t=2（近）4×4 盒＋四支暗暈臂（跨 6 px）。
static inline int cs_dot_tier(int dq) {
    return (dq >= CS_DOT_T2_Q8) ? 2 : (dq >= CS_DOT_T1_Q8 ? 1 : 0);
}

// 一筆嘅**行聯集**（頭行 hy、丝長 ln、圆點尺寸帶 t）⇒ 全檔唯一嘅 footprint 真相：
//   · 圆點分支按 t 畫 2×2（hy..hy+1）／4×4（hy−1..hy+2）／4×4＋暗暈臂（hy−2..hy+3）；
//   · 线分支由頭向上排 ln 格（hy−(ln−1)..hy），加粗只向 X ⇒ 行數完全由 ln 決定。
//   ⚠ cs_paint_slice 嘅收口判據同 cs_active_band 嘅推送帶**必須食呢同一個函數**：兩者
//     各寫各嘅 ±1 就構造上收唔到口（§155d 嗰刀教開嘅訓）。
static inline void cs_foot_y(int hy, int ln, int t, int* lo, int* hi) {
    if (ln > CS_DOT_LEN) { *lo = hy - (ln - 1); *hi = hy; return; }
    if (t == 0)          { *lo = hy;            *hi = hy + 1; }
    else if (t == 1)     { *lo = hy - 1;        *hi = hy + 2; }
    else                 { *lo = hy - 2;        *hi = hy + 3; }
}

// 絲身逐格色：頭 3 格食 li（亮頭），之後線性衰到 1（尖尾）⇒ 「頭亮尾暗」由**實色梯級**
//   提供，唔係 alpha 混合（鐵律 4）。繪製／擦除兩條路共用呢個純函數 ⇒ 色必然對稱。
static inline uint16_t cs_stroke_col(const uint16_t* lut, int i, int ln, int li) {
    int k = (i < 3) ? li : (li - (i * li) / ln);
    if (k < 1) k = 1;
    return lut[cs_clampi(k, 0, CS_LEVELS - 1)];
}

// 一粒粒子嘅一筆（§158 兩形態，全部只落喺帶閘＋黑像素兩條規之內）：
//   ln ≤ CS_DOT_LEN ⇒ **圓點**：尺寸帶 t（= 繪製輸入 `lw` 欄，擦除照同一份憑證復原）
//     t=0 核心 2×2（遠，唔抬級 ⇒ 細而暗）／t=1 4×4 盒＋2×2 亮核／t=2 再加四支暗暈臂
//     ⇒ 參考圖 0 G 嗰種「圓粒＋一圈光暈」，近嘅主體 5..6 px、遠嘅 2 px；
//   否則 ⇒ **豈列丝**：i = 0..ln−1 由頭向上，每格 x 加 (shear·i)>>8（整數剪切＝彎道張力），
//     寬 = lw（尾 4 格收返 1 px ⇒ 尖尾）；lw 只食 dq ⇒ 加粗永遠只喺 X，零推送賬。
//   落筆次序＝**頭先行**（黑像素閘係先到先得 ⇒ 最亮嘅色必然據住頭位）；冪等口徑照守：
//     同輸入＋同次序，邊幀、邊個 slice 先畫都一樣。
static void cs_stroke(uint16_t* buf, int y_base, int y_first, int y_last,
                      int hx, int hy, int ln, int lw, int li,
                      const uint16_t* lut, int shear, int erase) {
    if (ln <= CS_DOT_LEN) {
        // t=0 無盒無臂 ⇒ 核心唔准抬級（抬咗就「遠嘅細但最亮」，深度判詞反向）
        const uint16_t c_core = lut[cs_clampi(li + (lw ? CS_DOT_CORE_BOOST : 0), 0, CS_LEVELS - 1)];
        if (lw == 0) {
            for (int dy = 0; dy <= 1; dy++)
                for (int dx = 0; dx <= 1; dx++)
                    cs_put(buf, y_base, y_first, y_last, hx + dx, hy + dy, c_core, erase);
            return;
        }
        const uint16_t c_box  = lut[cs_clampi(li - 1, 0, CS_LEVELS - 1)];
        for (int dy = -1; dy <= 2; dy++) {
            for (int dx = -1; dx <= 2; dx++) {
                const bool core = (dx >= 0 && dx <= 1) && (dy >= 0 && dy <= 1);
                cs_put(buf, y_base, y_first, y_last, hx + dx, hy + dy,
                       core ? c_core : c_box, erase);
            }
        }
        if (lw < 2) return;                                   // t=1：盒到此為止（跨 4 px）
        const uint16_t c_halo = lut[cs_clampi(li - 5, 0, CS_LEVELS - 1)];
        static const int8_t kArm[4][2] = { {-2, 0}, {3, 1}, {0, -2}, {1, 3} };
        for (int k = 0; k < 4; k++)
            cs_put(buf, y_base, y_first, y_last, hx + kArm[k][0], hy + kArm[k][1], c_halo, erase);
        return;
    }
    for (int i = 0; i < ln; i++) {
        const int yy = hy - i;
        const int xx = hx + ((shear * i) >> 8);       // 負 shear 向 X− 斜（算術右移＝確定性）
        const uint16_t col = cs_stroke_col(lut, i, ln, li);
        const int w = (i + 4 < ln) ? lw : 1;
        for (int d = 0; d < w; d++)
            cs_put(buf, y_base, y_first, y_last, xx + d, yy, col, erase);
    }
}

static void cs_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    const bool drawing = (s_level > 0);

    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        // —— ① 結清上幀一筆（同幀多區 composite 只准擦一次 ⇒ phid 閘）——
        //   ⚠ 只有「成筆都喺呢個 slice 內」先准結清：部分擦除就留低 pdrawn，等覆蓋到
        //   嗰一刀（present() 嘅帶就係照待擦筆計，構造上必然收斂）。
        if (p.pdrawn && p.phid != s_frame_id) {
            cs_stroke(buf, y_base, y_first, y_last, p.phx, p.phy, p.pln, p.plw, p.pli,
                      p.plut ? s_lut_hot : s_lut_cyan, p.pshear, 1);
            int lo, hi;
            cs_foot_y(p.phy, p.pln, p.plw, &lo, &hi);         // 圆點：plw 存嘅就係尺寸帶
            // §155d：收口判據必食**鉗到面板內**嘅範圍——屏外像素構造上寫唔落亦擦唔走，
            //   攞原始坐標同 y_first/y_last 比較會永遠收唔到口 ⇒ 粒卡死喺 pdrawn=1：
            //   ①每幀白擦一筆擦唔到嘅線，②收斂紅線令佢再也画唔出新筆（鏡像實測：舊判據
            //   跑到第 ~1800 幀屏上亮粒歸零，就係用家「越睇越冇嘢」嘅真兇）。
            const int lo_c = cs_clampi(lo, 0, CS_SCREEN - 1);
            const int hi_c = cs_clampi(hi, 0, CS_SCREEN - 1);
            if (lo_c >= y_first && hi_c <= y_last) p.pdrawn = 0;
        }
        if (!drawing || !p.visible) continue;
        // ⚠ 收斂紅線：上幀一筆未成條結清 ⇒ 呢幀唔准畫新筆（否則憑證被覆蓋，
        //   舊線餘渣永遠 leak）。present() 嘅帶必然包含待擦筆 ⇒ 下一幀必然收口。
        if (p.pdrawn && p.phid != s_frame_id) continue;
        // —— ② 畫本幀 ——
        //   亮度由 dq 單調推出（7..15）⇒「近嘢亮」；上限照食 s_level-1 ⇒ 淡入中構造上
        //   越唔過頭。圆點核心會再抬 CS_DOT_CORE_BOOST 級 ⇒ 上限要預留呢 3 級，否則淡入
        //   頭 0.4 s 會有一堆核心直接頂到最亮（淡入等於冇做）。
        const int hy = (int)(p.y_q8 >> 8);
        const int ln = p.ln;
        int li = cs_clampi(CS_LI_BASE + (int)(p.dq >> 6), 0, CS_LEVELS - 1);
        const int ceiling = (s_level - 1) - (ln <= CS_DOT_LEN ? CS_DOT_CORE_BOOST : 0);
        if (li > ceiling) li = ceiling;
        if (li < 0) continue;                                  // 淡出中：呢粒已黑到唔使畫
        //   ⚠ `lw` 呢欄係**雙義**嘅（同 §158 存「繪製輸入」而唔存色值一樣，一律食 ln 分流）：
        //     圆點時＝尺寸帶 0/1/2（§158d），拉丝時＝線寬 px。憑證 plw 存同一份 ⇒ 擦除必然對稱。
        const int lw = (ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq)
                                          : CS_LW_BASE + (int)(p.dq >> 8);
        const int hot = s_hot;
        cs_stroke(buf, y_base, y_first, y_last, p.x, hy, ln, lw, li,
                  hot ? s_lut_hot : s_lut_cyan, s_shear, 0);
        p.phx = p.x; p.phy = (int16_t)hy; p.pln = (uint8_t)ln; p.plw = (uint8_t)lw;
        p.pli = (uint8_t)li; p.plut = (uint8_t)hot; p.pshear = (int16_t)s_shear;
        p.phid = s_frame_id; p.pdrawn = 1;
    }
}

// §152 推送帶聯集：「待擦嘅上幀一筆 ∪ 待畫嘅本幀一筆」⇒ present() 把擦乾淨＋畫好嘅
//   完整橫帶一併推上屏（只計本幀可見、漏咗要擦嗰啲，就係 §152 之前嘅條碼根因）。
//   行範圍一律食 cs_foot_y（同收口判據同一份真相）。
static bool cs_active_band(int* y0o, int* y1o) {
    int y0 = CS_SCREEN, y1 = -1;
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        const CsParticle& p = s_p[i];
        int lo, hi;
        if (p.pdrawn && p.phid != s_frame_id) {               // 待擦
            cs_foot_y(p.phy, p.pln, p.plw, &lo, &hi);         // 圆點：plw 存嘅就係尺寸帶
            if (lo < y0) y0 = lo;
            if (hi > y1) y1 = hi;
        }
        if (s_level > 0 && p.visible) {                       // 待畫
            const int t = (p.ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq) : 0;
            cs_foot_y((int)(p.y_q8 >> 8), p.ln, t, &lo, &hi);
            if (lo < y0) y0 = lo;
            if (hi > y1) y1 = hi;
        }
    }
    if (y1 < y0) { s_band_rows = 0; return false; }
    // 帶高一律先鉗返落面板（0..465）先准計——present() 推嘅就係鉗後嘅範圍，
    //   攞原始坐標計會報出 515 呢種「大過塊屏」嘅假賬（枱架 -cs 映像實測見過）。
    const int yc0 = cs_clampi(y0, 0, CS_SCREEN - 1);
    const int yc1 = cs_clampi(y1, 0, CS_SCREEN - 1);
    s_band_rows = yc1 - yc0 + 1;                     // =實際推送行數（×0.06 ms 就係推送賬）
    *y0o = yc0; *y1o = yc1;
    return true;
}

// flush 掛鉤（同 naviui_ring_composite_rows 同款：切片起點 (0,y_first)）
void CyberStarfield::composite(uint16_t* buf, int y_first, int y_last) {
    if (y_first < 0) y_first = 0;
    if (y_last > CS_SCREEN - 1) y_last = CS_SCREEN - 1;
    if (y_first > y_last) return;
    cs_paint_slice(buf, y_first, y_first, y_last);
}

// 閒置幀自主補推：fb 直寫＋全寬 Y 帶推送（X 恆 0..465——§106g 治理紅線）。
//   帶高＝「待擦 ∪ 待畫」聯集；而且 level==0（啱啱退咗 D 檔）都要推多一次把殘影擦走
//   —— 只要仲有 pdrawn 未結清，present() 就唔准早退。
bool CyberStarfield::present(uint32_t now_ms) {
    if (s_port == nullptr || s_port->fb == nullptr || s_port->push_rect == nullptr)
        return false;
    int ry0, ry1;
    if (!cs_active_band(&ry0, &ry1)) return false;   // 冇痕要擦亦冇星要畫 ⇒ 唔碰面板
    if (s_last_push_ms != 0 && (uint32_t)(now_ms - s_last_push_ms) < CS_PUSH_MIN_MS)
        return false;
    const int y0 = cs_clampi(ry0, 0, CS_SCREEN - 1);
    const int y1 = cs_clampi(ry1, 0, CS_SCREEN - 1);
    uint16_t* fb = s_port->fb();
    if (fb == nullptr) return false;
    cs_paint_slice(fb, 0, y0, y1);
    // DCache 寫回由呼叫端跟 §106c 同一條規處理（本檔唔抄第二份 cache 口徑）
    s_port->push_rect(0, y0, CS_SCREEN - 1, y1);
    s_last_push_ms = now_ms;
    return true;
}

// ----------------------------------------------------------------------------
// INTEGRATION（接線已落地，呢段只留判詞，唔准喺度再抄第二份接線示範）：
//   · main.cpp：static CyberStarfield::Port s_cs_port = { hudRingFb, hudRingPushRect };
//     init()／attach() 各一次；flush 掛鉤三處 composite(...) 搭順風車（零額外推送）；
//   · NaviUI.cpp：D 檔背景段＝本檔唯一 updateTelemetry/present 呼叫點，唔准第二處。
//
// 取證判詞（上板先收口，HUD_DEBUG_UI）：1 Hz 印
//   [CS] lon= lat= lvl= act= v= rl= rr= sf= ext= rows= px=
//     · lon=/lat= 同 [GM]／滑桿對帳；rl=/rr= 就係總線 raw tic ⇒ 刻度 ÷30 啱唔啱睇呢三欄；
//     · §158 **sf= 語義再變**：而家係「深度 1.0 時嘅丝長 px」（0..CS_LEN_MAX）。判「油門→
//       拉丝」就睇 sf 有冇跟 **|rl|** 連續爬（而唔係跟 v=）；0 G 必須落返 CS_DOT_LEN 以下
//       先至有「圆點→紅雨」嘅對比——呢條就係本版主判詞。ext= = sf/CS_LEN_EXT_STEP 桶（0..6）；
//     · rows= ×0.06 ms（§131 推送模型）＝星場自己本職嘅**推送賬**；
//     · px=/s ÷ 幀率＝每幀光柵嘗試粒數＝**光柵賬**（host 端口實測 dt=33 ms：巡航 0 G
//       ink 700 px/幀、+1.35 G ink 3,026 px/幀、推送帶 441..461 行 ⇒ 自主補推上界 ~27 ms；
//       板上實測先至算數，唔准抄端口宣稱）。
//   未收口（只能上板答）：CS_HOT_ON_POS_G（加速食唔食紅表，同 §148 衝突）、
//     CS_FLOW_K_Q8／CS_LEN_K1/K2 刻度、CS_LAT_SIGN 剪切符號。
//   ⚠ 兩條賬（render p50／推送行數）未量之前，唔准聲稱「改咗但冇代价」。
// ----------------------------------------------------------------------------

// 取證 getter：真相只有上面嗰啲檔案靜態，呢度只係包裝，唔另存第二份狀態。
int  CyberStarfield::gLonQ8()    { return (int)s_g_lon_q8; }
int  CyberStarfield::gLatQ8()    { return (int)s_g_lat_q8; }
int  CyberStarfield::level()     { return s_level; }
bool CyberStarfield::isActive()  { return s_level > 0; }
int  CyberStarfield::streakF()   { return s_streak_f; }
int  CyberStarfield::extLadder() { return s_ext_ladder; }
int  CyberStarfield::lastBandRows() { return s_band_rows; }
uint32_t CyberStarfield::drainPixelStat() {
    const uint32_t v = s_stat_px;
    s_stat_px = 0;
    return v;
}

#endif  // HUD_CYBERSTAR
