// ============================================================================
//  AeroGyro.cpp — D 檔「深淵階梯色塊同心圓」（規格＝html drawMode1SteppedWells）
//  口徑與設計理由見 AeroGyro.h 檔頭；本檔只寫實現，唔重複辯護。
//  逐格路徑：零浮點、零 malloc、零 LVGL 物件、零開根號、零三角函數呼叫。
//  （`ag_isqrt_u32()` 係**逐幀一次**嘅整數開根號，唔落逐格路徑 ⇒ 唔係鐵律 2 禁嗰樣，
//    守門欄係 drainIsqrtCalls() 每幀 ≤ 1。）
// ============================================================================
#include "AeroGyro.h"

#if HUD_AERO_GYRO

#include <stddef.h>
#include "esp_attr.h"

// ----------------------------------------------------------------------------
// 四張調色盤 × 五層（由外到內，HTML `wellSteps()` 已反轉 ⇒ [0] 最亮＝最外盤、
//   [4] 最暗＝核心）。色值＝HTML `getTonalPalette()` 四格 auto 逐粒 RGB565 量化：
//     cyber   (34,110,175)(24,72,122)(16,45,80)(10,26,48)(6,14,26)
//     matrix  (26,138,102)(18,92,68)(12,58,44)(8,34,26)(5,18,14)
//     synth   (135,38,185)(86,26,138)(52,18,92)(28,12,54)(14,8,28)
//     arasaka (175,28,48)(122,20,36)(78,14,26)(45,10,18)(22,6,10)
//   ⚠ 20 格全部互唔同值、冇一格係純黑（0x0000 係「冇墨」嘅專用值，唔准當色），
//     同 BG／CF 兩場零重疊 ⇒ 由 tools/hud_simulator_v2.py `field_palettes_vs_firmware()`
//     逐格對帳（§168 0x0861／§170 0x47FF 兩手案底就係冇呢條閘食出嚟嘅）。
//   ⚠ 鐵律 4：查表即色，冇 alpha、冇混色、冇逐格算色。
// ----------------------------------------------------------------------------
static DRAM_ATTR uint16_t s_well_cyber[AG_WELL_LAYERS] = {
    0x2375, 0x122E, 0x0969, 0x08C5, 0x0063
};
static DRAM_ATTR uint16_t s_well_matrix[AG_WELL_LAYERS] = {
    0x1C4C, 0x12C8, 0x09C5, 0x0103, 0x0081
};
static DRAM_ATTR uint16_t s_well_synth[AG_WELL_LAYERS] = {
    0x8136, 0x50D0, 0x308B, 0x1846, 0x0823
};
static DRAM_ATTR uint16_t s_well_arasaka[AG_WELL_LAYERS] = {
    0xA8C5, 0x7084, 0x4863, 0x2842, 0x1021
};
static_assert(AG_WELL_LAYERS == 5, "HTML mode 1 係五層，唔准私自加層（加層＝加半徑距呢條閘）");
static DRAM_ATTR const uint16_t* const s_well[4] = {
    s_well_cyber, s_well_matrix, s_well_synth, s_well_arasaka
};
static DRAM_ATTR const uint16_t s_par_q8[AG_WELL_LAYERS] = {   // uint16：PAR4=256 食唔落 uint8
    AG_WELL_PAR0_Q8, AG_WELL_PAR1_Q8, AG_WELL_PAR2_Q8, AG_WELL_PAR3_Q8, AG_WELL_PAR4_Q8
};
//   半徑平方（鐵律 2：逐格只食乘法）。(224−27i)²，i=0 最外。
static DRAM_ATTR const uint16_t s_r2[AG_WELL_LAYERS] = {
    224u * 224u, 197u * 197u, 170u * 170u, 143u * 143u, 116u * 116u
};

// ----------------------------------------------------------------------------
// 二狀態憑證（DRAM 靜態，鐵律 5）。
//   面板模型＝**至多兩份**完整場形態，按行帶分開：
//     · `cur`（覆蓋 [clo..chi]）⇒ 本件已逐格結清嘅行帶，帶外一格都唔准宣稱；
//     · `prev` ⇒ 上一件**成件**嘅形態，佢宣稱「帯外面板全部」。
//   成場形態係 f(vx, vy, fam, level) 四粒繪製輸入嘅純函數 ⇒ 擦／畫唔使第二份狀態：
//   「擦」＝用（本幀目標）同（面板模型）兩份幾何一齊問「呢格應該變做咩」。
//   ⚠ 16 B 舊形（只有一份 prev）喺半途窗下面構造上只能二選一，兩邊都死：
//     ① 照實記 ⇒ 細 slice 永遠食「帶冇食晒」⇒ 一格都唔畫（host ⑤⑨ 實測 peak=0）；
//     ② 把成條帶記做「已畫晒」⇒ 凭證講大話 ⇒ 帶外每格對唔住凭證 ⇒ 72,122 格凍結＋恆推。
//   而家帶內／帶外分開記 ⇒ 「画咗幾多就宣稱幾多」⇒ 窄窗可以逐格渐进起場，
//   宣稱同面板構造上恒等（§182 嗰條紅線冇被 weakening，只係把宣稱嘅粒度對齊咗面板）。
//   ⚠ 紀律照守：擦除嗰幀唔准讀任何會郁嘅全域（`s_vx_px／s_vy_px／s_fam／s_level`
//     全部係「本幀」值，跨幀用就係留渣 ⇒ 要跨幀嘅嘢一律放呢張帳，唔准放全域）。
// ----------------------------------------------------------------------------
struct AgCredRec {
    int16_t  vx, vy;        // 基準位移向量 px（par=1；各層圓心由佢派生）
    uint8_t  level;         // 建場級 ⇒ 已建行 hi = f(level)
    uint8_t  fam;           // 0=青 1=綠 2=紫 3=紅金（=表號）
};
struct AgCred {
    uint32_t fid;           // `cur` 帶所屬嘅 s_frame_id（同幀多區 composite 唔准重複擦）
    AgCredRec cur;          // 本幀已結清行帶內嘅形態
    AgCredRec prev;         // 帯外面板嘅形態（成件之後先可以宣稱全場）
    int16_t  clo, chi;      // cur 帶；clo > chi ⇒ 冇帶 ⇒ 面板全場歸 prev
    uint8_t  drawn;         // 1＝面板上有本模組嘅墨（含未結清嘅半成品帶）
    uint8_t  pad[3];
};
static DRAM_ATTR AgCred s_prev;
static_assert(sizeof(AgCredRec) == 6, "DRAM 帳：一份形態 6 B（兩粒位移＋級＋調色盤）");
static_assert(sizeof(AgCred) == 24, "DRAM 帳：二狀態憑證 24 B（16 B 舊形構造上宣稱唔到半成品）");

