// ============================================================================
//  ChargeEnergyField.cpp — 充電向心匯聚場（逐幀路徑零浮點、零 malloc、零 LVGL 物件）
//  口徑與設計理由見 ChargeEnergyField.h 檔頭；本檔只寫實現，唔重複辯護。
// ============================================================================
#include "ChargeEnergyField.h"

#if HUD_CHARGE_FIELD

#include <stddef.h>
#include "esp_attr.h"
#include "HudSincos.h"          // 全倉唯一一份 1024 點 Q14 弦表＋HUD_TH_PER_PX_Q16

// ----------------------------------------------------------------------------
// 16 級實色 LUT（鐵律 4：查表即色，冇混合）。索引 0＝最暗、15＝最亮。
//   DC 冰青：外緣 0x0125（暗藍）→ 核心 0x4FFF（白熱冰青）。
//     ⚠ 規格書寫末格 0x47FF，但 0x47FF **正好等於 CyberStarfield 青表末格** ⇒ 撞
//       §168 跨模組色值零重疊硬閘（self-erase 認色匹配，同值就會喺 D／P 交替嘅淡出
//       窗口擦走別人啱啱畫嘅一格）。改 0x4FFF＝同色相再抬一格 R（(74,255,255)），
//       「越接近電池核心越白熱」呢條視覺意圖一字冇改。
//   AC 霓虹綠：外緣 0x0161（暗綠）→ 核心 0x27F0（亮綠）。
//   兩張表逐格亮度單調、互相零重疊，亦同 NaviUI 前景 71 色／CS 32 色／BG 36 色零重疊
//   （由 tools/hud_simulator_v2.py [CF] 色閘逐格對帳，唔准靠目測）。
//   ⚠ 索引 0 係「地板預留」：落筆一律 CF_DRAW_MIN_LI=1 起 ⇒ 0x0125 構造上唔會整片鋪屏
//     （§155 教訓：地基唔准降返落「從純黑無感浮現」嗰幾格；呢度地板＝1 級 lum≈56）。
// ----------------------------------------------------------------------------
static DRAM_ATTR uint16_t s_lut_dc[CF_LEVELS] = {
    0x0125, 0x126A, 0x1B0C, 0x1BAF, 0x2430, 0x2492, 0x2D14, 0x3575,
    0x35B7, 0x3E18, 0x3E79, 0x3EDB, 0x471C, 0x475D, 0x4FBE, 0x4FFF
};
static DRAM_ATTR uint16_t s_lut_ac[CF_LEVELS] = {
    0x0161, 0x0AA4, 0x0B45, 0x0BC6, 0x1448, 0x14A9, 0x1529, 0x156A,
    0x1DCB, 0x1E2C, 0x1E6D, 0x1ECD, 0x1F0E, 0x276F, 0x27AF, 0x27F0
};
static_assert(CF_LEVELS == 16, "LUTs are 16-entry by construction");

// ----------------------------------------------------------------------------
// 粒子池（DRAM 靜態；鐵律 5）。一粒只有四樣狀態：半徑 r_q8、角 th、逐粒速度散布 vk、
//   本幀形態（格數／每格角距）；色階由 r 單調推出 ⇒ 唔開逐粒旋鈕。
//   —— §152 self-erase 憑據 ——
//   存嘅係**繪製輸入**（pr_q8／pth／pdth／pcells／pli／plut）而唔係色值：cf_cells 係
//   「輸入 → 逐格色」嘅純函數，而所有輸入嘅浮動源（s_level／s_dc／尾長／每格角距）已經
//   喺落筆嗰幀 capture ⇒ 擦除嗰幀重算必然得出同一個色。
//   ⚠ 唔准喺擦除嗰幀讀任何會郁嘅全域狀態（§156 紀律）：尤其 pdth——每格角距 =
//     2 px ÷ r 係**逐粒**值，全域化就會喺功率一郁嗰幀擦錯列 ⇒ 螺旋永遠留渣。
//   ⚠ th／pth 係 uint16 環形角 ⇒ 「th − k·dth」自然回繞，繪製同結清算出同一個角。
// ----------------------------------------------------------------------------
struct CfParticle {
    int32_t  r_q8;          // 本幀頭位半徑（Q8 px，90..214）
    int32_t  pr_q8;         // 上幀頭位半徑（憑證）
    uint32_t phid;          // 上幀實際繪製所屬 s_frame_id（同幀多區 composite 唔准重擦）
    uint16_t th;            // 本幀頭位角（Q16 環形）
    uint16_t pth;           // 上幀頭位角（憑證）
    uint16_t dth;           // 本幀每格角距 Q16 = CF_TAIL_CELL_PX ÷ r
    uint16_t pdth;          // 上幀每格角距（憑證）
    uint16_t vk_q8;         // 逐粒徑向/切向速度散布（Q8，200..312）⇒ 破同心環同步到站
    uint8_t  cells;         // 本幀尾跡格數（1 頭 + 尾格）
    uint8_t  pcells;        // 上幀格數（憑證）
    uint8_t  pli;           // 上幀亮度級（憑證）
    uint8_t  plut;          // 上幀色表號（0=AC 綠 1=DC 青）
    uint8_t  pdrawn;        // 有未結清嘅繪製痕跡（1＝要擦）
    uint8_t  visible;       // 頭位落喺環帶內
};
static DRAM_ATTR CfParticle s_p[CF_MAX_PARTICLES];
static_assert(sizeof(CfParticle) == 28,
              "DRAM 帳：40 粒 × 28 B = 1,120 B（含 self-erase 憑證 12 B/粒）");

