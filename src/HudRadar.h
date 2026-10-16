#pragma once
// ==============================================================================
// HudRadar — 近場 BLE 觀測面（P 檔泊車時先郁 radio）＋ 自家身份單次廣播 burst
// ==============================================================================
//
// 點解要獨立模組
// ----------------
// 「周圍有幾多部 Apple 裝置」呢個問題只可以靠**收得返嚟**嘅廣播包回答，而本倉嘅
// BLE 消費者已經有三個（TeslaSerial 後備掃、LedLink、NaviANCS），全部共用
// **同一個全域 `NimBLEScan` 單例**（NaviANCS.cpp 檔頭改動 2 把條規寫死：每輪起掃
// 自己重設回調，唔准「註冊一次＋交還」）。本模組照同一條規矩做第四個消費者，
// 因此：
//   · **唔另起 NimBLEScan**（根本起唔到第二個；`NimBLEDevice::getScan()` 係單例）；
//   · **唔開專屬任務**：掃描回調本身就喺 `nimble_host`（core0／pri21，
//     main.cpp:524–531 有源碼出處）執行 ⇒ 「Core 0 後臺」係**既有事實**，
//     起多一支任務只係再食內部 SRAM（§48／§115 立例嘅原因）。
//   · 排程 tick 掛 taskReadSerial（同 `naviAncsTick()` 同一個位置、同一理由）。
//
// ⚠ 呢度冇「測向」：BLE 廣播冇角度資訊，blip 嘅 `ang10` 係由 MAC 做 hash 產生嘅
//   **穩定裝飾座標**（同一部機唔會跳位），唔係量度值。真正量度到嘅只有 RSSI，
//   而 RSSI→距離係對數路徑模型嘅**估算**。介面唔准把兩者講成雷達實測。
//
// 廣播 burst 嘅邊界（用家已拍板：唔做高頻、只做一次）
// --------------------------------------------------
// burst 只切換**自己嘅身份**（company id 0xFFFF＝實驗用途，唔係任何廠商嘅註冊值），
// 負載內容係 TITA 自己嘅 marker ＋ 一行計數。`radarAdvCompanyGuard()` 係構造性硬閘：
// 傳入非 `RADAR_OWN_COMPANY_ID` 一律拒絕上 air 並計一筆 `advReject`。
// 冒充其他廠商嘅近場配對提示（會喺車外每一部陌生手機彈系統級視窗）唔喺本模組
// 嘅能力範圍，亦唔得喺本倉任何模組出現。
// ==============================================================================

#include <Arduino.h>
#include "HudFeatures.h"

#if HUD_GHOST_RADAR

#include <cstddef>
#include <cstdint>

#define RADAR_TRACK_CAP     24u   // 設備表容量（靜態陣列，零配置堆開銷）
#define RADAR_UI_BLIPS      12u   // 落屏目標點上限（超出只計數、唔畫）

enum RadarKind : uint8_t {
    RADAR_EMPTY = 0,
    RADAR_APPLE = 1,   // AD manufacturer data 前兩字節 == 0x004C（Apple 註冊 company id）
    RADAR_OTHER = 2
};

enum RadarState : uint8_t {
    RAD_OFF = 0,       // 閘冇開 ⇒ 完全唔碰 radio
    RAD_SCANNING,
    RAD_REST           // 讓路／退避中
};

/** 渲染面每幀讀一次嘅無分配快照。寫者＝nimble_host（Core 0），讀者＝TaskDisplay（Core 1）。 */
struct RadarSnapshot {
    uint16_t appleCount;
    uint16_t otherCount;
    uint8_t  blipN;
    uint8_t  blipKind[RADAR_UI_BLIPS];
    int8_t   blipRssi[RADAR_UI_BLIPS];
    uint16_t blipAng10[RADAR_UI_BLIPS];     // 0..3599（0.1°），裝飾用，見檔頭
    uint16_t blipDist10[RADAR_UI_BLIPS];    // 0..999 ⇒ 0.0..99.9 m，RSSI 推估
    uint8_t  scanState;
    uint8_t  burstPhase;                    // 0=閒 1=自身份廣播中
    uint32_t seenTotal;                     // 累計入表（去重後）
    uint32_t drops;                         // 表滿＋AD 畸形而丟掉嘅數
    uint32_t advReject;                     // 硬閘攔低嘅非自家 company id 請求
};

void hudRadarBegin();

/** 排程 tick：非阻塞，每輪至多一句 NimBLE 呼叫 ⇒ 唔准佢食 taskReadSerial 嘅餵食預算。 */
void hudRadarTick();

/** 泊車閘：只有用家拍板嘅狀態（P 檔＋泊定＋車況鏈未連＋config portal 未開）先准郁 radio。 */
void hudRadarGateSet(bool parkWant);

/** 取快照（Core 1 呼叫）。回傳 false ⇒ 本幀沿用上一份（攞唔到鎖／未就緒，寧可畫舊嘢）。 */
bool hudRadarSnapshot(RadarSnapshot* out);

/**
 * 請求一次「自家身份」廣播 burst。
 * @param dur_ms 上 air 時長；0⇒RADAR_BURST_DEF_MS，>RADAR_BURST_CEIL_MS 一律鉗到上限
 *               （唔准靠參數繞過上限）。
 * @return true＝已發起；false＝冷卻中／已有一次喺度／未就緒（原因落日誌）。
 * 失敗方向係「冇廣播」，唔係「廣播耐啲」。
 */
bool hudRadarBurstRequest(uint16_t dur_ms);

/** 上次 burst 實際落 air 嘅 AD 負載 hex（取證用；無 payload 時回傳空串）。 */
void hudRadarLastAdvHex(char* dst, size_t dstLen);

/** 累計完成嘅 burst 數（取證用；每次上 air＋還原成功先計一次）。 */
uint32_t hudRadarBurstDone();

#endif  // HUD_GHOST_RADAR
