// CyberStarfield.cpp — 平行剪切場「warp rain」（逐幀路徑零浮點／零 malloc／零 LVGL 物件）。
// 口徑與設計理由見 CyberStarfield.h 檔頭；本檔只寫實現。
#include "CyberStarfield.h"

#if HUD_CYBERSTAR

#include <stddef.h>                 // size_t（成條透視路徑刪走之後舊 <string.h> 嗰份唔再遞俾）
#include "esp_attr.h"
#include "HudSincos.h"              // hud_clampi（全倉一份鉗值；弦表冇人引用 ⇒ --gc-sections 照丟）

// 冇透視投影（z／焦距／反推出生半徑／消失點偏移全部冇）⇒ 逐幀得移位＋一次除法，丝＝豈列＋整數剪切。

// 16 級實色 LUT（鐵律 4：查表即色、冇混合）；索引 0＝最暗、15＝最亮。
// [紅線] 地基唔准降返落「從純黑無感浮現」嗰三格（最低格為「底唔准黑到睇唔到」而設）。
// [紅線] self-erase 認「上幀色 ＋ 上幀表號 plut」⇒ 兩表同值格都唔會互相擦錯。
//     表長必須 == CS_LEVELS（static_assert 鎖死）。
static DRAM_ATTR uint16_t s_lut_cyan[CS_LEVELS] = {
    0x02CC, 0x032D, 0x036F, 0x03D0, 0x0431, 0x0492, 0x04D4, 0x0535,
    0x0596, 0x05F7, 0x0639, 0x069A, 0x16FB, 0x275C, 0x379E, 0x47FF
};
static DRAM_ATTR uint16_t s_lut_hot[CS_LEVELS] = {
    0x3061, 0x3081, 0x38A2, 0x40C2, 0x48E3, 0x5103, 0x6124, 0x6944,
    0x7965, 0x8985, 0x99C6, 0xA9E6, 0xBA87, 0xD348, 0xE4ED, 0xFE92
};
static_assert(CS_LEVELS == 16, "LUTs are 16-entry by construction");

// 粒子池（DRAM 靜態；鐵律 5）。每粒三樣幾何：頭列 x_q8（累積橫漂、恒跟 |dy|·shear/256）、頭行 y_q8（每幀 +vy·dt·dq）、深度 dq；其餘形態單調推出。
// [紅線] self-erase 憑據：shadow buffer 係持久鏡像（hudRingFb＝s_panelShadow），LVGL 只重繪髒區
//   ⇒ 舊星像素永遠留低、黑像素閘又令新墨畫唔過舊星頭上＝條碼堆積係構造問題唔係調參問題。
// [紅線] 存嘅係「繪製輸入」（頭位／丝長／線寬／亮度級／表號／剪切）而唔係色值：cs_stroke 係輸入→色
//   嘅純函數，浮動源（s_level／s_hot／L／shear）喺落筆嗰幀 capture⇒擦除嗰幀重算必得同色。
// [紅線] 唔准喺擦除嗰幀讀任何會郁嘅全域狀態。pshear 必存**逐粒**值：全域跨幀變⇒斜線每列擦錯一位＝永遠留渣。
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
    // 上幀行進方向 sgn（±1）憑證：丝條由頭向後排，擦除要知上幀丝係向上定向下伸。
    //   ⚠ 丝條幾何同時食 shear 同 sgn；flow_sgn 一跨幀反號而擦除讀本幀值就會擦走隔籬一格＝永遠留渣。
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

// 工具：全整數、全無分支炸裂。
static inline uint32_t cs_rng32(void) {
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;
    return s_rng;
}

// 鉗值本體已合併去 HudSincos.h（CF／BG 同一份）；呢度只留舊名，因為 `cs_clampi((int)dt, 8, 250)`
// 係 tools/hud_simulator_v2.py `CS_DT_CLAMP_RE` 嘅取證契約 ⇒ 呼叫點改名會令對帳靜默少兩格。
#define cs_clampi(v, lo, hi) hud_clampi((v), (lo), (hi))

// 環帶判定（鐵律 2：平方比較唔開根號）。CS_R_IN=0 ⇒ 只剩外沿閘，判據形式唔准開第二份；中央閱讀區保護交俾「黑像素先寫」閘。
static inline bool cs_in_band(int x, int y) {
    const int dx = x - CS_C, dy = y - CS_C;
    const int32_t r2 = dx * dx + dy * dy;
    return (r2 >= CS_R_IN2) && (r2 <= CS_R_OUT2);
}