static DRAM_ATTR uint32_t s_rng = 0x9E3779B9u;   // xorshift32（零分配、可重現）

// —— 遙測/物理狀態 ——
static int32_t  s_vr_q8 = 0;             // 本幀徑向速度 Q8 px/s（kw 驅動）
static int32_t  s_vt_q8 = 0;             // 本幀切向速度 Q8 px/s（kw 驅動）
static int      s_tail_px = CF_TAIL_BASE;
static int      s_cells = CF_TAIL_BASE / CF_TAIL_CELL_PX;
static int      s_level = 0;             // 淡入/淡出閘（0＝完全不畫，但仍要擦殘影）
static uint32_t s_fade_acc = 0;          // 入場計時（檔案層級：init() 要清得返，見下面紅字）
static uint32_t s_fade_acc_off = 0;      // 退場計時
static int      s_dc = 0;                // 本幀色表（繪製輸入；擦除食逐粒 plut）
static int32_t  s_halo_off = 0;          // 呼吸環本幀徑向偏移（−2..+2 px）
static int      s_halo_li = 0;
static int16_t  s_halo_pr = 0;           // 上幀環半徑（憑證）
static uint8_t  s_halo_pli = 0, s_halo_plut = 0, s_halo_drawn = 0;
static uint32_t s_halo_phid = 0;
static uint32_t s_last_now_ms = 0, s_last_push_ms = 0, s_frame_id = 1;
static const ChargeEnergyField::Port* s_port = nullptr;
// —— 成本/行為取證（只俾 HUD_DEBUG_UI 嗰行 [CF] 食；唔係第二份物理狀態）——
static int s_band_rows = 0;
static volatile uint32_t s_stat_px = 0;

// ----------------------------------------------------------------------------
// 工具：全整數、全無分支炸裂。
// ----------------------------------------------------------------------------
static inline uint32_t cf_rng32(void) {
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;
    return s_rng;
}

static inline int cf_clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

// 環帶判定（鐵律 2：平方比較，唔開根號）。①幾何閘：90² ≤ r² ≤ 216² ⇒ 中央 hero（R<88）
//   同外圈 SOC 環（218..224）構造上碰唔到；閱讀區保護全部交俾②黑像素閘。
static inline bool cf_in_band(int x, int y) {
    const int dx = x - CF_C, dy = y - CF_C;
    const int32_t r2 = dx * dx + dy * dy;
    return (r2 >= CF_R_IN2) && (r2 <= CF_R_OUT2);
}

// 極座標 → 屏幕格（全部整數移位；負數算術右移＝確定性，繪製同結清必然同一格）。
//   r_q8 × cos_q14 = r·cos·2^20 ⇒ >>20 落返整 px。
static inline void cf_polar(int32_t r_q8, uint16_t th, int* x, int* y) {
    const int32_t rx = ((r_q8 * (int32_t)hud_cos_q14(th)) >> 20);
    const int32_t ry = ((r_q8 * (int32_t)hud_sin_q14(th)) >> 20);
    *x = CF_C + (int)rx;
    *y = CF_C + (int)ry;
}

// 重生：向心場嘅「新粒子」由外緣帶擲一個半徑＋隨機角（用家規格 195..214）。
//   逐粒速度散布 vk 一齊重擲 ⇒ 同一批唔會同步到站（冇呢粒就係一圈圈同心環同時消失）。
static void cf_respawn(CfParticle& p) {
    const int r = CF_R_SPAWN_MIN +
                  (int)(cf_rng32() % (uint32_t)(CF_R_SPAWN_MAX - CF_R_SPAWN_MIN + 1));
    p.r_q8 = (int32_t)r << 8;
    p.th = (uint16_t)(cf_rng32() & 0xFFFFu);
    p.vk_q8 = (uint16_t)(CF_JIT_MIN_Q8 +
                         (uint32_t)(cf_rng32() % (uint32_t)(CF_JIT_MAX_Q8 - CF_JIT_MIN_Q8 + 1)));
    p.dth = 0;
    p.cells = 0;
    p.visible = 0;
}

