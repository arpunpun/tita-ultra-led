// ============================================================================
//  HudConfig.cpp — 設定表 ＋ NVS 讀寫（見 HudConfig.h 檔頭設計說明）
// ============================================================================
#include "HudConfig.h"
#include <Preferences.h>
#include <stddef.h>
#include <string.h>

static const char kCfgNvsNs[]  = "hudcfg";
static const char kCfgNvsVer[] = "ver";
// 欄位清單一改（加／刪／改語義）就升呢個數：版本唔夾 ⇒ 全部回預設，
// 唔准「舊 NVS 嘅 6 讀成新語義嘅 6」咁靜默錯配。
//   v1→v2（§170）：加 chg_limit ＋ ring_r 預設 232→224——舊枱架 NVS 有 232 會蓋新預設，
//   升版先至保证「充電環真係落喺 218..224」係板上而家嘅事實，唔係我講嘅。
static const uint16_t kCfgVersion = 2;

static HudConfig s_cfg;   // 目前生效配置（開機套用，行中唯讀）

// ----------------------------------------------------------------------------
// 單一真相表：NVS key／網頁 form 名／顯示名／單位／範圍／預設／類型／結構偏移
//   預設值逐項等於 §124 改動前嘅 #define（HudConfig.h 檔頭紅線）。
// ----------------------------------------------------------------------------
static const char* const kTrigSourceOpts[] = {
    "方向盤右滾輪值", "方向盤右控制鍵", "方向盤左控制鍵", "危險燈原因碼", nullptr
};

const CfgField kCfgFields[] = {
    // key            label                unit     min  max  def          kind        offset                    opts
    {"br_day",        "白天亮度",          "",        0, 255,   200, CFG_KIND_INT, offsetof(HudConfig, bright_day),        nullptr},
    {"br_night",      "夜間亮度",          "",        0, 255,    75, CFG_KIND_INT, offsetof(HudConfig, bright_night),      nullptr},
    {"br_boost",      "早上加亮",          "",        0, 255,    56, CFG_KIND_INT, offsetof(HudConfig, bright_day_boost),  nullptr},
    {"night_from",    "夜間時段開始",      "時",      0,  23,    19, CFG_KIND_INT, offsetof(HudConfig, night_start_hour),  nullptr},
    {"night_to",      "夜間時段結束",      "時",      0,  23,     6, CFG_KIND_INT, offsetof(HudConfig, night_end_hour),    nullptr},
    {"off_idle",      "斷流熄屏",          "秒",      1, 600,     8, CFG_KIND_INT, offsetof(HudConfig, link_idle_off_s),   nullptr},
    {"off_nopkt",     "無封包熄屏",        "秒",     30, 3600,   180, CFG_KIND_INT, offsetof(HudConfig, no_pkt_force_off_s), nullptr},
    {"off_frozen",    "數據凍結熄屏",      "秒",     10, 3600,   120, CFG_KIND_INT, offsetof(HudConfig, data_frozen_off_s), nullptr},
    {"off_egress",    "落車後熄屏",        "秒",      5, 3600,    45, CFG_KIND_INT, offsetof(HudConfig, egress_off_s),      nullptr},
    {"telem_ms",      "車況套用節流",      "毫秒",   16, 500,    50, CFG_KIND_INT, offsetof(HudConfig, telem_apply_min_ms), nullptr},
    {"fsd_base",      "光毯節拍基數",      "毫秒",   20, 1000,    45, CFG_KIND_INT, offsetof(HudConfig, fsd_min_update_ms), nullptr},
    {"fsd_max",       "光毯退避封頂",      "毫秒",  200, 5000,  1200, CFG_KIND_INT, offsetof(HudConfig, fsd_max_update_ms), nullptr},
    {"fsd_dead",      "舵角噪音閘",        "0.1°",    0, 1000,    15, CFG_KIND_INT, offsetof(HudConfig, fsd_deadband_cdeg), nullptr},
    {"ring_w",        "充電環寬",          "像素",    2,   7,     6, CFG_KIND_INT, offsetof(HudConfig, ring_w),            nullptr},
    // §170：預設 232→224——充電背景場（ChargeEnergyField）外緣閘 216，SOC 環要落返喺
    //   218..224 先至同「向心場／前景數字」三者有得分；232 係舊預設（屏半徑），max 照留
    //   232 俾枱架同 D/R/N 警告弧（呢啲唔食 ring_r）對照。⚠ 舊 NVS 已經存入 232 嘅板
    //   ⇒ kCfgVersion 升呢會整表回預設，需 `bash tools/bench_reset.sh` 一次先見新几何。
    {"ring_r",        "充電環外緣半徑",    "像素",  200, 232,   224, CFG_KIND_INT, offsetof(HudConfig, ring_r_out),        nullptr},
    {"ring_tail",     "彗星帶長度",        "度",      5, 180,    40, CFG_KIND_INT, offsetof(HudConfig, ring_tail_deg),     nullptr},
    {"ring_sweep",    "彗星掃一圈基準",    "毫秒",  500, 20000,  3000, CFG_KIND_INT, offsetof(HudConfig, ring_sweep_ms),   nullptr},
    {"soc_green",     "綠電量門檻",        "%",       2, 100,    50, CFG_KIND_INT, offsetof(HudConfig, soc_green_above),   nullptr},
    {"soc_red",       "紅電量門檻",        "%",       0,  99,    20, CFG_KIND_INT, offsetof(HudConfig, soc_red_above),     nullptr},
    // 充電上限刻記（用家規格 80%）。⚠ 呢度係**用家設定**，唔係車嘅讀數：raw76／vdfGet
    //   全部冇 charge limit 欄（2026-10-19 grep 實證）⇒ 唔准拿 SOC 或提示音反推填呢格。
    //   0＝唔畫刻記（車主用「充電到滿」策略時嘅正當狀態，唔係關功能）。
    {"chg_limit",     "充電上限刻記",      "%",       0, 100,    80, CFG_KIND_INT, offsetof(HudConfig, charge_limit_pct),  nullptr},
    {"led_on",        "LED 燈帶效果",      "",        0,   1,     1, CFG_KIND_BOOL, offsetof(HudConfig, led_enabled),      nullptr},
    {"trig_src",      "Config 觸發來源",   "",        0,   3,     0, CFG_KIND_ENUM, offsetof(HudConfig, trig_source),      kTrigSourceOpts},
    {"trig_code",     "觸發匹配碼",        "",        0, 255,   255, CFG_KIND_INT, offsetof(HudConfig, trig_code),         nullptr},
    {"trig_hold",     "長按時長",          "秒",      1,  30,     5, CFG_KIND_INT, offsetof(HudConfig, trig_hold_s),       nullptr},
};
const size_t kCfgFieldCount = sizeof(kCfgFields) / sizeof(kCfgFields[0]);