// —— 遙測/形態狀態 ——
//   ⚠ §182：EMA 內部狀態由 Q8 升做 **Q12**（判詞見 AeroGyro.h「訊號衛生」嗰段）。
//     旧 Q8 版喺低 G 區構造上截斷：dt=16、τ=90 ⇒ α_q8 = 4096/106 = 38，目標同狀態差
//     1 格（Δ=1，即 1/256 G）⇒ step = (1·38)>>8 = **0** ⇒ 只能靠 ±1 微步每幀挪 1 格
//     ⇒ 30 Hz 下要 ~90 幀（3 s）先爬到目標，正正係「0.1 G 級別嘅彎道睇唔到反應」
//     呢個形態。Q12 下同一格 Δ = 16（= AG_EMA_Q12_PER_Q8）⇒ step = (16·38)>>8 = 2
//     ≠ 0 ⇒ 真指數曲線；死區縮到 |Δ| ≤ 6（6·38=228 < 256 ⇒ 先截斷），即 6/4096 G
//     ≈ 0.0015 G（舊 Q8 版係 1/256 G ≈ 0.004 G 起步、而且差 1 格就永遠爬 1 格慢 90 幀）。
//     【口徑帳】下游成條律（顯示鉗、gMag、兩段增益、調色盤）一律照舊食 **Q8**
//     （`ag_q12_to_q8()` 對稱還原），唔准喺嗰邊改刻度 ⇒ host 閘⑥／⑥c 嘅期望值
//     全部由 `.h` 常數派生，照舊成立。
static int32_t  s_g_lon_q12 = 0;
static int32_t  s_g_lat_q12 = 0;
//   §159 訊號來源：s_fb_* 係呼叫端餵入嘅推算 tic（÷30≈G），s_eff_* 係仲裁**之後**、
//   EMA **之前**嘅目標 g_q8。兩組全部只係「輸入/簿記」，唔入凭證 ⇒ self-erase 回放唔准食。
static int8_t   s_fb_lon = 0;
static int8_t   s_fb_lat = 0;
static int32_t  s_eff_lon_q8 = 0;
static int32_t  s_eff_lat_q8 = 0;
static uint32_t s_last_now_ms = 0;
static uint32_t s_last_push_ms = 0;
static uint32_t s_frame_id = 1;      // 每次 updateTelemetry 遞增
static int      s_level = 0;         // 建場級（0＝完全冇場）
//   ⚠ 累積器放檔層而唔係函數內 `static`：init() 清唔到函數內嗰份 ⇒ 退場後再入場會
//     食住上次嘅零頭（host 閘「同一劇本跑兩次逐幀哈希必相同」就靠呢條收口）。
static uint32_t s_fade_acc = 0;
static uint32_t s_fade_acc_off = 0;
static int      s_vx_px = 0;         // 本幀繪製輸入：X 基準位移 px
static int      s_vy_px = 0;         // 本幀繪製輸入：Y 基準位移 px
static int      s_fam = 0;           // 本幀調色盤
static int      s_band_rows = 0;     // 上次 ag_active_band() 帶高（推送成本指標）
static volatile uint32_t s_stat_px = 0;      // 落筆格數（只計真寫落嘅格；drain 後歸零）
static volatile uint32_t s_stat_isqrt = 0;   // 開根號次數（鐵律 2 守門）
static const AeroGyro::Port* s_port = nullptr;

// ----------------------------------------------------------------------------
// 本幀／上幀幾何嘅唯一表達式：AgState（基準向量＋調色盤＋已建行）。
//   空場（hi = −1）＝「面板上呢度冇我嘅墨」，入場第一幀同部分結清一律復原返呢粒。
// ----------------------------------------------------------------------------
struct AgState {
    int vx, vy;
    int fam;
    int hi;                 // 已建最後一行；−1 = 冇場
};
static const AgState s_ag_empty = { 0, 0, 0, -1 };

static inline int ag_clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline int ag_absi(int v) { return v < 0 ? -v : v; }

// Q12 → Q8（§182）：**符號對稱**還原，唔准直接 `>>4`。
//   算術右移向下取整 ⇒ 負半邊多 1 格（同 `ag_mul_odd` 檔頭登記嘅 pitch −83..+82 案底
//   同類），而 host 閘⑥ 嗰條 `vx_sym` 判詞係嚴格 ± 比較 ⇒ 四捨五入先收得住對稱。
//   穩態照構造上免誤差：EMA 目標係 Q8 整數 ×16（即 Q12 嘅整格），微步補償鉗到 exact
//   ⇒ 只有過渡期會見到呢條舍入，且 ± 兩邊同格同數。
static inline int ag_q12_to_q8(int32_t v) {
    const int mag = (ag_absi((int)v) + AG_EMA_Q12_PER_Q8 / 2) / AG_EMA_Q12_PER_Q8;
    return v < 0 ? -mag : mag;
}

// 已建行：16 級 × AG_STAGE_ROWS 行（第 16 級鉗到面板底 ⇒ 構造上必然起晒場）。
static inline int ag_hi_of(int level) {
    if (level >= AG_LEVELS) return AG_SCREEN - 1;
    const int hi = level * AG_STAGE_ROWS - 1;
    return hi > AG_SCREEN - 1 ? AG_SCREEN - 1 : hi;
}

static inline AgState ag_state_of(int vx, int vy, int fam, int level) {
    AgState s; s.vx = vx; s.vy = vy; s.fam = fam; s.hi = ag_hi_of(level);
    return s;
}

static inline AgState ag_state_of_rec(const AgCredRec& r) {
    return ag_state_of((int)r.vx, (int)r.vy, (int)r.fam, (int)r.level);
}

// (|v|·m)>>8 還返符號：**奇函數**版。
//   ⚠ 唔准用直接 >>8：算術右移向下取整 ⇒ 負半邊多 1 格（同舊環 pitch −83..+82 案底同類），
//     而 HTML 兩條映射本身就係奇函數。
static inline int ag_mul_odd(int v, int m) {
    const int mag = (int)(((int32_t)ag_absi(v) * m) >> 8);
    return v < 0 ? -mag : mag;
}
// (|q8|·k_q8)>>16 還返符號（q8＝G 嘅 Q8，k_q8＝px/G 嘅 Q8）。
static inline int ag_mul_odd_q16(int q8, int k_q8) {
    const int mag = (int)(((int32_t)ag_absi(q8) * (int32_t)k_q8) >> 16);
    return q8 < 0 ? -mag : mag;
}

