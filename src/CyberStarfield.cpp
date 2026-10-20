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
// 粒子池（DRAM 靜態；鐵律 5）。§158 每粒只有三樣幾何：頭列 x（重生後恆定）、
//   頭行 y（Q8，每幀 +vy·dt·dq）、深度 dq；其餘形態全部由呢三樣單調推出。
//   §159：x 由「恆定」改做「累積」——`x_q8`（Q8）承接橫向位移，位移一律跟**Y 位移**推
//   （`dx = |dy|·shear/256`）⇒ 丝條斜度＝頭位實際行過嘅路徑，self-erase 嘅「一筆復原」
//   口徑構造上唔破（另外砌一條唔跟 |dy| 嘅 vx 就係 §152 條碼根因嘅變體，唔准）。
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
    int32_t  y_q8;          // 頭行 y（Q8 絕對坐標；§159：每幀 +vy_q8·dt·dq>>8，vy **帶號**）
    uint32_t phid;          // 上幀實際繪製所屬嘅 s_frame_id（同幀多區 composite 唔准重複擦）
    int32_t  x_q8;          // §159 新：頭列 x（Q8）＝橫向位移嘅積分體（見檔頭池段）
    int16_t  phx, phy;      // 上幀頭位（憑證）
    int16_t  pshear;        // 上幀剪切 Q8（憑證，見上面紅字）
    uint16_t dq;            // 深度 Q8.8（CS_DQ_MIN_Q8..CS_DQ_MAX_Q8）＝形態嘅唯一來源
    uint8_t  ln;            // 本幀丝長 px = min(L·dq, CS_LEN_MAX)
    uint8_t  visible;       // 頭或尾有任何一粒像素落喺盤內（+ 成筆喺 x 安全區內）
    uint8_t  pln, plw, pli; // 上幀丝長／線寬（圆點時＝尺寸帶 0/1/2，見 cs_dot_tier）／亮度級（憑證）
    uint8_t  plut;          // 上幀用邊張表（0=青 1=熱）
    uint8_t  pdrawn;        // 有未結清嘅繪製痕跡（1＝要擦）
    // §159 憑據：上幀行進方向（±1）——丝條由頭向後排，擦除要知上幀丝係向上定向下伸。
    //   ⚠ 呢粒係 §156「擦除嗰幀唔准讀可變全域」嘅延伸：§159 起丝條幾何同時食 shear **同**
    //     sgn，flow_sgn 一跨幀反號，擦除就會擦走隔籬一格 ⇒ 永遠留渣。
    int8_t   psgn;
};
static DRAM_ATTR CsParticle s_p[CS_MAX_PARTICLES];
static_assert(sizeof(CsParticle) == 28,
              "DRAM 帳：52 粒 × 28 B = 1.46 KB（§158 同值：int16 x → int32 x_q8 ＋2 B，"
              "由原本嘅填充位吸收；改呢度要老實報 RAM 帳，唔准當冇成本）");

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
// —— §159 推算兜底＋向量狀態（全部係「本幀輸入／派生」，唔準存第二份歷史）——
static int8_t   s_fb_lon = 0;          // 呼叫端餵入嘅縱向推算 tic（÷30≈G 同一條刻度）
static int8_t   s_fb_lat = 0;          // 橫向推算 tic
static int32_t  s_eff_lon_q8 = 0;      // 仲裁**之後**嘅目標 g_q8（[CS] el=/er= 取證）
static int32_t  s_eff_lat_q8 = 0;
static int32_t  s_flow_mag_q8 = CS_FLOW_BASE_Q8;  // |flow|（大小只食車速＋|G|）
static int32_t  s_vy_q8 = CS_FLOW_BASE_Q8;        // 帶號 Y 流速（<0＝向下掃＝縱向正 G）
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

