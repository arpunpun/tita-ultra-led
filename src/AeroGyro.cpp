// ============================================================================
//  AeroGyro.cpp — D 檔「戰鬥機陀螺儀姿態環」（規格＝html drawMode7AeroGyro）
//  口徑與設計理由見 AeroGyro.h 檔頭；本檔只寫實現，唔重複辯護。
//  全部逐幀路徑：零浮點、零 malloc、零 LVGL 物件、零 sqrt、零三角函數呼叫。
// ============================================================================
#include "AeroGyro.h"

#if HUD_AERO_GYRO

#include <stddef.h>
#include "esp_attr.h"
#include "HudSincos.h"        // 全倉唯一 1024 點 Q14 弦表（§170 抽表，本模組係第二個消費者）

// ----------------------------------------------------------------------------
// 四張 16 級實色 LUT（鐵律 4：查表即色，冇混合）。索引 0＝最暗、15＝最亮。
//   末格就係規格書 `getThemeColors()` auto 調色盤嘅四粒主色（RGB565 量化）：
//     青 #00E5FF→0x073F／綠 #00F59B→0x07B3／琥珀 #FFB703→0xFDA0／紅 #FF334B→0xF989。
//   地基梯（i=0）一律 ≥ (0,46,51) 級、唔准降返落「從純黑無感浮現」嗰三格（§155 條規照守）。
//   ⚠ 四張表 64 格＋具名幼刻度 1 格 = 65 格，全部互唔同值、亦同 BG／CF 兩場零重疊
//     ⇒ 由 tools/hud_simulator_v2.py 嘅 `field_palettes_vs_firmware()` 逐格對帳，
//     唔准靠目測（§168 0x0861／§170 0x47FF 兩手案底就係冇呢條閘食出嚟嘅）。
//   ⚠ 琥珀底段用 k=0.22 起手（其余三張 0.20）：0.20 嗰版第 2 格正好 == BG_LUT[9] 0x4160
//     ⇒ 擦除條件食色值，跨場同值就係留渣根因；寧可改斜率都唔准改表號豁免。
// ----------------------------------------------------------------------------
static DRAM_ATTR uint16_t s_lut_cyan[AG_LEVELS] = {
    0x0166, 0x01C8, 0x0229, 0x028B, 0x02ED, 0x034E, 0x03B0, 0x0412,
    0x0473, 0x04D5, 0x0537, 0x05B9, 0x061A, 0x067C, 0x06DE, 0x073F
};
static DRAM_ATTR uint16_t s_lut_green[AG_LEVELS] = {
    0x0183, 0x01E4, 0x0245, 0x02C6, 0x0328, 0x0389, 0x03EA, 0x046B,
    0x04CC, 0x052D, 0x058E, 0x060F, 0x0670, 0x06D1, 0x0732, 0x07B3
};
static DRAM_ATTR uint16_t s_lut_amber[AG_LEVELS] = {
    0x3940, 0x4180, 0x51C0, 0x5A20, 0x6A60, 0x7AA0, 0x8300, 0x9340,
    0xA3A0, 0xABE0, 0xBC20, 0xCC80, 0xD4C0, 0xE500, 0xF560, 0xFDA0
};
static DRAM_ATTR uint16_t s_lut_red[AG_LEVELS] = {
    0x3041, 0x4062, 0x4862, 0x5883, 0x68A3, 0x70A4, 0x80C4, 0x90E5,
    0x98E5, 0xA906, 0xB926, 0xC947, 0xD147, 0xE168, 0xF188, 0xF989
};
static_assert(AG_LEVELS == 16, "LUTs are 16-entry by construction");
static DRAM_ATTR const uint16_t* const s_lut[4] = {
    s_lut_cyan, s_lut_green, s_lut_amber, s_lut_red
};

// ----------------------------------------------------------------------------
// 上一幀憑證（DRAM 靜態，鐵律 5）。
//   呢個係本模組同 CS／BG 最大嘅分別：幾何冇隨機、冇逐粒狀態 ⇒ 成幀形態係
//   f(bank, pitch, level, fam) 嘅純函數，所以憑證只需存呢四粒**繪製輸入**＋落筆行範圍，
//   擦除＝用同一份參數回放同一個 ag_render()。CS 要 52×28 B＝1.46 KB，呢度 16 B。
//   ⚠ 紀律照守：擦除嗰幀唔准讀任何會郁嘅全域（s_bank_q16／s_pitch_px／s_level／s_fam
//     全部係「本幀」值，跨幀用就係留渣）。
// ----------------------------------------------------------------------------
struct AgCred {
    uint32_t fid;           // 所屬 s_frame_id（同幀多區 composite 唔准重複擦）
    int16_t  y0, y1;        // 落筆行範圍（由 ag_band_of 計，同推送帶同一份真相）
    uint16_t bank_q16;      // Q16 環形角（0..65535）
    int16_t  pitch_px;
    uint8_t  level;         // 淡入級 ⇒ 色索引嘅上限（唔係色值：色由 lut+tier 復原）
    uint8_t  fam;           // 0=青 1=綠 2=琥珀 3=紅（=表號，等同等級嘅豁免口徑）
    uint8_t  drawn;         // 1＝有未結清嘅繪製痕跡（要擦）
};
static DRAM_ATTR AgCred s_prev;
static_assert(sizeof(AgCred) == 16, "DRAM 帳：憑證 16 B（CS 52×28=1.46 KB ⇒ −98.9%）");

