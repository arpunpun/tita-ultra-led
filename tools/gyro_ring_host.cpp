// ============================================================================
//  gyro_ring_host.cpp — §180「深淵階梯色塊同心圓」**真碼** host 鉗
//  ----------------------------------------------------------------------------
//  直接編 `src/AeroGyro.cpp`（固件嗰檔本體），唔開第二份真相：假 466×466
//  framebuffer ＋假 ring port，然後用十條閘問實數。
//  ⚠ 唔准喺呢度重寫固件算式做判據：凡「期望值」一律由 **AeroGyro.h 嘅具名常數**派生
//    （兩段增益律／嵌套恒等／包絡半徑），抄死數就係第二份真相。
//  ⚠ 色值判據（⓪／⑦）一律由**渲染結果**攞，唔准抄 .cpp 嗰張表：抄表＝自己出卷自己答。
//
//  十條閘：
//    ⓪ 色賬     —— 盤上出現過嘅色：總數 20（4 張盤 × 5 層，全部互唔同值）、冇 0x0000、
//                    唔撞前景色
//    ① 包絡     —— 郁過嘅格一律喺外盤（偏心後）包絡之內
//    ② 前景     —— 前景墨（含擺喺核心盤上面嘅中央 hero）逐幀 hash 唔准變
//    ③ 鐵律 4   —— 單幀色數 ≤ 10（一張盤 5 格 ＋ 翻色半途先至有多）
//    ④ 推送治理 —— X 恆 0..465（§106g）；郁過嘅行必須俾 present 帶覆蓋
//    ⑤ 收斂     —— 六條形態路退場一律 residue=0 ＋ pending=0
//    ⑥ 口徑分工 —— vy 跟縱向、vx 跟橫向、互唔串線、兩段律、對角唔超鉗、幀距脫鈐
//    ⑥b §159    —— raw76 真值優先＋推算兜底（五條仲裁判詞，換內容唔准隨佢死）
//    ⑥c 常數    —— S 律 C0 接縫恒等 ＋ 嵌套閘恒等（唔使渲染，純食 .h）
//    ⑦ 嵌套     —— 沿位移軸一列：11 段、回文、五層齊、亮度嚴格跌入中心
//    ⑧ 確定性   —— 同劇本跑兩次逐幀哈希必相同
//    ⑨ 有嘢畫   —— 峰值亮格達標（逐條路各自嘅下限，理由見 PEAK_FLOOR_*）
//    ⑩ 增量成本 —— 穩態每幀落筆 0 格、isqrt 每幀 ≤ 1（鐵律 2 守門）
// ============================================================================
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "AeroGyro.h"

#if !HUD_AERO_GYRO
#error "host harness requires -DHUD_AERO_GYRO=1"
#endif

#define FB_N ((size_t)AG_SCREEN * AG_SCREEN)
// ① 外盤偏心後嘅包絡：外層視差最細（PAR0），位移上限就係嵌套閘嗰粒
#define ENV_R (AG_WELL_R_OUT + ((AG_WELL_PAR0_Q8 * AG_WELL_SHIFT_CAP_PX) >> 8) + 2)
#define ENV_R2 (ENV_R * ENV_R)                 // 全部平方比較，唔開根號
#define PEAK_FLOOR_WINDOW 3000                 // 細 slice 路：見下方「同幀 fresh 閘」帳
#define BAND_FLOOR_FULL 5                      // 全幀路：核心＋四條環帶全部要有墨
#define COLORS_PER_FRAME 10                    // ③ 單幀色數上限
#define COLORS_TOTAL 20                        // ⓪ 4 張盤 × 5 層，全部互唔同值先至係 20
#define ISQ_PER_FRAME_MAX 1                    // ⑩ 鐵律 2：gMag 逐幀只准開一次根號

// ----------------------------------------------------------------------------
// 假面板＋推送錄像（行距 466、圓心 233：同板一口徑）
// ----------------------------------------------------------------------------
static uint16_t g_fb[FB_N];
static uint16_t g_prev[FB_N];
static uint8_t  g_fg[FB_N];             // 1＝呢格係「前景墨」，唔計入 residue
static uint8_t  g_covered[AG_SCREEN];   // ④：本幀被推送帶覆蓋嘅行
static uint8_t  g_seen_col[1u << 16];   // ⓪：本模組落過筆嘅色（按 RGB565 索引）

static int  g_push_n = 0, g_push_bad_x = 0;
static int  g_push_y0 = 0, g_push_y1 = -1;
static int  g_push_min_rows = 1 << 30, g_push_max_rows = 0;
static long g_push_rows_sum = 0;        // present() 真推咗幾多行（推送賬嘅分母）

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
    printf("%-4s %-16s %s\n", ok ? "PASS" : "FAIL", name, detail ? detail : "");
    fflush(stdout);
    if (!ok) g_fail++;
}

static inline int iab(int v) { return v < 0 ? -v : v; }
static inline size_t idx(int x, int y) { return (size_t)y * AG_SCREEN + x; }
static inline int r2(int x, int y) {
    const int dx = x - AG_C, dy = y - AG_C;
    return dx * dx + dy * dy;                      // ①／⑨ 全部平方比較，唔開根號
}
static inline int well_r(int i) { return AG_WELL_R_OUT - i * AG_WELL_R_STEP; }
// ⑨ 環帶 id：4＝核心盤、0＝最外環帶、−1＝場外（用**幾何**半徑分帶，唔靠色表）
static int ag_band(int rr) {
    for (int i = AG_WELL_LAYERS - 1; i >= 0; i--)
        if (rr <= well_r(i) * well_r(i)) return i;
    return -1;
}
// ⑦ 「外亮內暗」用 RGB565 亮度（整數權重，唔使浮點）
static int lum565(uint16_t c) {
    const int r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
    return r * 77 + g * 151 + b * 28;
}