// 整數開根號（**逐幀一次**，唔落逐格路徑）。g² 上限 2·384² = 294,912 ⇒ bit 由 2^18 起手。
static int ag_isqrt_u32(uint32_t v) {
    uint32_t bit = 1u << 30;
    while (bit > v) bit >>= 2;
    uint32_t r = 0;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; }
        else { r >>= 1; }
        bit >>= 2;
    }
    s_stat_isqrt++;
    return (int)r;
}

// 五塊盤嘅圓心＋色表（由 AgState 派生，繪製／擦食同一份 ⇒ 對稱性構造上成立）。
struct AgField {
    int cx[AG_WELL_LAYERS];
    int cy[AG_WELL_LAYERS];
    const uint16_t* col;
};
static void ag_field_of(const AgState& s, AgField* f) {
    for (int i = 0; i < AG_WELL_LAYERS; i++) {
        f->cx[i] = AG_C + ag_mul_odd(s.vx, (int)s_par_q8[i]);
        f->cy[i] = AG_C + ag_mul_odd(s.vy, (int)s_par_q8[i]);
    }
    f->col = s_well[ag_clampi(s.fam, 0, 3)];
}

// 呢格應該嘅色：最內層優先（嵌套閘保證內盤必然喺外盤之內）。未建行一律 0。
static inline uint16_t ag_state_colour(const AgState& s, const AgField& f, int x, int y) {
    if (y > s.hi) return 0x0000;
    for (int i = AG_WELL_LAYERS - 1; i >= 0; i--) {
        const int dx = x - f.cx[i], dy = y - f.cy[i];
        if (dx * dx + dy * dy <= (int)s_r2[i]) return f.col[i];
    }
    return 0x0000;
}

// ----------------------------------------------------------------------------
// 面板模型（二狀態凭證嘅「讀」面）：本幀目標 ns ＋ 面板實際長咁樣（帯內 cur／帯外 prev）。
//   ⚠ 所有逐格判據一律經 ag_panel_colour() 攞「面板應該嘅色」，唔准喺任何一條路自己抄
//     「上幀形態」：中途結清咗一半嘅面板係**兩份形態拼出嚟**嘅，任何一份單獨都講唔啱晒。
// ----------------------------------------------------------------------------
struct AgPanel {
    AgState ns, cur, prev;
    AgField nf, fc, fp;
    int  clo, chi;      // cur 帶；clo > chi ⇒ 面板全場歸 prev
    bool stale;         // cur 帶仲屬**上一件**（本幀未接手）⇒ 带内每行都要重畫先可以宣稱
};

static void ag_panel_of(AgPanel* pn) {
    pn->ns = ag_state_of(s_vx_px, s_vy_px, s_fam, s_level);
    ag_field_of(pn->ns, &pn->nf);
    if (!s_prev.drawn) {
        pn->cur = s_ag_empty; pn->prev = s_ag_empty;
        pn->clo = AG_SCREEN;  pn->chi = -1;
        pn->stale = false;
    } else {
        pn->cur  = ag_state_of_rec(s_prev.cur);
        pn->prev = ag_state_of_rec(s_prev.prev);
        pn->clo  = (int)s_prev.clo;
        pn->chi  = (int)s_prev.chi;
        pn->stale = (s_prev.fid != s_frame_id && pn->chi >= pn->clo);
    }
    ag_field_of(pn->prev, &pn->fp);
    ag_field_of(pn->cur, &pn->fc);
}

static inline uint16_t ag_panel_colour(const AgPanel& pn, int x, int y) {
    if (y >= pn.clo && y <= pn.chi) return ag_state_colour(pn.cur, pn.fc, x, y);
    return ag_state_colour(pn.prev, pn.fp, x, y);
}

// 一格落筆（擁有權閘；見檔頭「寫入閘」）。
//   [紅線] `*px == 0 || *px == col_panel` 先寫：前者＝黑像素先寫（前景自保），
//   後者＝只郁自己講過話嘅色。col_panel 經 ag_panel_colour() 攞 ⇒ 半成品帶內嗰段
//   對嘅係 cur 形態、帶外對嘅係 prev 形態 ⇒ 拥有權判據同面板真相構造上同步。
//   ⚠ 呢條閘唔准放寬（例如「凡盤上係本場 20 色之一就准覆寫」）：見 AeroGyro.h §182。
static inline void ag_well_px(uint16_t* buf, int y_base, int y_first, int y_last,
                              int x, int y, const AgPanel& pn) {
    if ((uint32_t)x >= AG_SCREEN) return;                  // 一次比較食晒 x<0／x≥466
    if (y < y_first || y > y_last || (uint32_t)y >= AG_SCREEN) return;
    const uint16_t cn = ag_state_colour(pn.ns, pn.nf, x, y);
    const uint16_t cp = ag_panel_colour(pn, x, y);
    if (cn == cp) return;                                  // 冇变化 ⇒ 唔touch
    uint16_t* px = &buf[(size_t)(y - y_base) * AG_SCREEN + x];
    if (*px != 0x0000 && *px != cp) return;                // 前景墨 ⇒ 構造上覆蓋唔到
    *px = cn;                                              // cn==0 ⇒ 呢格就係「擦」
    s_stat_px++;
}

// 一行掃描線嘅圓盤半寬跟蹤器（**唔使開根號**：w 由上一行增量跟，逐行只整數加減）。
//   口徑必同 ag_state_colour 嘅填充判據 dx²+dy² ≤ r² 一字唔差 ⇒ 「呢行嘅區間」就係色帶本身。
struct AgScan { int cx, cy, r, w; };

static inline void ag_scan_init(AgScan* s, int cx, int cy, int r) {
    s->cx = cx; s->cy = cy; s->r = r; s->w = r;
}

// 回傳第 y 行半寬；<0 = 呢行冇呢隻盤。極點附近 |Δw| 可以一次好大，靠兩條 while 攤還
//   （每隻盤全程 w 單調段加埋 ≤ 4r ⇒ 攤還 O(r)，唔係 O(r²)）。
static inline int ag_scan_row(AgScan* s, int y) {
    const int dy = y - s->cy;
    if (dy > s->r || dy < -s->r) { s->w = -1; return -1; }
    const int t2 = dy * dy, r2 = s->r * s->r;
    int w = s->w < 0 ? 0 : s->w;
    while (t2 + (w + 1) * (w + 1) <= r2) w++;
    while (w > 0 && t2 + w * w > r2) w--;
    s->w = w;
    return w;
}

// 一段連續格逐格問（ag_well_px 自己有擁有權閘 ⇒ 過畫冇副作用）。
static inline void ag_well_seg(uint16_t* buf, int y_base, int y_first, int y_last,
                               int x0, int x1, int y, const AgPanel& pn) {
    for (int x = x0; x <= x1; x++)
        ag_well_px(buf, y_base, y_first, y_last, x, y, pn);
}