// 重生：喺盤內抽一格（dx＋驗收 dy，只平方比較），由流速出口嘅對面入場。dx 邊緣分佈 ∝ 弦長（唔准改 dx 直接均勻）；dq 逐粒擲（快/長/粗/亮跟 dq）；8 次唔中兜底中心列，唔准浮點歸一化。
//   sgn 決定入場平面（+1=盤頂外/丝向下、−1=盤底外/丝向上），唔另開第二粒 RAIL；成筆喺 x 安全區外⇒visible=0（唔准畫一半）。
static void cs_respawn(CsParticle& p, int sgn) {
    int dx = 0;
    for (int tries = 0; tries < 8; tries++) {
        const int ax = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        const int ay = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        if (ax * ax + ay * ay <= CS_R_OUT2) { dx = ax; break; }
        if (tries == 7) dx = 0;
    }
    p.x_q8 = (int32_t)(CS_C + dx) << 8;
    //   ⚠ 入場平面必須係出口平面嘅對面（sgn=+1 由盤頂外入、−1 由盤底外入）；寫反唔報錯但每粒只活一幀＝屏上冇粒、串口照印 lvl=/rows=。
    p.y_q8 = sgn < 0 ? (((int32_t)(CS_C + CS_RAIL) << 8) - 1)
                     : ((int32_t)(CS_C - CS_RAIL) << 8);
    p.dq = (uint16_t)(CS_DQ_MIN_Q8 + (cs_rng32() % (CS_DQ_MAX_Q8 - CS_DQ_MIN_Q8 + 1)));
    p.ln = 0;
    p.visible = 0;
    //   ⚠ [紅線] 憑證欄（phx/phy/pln/plw/pli/plut/pshear/psgn）同 pdrawn 一律唔准喺 respawn 清：
    //     佢哋記「上幀嗰筆」唔係「呢粒而家點樣」；清咗 ⇒ 下一幀擦除食錯憑證、成條丝只擦到一行＝永久留渣，
    //     推送帶連要擦邊都計錯（收斂紅線直接破）。psgn 冇第二義、唔准當「未畫過」旗標（只由 pdrawn 答）。重生只換位置／深度，唔換記憶。
}

// 形態／footprint 幾何（全檔唯一真相：光柵、待擦復原、推送帶聯集全部食呢三條函數）
// 圓點尺寸帶：只食已存在嘅 dq（唔新開逐粒旋鈕），管 0 G 圆點嘅大細（深度已管快/長/粗/亮）。
//   ⚠ 池（dq 抽樣）佔比 ≠ 屏上佔比：屏上每帶幾多粒食停留時間（dy_q8 ∝ dq ⇒ 快嗰啲過得快），板上近帶一定冇池口徑嗰麼多粒。
//   三帶大細／佔比嘅唯一寫法喺 .h `CS_DOT_T1_Q8` 段，呢度唔再抄數字（抄兩次＝第二份真相）。
static inline int cs_dot_tier(int dq) {
    return (dq >= CS_DOT_T2_Q8) ? 2 : (dq >= CS_DOT_T1_Q8 ? 1 : 0);
}

// 丝條指喺行過嘅路徑：第 i 格＝(頭 x − shear·i/256, 頭 y − sgn·i) ⇒ 旧頭位永遠唔會變線外孤點（self-erase 收數前提）。
//   ⚠ x 嗰邊唔准食 sgn：橫漂方向只由橫 G 決定（右彎恒向左飄），煞車唔准連橫向都反轉；斜度同漂移食同一 shear ⇒ 兩路徑必共線。
static inline int cs_tail_x(int hx, int shear, int ln) {
    return (ln > CS_DOT_LEN) ? hx - ((shear * (ln - 1)) >> 8) : hx;
}

// 一筆 y 聯集（頭行 hy、丝長 ln、圆點帶 t、方向 sgn）：拉丝由頭向行過嘅路徑排 ln 格（尾＝hy−sgn·(ln−1)）；圆點按帶畫 3/5/7 px。
//   ⚠ 收口判據（cs_paint_slice）同推送帶（cs_active_band）必須食呢同一個函數：各寫各嘅 ±1 就構造上收唔到口。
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