// —— 遙測/形態狀態 ——
static int32_t  s_g_lon_q8 = 0;
static int32_t  s_g_lat_q8 = 0;
//   §159 訊號來源（承接自 CyberStarfield）：s_fb_* 係呼叫端餵入嘅推算 tic（÷30≈G 同一條刻度），
//   s_eff_* 係仲裁**之後**、EMA **之前**嘅目標 g_q8。兩組全部只係「輸入/簿記」，
//   唔入憑證（AgCred 照 16 B）⇒ self-erase 回放唔准食呢四粒，否則擦會食到本幀值（§152 留渣根因）。
static int8_t   s_fb_lon = 0;
static int8_t   s_fb_lat = 0;
static int32_t  s_eff_lon_q8 = 0;
static int32_t  s_eff_lat_q8 = 0;
static uint32_t s_last_now_ms = 0;
static uint32_t s_last_push_ms = 0;
static uint32_t s_frame_id = 1;      // 每次 updateTelemetry 遞增
static int      s_level = 0;         // 淡入/淡出閘（0＝完全不畫）
//   ⚠ 淡入累積器放檔層而唔係函數內 `static`：init() 清唔到函數內嗰份 ⇒ 退場後再入場會
//     食住上次嘅零頭（最壞 125 ms ⇒ 淡入起點跨運行唔同）。host 閘⑧「同一劇本跑兩次
//     逐幀哈希必相同」就係靠呢條收口（舊版寫喺函數內，兩次跑出 e85b8089 vs 7a44154a）。
static uint32_t s_fade_acc = 0;      // 淡入 dt 累積
static uint32_t s_fade_acc_off = 0;  // 淡出 dt 累積
static uint16_t s_bank_q16 = 0;      // 本幀盤面旋轉角（繪製輸入）
static int      s_pitch_px = 0;      // 本幀俯仰偏移 px（繪製輸入）
static int      s_fam = 0;           // 本幀色表號
static int      s_band_rows = 0;     // 上次 ag_active_band() 帶高（推送成本指標）
static volatile uint32_t s_stat_px = 0;   // 光柵嘗試格數（drain 後歸零）
static const AeroGyro::Port* s_port = nullptr;