// 平移變更區：逐行取「舊盤區間 △ 新盤區間」⇒ 變更格**一次覆蓋晒**，全整數、冇開根號。
//   ⚠ 唔准退回「圓周界掃 1 px 線段」嗰套包絡：離線逐格核數（同枚舉、同 Bresenham 一份寫法）
//     證明了斜向位移（dx、dy 都非零）每幀構造上漏 13–21% 變更格；axis-aligned 先 0%。
//     漏低嘅格唔係「遲一幀補返」咁溫和——佢留低舊墨，之后每幀俾擁有權閘 refuse ⇒
//     殘影逐幀累積成 17 px 厚嘅外環（實測 host 閘⑤⑧ residue 10,509→22,863），
//     而③單幀色數峰值、⑩推送帶收唔埋晒全部係同一粒根。
//   成本：落筆格數＝變更格本身（≈ 2r·|Δ|／層），比舊包絡 4πr·|Δ| 更細；圓心冇郁 ⇒ 直接唔入。
static void ag_move_rows(uint16_t* buf, int y_base, int y_first, int y_last,
                         int cx0, int cy0, int cx1, int cy1, int r, const AgPanel& pn) {
    int lo = (cy0 < cy1 ? cy0 : cy1) - r;
    int hi = (cy0 > cy1 ? cy0 : cy1) + r;
    if (lo < y_first) lo = y_first;
    if (hi > y_last)  hi = y_last;
    if (lo < 0) lo = 0;
    if (hi > AG_SCREEN - 1) hi = AG_SCREEN - 1;
    AgScan s0, s1;
    ag_scan_init(&s0, cx0, cy0, r);
    ag_scan_init(&s1, cx1, cy1, r);
    for (int y = lo; y <= hi; y++) {
        const int w0 = ag_scan_row(&s0, y);
        const int w1 = ag_scan_row(&s1, y);
        if (w0 < 0) {                                  // 舊盤呢行冇到 ⇒ 新盤成段係新增
            if (w1 < 0) continue;                      // 兩邊都冇到 ⇒ 呢行冇嘅change
            ag_well_seg(buf, y_base, y_first, y_last, cx1 - w1, cx1 + w1, y, pn);
            continue;
        }
        if (w1 < 0) {                                  // 新盤冇到 ⇒ 舊盤成段就係要清嘅墨
            ag_well_seg(buf, y_base, y_first, y_last, cx0 - w0, cx0 + w0, y, pn);
            continue;
        }
        const int l0 = cx0 - w0, l1 = cx1 - w1;
        const int h0 = cx0 + w0, h1 = cx1 + w1;
        if (l0 != l1)                                  // 左端差集
            ag_well_seg(buf, y_base, y_first, y_last,
                        l0 < l1 ? l0 : l1, (l0 > l1 ? l0 : l1) - 1, y, pn);
        if (h0 != h1)                                  // 右端差集
            ag_well_seg(buf, y_base, y_first, y_last,
                        (h0 < h1 ? h0 : h1) + 1, h0 > h1 ? h0 : h1, y, pn);
    }
}

// 成行寬柵（分場建／拆、翻色全場重畫用）。
static void ag_raster_rows(uint16_t* buf, int y_base, int y_first, int y_last,
                           int row_lo, int row_hi, const AgPanel& pn) {
    if (row_lo < y_first) row_lo = y_first;
    if (row_hi > y_last)  row_hi = y_last;
    if (row_lo < 0) row_lo = 0;
    if (row_hi > AG_SCREEN - 1) row_hi = AG_SCREEN - 1;
    for (int y = row_lo; y <= row_hi; y++)
        for (int x = 0; x < AG_SCREEN; x++)
            ag_well_px(buf, y_base, y_first, y_last, x, y, pn);
}

// ----------------------------------------------------------------------------
// 一趟變更區落筆：目標 pn.ns vs 舊形態 ps。
//   變更區三條路，全部食同一個 ag_well_px（判據＝面板模型而唔係 ps）⇒ 擦／畫冇第二份判據：
//     ① 翻色（ps.fam != ns.fam）⇒ 全場重畫（一次性，成本見檔頭＋host 閘）；
//     ② 建/拆場（ps.hi != ns.hi）⇒ 只柵呢段行窗；
//     ③ 平移（ps.vxvy != ns.vxvy）⇒ 逐層「行內區間差集」（ag_move_rows）。
//   ⚠ ps 只用来**枚舉**邊啲格可能要郁；逐格「呢格依家係咩色」一律由 ag_panel_colour() 答。
//     呢個分工就係二狀態凭證收得住半成品帶嘅原因：同一個窗可以得ps = prev 跑一趟（帯外）、
//     再得 ps = cur 跑一趟（帯內），兩趟都唔會寫錯任何一格（cn == cp 構造上早退）。
// ----------------------------------------------------------------------------
static void ag_update_pair(uint16_t* buf, int y_base, int y_first, int y_last,
                           const AgState& ps, const AgField& pf, const AgPanel& pn) {
    const int hi_any = pn.ns.hi > ps.hi ? pn.ns.hi : ps.hi;
    if (hi_any < 0) return;                                // 兩邊都冇場 ⇒ 冇嘅touch

    if (ps.fam != pn.ns.fam) {
        ag_raster_rows(buf, y_base, y_first, y_last, 0, hi_any, pn);
    } else if (ps.hi != pn.ns.hi) {
        const int lo = (pn.ns.hi < ps.hi ? pn.ns.hi : ps.hi) + 1;
        ag_raster_rows(buf, y_base, y_first, y_last, lo, hi_any, pn);
    }
    if (ps.vx == pn.ns.vx && ps.vy == pn.ns.vy) return;
    for (int i = 0; i < AG_WELL_LAYERS; i++) {
        if (pf.cx[i] == pn.nf.cx[i] && pf.cy[i] == pn.nf.cy[i]) continue;
        ag_move_rows(buf, y_base, y_first, y_last, pf.cx[i], pf.cy[i],
                     pn.nf.cx[i], pn.nf.cy[i], AG_WELL_R_OUT - i * AG_WELL_R_STEP, pn);
    }
}

// 一幀全部落筆：帯外同 prev 比、帯內同 cur 比（cur 帶空 ⇒ 第二趟構造上唔會入）。
static void ag_update(uint16_t* buf, int y_base, int y_first, int y_last,
                      const AgPanel& pn) {
    ag_update_pair(buf, y_base, y_first, y_last, pn.prev, pn.fp, pn);
    if (pn.chi >= pn.clo)
        ag_update_pair(buf, y_base, y_first, y_last, pn.cur, pn.fc, pn);
}

