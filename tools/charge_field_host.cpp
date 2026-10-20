// ============================================================================
//  charge_field_host.cpp — ChargeEnergyField **真碼** host 收斂驗收
//  ----------------------------------------------------------------------------
//  呢檔唔係鏡像：`src/ChargeEnergyField.cpp` ＋ `src/HudSincos.cpp` 以**原本嘅翻譯單元**
//  一齊編譯（`tools/host_stubs/esp_attr.h` 只清 DRAM_ATTR 段屬性），食嘅係同一份物理、
//  同一份憑證簿記、同一條 self-erase。多一份 Python 鏡像就係第三份真相 ⇒ 收斂收口嘅
//  會係鏡像而唔係固件。本檔唔准出現任何重寫嘅算式（只准讀 fb／getter）。
//
//  八條硬閘（任何一條唔過就 exit 1）：
//    ① 環帶閘    ：場寫落面板嘅每一格都必須有 90² ≤ r² ≤ 216²（用家規格①幾何閘）
//    ② 前景保護  ：預先鋪低假時鐘／hero／續航／剩餘時間＋兩條側帶，逐幀斷值從未畀人郁（規格②）
//    ③ 推送治理  ：present() 每條帶必覆「本幀真係郁過嘅行」，而且 X 恆 0..465（§106g）
//    ④ 收斂      ：退場後 residue == 0 且 pendingDrawn() == 0——三條繪製路徑 ×
//                  （完整入場／半途硬切）都要過
//    ⑤ 色表零重疊：DC 幀新墨色集合 ∩ AC 幀新墨色集合 == ∅（§168 認色匹配硬閘）
//    ⑥ 口徑分工：形態只跟 kW（同 kW ⇒ 同 vr/vt/tail，同 kW 唔同幀距亦同）；
//                  §171 刪咗核心呼吸環 ⇒ 時間構造上再都推唔到任何形態
//    ⑦ 確定性    ：成條劇本跑兩次，逐幀 fb 哈希完全相同
//    ⑧ 有嘢畫    ：每條劇本繪製段都有亮格，而且墨必須**鋪喺環帶嘅多個半徑帶**
//                  （§171 案底：cf_polar 位移寫錯 ⇒ 成班粒被環帶閘 100% 拒收，屏上淨返
//                   一圈 Bresenham 環 ⇒ 淨計「有冇亮格」會畀嗰一圈假著通过）
//
//  回報（用家要求嘅「DRAM 與每幀落筆像素賬」，唔係閘）：池帳／每幀光柵嘗試格數／
//    推送帶高 ×0.06 ms（§131 模型）。
//
//  跑：bash tools/charge_field_host.sh
// ============================================================================
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ChargeEnergyField.h"

#if !HUD_CHARGE_FIELD
#error "host harness requires -DHUD_CHARGE_FIELD=1"
#endif

#define FB_N ((size_t)CF_SCREEN * CF_SCREEN)
#define INK_FLOOR 200      // 閘⑧ 亮格下限：食**最窄嗰條繪製路**，唔准為咗數字靚而抬
                           //   （實測全幀 582／細 slice(16) 316／細 slice(7) 271——細 slice
                           //   每幀只畫到入刀嗰截，呢個係路徑形態唔係故障）
#define CF_R_BUCKET_PX 16  // 閘⑧ 半徑帶寬（由 CF_R_IN..CF_R_OUT 推 ⇒ 8 帶，唔准抄死數）
#define BKT_FLOOR 5        // 閘⑧ 半徑帶下限：向心場嘅定義就係「成班粒散喺 90..216 成條
                           //   路徑」，得返一兩帶＝場根本冇鋪開（旧版得 1 帶，正正被捉住）

// ----------------------------------------------------------------------------
// 假面板＋推送錄像（行距 466、圓心 233：同板一口徑）
// ----------------------------------------------------------------------------
static uint16_t g_fb[FB_N];
static uint16_t g_prev[FB_N];            // 本幀開頭前嘅 snapshot（逐幀 diff 用）
static uint8_t  g_fg[FB_N];              // 1＝呢格係「前景墨」，唔計入 residue
static uint8_t  g_covered[CF_SCREEN];    // 閘③：本幀被推送帶覆蓋嘅行