// 重生：喺**盤內**抽一個格（列 dx ＋ 驗收用嘅 dy，只用平方比較），由**流速出口嘅對面**入場。
//   dx 嘅邊緣分佈 ∝ 弦長（dy 喺方內均勻、只有盤內先收）⇒ 中心密、邊緣疏，同參考圖嘅
//   密度梯度對齊；唔准改做「dx 直接均勻」，否則兩側會過密成柵欄。
//   深度 dq 逐粒重新擲 ⇒「近嘢快／長／粗／亮」四條一次過跟 dq，唔使另開旋鈕。
//   8 次全唔中嘅兜底係中心列（miss 機率 (1−π/4)^8 < 4e-6）——寧願犧牲均勻度都唔准浮點歸一化。
//   §159：`sgn` 決定由邊個平面入場（+1＝盤頂外面、丝向下伸；−1＝盤底外面、丝向上伸），
//     唔另開第二粒 RAIL；成筆仲喺 x 安全區外 ⇒ visible=0（唔准畫一半，見 cs_band_ok_stroke）。
static void cs_respawn(CsParticle& p, int sgn) {
    int dx = 0;
    for (int tries = 0; tries < 8; tries++) {
        const int ax = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        const int ay = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        if (ax * ax + ay * ay <= CS_R_OUT2) { dx = ax; break; }
        if (tries == 7) dx = 0;
    }
    p.x_q8 = (int32_t)(CS_C + dx) << 8;
    //   ⚠ 入場平面**必須係出口平面嘅對面**（sgn=+1 向下 ⇒ 由盤頂外入場；sgn=−1 向上 ⇒ 由盤底外
    //     入場）。寫反咗唔會報錯，症狀係「成場喺入場幀即觸發 exit ⇒ 每粒只活一幀 ⇒ 屏上永遠
    //     冇粒、串口 lvl=/rows= 照樣有數」＝最難睇嗰類啞失效（本檔 §152「冇行 vs 錯行」口徑）。
    p.y_q8 = sgn < 0 ? (((int32_t)(CS_C + CS_RAIL) << 8) - 1)
                     : ((int32_t)(CS_C - CS_RAIL) << 8);
    p.dq = (uint16_t)(CS_DQ_MIN_Q8 + (cs_rng32() % (CS_DQ_MAX_Q8 - CS_DQ_MIN_Q8 + 1)));
    p.ln = 0;
    p.visible = 0;
    //   ⚠ 憑證六欄（phx/phy/pln/plw/pli/plut/pshear/**psgn**）同 `pdrawn` 一律唔准喺呢度清：
    //     佢哋記嘅係「上幀嗰筆」，唔係「呢粒而家點樣」。本批第一版曾寫 `p.psgn = 0;`（註解
    //     仲當自己係「本粒未畫過」嘅旗標），但粒離帶嗰陣舊筆必然未結清（頭 y=531、尾 y≥459
    //     仲喺面板內）⇒ 下一幀擦除食住 sgn=0：`cs_stroke` 每一格都落返同一行 `hy − 0·i`，
    //     成條丝只擦到**一行**，其餘 ln−1 格永久變餘渣；而且 `cs_foot_y`／`cs_active_band`
    //     都食同一份假憑證 ⇒ 推送帶連「要擦邊三行」都計錯＝§152 收斂紅線直接破。
    //     「呢粒有冇舊筆」一向只由 `pdrawn` 答（呢度唔郁佢），psgn 冇第二義、唔准當旗標。
    //     口徑同 :144 上面嗰段「舊筆要照憑證結清」一致：**重生只換位置／深度，唔換記憶**。
}

// ----------------------------------------------------------------------------
// §159 形態／footprint 幾何（全檔唯一真相：光柵、待擦復原、推送帶聯集全部食呢三條）
// ----------------------------------------------------------------------------
// 圓點尺寸帶——**只食已存在嘅 dq**（唔新開逐粒旋鈕）。深度已經管緊快／長／粗／亮，
//   呢度管第五樣：0 G 圓點形態嘅**大細**。§158d 實算 0 G 巡航逐粒外接高 p50/p90/max
//   = 4/4/6（三帶 2/4/6 px）＋近帶喺 52 粒池得 6 粒 ⇒ 用家判詞「粒子太細要加大」：
//   本批三帶加大一檔（3×3／5×5／5×5＋四支暗暈臂＝外接 **7×7**）＋帶界 256/512 → 192/384
//   （近帶 span 25.1%→50.1%）。⚠ 50.1%／「期望 26 粒」係**池（dq 抽樣）**口徑、唔係**屏上**口徑：
//   屏上每帶幾多粒食嘅係停留時間（`dy_q8 ∝ dq` ⇒ 快嗰啲過得快），故板上近帶一定冇 26 粒。
//   三帶大細／佔比／實測口徑嘅**唯一**寫法喺 `CyberStarfield.h` 嘅 `CS_DOT_T1_Q8` 段，
//   呢度唔再抄一次數字（抄兩次就係第二份真相）。口徑照 §158d：唔係「把場縮細」，
//   係「把遠嘅收返」＋「把近嘅推大」。
static inline int cs_dot_tier(int dq) {
    return (dq >= CS_DOT_T2_Q8) ? 2 : (dq >= CS_DOT_T1_Q8 ? 1 : 0);
}

// 丝條指喺「行過嘅路徑」上：第 i 格＝(頭 x − shear·i/256, 頭 y − sgn·i)。
//   推導：頭每幀走 (|dy|·shear/256, sgn·|dy|) ⇒ s 幀之前嘅頭位正好係上面呢個點 ⇒
//   旧頭位永遠唔會變成「線外孤點」＝self-erase 收數嘅前提（§152 閉環照守）。
//   ⚠ x 嗰邊**唔准**食 sgn：橫向漂移嘅方向只由橫 G 決定（右彎一直向左飄），煞車時唔准
//     連橫向都反轉；斜度同漂移食同一個 shear ⇒ 兩條路徑必然共線。
static inline int cs_tail_x(int hx, int shear, int ln) {
    return (ln > CS_DOT_LEN) ? hx - ((shear * (ln - 1)) >> 8) : hx;
}

