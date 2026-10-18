// ============================================================================
//  CyberStarfield.cpp — D 檔定點粒子流（全部逐幀路徑零浮點、零 malloc、零 LVGL 物件）
//  口徑與設計理由見 CyberStarfield.h 檔頭；本檔只寫實現，唔重複辯護。
// ============================================================================
#include "CyberStarfield.h"

#if HUD_CYBERSTAR

#include <string.h>
#include "esp_attr.h"

// ----------------------------------------------------------------------------
// tan(θ) Q8 查找表，θ = −45°..+45°（索引 θ+45）。离线焗死（生成器：
//   python -c "import math;print([round(math.tan(math.radians(d))*256) for d in range(-45,46)])"）
//   —— 逐幀迴圈唔准 tanf()，所以張表必須喺碼里。
// ----------------------------------------------------------------------------
static const int16_t DRAM_ATTR s_tan_q8[91] = {
    -256,-247,-239,-231,-223,-215,-207,-200,-193,-186,
    -179,-173,-166,-160,-154,-148,-142,-136,-130,-125,
    -119,-114,-109,-103, -98, -93, -88, -83, -78, -73,
     -69, -64, -59, -54, -50, -45, -41, -36, -31, -27,
     -22, -18, -13,  -9,  -4,   0,   4,   9,  13,  18,
      22,  27,  31,  36,  41,  45,  50,  54,  59,  64,
      69,  73,  78,  83,  88,  93,  98, 103, 109, 114,
     119, 125, 130, 136, 142, 148, 154, 160, 166, 173,
     179, 186, 193, 200, 207, 215, 223, 231, 239, 247,
     256
};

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
};
static DRAM_ATTR CsParticle s_p[CS_MAX_PARTICLES];

static DRAM_ATTR uint32_t s_rng = 0x9E3779B9u;   // xorshift32（零分配、可重現）

// —— 遙測/物理狀態 ——
static int32_t  s_g_lon_q8 = 0;        // EMA 後縱向 G（+加速／−煞車）
static int32_t  s_g_lat_q8 = 0;        // EMA 後橫向 G
static uint32_t s_last_v_seen_ms = 0;  // 上一格「見到整數車速」嘅拍
static uint32_t s_last_sample_ms = 0;  // 上一次有效 Δv 樣本
static uint32_t s_brake_hold_until = 0;
static uint16_t s_speed_prev = 0xFFFF;
static uint32_t s_last_now_ms = 0;
static uint32_t s_last_push_ms = 0;
static int      s_vp_x = CS_C, s_vp_y = CS_C;
static int      s_rows_y0 = CS_SCREEN, s_rows_y1 = -1;  // 本幀可見 y 聯集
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
    s_speed_prev = 0xFFFF;
    s_last_now_ms = 0; s_last_push_ms = 0;
    s_vp_x = CS_C; s_vp_y = CS_C;
    s_brake_hold_until = 0;
}

void CyberStarfield::attach(const Port* p) { s_port = p; }

