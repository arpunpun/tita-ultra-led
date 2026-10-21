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
// 上一幀憑證（DRAM 靜態，鐵律 5）。
//   成幀形態係 f(vx, vy, fam, level) 四粒繪製輸入嘅純函數 ⇒ 擦／畫唔使第二份狀態：
//   「擦」＝用 ps（凭證）同 ns（本幀）兩份幾何一齊問「呢格應該變做咩」。
//   ⚠ 紀律照守：擦除嗰幀唔准讀任何會郁嘅全域（`s_vx_px／s_vy_px／s_fam／s_level`
//     全部係「本幀」值，跨幀用就係留渣）。
// ----------------------------------------------------------------------------
struct AgCred {
    uint32_t fid;           // 所屬 s_frame_id（同幀多區 composite 唔准重複擦）
    int16_t  y0, y1;        // 本幀觸及嘅行範圍（同推送帶同一份真相）
    int16_t  vx, vy;        // 基準位移向量 px（par=1；各層圓心由佢派生）
    uint8_t  level;         // 建場級 ⇒ 已建行 hi = f(level)
    uint8_t  fam;           // 0=青 1=綠 2=紫 3=紅金（=表號）
    uint8_t  drawn;         // 1＝面板上有未結清嘅場（要更新）
    uint8_t  pad;
};
static DRAM_ATTR AgCred s_prev;
static_assert(sizeof(AgCred) == 16, "DRAM 帳：憑證 16 B（同舊姿態環同形，粒子池 1.46 KB 已死）");

// —— 遙測/形態狀態 ——
static int32_t  s_g_lon_q8 = 0;
static int32_t  s_g_lat_q8 = 0;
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

// 一格落筆（擁有權閘；見檔頭「寫入閘」）。
//   [紅線] `*px == 0 || *px == col_prev` 先寫：前者＝黑像素先寫（前景自保），
//   後者＝只郁自己講過話嘅色。兩條合埋先收得住「分幀建場」中途被切斷嘅形態
//   （中途擦黑嘅格要可以再畫返，否則永遠留洞）。
static inline void ag_well_px(uint16_t* buf, int y_base, int y_first, int y_last,
                              int x, int y, const AgState& ns, const AgField& nf,
                              const AgState& ps, const AgField& pf, bool erase_only) {
    if ((uint32_t)x >= AG_SCREEN) return;                  // 一次比較食晒 x<0／x≥466
    if (y < y_first || y > y_last || (uint32_t)y >= AG_SCREEN) return;
    const uint16_t cn = ag_state_colour(ns, nf, x, y);
    const uint16_t cp = ag_state_colour(ps, pf, x, y);
    if (cn == cp) return;                                  // 冇变化 ⇒ 唔touch
    //   [半途窗] 新狀態呢度都有色 ⇒ 留低嘅墨本身就係正確格，唔准擦（擦咗就係一幀黑-hole，
    //   要等返 present 先補到）；半途窗因此只清「新狀態構造上唔要色」嗰啲格。
    if (erase_only && cn != 0) return;
    uint16_t* px = &buf[(size_t)(y - y_base) * AG_SCREEN + x];
    if (*px != 0x0000 && *px != cp) return;                // 前景墨 ⇒ 構造上覆蓋唔到
    *px = cn;                                              // cn==0 ⇒ 呢格就係「擦」
    s_stat_px++;
}