// 一筆嘅 y 聯集（頭行 hy、丝長 ln、圆點尺寸帶 t、行進方向 sgn）：
//   · 拉丝＝由頭向**行過嘅路徑**排 ln 格（尾＝hy − sgn·(ln−1)），行數完全由 ln 決定；
//   · 圆點按尺寸帶畫 3×3／5×5／5×5＋四支暗暈臂（§159 由 2/4/6 加大到 3/5/7，每帶 +1 行）。
//   ⚠ cs_paint_slice 嘅收口判據同 cs_active_band 嘅推送帶**必須食呢同一個函數**：兩者
//     各寫各嘅 ±1 就構造上收唔到口（§155d 嗰刀教開嘅訓）。
static inline void cs_foot_y(int hy, int ln, int t, int sgn, int* lo, int* hi) {
    if (ln > CS_DOT_LEN) {
        const int ty = hy - sgn * (ln - 1);
        *lo = (hy < ty) ? hy : ty;
        *hi = (hy > ty) ? hy : ty;
        return;
    }
    const int hw = (t == 0) ? 1 : ((t == 1) ? 2 : 3);   // 臂使 t=2 外沿到 ±3
    *lo = hy - hw;
    *hi = hy + hw;
}

// 一筆嘅 x 聯集：圆點按尺寸帶（跨 3/5/7 px），拉丝＝頭＋剪切橫移。
//   線寬取**最壞值** CS_LW_BASE + CS_DQ_MAX_Q8>>8（=4）：呢度唔食逐粒 lw，因為 y 嗰邊
//   都係用逐粒 ln 嘅上界計帶高 ⇒ 口徑一致先至收到數（窄咗會漏推、闊咗只多計賬）。
//   ⚠ 呢度係**外擴**（只准闊唔准窄）：漏一格唔會報錯，只會留低擦唔走嘅渣 ⇒ 呢度闊一行屬安全側。
static inline void cs_x_ext(int hx, int ln, int t, int shear, int* xlo, int* xhi) {
    if (ln > CS_DOT_LEN) {
        const int tx = cs_tail_x(hx, shear, ln);
        const int w = (ln > 4) ? (CS_LW_BASE + (CS_DQ_MAX_Q8 >> 8)) : 1;
        *xlo = (hx < tx ? hx : tx) - 1;
        *xhi = (hx > tx ? hx : tx) + w;
        return;
    }
    const int half = (t == 0) ? 1 : (t == 1 ? 2 : 3);
    *xlo = hx - half;
    *xhi = hx + half;
}

// 成筆可唔以落筆：y 用現成 cs_in_band（頭＋尾兩點，判據形式唔准開第二份），
//   x 用「四角全喺圓盤內」——盤（凸）∩ 垂直帶（凸）係凸集 ⇒ 頭尾兩端合規格，中間逐格
//   插值必然合規格 ⇒ 「丝出邊」係**整筆唔畫**（唔會留半條），下一幀自動返嚟。
static inline bool cs_band_ok_stroke(int hx, int hy, int ln, int t, int sgn, int shear) {
    int lo, hi, xlo, xhi;
    cs_foot_y(hy, ln, t, sgn, &lo, &hi);
    cs_x_ext(hx, ln, t, shear, &xlo, &xhi);
    return (cs_in_band(hx, hy) ||
            cs_in_band(hx, (ln > CS_DOT_LEN) ? hy - sgn * (ln - 1) : hy))
        && cs_in_band(xlo, lo) && cs_in_band(xhi, lo)
        && cs_in_band(xlo, hi) && cs_in_band(xhi, hi);
}

// ----------------------------------------------------------------------------
// init / attach
// ----------------------------------------------------------------------------
void CyberStarfield::init() {
    s_rng = 0x9E3779B9u;
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        cs_respawn(s_p[i], +1);
        // 開機分佈：y 喺成條軌道 [頂, 底] 均勻（唔准粒粒由頂邊排成一支隊落嚟）
        s_p[i].y_q8 = ((int32_t)(CS_C - CS_RAIL) + (int32_t)(cs_rng32() % (2u * CS_RAIL))) << 8;
        s_p[i].psgn = 0;
        s_p[i].pdrawn = 0;                 // 池係靜態零初始化，呢行只係把意圖寫明（起錨安全）
    }
    s_g_lon_q8 = 0; s_g_lat_q8 = 0;
    s_level = 0;
    s_last_now_ms = 0; s_last_push_ms = 0;
    s_frame_id = 1;
    s_shear = 0; s_hot = 0;
    s_fb_lon = 0; s_fb_lat = 0;
    s_eff_lon_q8 = 0; s_eff_lat_q8 = 0;
    s_flow_mag_q8 = CS_FLOW_BASE_Q8; s_vy_q8 = CS_FLOW_BASE_Q8;
    s_streak_f = 0; s_ext_ladder = 0; s_band_rows = 0; s_stat_px = 0;
    s_brake_hold_until = 0;
}

void CyberStarfield::attach(const Port* p) { s_port = p; }

