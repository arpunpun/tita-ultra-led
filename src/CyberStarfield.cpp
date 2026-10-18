// ============================================================================
//  CyberStarfield.cpp — D 檔定點粒子流（全部逐幀路徑零浮點、零 malloc、零 LVGL 物件）
//  口徑與設計理由見 CyberStarfield.h 檔頭；本檔只寫實現，唔重複辯護。
// ============================================================================
#include "CyberStarfield.h"

#if HUD_CYBERSTAR

#include <string.h>
#include "esp_attr.h"

// §149：tan(θ) Q8 查找表已刪——橫向 G 改食 raw76 accelLateral 總線真值，
//   推算路徑（舵角→前輪角→v²·tanδ/L）成條移除，唔留第二份物理。

// ----------------------------------------------------------------------------
// 16 級實色 LUT（鐵律 4：查表即色，冇混合）。索引 0＝最暗（遠）、15＝最亮（近）。
//   巡航/加速：0x0082 暗藍 → 0x07FF 亮青（G/B 場每級線性，R 恆 0）。
//   煞車/動能回收：0x3000 暗紅 → 0xFD40 琥珀峰（級 7）→ 0xF800 警示紅（G 回落）。
// ----------------------------------------------------------------------------
static DRAM_ATTR uint16_t s_lut_cyan[CS_LEVELS] = {
    0x0082, 0x00E3, 0x0165, 0x01E7, 0x0269, 0x02EB, 0x036D, 0x03EF,
    0x0471, 0x04F3, 0x0575, 0x05F7, 0x0679, 0x06FB, 0x077D, 0x07FF
};
static DRAM_ATTR uint16_t s_lut_brake[CS_LEVELS] = {
    0x3000, 0x48C0, 0x6980, 0x8240, 0xA300, 0xBBC0, 0xDC80, 0xFD40,
    0xFD40, 0xFC80, 0xFBC0, 0xFB00, 0xFA40, 0xF980, 0xF8C0, 0xF800
};

// ----------------------------------------------------------------------------
// 粒子池（DRAM 靜態；鐵律 5）。坐標全程 Q8.8；屏幕投影結果先算、先存，
//   繪製階段（composite/present）只做光柵化 ⇒ 幾何只計一次，兩條寫入路共用。
// ----------------------------------------------------------------------------
struct CsParticle {
    int32_t x_q8, y_q8, z_q8;   // 世界座標（z 遞減飛近）
    int16_t hx, hy;             // 本幀頭部屏幕位
    int16_t tx, ty;             // 拖尾端屏幕位（上一幀位＋+G 延長）
    uint8_t visible;            // 頭或尾有任何一粒像素落喺環帶＋禁區外
    uint8_t near2;              // z < 2*Z_NEAR ⇒ 頭加畫一粒（大顆粒感）
    uint8_t seed;               // §150 設計稿「個別粒子種子」：bit0..3 速度微調、bit4 亮度微調
    // —— §152 self-erase 憑據：上一幀**實際畫咗**嘅線＋色＋幀號 ——
    //   shadow buffer 係持久鏡像（main.cpp:798 hudRingFb＝s_panelShadow），LVGL 只重繪
    //   髒區 ⇒ 舊星像素永遠留低，而黑像素閘又令新星畫唔過舊星頭上 ⇒ 條碼堆積。
    //   擦除只認「*px == 我上幀寫嘅個色」⇒ 前景同色像素最多被誤擦一格，而前景
    //   （數字／光毯／徽章）每幀都會被 LVGL／NaviUI 重畫 ⇒ 構造上傷唔到前景。
    int16_t phx, phy, ptx, pty;
    uint16_t pcol;
    uint32_t phid;              // 上幀實際繪製所屬嘅 s_frame_id（同幀多區 composite 唔准重複擦）
    uint8_t pdrawn;             // 有未結清嘅繪製痕跡（1＝要擦）
};
static DRAM_ATTR CsParticle s_p[CS_MAX_PARTICLES];

static DRAM_ATTR uint32_t s_rng = 0x9E3779B9u;   // xorshift32（零分配、可重現）