// ----------------------------------------------------------------------------
// 前景墨：假 D 檔版面（頂欄＋中央 hero＋底欄）＋兩條側帶。
//   ⚠ 唔准改用 AG 表內色做前景：本模組紀律係「同色最多誤擦一格、前景每幀由 LVGL 重畫」，
//     host 用同色就係自己出卷自己答。跨模組色值重疊由 tools/hud_simulator_v2.py 嘅
//     `field_palettes_vs_firmware()` 收（AG 已登記）。
// ----------------------------------------------------------------------------
static void paint_bar(int y0, int y1, int x0, int x1, uint16_t col) {
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) { g_fb[idx(x, y)] = col; g_fg[idx(x, y)] = 1; }
}
static void paint_foreground(void) {
    paint_bar(32, 82, 150, 315, 0xFFFF);           // 頂欄時鐘
    paint_bar(180, 286, 150, 315, 0xFFFF);         // 中央 hero：正正擺喺**核心盤**之上
    paint_bar(332, 412, 140, 325, 0x0528);         // 底欄（續航／功率）
    for (int y = 120; y < AG_SCREEN; y++) {        // 左右側帶：由屏外一路切過成個圓盤
        paint_bar(y, y, 8, 11, 0x0021);
        paint_bar(y, y, AG_SCREEN - 12, AG_SCREEN - 9, 0x0021);
    }
}

static long g_fg_expect_n = 0;
static uint32_t g_fg_expect_h = 0;

// ⑨ 全幀路亮格上限：**由本檔自己嘅前景 mask 現算**，唔准抄死常數。
//   ⚠ 舊寫法 `PEAK_FLOOR_FULL = 120000` 係從 π·224²≈157k 拍落嚟，但 `paint_foreground()`
//     四條 bar 正正切過成個圓盤（算得 41,573 格）⇒ 物理封頂 116,012（靜態圓心；偏心到盡
//     亦只 116,027）。基線過到閘係因為盤上有 5,055 格 stranded ink 俾 ink_stats 計做亮格
//     （121,067），即嗰條下限**只有靠留殘影先至過**——清走殘影就必然紅。
//   改成現算唔係放寬閘值：判詞同面板真相用同一份 mask，下限只可以「到頂」唔可以「超過到頂」。
//   `ignore_fg=true` 俾同一個圓盤**冇前景**時嘅格數，即係呢條上限嘅理論天花板（用嚟核
//     「扣咗前景」呢一步真係扣緊）；唔准拿 224²＝50,176 嗰類**方形**面積做比較——半徑平方
//     唔係面積，嗰條比較構造上永远紅（第一版就係抄錯呢度）。
static long full_ink_ceiling(bool ignore_fg) {
    const int r2out = AG_WELL_R_OUT * AG_WELL_R_OUT;
    long n = 0;
    for (int y = 0; y < AG_SCREEN; y++)
        for (int x = 0; x < AG_SCREEN; x++)
            if (r2(x, y) <= r2out && (ignore_fg || !g_fg[idx(x, y)])) n++;
    return n;
}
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

static long residue(void) {                       // 場自己嘅亮格（前景除外）
    long n = 0;
    for (size_t i = 0; i < FB_N; i++) if (g_fb[i] != 0 && !g_fg[i]) n++;
    return n;
}

// ③／⑨ 同一趟掃描：盤上本模組墨嘅環帶覆蓋＋單幀色數（線性小表去重，≤16 種就截）。
static void ink_stats(long* n_out, int* bkt_out, int* ncolors_out) {
    int bmap = 0, nc = 0;
    uint16_t seen[16];
    long n = 0;
    for (int y = 0; y < AG_SCREEN; y++)
        for (int x = 0; x < AG_SCREEN; x++) {
            const uint16_t v = g_fb[idx(x, y)];
            if (v == 0 || g_fg[idx(x, y)]) continue;
            n++;
            const int b = ag_band(r2(x, y));
            if (b >= 0) bmap |= 1 << b;
            bool dup = false;
            for (int k = 0; k < nc; k++) if (seen[k] == v) { dup = true; break; }
            if (!dup && nc < 16) seen[nc++] = v;
        }
    int c = 0;
    for (int k = 0; k < AG_WELL_LAYERS; k++) if (bmap & (1 << k)) c++;
    *n_out = n;
    *bkt_out = c;
    *ncolors_out = nc;
}

static uint32_t fb_hash(void) {
    uint32_t h = 2166136261u;
    const uint8_t* b = (const uint8_t*)g_fb;
    for (size_t i = 0; i < sizeof g_fb; i++) h = fg_mix(h, b[i]);
    return h;
}

// ⑤ 唔過嘅時候要講得出殘影喺邊、幾多粒——淨講一個數字收唔到口（只準讀 fb）。
static void dump_residue(long n) {
    int y0 = AG_SCREEN, y1 = -1, x0 = AG_SCREEN, x1 = -1, shown = 0;
    for (int y = 0; y < AG_SCREEN; y++)
        for (int x = 0; x < AG_SCREEN; x++) {
            const uint16_t v = g_fb[idx(x, y)];
            if (v == 0 || g_fg[idx(x, y)]) continue;
            if (y < y0) y0 = y;
            if (y > y1) y1 = y;
            if (x < x0) x0 = x;
            if (x > x1) x1 = x;
            if (shown < 6) {
                printf("    殘影 #%d (%d,%d) col=%04x r2=%d（包絡 r2<=%d）\n", shown + 1, x, y,
                       v, r2(x, y), ENV_R2);
                shown++;
            }
        }
    printf("    共 %ld 格｜包圍盒 x %d..%d、y %d..%d\n", (long)n, x0, x1, y0, y1);
}