// ----------------------------------------------------------------------------
// 工具：全整數。
// ----------------------------------------------------------------------------
static inline int ag_clampi(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static inline int ag_absi(int v) { return v < 0 ? -v : v; }

// (disp·k)>>8 嘅**奇函數**版本：幅度由 |disp| 計、符號還返去。
//   ⚠ 唔准用「直接 >>8」：算術右移向下取整 ⇒ 負半邊多 1 格（同 §158d 推送帶收口判據
//     同一類「兩邊唔對稱就收唔到口」），而 HTML mode 7 兩條映射本身就係奇函數。
static inline int ag_odd(int disp, int k) {
    const int mag = (int)(((int32_t)ag_absi(disp) * k) >> 8);
    return disp < 0 ? -mag : mag;
}

// 圓盤閘（鐵律 2：平方比較，唔開根號）。本模組冇中央死區閘——中央淨空由
//   幾何（AG_LAD_IN_*）同黑像素閘兩條夾住，唔准開第三份判據。
static inline bool ag_in_disc(int x, int y) {
    const int dx = x - AG_C, dy = y - AG_C;
    return (dx * dx + dy * dy) <= AG_R_OUT2;
}

// 本地座標（以圓心為原点、y 向下，同 HTML canvas 同制）旋到屏幕格點。
//   弦值 Q14（±16384 ≡ ±1.0）⇒ 乘落去 >>14；|lx|,|ly| ≤ 212 ⇒ 積 ≤ 3.5 M，int32 綽有餘。
static inline void ag_rot(int lx, int ly, uint16_t bank, int* ox, int* oy) {
    const int32_t c = hud_cos_q14(bank);
    const int32_t s = hud_sin_q14(bank);
    *ox = AG_C + (int)(((lx * c) - (ly * s)) >> 14);
    *oy = AG_C + (int)(((lx * s) + (ly * c)) >> 14);
}

// 一格落筆（逐像素雙閘＋§152 self-erase；同 CS cs_put 同款口徑）。
static inline void ag_put(uint16_t* buf, int y_base, int y_first, int y_last,
                          int x, int y, uint16_t col, int erase) {
    if ((uint32_t)x >= AG_SCREEN) return;                    // 一次比較食晒 x<0／x≥466
    if (y < y_first || y > y_last || (uint32_t)y >= AG_SCREEN) return;
    if (!ag_in_disc(x, y)) return;                           // 圓盤閘
    uint16_t* px = &buf[(size_t)(y - y_base) * AG_SCREEN + x];
    if (erase) {
        if (*px == col) { *px = 0; s_stat_px++; }            // 只認得上幀自己畫嘅色
        return;
    }
    if (*px == 0) { *px = col; s_stat_px++; }                // 黑像素先寫（前景墨自保）
}

// 一條一般斜線（Bresenham，全象限）。加粗方向照「近橫→向 +Y、近豎→向 +X」，
//   同 CS「加粗只向 X」屬於同一類量化口徑：誤差 ≤ 1 px，而且繪製／擦食同一函數 ⇒ 對稱。
static void ag_seg(uint16_t* buf, int y_base, int y_first, int y_last,
                   int x0, int y0, int x1, int y1, uint16_t col, int w, int erase) {
    int dx = ag_absi(x1 - x0), dy = ag_absi(y1 - y0);
    const int sx = (x0 < x1) ? 1 : -1, sy = (y0 < y1) ? 1 : -1;
    const bool thick_y = (dx >= dy);
    int err = dx - dy;
    for (;;) {
        for (int d = 0; d < w; d++)
            ag_put(buf, y_base, y_first, y_last,
                   thick_y ? x0 : x0 + d, thick_y ? y0 + d : y0, col, erase);
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x0 += sx; }
        if (e2 <  dx) { err += dx; y0 += sy; }
    }
}

// 一條由圓心放射、旋轉 bank 後嘅徑向刻度（HTML：moveTo(cos·rIn, sin·rIn)→lineTo(cos·rOut, …)）。
//   徑向線嘅旋轉＝角度直接加 bank ⇒ 每條只食一對弦值（唔使逐端點旋轉）。
static void ag_tick(uint16_t* buf, int y_base, int y_first, int y_last,
                    int deg, uint16_t bank, int r_in, int r_out,
                    uint16_t col, int w, int erase) {
    const uint16_t th = (uint16_t)((uint32_t)deg * AG_TH_PER_DEG_Q16 + bank);
    const int32_t c = hud_cos_q14(th), s = hud_sin_q14(th);
    ag_seg(buf, y_base, y_first, y_last,
           AG_C + (int)((r_in * c) >> 14), AG_C + (int)((r_in * s) >> 14),
           AG_C + (int)((r_out * c) >> 14), AG_C + (int)((r_out * s) >> 14),
           col, w, erase);
}