// —— 遙測/物理狀態 ——
static int32_t  s_g_lon_q8 = 0;        // EMA 後縱向 G（+加速／−煞車；來源＝raw76 總線真值）
static int32_t  s_g_lat_q8 = 0;        // EMA 後橫向 G（同上）
static uint32_t s_brake_hold_until = 0;
static uint32_t s_last_now_ms = 0;
static uint32_t s_last_push_ms = 0;
static int      s_vp_x = CS_C, s_vp_y = CS_C;
static uint32_t s_frame_id = 1;   // §152：每次 updateTelemetry 遞增；phid 用黎防同幀多區重複擦除
static int      s_level = 0;           // 淡入/淡出閘（0＝完全不畫）
static const CyberStarfield::Port* s_port = nullptr;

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

// 環帶判定（鐵律 2：平方比較，唔開根號）
static inline bool cs_in_band(int x, int y) {
    const int dx = x - CS_C, dy = y - CS_C;
    const int32_t r2 = dx * dx + dy * dy;
    return (r2 >= CS_R_IN2) && (r2 <= CS_R_OUT2);
}

// 重生：喺環帶內隨機揀一個**屏幕方向**（dx,dy），反推 far 平面世界坐標 ⇒
//   粒子一生由消失點徑直向外輻射（透視正確，唔使逐幀算角度）。
//    rejection 抽樣只用平方比較；連續 8 次唔中就退回內圈方向（構造上必然有解）。
static void cs_respawn(CsParticle& p, int32_t z_q8) {
    int dx = 0, dy = 0;
    for (int tries = 0; tries < 8; tries++) {
        dx = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        dy = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        const int32_t r2 = dx * dx + dy * dy;
        if (r2 >= CS_R_IN2 && r2 <= CS_R_OUT2) break;
        if (tries == 7) { dx = CS_R_IN + 8; dy = 0; }   // 兜底固定合法方向（機率 <2^-64；
    }                                                   //   寧願犧牲均勻度都唔准浮點歸一化）
    // off_px_q8 = x_q8*FOCAL/z ⇒ 要喺 z 平面顯示 (dx,dy) px：x_q8 = dx*256*z/FOCAL
    p.x_q8 = ((int32_t)dx * 256 * z_q8) / CS_FOCAL_Q8;
    p.y_q8 = ((int32_t)dy * 256 * z_q8) / CS_FOCAL_Q8;
    p.z_q8 = z_q8;
    p.hx = (int16_t)(CS_C + dx); p.hy = (int16_t)(CS_C + dy);
    p.tx = p.hx; p.ty = p.hy;                     // 重生唔准拖出一條跨屏垃圾線
    p.visible = 0; p.near2 = 0;
    p.seed = (uint8_t)cs_rng32();                 // §150：每世重新擲seed，唔准一輩粒子永遠食最快檔
}

// ----------------------------------------------------------------------------
// init / attach
// ----------------------------------------------------------------------------
void CyberStarfield::init() {
    s_rng = 0x9E3779B9u;
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        // 開機分佈：z 喺 [NEAR,FAR) 均勻，x/y 照同一個方向反推（唔使開根號）
        const int32_t z = CS_Z_NEAR_Q8 + (int32_t)(cs_rng32() % (CS_Z_FAR_Q8 - CS_Z_NEAR_Q8));
        cs_respawn(s_p[i], z);
    }
    s_g_lon_q8 = 0; s_g_lat_q8 = 0;
    s_level = 0;
    s_last_now_ms = 0; s_last_push_ms = 0;
    s_frame_id = 1;                                // §152：池係靜態零初始化 ⇒ pdrawn 全 0，起錨安全
    s_vp_x = CS_C; s_vp_y = CS_C;
    s_brake_hold_until = 0;
}

void CyberStarfield::attach(const Port* p) { s_port = p; }

