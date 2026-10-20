// ============================================================================
//  HudConfig.h — 用家可改設定（NVS 持久層，§124）
//  ----------------------------------------------------------------------------
//  做咩要獨立一層：
//    今日呢啲旋鈕全部係 `#define`／`static const`（main.cpp:322-331、
//    NaviUI.h:55-81、NaviUI.cpp:719-720）。要經 WiFi 改，就得有「開機讀 NVS →
//    覆蓋預設值 → 使用點食變數」呢一條鏈；表格式（key/min/max/default/label）
//    令 NVS 讀寫、網頁欄位、輸入鉗位用**同一份**定義，唔會兩處漂移。
//
//  生效時機：**只喺開機套用**（config 頁save完即重啟，見 HudPortal）。
//    唔做 live 重配：充電環 LUT／canvas 幾何喺 NaviUI::init 一次砌好，
//    行中改會搞到 LUT 同筆畫帶不一致（§106/§109 嗰類切口 bug）。
//
//  「燒錄唔影響配置」點做到：
//    配置喺 NVS 分區（partitions.csv 起點 0x9000），OTA／USB 燒錄只寫 app 槽
//    （0x20000 / 0x3A0000）⇒ 換 bin 照保留。呢個同 `diag` 命名空間嘅崩潰計數
//    跨重燒生存（main.cpp logBootCause）係同一條實證路徑。
//    ⚠ 例外：§124 換分區表嗰一次（nvs 20KB→64KB）會清 NVS ⇒ 配置同
//      wchAddress／ledlink MAC 回到預設，要重新配對；之後先係「換 bin 唔郁配置」。
//
//  預設值口徑：**逐項等於改動前嘅 #define 數值** ⇒ 全新板／NVS 清空後嘅行為
//    同今日出货映像零分別（呢條係回歸红线，唔准「順手改好啲嘅預設」）。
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
    uint16_t ring_r_out;         // 墨跡外緣（上限 232＝屏半徑，唔准超出；§170 預設 224
                                 //   ⇒ 環落 218..224，同充電背景場外緣閘 216 留 2 px 縫）
    uint16_t ring_tail_deg;      // 彗星帶長度（度）
    uint16_t ring_sweep_ms;      // 0 kW 基準週期
    uint16_t soc_green_above;    // SOC 分級：> 呢值＝綠
    uint16_t soc_red_above;      // SOC 分級：<= 呢值＝紅（必須 < green）
    // §175（用家「充電上限刻記 刪除」）：`charge_limit_pct`／NVS key `chg_limit`／`[CFG] chg=`
    //   全部退場——§174 先刪咗渲染（環帶上嗰條 80% 徑向列），本批連旋鈕一齊拆，唔留冇消費者嘅
    //   config 欄（升 `kCfgVersion` 3 ⇒ 舊 NVS 整表回預設）。⚠ 呢度唔係「暫時收埋」：總線本來
    //   就冇 charge limit 讀取源（2026-10-19 grep 實證），日後若車俾到真值，先至值得再開新欄。
    // LED 燈帶
    uint16_t led_enabled;        // 0=唔 Drive（效果請求亦唔发包）
    // 進入 config mode 嘅觸發源
    uint16_t trig_source;        // 0 右滾輪值／1 右鍵／2 左鍵／3 危險燈原因碼
    uint16_t trig_code;          // 匹配原值；255＝該欄任一非零值
    uint16_t trig_hold_s;        // 長按秒數
};

// 開機早期讀 NVS（必須喺 initNVS() 之後、任何使用點之前）。
// 讀唔到／首次出货 ⇒ 全部預設值，印一行 [CFG] src=fresh。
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

// 按 NVS key 搵欄位定義（唔識 ⇒ nullptr）。網頁直接行 kCfgFields 全表，
// 呢個入口係留給 `~CFGSET=key=val`（USB/BLE 枱架改單項）用。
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