// 變更區行範圍（推送帶＋凭證 y0/y1 嘅**唯一**來源；兩邊各寫各嘅 ±1 就構造上收唔到口）。
static void ag_band_of(const AgState& ns, const AgState& ps, int* lo, int* hi) {
    int a = AG_SCREEN, b = -1;
    const int hi_any = ns.hi > ps.hi ? ns.hi : ps.hi;
    if (hi_any < 0) { *lo = 0; *hi = -1; return; }
    if (ps.fam != ns.fam) {
        a = 0; b = hi_any;
    } else if (ps.hi != ns.hi) {
        const int l = (ns.hi < ps.hi ? ns.hi : ps.hi) + 1;
        if (l < a) a = l;
        if (hi_any > b) b = hi_any;
    }
    if (ps.vx != ns.vx || ps.vy != ns.vy) {
        AgField nf, pf;
        ag_field_of(ns, &nf);
        ag_field_of(ps, &pf);
        for (int i = 0; i < AG_WELL_LAYERS; i++) {
            const int dx = nf.cx[i] - pf.cx[i], dy = nf.cy[i] - pf.cy[i];
            if (dx == 0 && dy == 0) continue;
            const int r = AG_WELL_R_OUT - i * AG_WELL_R_STEP;
            const int cy0 = pf.cy[i] < nf.cy[i] ? pf.cy[i] : nf.cy[i];
            const int cy1 = pf.cy[i] > nf.cy[i] ? pf.cy[i] : nf.cy[i];
            const int l = cy0 - r - 1, h = cy1 + r + 1;
            if (l < a) a = l;
            if (h > b) b = h;
        }
    }
    if (b < a) { *lo = 0; *hi = -1; return; }
    if (b > hi_any) b = hi_any;                            // 未建行永遠唔使推
    *lo = ag_clampi(a, 0, AG_SCREEN - 1);
    *hi = ag_clampi(b, 0, AG_SCREEN - 1);
}

// ----------------------------------------------------------------------------
// 本幀待處理嘅行帶：present 嘅推送帶、ag_paint_slice 嘅結清測試食**同一份**真相。
//   三條聯集，一律經 ag_band_of 計，任何一條縮水就係「郁咗冇推」（host 閘④）：
//     ① 帯外（面板歸 prev 嗰段）：diff(ns, prev)；
//     ② 帯內（面板歸 cur 嗰段）：diff(ns, cur) ∩ cur 帶；
//     ③ 上一件留低、本幀未接手嘅半成品帶本身 ⇒ 本幀一定要重畫佢先可以宣稱。
//   ⚠ §182 舊帳：呢度唔准無條件聯集「上幀宣稱過嘅帶」——已結清嘅帶永遠縮唔返 ⇒
//     帶構造上永不變空 ⇒ 每幀恆推（舊版 host ⑩ 實測 60/60、pushes 1192／3278 幀）。
//     ③ 只喺帶**真係未結清**（fid 唔係本幀）先加入；同幀已接手 ⇒ 差集照住收口。
// ----------------------------------------------------------------------------
static void ag_change_set(const AgPanel& pn, int* lo, int* hi) {
    int a = AG_SCREEN, b = -1;
    int l, h;
    ag_band_of(pn.ns, pn.prev, &l, &h);
    if (h >= l) { if (l < a) a = l; if (h > b) b = h; }
    if (pn.chi >= pn.clo) {
        ag_band_of(pn.ns, pn.cur, &l, &h);
        if (h >= l) {
            if (l < pn.clo) l = pn.clo;                    // 帯內先算 cur 嗰層
            if (h > pn.chi) h = pn.chi;
            if (h >= l) { if (l < a) a = l; if (h > b) b = h; }
        }
        if (pn.stale) { if (pn.clo < a) a = pn.clo; if (pn.chi > b) b = pn.chi; }
    }
    if (b < a) { *lo = 0; *hi = -1; return; }
    *lo = ag_clampi(a, 0, AG_SCREEN - 1);
    *hi = ag_clampi(b, 0, AG_SCREEN - 1);
}

static bool ag_pending_band(int* y0o, int* y1o) {
    AgPanel pn;
    ag_panel_of(&pn);
    int a, b;
    ag_change_set(pn, &a, &b);
    if (b < a) { s_band_rows = 0; return false; }          // 靜止幀 ⇒ 構造上零推送
    *y0o = a; *y1o = b;
    s_band_rows = b - a + 1;
    return true;
}

// ----------------------------------------------------------------------------
// init / attach
// ----------------------------------------------------------------------------
void AeroGyro::init() {
    s_g_lon_q12 = 0; s_g_lat_q12 = 0;
    s_fb_lon = 0; s_fb_lat = 0;
    s_eff_lon_q8 = 0; s_eff_lat_q8 = 0;
    s_level = 0;
    s_fade_acc = 0; s_fade_acc_off = 0;     // 累積器必清（唔清就係非確定性）
    s_last_now_ms = 0; s_last_push_ms = 0; s_frame_id = 1;
    s_vx_px = 0; s_vy_px = 0; s_fam = 0;
    s_band_rows = 0; s_stat_px = 0; s_stat_isqrt = 0;
    s_prev = AgCred{};                     // drawn=0 ⇒ 開機冇痕要擦
    s_prev.clo = (int16_t)AG_SCREEN;       // 帶＝空（lo > hi 嘅空集表示法，同 ag_band_of 一致）
    s_prev.chi = -1;
}

void AeroGyro::attach(const Port* p) { s_port = p; }

// ----------------------------------------------------------------------------
// §159 推算兜底餵口（見 .h 嗰段：一次取大仲裁，唔准相加／平均）。
// ----------------------------------------------------------------------------
void AeroGyro::set_g_fallback(int8_t fb_lon_tic, int8_t fb_lat_tic) {
    s_fb_lon = fb_lon_tic;
    s_fb_lat = fb_lat_tic;
}