// 一筆 x 聯集：圆點按帶（跨 3/5/7 px），拉丝＝頭＋剪切橫移；線寬取最壞值 CS_LW_BASE+(CS_DQ_MAX_Q8>>8)（=4）同 y 用上界 ln 計帶同口徑。
//   ⚠ 呢度係外擴（只准闊唔准窄）：漏一格唔報錯、只留擦唔走嘅渣 ⇒ 闊一行屬安全側。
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

// 成筆可唔以落筆：y 用 cs_in_band（頭＋尾兩點，判據唔准開第二份），x 用「四角全喺圓盤內」。
//   盤（凸）∩ 垂直帶（凸）＝凸集 ⇒ 頭尾合規格則中間逐格必合 ⇒「丝出邊」係整筆唔畫（唔留半條），下幀自動返嚟。
static inline bool cs_band_ok_stroke(int hx, int hy, int ln, int t, int sgn, int shear) {
    int lo, hi, xlo, xhi;
    cs_foot_y(hy, ln, t, sgn, &lo, &hi);
    cs_x_ext(hx, ln, t, shear, &xlo, &xhi);
    return (cs_in_band(hx, hy) ||
            cs_in_band(hx, (ln > CS_DOT_LEN) ? hy - sgn * (ln - 1) : hy))
        && cs_in_band(xlo, lo) && cs_in_band(xhi, lo)
        && cs_in_band(xlo, hi) && cs_in_band(xhi, hi);
}

// init / attach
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