// ----------------------------------------------------------------------------
// init / attach
// ----------------------------------------------------------------------------
void ChargeEnergyField::init() {
    s_rng = 0x9E3779B9u;
    for (int i = 0; i < CF_MAX_PARTICLES; i++) {
        cf_respawn(s_p[i]);
        // 開機分佈：半徑喺成條路程 [91, 214] 均勻（唔准粒粒喺外緣排一支隊慢慢入場）
        s_p[i].r_q8 = (int32_t)(CF_R_IN + 1 +
                                (uint32_t)(cf_rng32() % (uint32_t)(CF_R_SPAWN_MAX - CF_R_IN))) << 8;
        s_p[i].pdrawn = 0;                 // 池係靜態零初始化，呢行只係把意圖寫明（起錨安全）
    }
    s_vr_q8 = 0; s_vt_q8 = 0;
    s_tail_px = CF_TAIL_BASE; s_cells = CF_TAIL_BASE / CF_TAIL_CELL_PX;
    s_level = 0; s_dc = 0;
    s_fade_acc = 0; s_fade_acc_off = 0;
    s_halo_off = 0; s_halo_li = 0;
    s_halo_pr = 0; s_halo_pli = 0; s_halo_plut = 0; s_halo_drawn = 0; s_halo_phid = 0;
    s_last_now_ms = 0; s_last_push_ms = 0; s_frame_id = 1;
    s_band_rows = 0; s_stat_px = 0;
}

void ChargeEnergyField::attach(const Port* p) { s_port = p; }