// §159 推算兜底餵口（見 .h 嗰段：一次取大仲裁，唔准相加／平均）。呢度只存「輸入」，
//   仲裁發生喺 updateTelemetry 每幀一次 ⇒ 呼叫順序（先 set 後 update）係接線口徑。
void CyberStarfield::set_g_fallback(int8_t fb_lon_tic, int8_t fb_lat_tic) {
    s_fb_lon = fb_lon_tic;
    s_fb_lat = fb_lat_tic;
}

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

    // —— §149＋§159：G 來源＝「raw76 真值優先 ＋ 推算兜底」，仲裁只准一條式 ——
    //   真值優先口徑照守（§149），但用家實車判詞②「只有向前加速有反應」指向 raw76 橫向
    //   嗰欄構造上近零（刻度得一日單樣本）⇒ 呼叫端另餵一份推算值（NaviUI 星場段，
    //   舵角＋車速），本檔**一次取大**：|raw76| < CS_FB_MIN_Q8 ⇒ 食兜底。
    //   ⚠ 唔准相加（雙重計數）／唔准平均（拖慢跟手）／唔准喺呢度自己推算（零 tanf 鐵律）。
    //   ⚠ 兩粒 CS_ACCEL_*_SIGN 只食 raw76，**唔食**兜底（兜底嘅語義喺餵方已經定義好：
    //     縱向正＝加速、橫向正＝向右彎）⇒ 實車校符號只准郁呢兩粒，唔准郁餵方。
    const int32_t raw_lon_q8 = cs_clampi(((int32_t)(accel_lon * CS_ACCEL_LON_SIGN) * CS_ACCEL_NUM_Q8)
                                         / CS_ACCEL_DEN, -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
    const int32_t raw_lat_q8 = cs_clampi(((int32_t)(accel_lat * CS_ACCEL_LAT_SIGN) * CS_ACCEL_NUM_Q8)
                                         / CS_ACCEL_DEN, -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
    const int32_t fb_lon_q8 = cs_clampi(((int32_t)s_fb_lon * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                         -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
    const int32_t fb_lat_q8 = cs_clampi(((int32_t)s_fb_lat * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                         -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
    const int32_t al_r = (raw_lon_q8 < 0) ? -raw_lon_q8 : raw_lon_q8;
    const int32_t al_f = (fb_lon_q8  < 0) ? -fb_lon_q8  : fb_lon_q8;
    const int32_t aa_r = (raw_lat_q8 < 0) ? -raw_lat_q8 : raw_lat_q8;
    const int32_t aa_f = (fb_lat_q8  < 0) ? -fb_lat_q8  : fb_lat_q8;
    s_eff_lon_q8 = (al_r >= CS_FB_MIN_Q8 || al_f <= al_r) ? raw_lon_q8 : fb_lon_q8;
    s_eff_lat_q8 = (aa_r >= CS_FB_MIN_Q8 || aa_f <= aa_r) ? raw_lat_q8 : fb_lat_q8;
    const int32_t lon_target_q8 = s_eff_lon_q8;
    const int32_t lat_raw_q8    = s_eff_lat_q8;
    // 熱調保持窗：食仲裁**之後**嘅目標（旧版食 accel_lon 原樣 ⇒ 兜底落煞唔會開窗）
    if (lon_target_q8 < 0) s_brake_hold_until = now_ms + CS_BRAKE_HOLD_MS;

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

    // —— 流速：**向量**（§159）。大小只食車速 ＋ |縱向 G| 加成；方向食縱向 G **反號** ——
    //   落煞／回收由「稍微慢咗」升級做**成場向上掃**（用家判詞②「粒子應該係 G force 嘅
    //   反方向移動」）；下限食 |vy| ⇒ 反轉之後都要郁，唔准凍屏。
    //   ⚠ 速度唔准再入丝長嗰條數（舊 CS_STREAK_V_SHIFT 條**加性底**就係 §0b 根三）。
    const int32_t v_q8 = ((int32_t)speed_kmh * 640) / 9;          // km/h→m/s 嘅 Q8（×256/3.6）
    int32_t flow_mag = CS_FLOW_BASE_Q8 + ((v_q8 * CS_FLOW_K_Q8) >> 8);
    const int32_t ag_lon = (s_g_lon_q8 < 0) ? -s_g_lon_q8 : s_g_lon_q8;
    flow_mag += (flow_mag * ag_lon) >> CS_FLOW_G_SHIFT;
    if (flow_mag < CS_FLOW_MIN_Q8) flow_mag = CS_FLOW_MIN_Q8;
    //   符號：行號 space（y 越大越落屏）⇒ 縱向正（加速）⇒ sgn=+1 ⇒ 頭**向下**掃（場行虛擬力
    //   方向＝G 反方向，用家判詞②）；縱向 0 ⇒ 向下（預設，同 §158 出行逐位相同）；縱向負（落煞
    //   ／回收）⇒ 向上。呢度係**全檔唯一**嘅 Y 方向真相，`s_vy_q8` 就係佢嘅取證欄。
    const int32_t flow_sgn = (s_g_lon_q8 < 0) ? -1 : 1;
    s_flow_mag_q8 = flow_mag;
    s_vy_q8 = flow_sgn * flow_mag;

    // —— 丝長：**食合矢量 |G|**（§159；0 G ⇒ 圓點），§157 折線形狀原樣搬嚟（低段斜、高段收斂）——
    //   旧版只食縱向 ⇒「20–30 km/h 轉彎完全冇反應」嘅第二條根（橫向入唔到丝長，而 0 G
    //   圆點被斜切構造上睇唔到）。|G| ≈ max + (min>>CS_G_MAG_SHIFT)（八角形近似，唔准 sqrt）。
    //   轉折點 CS_LEN_KNEE_Q8（0.25 G）＝日常城市帶上界；逐粒再乘 dq ⇒ 長短有散布。
    const int32_t al_lat = (s_g_lat_q8 < 0) ? -s_g_lat_q8 : s_g_lat_q8;
    const int32_t gmax = (ag_lon > al_lat) ? ag_lon : al_lat;
    const int32_t gmin = (ag_lon > al_lat) ? al_lat : ag_lon;
    const int32_t ag = gmax + (gmin >> CS_G_MAG_SHIFT);
    const int32_t lo_seg = (ag < CS_LEN_KNEE_Q8) ? ag : CS_LEN_KNEE_Q8;
    const int32_t hi_seg = (ag > CS_LEN_KNEE_Q8) ? (ag - CS_LEN_KNEE_Q8) : 0;
    int L = (int)(((lo_seg * CS_LEN_K1) + (hi_seg * CS_LEN_K2)) >> 8);
    L = cs_clampi(L, 0, CS_LEN_MAX);
    s_streak_f = L;                               // §158 真相：深度 1.0 時嘅丝長 px（[CS] sf=）
    s_ext_ladder = L / CS_LEN_EXT_STEP;

    // —— 彎道剪切：**同時**推丝條斜度同頭位橫漂（§159；零三角函數、零逐粒除法）——
    //   ⚠ 斜度只准郁 X，而 X 位移一律跟 |dy| 推（見 .h 推送治理條）⇒ 構造上多唔到一行推送。
    //   ⚠ 只准郁 X：Y 方向嘅形態就係推送賬（§131 0.06 ms/行），X 恆全寬 0..465（§106g）。
    //   符號 CS_LAT_SIGN 係枱架 A/B 旋鈕（accelLateral 正負未對過駕駛員視角，未收口）。
    s_shear = cs_clampi(CS_LAT_SIGN * ((s_g_lat_q8 * CS_TILT_K) >> 8), -CS_TILT_MAX, CS_TILT_MAX);

    // —— 色調表：一刀決定成場係「青」定「紅雨」（逐粒形態唔再揀表 ⇒ 唔留第二份口徑）——
    //   ⚠ CS_HOT_ON_POS_G=1 係跟用家參考圖（160 km/h @ +1.35 G 係紅），同 §148「只有回收
    //     先紅」衝突 ⇒ 做掣唔做辯論，枱架目測先收口；煞車保持窗照 §155 口徑食熱表。
    //   §159：門檻改食**合矢量** ag ⇒ 純橫向 0.06 G 都夠數（判詞③）。
    const bool brake_hold = ((uint32_t)s_last_now_ms < s_brake_hold_until);
    s_hot = ((ag >= CS_HOT_MIN_Q8 && (CS_HOT_ON_POS_G || s_g_lon_q8 < 0)) || brake_hold) ? 1 : 0;

    // —— 逐粒推進＋形態（每粒四次移位乘法、零除法 ⇒ 52 粒全幀 <0.03 ms 級別）——
    //   §159：y 食帶號 vy、x 食「|dy|·shear/256」累積 ⇒ 丝條斜度＝實際行過嘅路徑；
    //   出場改為「成筆離帶」（上下兩個 wrap 平面 ∪ x 安全區），唔使亦唔准開第二判據。
    const int base_q8 = (int)((flow_mag * (int32_t)dt) / 1000);   // 深度 1.0 每幀 |位移|（Q8）
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        const int dy_q8 = (int)(((int32_t)base_q8 * (int32_t)p.dq) >> 8) * flow_sgn;
        p.y_q8 += dy_q8;
        p.x_q8 += (int)(((dy_q8 < 0 ? -dy_q8 : dy_q8) * s_shear) >> 8);
        // 兩個方向都照舊走 2·CS_RAIL 嘅行程先重生（唔准向上嗰邊縮短軌道，否則密度 asym）
        if ((flow_sgn < 0) ? ((int)(p.y_q8 >> 8) < CS_C - CS_RAIL)
                           : ((int)(p.y_q8 >> 8) > CS_C + CS_RAIL)) {
            cs_respawn(p, flow_sgn);
            continue;
        }
        // 軌道唔準伸出盤外：橫漂到 x 安全區之外 ⇒ 由 G 反方向嗰邊重新入場
        if (p.x_q8 < ((CS_C - CS_R_OUT) << 8) || p.x_q8 > ((CS_C + CS_R_OUT) << 8)) {
            cs_respawn(p, flow_sgn);
            continue;
        }
        // ⚠ 唔准開「第三條離帶閘」：`CS_RAIL = CS_R_OUT + CS_LEN_MAX`（226+72）本身已經保證
        //   「頭一過出口平面 ⇒ 成筆（尾最多落後 CS_LEN_MAX px）必然全喺盤外」⇒ 上面兩條平面
        //   （y 兩個 wrap ∪ x 安全區）就係完備嘅出場判據。本批第一版曾加多一條
        //   `if (p.y_q8 < ln_cap_q8 || p.y_q8 > -ln_cap_q8)` 想「縮短軌道」，呢條拿**絕對 y**
        //   同「相對位移上限」比（量綱唔同）⇒ 等如「y < 73 px 就重生」＝全場永遠活唔到，
        //   屏上一粒都冇、串口照印 lvl=/rows= ⇒ 屬「冇行」級失效。留呢段註解係為住：
        //   要縮短軌道只准郁 `CS_RAIL`，唔准再加判據（鐵律 7：判據只准有一份）。

        int ln = (int)((L * (int32_t)p.dq) >> 8);
        if (ln > CS_LEN_MAX) ln = CS_LEN_MAX;                     // 封頂 ⇒ 光柵步數有界
        p.ln = (uint8_t)ln;

        const int hy = (int)(p.y_q8 >> 8);
        const int hx = (int)(p.x_q8 >> 8);
        // 可見性＝（頭或尾任何一點落喺盤內）＋（成筆喺 x 安全區內）
        //   帶閘喺光柵段逐格自然裁切 ⇒ 丝出 y 邊係**縮短**，唔係「一離帶就成粒消失」；
        //   x 嗰邊反而要**整筆唔畫**（斜線伸出盤外會留半條＝自擦除收唔到口）；
        //   推送帶聯集統一由 cs_active_band 計，唔喺呢度積 y。
        const int t = (ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq) : 0;
        p.visible = cs_band_ok_stroke(hx, hy, ln, t, flow_sgn, s_shear) ? 1 : 0;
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

// ⚠ §159：`cs_dot_tier`／`cs_foot_y`／`cs_x_ext`／`cs_band_ok_stroke` 全部喺**本檔上半部**
//   （逐粒推進段之前）定義＝全檔唯一嘅形態真相。舊 §158d 呢兩條本地副本已刪走：留兩份
//   ±1 就係 §155d 教開嘅訓（收口判據／推送帶／光柵各寫各嘅，擦除永遠差一行）。

// 絲身逐格色：頭 3 格食 li（亮頭），之後線性衰到 1（尖尾）⇒ 「頭亮尾暗」由**實色梯級**
//   提供，唔係 alpha 混合（鐵律 4）。繪製／擦除兩條路共用呢個純函數 ⇒ 色必然對稱。
static inline uint16_t cs_stroke_col(const uint16_t* lut, int i, int ln, int li) {
    int k = (i < 3) ? li : (li - (i * li) / ln);
    if (k < 1) k = 1;
    return lut[cs_clampi(k, 0, CS_LEVELS - 1)];
}

// 一粒粒子嘅一筆（§159 兩形態，全部只落喺帶閘＋黑像素兩條規之內）：
//   ln ≤ CS_DOT_LEN ⇒ **圓點**：尺寸帶 t（= 繪製輸入 `lw` 欄嘅第二義，擦除照同一份憑證復原）
//     t=0 3×3／t=1 5×5（核 3×3 ＋外圈收一級）／t=2 5×5＋四支暗暈臂（±3 ⇒ 外接 7×7）
//     ⇒ 用家判詞①「粒子太細要加大」；亮核抬級只准喺 t=2（見 .h `CS_DOT_CORE_BOOST` 註）；
//   否則 ⇒ **丝**：i = 0..ln−1 由頭**向後**排（尾＝hy − sgn·(ln−1)），每格 x 減 (shear·i)>>8
//     ⇒ 指喺頭行過嘅路徑上（見 cs_tail_x）；寬 = lw（尾 4 格收返 1 px ⇒ 尖尾）；
//     lw 只食 dq ⇒ 加粗永遠只喺 X，零推送賬。
//   落筆次序＝**頭先行**（黑像素閘係先到先得 ⇒ 最亮嘅色必然據住頭位）；冪等口徑照守：
//     同輸入＋同次序，邊幀、邊個 slice 先畫都一樣。
static void cs_stroke(uint16_t* buf, int y_base, int y_first, int y_last,
                      int hx, int hy, int ln, int lw, int li,
                      const uint16_t* lut, int shear, int sgn, int erase) {
    if (ln <= CS_DOT_LEN) {
        const int t  = lw;                        // 圆點時 lw 欄＝尺寸帶 0/1/2
        const int hw = (t == 0) ? 1 : 2;          // 盒半徑 ⇒ 3×3／5×5
        const int cr = (t == 0) ? 0 : 1;          // 亮核半徑（t=0 淨返中心一格）
        const uint16_t c_core = lut[cs_clampi(li + (t >= 2 ? CS_DOT_CORE_BOOST : 0),
                                             0, CS_LEVELS - 1)];
        const uint16_t c_box  = lut[cs_clampi(li - 1, 0, CS_LEVELS - 1)];
        for (int dy = -hw; dy <= hw; dy++) {
            for (int dx = -hw; dx <= hw; dx++) {
                const bool core = (dx >= -cr && dx <= cr && dy >= -cr && dy <= cr);
                cs_put(buf, y_base, y_first, y_last, hx + dx, hy + dy,
                       core ? c_core : c_box, erase);
            }
        }
        if (t < 2) return;                                     // t=0/1：盒到此為止
        const uint16_t c_halo = lut[cs_clampi(li - 5, 0, CS_LEVELS - 1)];
        static const int8_t kArm[4][2] = { {0, -3}, {0, 3}, {-3, 0}, {3, 0} };
        for (int k = 0; k < 4; k++)
            cs_put(buf, y_base, y_first, y_last, hx + kArm[k][0], hy + kArm[k][1], c_halo, erase);
        return;
    }
    for (int i = 0; i < ln; i++) {
        const int yy = hy - sgn * i;                // 尾指喺「s 幀之前嘅頭位」
        const int xx = hx - ((shear * i) >> 8);     // 負 shear 向 X+ 斜（算術右移＝確定性）
        const uint16_t col = cs_stroke_col(lut, i, ln, li);
        const int w = (i + 4 < ln) ? lw : 1;
        for (int d = 0; d < w; d++)
            cs_put(buf, y_base, y_first, y_last, xx + d, yy, col, erase);
    }
}

// 本幀行進方向（全檔唯一真相＝`s_vy_q8` 嘅號；呢度只係包裝，唔準另存一份）
static inline int cs_draw_sgn(void) { return (s_vy_q8 < 0) ? -1 : 1; }

static void cs_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    const bool drawing = (s_level > 0);
    const int  sgn     = cs_draw_sgn();

    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        // —— ① 結清上幀一筆（同幀多區 composite 只准擦一次 ⇒ phid 閘）——
        //   ⚠ 只有「成筆都喺呢個 slice 內」先准結清：部分擦除就留低 pdrawn，等覆蓋到
        //   嗰一刀（present() 嘅帶就係照待擦筆計，構造上必然收斂）。
        if (p.pdrawn && p.phid != s_frame_id) {
            //   ⚠ §159：擦除食**憑證** psgn／pshear，唔准食本幀全域 sgn／s_shear——
            //     入彎中右腳郁咗一下、或煞車令 flow 反號，斜線每一格都會擦錯一位＝留渣。
            cs_stroke(buf, y_base, y_first, y_last, p.phx, p.phy, p.pln, p.plw, p.pli,
                      p.plut ? s_lut_hot : s_lut_cyan, p.pshear, p.psgn, 1);
            int lo, hi;
            cs_foot_y(p.phy, p.pln, p.plw, p.psgn, &lo, &hi);  // 圆點：plw 存嘅就係尺寸帶
            // §155d：收口判據必食**鉗到面板內**嘅範圍——屏外像素構造上寫唔落亦擦唔走，
            //   攞原始坐標同 y_first/y_last 比較會永遠收唔到口 ⇒ 粒卡死喺 pdrawn=1：
            //   ①每幀白擦一筆擦唔到嘅線，②收斂紅線令佢再也画唔出新筆（鏡像實測：舊判據
            //   跑到第 ~1800 幀屏上亮粒歸零，就係用家「越睇越冇嘢」嘅真兇）。
            //   §159 起 x 都會出界（橫漂）⇒ 同理：x 出面板嗰啲格構造上擦唔走，但佢哋
            //   本來就畫唔落（cs_put 有 x 閘）⇒ 收口判據只看 y 照舊成立，唔使加 x 項。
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
        //   越唔過頭。圆點 t=2 核心會再抬 CS_DOT_CORE_BOOST 級 ⇒ 上限要預留呢 3 級，否則
        //   淡入頭 0.4 s 會有一堆核心直接頂到最亮（淡入等於冇做）。
        const int hy = (int)(p.y_q8 >> 8);
        const int hx = (int)(p.x_q8 >> 8);
        const int ln = p.ln;
        const int lw = (ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq)
                                          : CS_LW_BASE + (int)(p.dq >> 8);
        int li = cs_clampi(CS_LI_BASE + (int)(p.dq >> 6), 0, CS_LEVELS - 1);
        const int ceiling = (s_level - 1)
                          - ((ln <= CS_DOT_LEN && lw >= 2) ? CS_DOT_CORE_BOOST : 0);
        if (li > ceiling) li = ceiling;
        if (li < 0) continue;                                  // 淡出中：呢粒已黑到唔使畫
        //   ⚠ `lw` 呢欄係**雙義**嘅（同 §158 存「繪製輸入」而唔存色值一樣，一律食 ln 分流）：
        //     圆點時＝尺寸帶 0/1/2（§158d），拉丝時＝線寬 px。憑證 plw 存同一份 ⇒ 擦除必然對稱。
        const int hot = s_hot;
        cs_stroke(buf, y_base, y_first, y_last, hx, hy, ln, lw, li,
                  hot ? s_lut_hot : s_lut_cyan, s_shear, sgn, 0);
        p.phx = (int16_t)hx; p.phy = (int16_t)hy; p.pln = (uint8_t)ln; p.plw = (uint8_t)lw;
        p.pli = (uint8_t)li; p.plut = (uint8_t)hot; p.pshear = (int16_t)s_shear;
        p.psgn = (int8_t)sgn;                        // §159：方向都要落憑證（見 struct 嗰段）
        p.phid = s_frame_id; p.pdrawn = 1;
    }
}

// §152 推送帶聯集：「待擦嘅上幀一筆 ∪ 待畫嘅本幀一筆」⇒ present() 把擦乾淨＋畫好嘅
//   完整橫帶一併推上屏（只計本幀可見、漏咗要擦嗰啲，就係 §152 之前嘅條碼根因）。
//   行範圍一律食 cs_foot_y（同收口判據同一份真相）；§159：x 一律全寬推送（§106g 紅線），
//   橫漂構造上唔入呢條賬——帶高只可能由 y 變，而 y 每幀只郁 |dy|（一行級）。
static bool cs_active_band(int* y0o, int* y1o) {
    int y0 = CS_SCREEN, y1 = -1;
    const int sgn = cs_draw_sgn();
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        const CsParticle& p = s_p[i];
        int lo, hi;
        if (p.pdrawn && p.phid != s_frame_id) {               // 待擦（食憑證方向）
            cs_foot_y(p.phy, p.pln, p.plw, p.psgn, &lo, &hi); // 圆點：plw 存嘅就係尺寸帶
            if (lo < y0) y0 = lo;
            if (hi > y1) y1 = hi;
        }
        if (s_level > 0 && p.visible) {                       // 待畫
            const int t = (p.ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq) : 0;
            cs_foot_y((int)(p.y_q8 >> 8), p.ln, t, sgn, &lo, &hi);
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
//   · NaviUI.cpp：D 檔背景段＝本檔唯一 updateTelemetry/present 呼叫點，唔准第二處；
//     §159 起佢同時係 `set_g_fallback()` 唯一餵方（推算兜底：車速導數＋v²·tanδ/L），
//     呼叫順序必須係 set_g_fallback → updateTelemetry（update 讀嘅係「上一次的輸入」，
//     順序倒轉就係慢一幀，而慢一幀喺呢度屬口徑錯誤唔係調參）。
//
// 取證判詞（上板先收口，HUD_DEBUG_UI）：1 Hz 印
//   [CS] lon= lat= lvl= act= v= rl= rr= sf= ext= rows= px= mag= vy= el= er=
//     · lon=/lat= 仲裁＋EMA **之後**嘅落屏值；rl=/rr= 係總線 raw tic ⇒ 刻度 ÷30 啱唔啱睇
//       呢三欄；el=/er= ＝仲裁**之後**、EMA **之前**嘅目標 tic ⇒ 判「呢一幀究竟係 raw76
//       定兜底頂上去」只准睇呢兩欄同 rl/rr 對照（el≈rl ⇒ raw76 食住；el 同 rl 冇關 ⇒ 兜底上場）；
//     · §159 方向判詞（用家判詞②嘅收口欄）：`vy=` 帶號，<0＝向上掃／>0＝向下掃（行號 space）。
//       落煞／回收時 vy 必須反號＋成場向上；右彎（fb_lat＋）時橫漂要同 G 反方向。串口有數
//       就唔使靠眼，但「反唔反方向」最終仍然係用家對住塊板拍板（CS_ACCEL_*_SIGN／CS_LAT_SIGN
//       四粒符號旋鈕全部未收口）；
//     · §158 **sf= 語義**：深度 1.0 時嘅丝長 px（0..CS_LEN_MAX）；§159 起佢食**合矢量** |G|
//       ⇒ 台階測試要睇 sf 跟 max(|rl|,|rr|) 連續爬，**橫滑桿單獨推都要有數**（呢條先係
//       判詞③「20–30 km/h 轉彎冇反應」嘅收口證據欄）；0 G 必須落返 CS_DOT_LEN 以下先有
//       「圆點→紅雨」對比。ext= = sf/CS_LEN_EXT_STEP 桶（0..6）；
//     · mag= = |flow|（px/s ×256）⇒ 判「有冇凍屏」睇佢唔使睇 vy（|vy| 恆 = mag）；
//     · rows= ×0.06 ms（§131 推送模型）＝星場自己本職嘅**推送賬**；§159 橫漂構造上唔入呢條賬
//       （X 恆全寬），但圆點三帶各 +1 行 ⇒ rows 有可能微升，要老實計；
//     · px=/s ÷ 幀率＝每幀光柵嘗試粒數＝**光柵賬**（host 端口實測 dt=33 ms：巡航 0 G
//       ink 700 px/幀、+1.35 G ink 3,026 px/幀、推送帶 441..461 行 ⇒ 自主補推上界 ~27 ms；
//       §159 三帶加大 ⇒ 呢個數會升，板上實測先至算數，唔准抄端口宣稱）。
//   未收口（只能上板答）：CS_HOT_ON_POS_G（加速食唔食紅表，同 §148 衝突）、
//     CS_FLOW_K_Q8／CS_LEN_K1/K2 刻度、CS_LAT_SIGN 同 CS_ACCEL_LON/LAT_SIGN 三粒符號、
//     CS_FB_MIN_Q8（兜底幾時上位）。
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
// §159 仲裁／方向取證（四欄全部讀現成檔案靜態，唔準另存第二份狀態）：
int  CyberStarfield::flowMagQ8() { return (int)s_flow_mag_q8; }   // |flow|（Q8 px/s）
int  CyberStarfield::vyQ8()      { return (int)s_vy_q8; }         // 帶號：<0 向上掃／>0 向下
int  CyberStarfield::effLonQ8()  { return (int)s_eff_lon_q8; }    // 仲裁後目標（EMA 之前）
int  CyberStarfield::effLatQ8()  { return (int)s_eff_lat_q8; }
uint32_t CyberStarfield::drainPixelStat() {
    const uint32_t v = s_stat_px;
    s_stat_px = 0;
    return v;
}

#endif  // HUD_CYBERSTAR