// 每幀：dt → G 合成 → 流速／丝長／剪切／色表 → 逐粒推進＋形態。
//   ⚠ 呢度只推幾何、唔碰 framebuffer（寫入由 composite/present 負責）。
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

    // G 來源＝raw76 真值優先 ＋ 推算兜底，一次取大：|raw76| < CS_FB_MIN_Q8 ⇒ 食兜底。
    //   ⚠ 唔准相加（雙重計數）／平均（拖慢跟手）／喺呢度自己推算（零 tanf 鐵律）。
    //   ⚠ 兩粒 CS_ACCEL_*_SIGN 只食 raw76、唔食兜底（兜底語義喺餵方已定：縱正＝加速、橫正＝向右彎）⇒ 校符號只准郁呢兩粒。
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

    // 一階整數 EMA：e += (t−e)·α，α_q8 = 256·dt/(dt+τ)（整數除法，每幀一次）。
    //   微步補償：step 被 >>8 截斷成 0 而仍未達目標 ⇒ 行 1 Q8 慢步；符號由 target 比較決定 ⇒ 構造上過唔咗頭。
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

    // 流速＝向量：大小只食車速 ＋ |縱向 G| 加成；方向食縱向 G 反號 ⇒ 落煞/回收由「慢咗」升級做成場向上掃。
    //   下限食 |vy| ⇒ 反轉之後都要郁，唔准凍屏。⚠ 速度唔准再入丝長嗰條數（舊加性底係根因）。
    const int32_t v_q8 = ((int32_t)speed_kmh * 640) / 9;          // km/h→m/s 嘅 Q8（×256/3.6）
    int32_t flow_mag = CS_FLOW_BASE_Q8 + ((v_q8 * CS_FLOW_K_Q8) >> 8);
    const int32_t ag_lon = (s_g_lon_q8 < 0) ? -s_g_lon_q8 : s_g_lon_q8;
    flow_mag += (flow_mag * ag_lon) >> CS_FLOW_G_SHIFT;
    if (flow_mag < CS_FLOW_MIN_Q8) flow_mag = CS_FLOW_MIN_Q8;
    //   符號（行號 space，y 越大越落屏）：縱向正（加速）⇒sgn=+1⇒頭向下掃（場行虛擬力＝G 反方向）；0⇒向下；負（落煞/回收）⇒向上。
    //   呢度係全檔唯一 Y 方向真相，`s_vy_q8` 就係佢嘅取證欄。
    const int32_t flow_sgn = (s_g_lon_q8 < 0) ? -1 : 1;
    s_flow_mag_q8 = flow_mag;
    s_vy_q8 = flow_sgn * flow_mag;

    // 丝長食合矢量 |G|（0 G ⇒ 圆點），折線低段斜、高段收斂；|G| ≈ max + (min>>CS_G_MAG_SHIFT)（八角近似，唔准 sqrt）。
    //   旧版只食縱向 ⇒「20–30 km/h 轉彎冇反應」第二条根（橫向入唔到丝長）。轉折點 CS_LEN_KNEE_Q8=0.25 G；逐粒乘 dq ⇒ 長短有散布。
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

    // 彎道剪切：同時推丝條斜度同頭位橫漂（零三角函數、零逐粒除法）。
    //   ⚠ 斜度只准郁 X，X 位移一律跟 |dy| 推 ⇒ 構造上多唔到一行推送；Y 形態就係推送賬（X 恒全寬 0..465）。
    //   CS_LAT_SIGN 係枱架 A/B 旋鈕（accelLateral 正負未對過駕駛員視角，未收口）。
    s_shear = cs_clampi(CS_LAT_SIGN * ((s_g_lat_q8 * CS_TILT_K) >> 8), -CS_TILT_MAX, CS_TILT_MAX);

    // 色調表：一刀決定成場「青」定「紅雨」（逐粒唔再揀表 ⇒ 唔留第二份口徑）；門檻食合矢量 ag ⇒ 純橫向 0.06 G 都夠數。
    //   ⚠ CS_HOT_ON_POS_G=1（160km/h@+1.35G 係紅）同 §148「只有回收先紅」衝突 ⇒ 做掣唔辯論，枱架目測收口；煞車保持窗食熱表。
    const bool brake_hold = ((uint32_t)s_last_now_ms < s_brake_hold_until);
    s_hot = ((ag >= CS_HOT_MIN_Q8 && (CS_HOT_ON_POS_G || s_g_lon_q8 < 0)) || brake_hold) ? 1 : 0;

    // 逐粒推進＋形態（每粒四次移位乘法、零除法 ⇒ 52 粒全幀 <0.03 ms 級別）。
    //   y 食帶號 vy、x 食 |dy|·shear/256 累積 ⇒ 丝條斜度＝行過嘅路徑；出場＝成筆離帶（上下 wrap 平面 ∪ x 安全區），唔准開第二判據。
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
        // ⚠ 唔准開第三條離帶閘：CS_RAIL = CS_R_OUT + CS_LEN_MAX 已保證「頭一過出口平面 ⇒ 成筆（尾最多落後 CS_LEN_MAX px）必然全喺盤外」
        //   ⇒ 上面兩條平面（y 兩個 wrap ∪ x 安全區）就係完備出場判據。拿絕對 y 同相對位移上限比較（量綱唔同）＝「y<73 px 就重生」
        //   ⇒ 全場永遠活唔到、屏上一粒都冇但串口照印 lvl=/rows=（「冇行」級失效）。要縮短軌道只准郁 CS_RAIL，唔准加判據（鐵律 7）。

        int ln = (int)((L * (int32_t)p.dq) >> 8);
        if (ln > CS_LEN_MAX) ln = CS_LEN_MAX;                     // 封頂 ⇒ 光柵步數有界
        p.ln = (uint8_t)ln;

        const int hy = (int)(p.y_q8 >> 8);
        const int hx = (int)(p.x_q8 >> 8);
        // 可見性＝（頭或尾任一點落盤內）＋（成筆喺 x 安全區內）。y 出邊由光柵逐格自然裁切＝縮短（唔係一離帶就成粒消失）；
        //   x 出邊要整筆唔畫（斜線伸盤外留半條＝自擦除收唔到口）；推送帶聯集統一由 cs_active_band 計，唔喺呢度積 y。
        const int t = (ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq) : 0;
        p.visible = cs_band_ok_stroke(hx, hy, ln, t, flow_sgn, s_shear) ? 1 : 0;
    }
}

// 光柵化：實色逐格寫入＋逐像素雙閘（外沿帶閘＋黑像素先寫）＋ self-erase。slice 行距恆 466，buf[0] 對應絕對行 y_base。
// [紅線] 擦除條件＝「*px == 上幀由同一份憑證復原出嘅色」（精確匹配）⇒ 前景同色像素最多誤擦一格，
//   而前景（數字／光毯／徽章）每幀被 LVGL／NaviUI 重畫 ⇒ 構造上傷唔到前景。level==0 照擦，否則面板永久留星場殘影。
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