// ----------------------------------------------------------------------------
// 每幀：dt → 速度／尾長／色表 → 逐粒徑向推進＋角度積分（ω = v_t/r ⇒ 1/r 渦流）
//   ⚠ 呢度只推幾何、唔碰 framebuffer（寫入由 composite/present 兩條路負責）。
// ----------------------------------------------------------------------------
void ChargeEnergyField::updateField(int32_t power_kw_q8, int on, uint32_t now_ms) {
    uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
    s_last_now_ms = now_ms;
    s_frame_id++;                                  // 幀號（self-erase 判「同幀唔准重擦」）
    dt = (uint32_t)cf_clampi((int)dt, 8, 250);     // 幀距鉗位（同 §106 環／CS 口徑）

    if (power_kw_q8 < 0) power_kw_q8 = 0;
    if (power_kw_q8 > CF_KW_CEIL_Q8) power_kw_q8 = CF_KW_CEIL_Q8;

    // —— 淡入/淡出（非充電 ⇒ 只郁 level，唔算物理 ⇒ 省電）——
    const bool want_on = (on != 0);
    if (want_on) {
        if (s_level < CF_LEVELS) {
            // 用 dt 積分，唔靠幀數（§143 #6 口徑）。⚠ 計時器係檔案層級而且到站要歸零：
            //   function-local static 跨 init() 留低餘數 ⇒ 上一段充電結束嗰下嘅零頭會攞
            //   落下一段，淡入快半級——而 host 確定性閘都畀呢條餘數弄花。
            s_fade_acc += dt;
            while (s_fade_acc >= 1000u / CF_FADE_STEP_PER_S && s_level < CF_LEVELS) {
                s_fade_acc -= 1000u / CF_FADE_STEP_PER_S;
                s_level++;
            }
            if (s_level >= CF_LEVELS) s_fade_acc = 0;
        }
    } else if (s_level > 0) {
        s_fade_acc_off += dt;
        while (s_fade_acc_off >= 1000u / CF_FADE_STEP_PER_S && s_level > 0) {
            s_fade_acc_off -= 1000u / CF_FADE_STEP_PER_S;
            s_level--;
        }
        if (s_level == 0) {                        // 完全退場：釋放跟隨器（下次入場由零起手）
            s_fade_acc_off = 0;
            s_vr_q8 = 0; s_vt_q8 = 0;
            s_tail_px = CF_TAIL_BASE; s_cells = CF_TAIL_BASE / CF_TAIL_CELL_PX;
            s_dc = 0; s_halo_off = 0; s_halo_li = 0;
        }
    }
    if (s_level == 0) return;                      // 退場中照樣要推多一次擦殘影（present 嗰邊計）

    // —— 色表：一刀決定成場係「冰青」定「霓虹綠」（總線冇 AC／DC 欄 ⇒ 功率代理）——
    s_dc = (power_kw_q8 >= CF_DC_KW_Q8) ? 1 : 0;

    // —— 三口徑分工：kw 推流速＋尾長；r 推色階；時間只推呼吸環 ——
    s_vr_q8 = CF_V_R_BASE_Q8 + (int32_t)((power_kw_q8 * CF_V_R_NUM) / CF_V_R_DEN);
    s_vt_q8 = CF_V_T_BASE_Q8 + (int32_t)((power_kw_q8 * CF_V_T_NUM) / CF_V_T_DEN);
    s_tail_px = cf_clampi(CF_TAIL_BASE +
                          (int)((power_kw_q8 * CF_TAIL_NUM) / CF_TAIL_DEN),
                          CF_TAIL_BASE, CF_TAIL_MAX);
    s_cells = s_tail_px / CF_TAIL_CELL_PX;
    if (s_cells > CF_TAIL_CELLS_MAX) s_cells = CF_TAIL_CELLS_MAX;   // 光柵步數有界（＋憑證 u8 唔准溢位）

    // —— 核心呼吸環：只食時間 ⇒ 同粒子形態零耦合（幅度高、色階跟住逆位）——
    {
        const uint16_t th_q16 = (uint16_t)(((uint32_t)(now_ms % CF_HALO_PERIOD_MS) * 65536u)
                                           / CF_HALO_PERIOD_MS);
        const int32_t s14 = (int32_t)hud_sin_q14(th_q16);        // ±16384
        s_halo_off = (s14 * CF_HALO_AMP_PX) >> 14;               // −2..+2 px
        s_halo_li = cf_clampi(CF_HALO_LI_BASE - (int)s_halo_off, 0, CF_LEVELS - 1);
    }

    // —— 逐粒推進（每粒兩條乘加＋一次除法 ⇒ 40 粒全幀 0.02 ms 級）——
    for (int i = 0; i < CF_MAX_PARTICLES; i++) {
        CfParticle& p = s_p[i];
        // 先乘逐粒散布（>>8）再乘 dt ⇒ 中間值恒 <1e7，int32 唔會炸
        const int32_t dr_q8 = (((s_vr_q8 * (int32_t)p.vk_q8) >> 8) * (int32_t)dt) / 1000;
        p.r_q8 -= dr_q8;
        const int r_px = (int)(p.r_q8 >> 8);
        if (r_px <= CF_R_IN) { cf_respawn(p); continue; }   // 到站：由外緣重新出生

        // 角距：切向路程換弧度制角（ω = v_t/r ⇒ 越近核心越急，就係渦流本體）
        const int32_t arc_q8 = (((s_vt_q8 * (int32_t)p.vk_q8) >> 8) * (int32_t)dt) / 1000;
        p.th = (uint16_t)(p.th + (uint16_t)((arc_q8 * (int32_t)HUD_TH_PER_PX_Q16)
                                            / ((int32_t)r_px * 256)));
        // 每格角距（2 px 弧長 ÷ r）：一幀一粒一次除法，繪製＋結清共用同一份
        p.dth = (uint16_t)(((int32_t)CF_TAIL_CELL_PX * (int32_t)HUD_TH_PER_PX_Q16) / (int32_t)r_px);
        p.cells = (uint8_t)s_cells;
        p.visible = (r_px >= CF_R_IN && r_px <= CF_R_OUT) ? 1 : 0;
    }
}

// ----------------------------------------------------------------------------
// 光柵化：實色逐格寫入；逐像素雙閘（環帶閘＋黑像素先寫）＋ §152 self-erase。
//   擦除條件係「*px == 上幀由同一份憑證復原出嘅色」（精確匹配）⇒ 前景同色像素最多被
//   誤擦一格，而前景（時鐘／SOC／續航／狀態字）每幀都會被 LVGL 重畫 ⇒ 構造上傷唔到。
//   level==0（退咗充電版面）照擦，否則面板永久留低向心場殘影。
//   slice：行距恆 466，buf[0] 對應絕對行 y_base。
// ----------------------------------------------------------------------------
static inline void cf_put(uint16_t* buf, int y_base, int y_first, int y_last,
                          int x, int y, uint16_t col, int erase) {
    if ((uint32_t)x >= CF_SCREEN) return;                    // 一次比較食晒 x<0／x≥466
    if (y < y_first || y > y_last || (uint32_t)y >= CF_SCREEN) return;
    if (!cf_in_band(x, y)) return;                           // ① 幾何環帶閘
    uint16_t* px = &buf[(size_t)(y - y_base) * CF_SCREEN + x];
    if (erase) {
        if (*px == col) { *px = 0; s_stat_px++; }            // 只認得上幀自己寫嘅色
        return;
    }
    if (*px == 0) { *px = col; s_stat_px++; }                // ② 黑像素先寫（前景墨自保）
}