// ----------------------------------------------------------------------------
// 每幀：dt → G 合成（同 §S3 同款訊號衛生）→ vp → 粒子積分 → 投影 → 行聯集
// ----------------------------------------------------------------------------
void CyberStarfield::updateTelemetry(uint16_t speed_kmh, int16_t steering_deg10,
                                     uint8_t gear, uint32_t now_ms) {
    uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
    s_last_now_ms = now_ms;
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
            s_speed_prev = 0xFFFF; s_last_v_seen_ms = 0; s_last_sample_ms = 0;
            s_brake_hold_until = 0;
        }
    }
    if (s_level == 0) return;

    // —— 縱向 G：只在整數車速變化嗰一刻取樣；Δt 鉗 50..500；新鮮期 400 ms ——
    int32_t lon_target_q8 = s_g_lon_q8;            // 默認維持（過咗新鮮期先歸零）
    if (speed_kmh != s_speed_prev) {
        const uint32_t dt_pair = now_ms - s_last_v_seen_ms;
        if (s_last_v_seen_ms != 0 && dt_pair >= CS_GSAMP_MIN_MS && dt_pair <= CS_GSAMP_MAX_MS) {
            const int dv = (int)speed_kmh - (int)s_speed_prev;
            // g_q8 = Δv_kmh·256·1000/(3.6·9.81·Δt_ms) ≈ dv·7249/Δt（常數已合并）
            int32_t g = ((int32_t)dv * 7249) / (int32_t)dt_pair;
            g = cs_clampi(g, -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
            lon_target_q8 = g;
            s_last_sample_ms = now_ms;
            if (g < 0) s_brake_hold_until = now_ms + CS_BRAKE_HOLD_MS;   // 紅調保持窗
        }
        s_speed_prev = speed_kmh;
        s_last_v_seen_ms = now_ms;
    }
    if (s_last_sample_ms != 0 && (uint32_t)(now_ms - s_last_sample_ms) >= CS_GSAMPLE_HOLD_MS)
        lon_target_q8 = 0;                          // 新鮮期過 ⇒ target 歸零，靠 EMA 衰返

    // —— 橫向 G：連續量，每幀算 ——
    const int32_t v_q8 = ((int32_t)speed_kmh * 640) / 9;      // km/h→m/s 嘅 Q8（×256/3.6）
    const int32_t v2_q8 = (v_q8 * v_q8) >> 8;                  // m²/s²（60 m/s ⇒ 921,600，唔溢）
    int32_t d_centi = ((int32_t)steering_deg10 * 1000) / CS_STEER_RATIO_Q10;  // 前輪角 0.01°
    int d_deg = cs_clampi((int)(d_centi / 100), -45, 45);
    const int32_t tan_q8 = s_tan_q8[d_deg + 45];
    const int32_t num_q8 = (v2_q8 * tan_q8) >> 8;              // Q8 · m²/s²
    int32_t lat_raw_q8 = (num_q8 * 256) / CS_LG8;              // ÷(L·9.81) → 無量綱 Q8 G
    lat_raw_q8 = cs_clampi(lat_raw_q8, -CS_G_CEIL_Q8, CS_G_CEIL_Q8);

    // —— 一階整數 EMA：e += (t − e)·α，α_q8 = 256·dt/(dt+τ)（整數除法，每幀各一次）——
    {
        const int32_t a_lon = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LON_MS);
        s_g_lon_q8 += ((lon_target_q8 - s_g_lon_q8) * a_lon) >> 8;
        const int32_t a_lat = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LAT_MS);
        s_g_lat_q8 += ((lat_raw_q8 - s_g_lat_q8) * a_lat) >> 8;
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
    s_rows_y0 = CS_SCREEN; s_rows_y1 = -1;
    // +G 拉絲延長檔位：tail = head + (head−prev)·k，k∈{0,1,2}（唔准浮點插值）
    const int ext = s_g_lon_q8 >= 512 ? 2 : (s_g_lon_q8 >= 200 ? 1 : 0);

    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        p.z_q8 -= dz;
        if (p.z_q8 <= CS_Z_NEAR_Q8) { cs_respawn(p, CS_Z_FAR_Q8); continue; }

        const int16_t phx = p.hx, phy = p.hy;                   // 上一幀位（拖尾基）
        const int32_t ox = ((p.x_q8 * CS_FOCAL_Q8) / p.z_q8) >> 8;
        const int32_t oy = ((p.y_q8 * CS_FOCAL_Q8) / p.z_q8) >> 8;
        p.hx = (int16_t)(s_vp_x + ox);
        p.hy = (int16_t)(s_vp_y + oy);

        int tx = phx, ty = phy;                                  // 預設：prev→cur
        if (p.z_q8 >= CS_Z_FAR_Q8 - dz) { tx = p.hx; ty = p.hy; } // 重生幀唔准拖垃圾線
        if (ext > 0 && (p.hx != tx || p.hy != ty)) {             // +G：沿同一方向多拖 ext 格
            tx = p.hx + (p.hx - tx) * ext;
            ty = p.hy + (p.hy - ty) * ext;
            tx = (int16_t)cs_clampi(tx, -CS_SCREEN, 2 * CS_SCREEN);
            ty = (int16_t)cs_clampi(ty, -CS_SCREEN, 2 * CS_SCREEN);
        }
        p.tx = (int16_t)tx; p.ty = (int16_t)ty;
        p.near2 = (p.z_q8 < 2 * CS_Z_NEAR_Q8) ? 1 : 0;

        // 可見性＝頭或尾任何一點落喺環帶；行聯集取两者 y（光柵化先逐粒裁）
        const bool hv = cs_in_band(p.hx, p.hy);
        const bool tv = cs_in_band(p.tx, p.ty);
        p.visible = (hv || tv) ? 1 : 0;
        if (p.visible) {
            const int lo = p.hy < p.ty ? p.hy : p.ty;
            const int hi = p.hy > p.ty ? p.hy : p.ty;
            if (lo < s_rows_y0) s_rows_y0 = lo;
            if (hi > s_rows_y1) s_rows_y1 = hi;
        }
    }
}