static int g_push_n = 0, g_push_bad_x = 0;
static int g_push_y0 = 0, g_push_y1 = -1;
static int g_push_min_rows = 1 << 30, g_push_max_rows = 0;
static long g_push_rows_sum = 0;      // 只計 present() 真推咗幾多行（推送賬嘅分母）

static uint16_t* host_fb(void) { return g_fb; }
static void host_push_rect(int x0, int y0, int x1, int y1) {
    g_push_n++;
    if (x0 != 0 || x1 != CF_SCREEN - 1) g_push_bad_x++;     // §106g：X 準全寬，只准 Y 收窄
    g_push_y0 = y0; g_push_y1 = y1;
    const int rows = y1 - y0 + 1;
    g_push_rows_sum += rows;
    if (rows < g_push_min_rows) g_push_min_rows = rows;
    if (rows > g_push_max_rows) g_push_max_rows = rows;
}

static ChargeEnergyField::Port s_port = { host_fb, host_push_rect };

static int g_fail = 0;
static void check(bool ok, const char* name, const char* detail) {
    printf("%-4s %-14s %s\n", ok ? "PASS" : "FAIL", name, detail ? detail : "");
    fflush(stdout);
    if (!ok) g_fail++;
}

static inline size_t idx(int x, int y) { return (size_t)y * CF_SCREEN + x; }
static inline bool in_band(int x, int y) {
    const int dx = x - CF_C, dy = y - CF_C;
    const int r2 = dx * dx + dy * dy;
    return r2 >= CF_R_IN2 && r2 <= CF_R_OUT2;      // 只准食 header 嗰兩個常數，唔准抄數字
}

// ----------------------------------------------------------------------------
// 前景墨：假三層排版（座標照用家規格）＋橫跨環帶嘅兩條側帶。
//   色值刻意用 0xFFFF／0x0528／0x0021。⚠ 唔准改用 CF 表內色做前景：本模組紀律係
//   「同色最多誤擦一格、前景每幀由 LVGL 重畫」，host 用同色就係自己出卷自己答；
//   跨模組色值重疊由閘⑤＋tools/hud_simulator_v2.py 嘅 [CF] 色閘收。
// ----------------------------------------------------------------------------
static void paint_bar(int y0, int y1, int x0, int x1, uint16_t col) {
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) { g_fb[idx(x, y)] = col; g_fg[idx(x, y)] = 1; }
}
static void paint_foreground(void) {
    paint_bar(32, 82, 150, 315, 0xFFFF);        // 頂欄時鐘 18:35
    paint_bar(180, 260, 150, 315, 0xFFFF);      // 中央 hero（⚡＋SOC，R<88 閘內）
    paint_bar(332, 370, 150, 315, 0xFFFF);      // 續航 382 km
    paint_bar(380, 412, 140, 325, 0x0528);      // 剩餘時間
    for (int y = 240; y < CF_SCREEN; y++) {     // 左右側帶：由屏外一路切過成個環帶
        paint_bar(y, y, 8, 11, 0x0021);
        paint_bar(y, y, CF_SCREEN - 12, CF_SCREEN - 9, 0x0021);
    }
}

static long g_fg_expect_n = 0;
static uint32_t g_fg_expect_h = 0;
static inline uint32_t fg_mix(uint32_t h, uint32_t v) { h ^= v; return (h * 16777619u) ^ (h >> 15); }
static void fg_measure(void) {
    g_fg_expect_n = 0; g_fg_expect_h = 2166136261u;
    for (size_t i = 0; i < FB_N; i++)
        if (g_fg[i]) { g_fg_expect_n++; g_fg_expect_h = fg_mix(g_fg_expect_h, g_fb[i]); }
}
static bool fg_intact(void) {
    long n = 0; uint32_t h = 2166136261u;
    for (size_t i = 0; i < FB_N; i++)
        if (g_fg[i]) { n++; h = fg_mix(h, g_fb[i]); }
    return n == g_fg_expect_n && h == g_fg_expect_h;
}

static long residue(void) {                      // 場自己嘅亮格（前景除外）
    long n = 0;
    for (size_t i = 0; i < FB_N; i++) if (g_fb[i] != 0 && !g_fg[i]) n++;
    return n;
}