// 一筆格嘅逐格色：i=0 係頭（2×2 星核，抬 CF_HEAD_CORE_BOOST 級），i≥1 係 1×1 細絲由
//   li 線性衰到 CF_DRAW_MIN_LI ⇒「頭亮尾暗」由**實色梯級**提供，唔係 alpha 混合（鐵律 4）。
//   繪製／擦除兩條路共用呢個純函數 ⇒ 色必然對稱。
static inline uint16_t cf_cell_col(const uint16_t* lut, int i, int cells, int li) {
    int k;
    if (i == 0) k = li + CF_HEAD_CORE_BOOST;
    else        k = li - (i * li) / (cells > 0 ? cells : 1);
    return lut[cf_clampi(k, CF_DRAW_MIN_LI, CF_LEVELS - 1)];
}

// 一粒粒子嘅向心螺旋一筆：格 k 喺「半徑 +2k px、角度 −k·dth」⇒ 尾永遠拖喺頭嘅
//   **外後方**（逆螺旋），正正係「被吸落核心」嗰條路徑嘅痕。
//   ⚠ 全函數只由 (r_q8, th, cells, dth, li, lut) 決定 ⇒ cf_paint_slice 嘅收口判據同
//     cf_active_band 嘅推送帶**必須食呢同一個函數**（各寫各嘅 ±1 就構造上收唔到口，
//     §155d 嗰刀教開嘅訓）。buf==nullptr ⇒ 只量 y 聯集（同 BG 嗰個口徑）。
static void cf_cells(uint16_t* buf, int y_base, int y_first, int y_last,
                     int32_t r_q8, uint16_t th, int cells, int dth, int li,
                     const uint16_t* lut, int erase, int* lo, int* hi) {
    for (int k = 0; k < cells; k++) {
        int x, y;
        cf_polar(r_q8 + (((int32_t)k * CF_TAIL_CELL_PX) << 8), (uint16_t)(th - k * dth), &x, &y);
        //   footprint 聯集只准計「①環帶閘通過咗嘅格」：帶外格構造上寫唔落亦擦唔走，攞原始
        //   坐標計就虛咂——重生帶 195..214 加尾跡最長 28 px 會推到 r=242（>面板半徑 233），
        //   成條帶被鉗到 0..465 ⇒ 每一刀都係全帶推送（host 實測：26 ms/幀變 28 ms/幀兼
        //   帶高假賬）。收口判據同推送帶食呢同一份幾何，改一處兩邊跟住。
        //   頭部 2×2 比格心多一行 ⇒ 一齊計（呢行先係真會落筆嘅一行）。
        if (lo && hi && cf_in_band(x, y)) {
            if (y < *lo) *lo = y;
            const int hy = (k == 0 && cf_in_band(x, y + 1)) ? y + 1 : y;
            if (hy > *hi) *hi = hy;
        }
        if (buf == nullptr) continue;
        const uint16_t col = cf_cell_col(lut, k, cells, li);
        if (k == 0) {                                       // 2×2 亮星核（指向 r=90 嗰邊）
            cf_put(buf, y_base, y_first, y_last, x,     y,     col, erase);
            cf_put(buf, y_base, y_first, y_last, x + 1, y,     col, erase);
            cf_put(buf, y_base, y_first, y_last, x,     y + 1, col, erase);
            cf_put(buf, y_base, y_first, y_last, x + 1, y + 1, col, erase);
        } else {
            cf_put(buf, y_base, y_first, y_last, x, y, col, erase);   // 1×1 漸暗細絲
        }
    }
}