// ----------------------------------------------------------------------------
// 每幀：dt → G 合成（同 §S3 同款訊號衛生）→ vp → 粒子積分 → 投影 → 行聯集
// ----------------------------------------------------------------------------
void CyberStarfield::updateTelemetry(uint16_t speed_kmh, uint8_t gear, uint32_t now_ms,
                                     int8_t accel_lon, int8_t accel_lat) {
    uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
    s_last_now_ms = now_ms;
    s_frame_id++;                                 // §152：幀號（self-erase 判「同幀唔准重擦」）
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
        }
    }
    if (s_level == 0) return;

    // —— §149：G 直接食 raw76 總線真值（int8 tic，÷30≈G ⇒ Q8 = raw·128/15）——
    //   推算路徑（Δv/Δt 同 v²·tanδ/L）成條移除：判據只准有一份，而且真值唔使造假。
    const int32_t lon_target_q8 = cs_clampi(((int32_t)accel_lon * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                            -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
    const int32_t lat_raw_q8    = cs_clampi(((int32_t)accel_lat * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                            -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
    if (accel_lon < 0) s_brake_hold_until = now_ms + CS_BRAKE_HOLD_MS;   // 紅調保持窗

    // —— 橫向坐標仍要車速（vz 輻射速度）：km/h→m/s 嘅 Q8（×256/3.6）——
    const int32_t v_q8 = ((int32_t)speed_kmh * 640) / 9;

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

    // —— 消失點偏移（±55 px，鐵律：限制死，唔准冲出禁區外幾何）——
    s_vp_x = CS_C + cs_clampi((CS_LAT_SIGN * (s_g_lat_q8 * CS_VP_LAT_GAIN) / 256), -55, 55);
    s_vp_y = CS_C + cs_clampi((CS_LON_SIGN * (s_g_lon_q8 * CS_VP_LON_GAIN) / 256) * -1, -55, 55);

    // —— 輻射速度：基礎跟車速，煞車拖慢（唔准負向，下限 0.4 wu/s）——
    int32_t vz = CS_VZ_BASE_Q8 + ((v_q8 * CS_VZ_GAIN_Q8) >> 8);
    if (s_g_lon_q8 < 0) vz -= ((-s_g_lon_q8) * CS_BRAKE_K_Q8) >> 8;
    if (vz < 102) vz = 102;                                     // 0.4 wu/s 下限
    const int32_t dz = (vz * (int32_t)dt) >> 10;                // ≈ vz·dt/1000（誤差 2.3%，純視覺量）

    // —— 粒子積分＋投影（每粒每幀兩次整數除法，28 粒 ⇒ 全幀 <0.05 ms 級別）——
    // +G 拉絲延長檔位：tail = head + (head−prev)·k，k∈{0,1,2}（唔准浮點插值）
    const int ext = s_g_lon_q8 >= 512 ? 2 : (s_g_lon_q8 >= 200 ? 1 : 0);

    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        // §150 seed 速度微調：每粒 0.875..1.344×（224+(seed&15)·8 個 1/256），
        //   純移位零除法；散晒步伐，唔准 28 粒行同步軍步。
        p.z_q8 -= ((dz * (224 + ((int)p.seed & 15) * 8)) >> 8);
        if (p.z_q8 <= CS_Z_NEAR_Q8) { cs_respawn(p, CS_Z_FAR_Q8); continue; }

        const int16_t phx = p.hx, phy = p.hy;                   // 上一幀位（拖尾基）
        const int32_t ox = ((p.x_q8 * CS_FOCAL_Q8) / p.z_q8) >> 8;
        const int32_t oy = ((p.y_q8 * CS_FOCAL_Q8) / p.z_q8) >> 8;
        p.hx = (int16_t)(s_vp_x + ox);
        p.hy = (int16_t)(s_vp_y + oy);

        int tx = phx, ty = phy;                                  // 預設：prev→cur
        if (p.z_q8 >= CS_Z_FAR_Q8 - 2 * dz) { tx = p.hx; ty = p.hy; } // 重生幀唔准拖垃圾線（2×＝食到 seed 加速嗰啲）
        if (ext > 0 && (p.hx != tx || p.hy != ty)) {             // +G：沿同一方向多拖 ext 格
            tx = p.hx + (p.hx - tx) * ext;
            ty = p.hy + (p.hy - ty) * ext;
            tx = (int16_t)cs_clampi(tx, -CS_SCREEN, 2 * CS_SCREEN);
            ty = (int16_t)cs_clampi(ty, -CS_SCREEN, 2 * CS_SCREEN);
        }
        p.tx = (int16_t)tx; p.ty = (int16_t)ty;
        p.near2 = (p.z_q8 < 2 * CS_Z_NEAR_Q8) ? 1 : 0;

        // 可見性＝頭或尾任何一點落喺環帶（推送帶聯集喺 §152 由 cs_active_band 以
        //   「待擦痕跡 ∪ 待畫線」計，唔再喺呢度積 y——level==0 嗰陣都要擦得）
        p.visible = (cs_in_band(p.hx, p.hy) || cs_in_band(p.tx, p.ty)) ? 1 : 0;
    }
}

// ----------------------------------------------------------------------------
// 光柵化：Bresenham 實色寫入；逐像素雙閘（環帶＋黑像素先寫）。
//   §152 self-erase：畫之前先把「上一幀實際寫入嘅線」逐像素擦回 0x0000——
//   條件係 *px == 上幀寫入色（精確匹配），前景像素即使同色被誤擦一格，佢每幀
//   都會被 LVGL／NaviUI 重畫 ⇒ 構造上傷唔到前景；level==0（退 D 檔）照擦，
//   否則面板永久留低星場殘影。
//   slice：行距恆 466，buf[0] 對應絕對行 y_base。
// ----------------------------------------------------------------------------
static void cs_line(uint16_t* buf, int y_base, int y_first, int y_last,
                    int x0, int y0, int x1, int y1, uint16_t col, int erase, int near2) {
    const int ddx = abs(x1 - x0), ddy = -abs(y1 - y0);
    const int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = ddx + ddy;
    for (;;) {
        if (x0 >= 0 && x0 < CS_SCREEN && y0 >= y_first && y0 <= y_last &&
            cs_in_band(x0, y0)) {
            uint16_t* px = &buf[(size_t)(y0 - y_base) * CS_SCREEN + x0];
            if (erase) { if (*px == col) *px = 0; }        // 只認得上幀自己寫嘅色
            else if (*px == 0) *px = col;                  // 黑像素先寫（前景墨自保）
            if (near2 && y0 + 1 <= y_last && y0 + 1 < CS_SCREEN && cs_in_band(x0, y0 + 1)) {
                uint16_t* px2 = &buf[(size_t)(y0 + 1 - y_base) * CS_SCREEN + x0];
                if (erase) { if (*px2 == col) *px2 = 0; }
                else if (*px2 == 0) *px2 = col;
            }
        }
        if (x0 == x1 && y0 == y1) break;
        const int e2 = 2 * err;
        if (e2 >= ddy) { err += ddy; x0 += sx; }
        if (e2 <= ddx) { err += ddx; y0 += sy; }
    }
}

static void cs_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    const bool drawing = (s_level > 0);
    const bool brake = ((uint32_t)(s_last_now_ms) < s_brake_hold_until);
    const uint16_t* lut = brake ? s_lut_brake : s_lut_cyan;

    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        // —— ① 結清上幀痕跡（同幀多區 composite 只准擦一次 ⇒ phid 閘）——
        //   ⚠ 只有「成條線都喺呢個 slice 內」先准結清：部分擦除就留低 pdrawn，
        //   等覆蓋到嗰一刀（present() 嘅帶就係照待擦線計，構造上必然收斂）。
        if (p.pdrawn && p.phid != s_frame_id) {
            cs_line(buf, y_base, y_first, y_last, p.ptx, p.pty, p.phx, p.phy, p.pcol, 1, 1);
            const int lo = p.phy < p.pty ? p.phy : p.pty;
            int hi = p.phy > p.pty ? p.phy : p.pty;
            if (hi + 1 < CS_SCREEN) hi += 1;        // near2 補畫嗰粒都要入 containment（466 外本冇像素）
            if (lo >= y_first && hi <= y_last) p.pdrawn = 0;
        }
        if (!drawing || !p.visible) continue;
        // ⚠ 收斂紅線：上幀線未成條結清 ⇒ 呢幀唔准畫新線（否則 prev 被覆蓋，
        //   舊線餘渣永遠 leak）。present() 嘅帶必然包含待擦線 ⇒ 下一幀必然收口。
        if (p.pdrawn && p.phid != s_frame_id) continue;
        // —— ② 畫本幀（多次呼叫冪等：同色＋黑像素先寫閘，邊個先畫都一樣）——
        int li = 15 - (p.z_q8 >> 10);
        if (p.seed & 16) li--;                        // §150 seed 亮度微調：半數粒子降一級
        if (li > s_level - 1) li = s_level - 1;
        if (li < 0) continue;                         // 淡出中：呢粒已經黑到唔使畫
        const uint16_t col = lut[li];
        cs_line(buf, y_base, y_first, y_last, p.tx, p.ty, p.hx, p.hy, col, 0, p.near2);
        p.phx = p.hx; p.phy = p.hy; p.ptx = p.tx; p.pty = p.ty;
        p.pcol = col; p.phid = s_frame_id; p.pdrawn = 1;
    }
}