// 中點圓：r=205 周長 ~1288 px ⇒ 1024 格弦表取樣構造上會有缺口，圓環一律逐格生成。
static void ag_circle(uint16_t* buf, int y_base, int y_first, int y_last,
                      int r, uint16_t col, int erase) {
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        const int a = AG_C + x, b = AG_C - x, o = AG_C + y, i = AG_C - y;
        ag_put(buf, y_base, y_first, y_last, a, o, col, erase);
        ag_put(buf, y_base, y_first, y_last, b, o, col, erase);
        ag_put(buf, y_base, y_first, y_last, a, i, col, erase);
        ag_put(buf, y_base, y_first, y_last, b, i, col, erase);
        ag_put(buf, y_base, y_first, y_last, o, a, col, erase);
        ag_put(buf, y_base, y_first, y_last, i, a, col, erase);
        ag_put(buf, y_base, y_first, y_last, o, b, col, erase);
        ag_put(buf, y_base, y_first, y_last, i, b, col, erase);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

// 一級俯仰梯嘅六个旋轉後端點（HTML 左右兩翼：橫段＋非地平線時內端一支指向地平線嘅短豎）。
//   ⚠ 呢個結構體係**落筆幾何同行範圍嘅唯一一份真相**：ag_paint_slice 嘅收口判據同
//     ag_active_band 嘅推送帶都食佢計出來的 y 極值，兩者各寫各嘅 ±1 就構造上收唔到口
//     （§155d 教開嘅訓，CS 案底同類）。
//   點序：0=左外 1=左內 2=左短豎尾 3=右內 4=右外 5=右短豎尾（地平線時 2/5 退化到 1/3）。
struct AgBar {
    bool valid;         // false ⇒ HTML 嗰條 |ladderY| > r−45 閘命中，呢一級完全唔畫
    int  x[6], y[6];    // int 而唔係 int16：ag_rot 嘅輸出參數就係 int*（棧上局部結構體，唔入 DRAM 帳）
};

static void ag_bar_geom(int step, int pitch, uint16_t bank, AgBar* g) {
    const int ly = pitch + step * AG_LAD_STEP_PX;
    g->valid = (ag_absi(ly) <= AG_LAD_SKIP);
    if (!g->valid) return;
    const bool hor = (step == 0);
    const int inn = hor ? AG_LAD_IN_MAJ : AG_LAD_IN_WNG;
    const int out = hor ? AG_LAD_OUT_HOR : (AG_LAD_OUT - ag_absi(step) * AG_LAD_TAPER);
    const int drop = hor ? 0 : ((step > 0) ? -AG_LAD_DROP : AG_LAD_DROP);
    ag_rot(-out, ly, bank, &g->x[0], &g->y[0]);
    ag_rot(-inn, ly, bank, &g->x[1], &g->y[1]);
    ag_rot(-inn, ly + drop, bank, &g->x[2], &g->y[2]);
    ag_rot(inn, ly, bank, &g->x[3], &g->y[3]);
    ag_rot(out, ly, bank, &g->x[4], &g->y[4]);
    ag_rot(inn, ly + drop, bank, &g->x[5], &g->y[5]);
}

static inline int ag_min_i(int a, int b) { return a < b ? a : b; }
static inline int ag_max_i(int a, int b) { return a > b ? a : b; }

// 一級梯嘅行範圍（端點極值＋1 px 加粗餘量，一律鉗落面板）。
static void ag_bar_ys(const AgBar& g, int* lo, int* hi) {
    if (!g.valid) return;
    int a = g.y[0], b = g.y[0];
    for (int i = 1; i < 6; i++) { a = ag_min_i(a, g.y[i]); b = ag_max_i(b, g.y[i]); }
    a = ag_clampi(a - 1, 0, AG_SCREEN - 1);
    b = ag_clampi(b + 1, 0, AG_SCREEN - 1);
    if (a < *lo) *lo = a;
    if (b > *hi) *hi = b;
}

// 一級梯嘅落筆（繪製／擦除同一條路；加粗方向由 ag_seg 按斜率自己揀）。
static void ag_ladder(uint16_t* buf, int y_base, int y_first, int y_last,
                      const AgBar& g, bool hor, uint16_t col, int w, int erase) {
    if (!g.valid) return;
    ag_seg(buf, y_base, y_first, y_last, g.x[0], g.y[0], g.x[1], g.y[1], col, w, erase);
    if (!hor) ag_seg(buf, y_base, y_first, y_last, g.x[1], g.y[1], g.x[2], g.y[2], col, w, erase);
    ag_seg(buf, y_base, y_first, y_last, g.x[3], g.y[3], g.x[4], g.y[4], col, w, erase);
    if (!hor) ag_seg(buf, y_base, y_first, y_last, g.x[3], g.y[3], g.x[5], g.y[5], col, w, erase);
}

// 成幀形態嘅行範圍（圓環恆在 ⇒ 常數；梯級逐條食 ag_bar_geom 同一份端點）。
static void ag_band_of(uint16_t bank, int pitch, int* lo, int* hi) {
    *lo = AG_C - AG_R_RING2;
    *hi = AG_C + AG_R_RING2;
    AgBar g;
    for (int k = 0; k < AG_LAD_N; k++) {
        ag_bar_geom(k - 3, pitch, bank, &g);
        ag_bar_ys(g, lo, hi);
    }
}

// ----------------------------------------------------------------------------
// 本模組唯一嘅「一幀畫啲乜」——繪製／擦除兩條路一律回放呢個純函數。
//   次序＝亮者先行（黑像素閘先到先得）：地平線＋粗刻度 → 梯翼 → 環 → 幼刻度。
//   色由 (fam, tier, level) 查表得，同 ag_band_of 一樣唔讀全域 ⇒ 擦除必然對稱。
// ----------------------------------------------------------------------------
static void ag_render(uint16_t* buf, int y_base, int y_first, int y_last,
                      uint16_t bank, int pitch, int level, int fam, int erase) {
    const uint16_t* lut = s_lut[ag_clampi(fam, 0, 3)];
    const int top = level - 1;              // 調用端保證 level ≥ 1（憑證只喺畫過之後先寫）
    const uint16_t c_bar  = lut[ag_clampi((top * AG_TIER_BAR) / 100, 0, AG_LEVELS - 1)];
    const uint16_t c_wing = lut[ag_clampi((top * AG_TIER_WING) / 100, 0, AG_LEVELS - 1)];
    const uint16_t c_ring = lut[ag_clampi((top * AG_TIER_RING) / 100, 0, AG_LEVELS - 1)];
    AgBar g;

    // —— A. 最亮層：地平線（step 0）＋每 45° 粗刻度 ——
    ag_bar_geom(0, pitch, bank, &g);
    ag_ladder(buf, y_base, y_first, y_last, g, true, c_bar, AG_LAD_W_HOR, erase);
    for (int deg = 0; deg < 360; deg += AG_TICK_DEG)
        if (deg % AG_TICK_MAJOR_DEG == 0)
            ag_tick(buf, y_base, y_first, y_last, deg, bank,
                    AG_R_TICK_IN_MAJ, AG_R_TICK_OUT, c_bar, AG_TICK_W_MAJ, erase);

    // —— B. 梯翼（含內端短豎）——
    for (int k = 0; k < AG_LAD_N; k++) {
        const int step = k - 3;
        if (step == 0) continue;
        ag_bar_geom(step, pitch, bank, &g);
        ag_ladder(buf, y_base, y_first, y_last, g, false, c_wing, AG_LAD_W_WNG, erase);
    }

    // —— C. 外圈陀螺環（HTML lineWidth 2 ⇒ 兩圈）——
    ag_circle(buf, y_base, y_first, y_last, AG_R_RING, c_ring, erase);
    ag_circle(buf, y_base, y_first, y_last, AG_R_RING2, c_ring, erase);

    // —— D. 幼刻度（HTML rgba(255,255,255,0.25) ⇒ 具名暗灰，淡入过半先至有）——
    if (level >= AG_MINOR_MIN_LEVEL) {
        for (int deg = 0; deg < 360; deg += AG_TICK_DEG)
            if (deg % AG_TICK_MAJOR_DEG != 0)
                ag_tick(buf, y_base, y_first, y_last, deg, bank,
                        AG_R_TICK_IN_MIN, AG_R_TICK_OUT, AG_MINOR_COLOR, 1, erase);
    }
}

// ----------------------------------------------------------------------------
// init / attach
// ----------------------------------------------------------------------------
void AeroGyro::init() {
    s_g_lon_q8 = 0; s_g_lat_q8 = 0;
    s_fb_lon = 0; s_fb_lat = 0;
    s_eff_lon_q8 = 0; s_eff_lat_q8 = 0;
    s_level = 0;
    s_fade_acc = 0; s_fade_acc_off = 0;     // 淡入累積器必清（見上面檔層註解：唔清就係非確定性）
    s_last_now_ms = 0; s_last_push_ms = 0; s_frame_id = 1;
    s_bank_q16 = 0; s_pitch_px = 0; s_fam = 0;
    s_band_rows = 0; s_stat_px = 0;
    s_prev = AgCred{0, 0, 0, 0, 0, 0, 0, 0};     // drawn=0 ⇒ 開機冇痕要擦
}

void AeroGyro::attach(const Port* p) { s_port = p; }

// ----------------------------------------------------------------------------
// §159 推算兜底餵口（見 .h 嗰段：一次取大仲裁，唔准相加／平均）。
//   呢度只存「輸入」，仲裁發生喺 updateTelemetry 每幀一次 ⇒ 呼叫順序
//   （先 set 後 update）係接線口徑，唔准第二處叫。
// ----------------------------------------------------------------------------
void AeroGyro::set_g_fallback(int8_t fb_lon_tic, int8_t fb_lat_tic) {
    s_fb_lon = fb_lon_tic;
    s_fb_lat = fb_lat_tic;
}

// ----------------------------------------------------------------------------
// 每幀：dt → G EMA → bank／pitch／色表。呢度只推幾何、唔碰 framebuffer。
// ----------------------------------------------------------------------------
void AeroGyro::updateTelemetry(uint8_t gear, uint32_t now_ms,
                               int8_t accel_lon, int8_t accel_lat) {
    uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
    s_last_now_ms = now_ms;
    s_frame_id++;
    dt = (uint32_t)ag_clampi((int)dt, 8, 250);   // 幀距鉗位（同 §106 環／CS 口徑）

    // —— 淡入/淡出（非 D ⇒ 只郁 level）——
    const bool want_on = (gear == 'D');
    if (want_on) {
        if (s_level < AG_LEVELS) {
            // 每秒 AG_FADE_STEP_PER_S 級：用 dt 累積，唔靠幀數（§143 #6 口徑）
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
            s_bank_q16 = 0; s_pitch_px = 0; s_fam = 0;
        }
    }
    if (s_level == 0) return;                     // 退場中照推多一次擦殘影（present 嗰邊計）

    // —— §149＋§159：G 來源＝「raw76 真值優先＋推算兜底」，仲裁只准一條式 ——
    //   換算先食 ±3 G 衛生鉗（真值同兜底同一條刻度、同一個鉗 ⇒ 唔准兩軸各寫一份）。
    const int32_t raw_lon_q8 = ag_clampi(((int32_t)accel_lon * AG_ACCEL_NUM_Q8) / AG_ACCEL_DEN,
                                         -AG_G_CEIL_Q8, AG_G_CEIL_Q8);
    const int32_t raw_lat_q8 = ag_clampi(((int32_t)accel_lat * AG_ACCEL_NUM_Q8) / AG_ACCEL_DEN,
                                         -AG_G_CEIL_Q8, AG_G_CEIL_Q8);
    const int32_t fb_lon_q8  = ag_clampi(((int32_t)s_fb_lon * AG_ACCEL_NUM_Q8) / AG_ACCEL_DEN,
                                         -AG_G_CEIL_Q8, AG_G_CEIL_Q8);
    const int32_t fb_lat_q8  = ag_clampi(((int32_t)s_fb_lat * AG_ACCEL_NUM_Q8) / AG_ACCEL_DEN,
                                         -AG_G_CEIL_Q8, AG_G_CEIL_Q8);
    //   一次取大：|raw76| 細過 AG_FB_MIN_Q8 呢格 ⇒ 呢軸當冇真值、食兜底；
    //   相加＝雙重計數、加權平均＝拖慢跟手，兩條都係已證嘅錯（CS 年代案底）。
    const int32_t al_r = (raw_lon_q8 < 0) ? -raw_lon_q8 : raw_lon_q8;
    const int32_t al_f = (fb_lon_q8  < 0) ? -fb_lon_q8  : fb_lon_q8;
    const int32_t aa_r = (raw_lat_q8 < 0) ? -raw_lat_q8 : raw_lat_q8;
    const int32_t aa_f = (fb_lat_q8  < 0) ? -fb_lat_q8  : fb_lat_q8;
    s_eff_lon_q8 = (al_r >= AG_FB_MIN_Q8 || al_f <= al_r) ? raw_lon_q8 : fb_lon_q8;
    s_eff_lat_q8 = (aa_r >= AG_FB_MIN_Q8 || aa_f <= aa_r) ? raw_lat_q8 : fb_lat_q8;
    const int32_t lon_target_q8 = s_eff_lon_q8;
    const int32_t lat_raw_q8    = s_eff_lat_q8;

    // —— 一階整數 EMA（α_q8 = 256·dt/(dt+τ)）＋微步補償（同 CS 一字唔改）——
    {
        const int32_t a_lon = (256 * (int32_t)dt) / ((int32_t)dt + AG_TAU_LON_MS);
        int32_t step = ((lon_target_q8 - s_g_lon_q8) * a_lon) >> 8;
        if (step == 0 && lon_target_q8 != s_g_lon_q8) step = (lon_target_q8 > s_g_lon_q8) ? 1 : -1;
        s_g_lon_q8 += step;
        const int32_t a_lat = (256 * (int32_t)dt) / ((int32_t)dt + AG_TAU_LAT_MS);
        step = ((lat_raw_q8 - s_g_lat_q8) * a_lat) >> 8;
        if (step == 0 && lat_raw_q8 != s_g_lat_q8) step = (lat_raw_q8 > s_g_lat_q8) ? 1 : -1;
        s_g_lat_q8 += step;
    }

    // —— 姿態映射：橫向 G 只推旋轉、縱向 G 只推平移（HTML 兩粒滑桿範圍 ±1.5 G 做顯示鉗）——
    //   ⚠ 兩條映射都係 HTML 嘅**奇函數**（bank=−g_lat·0.45／pitch=g_lon·55）⇒ 固件一定要
    //     保持奇函數。舊版直接 `(lat_disp·K)>>8`：算術右移向下取整 ⇒ ±同一個 |G| 差 1 格
    //     （host 實測 pitch 跑到 −83..+82、|bank| 5465 vs 5464）⇒ 左右唔对称係**實作偏差**
    //     唔係規格。正解＝先取幅度再還符號（`ag_odd`），零代價、零新常數。
    const int lon_disp = ag_clampi((int)s_g_lon_q8, -AG_DISP_CEIL_Q8, AG_DISP_CEIL_Q8);
    const int lat_disp = ag_clampi((int)s_g_lat_q8, -AG_DISP_CEIL_Q8, AG_DISP_CEIL_Q8);
    s_pitch_px = ag_odd(lon_disp, AG_PITCH_PX_PER_G);
    s_bank_q16 = (uint16_t)(int16_t)(-AG_LAT_SIGN * ag_odd(lat_disp, AG_ROLL_K_Q16));

    // —— 色表：|G|² 平方比較（唔開 sqrt）＋回收閘，次序照 HTML getThemeColors ——
    const int32_t g2 = s_g_lon_q8 * s_g_lon_q8 + s_g_lat_q8 * s_g_lat_q8;   // Q16
    if (g2 > AG_G2_RED_Q16)            s_fam = 3;   // |G| > 0.95 ⇒ 紅
    else if (s_g_lon_q8 <= AG_REGEN_Q8) s_fam = 1;  // 回收 ⇒ 綠
    else if (g2 > AG_G2_AMBER_Q16)      s_fam = 2;  // |G| > 0.55 ⇒ 琥珀
    else                                s_fam = 0;  // 其餘 ⇒ 青
}

// ----------------------------------------------------------------------------
// 一筆 slice 嘅結清＋落筆（同 CS cs_paint_slice 一套收斂口徑）。
//   ⚠ 本模組嘅憑證係**成幀**而唔係逐筆：環帶構造上橫跨 27..439 ⇒ 部分 slice 結唔清口，
//     只能靠「帶必含待擦範圍」嘅 present() 收口 ⇒ 唔准拿 slice 優化做藉口留渣。
// ----------------------------------------------------------------------------
static void ag_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    const bool drawing = (s_level > 0);

    if (s_prev.drawn && s_prev.fid != s_frame_id) {
        ag_render(buf, y_base, y_first, y_last, s_prev.bank_q16, (int)s_prev.pitch_px,
                  (int)s_prev.level, (int)s_prev.fam, 1);
        const int lo_c = ag_clampi(s_prev.y0, 0, AG_SCREEN - 1);
        const int hi_c = ag_clampi(s_prev.y1, 0, AG_SCREEN - 1);
        if (lo_c >= y_first && hi_c <= y_last) s_prev.drawn = 0;
    }
    if (!drawing) return;
    // 收斂紅線：上幀未成件結清 ⇒ 呢幀唔准畫新（否則憑證被覆蓋，舊環永遠留渣）。
    if (s_prev.drawn && s_prev.fid != s_frame_id) return;

    int lo, hi;
    ag_band_of(s_bank_q16, s_pitch_px, &lo, &hi);
    ag_render(buf, y_base, y_first, y_last, s_bank_q16, s_pitch_px, s_level, s_fam, 0);
    s_prev.fid = s_frame_id;
    s_prev.bank_q16 = s_bank_q16;
    s_prev.pitch_px = (int16_t)s_pitch_px;
    s_prev.level = (uint8_t)s_level;
    s_prev.fam = (uint8_t)s_fam;
    s_prev.y0 = (int16_t)lo;
    s_prev.y1 = (int16_t)hi;
    s_prev.drawn = 1;
}