// 核心呼吸能量環：中點圓（Bresenham）——8 重對稱、每步 x+1 ⇒ 周長 1 px 連續、零三角函數。
//   ⚠ 唔准改做極座標取樣：r=93 周長 584 px，512 樣本步距 1.14 px，喺 45° 帶 rounding
//     會攞到 2 px 縫 ⇒ 環睇落係虛線（§157 嗰场「樣本距 5.5 px ⇒ cardinal 豁口」同款根因，
//     只係幅度細到睇唔睇得見嘅分別）。
//   ⚠ 呢段同 BleGalaxyRadar.cpp 嗰份 bg_ring_at 形式上重咗 12 行：兩檔各自嘅落筆閘
//     （黑像素＋環帶）唔同、而且 HUD_BLEGALAXY／HUD_CHARGE_FIELD 係**互相獨立**嘅編譯閘
//     ⇒ 抽公共符號會令出貨環境拖入另一檔，屬得不償失。抄手風險由「八對稱點＋一步 d
//     更新」呢 12 行零可調參數嚟封死（冇參數就冇漂移空間）。
static void cf_circle(uint16_t* buf, int y_base, int y_first, int y_last,
                      int r, uint16_t col, int erase, int* lo, int* hi) {
    if (lo && hi) { if (CF_C - r < *lo) *lo = CF_C - r; if (CF_C + r > *hi) *hi = CF_C + r; }
    if (buf == nullptr || r <= 0) return;
    int x = 0, y = r, d = 3 - 2 * r;
    while (x <= y) {
        cf_put(buf, y_base, y_first, y_last, CF_C + x, CF_C - y, col, erase);
        cf_put(buf, y_base, y_first, y_last, CF_C - x, CF_C - y, col, erase);
        cf_put(buf, y_base, y_first, y_last, CF_C + x, CF_C + y, col, erase);
        cf_put(buf, y_base, y_first, y_last, CF_C - x, CF_C + y, col, erase);
        cf_put(buf, y_base, y_first, y_last, CF_C + y, CF_C - x, col, erase);
        cf_put(buf, y_base, y_first, y_last, CF_C - y, CF_C - x, col, erase);
        cf_put(buf, y_base, y_first, y_last, CF_C + y, CF_C + x, col, erase);
        cf_put(buf, y_base, y_first, y_last, CF_C - y, CF_C + x, col, erase);
        if (d < 0) { d += 4 * x + 6; }
        else       { d += 4 * (x - y) + 10; y--; }
        x++;
    }
}

static void cf_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    const bool drawing = (s_level > 0);
    const uint16_t* lut = s_dc ? s_lut_dc : s_lut_ac;

    // —— ① 結清上幀一筆（同幀多區 composite 只准擦一次 ⇒ phid 閘）——
    for (int i = 0; i < CF_MAX_PARTICLES; i++) {
        CfParticle& p = s_p[i];
        if (!(p.pdrawn && p.phid != s_frame_id)) continue;
        //   ⚠ 只有「成筆都喺呢個 slice 內」先准結清：部分擦除就留低 pdrawn，等覆蓋到
        //   嗰一刀（present() 嘅帶就係照待擦筆計，構造上必然收斂）。
        //   收口判據必食**鉗到面板內**嘅範圍（§155d）：屏外像素構造上寫唔落亦擦唔走，
        //   攞原始坐標比較會永遠收唔到口 ⇒ 粒卡死喺 pdrawn=1，每幀白擦一筆兼再也画唔出。
        //   聯集同繪製食**同一次** cf_cells 呼叫（lo/hi 由落筆嗰趟順手累計），唔准喺呢度
        //   再行多一趟幾何——兩趟就係兩個取捨點，第日改一格就分岔。
        int lo = CF_SCREEN, hi = -1;
        cf_cells(buf, y_base, y_first, y_last, p.pr_q8, p.pth, p.pcells, p.pdth,
                 p.pli, p.plut ? s_lut_dc : s_lut_ac, 1, &lo, &hi);
        if (cf_clampi(lo, 0, CF_SCREEN - 1) >= y_first &&
            cf_clampi(hi, 0, CF_SCREEN - 1) <= y_last) p.pdrawn = 0;
    }
    if (s_halo_drawn && s_halo_phid != s_frame_id) {
        const uint16_t hcol = (s_halo_plut ? s_lut_dc : s_lut_ac)[s_halo_pli];
        cf_circle(buf, y_base, y_first, y_last, (int)s_halo_pr, hcol, 1, nullptr, nullptr);
        if (cf_clampi(CF_C - s_halo_pr, 0, CF_SCREEN - 1) >= y_first &&
            cf_clampi(CF_C + s_halo_pr, 0, CF_SCREEN - 1) <= y_last) s_halo_drawn = 0;
    }
    if (!drawing) return;

    // —— ② 畫本幀 ——
    for (int i = 0; i < CF_MAX_PARTICLES; i++) {
        CfParticle& p = s_p[i];
        // ⚠ 收斂紅線：上幀一筆未成條結清 ⇒ 呢幀唔准畫新筆（否則憑證被覆蓋，舊線餘渣
        //   永遠 leak）。present() 嘅帶必然包含待擦筆 ⇒ 下一幀必然收口。
        if (p.pdrawn && p.phid != s_frame_id) continue;
        if (!p.visible) continue;
        const int r_px = (int)(p.r_q8 >> 8);
        //   色階由半徑單調推出（0..15）⇒「越接近電池核心越亮」；上限照食 s_level-1，
        //   再扣返頭部 2×2 嘅 CF_HEAD_CORE_BOOST 預留 ⇒ 淡入頭 0.4 s 唔會一堆核心頂死。
        const int li = cf_clampi((CF_R_OUT - r_px) >> CF_LI_SHIFT,
                                 0, s_level - 1 - CF_HEAD_CORE_BOOST);
        if (li < CF_DRAW_MIN_LI) continue;                 // 淡出中：呢粒已黑到唔使畫
        cf_cells(buf, y_base, y_first, y_last, p.r_q8, p.th, p.cells, p.dth,
                 li, lut, 0, nullptr, nullptr);
        p.pr_q8 = p.r_q8; p.pth = p.th; p.pdth = p.dth; p.pcells = p.cells;
        p.pli = (uint8_t)li; p.plut = (uint8_t)s_dc;
        p.phid = s_frame_id; p.pdrawn = 1;
    }
    {   // 呼吸環喺粒子之後（同色表、同閘）：粒子頭優先據位，環只補縫
        //   ⚠ §168 紅線同樣食呢粒環：上幀環未**成條**結清（細 slice 只擦到一截）就唔准
        //     畫新環——否則 s_halo_pr/pli 俾人覆蓋，擦唔走嗰半圈永遠冇人認領。host 真碼
        //     收斂閘實測過：冇呢條閘，細 slice 劇本退場後留低成圈 y139..327 殘影 1,994 格
        //     而 pendingDrawn()=0（簿記自以為清乾淨＝最難嘅一種漏）。
        if (s_halo_drawn && s_halo_phid != s_frame_id) { /* 本幀唔准畫新環 */ }
        else {
            const uint16_t hr = (int16_t)(CF_HALO_R + (int)s_halo_off);
            const int li = cf_clampi(s_halo_li, 0, s_level - 1);
            if (li >= CF_DRAW_MIN_LI) {
                cf_circle(buf, y_base, y_first, y_last, (int)hr, lut[li], 0, nullptr, nullptr);
                s_halo_pr = hr; s_halo_pli = (uint8_t)li; s_halo_plut = (uint8_t)s_dc;
                s_halo_phid = s_frame_id; s_halo_drawn = 1;
            }
        }
    }
}

