// ============================================================================
//  gyro_ring_host.cpp — AeroGyro **真碼** host 收斂驗收
//  ----------------------------------------------------------------------------
//  呢檔唔係鏡像：`src/AeroGyro.cpp` ＋ `src/HudSincos.cpp` 以**原本嘅翻譯單元**一齊編譯
//  （`tools/host_stubs/esp_attr.h` 只清 DRAM_ATTR 段屬性），食嘅係同一份幾何、同一份
//  憑證簿記、同一條 self-erase。多一份 Python 鏡像就係第三份真相 ⇒ 收口嘅會係鏡像
//  而唔係固件。本檔唔准出現任何重寫嘅算式（只准讀 fb／getter）。
//
//  九條硬閘（任何一條唔過就 exit 1）：
//    ① 圓盤閘    ：每格被郁過嘅像素都必須 r² ≤ AG_R_OUT2（規格書圓盤邊界）
//    ② 中央淨空  ：盤上本模組嘅墨最細半徑必須 ≥ 84（HTML innerClearance=86 − 加粗 1 px
//                  ⇒ 中央 SOC 數字區構造上永遠冇呢度嘅墨；呢條係用家規格「strict central
//                  clearance」嘅機械化，唔准靠「畫咗再遮」）
//    ③ 前景保護  ：預先鋪低假時鐘／hero／續航＋兩條側帶，逐幀斷值從未畀人郁
//    ④ 推送治理  ：present() 每條帶必覆「本幀真係郁過嘅行」，而且 X 恆 0..465（§106g）
//    ⑤ 收斂      ：退場後 residue == 0 且 pendingDrawn() == 0——四條繪製路徑 ×
//                  （完整入場／半途硬切）都要過
//    ⑥ 口徑分工  ：bank 只跟橫向 tic、pitch 只跟縱向 tic、fam 只跟 |G|／回收閘；
//                  同 (rl,rr) 唔同幀距 ⇒ 形態一致（姿態顯示唔准食幀距）
//    ⑦ 查表即色  ：單幀盤上本模組嘅墨最多 4 種色（c_bar／c_wing／c_ring／幼刻度具名灰）
//                  ⇒ 有任何 alpha 混合或表外算式，呢格數會即刻爆（鐵律 4）
//    ⑧ 確定性    ：成條劇本跑兩次，逐幀 fb 哈希完全相同
//    ⑨ 有嘢畫    ：每條劇本繪製段都有亮格，而且墨必須**鋪喺多個半徑帶**（環 205／刻度
//                  193..205／梯 86..173 三組都要有數，淨計「有冇亮格」會俾一圈假環通過）
//
//  回報（用家要求嘅「DRAM 與每幀落筆像素賬」，唔係閘）：池帳／每幀光柵嘗試格數／
//    推送帶高 ×0.06 ms（§131 模型）。
//
//  跑：bash tools/gyro_ring_host.sh
// ============================================================================
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "AeroGyro.h"

#if !HUD_AERO_GYRO
#error "host harness requires -DHUD_AERO_GYRO=1"
#endif

#define FB_N ((size_t)AG_SCREEN * AG_SCREEN)
#define INK_FLOOR 1200     // 閘⑨ 亮格下限：食**最窄嗰條繪製路**，唔准為咗數字靚而抬
                           //   （環兩圈本身就 ~2,500 格 ⇒ 呢個下限已經好寬）
#define AG_R_BUCKET_PX 16  // 閘⑨ 半徑帶寬（由中央淨空 86..圓盤 212 推 ⇒ 7 帶，唔准抄死數）
#define BKT_FLOOR 5        // 閘⑨ 半徑帶下限：環＋刻度＋梯三組至少跨 5 帶，得返一兩帶＝場根本冇鋪開
#define CENTER_FLOOR 84    // 閘② 中央淨空：innerClearance 86 − 加粗 1 px − 量化 1 px
#define COLORS_PER_FRAME 4 // 閘⑦ 單幀色數上限（三檔 LUT ＋ 一粒具名幼刻度灰）

// ----------------------------------------------------------------------------
// 假面板＋推送錄像（行距 466、圓心 233：同板一口徑）
// ----------------------------------------------------------------------------
static uint16_t g_fb[FB_N];
static uint16_t g_prev[FB_N];             // 本幀開頭前嘅 snapshot（逐幀 diff 用）
static uint8_t  g_fg[FB_N];               // 1＝呢格係「前景墨」，唔計入 residue
static uint8_t  g_covered[AG_SCREEN];     // 閘④：本幀被推送帶覆蓋嘅行