// ----------------------------------------------------------------------------
// 光柵化：Bresenham 實色寫入；逐像素雙閘（環帶＋黑像素先寫）。
//   slice：行距恆 466，buf[0] 對應絕對行 y_base。
// ----------------------------------------------------------------------------
static void cs_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    if (s_level <= 0) return;
    const bool brake = ((uint32_t)(s_last_now_ms) < s_brake_hold_until);
    const uint16_t* lut = brake ? s_lut_brake : s_lut_cyan;

    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        const CsParticle& p = s_p[i];
        if (!p.visible) continue;
        // 亮度 bucket：z 用 2^k 分級（鐵律 3：零除法零開根號）；fade 閘喺最上面收
        int li = 15 - (p.z_q8 >> 10);
        if (li > s_level - 1) li = s_level - 1;
        if (li < 0) continue;                       // 淡出中：呢粒已經黑到唔使畫
        const uint16_t col = lut[li];

        int x0 = p.tx, y0 = p.ty, x1 = p.hx, y1 = p.hy;
        const int ddx = abs(x1 - x0), ddy = -abs(y1 - y0);
        const int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
        int err = ddx + ddy;
        for (;;) {
            if (x0 >= 0 && x0 < CS_SCREEN && y0 >= y_first && y0 <= y_last &&
                cs_in_band(x0, y0)) {
                uint16_t* px = &buf[(size_t)(y0 - y_base) * CS_SCREEN + x0];
                if (*px == 0) *px = col;             // 黑像素先寫（前景墨自保，RMW 免）
                if (p.near2) {                        // 近場加大顆粒：向下補一粒
                    if (y0 + 1 <= y_last && y0 + 1 < CS_SCREEN && cs_in_band(x0, y0 + 1)) {
                        uint16_t* px2 = &buf[(size_t)(y0 + 1 - y_base) * CS_SCREEN + x0];
                        if (*px2 == 0) *px2 = col;
                    }
                }
            }
            if (x0 == x1 && y0 == y1) break;
            const int e2 = 2 * err;
            if (e2 >= ddy) { err += ddy; x0 += sx; }
            if (e2 <= ddx) { err += ddx; y0 += sy; }
        }
    }
}

// flush 掛鉤（同 naviui_ring_composite_rows 同款：切片起點 (0,y_first)）
void CyberStarfield::composite(uint16_t* buf, int y_first, int y_last) {
    if (y_first < 0) y_first = 0;
    if (y_last > CS_SCREEN - 1) y_last = CS_SCREEN - 1;
    if (y_first > y_last) return;
    cs_paint_slice(buf, y_first, y_first, y_last);
}

// 閒置幀自主補推：fb 直寫＋全寬 Y 帶推送（X 恆 0..465——§106g 治理紅線）
bool CyberStarfield::present(uint32_t now_ms) {
    if (s_level <= 0 || s_port == nullptr || s_port->fb == nullptr ||
        s_port->push_rect == nullptr || s_rows_y1 < s_rows_y0)
        return false;
    if (s_last_push_ms != 0 && (uint32_t)(now_ms - s_last_push_ms) < CS_PUSH_MIN_MS)
        return false;
    const int y0 = cs_clampi(s_rows_y0, 0, CS_SCREEN - 1);
    const int y1 = cs_clampi(s_rows_y1, 0, CS_SCREEN - 1);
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
//        CyberStarfield::updateTelemetry((uint16_t)car.speed,
//                                        (int16_t)(car.steeringAngle * 10), // 1°/tic→0.1°/tic
//                                        (uint8_t)car.gear, now);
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