// 閘⑧ 半徑分佈：同一趟掃描順手計「亮格覆蓋幾多個 16 px 半徑帶」。
//   帶界全部由 CF_R_IN／CF_R_OUT／CF_R_BUCKET_PX 推出（唔准抄死數），唔使開根號：
//   逐格同上一條帶界嘅平方比較（平方差 ≤ 216²，int32 足夠）。
static void ink_stats(long* n_out, int* bkt_out) {
    const int nb = (CF_R_OUT - CF_R_IN) / CF_R_BUCKET_PX;   // 8 帶
    int bmap = 0;
    long n = 0;
    for (int y = 0; y < CF_SCREEN; y++)
        for (int x = 0; x < CF_SCREEN; x++) {
            if (g_fb[idx(x, y)] == 0 || g_fg[idx(x, y)]) continue;
            n++;
            const int dx = x - CF_C, dy = y - CF_C;
            const int32_t r2 = dx * dx + dy * dy;
            int b = 0;
            for (int k = 0; k < nb; k++)
                if (r2 >= (CF_R_IN + k * CF_R_BUCKET_PX) * (CF_R_IN + k * CF_R_BUCKET_PX)) b = k;
            bmap |= 1 << b;
        }
    int c = 0;
    for (int k = 0; k < nb; k++) if (bmap & (1 << k)) c++;
    *n_out = n;
    *bkt_out = c;
}
static uint32_t fb_hash(void) {
    uint32_t h = 2166136261u;
    const uint8_t* b = (const uint8_t*)g_fb;
    for (size_t i = 0; i < sizeof g_fb; i++) h = fg_mix(h, b[i]);
    return h;
}

// 閘④ 唔過嘅時候要講得出殘影喺邊、幾多粒、食邊張表——淨講一個數字收唔到口。
//   （呢度只準讀 fb，唔准第二份簿記。）
static void dump_residue(long n) {
    int y0 = CF_SCREEN, y1 = -1, x0 = CF_SCREEN, x1 = -1;
    long n_blue = 0, n_green = 0, n_other = 0;
    int shown = 0;
    for (int y = 0; y < CF_SCREEN; y++)
        for (int x = 0; x < CF_SCREEN; x++) {
            const uint16_t v = g_fb[idx(x, y)];
            if (v == 0 || g_fg[idx(x, y)]) continue;
            // DC 冰青表末段 B 位恆滿（0x??F?）、AC 綠表 B 位最高 15：只用作分類提示
            if ((v & 0x001F) >= 24) n_blue++;
            else if ((v & 0xF81Fu) == 0) n_green++;
            else n_other++;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (shown < 6) {
                const int dx = x - CF_C, dy = y - CF_C;
                printf("    殘影 #%d (%d,%d) col=%04x r2=%d（閘 %d..%d）\n", shown + 1, x, y,
                       v, dx * dx + dy * dy, CF_R_IN2, CF_R_OUT2);
                shown++;
            }
        }
    printf("    共 %ld 格｜包圍盒 x %d..%d、y %d..%d｜青 %ld／綠 %ld／其他 %ld\n",
           n, x0, x1, y0, y1, n_blue, n_green, n_other);
}

// ----------------------------------------------------------------------------
// 新墨色集合觀察（閘⑤）：只記「本幀由 0 變非零」嘅格，按嗰幀 isDc() 分流。
//   淡入／翻表窗口兩張表會同時擦／畫 ⇒ 呢度收嘅係實測，唔係「表設計成唔重疊」嘅推論。
// ----------------------------------------------------------------------------
#define SEEN_MAX (2 * CF_LEVELS)
static uint16_t g_see[2][SEEN_MAX];
static int g_see_n[2] = { 0, 0 };
static void see_add(int which, uint16_t col) {
    for (int i = 0; i < g_see_n[which]; i++) if (g_see[which][i] == col) return;
    if (g_see_n[which] < SEEN_MAX) g_see[which][g_see_n[which]++] = col;
}
static void observe_new_ink(void) {
    const int which = ChargeEnergyField::isDc() ? 1 : 0;
    for (size_t i = 0; i < FB_N; i++)
        if (g_fb[i] != 0 && g_prev[i] == 0 && !g_fg[i]) see_add(which, g_fb[i]);
}