// §152 推送帶聯集：「待擦嘅上幀一筆 ∪ 待畫嘅本幀一筆」（漏咗要擦嗰啲就係條碼根因）。
//   行範圍一律食 cf_cells／cf_circle 同一份幾何，唔准喺呢度抄第二個 ±1。
static bool cf_active_band(int* y0o, int* y1o) {
    int y0 = CF_SCREEN, y1 = -1;
    for (int i = 0; i < CF_MAX_PARTICLES; i++) {
        const CfParticle& p = s_p[i];
        if (p.pdrawn && p.phid != s_frame_id) {                 // 待擦
            cf_cells(nullptr, 0, 0, CF_SCREEN - 1, p.pr_q8, p.pth, p.pcells, p.pdth,
                     p.pli, p.plut ? s_lut_dc : s_lut_ac, 1, &y0, &y1);
        }
        if (s_level > 0 && p.visible) {                         // 待畫
            cf_cells(nullptr, 0, 0, CF_SCREEN - 1, p.r_q8, p.th, p.cells, p.dth,
                     0, s_dc ? s_lut_dc : s_lut_ac, 0, &y0, &y1);
        }
    }
    if (s_halo_drawn && s_halo_phid != s_frame_id) {            // 待擦嘅環
        if (CF_C - s_halo_pr < y0) y0 = CF_C - s_halo_pr;
        if (CF_C + s_halo_pr > y1) y1 = CF_C + s_halo_pr;
    }
    if (s_level > 0) {                                          // 待畫嘅環
        const int hr = CF_HALO_R + (int)s_halo_off;
        if (CF_C - hr < y0) y0 = CF_C - hr;
        if (CF_C + hr > y1) y1 = CF_C + hr;
    }
    if (y1 < y0) { s_band_rows = 0; return false; }
    // 帶高一律先鉗返落面板（0..465）先准計——present() 推嘅就係鉗後嘅範圍，攞原始坐標
    //   計會報出「大過塊屏」嘅假賬（CS §155 實測見過）。
    const int yc0 = cf_clampi(y0, 0, CF_SCREEN - 1);
    const int yc1 = cf_clampi(y1, 0, CF_SCREEN - 1);
    s_band_rows = yc1 - yc0 + 1;                    // =實際推送行數（×0.06 ms 就係推送賬）
    *y0o = yc0; *y1o = yc1;
    return true;
}

// flush 掛鉤（同 naviui_ring_composite_rows 同款：切片起點 (0,y_first)）
void ChargeEnergyField::composite(uint16_t* buf, int y_first, int y_last) {
    if (y_first < 0) y_first = 0;
    if (y_last > CF_SCREEN - 1) y_last = CF_SCREEN - 1;
    if (y_first > y_last) return;
    cf_paint_slice(buf, y_first, y_first, y_last);
}