// ----------------------------------------------------------------------------
// 每幀：dt → G EMA → 徑向增益 → 基準位移／調色盤。呢度只推幾何、唔碰 framebuffer。
// ----------------------------------------------------------------------------
void AeroGyro::updateTelemetry(uint8_t gear, uint32_t now_ms,
                               int8_t accel_lon, int8_t accel_lat) {
    uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
    s_last_now_ms = now_ms;
    s_frame_id++;
    dt = (uint32_t)ag_clampi((int)dt, 8, 250);   // 幀距鉗位（同 §106 環／CS 口徑）

    // —— 建場/拆場（非 D ⇒ 只郁 level）——
    const bool want_on = (gear == 'D');
    if (want_on) {
        if (s_level < AG_LEVELS) {
            s_fade_acc += dt;
            while (s_fade_acc >= 1000u / AG_FADE_STEP_PER_S && s_level < AG_LEVELS) {
                s_fade_acc -= 1000u / AG_FADE_STEP_PER_S;
                s_level++;
            }
        }
    } else if (s_level > 0) {
        s_fade_acc_off += dt;
        while (s_fade_acc_off >= 1000u / AG_FADE_STEP_PER_S && s_level > 0) {
            s_fade_acc_off -= 1000u / AG_FADE_STEP_PER_S;
            s_level--;
        }
        if (s_level == 0) {                       // 完全退場：釋放跟隨器
            s_g_lon_q12 = 0; s_g_lat_q12 = 0;
            s_eff_lon_q8 = 0; s_eff_lat_q8 = 0;
            s_vx_px = 0; s_vy_px = 0; s_fam = 0;
        }
    }
    if (s_level == 0) return;                     // 退場中照推多一次把殘影清清（present 嗰邊計）

    // —— §149＋§159：G 來源＝「raw76 真值優先＋推算兜底」，仲裁只准一條式 ——
    const int32_t raw_lon_q8 = ag_clampi(((int32_t)accel_lon * AG_ACCEL_NUM_Q8) / AG_ACCEL_DEN,
                                          -AG_G_CEIL_Q8, AG_G_CEIL_Q8);
    const int32_t raw_lat_q8 = ag_clampi(((int32_t)accel_lat * AG_ACCEL_NUM_Q8) / AG_ACCEL_DEN,
                                          -AG_G_CEIL_Q8, AG_G_CEIL_Q8);
    const int32_t fb_lon_q8  = ag_clampi(((int32_t)s_fb_lon * AG_ACCEL_NUM_Q8) / AG_ACCEL_DEN,
                                          -AG_G_CEIL_Q8, AG_G_CEIL_Q8);
    const int32_t fb_lat_q8  = ag_clampi(((int32_t)s_fb_lat * AG_ACCEL_NUM_Q8) / AG_ACCEL_DEN,
                                          -AG_G_CEIL_Q8, AG_G_CEIL_Q8);
    const int32_t al_r = ag_absi((int)raw_lon_q8), al_f = ag_absi((int)fb_lon_q8);
    const int32_t aa_r = ag_absi((int)raw_lat_q8), aa_f = ag_absi((int)fb_lat_q8);
    s_eff_lon_q8 = (al_r >= AG_FB_MIN_Q8 || al_f <= al_r) ? raw_lon_q8 : fb_lon_q8;
    s_eff_lat_q8 = (aa_r >= AG_FB_MIN_Q8 || aa_f <= aa_r) ? raw_lat_q8 : fb_lat_q8;
    const int32_t lon_target_q8 = s_eff_lon_q8;
    const int32_t lat_target_q8 = s_eff_lat_q8;

    // —— 一階整數 EMA（α_q8 = 256·dt/(dt+τ)）＋微步補償；狀態 Q12（§182）——
    //   ⚠ 微步補償照留：Q12 下佢嘅職責由「頂住截斷死區」縮做「鉗到 exact 終點」
    //     （|Δ| ≤ 3 先触发），唔准當多餘刪咗——刪咗就永遠收唔返 target 嗰格，
    //     而 `vx/vy` 嘅 ± 對稱判詞就靠 exact。
    {
        const int32_t lon_target_q12 = lon_target_q8 * AG_EMA_Q12_PER_Q8;
        const int32_t lat_target_q12 = lat_target_q8 * AG_EMA_Q12_PER_Q8;
        const int32_t a_lon = (256 * (int32_t)dt) / ((int32_t)dt + AG_TAU_LON_MS);
        int32_t step = ((lon_target_q12 - s_g_lon_q12) * a_lon) >> 8;
        if (step == 0 && lon_target_q12 != s_g_lon_q12) step = (lon_target_q12 > s_g_lon_q12) ? 1 : -1;
        s_g_lon_q12 += step;
        const int32_t a_lat = (256 * (int32_t)dt) / ((int32_t)dt + AG_TAU_LAT_MS);
        step = ((lat_target_q12 - s_g_lat_q12) * a_lat) >> 8;
        if (step == 0 && lat_target_q12 != s_g_lat_q12) step = (lat_target_q12 > s_g_lat_q12) ? 1 : -1;
        s_g_lat_q12 += step;
    }
    //   下游全部照返 Q8 口徑（見檔頭「口徑帳」）：調色盤／顯示鉗／gMag 一劑都唔准改刻度。
    const int g_lon_q8 = ag_q12_to_q8(s_g_lon_q12);
    const int g_lat_q8 = ag_q12_to_q8(s_g_lat_q12);

    // —— 徑向增益（兩段式，用家拍板）：S 只食 gMag ⇒ 對角 G 唔准超位移（破嵌套）——
    const int lon_disp = ag_clampi(g_lon_q8, -AG_DISP_CEIL_Q8, AG_DISP_CEIL_Q8);
    const int lat_disp = ag_clampi(g_lat_q8, -AG_DISP_CEIL_Q8, AG_DISP_CEIL_Q8);
    const uint32_t g2_disp = (uint32_t)lon_disp * (uint32_t)lon_disp +
                             (uint32_t)lat_disp * (uint32_t)lat_disp;      // Q16
    const int g_q8 = ag_isqrt_u32(g2_disp);                                 // Q8 G，逐幀一次
    int s_q8 = (g_q8 <= AG_GAIN_SEAM_Q8) ? (AG_GAIN_LO_PX_PER_G * g_q8)
                                         : (AG_GAIN_HI_PX_PER_G * g_q8 + AG_GAIN_HI_BIAS_Q8);
    const int s_cap_q8 = AG_WELL_SHIFT_CAP_PX * 256;                        // 嵌套閘
    if (s_q8 > s_cap_q8) s_q8 = s_cap_q8;
    //   K = S/gMag（px per G，Q8）。g_q8==0 ⇒ S_q8==0 ⇒ 位移 0（唔准除零）。
    const int k_q8 = (g_q8 > 0) ? (int)(((int64_t)s_q8 * 256) / g_q8) : 0;
    s_vy_px = ag_mul_odd_q16(lon_disp, k_q8);                // HTML ly = cy + gY·…·par
    s_vx_px = -AG_LAT_SIGN * ag_mul_odd_q16(lat_disp, k_q8); // HTML lx = cx − gX·…·par

    // —— 調色盤（HTML getTonalPalette 四格 auto；次序照 HTML：回收綠最前）——
    //   翻色係**全場五格一齊換**⇒ 唯一有跳位嘅地方 ⇒ 0.88/0.92 遲滞食上一幀嘅 s_fam。
    const int32_t g2 = (int32_t)g_lon_q8 * g_lon_q8 + (int32_t)g_lat_q8 * g_lat_q8;  // Q16（未鉗顯示）
    const int32_t gold_gate = (s_fam == 3) ? AG_G2_GOLD_OFF_Q16 : AG_G2_GOLD_ON_Q16;
    if (g_lon_q8 <= AG_REGEN_Q8)      s_fam = 1;   // 回收 ⇒ 綠
    else if (g2 > gold_gate)          s_fam = 3;   // 高 G ⇒ 紅金
    else if (g_lon_q8 >= AG_THRUST_Q8) s_fam = 2;  // 重電 ⇒ 紫
    else                                s_fam = 0;   // 其餘 ⇒ 青
}

