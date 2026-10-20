// ============================================================================
//  HudConfig.h — 用家可改設定（NVS 持久層）：一張 kCfgFields 表同時餵 NVS 讀寫／
//  網頁欄位／輸入鉗位（key/min/max/default/label），唔會兩處漂移。
//  [紅線] 只喺**開機**套用：充電環 LUT／canvas 幾何喺 NaviUI::init 一次砌好，
//    行中改會令 LUT 同筆畫帶切口 ⇒ config 頁 save 完即重啟（見 HudPortal），唔做 live 重配。
//  [紅線] 預設值逐項等於改動前嘅 #define ⇒ 全新板／清 NVS 後行為＝出貨映像；唔准「順手改好啲嘅預設」。
//  配置喺 NVS 分區（partitions.csv 0x9000），OTA／USB 只寫 app 槽（0x20000/0x3A0000）⇒ 換 bin 照保留；
//    例外：換分區表嗰次會清 NVS（配置＋wchAddress／ledlink MAC 回預設，要重新配對）。
// ============================================================================
#ifndef TITA_HUD_CONFIG_H
#define TITA_HUD_CONFIG_H

#include <Arduino.h>
#include <stddef.h>

// 全部用 uint16 儲存：NVS putUShort／網頁 form／鉗位可以統一走一張表。
struct HudConfig {
    // 日夜亮度（main.cpp HUD_BRIGHT_*）
    uint16_t bright_day;         // 白天亮度 0..255
    uint16_t bright_night;       // 夜間／大燈／深色主題亮度下限
    uint16_t bright_day_boost;   // 早上模式車機亮度×2 之上外加量
    uint16_t night_start_hour;   // 夜間時間窗起（含）
    uint16_t night_end_hour;     // 夜間時間窗止（不含）
    // 四條熄屏證據門檻（秒）
    uint16_t link_idle_off_s;    // ① 斷流
    uint16_t no_pkt_force_off_s; // ② 完全無封包
    uint16_t data_frozen_off_s;  // ③ 內容指紋凍結
    uint16_t egress_off_s;       // ④ 落車（關門）後待機
    // 渲染節拍
    uint16_t telem_apply_min_ms; // 連續數值套用節流
    uint16_t fsd_min_update_ms;  // 光毯節拍基數
    uint16_t fsd_max_update_ms;  // 光毯退避封頂
    uint16_t fsd_deadband_cdeg;  // 舵角噪音閘，0.1°/tic
    // 充電環幾何＋動態
    uint16_t ring_w;             // 環寬（LUT cls 欄 4 bit＋遮蔽表 7 槽 ⇒ 上限 7）
    uint16_t ring_r_out;         // 墨跡外緣（上限 232＝屏半徑，唔准超出；預設 224 ⇒ 環落 218..224，同充電背景場外緣閘 216 留 2 px）
    uint16_t ring_tail_deg;      // 彗星帶長度（度）
    uint16_t ring_sweep_ms;      // 0 kW 基準週期
    uint16_t soc_green_above;    // SOC 分級：> 呢值＝綠
    uint16_t soc_red_above;      // SOC 分級：<= 呢值＝紅（必須 < green）
    uint16_t charge_limit_pct;   // 充電上限刻記（用家設定；0＝唔畫）。⚠ 總線冇呢欄讀取源⇒唔准假扮 bus truth／唔准拿 SOC 反推
    // LED 燈帶
    uint16_t led_enabled;        // 0=唔 Drive（效果請求亦唔发包）
    // 進入 config mode 嘅觸發源
    uint16_t trig_source;        // 0 右滾輪值／1 右鍵／2 左鍵／3 危險燈原因碼
    uint16_t trig_code;          // 匹配原值；255＝該欄任一非零值
    uint16_t trig_hold_s;        // 長按秒數
};

// 開機早期讀 NVS（必須喺 initNVS() 之後、任何使用點之前）；讀唔到／版本唔夾⇒全部預設值。
void hudConfigLoad();

// 寫回 NVS（網頁 save 用）。回 true ＝ 全部落盤成功。
bool hudConfigSave();

// 就地鉗位＋交叉校驗（例如 soc_red_above < soc_green_above）。回被改寫嘅項數。
int hudConfigClamp(HudConfig* c);

// 目前生效配置（只讀使用點；改動請經 hudConfigMutable()＋網頁→save→重啟）。
const HudConfig& hudCfg();
HudConfig* hudConfigMutable();

// ---- 供網頁／取證用嘅欄位元資料（單一真相：NVS 名、label、範圍、預設）----
enum CfgFieldKind : uint8_t { CFG_KIND_INT = 0, CFG_KIND_BOOL = 1, CFG_KIND_ENUM = 2 };

struct CfgField {
    const char* key;        // NVS key ＋ 網頁 form 名（<=15 字元，NVS 上限）
    const char* label;      // 網頁顯示名
    const char* unit;       // 顯示單位（可空字串）
    uint16_t    min_v, max_v, def_v;
    uint8_t     kind;       // CfgFieldKind
    uint8_t     offset;     // offsetof(HudConfig, ...)
    const char* const* opts;// CFG_KIND_ENUM：{"顯示文字",...}，結尾 nullptr；其他＝nullptr
};

extern const CfgField kCfgFields[];
extern const size_t kCfgFieldCount;

// 欄位目前值／預設值寫入
uint16_t hudCfgFieldValue(const CfgField& f);
void     hudCfgSetFieldValue(const CfgField& f, uint16_t v);

// 按 NVS key 搵欄位定義（唔識⇒nullptr）；呢個入口係俾 `~CFGSET=key=val` 枱架改單項，網頁直接行 kCfgFields 全表。
const CfgField* hudConfigFind(const char* key);

// ---- 單位換算 helper（NVS 存「秒」，使用點食「毫秒」；散落 `*1000u` 就係漂移源）----
uint32_t hudCfgLinkIdleOffMs();
uint32_t hudCfgNoPktForceOffMs();
uint32_t hudCfgDataFrozenOffMs();
uint32_t hudCfgEgressOffMs();
uint32_t hudCfgTelemApplyMinMs();
uint32_t hudCfgFsdMinUpdateMs();
uint32_t hudCfgFsdMaxUpdateMs();
uint32_t hudCfgRingSweepMs();

// 印一行 [CFG]（boot 取證＋網頁改後核對用）。
void hudConfigLog(const char* tag);

#endif  // TITA_HUD_CONFIG_H