// ----------------------------------------------------------------------------
// 逐幀計數（跨劇本累計）
// ----------------------------------------------------------------------------
struct Audit {
    long band_bad = 0;                            // 閘①：越界落筆格數
    int band_x = -1, band_y = 0;
    long fg_bad = 0;                              // 閘②：前景畀人郁過嘅幀數
    long miss_rows = 0;                           // 閘③：郁咗但冇推嘅行數
    int miss_row = -1;
    long peak_ink = 0;                            // 回報：單幀盤上亮格峰值（跨劇本）
    uint32_t px_sum = 0;                          // 回報：光柵嘗試格數總和
    int frames = 0, pushes = 0;
};
static Audit g_a;
static uint32_t g_run_hash = 0;                   // 閘⑦：逐幀 fb 哈希串連
static long g_run_peak = 0;                       // 閘⑧：本劇本繪製段嘅盤上亮格峰值
static int g_run_peak_bkt = 0;                    // 閘⑧：同一幀嘅半徑帶覆蓋數

// mode 0 = flush 全幀順風車／1 = 閒置 present() 補推／2 = LVGL 脏區細 slice 連環
//          ／3 = 板上真實混行（奇數幀細 slice、偶數幀 present）
//   mode 2 每幀把 slice 邊界移一格 ⇒ 分区随時間滾：真实板上脏區本来就唔固定。
//   ⚠ mode 2 单独跑**唔會**收斂，亦唔應該要求佢收斂：一筆尾跡最高 ~29 px，比任何
//     細 slice 都長，「成筆未擦晒就留低 pdrawn 等下一刀」會一直擋住新筆。板上嘅收斂
//     保證嚟自 present()——佢條帶係照「待擦 ∪ 待畫」計，構造上必然包住每一粒待擦筆
//     ⇒ 所以 mode 2 嘅判詞係「延後但唔漏」：轉用 present 退場之後 residue 必返 0。
static void run_frame(int32_t kw_q8, int on, uint32_t t_ms, int mode, int slice_step, int f) {
    memcpy(g_prev, g_fb, sizeof g_fb);
    ChargeEnergyField::updateField(kw_q8, on, t_ms);

    const int smode = (mode == 3) ? ((f & 1) ? 2 : 1) : mode;
    if (smode == 0) {
        ChargeEnergyField::composite(g_fb, 0, CF_SCREEN - 1);
    } else if (smode == 1) {
        ChargeEnergyField::present(t_ms);
        g_a.pushes++;
    } else {
        const int ph = (int)((uint32_t)f % (uint32_t)slice_step);
        int y = 0;
        while (y < CF_SCREEN) {
            const int y1 = (y == 0) ? ph : (y + slice_step - 1 < CF_SCREEN - 1
                                                ? y + slice_step - 1 : CF_SCREEN - 1);
            ChargeEnergyField::composite(g_fb + (size_t)y * CF_SCREEN, y, y1);
            y = y1 + 1;
        }
    }
    g_a.frames++;
    g_a.px_sum += ChargeEnergyField::drainPixelStat();

    for (int y = 0; y < CF_SCREEN; y++)                       // ① 環帶閘
        for (int x = 0; x < CF_SCREEN; x++) {
            if (g_fb[idx(x, y)] == 0 || g_fg[idx(x, y)] || in_band(x, y)) continue;
            g_a.band_bad++;
            if (g_a.band_x < 0) { g_a.band_x = x; g_a.band_y = y; }
        }
    if (!fg_intact()) g_a.fg_bad++;                           // ② 前景保護

    if (smode == 1) {                                           // ③ 推送覆蓋
        memset(g_covered, 0, sizeof g_covered);
        for (int y = g_push_y0; y <= g_push_y1 && y < CF_SCREEN; y++)
            if (y >= 0) g_covered[y] = 1;
        for (int y = 0; y < CF_SCREEN; y++) {
            bool ch = false;
            for (int x = 0; x < CF_SCREEN; x++)
                if (g_fb[idx(x, y)] != g_prev[idx(x, y)]) { ch = true; break; }
            if (ch && !g_covered[y]) {
                g_a.miss_rows++;
                if (g_a.miss_row < 0) g_a.miss_row = y;
            }
        }
    }
    long ink = 0;
    int bkt = 0;
    ink_stats(&ink, &bkt);
    if (ink > g_run_peak) { g_run_peak = ink; g_run_peak_bkt = bkt; }
    else if (ink == g_run_peak && bkt > g_run_peak_bkt) g_run_peak_bkt = bkt;
    observe_new_ink();
    //   哈希只串連 fb 逐幀值（唔准混入全局幀數：咁樣兩次劇本嘅幀數一定唔同，
    //   閘⑦ 就變咗恒 FAIL 而捉唔到真嘅非確定性）。
    g_run_hash = fg_mix(g_run_hash ^ fb_hash(), 0x9E3779B9u);
}