// 推送帶聯集：「待擦嘅上幀一筆 ∪ 待畫嘅本幀一筆」，兩者一律食 ag_band_of 計出嘅行範圍。
static bool ag_active_band(int* y0o, int* y1o) {
    int y0 = AG_SCREEN, y1 = -1;
    if (s_prev.drawn && s_prev.fid != s_frame_id) {
        if (s_prev.y0 < y0) y0 = s_prev.y0;
        if (s_prev.y1 > y1) y1 = s_prev.y1;
    }
    if (s_level > 0) {
        int a, b;
        ag_band_of(s_bank_q16, s_pitch_px, &a, &b);
        if (a < y0) y0 = a;
        if (b > y1) y1 = b;
    }
    if (y1 < y0) { s_band_rows = 0; return false; }
    const int yc0 = ag_clampi(y0, 0, AG_SCREEN - 1);
    const int yc1 = ag_clampi(y1, 0, AG_SCREEN - 1);
    s_band_rows = yc1 - yc0 + 1;
    *y0o = yc0; *y1o = yc1;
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
    if (!ag_active_band(&ry0, &ry1)) return false;    // 冇痕要擦亦冇環要畫 ⇒ 唔碰面板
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
// INTEGRATION（接線口徑照 CS／BG／CF，呢段只留判詞）：
//   · main.cpp：static AeroGyro::Port s_ag_port = { hudRingFb, hudRingPushRect };
//     init()／attach() 各一次＋flush 三掛鉤 composite()；
//   · NaviUI.cpp：D 檔段＝本檔唯一 set_g_fallback → updateTelemetry → present 呼叫點，
//     唔准第二處；仲裁寫死喺本檔，呼叫端唔准判邊個贏、亦唔准自己 EMA（EMA 做兩次＝τ 翻倍）。
// 取證判詞（上板先收口，HUD_DEBUG_UI 嗰行 [AG]）：
//   [AG] lon= lat= lvl= act= rl= rr= el= er= bank= pitch= fam= rows= px=
//     · rl=/rr=（總線 raw tic）同 el=/er=（仲裁**之後**嘅目標）一齊睇 ⇒
//       「刻度 ÷30 啱唔啱」同「呢一幀究竟係 raw76 定兜底上場」兩條數一次過對帳
//       （el≈rl ⇒ raw76 食住；el 同 rl 冇關 ⇒ 兜底頂上去，改 AG_FB_MIN_Q8 就睇呢兩欄）；
//     · bank= 必須跟 **rr=**（橫向）連續爬、pitch= 必須跟 **rl=**（縱向）連續爬，
//       兩者互相唔准串線（呢條就係本版主判詞——HTML 分工：橫 G 只旋轉、縱 G 只平移）；
//     · fam= 0..3 由 |G|² 閘翻檔，判「紅喺幾多 G 先至食到」就睇呢欄同 rl/rr 嘅對照；
//     · rows= ×0.06 ms（§131）＝本模組推送賬（構造下界 413 行 ⇒ ~24.8 ms）；
//     · px=/s ÷ 幀率＝每幀光柵嘗試格數＝光柵賬（host 端口先至有實數，板上重量）。
//   未收口（只能上板答）：AG_LAT_SIGN 符號、AG_DISP_CEIL_Q8 工作點、
//     極端俯仰俾圓盤閘切短 vs HTML「整條唔畫」邊個啱。
// ----------------------------------------------------------------------------

int  AeroGyro::gLonQ8()       { return (int)s_g_lon_q8; }
int  AeroGyro::gLatQ8()       { return (int)s_g_lat_q8; }
int  AeroGyro::effLonQ8()     { return (int)s_eff_lon_q8; }
int  AeroGyro::effLatQ8()     { return (int)s_eff_lat_q8; }
int  AeroGyro::level()        { return s_level; }
bool AeroGyro::isActive()     { return s_level > 0; }
int  AeroGyro::bankQ16()      { return (int)(int16_t)s_bank_q16; }
int  AeroGyro::pitchPx()      { return s_pitch_px; }
int  AeroGyro::family()       { return s_fam; }
int  AeroGyro::lastBandRows() { return s_band_rows; }
uint32_t AeroGyro::drainPixelStat() {
    const uint32_t v = s_stat_px;
    s_stat_px = 0;
    return v;
}
int  AeroGyro::pendingDrawn() { return s_prev.drawn ? 1 : 0; }
// DRAM 帳：四張 16 格 LUT（128 B）＋指針表＋成幀憑證（16 B）＋狀態。⚠ 唔計 HudSincos
//   嗰 2 KB 弦表（全倉共用、§170 已入帳）⇒ 本模組淨新增係「無粒子池」呢條賬嘅實數
//   （host 64-bit 口徑 236 B／板 32-bit 220 B；CS 嗰版粒子池 1.46 KB）。
//   §159 兜底四粒（s_fb_* ×2 ＋ s_eff_* ×2 ＝ 10 B）同兩粒淡入累積器一齊計入 ⇒
//   呢欄只准逐粒列、唔准「湊返一個似數」（host 閘⑥ 就係靠呢條數判有冇新池）。
int  AeroGyro::poolBytes() {
    return (int)(sizeof(s_lut_cyan) + sizeof(s_lut_green) + sizeof(s_lut_amber) +
                 sizeof(s_lut_red) + sizeof(s_lut) + sizeof(s_prev) +
                 sizeof(s_g_lon_q8) + sizeof(s_g_lat_q8) + sizeof(s_bank_q16) +
                 sizeof(s_pitch_px) + sizeof(s_level) + sizeof(s_fam) +
                 sizeof(s_last_now_ms) + sizeof(s_last_push_ms) + sizeof(s_frame_id) +
                 sizeof(s_band_rows) + sizeof(s_stat_px) +
                 sizeof(s_fade_acc) + sizeof(s_fade_acc_off) +
                 sizeof(s_fb_lon) + sizeof(s_fb_lat) +
                 sizeof(s_eff_lon_q8) + sizeof(s_eff_lat_q8));
}

#endif  // HUD_AERO_GYRO