static void hudConfigSetDefaults() {
    uint8_t* base = reinterpret_cast<uint8_t*>(&s_cfg);
    for (size_t i = 0; i < kCfgFieldCount; i++) {
        const CfgField& f = kCfgFields[i];
        *reinterpret_cast<uint16_t*>(base + f.offset) = f.def_v;
    }
}

int hudConfigClamp(HudConfig* c) {
    uint8_t* base = reinterpret_cast<uint8_t*>(c);
    int fixed = 0;
    for (size_t i = 0; i < kCfgFieldCount; i++) {
        const CfgField& f = kCfgFields[i];
        uint16_t* slot = reinterpret_cast<uint16_t*>(base + f.offset);
        uint16_t v = *slot;
        if (v < f.min_v) { v = f.min_v; }
        if (v > f.max_v) { v = f.max_v; }
        if (v != *slot) { *slot = v; fixed++; }
    }
    // 交叉校驗：分級閾必須留返「橙」呢一段，否則橙 tier 結構上消失（§92① 語義）。
    if (c->soc_red_above >= c->soc_green_above) {
        c->soc_red_above = (c->soc_green_above > 21u) ? 20u
                                                      : (c->soc_green_above > 0u ? c->soc_green_above - 1u : 0u);
        fixed++;
    }
    return fixed;
}

const HudConfig& hudCfg() { return s_cfg; }
HudConfig* hudConfigMutable() { return &s_cfg; }

uint16_t hudCfgFieldValue(const CfgField& f) {
    const uint8_t* base = reinterpret_cast<const uint8_t*>(&s_cfg);
    return *reinterpret_cast<const uint16_t*>(base + f.offset);
}

void hudCfgSetFieldValue(const CfgField& f, uint16_t v) {
    uint8_t* base = reinterpret_cast<uint8_t*>(&s_cfg);
    *reinterpret_cast<uint16_t*>(base + f.offset) = v;
}

const CfgField* hudConfigFind(const char* key) {
    if (!key || !*key) return nullptr;
    for (size_t i = 0; i < kCfgFieldCount; i++) {
        if (strcmp(kCfgFields[i].key, key) == 0) return &kCfgFields[i];
    }
    return nullptr;
}