// ----------------------------------------------------------------------------
// 劇本：入場 → 高峰 → 慢充（翻 AC 表）→ 0 kW → 退場等收口
//   in_peak 縮细就係「半途硬切」（淡入未滿就 exit，self-erase 最难嗰種）。
//   mode 入場／高峰用邊條繪製路徑，exit_mode 退場用邊條（mode 2 一定要配 exit_mode 1，
//   判詞先至係「延後但唔漏」——見 run_frame 檔頭）。
// ----------------------------------------------------------------------------
struct Outcome { long residue; int pending; uint32_t hash; long peak; int peak_bkt; };
static Outcome run_scenario(int mode, int slice_step, int32_t kw_peak_q8, int in_peak,
                            int exit_mode) {
    memset(g_fb, 0, sizeof g_fb);
    memset(g_prev, 0, sizeof g_prev);
    memset(g_fg, 0, sizeof g_fg);
    memset(g_covered, 0, sizeof g_covered);
    ChargeEnergyField::init();
    ChargeEnergyField::attach(&s_port);
    paint_foreground();
    fg_measure();
    g_run_hash = 0;
    g_run_peak = 0;
    g_run_peak_bkt = 0;

    uint32_t t = 1000u;
    const int step = 33;
    int f = 0;
    Outcome o;
    for (; f < 70; f++)                                              // 入場＋淡入 ~2.3 s
        run_frame(kw_peak_q8 / 3, 1, t, mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < in_peak; k++, f++)                           // 高峰（DC 表）
        run_frame(kw_peak_q8, 1, t, mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < 40; k++, f++)                                // 慢充 11 kW（翻 AC 表）
        run_frame(11 * 256, 1, t, mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < 40; k++, f++)                                // 0 kW 都有嘅細尾
        run_frame(0, 1, t, mode, slice_step, f), t += (uint32_t)step;
    o.peak = g_run_peak;                                             // ⑧ 有嘢畫（繪製段峰值）
    o.peak_bkt = g_run_peak_bkt;
    if (o.peak > g_a.peak_ink) g_a.peak_ink = o.peak;
    for (int k = 0; k < 20; k++, f++)                                // 拔槍：on=0
        run_frame(0, 0, t, exit_mode, slice_step, f), t += (uint32_t)step;

    for (int k = 0; k < 120; k++, f++)                               // 等殘影擦清
        run_frame(0, 0, t, exit_mode, slice_step, f), t += (uint32_t)step;
    o.residue = residue();
    o.pending = ChargeEnergyField::pendingDrawn();
    o.hash = g_run_hash;
    return o;
}

// ----------------------------------------------------------------------------
// 閘⑥：只食 getter，唔碰 fb——「kW 推形態、時間推呼吸環」呢條分工要可以用數對帳。
//   淡入要 ~2 s 先有物理值（level==0 時 updateField 早退），故每種刻度跑足先讀。
// ----------------------------------------------------------------------------
struct Probe { int vr, vt, tail; bool dc; };
static Probe probe_kw(int32_t kw_q8, int frames, int step_ms) {
    ChargeEnergyField::init();
    uint32_t t = 1000u;
    for (int f = 0; f < frames; f++) {
        ChargeEnergyField::updateField(kw_q8, 1, t);
        t += (uint32_t)step_ms;
    }
    Probe p;
    p.vr = ChargeEnergyField::vrQ8();
    p.vt = ChargeEnergyField::vtQ8();
    p.tail = ChargeEnergyField::tailPx();
    p.dc = ChargeEnergyField::isDc();
    return p;
}