// ----------------------------------------------------------------------------
// 帳：兩條宣稱，一律只描述「面板而家長咁樣」，唔准混入取證數字。
//   · ag_cred_paint：本刀結清咗 [lo..hi]（帯內歸 cur 形態）⇒ 帶擴展做 [clo..hi] 聯集。
//     呼叫前 ag_paint_slice 已證「新行同舊帶相鄰／重疊」或「舊帶本刀全接手」⇒ 聯集仍然
//     係**一條連續帶**（模型只有一條帶；留低空洞就係「宣稱有、面板冇」＝假凭證）。
//   · ag_cred_settle：差集食晒 ⇒ cur 升做 prev（成件形態先可以宣稱全場）、帶清返空。
// ----------------------------------------------------------------------------
static void ag_cred_paint(int lo, int hi) {
    s_prev.fid = s_frame_id;
    s_prev.cur.vx = (int16_t)s_vx_px; s_prev.cur.vy = (int16_t)s_vy_px;
    s_prev.cur.level = (uint8_t)s_level; s_prev.cur.fam = (uint8_t)s_fam;
    if (s_prev.chi < s_prev.clo) {                       // 冇帶 ⇒ 新帶就係呢一段
        s_prev.clo = (int16_t)lo; s_prev.chi = (int16_t)hi;
    } else {
        if (lo < s_prev.clo) s_prev.clo = (int16_t)lo;
        if (hi > s_prev.chi) s_prev.chi = (int16_t)hi;
    }
    s_prev.drawn = 1;
}

static void ag_cred_settle(void) {
    if (s_level == 0) {                    // 完全退場：面板冇我嘅墨 ⇒ 帳一齊清（pendingDrawn 靠呢條）
        s_prev = AgCred{};
        s_prev.clo = (int16_t)AG_SCREEN;
        s_prev.chi = -1;
        return;
    }
    s_prev.fid = s_frame_id;
    s_prev.prev.vx = (int16_t)s_vx_px; s_prev.prev.vy = (int16_t)s_vy_px;
    s_prev.prev.level = (uint8_t)s_level; s_prev.prev.fam = (uint8_t)s_fam;
    s_prev.clo = (int16_t)AG_SCREEN;       // 帶＝空 ⇒ 面板全場歸 prev
    s_prev.chi = -1;
    s_prev.drawn = 1;
}

// ----------------------------------------------------------------------------
// 一筆 slice 嘅結清＋落筆（渐进式，§182 二批）。
//   判據只有一條：**宣稱嘅行帶必鬚等于面板已經等於 ns 嗰段**。
//     · 窗食唔到「上一件留低嘅半成品帶」⇒ 一格都唔郁（帶要整套接手先可以改綁本幀形態）；
//     · 窗同本幀差集冇交集 ⇒ 一樣唔郁、唔宣稱（郁咗先宣稱＝假凭證）；
//     · 新行同舊帶唔相鄰 ⇒ 延後（模型得一條帶；板上由 present() 每幀補一次全帶收口）。
//   ⚠ 呢度唔准再落「半途窗只准擦黑唔准畫新」嗰條規則：舊寫法靠佢收「凭證講大話」嘅紅，
//     但同一條規則令細 slice 構造上永遠畫唔到嘢（host ⑤⑨ 實測 peak=0）。而家凭證本身
//     就係兩段形態 ⇒ 擦／畫一律食 ag_panel_colour()，唔使第二種窗（erase_only 已死）。
// ----------------------------------------------------------------------------
static void ag_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    AgPanel pn;
    ag_panel_of(&pn);
    //   兩把尺，唔准混做一把：
    //     · b_lo..b_hi ＝「帯外」（vs prev）嘅差集 ⇒ **結清測試**用佢：新帶食到晒呢一段，
    //       就係面板逐格等於 ns ⇒ 可以升做全場宣稱。用推送帶做呢條測試永遠食唔到
    //       （推送帶包含未接手嘅半成品帶本身 ⇒ 越畫越闊 ⇒ 細 slice 路構造上結唔到清，
    //         host ⑤⑨ 第一次實測就係咁：peak 卡在 2,577、環帶 1/5）。
    //     · c_lo..c_hi ＝推送帶（含 ③ 未接手嘅帶）⇒ 本刀窗口用佢。
    int b_lo, b_hi;
    ag_band_of(pn.ns, pn.prev, &b_lo, &b_hi);
    int c_lo, c_hi;
    ag_change_set(pn, &c_lo, &c_hi);
    if (c_hi < c_lo) { ag_cred_settle(); return; }       // 面板已經＝本幀 ⇒ 只追帳、零食筆
    //   半成品帶屬上一件（stale）⇒ 本刀必鬚食晒成條帶先准接手：ag_update 會把帯內每一行
    //   對住 cur 重畫（唔使就 cn==cp 早退），成條帶先可以改綁本幀形態。食唔晒 ⇒ 延後。
    if (pn.stale && (y_first > pn.clo || y_last < pn.chi)) return;
    const int lo = y_first > c_lo ? y_first : c_lo;
    const int hi = y_last  < c_hi ? y_last  : c_hi;
    if (hi < lo) return;                                 // 窗同差集冇交集 ⇒ 唔郁、唔宣稱
    if (!pn.stale && pn.chi >= pn.clo && (lo > pn.chi + 1 || hi < pn.clo - 1)) return;
    ag_update(buf, y_base, y_first, y_last, pn);
    int nclo = lo, nchi = hi;
    if (pn.chi >= pn.clo) {
        if (pn.clo < nclo) nclo = pn.clo;
        if (pn.chi > nchi) nchi = pn.chi;
    }
    if (b_hi >= b_lo && (nclo > b_lo || nchi < b_hi)) { ag_cred_paint(lo, hi); return; }
    ag_cred_settle();                                    // 帯外差集食晒 ⇒ 成件結清
}