// ---- 單位換算：NVS 存秒，使用點食毫秒（表已鉗住上限 3600 s ⇒ 唔會溢位）----
uint32_t hudCfgLinkIdleOffMs()     { return (uint32_t)s_cfg.link_idle_off_s * 1000u; }
uint32_t hudCfgNoPktForceOffMs()   { return (uint32_t)s_cfg.no_pkt_force_off_s * 1000u; }
uint32_t hudCfgDataFrozenOffMs()   { return (uint32_t)s_cfg.data_frozen_off_s * 1000u; }
uint32_t hudCfgEgressOffMs()       { return (uint32_t)s_cfg.egress_off_s * 1000u; }
uint32_t hudCfgTelemApplyMinMs()   { return (uint32_t)s_cfg.telem_apply_min_ms; }
uint32_t hudCfgFsdMinUpdateMs()    { return (uint32_t)s_cfg.fsd_min_update_ms; }
uint32_t hudCfgFsdMaxUpdateMs()    { return (uint32_t)s_cfg.fsd_max_update_ms; }
uint32_t hudCfgRingSweepMs()       { return (uint32_t)s_cfg.ring_sweep_ms; }

void hudConfigLoad() {
    hudConfigSetDefaults();
    const char* src = "default";
    int fixed = 0;
    Preferences p;
    uint16_t ver = 0;
    if (p.begin(kCfgNvsNs, true)) {
        ver = p.getUShort(kCfgNvsVer, 0);
        if (ver == kCfgVersion) {
            uint8_t* base = reinterpret_cast<uint8_t*>(&s_cfg);
            for (size_t i = 0; i < kCfgFieldCount; i++) {
                const CfgField& f = kCfgFields[i];
                *reinterpret_cast<uint16_t*>(base + f.offset) =
                    p.getUShort(f.key, f.def_v);
            }
            src = "nvs";
        } else {
            src = "ver-mismatch";   // 旧佈局：宁可全回预设，唔准错配语义
        }
        p.end();
    } else {
        src = "nvs-unavailable";
    }
    fixed = hudConfigClamp(&s_cfg);
    hudConfigLog(src);
    if (fixed) Serial.printf("[CFG] clamped=%d\n", fixed);
}

bool hudConfigSave() {
    hudConfigClamp(&s_cfg);
    Preferences p;
    if (!p.begin(kCfgNvsNs, false)) {
        Serial.println("[CFG] save FAILED: nvs begin");
        return false;
    }
    bool ok = p.putUShort(kCfgNvsVer, kCfgVersion);
    const uint8_t* base = reinterpret_cast<const uint8_t*>(&s_cfg);
    for (size_t i = 0; i < kCfgFieldCount && ok; i++) {
        const CfgField& f = kCfgFields[i];
        ok = p.putUShort(f.key, *reinterpret_cast<const uint16_t*>(base + f.offset));
    }
    p.end();
    Serial.printf("[CFG] save %s\n", ok ? "ok" : "FAILED");
    return ok;
}

void hudConfigLog(const char* tag) {
    Serial.printf("[CFG] src=%s br=%u/%u/%u night=%u..%u off=%u/%u/%u/%u "
                  "telem=%u fsd=%u..%u dead=%u ring=%u r=%u tail=%u sweep=%u "
                  "soc=%u/%u chg=%u led=%u trig=%u/%u/%us\n",
                  tag ? tag : "?",
                  s_cfg.bright_day, s_cfg.bright_night, s_cfg.bright_day_boost,
                  s_cfg.night_start_hour, s_cfg.night_end_hour,
                  s_cfg.link_idle_off_s, s_cfg.no_pkt_force_off_s,
                  s_cfg.data_frozen_off_s, s_cfg.egress_off_s,
                  s_cfg.telem_apply_min_ms, s_cfg.fsd_min_update_ms,
                  s_cfg.fsd_max_update_ms, s_cfg.fsd_deadband_cdeg,
                  s_cfg.ring_w, s_cfg.ring_r_out, s_cfg.ring_tail_deg,
                  s_cfg.ring_sweep_ms, s_cfg.soc_green_above, s_cfg.soc_red_above,
                  s_cfg.charge_limit_pct,
                  s_cfg.led_enabled, s_cfg.trig_source, s_cfg.trig_code,
                  s_cfg.trig_hold_s);
}