// 一條一般斜線（Bresenham，全象限，w=1）：圓周界掃描用（掃過嘅線段＝位移包絡）。
static void ag_line_px(uint16_t* buf, int y_base, int y_first, int y_last,
                       int x0, int y0, int x1, int y1,
                       const AgState& ns, const AgField& nf,
                       const AgState& ps, const AgField& pf, bool erase_only) {
    int dx = ag_absi(x1 - x0), dy = ag_absi(y1 - y0);
    const int sx = (x0 < x1) ? 1 : -1, sy = (y0 < y1) ? 1 : -1;
    int err = dx - dy;
    for (;;) {
        ag_well_px(buf, y_base, y_first, y_last, x0, y0, ns, nf, ps, pf, erase_only);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

// 中點圓逐格生成嘅周界，前向半邊掃線段（判據 (p−c)·Δ 同向 ⇒ 全整數、冇除法）。
//   forward=+1：食舊圓周界、掃 p→p+Δ ⇒ 包絡 new\old
//   forward=−1：食新圓周界、掃 p→p−Δ ⇒ 包絡 old\new
static void ag_sweep_px(uint16_t* buf, int y_base, int y_first, int y_last,
                        int cx, int cy, int r, int dx, int dy, int forward,
                        const AgState& ns, const AgField& nf,
                        const AgState& ps, const AgField& pf, bool erase_only) {
    const int sx = forward > 0 ? dx : -dx;
    const int sy = forward > 0 ? dy : -dy;
    if (sx == 0 && sy == 0) return;
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        // 八個對稱點一齊判前向（向量＝(±x, ±y)，圓心為原点）
        const int pts[8][2] = {
            {  x,  y }, { -x,  y }, {  x, -y }, { -x, -y },
            {  y,  x }, { -y,  x }, {  y, -x }, { -y, -x }
        };
        for (int k = 0; k < 8; k++) {
            const int nx = pts[k][0], ny = pts[k][1];
            if (nx * dx + ny * dy <= 0) continue;          // 唔係前向半邊
            const int px = cx + nx, py = cy + ny;
            ag_line_px(buf, y_base, y_first, y_last, px, py, px + sx, py + sy,
                       ns, nf, ps, pf, erase_only);
        }
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

// 成行寬柵（分場建／拆、翻色全場重畫用）。
static void ag_raster_rows(uint16_t* buf, int y_base, int y_first, int y_last,
                           int row_lo, int row_hi,
                           const AgState& ns, const AgField& nf,
                           const AgState& ps, const AgField& pf, bool erase_only) {
    if (row_lo < y_first) row_lo = y_first;
    if (row_hi > y_last)  row_hi = y_last;
    if (row_lo < 0) row_lo = 0;
    if (row_hi > AG_SCREEN - 1) row_hi = AG_SCREEN - 1;
    for (int y = row_lo; y <= row_hi; y++)
        for (int x = 0; x < AG_SCREEN; x++)
            ag_well_px(buf, y_base, y_first, y_last, x, y, ns, nf, ps, pf, erase_only);
}

// ----------------------------------------------------------------------------
// 一幀嘅全部落筆：ns（本幀）vs ps（凭證復原）。
//   變更區三條路，全部食同一個 ag_well_px ⇒ 擦／畫冇第二份判據：
//     ① 翻色（ps.fam != ns.fam）⇒ 全場重畫（一次性，成本見檔頭＋host 閘）；
//     ② 建/拆場（ps.hi != ns.hi）⇒ 只柵呢段行窗；
//     ③ 平移（ps.vxvy != ns.vxvy）⇒ 逐層圓周界掃描。
// ----------------------------------------------------------------------------
static void ag_update(uint16_t* buf, int y_base, int y_first, int y_last,
                      const AgState& ns, const AgState& ps, bool erase_only) {
    AgField nf, pf;
    ag_field_of(ns, &nf);
    ag_field_of(ps, &pf);
    const int hi_any = ns.hi > ps.hi ? ns.hi : ps.hi;
    if (hi_any < 0) return;                                // 兩邊都冇場 ⇒ 冇嘅touch

    if (ps.fam != ns.fam) {
        ag_raster_rows(buf, y_base, y_first, y_last, 0, hi_any, ns, nf, ps, pf, erase_only);
    } else if (ps.hi != ns.hi) {
        const int lo = (ns.hi < ps.hi ? ns.hi : ps.hi) + 1;
        ag_raster_rows(buf, y_base, y_first, y_last, lo, hi_any, ns, nf, ps, pf, erase_only);
    }
    if (ps.vx == ns.vx && ps.vy == ns.vy) return;
    for (int i = 0; i < AG_WELL_LAYERS; i++) {
        const int dx = nf.cx[i] - pf.cx[i];
        const int dy = nf.cy[i] - pf.cy[i];
        if (dx == 0 && dy == 0) continue;
        const int r = AG_WELL_R_OUT - i * AG_WELL_R_STEP;
        ag_sweep_px(buf, y_base, y_first, y_last, pf.cx[i], pf.cy[i], r, dx, dy, +1,
                    ns, nf, ps, pf, erase_only);
        ag_sweep_px(buf, y_base, y_first, y_last, nf.cx[i], nf.cy[i], r, dx, dy, -1,
                    ns, nf, ps, pf, erase_only);
    }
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

static AgState ag_state_from_cred(const AgCred& c) {
    return ag_state_of((int)c.vx, (int)c.vy, (int)c.fam, (int)c.level);
}

// ----------------------------------------------------------------------------
// 本幀待處理嘅行帶（「待結清嘅上幀痕跡 ∪ 本幀變更區」同一條聯集，present/composite 食同一份）。
// ----------------------------------------------------------------------------
static bool ag_pending_band(int* y0o, int* y1o) {
    // 本幀已經有路徑落過筆（present 或 composite 邊格）⇒ 面板對住 ns ⇒ 零待處理。
    const bool fresh = (s_prev.drawn && s_prev.fid == s_frame_id);
    if (fresh) { *y0o = 0; *y1o = -1; s_band_rows = 0; return false; }
    const AgState ns = ag_state_of(s_vx_px, s_vy_px, s_fam, s_level);
    const AgState ps = s_prev.drawn ? ag_state_from_cred(s_prev) : s_ag_empty;
    int a, b;
    ag_band_of(ns, ps, &a, &b);
    if (s_prev.drawn) {        // 上幀記低嘅帶要一齊推（半途切斷嘅形態就靠呢度收口）
        if (s_prev.y0 < a) a = s_prev.y0;
        if (s_prev.y1 > b) b = s_prev.y1;
    }
    if (b < a) { s_band_rows = 0; return false; }          // 靜止幀 ⇒ 構造上零推送
    *y0o = a; *y1o = b;
    s_band_rows = b - a + 1;
    return true;
}

// ----------------------------------------------------------------------------
// init / attach
// ----------------------------------------------------------------------------
void AeroGyro::init() {
    s_g_lon_q8 = 0; s_g_lat_q8 = 0;
    s_fb_lon = 0; s_fb_lat = 0;
    s_eff_lon_q8 = 0; s_eff_lat_q8 = 0;
    s_level = 0;
    s_fade_acc = 0; s_fade_acc_off = 0;     // 累積器必清（唔清就係非確定性）
    s_last_now_ms = 0; s_last_push_ms = 0; s_frame_id = 1;
    s_vx_px = 0; s_vy_px = 0; s_fam = 0;
    s_band_rows = 0; s_stat_px = 0; s_stat_isqrt = 0;
    s_prev = AgCred{0, 0, 0, 0, 0, 0, 0, 0, 0};   // drawn=0 ⇒ 開機冇痕要擦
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
            s_g_lon_q8 = 0; s_g_lat_q8 = 0;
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

    // —— 一階整數 EMA（α_q8 = 256·dt/(dt+τ)）＋微步補償（同舊環一字唔改）——
    {
        const int32_t a_lon = (256 * (int32_t)dt) / ((int32_t)dt + AG_TAU_LON_MS);
        int32_t step = ((lon_target_q8 - s_g_lon_q8) * a_lon) >> 8;
        if (step == 0 && lon_target_q8 != s_g_lon_q8) step = (lon_target_q8 > s_g_lon_q8) ? 1 : -1;
        s_g_lon_q8 += step;
        const int32_t a_lat = (256 * (int32_t)dt) / ((int32_t)dt + AG_TAU_LAT_MS);
        step = ((lat_target_q8 - s_g_lat_q8) * a_lat) >> 8;
        if (step == 0 && lat_target_q8 != s_g_lat_q8) step = (lat_target_q8 > s_g_lat_q8) ? 1 : -1;
        s_g_lat_q8 += step;
    }

    // —— 徑向增益（兩段式，用家拍板）：S 只食 gMag ⇒ 對角 G 唔准超位移（破嵌套）——
    const int lon_disp = ag_clampi((int)s_g_lon_q8, -AG_DISP_CEIL_Q8, AG_DISP_CEIL_Q8);
    const int lat_disp = ag_clampi((int)s_g_lat_q8, -AG_DISP_CEIL_Q8, AG_DISP_CEIL_Q8);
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
    const int32_t g2 = s_g_lon_q8 * s_g_lon_q8 + s_g_lat_q8 * s_g_lat_q8;   // Q16（未鉗顯示）
    const int32_t gold_gate = (s_fam == 3) ? AG_G2_GOLD_OFF_Q16 : AG_G2_GOLD_ON_Q16;
    if (s_g_lon_q8 <= AG_REGEN_Q8)      s_fam = 1;   // 回收 ⇒ 綠
    else if (g2 > gold_gate)            s_fam = 3;   // 高 G ⇒ 紅金
    else if (s_g_lon_q8 >= AG_THRUST_Q8) s_fam = 2;  // 重電 ⇒ 紫
    else                                s_fam = 0;   // 其餘 ⇒ 青
}

// ----------------------------------------------------------------------------
// 凭證帶：同幀多格 composite 一律取**聯集**（後一格唔准把前一格記低嘅行抹走
//   ⇒ 抹走就係「面板郁咗、推送帶冇覆」＝§170 案底②（清咗帳但冇擦）嘅反形）。
// ----------------------------------------------------------------------------
static void ag_cred_mark(int lo, int hi) {
    if (s_prev.drawn) {
        if (s_prev.y0 < lo) lo = s_prev.y0;
        if (s_prev.y1 > hi) hi = s_prev.y1;
    }
    s_prev.fid = s_frame_id;
    s_prev.vx = (int16_t)s_vx_px; s_prev.vy = (int16_t)s_vy_px;
    s_prev.level = (uint8_t)s_level; s_prev.fam = (uint8_t)s_fam;
    s_prev.y0 = (int16_t)lo; s_prev.y1 = (int16_t)hi;
    s_prev.drawn = 1;
}

// ----------------------------------------------------------------------------
// 一筆 slice 嘅結清＋落筆。
//   ⚠ 部分 slice（帶冇食晒）⇒ 只准「擦黑」唔准「畫新」：否則面板變老／新混合而凭證還係
//     舊嘅，之後每格都對唔返色 ⇒ 構造上留渣。擦黑之後嘅格食得到擁有權閘第一條
//     （`*px == 0`）⇒ 後続完整幀照樣畫得返，唔會留洞。
// ----------------------------------------------------------------------------
static void ag_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    // [閘] 同幀已結清 ⇒ 呢格零食筆、零推送：present() 同 flush 掛鉤同一幀都會叫呢度，
    //   冇呢條就唔係「多畫一次」咁簡單——ps 會復原做 empty ⇒ band_of(ns, empty) = 成個場
    //   [0..hi] ⇒ 凭證帶吹大 ⇒ 之後每幀恆推全屏，增量設計構造上死咗。
    if (s_prev.drawn && s_prev.fid == s_frame_id) return;
    const AgState ns = ag_state_of(s_vx_px, s_vy_px, s_fam, s_level);
    const bool has_prev = (s_prev.drawn && s_prev.fid != s_frame_id);
    const AgState ps = has_prev ? ag_state_from_cred(s_prev) : s_ag_empty;

    int pend_lo, pend_hi;
    ag_band_of(ns, ps, &pend_lo, &pend_hi);
    if (has_prev && (s_prev.y0 < pend_lo || s_prev.y1 > pend_hi)) {
        pend_lo = s_prev.y0 < pend_lo ? s_prev.y0 : pend_lo;
        pend_hi = s_prev.y1 > pend_hi ? s_prev.y1 : pend_hi;
    }
    if (pend_hi < pend_lo) {                       // 冇嘅change：凭證照樣追返本幀（保持＝面板）
        if (s_level > 0) ag_cred_mark(0, -1);      // 帶＝空；有前格時聯集照守（唔准縮返）
        return;
    }

    const bool covered = (y_first <= pend_lo && y_last >= pend_hi);
    if (has_prev && !covered) {            // 半途 slice ⇒ 只擦，而且擦必喺待處理帶之內
        //   ⚠ 帶外一格都唔准郁：擦多咗嘅行唔喺凭證／推送帶之內 ⇒ 面板變老、簿記講唔到，
        //     要靠之後 present 先至自癒＝先使咗成本、之後又唔知使過（§155d 同一類口徑）。
        const int el = y_first > pend_lo ? y_first : pend_lo;
        const int er = y_last  < pend_hi ? y_last  : pend_hi;
        if (el <= er) ag_update(buf, y_base, el, er, ns, ps, true);
        return;                                    // 凭證唔准覆蓋（收斂紅線）
    }
    ag_update(buf, y_base, y_first, y_last, ns, ps, false);

    if (s_level == 0) {                            // 退場：成件結清先算清
        if (!has_prev || (y_first <= s_prev.y0 && y_last >= s_prev.y1)) s_prev.drawn = 0;
        return;
    }
    ag_cred_mark(pend_lo, pend_hi);
}

// 推送帶聯集：「待擦 ∪ 待畫」，一律食 ag_band_of 計出嘅行範圍（唯一真相）。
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

int  AeroGyro::gLonQ8()       { return (int)s_g_lon_q8; }
int  AeroGyro::gLatQ8()       { return (int)s_g_lat_q8; }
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
// 「未結清」＝凭證仲講緊**另一幀**嘅形態：同幀已結清（fresh）⇒ 簿記係 0，
//   唔准把「画過但畫完咗」報成留渣（host 閘⑤ 就係食呢條收口）。
int  AeroGyro::pendingDrawn() {
    return (s_prev.drawn && s_prev.fid != s_frame_id) ? 1 : 0;
}
// DRAM 帳：四張調色盤（40 B）＋視差／半徑兩張幾何表＋指針表＋成幀凭證（16 B）＋狀態。
//   ⚠ 本檔零食弦表（幾何全係乘法＋平方比較）⇒ HudSincos 嗰 2 KB 喺本 env 構造上唔入帳。
int  AeroGyro::poolBytes() {
    return (int)(sizeof(s_well_cyber) + sizeof(s_well_matrix) +
                 sizeof(s_well_synth) + sizeof(s_well_arasaka) +
                 sizeof(s_well) + sizeof(s_par_q8) + sizeof(s_r2) + sizeof(s_prev) +
                 sizeof(s_g_lon_q8) + sizeof(s_g_lat_q8) + sizeof(s_vx_px) +
                 sizeof(s_vy_px) + sizeof(s_level) + sizeof(s_fam) +
                 sizeof(s_last_now_ms) + sizeof(s_last_push_ms) + sizeof(s_frame_id) +
                 sizeof(s_band_rows) + sizeof(s_stat_px) + sizeof(s_stat_isqrt) +
                 sizeof(s_fade_acc) + sizeof(s_fade_acc_off) +
                 sizeof(s_fb_lon) + sizeof(s_fb_lat) +
                 sizeof(s_eff_lon_q8) + sizeof(s_eff_lat_q8));
}

#endif  // HUD_AERO_GYRO