// ⚠ cs_dot_tier/cs_foot_y/cs_x_ext/cs_band_ok_stroke 全部喺上半部定義＝全檔唯一形態真相，本地副本已刪走。
//   留兩份 ±1 ⇒ 收口判據／推送帶／光柵各寫各嘅、擦除永遠差一行。

// 絲身逐格色：頭 3 格食 li（亮頭）之後線性衰到 1（尖尾）⇒「頭亮尾暗」由實色梯級提供、唔係 alpha 混合（鐵律 4）；繪製／擦除共用呢純函數⇒色必對稱。
static inline uint16_t cs_stroke_col(const uint16_t* lut, int i, int ln, int li) {
    int k = (i < 3) ? li : (li - (i * li) / ln);
    if (k < 1) k = 1;
    return lut[cs_clampi(k, 0, CS_LEVELS - 1)];
}

// 一粒一筆（兩形態，全部只落喺帶閘＋黑像素兩規之內）：
//   ln ≤ CS_DOT_LEN ⇒ 圆點：尺寸帶 t（=lw 欄第二義，擦除照同一憑證復原）；t=0 3×3／t=1 5×5／t=2 5×5＋四支暗暈臂（外接 7×7）；亮核抬級只准 t=2。
//   否則 ⇒ 丝：i=0..ln−1 由頭向後排（尾＝hy−sgn·(ln−1)），每格 x 減 (shear·i)>>8；寬=lw（尾 4 格收返 1 px⇒尖尾）；lw 只食 dq⇒加粗恒喺 X、零推送賬。
//   落筆次序＝頭先行（黑像素閘先到先得⇒最亮色據住頭位）；冪等：同輸入＋同次序，邊幀、邊個 slice 先畫都一樣。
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
        // ① 結清上幀一筆（phid 閘：同幀多區 composite 只准擦一次）。
        //   ⚠ 只有成筆都喺呢個 slice 內先准結清：部分擦除就留 pdrawn，等 present() 嗰一刀覆蓋（構造上必然收斂）。
        if (p.pdrawn && p.phid != s_frame_id) {
            //   ⚠ 擦除食憑證 psgn/pshear，唔准食本幀全域 sgn/s_shear——入彎右腳郁／煞車令 flow 反號 ⇒ 斜線每格擦錯一位＝留渣。
            cs_stroke(buf, y_base, y_first, y_last, p.phx, p.phy, p.pln, p.plw, p.pli,
                      p.plut ? s_lut_hot : s_lut_cyan, p.pshear, p.psgn, 1);
            int lo, hi;
            cs_foot_y(p.phy, p.pln, p.plw, p.psgn, &lo, &hi);  // 圆點：plw 存嘅就係尺寸帶
            // [紅線] 收口判據必食鉗到面板內嘅範圍：屏外像素構造上寫唔落亦擦唔走，攞原始坐標同 y_first/y_last 比會永遠收唔到口
            //   ⇒ 粒卡死 pdrawn=1：每幀白擦一筆擦唔到、且再也画唔出新筆（鏡像實測：舊判據跑到 ~1800 幀亮粒歸零＝「越睇越冇嘢」真兇）。
            //   x 出界同理構造上畫唔落（cs_put 有 x 閘）⇒ 收口只看 y 照舊成立，唔使加 x 項。
            const int lo_c = cs_clampi(lo, 0, CS_SCREEN - 1);
            const int hi_c = cs_clampi(hi, 0, CS_SCREEN - 1);
            if (lo_c >= y_first && hi_c <= y_last) p.pdrawn = 0;
        }
        if (!drawing || !p.visible) continue;
        // ⚠ 收斂紅線：上幀一筆未成條結清 ⇒ 呢幀唔准畫新筆（否則憑證被覆蓋、舊線餘渣永遠 leak）；present() 帶必含待擦筆 ⇒ 下幀必收口。
        if (p.pdrawn && p.phid != s_frame_id) continue;
        // ② 畫本幀：亮度由 dq 單調推出（7..15）⇒近嘢亮；上限食 s_level-1 ⇒ 淡入唔過頭。
        //   圆點 t=2 核心再抬 CS_DOT_CORE_BOOST 級 ⇒ 上限要預留呢 3 級，否則淡入頭 0.4s 一堆核心頂到最亮（淡入等於冇做）。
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
        //   ⚠ lw 欄雙義（一律食 ln 分流）：圆點＝尺寸帶 0/1/2、拉丝＝線寬 px。憑證 plw 存同一份 ⇒ 擦除必對稱。
        const int hot = s_hot;
        cs_stroke(buf, y_base, y_first, y_last, hx, hy, ln, lw, li,
                  hot ? s_lut_hot : s_lut_cyan, s_shear, sgn, 0);
        p.phx = (int16_t)hx; p.phy = (int16_t)hy; p.pln = (uint8_t)ln; p.plw = (uint8_t)lw;
        p.pli = (uint8_t)li; p.plut = (uint8_t)hot; p.pshear = (int16_t)s_shear;
        p.psgn = (int8_t)sgn;                        // §159：方向都要落憑證（見 struct 嗰段）
        p.phid = s_frame_id; p.pdrawn = 1;
    }
}