// 閒置幀自主補推：fb 直寫＋全寬 Y 帶推送（X 恆 0..465——§106g 治理紅線）。
//   帶高＝「待擦 ∪ 待畫」聯集；level==0（啱啱退咗充電版面）都要推多一次把殘影擦走——
//   只要仲有 pdrawn 未結清，present() 就唔准早退（residue=0 驗收就係靠呢條）。
bool ChargeEnergyField::present(uint32_t now_ms) {
    if (s_port == nullptr || s_port->fb == nullptr || s_port->push_rect == nullptr)
        return false;
    int ry0, ry1;
    if (!cf_active_band(&ry0, &ry1)) return false;   // 冇痕要擦亦冇粒要畫 ⇒ 唔碰面板
    if (s_last_push_ms != 0 && (uint32_t)(now_ms - s_last_push_ms) < CF_PUSH_MIN_MS)
        return false;
    const int y0 = cf_clampi(ry0, 0, CF_SCREEN - 1);
    const int y1 = cf_clampi(ry1, 0, CF_SCREEN - 1);
    uint16_t* fb = s_port->fb();
    if (fb == nullptr) return false;
    cf_paint_slice(fb, 0, y0, y1);
    // DCache 寫回由呼叫端跟 §106c 同一條規處理（本檔唔抄第二份 cache 口徑）
    s_port->push_rect(0, y0, CF_SCREEN - 1, y1);
    s_last_push_ms = now_ms;
    return true;
}

// ----------------------------------------------------------------------------
// INTEGRATION（接線口徑照 CyberStarfield，呢段只留判詞）：
//   · main.cpp：static ChargeEnergyField::Port s_cf_port = { hudRingFb, hudRingPushRect };
//     init()／attach() 各一次；flush 三掛鉤 composite(...) 搭順風車（零額外推送），
//     次序一律喺 naviui_ring_composite_rows **之後**（SOC 環 218..224 永遠贏過場）；
//   · NaviUI.cpp：P 檔充電版面段＝本檔唯一 updateField/present 呼叫點，唔准第二處。
//
// 取證判詞（上板先收口，HUD_DEBUG_UI）：1 Hz 印
//   [CF] lvl= act= kw= dc= vr= vt= tail= halo= n= rows= px= drawn=
//     · vr=/vt=/tail= 同 [CF] kw= 對帳 ⇒ 三口徑分工有冇跑偏（kw 升而 tail 唔升＝斷咗鏈）；
//     · dc= 係 AC／DC 代理線唯一可見證據（25 kW 上下應翻表）；
//     · rows= ×0.06 ms（§131 推送模型）＝推送賬；px/s ÷ 幀率＝每幀光柵嘗試格數＝光柵賬；
//     · drawn= 退場之後必須落到 0（唔係 0 ＝ self-erase 冇收口，即判死）。
//   host 真碼收斂驗收：tools/charge_field_host.cpp ＋ charge_field_host.sh——**本檔連同
//   HudSincos.cpp 照原本嘅翻譯單元一齊編譯**（唔係 #include 抄本，亦唔准第三份鏡像），
//   假 466×466 framebuffer ＋ 假 push_rect 逐幀對帳。
//     ⇒ 斷言退場 residue == 0／pdrawn == 0，並印 DRAM 池帳＋每幀落筆格數。
// ----------------------------------------------------------------------------

int  ChargeEnergyField::level()      { return s_level; }
bool ChargeEnergyField::isActive()   { return s_level > 0; }
int  ChargeEnergyField::vrQ8()       { return (int)s_vr_q8; }
int  ChargeEnergyField::vtQ8()       { return (int)s_vt_q8; }
int  ChargeEnergyField::tailPx()     { return s_tail_px; }
int  ChargeEnergyField::haloR()      { return CF_HALO_R + (int)s_halo_off; }
bool ChargeEnergyField::isDc()       { return s_dc != 0; }
int  ChargeEnergyField::lastBandRows() { return s_band_rows; }
uint32_t ChargeEnergyField::drainPixelStat() {
    const uint32_t v = s_stat_px;
    s_stat_px = 0;
    return v;
}

int ChargeEnergyField::pendingDrawn() {
    int n = s_halo_drawn ? 1 : 0;
    for (int i = 0; i < CF_MAX_PARTICLES; i++) if (s_p[i].pdrawn) n++;
    return n;
}

int ChargeEnergyField::poolBytes() {
    return (int)(sizeof(s_p) + sizeof(s_lut_dc) + sizeof(s_lut_ac)
                 + sizeof(SINCOS_LUT_1024));
}

#endif  // HUD_CHARGE_FIELD