// ----------------------------------------------------------------------------
// 逐幀計數（跨劇本累計）
// ----------------------------------------------------------------------------
struct Audit {
    long disc_bad = 0;          // ①：郁咗但喺包絡之外嘅格數
    int  disc_x = -1, disc_y = 0;
    long fg_bad = 0;            // ②：前景畀人郁過嘅幀數
    long miss_rows = 0;         // ④：郁咗但冇推嘅行數
    int  miss_row = -1;
    int  max_colors = 0;        // ③：單幀色數峰值
    long writes = 0;            // ⑩：跨劇本落筆格數總和
    int  frames = 0, pushes = 0;
    int  isq_max = 0;           // ⑩：單幀 isqrt 峰值（有落筆嘅幀先計）
};
static Audit g_a;
static uint32_t g_run_hash = 0;      // ⑧：逐幀 fb 哈希串連
static long g_run_peak = 0;          // ⑨：本劇本繪製段嘅盤上亮格峰值
static int g_run_peak_bkt = 0;       // ⑨：同一幀嘅環帶覆蓋數

// mode 0 = flush 全幀順風車／1 = 閒置 present() 補推／2 = LVGL 脏區細 slice 連環
//          ／3 = 板上真實混行（奇數幀細 slice、偶數幀 present）
//   ⚠ mode 2 單獨跑**唔會**收斂，亦唔應該要求佢收斂：成場跨晒 466 行，比任何細 slice
//     都長，「成件未擦晒就留低 drawn 等下一刀」會一直擋住新筆。板上嘅收斂保證嚟自
//     present()（佢條帶係照「待擦 ∪ 待畫」計）⇒ mode 2 嘅判詞係「延後但唔漏」：
//     轉用 present 退場之後 residue 必返 0。
//   ⚠ ⑨ 嘅亮格下限因此要**逐條路各自計**：同幀 fresh 閘令細 slice 每幀只有第一格
//     window 落到筆（之後同幀直接早退）⇒ 要求佢哋鋪满成場就係出假題。板上靠 present
//     每幀補成個帶，故呢條路只證「唔漏」，成本帳一律睺 present 嗰條。
static void run_frame(uint8_t gear, int8_t rl, int8_t rr, uint32_t t_ms,
                      int mode, int slice_step, int f) {
    memcpy(g_prev, g_fb, sizeof g_fb);
    AeroGyro::updateTelemetry(gear, t_ms, rl, rr);

    const int smode = (mode == 3) ? ((f & 1) ? 2 : 1) : mode;
    if (smode == 0) {
        AeroGyro::composite(g_fb, 0, AG_SCREEN - 1);
    } else if (smode == 1) {
        if (AeroGyro::present(t_ms)) g_a.pushes++;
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
    const uint32_t wr = AeroGyro::drainPixelStat();
    const uint32_t isq = AeroGyro::drainIsqrtCalls();
    g_a.writes += wr;
    if (wr > 0 && (int)isq > g_a.isq_max) g_a.isq_max = (int)isq;

    for (int y = 0; y < AG_SCREEN; y++)
        for (int x = 0; x < AG_SCREEN; x++) {
            if (g_fb[idx(x, y)] == g_prev[idx(x, y)]) continue;   // 只問「本幀郁過嘅格」
            if (g_fg[idx(x, y)]) continue;
            if (r2(x, y) > ENV_R2) {                              // ① 包絡閘
                g_a.disc_bad++;
                if (g_a.disc_x < 0) { g_a.disc_x = x; g_a.disc_y = y; }
            } else if (g_fb[idx(x, y)] != 0) {
                g_seen_col[g_fb[idx(x, y)]] = 1;                  // ⓪ 色賬（只記新墨）
            }
        }
    if (!fg_intact()) g_a.fg_bad++;                               // ② 前景保護

    if (smode == 1) {                                             // ④ 推送覆蓋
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
    int bkt = 0, nc = 0;
    ink_stats(&ink, &bkt, &nc);                                   // ③／⑨
    if (nc > g_a.max_colors) g_a.max_colors = nc;
    if (ink > g_run_peak) { g_run_peak = ink; g_run_peak_bkt = bkt; }
    else if (ink == g_run_peak && bkt > g_run_peak_bkt) g_run_peak_bkt = bkt;
    //   哈希只串連 fb 逐幀值（唔准混入全局幀數：兩条劇本幀數必定唔同 ⇒ 恒 FAIL 捉唔到嘢）
    g_run_hash = fg_mix(g_run_hash ^ fb_hash(), 0x9E3779B9u);
}

// ----------------------------------------------------------------------------
// 劇本：D 檔建場（0 G）→ 全油門＋彎道（紅金／大位移）→ 回收（綠）→ 回中（青）
//        → 切 P 退場等收口。in_peak 縮細就係「半途硬切」（建場未滿就 exit，最難嗰種）。
// ----------------------------------------------------------------------------
struct Outcome { long residue = 0; int pending = 0; uint32_t hash = 0; long peak = 0; int peak_bkt = 0; };
struct Path { const char* name; int mode, step, in_peak, exit_mode; };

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
    for (; f < 70; f++)                                    // 入場＋建場 ~2.3 s（0 G 靜場）
        run_frame('D', 0, 0, t, mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < in_peak; k++, f++)                 // 全油門＋彎道（紅金／大橫 G）
        run_frame('D', 40, 35, t, mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < 40; k++, f++)                      // 回收（綠／負縱 G）
        run_frame('D', -20, 0, t, mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < 40; k++, f++)                      // 回中（青）
        run_frame('D', 0, 0, t, mode, slice_step, f), t += (uint32_t)step;
    o.peak = g_run_peak;                                   // ⑨ 有嘢畫（繪製段峰值）
    o.peak_bkt = g_run_peak_bkt;
    for (int k = 0; k < 20; k++, f++)                      // 切 P：level 逐步退
        run_frame('P', 0, 0, t, exit_mode, slice_step, f), t += (uint32_t)step;
    for (int k = 0; k < 160; k++, f++)                     // 等殘影擦清
        run_frame('P', 0, 0, t, exit_mode, slice_step, f), t += (uint32_t)step;
    o.residue = residue();
    o.pending = AeroGyro::pendingDrawn();
    o.hash = g_run_hash;
    return o;
}

// ----------------------------------------------------------------------------
// ⑥ 只食 getter，唔碰 fb——「橫 G 只推 X／縱 G 只推 Y／|G| 只翻色」呢條分工要可以用數
//   對帳。建場要 ~2 s 先有物理值（level==0 時早退），故每種刻度跑足先讀。
//   ⚠ 判詞一律**符號中立**：`AG_LAT_SIGN` 本身就係未收口嘅 A/B 旋鈕，寫死符號＝閘食住答案出卷。
// ----------------------------------------------------------------------------
struct Probe { int vx, vy, fam, level; };
static Probe probe_g(int8_t rl, int8_t rr, int frames, int step_ms) {
    AeroGyro::init();
    AeroGyro::attach(&s_port);
    uint32_t t = 1000u;
    for (int f = 0; f < frames; f++) {
        AeroGyro::updateTelemetry('D', t, rl, rr);
        t += (uint32_t)step_ms;
    }
    Probe p;
    p.vx = AeroGyro::shiftX();
    p.vy = AeroGyro::shiftY();
    p.fam = AeroGyro::family();
    p.level = AeroGyro::level();
    return p;
}

// ⑥b 專用：同一條探針，但每幀喺 updateTelemetry **之前**餵一份推算兜底（接線口徑＝先 set 後 update）。
//   el/er 回報仲裁**之後**嘅目標 Q8（[AG] 嗰兩欄印嘅係 el·15/128，即返喺 tic）。
struct ProbeFb { Probe p; int el, er; };
static ProbeFb probe_fb(int8_t rl, int8_t rr, int8_t fl, int8_t fr,
                        uint8_t gear, int frames, int step_ms) {
    AeroGyro::init();
    AeroGyro::attach(&s_port);
    uint32_t t = 1000u;
    for (int f = 0; f < frames; f++) {
        AeroGyro::set_g_fallback(fl, fr);
        AeroGyro::updateTelemetry(gear, t, rl, rr);
        t += (uint32_t)step_ms;
    }
    ProbeFb o;
    o.p.vx = AeroGyro::shiftX();
    o.p.vy = AeroGyro::shiftY();
    o.p.fam = AeroGyro::family();
    o.p.level = AeroGyro::level();
    o.el = AeroGyro::effLonQ8();
    o.er = AeroGyro::effLatQ8();
    return o;
}

// tic → 固件同一條刻度換算（raw76 int8 tic，÷30≈G）。呢度只係**輸入嘅單位**，唔係 S 律。
static int q8_of_tic(int t) { return (t * AG_ACCEL_NUM_Q8) / AG_ACCEL_DEN; }
// ⑥c 兩段律嘅期望 |v|（純由 .h 常數派生：140 px/G 至接縫，之上 55 px/G ＋ bias，鉗 103）
static int s_expect_px(int q8) {
    int s_q8 = (q8 <= AG_GAIN_SEAM_Q8) ? (AG_GAIN_LO_PX_PER_G * q8)
                                       : (AG_GAIN_HI_PX_PER_G * q8 + AG_GAIN_HI_BIAS_Q8);
    const int cap_q8 = AG_WELL_SHIFT_CAP_PX * 256;
    if (s_q8 > cap_q8) s_q8 = cap_q8;
    return s_q8 >> 8;
}

// ⑦ 沿位移軸一列（vx=0 ⇒ 五個圓心全喺 x=AG_C 呢條鉛直線上）：讀出「色段序列」。
//   回文 ⇒ 圓心對齊；2·層數＋1 段 ⇒ 嵌套冇塌；亮度嚴格跌入中心 ⇒ 外亮內暗。
static int probe_nesting(int8_t rl, uint16_t* seq, int max_runs) {
    memset(g_fb, 0, sizeof g_fb);
    memset(g_fg, 0, sizeof g_fg);
    AeroGyro::init();
    AeroGyro::attach(&s_port);
    uint32_t t = 1000u;
    for (int f = 0; f < 120; f++) {                        // 建場 16 級＋G 收斂
        AeroGyro::updateTelemetry('D', t, rl, 0);
        t += 33u;
    }
    AeroGyro::composite(g_fb, 0, AG_SCREEN - 1);
    int n = 0;
    for (int y = 0; y < AG_SCREEN; y++) {
        const uint16_t v = g_fb[idx(AG_C, y)];
        if (n > 0 && seq[n - 1] == v) continue;            // 併同段
        if (n >= max_runs) return -1;
        seq[n++] = v;
    }
    return n;
}

int main(void) {
    char b[640];
    printf("=== AeroGyro（§180 深淵階梯色塊同心圓）真碼 host 驗收 ===\n");
    printf("面板 %dx%d 圓心 %d｜盤 r %d−%d·i（%d 層）｜視差 Q8 %d/%d/%d/%d/%d｜"
           "包絡 r<=%d｜S 律 %d px/G ≤ 接縫 Q8 %d、之上 %d px/G＋bias %d｜鉗 %d px｜"
           "建場 %d 級×%d 行｜翻檔 %d/%d/%d（退 %d）\n\n",
           AG_SCREEN, AG_SCREEN, AG_C, AG_WELL_R_OUT, AG_WELL_R_STEP, AG_WELL_LAYERS,
           AG_WELL_PAR0_Q8, AG_WELL_PAR1_Q8, AG_WELL_PAR2_Q8, AG_WELL_PAR3_Q8,
           AG_WELL_PAR4_Q8, ENV_R, AG_GAIN_LO_PX_PER_G, AG_GAIN_SEAM_Q8,
           AG_GAIN_HI_PX_PER_G, AG_GAIN_HI_BIAS_Q8, AG_WELL_SHIFT_CAP_PX,
           AG_LEVELS, AG_STAGE_ROWS, AG_REGEN_Q8, AG_THRUST_Q8,
           AG_G2_GOLD_ON_Q16, AG_G2_GOLD_OFF_Q16);

    // —— ⑥ 口徑分工 ——
    {
        const int8_t lons[] = { -45, -30, -15, 0, 15, 30, 45 };
        const int nl = (int)(sizeof lons / sizeof lons[0]);
        bool vy_mono = true, lat_zero = true, cap_ok = true;
        int vmin = 1 << 30, vmax = -(1 << 30), prev_vy = -(1 << 30);
        for (int i = 0; i < nl; i++) {
            const Probe p = probe_g(lons[i], 0, 90, 33);
            if (i > 0 && p.vy < prev_vy) vy_mono = false;
            prev_vy = p.vy;
            if (p.vy < vmin) vmin = p.vy;
            if (p.vy > vmax) vmax = p.vy;
            if (p.vx != 0) lat_zero = false;               // rr=0 ⇒ 構造上唔准有橫向位移
            if (iab(p.vy) > AG_WELL_SHIFT_CAP_PX) cap_ok = false;
        }
        const Probe c0 = probe_g(0, 0, 90, 33);
        const Probe lp = probe_g(0, 15, 90, 33), lm = probe_g(0, -15, 90, 33);
        const Probe hp = probe_g(0, 35, 90, 33), hm = probe_g(0, -35, 90, 33);
        const bool vy_frozen = (lp.vy == c0.vy && lm.vy == c0.vy &&
                                hp.vy == c0.vy && hm.vy == c0.vy);
        const bool vx_sym = (lp.vx == -lm.vx && lp.vx != 0);            // 整數點：嚴格 ±
        const bool mag_mono = (iab(hp.vx) > iab(lp.vx) && iab(lp.vx) > iab(c0.vx) &&
                               iab(hm.vx) == iab(hp.vx) && iab(lm.vx) == iab(lp.vx));
        const bool polarity = ((AG_LAT_SIGN > 0) ? (lp.vx < 0) : (lp.vx > 0));
        for (int i = 0; i < 4; i++) {
            const Probe p = (i == 0) ? lp : (i == 1) ? lm : (i == 2) ? hp : hm;
            if (iab(p.vx) > AG_WELL_SHIFT_CAP_PX) cap_ok = false;       // 過鉗即爆嵌套
        }
        //   兩段律：逐 tic 對期望 |vy|（容差 1 px＝固件嗰邊 >>16 向下取整，構造性量化）
        const int8_t law_tics[] = { 3, 8, 15, 30, 45 };
        const int nlaw = (int)(sizeof law_tics / sizeof law_tics[0]);
        bool law_ok = true;
        int law_worst = 0;
        for (int i = 0; i < nlaw; i++) {
            const Probe p = probe_g(law_tics[i], 0, 90, 33);
            const int exp = s_expect_px(q8_of_tic(law_tics[i]));
            const int d = iab(iab(p.vy) - exp);
            if (d > law_worst) law_worst = d;
            if (d > 1) law_ok = false;
        }
        //   對角 G 唔准超位移（S 只食 gMag ⇒ 兩軸合成照住嵌套閘）
        const Probe dg = probe_g(28, 28, 90, 33);
        const int dg_mag2 = dg.vx * dg.vx + dg.vy * dg.vy;
        const bool diag_ok = (dg.vx != 0 && dg.vy != 0 &&
                              dg_mag2 <= (AG_WELL_SHIFT_CAP_PX + 1) * (AG_WELL_SHIFT_CAP_PX + 1));
        // |G| 由細到大：fam 唔准回落（0 青→2 紫→3 紅金；1 綠只属於回收嗰格）
        const Probe a1 = probe_g(15, 0, 90, 33), a2 = probe_g(20, 20, 90, 33),
                    a3 = probe_g(40, 40, 90, 33), a4 = probe_g(27, 27, 90, 33);
        const bool fam_mono = (c0.fam == 0 && a1.fam >= c0.fam && a2.fam >= a1.fam &&
                               a4.fam >= a2.fam && a3.fam == 3);
        const Probe rg = probe_g(-20, 0, 90, 33);           // 回收 ⇒ 綠（閘喺縱向負號）
        // 幀距脫鈐：同 (rl,rr) 用唔同 dt／幀數跑，穩定後形態必須一致
        const Probe da = probe_g(30, 25, 90, 33), db = probe_g(30, 25, 30, 100);
        const bool decoupled = (da.vx == db.vx && da.vy == db.vy && da.fam == db.fam);
        snprintf(b, sizeof b, "vy %d..%d px 跟 rl 單調=%s｜rr 時 vy 凍結=%s｜"
                              "vx(±0.5G)=%d/%d ±對稱=%s｜|vx|@0,0.5,1.17G=%d,%d,%d 隨|rr|爬=%s｜"
                              "極性跟 AG_LAT_SIGN=%s｜兩段律 worst=%d px（閘 ≤1）｜對角(28,28)=(%d,%d)"
                              "唔超鉗=%s｜回收 fam=%d｜翻檔唔回落=%s｜rr=0 時 vx=0=%s｜"
                              "|v|≤%d=%s｜幀距脫鈐=%s",
                 vmin, vmax, vy_mono ? "OK" : "錯", vy_frozen ? "OK" : "錯",
                 lp.vx, lm.vx, vx_sym ? "OK" : "錯",
                 iab(c0.vx), iab(lp.vx), iab(hp.vx), mag_mono ? "OK" : "錯",
                 polarity ? "OK" : "錯", law_worst, dg.vx, dg.vy, diag_ok ? "OK" : "錯",
                 rg.fam, fam_mono ? "OK" : "錯", lat_zero ? "OK" : "錯",
                 AG_WELL_SHIFT_CAP_PX, cap_ok ? "OK" : "錯", decoupled ? "OK" : "錯");
        check(vy_mono && vy_frozen && vx_sym && mag_mono && polarity && law_ok &&
                  diag_ok && fam_mono && lat_zero && cap_ok && decoupled && rg.fam == 1,
              "⑥ 口徑分工", b);
    }

    // —— ⑥c 兩條**常數層**恒等（S 律 C0 連續 ＋ 嵌套閘；唔使渲染，純食 .h 嗰粒粒）——
    {
        const int lo_seam = AG_GAIN_LO_PX_PER_G * AG_GAIN_SEAM_Q8;
        const int hi_seam = AG_GAIN_HI_PX_PER_G * AG_GAIN_SEAM_Q8 + AG_GAIN_HI_BIAS_Q8;
        const int gap = ((AG_WELL_PAR4_Q8 - AG_WELL_PAR3_Q8) * AG_WELL_SHIFT_CAP_PX) >> 8;
        snprintf(b, sizeof b, "接縫 %d·%d=%d vs %d·%d＋%d=%d（C0 連續⇒差值必 0）｜"
                              "嵌套 (%d−%d)·%d>>8=%d px < 半徑距 %d px｜顯示鉗 %d Q8＝1.5 G",
                 AG_GAIN_LO_PX_PER_G, AG_GAIN_SEAM_Q8, lo_seam, AG_GAIN_HI_PX_PER_G,
                 AG_GAIN_SEAM_Q8, AG_GAIN_HI_BIAS_Q8, hi_seam,
                 AG_WELL_PAR4_Q8, AG_WELL_PAR3_Q8, AG_WELL_SHIFT_CAP_PX, gap,
                 AG_WELL_R_STEP, AG_DISP_CEIL_Q8);
        check(lo_seam == hi_seam && gap < AG_WELL_R_STEP, "⑥c 常數恒等", b);
    }

    // —— ⑥b §159「raw76 真值優先＋推算兜底」（板上已證，唔准隨模組換內容而死）——
    //   ① 冇兜底 ⇒ 形態同 probe_g 逐字一致（構造上零回歸）；
    //   ② raw76 聽得見 ⇒ 兜底再大都唔准上位；③ raw76 耳背 ⇒ 兜底必須頂上，而且頂落嘅
    //   形態等於「raw 直接俵呢個值」；④ 一次取大 ⇒ 相加／平均全部違反；
    //   ⑤ 退 D ⇒ 仲裁簿記同跟隨器一齊歸零（唔准留低一段陳舊推算）。
    {
        const ProbeFb base = probe_fb(0, 0, 0, 0, 'D', 90, 33);
        const Probe g0 = probe_g(0, 0, 90, 33);
        const bool no_fb_same = (base.p.vx == g0.vx && base.p.vy == g0.vy &&
                                 base.p.fam == g0.fam);
        //   ⚠ 呢度 fb_lat 必鬚係 0：本條只問「縱向 raw 贏唔贏到 fb」。餵 fb_lat=45 時橫向
        //     構造上一定由兜底上位（raw_lat=0 < AG_FB_MIN_Q8），而 S 係 gMag 嘅**徑向**增益
        //     ⇒ gMag 变大 ⇒ 同一條律必然把 vy 壓细（實測 32 vs 48）。嗰個 32 係**出題唔純**，
        //     唔係仲裁錯；用家裁決＝修輸入，唔准動 gMag 公式。
        const ProbeFb rawWins = probe_fb(15, 0, 45, 0, 'D', 90, 33);    // raw 15 贏 fb 45（純縱向）
        const ProbeFb rawOnly = probe_fb(15, 0, 0, 0, 'D', 90, 33);
        const bool raw_priority = (rawWins.p.vy == rawOnly.p.vy && rawWins.el == rawOnly.el);
        const ProbeFb fbLon = probe_fb(0, 0, 45, 0, 'D', 90, 33);       // 縱向耳背 ⇒ 兜底上位
        const ProbeFb direct = probe_fb(45, 0, 0, 0, 'D', 90, 33);
        const bool fb_lifts = (fbLon.p.vy == direct.p.vy && fbLon.p.vy != base.p.vy);
        const ProbeFb fbLat = probe_fb(0, 0, 0, 45, 'D', 90, 33);       // 橫向耳背 ⇒ vx 有數
        const bool lat_fb_lifts = (iab(fbLat.p.vx) > iab(base.p.vx));
        const bool eff_units = (base.el == 0 && base.er == 0 &&
                                fbLon.el == 45 * AG_ACCEL_NUM_Q8 / AG_ACCEL_DEN &&
                                rawWins.el == 15 * AG_ACCEL_NUM_Q8 / AG_ACCEL_DEN &&
                                fbLat.er == 45 * AG_ACCEL_NUM_Q8 / AG_ACCEL_DEN);
        // 退 D：先食住真值＋兜底跑足 D，再切 P 跑過拆場（16 級 ÷ 8 級/s = 2.0 s ⇒ 120 格夠）
        //   ⚠ 呢段唔准用 probe_fb（佢每次 init ⇒ 量唔到「退場清唔清到跟隨器＋簿記」）。
        AeroGyro::init();
        AeroGyro::attach(&s_port);
        {
            uint32_t t = 1000u;
            for (int f = 0; f < 90; f++) {
                AeroGyro::set_g_fallback(60, 60);
                AeroGyro::updateTelemetry('D', t, 45, 45);
                t += 33u;
            }
            for (int f = 0; f < 140; f++) {
                AeroGyro::set_g_fallback(60, 60);
                AeroGyro::updateTelemetry('P', t, 45, 45);
                t += 33u;
            }
        }
        const bool off_clean = (AeroGyro::level() == 0 && AeroGyro::shiftX() == 0 &&
                                AeroGyro::shiftY() == 0 && AeroGyro::effLonQ8() == 0 &&
                                AeroGyro::effLatQ8() == 0 && AeroGyro::gLonQ8() == 0 &&
                                AeroGyro::gLatQ8() == 0 && AeroGyro::family() == 0);
        snprintf(b, sizeof b, "冇兜底=舊形態=%s｜raw15 贏 fb45=%s｜唔相加(vy=%d,期望%d)｜"
                              "fb 頂落=直接餵=%s｜橫向 fb 推 vx=%d｜el/er 刻度=%d/%d/%d｜"
                              "退 D 全部歸零=%s",
                 no_fb_same ? "OK" : "錯", raw_priority ? "OK" : "錯", rawWins.p.vy,
                 s_expect_px(q8_of_tic(15)), fb_lifts ? "OK" : "錯", fbLat.p.vx,
                 fbLon.el, rawWins.el, fbLat.er, off_clean ? "OK" : "錯");
        check(no_fb_same && raw_priority && fb_lifts && lat_fb_lifts && eff_units && off_clean,
              "⑥b §159 仲裁", b);
    }

    // —— 六條形態路：⑤ 收斂／⑨ 亮格／① 包絡／② 前景／③ 色數 全部跨劇本累計 ——
    {
        static const Path paths[] = {
            { "全幀flush",     0, 0,  90, 0 },
            { "閒置present",   1, 0,  90, 1 },
            { "板上混行",       3, 16, 90, 1 },
            { "細slice延後",    2, 16, 90, 1 },
            { "半途切slice",    2, 7,  90, 1 },
            { "建場中途硬切",   0, 0,   8, 0 },
        };
        const int np = (int)(sizeof paths / sizeof paths[0]);
        //   上限用现算：mask 每條路都係同一份 ⇒ 喺跑路之前扮一次前景攞帳（run_scenario 自己
        //   會 memset＋重畫，呢次唔會漏落任何一條路嘅面板）。
        paint_foreground();
        const long ceiling_full = full_ink_ceiling(false);
        const long disc_cells = full_ink_ceiling(true);
        memset(g_fg, 0, sizeof g_fg);
        long worst_residue = 0;
        int worst_pending = 0, nfull = 0;
        for (int i = 0; i < np; i++) {
            const Outcome o = run_scenario(paths[i].mode, paths[i].step, paths[i].in_peak,
                                           paths[i].exit_mode);
            const bool full = (paths[i].mode == 0 || paths[i].mode == 1);
            const long floor = full ? ceiling_full : PEAK_FLOOR_WINDOW;
            const int bfloor = full ? BAND_FLOOR_FULL : 1;
            if (o.residue > worst_residue) worst_residue = o.residue;
            if (o.pending > worst_pending) worst_pending = o.pending;
            if (o.peak >= floor && o.peak_bkt >= bfloor) nfull++;
            printf("     [%s] residue=%ld pending=%d peak=%ld/%ld px 環帶=%d/5 hash=%08x\n",
                   paths[i].name, o.residue, o.pending, o.peak, floor, o.peak_bkt,
                   (unsigned)o.hash);
            if (o.residue > 0) dump_residue(o.residue);
        }
        snprintf(b, sizeof b, "六條路 residue=%ld pending=%d（都要 0）｜亮格達標 %d/6 條"
                              "（全幀下限＝mask 現算 %ld／圓盤理論天花板 %ld＋環帶 %d、"
                              "window 路下限 %d）",
                 worst_residue, worst_pending, nfull, ceiling_full, disc_cells,
                 BAND_FLOOR_FULL, PEAK_FLOOR_WINDOW);
        check(worst_residue == 0 && worst_pending == 0 && nfull == np && ceiling_full > 0
              && ceiling_full < disc_cells, "⑤⑨ 收斂＋有嘢畫", b);
    }

    // —— ⑧ 確定性：同一劇本跑兩次，逐幀哈希必相同（s_fade_acc 放函數內 static 就會露馅）——
    {
        const Outcome a = run_scenario(1, 0, 90, 1);
        const Outcome c = run_scenario(1, 0, 90, 1);
        snprintf(b, sizeof b, "hash %08x vs %08x（同路徑必逐字相同）｜residue %ld/%ld",
                 (unsigned)a.hash, (unsigned)c.hash, a.residue, c.residue);
        check(a.hash == c.hash && a.residue == 0 && c.residue == 0, "⑧ 確定性", b);
    }

    // —— ⑩ 穩態成本：G 收斂之後「圓心冇郁 ⇒ 零格零推送」（呢條先係增量設計嘅全部意義）——
    {
        memset(g_fb, 0, sizeof g_fb);
        memset(g_fg, 0, sizeof g_fg);
        AeroGyro::init();
        AeroGyro::attach(&s_port);
        paint_foreground();
        fg_measure();
        uint32_t t = 1000u;
        long w = 0;
        int pushes = 0, maxw = 0, isq_max = 0;
        for (int f = 0; f < 260; f++) {
            AeroGyro::updateTelemetry('D', t, 20, 15);
            const uint32_t isq = AeroGyro::drainIsqrtCalls();
            const bool pushed = AeroGyro::present(t);
            const uint32_t wr = AeroGyro::drainPixelStat();
            if (f >= 200) {                        // 頭 200 格＝建場＋EMA 收斂，唔計
                w += wr;
                if (pushed) pushes++;
                if ((int)wr > maxw) maxw = (int)wr;
                if ((int)isq > isq_max) isq_max = (int)isq;
            }
            t += 33u;
        }
        snprintf(b, sizeof b, "穩態 60 格：落筆共 %ld 格（單幀峰值 %d）｜present 真推 %d 次｜"
                              "isqrt 單幀峰值 %d（閘 ≤%d）｜lvl=%d vx=%d vy=%d fam=%d",
                 w, maxw, pushes, isq_max, ISQ_PER_FRAME_MAX, AeroGyro::level(),
                 AeroGyro::shiftX(), AeroGyro::shiftY(), AeroGyro::family());
        check(w == 0 && pushes == 0 && isq_max <= ISQ_PER_FRAME_MAX && fg_intact(),
              "⑩ 增量成本", b);
    }

    // —— ①②③④ 跨劇本總帳 ——
    {
        snprintf(b, sizeof b, "frames=%d pushes=%d｜包絡越界=%ld 格｜前景被郁=%ld 幀｜"
                              "郁咗冇推=%ld 行｜單幀色數峰值=%d（閘 ≤%d）｜推送帶 %d..%d 行、均 %.1f 行｜"
                              "推送 X 唔全寬=%d 次",
                 g_a.frames, g_a.pushes, g_a.disc_bad, g_a.fg_bad, g_a.miss_rows,
                 g_a.max_colors, COLORS_PER_FRAME, g_push_min_rows, g_push_max_rows,
                 g_push_n ? (double)g_push_rows_sum / (double)g_push_n : 0.0,
                 g_push_bad_x);
        if (g_a.disc_x >= 0) printf("     首格越界：(%d,%d)\n", g_a.disc_x, g_a.disc_y);
        if (g_a.miss_row >= 0) printf("     首條漏推行：%d\n", g_a.miss_row);
        check(g_a.disc_bad == 0 && g_a.fg_bad == 0 && g_a.miss_rows == 0 &&
                  g_a.max_colors <= COLORS_PER_FRAME && g_push_bad_x == 0,
              "①②③④ 落筆/前景/推送", b);
    }

    // —— ⓪ 色賬：色值全部由渲染結果攞（唔准抄 .cpp 嗰張表做判據）——
    {
        int total = 0;
        for (int c = 1; c < (1 << 16); c++) if (g_seen_col[c]) total++;   // c==0 係「冇墨」
        const uint16_t fg_cols[] = { 0xFFFF, 0x0528, 0x0021 };
        int clash = 0;
        for (int i = 0; i < 3; i++) if (g_seen_col[fg_cols[i]]) clash++;
        snprintf(b, sizeof b, "本模組落過筆嘅色 %d 格（4 張盤×%d 層＝%d）｜純黑 0 格（索引由 1 起）｜"
                              "撞前景色 %d 格｜DRAM 池 %d B",
                 total, AG_WELL_LAYERS, COLORS_TOTAL, clash, AeroGyro::poolBytes());
        printf("     盤上色值：%04x", 0);
        for (int c = 0, shown = 0; c < (1 << 16) && shown < 24; c++)
            if (g_seen_col[c]) { printf(" %04x", c); shown++; }
        printf("\n");
        check(total == COLORS_TOTAL && clash == 0, "⓪ 色賬", b);
    }

    // —— ⑦ 嵌套：沿位移軸一列必係「回文＋五層齊＋亮度嚴格跌入中心」——
    {
        uint16_t seq[32];
        const int n = probe_nesting(8, seq, 32);
        const int want = 2 * AG_WELL_LAYERS + 1;
        bool pal = (n == want);
        for (int i = 0; pal && i < n; i++) if (seq[i] != seq[n - 1 - i]) pal = false;
        const bool ends_black = (n > 0 && seq[0] == 0 && seq[n - 1] == 0);
        int nz = 0;
        for (int i = 0; i < n; i++) if (seq[i] != 0) nz++;
        const int mid = n / 2;
        bool mono_in = (n == want);
        for (int i = 1; mono_in && i < mid; i++)
            if (!(lum565(seq[i]) > lum565(seq[i + 1]))) mono_in = false;
        snprintf(b, sizeof b, "段數=%d（五層回文必 %d）｜回文=%s｜兩端係黑=%s｜非黑段=%d（必 %d）｜"
                              "亮度跌入中心=%s｜序列=%04x %04x %04x %04x %04x %04x",
                 n, want, pal ? "OK" : "錯", ends_black ? "OK" : "錯", nz,
                 2 * AG_WELL_LAYERS - 1, mono_in ? "OK" : "錯",
                 seq[0], seq[1], seq[2], seq[3], seq[4], seq[5]);
        check(pal && ends_black && nz == 2 * AG_WELL_LAYERS - 1 && mono_in, "⑦ 嵌套", b);
    }

    printf("\nDRAM 池（AeroGyro::poolBytes）= %d B｜跨劇本落筆 %ld 格／%d 幀｜FAIL %d 條\n",
           AeroGyro::poolBytes(), (long)g_a.writes, g_a.frames, g_fail);
    return g_fail == 0 ? 0 : 1;
}