// §152 推送帶聯集：「待擦嘅上幀痕跡 ∪ 待畫嘅本幀線」⇒ present() 把擦乾淨＋畫好
//   嘅完整橫帶一併推上屏（舊 s_rows 只計本幀可見，漏咗要擦嗰啲就係條碼根因）。
static bool cs_active_band(int* y0o, int* y1o) {
    int y0 = CS_SCREEN, y1 = -1;
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        const CsParticle& p = s_p[i];
        if (p.pdrawn && p.phid != s_frame_id) {       // 待擦
            if (p.phy < y0) y0 = p.phy;
            if (p.phy > y1) y1 = p.phy;
            if (p.pty < y0) y0 = p.pty;
            if (p.pty > y1) y1 = p.pty;
            if (p.pty > p.phy && p.pty + 1 < CS_SCREEN && p.pty + 1 > y1) y1 = p.pty + 1;
            else if (p.phy >= p.pty && p.phy + 1 < CS_SCREEN && p.phy + 1 > y1) y1 = p.phy + 1;
            // ↑ near2 補畫粒嘅 y+1 都要計入帶，否則 cs_paint_slice 嘅 containment
            //   （hi+1）永遠收唔到口 ⇒ 帶永遠唔會結清（收斂性紅線）。
        }
        if (s_level > 0 && p.visible) {               // 待畫
            if (p.hy < y0) y0 = p.hy;
            if (p.hy > y1) y1 = p.hy;
            if (p.ty < y0) y0 = p.ty;
            if (p.ty > y1) y1 = p.ty;
        }
    }
    if (y1 < y0) return false;
    *y0o = y0; *y1o = y1;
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
//   §152：帶高＝「待擦 ∪ 待畫」聯集（cs_active_band），而且 level==0（啲啲退咗 D 檔）
//   都要推多一次把殘影擦走——只要仲有 pdrawn 未結清，present() 就唔准早退。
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
// INTEGRATION（接線範例——本檔只交模組，實際接線屬下一批，接唔接、邊個 env 接
// 由用家拍板；以下三處全部照倉內現成口徑掛，唔另發第二條推送路）：
//
//  ① main.cpp（環直寫 attach 嗰段，:3390 附近）——複用同一對 fb/push：
//        #if HUD_CYBERSTAR
//        static CyberStarfield::Port s_cs_port = { hudRingFb, hudRingPushRect };
//        CyberStarfield::attach(&s_cs_port);
//        #endif
//     boot 早期（display 起身之後）Call CyberStarfield::init()。
//
//  ② flush_cb 兩處 `naviui_ring_composite_rows(...)` 之後各加一行（:1068／:1092／
//     :1162 呢三個位，shadow 切片／draw buffer 切片同一口徑）：
//        #if HUD_CYBERSTAR
//        CyberStarfield::composite((uint16_t*)<同一個 buf>, area->y1, area->y2);
//        #endif
//     ⇒ 凡係有幀推上屏，粒子就搭順風車（零額外推送）。
//
//  ③ naviui 渲染段（同 gmeter 段同一個 tick、同一把鎖）：
//        CyberStarfield::updateTelemetry((uint16_t)car.speed, (uint8_t)car.gear, now,
//                                        car.accelLongitudinal, car.accelLateral); // §149 總線真值
//        CyberStarfield::present(now);   // 閒置幀先至自主補推（33 ms 節流）
//     ⚠ present() 入面嘅 push 之前要照 §106c 做 DCache 寫回（喺 taskReadSerial
//       嗰側包一行 Cache_WriteBack_Addr，唔准喺模組內抄第二份 cache 口徑）。
//
//  取證判詞（上板先收口，HUD_DEBUG_UI）：1 Hz 印
//     [CS] lon= lat= lvl= vp=(,) rows=(,)= push=   —— g 值同 G 球 [GM] 行對帳；
//     推前必量 [FRAMESTAT] render p50 同 [FLUSH_STAT] t_sum：粒子流開啟後
//     p50 漲幅 >15% ⇒ 減粒／降頻，唔准當「正常代價」。
// ----------------------------------------------------------------------------

// 取證 getter：真相只有上面嗰啲檔案靜態，呢度只係包裝，唔另存第二份狀態。
int  CyberStarfield::gLonQ8()    { return (int)s_g_lon_q8; }
int  CyberStarfield::gLatQ8()    { return (int)s_g_lat_q8; }
int  CyberStarfield::level()     { return s_level; }
bool CyberStarfield::isActive()  { return s_level > 0; }

#endif  // HUD_CYBERSTAR