int main(void) {
    char b[192];

    printf("=== ChargeEnergyField 真碼 host 驗收 ===\n");
    printf("面板 %dx%d 圓心 %d｜環帶 %d..%d px｜池 %d 粒｜半徑帶 %d 條×%d px\n\n",
           CF_SCREEN, CF_SCREEN, CF_C, CF_R_IN, CF_R_OUT, CF_MAX_PARTICLES,
           (CF_R_OUT - CF_R_IN) / CF_R_BUCKET_PX, CF_R_BUCKET_PX);

    // —— ⑥ 口徑分工 ——
    {
        const int32_t kws[] = { 0, 5 * 256, 11 * 256, 24 * 256, 25 * 256,
                                50 * 256, 150 * 256, 250 * 256, 350 * 256, 999 * 256 };
        const int n = (int)(sizeof kws / sizeof kws[0]);
        Probe ps[16];
        bool mono = true, clipped = true, flip = true;
        for (int i = 0; i < n; i++) {
            ps[i] = probe_kw(kws[i], 80, 33);
            if (i > 0 && (ps[i].vr < ps[i-1].vr || ps[i].vt < ps[i-1].vt ||
                          ps[i].tail < ps[i-1].tail)) mono = false;
            if (ps[i].tail < CF_TAIL_BASE || ps[i].tail > CF_TAIL_MAX) clipped = false;
            const bool expect_dc = (kws[i] >= CF_DC_KW_Q8);
            if (ps[i].dc != expect_dc) flip = false;
        }
        // 同 kW 唔同幀距／幀數 ⇒ 形態必須一致（§156 脫鈐：尾長定義喺 px，唔食幀距）
        const Probe pa = probe_kw(150 * 256, 80, 33);
        const Probe pb = probe_kw(150 * 256, 27, 100);
        const bool decoupled = (pa.vr == pb.vr && pa.vt == pb.vt && pa.tail == pb.tail);
        snprintf(b, sizeof b, "vr %d..%d Q8｜tail %d..%d px（閘 %d..%d）｜25 kW 翻表 %s｜"
                              "幀距脫鈐 %s",
                 ps[0].vr, ps[n-1].vr, ps[0].tail, ps[n-1].tail,
                 CF_TAIL_BASE, CF_TAIL_MAX, flip ? "OK" : "錯", decoupled ? "OK" : "錯");
        check(mono && clipped && flip && decoupled, "⑥ 口徑分工", b);
    }

    // —— 六條劇本：三條繪製路徑 ×（完整入場／半途硬切），加混行 ＋ 「細 slice 延後但唔漏」
    struct { int mode, exit_mode, slice, kw, in_peak; const char* what; } sc[] = {
        { 0, 0,  0, 250 * 256, 70, "全幀 composite      DC250" },
        { 1, 1,  0, 250 * 256, 70, "閒置 present()      DC250" },
        { 3, 3, 16, 250 * 256, 70, "混行 slice(16)+present DC250" },
        { 2, 1, 16, 250 * 256, 70, "細 slice(16) 延後→present 退" },
        { 2, 1,  7, 11 * 256,  20, "細 slice(7) 半途切→present 退" },
        { 0, 0,  0, 250 * 256,  8, "全幀 composite      半途硬切" },
    };
    for (int i = 0; i < (int)(sizeof sc / sizeof sc[0]); i++) {
        const Outcome o = run_scenario(sc[i].mode, sc[i].slice, (int32_t)sc[i].kw,
                                       sc[i].in_peak, sc[i].exit_mode);
        snprintf(b, sizeof b, "%s：退場 residue=%ld pending=%d",
                 sc[i].what, o.residue, o.pending);
        check(o.residue == 0 && o.pending == 0, "④ 收斂", b);
        if (o.residue != 0 || o.pending != 0) dump_residue(o.residue);
        // ⑧ 有嘢畫：收斂閘本身會畀「成場唔畫」輕鬆穿過（residue=0），所以必須另外
        //    計亮格——細 slice 劇本最早嘅故障就係「簿記收口、屏上一粒都冇」。
        snprintf(b, sizeof b, "%s：繪製段峰值 %ld 格／%d 條半徑帶（下限 %d 格、%d 帶）",
                 sc[i].what, o.peak, o.peak_bkt, INK_FLOOR, BKT_FLOOR);
        check(o.peak >= INK_FLOOR && o.peak_bkt >= BKT_FLOOR, "⑧ 有嘢畫", b);
    }

    // —— ⑦ 確定性：同一劇本連跑兩次，哈希必相同（init() 清唔淨嘅狀態就係靠呢條捉）——
    {
        const Outcome r1 = run_scenario(0, 0, 250 * 256, 70, 0);
        const Outcome r2 = run_scenario(0, 0, 250 * 256, 70, 0);
        snprintf(b, sizeof b, "hash %08x vs %08x｜退場 residue %ld/%ld pending %d/%d",
                 r1.hash, r2.hash, r1.residue, r2.residue, r1.pending, r2.pending);
        check(r1.hash == r2.hash && r1.residue == 0 && r2.residue == 0, "⑦ 確定性", b);
    }

    // —— ①②③ 逐幀累計（含上面⑦兩跑，全部劇本合計）——
    if (g_a.band_x >= 0) {
        const int dx = g_a.band_x - CF_C, dy = g_a.band_y - CF_C;
        snprintf(b, sizeof b, "%d 幀入面越界落筆 %ld 格，首粒 (%d,%d) r2=%d 閘 %d..%d",
                 g_a.frames, g_a.band_bad, g_a.band_x, g_a.band_y, dx * dx + dy * dy,
                 CF_R_IN2, CF_R_OUT2);
    } else {
        snprintf(b, sizeof b, "%d 幀、零越界落筆（閘 %d..%d）", g_a.frames, CF_R_IN2, CF_R_OUT2);
    }
    check(g_a.band_bad == 0, "① 環帶閘", b);

    snprintf(b, sizeof b, "前景墨 %ld 格，被郁過 %ld 幀", g_fg_expect_n, g_a.fg_bad);
    check(g_a.fg_bad == 0, "② 前景保護", b);

    if (g_a.miss_row >= 0)
        snprintf(b, sizeof b, "present %d 次｜X 非全寬 %d 次｜郁行未推 %ld 行，首見 y=%d",
                 g_push_n, g_push_bad_x, g_a.miss_rows, g_a.miss_row);
    else
        snprintf(b, sizeof b, "present %d 次｜X 恆 0..465｜郁行全部覆蓋", g_push_n);
    check(g_push_bad_x == 0 && g_a.miss_rows == 0, "③ 推送治理", b);

    // —— ⑤ 色表零重疊 ——
    {
        int inter = 0;
        for (int i = 0; i < g_see_n[0]; i++)
            for (int j = 0; j < g_see_n[1]; j++) if (g_see[0][i] == g_see[1][j]) inter++;
        bool dup_intra = false;
        for (int w = 0; w < 2; w++)
            for (int i = 0; i < g_see_n[w]; i++)
                for (int j = i + 1; j < g_see_n[w]; j++)
                    if (g_see[w][i] == g_see[w][j]) dup_intra = true;
        snprintf(b, sizeof b, "AC 新墨 %d 色／DC 新墨 %d 色（表長各 %d）｜跨表同值 %d｜"
                              "表內重複 %d", g_see_n[0], g_see_n[1], CF_LEVELS, inter,
                 dup_intra ? 1 : 0);
        check(inter == 0 && !dup_intra && g_see_n[0] <= CF_LEVELS && g_see_n[1] <= CF_LEVELS,
              "⑤ 色表零重疊", b);
    }

    // —— 回報：DRAM 池帳＋每幀落筆像素賬（唔係閘，係用家要求嘅兩條數）——
    {
        const int pool = ChargeEnergyField::poolBytes();
        printf("\n--- 帳 ---\n");
        printf("DRAM 池：%d B（粒子池 40x28=1,120 B ＋ LUT 2x32 B ＋ 共用弦表 2,048 B）\n",
               pool);
        const double avg_push_rows = g_push_n ? (double)g_push_rows_sum / (double)g_push_n : 0.0;
        printf("光柵嘗試：%u 格 / %d 幀 = %.1f 格/幀（峰盤上亮格 %ld px，閘⑧ 下限 %d）\n",
               g_a.px_sum, g_a.frames, (double)g_a.px_sum / (double)(g_a.frames ? g_a.frames : 1),
               g_a.peak_ink, INK_FLOOR);
        printf("推送帶：%d 次，均 %.1f 行（%d..%d 行）×0.06 ms = %.1f ms/推送（§131 模型）\n",
               g_push_n, avg_push_rows, g_push_min_rows == (1 << 30) ? 0 : g_push_min_rows,
               g_push_max_rows, avg_push_rows * 0.06);
    }

    printf("\n%s：%d 條閘\n", g_fail == 0 ? "全部收口" : "有閘唔過", g_fail);
    return g_fail == 0 ? 0 : 1;
}