static int g_push_n = 0, g_push_bad_x = 0;
static int g_push_y0 = 0, g_push_y1 = -1;
static int g_push_min_rows = 1 << 30, g_push_max_rows = 0;
static long g_push_rows_sum = 0;          // 只計 present() 真推咗幾多行（推送賬嘅分母）

static uint16_t* host_fb(void) { return g_fb; }
static void host_push_rect(int x0, int y0, int x1, int y1) {
    g_push_n++;
    if (x0 != 0 || x1 != AG_SCREEN - 1) g_push_bad_x++;   // §106g：X 準全寬，只准 Y 收窄
    g_push_y0 = y0; g_push_y1 = y1;
    const int rows = y1 - y0 + 1;
    g_push_rows_sum += rows;
    if (rows < g_push_min_rows) g_push_min_rows = rows;
    if (rows > g_push_max_rows) g_push_max_rows = rows;
}

static AeroGyro::Port s_port = { host_fb, host_push_rect };

static int g_fail = 0;
static void check(bool ok, const char* name, const char* detail) {
    printf("%-4s %-14s %s\n", ok ? "PASS" : "FAIL", name, detail ? detail : "");
    fflush(stdout);
    if (!ok) g_fail++;
}

static inline int iab(int v) { return v < 0 ? -v : v; }
static inline size_t idx(int x, int y) { return (size_t)y * AG_SCREEN + x; }
static inline int r2(int x, int y) {
    const int dx = x - AG_C, dy = y - AG_C;
    return dx * dx + dy * dy;                      // 閘①／②／⑨ 全部平方比較，唔開根號
}