// 推送帶聯集：「待擦 ∪ 待畫 ∪ 未接手嘅半成品帶」，一律食 ag_change_set（唯一真相）。
static bool ag_active_band(int* y0o, int* y1o) {
    int a, b;
    if (!ag_pending_band(&a, &b)) { *y0o = 0; *y1o = -1; return false; }
    *y0o = a; *y1o = b;
    return true;
}

void AeroGyro::composite(uint16_t* buf, int y_first, int y_last) {
    if (y_first < 0) y_first = 0;
    if (y_last > AG_SCREEN - 1) y_last = AG_SCREEN - 1;
    if (y_first > y_last) return;
    ag_paint_slice(buf, y_first, y_first, y_last);
}

bool AeroGyro::present(uint32_t now_ms) {
    if (s_port == nullptr || s_port->fb == nullptr || s_port->push_rect == nullptr)
        return false;
    int ry0, ry1;
    if (!ag_active_band(&ry0, &ry1)) return false;    // 靜止幀 ⇒ 唔碰面板（旧版係每幀恆推）
    if (s_last_push_ms != 0 && (uint32_t)(now_ms - s_last_push_ms) < AG_PUSH_MIN_MS)
        return false;
    const int y0 = ag_clampi(ry0, 0, AG_SCREEN - 1);
    const int y1 = ag_clampi(ry1, 0, AG_SCREEN - 1);
    uint16_t* fb = s_port->fb();
    if (fb == nullptr) return false;
    ag_paint_slice(fb, 0, y0, y1);
    // DCache 寫回由呼叫端照 §106c 處理（本檔唔抄第二份 cache 口徑）
    s_port->push_rect(0, y0, AG_SCREEN - 1, y1);      // X 恆全寬（§106g 紅線）
    s_last_push_ms = now_ms;
    return true;
}

// ----------------------------------------------------------------------------
// INTEGRATION（接線口徑照 BG／CF，呢段只留判詞）：
//   · main.cpp：static AeroGyro::Port s_ag_port = { hudRingFb, hudRingPushRect };
//     init()／attach() 各一次＋flush 三掛鉤 composite()；
//   · NaviUI.cpp：D 檔段＝本檔唯一 set_g_fallback → updateTelemetry → present 呼叫點，
//     唔准第二處；仲裁寫死喺本檔，呼叫端唔准判邊個贏、亦唔准自己 EMA（EMA 做兩次＝τ 翻倍）。
// 取證判詞（上板先收口，HUD_DEBUG_UI 嗰行 [AG]）：
//   [AG] lon= lat= lvl= act= rl= rr= el= er= vx= vy= fam= rows= px=
//     · rl=/rr=（總線 raw tic）同 el=/er=（仲裁**之後**嘅目標）一齊睇 ⇒ 呢一幀係咪兜底頂上去；
//     · vy= 必須跟 **el=**（縱向）連續爬、vx= 必須跟 **er=**（橫向）連續爬，兩者交叉
//       （加速郁到 vx／彎道郁到 vy）就係接錯線，唔係調參問題；
//     · |v| = S(gMag) ⇒ 兩粒合成落去唔准超過 103 px（嵌套閘），lvl=16 時 rows= 先至係動態賬；
//     · fam= 0=青 1=綠（回收）2=紫（重電）3=紅金，翻檔閘 −0.30／+0.55／0.92 G（0.88 退）；
//     · rows= ×0.06 ms（§131）＝推送賬（靜止幀構造上 0 行，旧版姿態環恆 413 行）；
//     · px=/s ÷ 幀率＝每幀落筆格數；isq=/s 必須 ≤ 幀率（鐵律 2 守門）。
//   未收口（只能上板答）：AG_LAT_SIGN 符號、兩段交接點 0.25 G、翻色一次性全場重畫嘅代價。
// ----------------------------------------------------------------------------

int  AeroGyro::gLonQ8()       { return ag_q12_to_q8(s_g_lon_q12); }
int  AeroGyro::gLatQ8()       { return ag_q12_to_q8(s_g_lat_q12); }
int  AeroGyro::effLonQ8()     { return (int)s_eff_lon_q8; }
int  AeroGyro::effLatQ8()     { return (int)s_eff_lat_q8; }
int  AeroGyro::level()        { return s_level; }
bool AeroGyro::isActive()     { return s_level > 0; }
int  AeroGyro::shiftX()       { return s_vx_px; }
int  AeroGyro::shiftY()       { return s_vy_px; }
int  AeroGyro::family()       { return s_fam; }
int  AeroGyro::builtHi()      { return ag_hi_of(s_level); }
int  AeroGyro::lastBandRows() { return s_band_rows; }
uint32_t AeroGyro::drainPixelStat() {
    const uint32_t v = s_stat_px;
    s_stat_px = 0;
    return v;
}
uint32_t AeroGyro::drainIsqrtCalls() {
    const uint32_t v = s_stat_isqrt;
    s_stat_isqrt = 0;
    return v;
}
// 「未結清」＝面板上仲有一段係**半成品模型**（cur 帶非空 ⇒ 面板靠兩份形態先講得啱）。
//   成件結清之後帶清返空 ⇒ 簿記必 0；唔准把「画過但畫完咗」報成留渣（host 閘⑤ 食呢條收口）。
int  AeroGyro::pendingDrawn() {
    return (s_prev.drawn && s_prev.chi >= s_prev.clo) ? 1 : 0;
}
// DRAM 帳：四張調色盤（40 B）＋視差／半徑兩張幾何表＋指針表＋二狀態凭證（24 B）＋狀態。
//   ⚠ 本檔零食弦表（幾何全係乘法＋平方比較）⇒ HudSincos 嗰 2 KB 喺本 env 構造上唔入帳。
int  AeroGyro::poolBytes() {
    return (int)(sizeof(s_well_cyber) + sizeof(s_well_matrix) +
                 sizeof(s_well_synth) + sizeof(s_well_arasaka) +
                 sizeof(s_well) + sizeof(s_par_q8) + sizeof(s_r2) + sizeof(s_prev) +
                 sizeof(s_g_lon_q12) + sizeof(s_g_lat_q12) + sizeof(s_vx_px) +
                 sizeof(s_vy_px) + sizeof(s_level) + sizeof(s_fam) +
                 sizeof(s_last_now_ms) + sizeof(s_last_push_ms) + sizeof(s_frame_id) +
                 sizeof(s_band_rows) + sizeof(s_stat_px) + sizeof(s_stat_isqrt) +
                 sizeof(s_fade_acc) + sizeof(s_fade_acc_off) +
                 sizeof(s_fb_lon) + sizeof(s_fb_lat) +
                 sizeof(s_eff_lon_q8) + sizeof(s_eff_lat_q8));
}

#endif  // HUD_AERO_GYRO