// 推送帶聯集＝待擦嘅上幀一筆 ∪ 待畫嘅本幀一筆 ⇒ present() 推完整橫帶（漏待擦就係條碼根因）。行範圍一律食 cs_foot_y（同收口判據同一份真相）。
//   x 一律全寬推送（紅線），橫漂構造上唔入呢條賬——帶高只由 y 變，而 y 每幀只郁 |dy|（一行級）。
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
    // 帶高一律先鉗返落面板（0..465）先准計——present() 推嘅就係鉗後範圍，攞原始坐標會報出 515 呢種「大過塊屏」假賬。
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

// 閒置幀自主補推：fb 直寫＋全寬 Y 帶推送（X 恒 0..465——治理紅線）。帶高＝待擦 ∪ 待畫聯集。
//   level==0（啱啱退 D 檔）都要推多一次擦殘影——只要仲有 pdrawn 未結清，present() 就唔准早退。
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

// INTEGRATION（接線已落地，呢段只留判詞，唔准再抄第二份接線示範）：
//   main.cpp：Port s_cs_port = { hudRingFb, hudRingPushRect }；init()/attach() 各一次；
//     flush 掛鉤三處 composite() 搭順風車（零額外推送）。
//   NaviUI.cpp：D 檔背景段＝本檔唯一 updateTelemetry/present 呼叫點，唔准第二處；佢同時係
//     set_g_fallback() 唯一餵方（推算兜底：車速導數＋v²·tanδ/L）。
//   ⚠ 順序必須 set_g_fallback → updateTelemetry（update 讀「上一次輸入」；倒轉＝慢一幀，屬口徑錯誤唔係調參）。
// 取證判詞（HUD_DEBUG_UI，1 Hz 印）：
//   [CS] lon= lat= lvl= act= v= rl= rr= sf= ext= rows= px= mag= vy= el= er=
//     lon/lat= 仲裁＋EMA 之後落屏值；rl/rr= 總線 raw tic（刻度 ÷30）；
//     el/er= 仲裁之後、EMA 之前目標 tic ⇒ 判 raw76 定兜底只睇 el/er 對 rl/rr（el≈rl＝raw76 食住）。
//     vy= 帶號：<0 向上掃／>0 向下掃；落煞 vy 必反號＋成場向上，右彎橫漂要同 G 反方向
//       （CS_ACCEL_*_SIGN／CS_LAT_SIGN 四粒符號旋鈕未收口，最終用家拍板）。
//     sf= 深度 1.0 時丝長 px（0..CS_LEN_MAX），食合矢量 |G| ⇒ 睇 sf 跟 max(|rl|,|rr|) 連續爬（判詞③收口欄）；
//       0 G 必落返 CS_DOT_LEN 以下；ext= = sf/CS_LEN_EXT_STEP 桶。
//     mag= = |flow|（px/s×256）⇒ 判凍屏睇佢（|vy| 恆 = mag）；
//     rows= ×0.06 ms＝推送賬（X 恒全寬、横漂唔入賬，但圆點三帶各 +1 行⇒rows 可微升）；
//     px=/s ÷ 幀率＝每幀光柵嘗試粒數＝光柵賬（板上實測先算數，唔准抄端口宣稱）。
//   ⚠ 兩條賬（render p50／推送行數）未量之前唔准聲稱「改咗但冇代价」。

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