// ----------------------------------------------------------------------------
// 前景墨：假 D 檔版面（中央 hero ＋頂欄＋底欄）＋橫跨成個圓盤嘅兩條側帶。
//   ⚠ 唔准改用 AG 表內色做前景：本模組紀律係「同色最多誤擦一格、前景每幀由 LVGL 重畫」，
//     host 用同色就係自己出卷自己答。跨模組色值重疊由 tools/hud_simulator_v2.py 嘅
//     `field_palettes_vs_firmware()` 收（AG 已登記）。
// ----------------------------------------------------------------------------
static void paint_bar(int y0, int y1, int x0, int x1, uint16_t col) {
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) { g_fb[idx(x, y)] = col; g_fg[idx(x, y)] = 1; }
}
static void paint_foreground(void) {
    paint_bar(32, 82, 150, 315, 0xFFFF);         // 頂欄時鐘
    paint_bar(180, 286, 150, 315, 0xFFFF);       // 中央 hero（正正擺喺 ② 嘅淨空區內）
    paint_bar(332, 412, 140, 325, 0x0528);       // 底欄（續航／功率）
    for (int y = 120; y < AG_SCREEN; y++) {      // 左右側帶：由屏外一路切過成個圓盤
        paint_bar(y, y, 8, 11, 0x0021);
        paint_bar(y, y, AG_SCREEN - 12, AG_SCREEN - 9, 0x0021);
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

static long residue(void) {                       // 環自己嘅亮格（前景除外）
    long n = 0;
    for (size_t i = 0; i < FB_N; i++) if (g_fb[i] != 0 && !g_fg[i]) n++;
    return n;
}

// 閘②／⑨ 同一趟掃描：盤上本模組墨嘅**最細半徑**＋半徑帶覆蓋數＋單幀色數。
//   帶界由 CENTER_FLOOR..AG_R_OUT 推（唔准抄死數）；色數用線性小表去重（≤16 種就截）。
static void ink_stats(long* n_out, int* bkt_out, int* min_r2_out, int* ncolors_out) {
    const int nb = (AG_R_OUT - 86) / AG_R_BUCKET_PX + 1;   // 8 帶（86..212）
    int bmap = 0, minr2 = 1 << 30, nc = 0;
    uint16_t seen[16];
    long n = 0;
    for (int y = 0; y < AG_SCREEN; y++)
        for (int x = 0; x < AG_SCREEN; x++) {
            const uint16_t v = g_fb[idx(x, y)];
            if (v == 0 || g_fg[idx(x, y)]) continue;
            n++;
            const int rr = r2(x, y);
            if (rr < minr2) minr2 = rr;
            int b = 0;
            for (int k = 0; k < nb; k++)
                if (rr >= (86 + k * AG_R_BUCKET_PX) * (86 + k * AG_R_BUCKET_PX)) b = k;
            bmap |= 1 << b;
            bool dup = false;
            for (int k = 0; k < nc; k++) if (seen[k] == v) { dup = true; break; }
            if (!dup && nc < 16) seen[nc++] = v;
        }
    int c = 0;
    for (int k = 0; k < nb; k++) if (bmap & (1 << k)) c++;
    *n_out = n;
    *bkt_out = c;
    *min_r2_out = (n ? minr2 : 0);
    *ncolors_out = nc;
}

static uint32_t fb_hash(void) {
    uint32_t h = 2166136261u;
    const uint8_t* b = (const uint8_t*)g_fb;
    for (size_t i = 0; i < sizeof g_fb; i++) h = fg_mix(h, b[i]);
    return h;
}

// 閘⑤ 唔過嘅時候要講得出殘影喺邊、幾多粒——淨講一個數字收唔到口（只準讀 fb）。
static void dump_residue(long n) {
    int y0 = AG_SCREEN, y1 = -1, x0 = AG_SCREEN, x1 = -1, minr2 = 1 << 30;
    int shown = 0;
    for (int y = 0; y < AG_SCREEN; y++)
        for (int x = 0; x < AG_SCREEN; x++) {
            const uint16_t v = g_fb[idx(x, y)];
            if (v == 0 || g_fg[idx(x, y)]) continue;
            const int rr = r2(x, y);
            if (rr < minr2) minr2 = rr;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (shown < 6) {
                printf("    殘影 #%d (%d,%d) col=%04x r2=%d（閘 ≤%d）\n", shown + 1, x, y,
                       v, rr, AG_R_OUT2);
                shown++;
            }
        }
    printf("    共 %ld 格｜包圍盒 x %d..%d、y %d..%d｜最細 r2=%d\n", n, x0, x1, y0, y1, minr2);
}

// ----------------------------------------------------------------------------
// 逐幀計數（跨劇本累計）
// ----------------------------------------------------------------------------
struct Audit {
    long disc_bad = 0;                            // 閘①：越界落筆格數
    int disc_x = -1, disc_y = 0;
    int min_r2 = 1 << 30;                         // 閘②：跨劇本最細墨半徑平方
    int min_r2_row = -1;
    long fg_bad = 0;                              // 閘③：前景畀人郁過嘅幀數
    long miss_rows = 0;                           // 閘④：郁咗但冇推嘅行數
    int miss_row = -1;
    int max_colors = 0;                           // 閘⑦：單幀色數峰值
    long peak_ink = 0;                            // 回報：單幀盤上亮格峰值（跨劇本）
    uint32_t px_sum = 0;                          // 回報：光柵嘗試格數總和
    int frames = 0, pushes = 0;
};
static Audit g_a;
static uint32_t g_run_hash = 0;                   // 閘⑧：逐幀 fb 哈希串連
static long g_run_peak = 0;                       // 閘⑨：本劇本繪製段嘅盤上亮格峰值
static int g_run_peak_bkt = 0;                    // 閘⑨：同一幀嘅半徑帶覆蓋數

// mode 0 = flush 全幀順風車／1 = 閒置 present() 補推／2 = LVGL 脏區細 slice 連環
//          ／3 = 板上真實混行（奇數幀細 slice、偶數幀 present）
//   ⚠ mode 2 单独跑**唔會**收斂，亦唔應該要求佢收斂：成個環跨 413 行，比任何細 slice
//     都長，「成件未擦晒就留低 drawn 等下一刀」會一直擋住新筆。板上嘅收斂保證嚟自
//     present()——佢條帶係照「待擦 ∪ 待畫」計 ⇒ mode 2 嘅判詞係「延後但唔漏」：
//     轉用 present 退場之後 residue 必返 0。
static void run_frame(uint8_t gear, int8_t rl, int8_t rr, uint32_t t_ms,
                      int mode, int slice_step, int f) {
    memcpy(g_prev, g_fb, sizeof g_fb);
    AeroGyro::updateTelemetry(gear, t_ms, rl, rr);

    const int smode = (mode == 3) ? ((f & 1) ? 2 : 1) : mode;
    if (smode == 0) {
        AeroGyro::composite(g_fb, 0, AG_SCREEN - 1);
    } else if (smode == 1) {
        AeroGyro::present(t_ms);
        g_a.pushes++;
    } else {
        const int ph = (int)((uint32_t)f % (uint32_t)slice_step);
        int y = 0;
        while (y < AG_SCREEN) {
            const int y1 = (y == 0) ? ph : (y + slice_step - 1 < AG_SCREEN - 1
                                                ? y + slice_step - 1 : AG_SCREEN - 1);
            AeroGyro::composite(g_fb + (size_t)y * AG_SCREEN, y, y1);
            y = y1 + 1;
        }
    }
    g_a.frames++;
    g_a.px_sum += AeroGyro::drainPixelStat();

    for (int y = 0; y < AG_SCREEN; y++)                       // ① 圓盤閘
        for (int x = 0; x < AG_SCREEN; x++) {
            if (g_fb[idx(x, y)] == g_prev[idx(x, y)]) continue;   // 只問「本幀郁過嘅格」
            if (g_fg[idx(x, y)] || r2(x, y) <= AG_R_OUT2) continue;
            g_a.disc_bad++;
            if (g_a.disc_x < 0) { g_a.disc_x = x; g_a.disc_y = y; }
        }
    if (!fg_intact()) g_a.fg_bad++;                           // ③ 前景保護

    if (smode == 1) {                                         // ④ 推送覆蓋
        memset(g_covered, 0, sizeof g_covered);
        for (int y = g_push_y0; y <= g_push_y1 && y < AG_SCREEN; y++)
            if (y >= 0) g_covered[y] = 1;
        for (int y = 0; y < AG_SCREEN; y++) {
            bool ch = false;
            for (int x = 0; x < AG_SCREEN; x++)
                if (g_fb[idx(x, y)] != g_prev[idx(x, y)]) { ch = true; break; }
            if (ch && !g_covered[y]) {
                g_a.miss_rows++;
                if (g_a.miss_row < 0) g_a.miss_row = y;
            }
        }
    }

    long ink = 0;
    int bkt = 0, minr2 = 0, nc = 0;
    ink_stats(&ink, &bkt, &minr2, &nc);                       // ②／⑦／⑨
    if (ink > 0 && minr2 < g_a.min_r2) { g_a.min_r2 = minr2; g_a.min_r2_row = g_a.frames; }
    if (nc > g_a.max_colors) g_a.max_colors = nc;
    if (ink > g_run_peak) { g_run_peak = ink; g_run_peak_bkt = bkt; }
    else if (ink == g_run_peak && bkt > g_run_peak_bkt) g_run_peak_bkt = bkt;
    //   哈希只串連 fb 逐幀值（唔准混入全局幀數：两次劇本幀數必定唔同 ⇒ 恒 FAIL 捉唔到嘢）
    g_run_hash = fg_mix(g_run_hash ^ fb_hash(), 0x9E3779B9u);
}

// ----------------------------------------------------------------------------
// 劇本：D 檔淡入 → 全油門（紅／俯仰上）→ 彎道（橫 G）→ 回收（綠）→ 切 P 退場等收口
//   in_peak 縮细就係「半途硬切」（淡入未滿就 exit，self-erase 最难嗰種）。
// ----------------------------------------------------------------------------
struct Outcome { long residue; int pending; uint32_t hash; long peak; int peak_bkt; };
static Outcome run_scenario(int mode, int slice_step, int in_peak, int exit_mode) {
    memset(g_fb, 0, sizeof g_fb);
    memset(g_prev, 0, sizeof g_prev);
    memset(g_fg, 0, sizeof g_fg);
    memset(g_covered, 0, sizeof g_covered);
    AeroGyro::init();
    AeroGyro::attach(&s_port);
    paint_foreground();
    fg_measure();
    g_run_hash = 0;
    g_run_peak = 0;
    g_run_peak_bkt = 0;

    uint32_t t = 1000u;
    const int step = 33;
    int f = 0;
    Outcome o;
    for (; f < 70; f++)                                       // 入場＋淡入 ~2.3 s（0 G 靜環）
        run_frame('D', 0, 0, t, mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < in_peak; k++, f++)                    // 全油門＋彎道（紅／大 bank）
        run_frame('D', 40, 35, t, mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < 40; k++, f++)                         // 回收（綠／負俯仰）
        run_frame('D', -20, 0, t, mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < 40; k++, f++)                         // 回中（青）
        run_frame('D', 0, 0, t, mode, slice_step, f), t += (uint32_t)step;
    o.peak = g_run_peak;                                      // ⑨ 有嘢畫（繪製段峰值）
    o.peak_bkt = g_run_peak_bkt;
    if (o.peak > g_a.peak_ink) g_a.peak_ink = o.peak;
    for (int k = 0; k < 20; k++, f++)                         // 切 P：level 逐步退
        run_frame('P', 0, 0, t, exit_mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < 160; k++, f++)                        // 等殘影擦清
        run_frame('P', 0, 0, t, exit_mode, slice_step, f), t += (uint32_t)step;
    o.residue = residue();
    o.pending = AeroGyro::pendingDrawn();
    o.hash = g_run_hash;
    return o;
}

// ----------------------------------------------------------------------------
// 閘⑥：只食 getter，唔碰 fb——「橫 G 只旋轉／縱 G 只平移／|G| 只翻色」呢條分工要可以用數
//   對帳。淡入要 ~2 s 先有物理值（level==0 時早退），故每種刻度跑足先讀。
//   ⚠ 呢度唔准重寫 HTML 條式（那會係第二份真相）：只校**單調性／互唔串線／脫鈐**。
// ----------------------------------------------------------------------------
struct Probe { int bank, pitch, fam, level; };
static Probe probe_g(int8_t rl, int8_t rr, int frames, int step_ms) {
    AeroGyro::init();
    uint32_t t = 1000u;
    for (int f = 0; f < frames; f++) {
        AeroGyro::updateTelemetry('D', t, rl, rr);
        t += (uint32_t)step_ms;
    }
    Probe p;
    p.bank = AeroGyro::bankQ16();
    p.pitch = AeroGyro::pitchPx();
    p.fam = AeroGyro::family();
    p.level = AeroGyro::level();
    return p;
}

// ⑥b 專用：同一條探針，但每幀喺 updateTelemetry **之前**餵一份推算兜底（接線口徑＝先 set 後 update）。
//   el/er 回報仲裁**之後**嘅目標 Q8（[AG] 嗰兩欄印嘅係 el·15/128，即返喺 tic）。
struct ProbeFb { Probe p; int el, er; };
static ProbeFb probe_fb(int8_t rl, int8_t rr, int8_t fl, int8_t fr,
                        uint8_t gear = 'D', int frames = 90, int step_ms = 33) {
    AeroGyro::init();
    uint32_t t = 1000u;
    for (int f = 0; f < frames; f++) {
        AeroGyro::set_g_fallback(fl, fr);
        AeroGyro::updateTelemetry(gear, t, rl, rr);
        t += (uint32_t)step_ms;
    }
    ProbeFb o;
    o.p.bank = AeroGyro::bankQ16();
    o.p.pitch = AeroGyro::pitchPx();
    o.p.fam = AeroGyro::family();
    o.p.level = AeroGyro::level();
    o.el = AeroGyro::effLonQ8();
    o.er = AeroGyro::effLatQ8();
    return o;
}

int main(void) {
    char b[384];   // ⑥ 一行講八條子判詞，224 會截尾（截咗就睇唔到最後一條）
    printf("=== AeroGyro 真碼 host 驗收 ===\n");
    printf("面板 %dx%d 圓心 %d｜圓盤閘 r≤%d｜環 r %d/%d｜梯 %d 級×%d px、中央淨空 %d｜"
           "淡入 %d 級×%d 級/s\n\n",
           AG_SCREEN, AG_SCREEN, AG_C, AG_R_OUT, AG_R_RING, AG_R_RING2,
           AG_LAD_N, AG_LAD_STEP_PX, AG_LAD_IN_MAJ, AG_LEVELS, AG_FADE_STEP_PER_S);

    // —— ⑥ 口徑分工 ——
    {
        const int8_t lons[] = { -45, -30, -15, 0, 15, 30, 45 };
        const int nl = (int)(sizeof lons / sizeof lons[0]);
        bool pitch_mono = true, lat_zero = true, fam_mono = true;
        int pmin = 1 << 30, pmax = -(1 << 30);
        for (int i = 0; i < nl; i++) {
            const Probe p = probe_g(lons[i], 0, 90, 33);
            if (i > 0 && p.pitch < pmax) pitch_mono = false;
            pmin = p.pitch < pmin ? p.pitch : pmin;
            pmax = p.pitch > pmax ? p.pitch : pmax;
            if (p.bank != 0) lat_zero = false;             // rr=0 ⇒ 構造上唔准有 bank
        }
        // 橫向只推 bank：pitch 必須凍住；⚠ 判詞一律**符號中立**（唔准把極性寫死），
        //   因為 `AG_LAT_SIGN` 本身就係未收口嘅 A/B 旋鈕——寫死符號就等於閘食住答案出卷。
        //   取 ±15 tic（＝±0.5 G＝±128 Q8 整數，乘住 4694 再 >>8 恰好無截斷誤差）做
        //   對稱閘；±35 tic 只校「|bank| 隨 |rr| 严格变大」。舊版用 35 tic 校對稱會因
        //   算術右移向下取整差 1 格（Q16 ⇒ 0.0055°，構造性量化而唔係接錯線）。
        const Probe c0 = probe_g(0, 0, 90, 33);
        const Probe lp = probe_g(0, 15, 90, 33), lm = probe_g(0, -15, 90, 33);
        const Probe hp = probe_g(0, 35, 90, 33), hm = probe_g(0, -35, 90, 33);
        const bool pitch_frozen = (lp.pitch == c0.pitch && lm.pitch == c0.pitch &&
                                   hp.pitch == c0.pitch && hm.pitch == c0.pitch);
        const bool bank_sym = (lp.bank == -lm.bank && lp.bank != 0);       // 整數點：嚴格 ±
        const bool mag_mono = (iab(hp.bank) > iab(lp.bank) && iab(lp.bank) > iab(c0.bank) &&
                               iab(hm.bank) == iab(hp.bank) && iab(lm.bank) == iab(lp.bank));
        // 極性只同 `AG_LAT_SIGN` 對帳（讀固件嗰粒常數，唔自己另定一套）：正向橫 G ⇒
        //   bank 符號 = −AG_LAT_SIGN（HTML `bank = −g_lat·0.45`）。
        const bool polarity = ((AG_LAT_SIGN > 0) ? (lp.bank < 0) : (lp.bank > 0));
        // |G| 由細到大：fam 唔准回落（0 青→2 琥珀→3 紅；1 綠只属于回收嗰格）
        const int8_t sw = 27;                               // ≈0.9 G（sqrt(2)/2 各半）
        const Probe g0 = probe_g(0, 0, 90, 33), g1 = probe_g(15, 0, 90, 33),
                    g2 = probe_g(20, 20, 90, 33), g3 = probe_g(40, 40, 90, 33),
                    g4 = probe_g(sw, sw, 90, 33);
        fam_mono = (g0.fam <= g1.fam && g1.fam <= g2.fam && g2.fam <= g4.fam &&
                    g3.fam == 3 && g0.fam == 0);
        const Probe rg = probe_g(-20, 0, 90, 33);           // 回收 ⇒ 綠（閘喺縱向負號）
        // 幀距脫鈐：同 (rl,rr) 用唔同 dt／幀數跑，穩定後形態必須一致
        const Probe da = probe_g(30, 25, 90, 33), db = probe_g(30, 25, 30, 100);
        const bool decoupled = (da.bank == db.bank && da.pitch == db.pitch &&
                                da.fam == db.fam);
        snprintf(b, sizeof b, "pitch %d..%d px 跟 rl 單調=%s｜rr 時 pitch 凍結=%s｜"
                              "bank(±0.5G)=%d/%d ±對稱=%s｜|bank|@0,0.5,1.17G=%d,%d,%d "
                              "隨|rr|爬=%s｜極性跟 AG_LAT_SIGN=%s｜回收 fam=%d｜"
                              "|G|翻檔=%s｜rr=0 時 bank=0=%s｜幀距脫鈐=%s",
                 pmin, pmax, pitch_mono ? "OK" : "錯", pitch_frozen ? "OK" : "錯",
                 lp.bank, lm.bank, bank_sym ? "OK" : "錯",
                 iab(c0.bank), iab(lp.bank), iab(hp.bank), mag_mono ? "OK" : "錯",
                 polarity ? "OK" : "錯", rg.fam, fam_mono ? "OK" : "錯",
                 lat_zero ? "OK" : "錯", decoupled ? "OK" : "錯");
        check(pitch_mono && pitch_frozen && bank_sym && mag_mono && polarity &&
                  fam_mono && lat_zero && decoupled && rg.fam == 1,
              "⑥ 口徑分工", b);
    }

    // —— ⑥b §159「raw76 真值優先＋推算兜底」（承接自粒子流，唔准隨佢死）——
    //   判詞全部符號中立、亦唔准喺呢度重寫推算式（推算式屬 NaviUI 餵方，本檔只校仲裁一条）：
    //   ① 冇兜底 ⇒ 形態同 probe_g 逐字一致（構造上零回歸）；
    //   ② raw76 聽得見（|raw| ≥ AG_FB_MIN_Q8）⇒ 兜底再大都唔准上位；
    //   ③ raw76 耳背（raw=0）⇒ 兜底必須頂上，而且頂落嘅形態等於「raw 直接俵呢個值」；
    //   ④ 一次取大 ⇒ 相加／平均全部違反（raw=15 配 fb=45 時形態必須等於 raw-only）；
    //   ⑤ 退 D ⇒ 仲裁簿記同跟隨器一齊歸零（唔准留低一段陳舊推算）。
    {
        const ProbeFb base = probe_fb(0, 0, 0, 0);
        const Probe g0 = probe_g(0, 0, 90, 33);
        const bool no_fb_same = (base.p.bank == g0.bank && base.p.pitch == g0.pitch &&
                                 base.p.fam == g0.fam);
        const ProbeFb rawWins = probe_fb(15, 0, 45, 45);      // raw +15 tic 贏過 fb +45
        const ProbeFb rawOnly = probe_fb(15, 0, 0, 0);
        const bool raw_priority = (rawWins.p.pitch == rawOnly.p.pitch &&
                                   rawWins.el == rawOnly.el);
        const ProbeFb fbLon = probe_fb(0, 0, 45, 0);          // 縱向耳背 ⇒ 兜底上位
        const ProbeFb direct = probe_fb(45, 0, 0, 0);
        const bool fb_lifts = (fbLon.p.pitch == direct.p.pitch &&
                               fbLon.p.pitch != base.p.pitch);
        const ProbeFb fbLat = probe_fb(0, 0, 0, 45);          // 橫向耳背 ⇒ bank 有數
        const bool lat_fb_lifts = (iab(fbLat.p.bank) > iab(base.p.bank));
        const bool eff_units = (base.el == 0 && base.er == 0 &&
                                fbLon.el == 45 * AG_ACCEL_NUM_Q8 / AG_ACCEL_DEN &&
                                rawWins.el == 15 * AG_ACCEL_NUM_Q8 / AG_ACCEL_DEN &&
                                fbLat.er == 45 * AG_ACCEL_NUM_Q8 / AG_ACCEL_DEN);
        // 退 D：先食住真值＋兜底跑足 D，再切 P 跑過淡出（16 級 ÷ 8 級/s = 2.0 s ⇒ 120 格×33 ms 夠）
        //   ⚠ 呢段唔准用 probe_fb（佢每次 init ⇒ 量唔到「退場清唔清到跟隨器＋簿記」）。
        AeroGyro::init();
        {
            uint32_t t = 1000u;
            for (int f = 0; f < 90; f++) {
                AeroGyro::set_g_fallback(60, 60);
                AeroGyro::updateTelemetry('D', t, 45, 45);
                t += 33u;
            }
            for (int f = 0; f < 120; f++) {
                AeroGyro::set_g_fallback(60, 60);
                AeroGyro::updateTelemetry('P', t, 45, 45);
                t += 33u;
            }
        }
        const bool off_clean = (AeroGyro::level() == 0 && AeroGyro::pitchPx() == 0 &&
                                AeroGyro::bankQ16() == 0 && AeroGyro::effLonQ8() == 0 &&
                                AeroGyro::effLatQ8() == 0);
        snprintf(b, sizeof b, "冇兜底=舊形態=%s｜raw15 贏 fb45=%s｜唔相加(el=%d,fb=%d)｜"
                              "fb 頂落=直接餵=%s｜橫向 fb bank %d>%d｜兩軸獨立(er=%d)｜退 D 簿記歸零=%s",
                 no_fb_same ? "OK" : "錯", raw_priority ? "OK" : "錯",
                 rawWins.el, fbLon.el,
                 fb_lifts ? "OK" : "錯", iab(fbLat.p.bank), iab(base.p.bank),
                 rawWins.er, off_clean ? "OK" : "錯");
        check(no_fb_same && raw_priority && fb_lifts && lat_fb_lifts &&
                  eff_units && off_clean,
              "⑥b §159 仲裁（真值優先＋推算兜底）", b);
    }

    // —— 五條劇本：三條繪製路徑 ×（完整入場／半途硬切），加混行 ＋「細 slice 延後但唔漏」——
    struct { int mode, exit_mode, slice, in_peak; const char* what; } sc[] = {
        { 0, 0,  0, 70, "全幀 composite      完整入場" },
        { 1, 1,  0, 70, "閒置 present()      完整入場" },
        { 3, 3, 16, 70, "混行 slice(16)+present" },
        { 2, 1, 16, 70, "細 slice(16) 延後→present 退" },
        { 2, 1,  7,  9, "細 slice(7) 半途切→present 退" },
        { 0, 0,  0,  4, "全幀 composite      半途硬切" },
    };
    for (int i = 0; i < (int)(sizeof sc / sizeof sc[0]); i++) {
        const Outcome o = run_scenario(sc[i].mode, sc[i].slice, sc[i].in_peak, sc[i].exit_mode);
        snprintf(b, sizeof b, "%s：退場 residue=%ld pending=%d",
                 sc[i].what, o.residue, o.pending);
        check(o.residue == 0 && o.pending == 0, "⑤ 收斂", b);
        if (o.residue != 0 || o.pending != 0) dump_residue(o.residue);
        //  ⑨ 有嘢畫：收斂閘本身會畀「成場唔畫」輕鬆穿過（residue=0），所以必須另外
        //    計亮格＋半徑帶覆蓋——細 slice 劇本最早嘅故障就係「簿記收口、盤上一格都冇」。
        snprintf(b, sizeof b, "%s：繪製段峰值 %ld 格／%d 條半徑帶（下限 %d 格、%d 帶）",
                 sc[i].what, o.peak, o.peak_bkt, INK_FLOOR, BKT_FLOOR);
        check(o.peak >= INK_FLOOR && o.peak_bkt >= BKT_FLOOR, "⑨ 有嘢畫", b);
    }

    // —— ⑧ 確定性：同一劇本連跑兩次，哈希必相同（init() 清唔淨嘅狀態就係靠呢條捉）——
    {
        const Outcome r1 = run_scenario(0, 0, 70, 0);
        const Outcome r2 = run_scenario(0, 0, 70, 0);
        snprintf(b, sizeof b, "hash %08x vs %08x｜退場 residue %ld/%ld pending %d/%d",
                 r1.hash, r2.hash, r1.residue, r2.residue, r1.pending, r2.pending);
        check(r1.hash == r2.hash && r1.residue == 0 && r2.residue == 0, "⑧ 確定性", b);
    }

    // —— ①②③④⑦ 逐幀累計（含上面所有劇本合計）——
    if (g_a.disc_x >= 0) {
        snprintf(b, sizeof b, "%d 幀入面越界落筆 %ld 格，首粒 (%d,%d) r2=%d 閘 ≤%d",
                 g_a.frames, g_a.disc_bad, g_a.disc_x, g_a.disc_y,
                 r2(g_a.disc_x, g_a.disc_y), AG_R_OUT2);
    } else {
        snprintf(b, sizeof b, "%d 幀、零越界落筆（閘 r²≤%d）", g_a.frames, AG_R_OUT2);
    }
    check(g_a.disc_bad == 0, "① 圓盤閘", b);

    {
        // 最細墨半徑：用平方比較反推「≥84」——84²=7056／85²=7225，唔開根號
        const int lo = g_a.min_r2;
        snprintf(b, sizeof b, "盤上墨最細 r²=%d（≥%d²=%d 先算淨空），首見於第 %d 幀",
                 lo, CENTER_FLOOR, CENTER_FLOOR * CENTER_FLOOR, g_a.min_r2_row);
        check(lo >= CENTER_FLOOR * CENTER_FLOOR, "② 中央淨空", b);
    }

    snprintf(b, sizeof b, "前景墨 %ld 格，被郁過 %ld 幀", g_fg_expect_n, g_a.fg_bad);
    check(g_a.fg_bad == 0, "③ 前景保護", b);

    if (g_a.miss_row >= 0)
        snprintf(b, sizeof b, "present %d 次｜X 非全寬 %d 次｜郁行未推 %ld 行，首見 y=%d",
                 g_push_n, g_push_bad_x, g_a.miss_rows, g_a.miss_row);
    else
        snprintf(b, sizeof b, "present %d 次｜X 恆 0..465｜郁行全部覆蓋", g_push_n);
    check(g_push_bad_x == 0 && g_a.miss_rows == 0, "④ 推送治理", b);

    snprintf(b, sizeof b, "單幀色數峰值 %d（上限 %d＝三檔 LUT＋具名幼刻度灰）",
             g_a.max_colors, COLORS_PER_FRAME);
    check(g_a.max_colors <= COLORS_PER_FRAME, "⑦ 查表即色", b);

    // —— 回報：DRAM 池帳＋每幀落筆像素賬（唔係閘，係用家要求嘅兩條數）——
    {
        const int pool = AeroGyro::poolBytes();
        printf("\n--- 帳 ---\n");
        printf("DRAM 池：%d B（四張 16 格 RGB565 LUT＝128 B ＋ 指針表 ＋ 成幀憑證 ＋ 狀態；"
               "HudSincos 弦表 2,048 B 屬全倉共用，唔算本模組新增帳）\n", pool);
        const double avg_push_rows =
            g_push_n ? (double)g_push_rows_sum / (double)g_push_n : 0.0;
        printf("光柵嘗試：%u 格 / %d 幀 = %.1f 格/幀（峰盤上亮格 %ld px，閘⑨ 下限 %d）\n",
               g_a.px_sum, g_a.frames,
               (double)g_a.px_sum / (double)(g_a.frames ? g_a.frames : 1),
               g_a.peak_ink, INK_FLOOR);
        printf("推送帶：%d 次，均 %.1f 行（%d..%d 行）×0.06 ms = %.1f ms/推送（§131 模型）\n",
               g_push_n, avg_push_rows, g_push_min_rows == (1 << 30) ? 0 : g_push_min_rows,
               g_push_max_rows, avg_push_rows * 0.06);
    }

    printf("\n%s：%d 條閘\n", g_fail == 0 ? "全部收口" : "有閘唔過", g_fail);
    return g_fail == 0 ? 0 : 1;
}
