// ============================================================================
//  HudRadar.cpp — 近場 BLE 觀測面＋自家身份單次廣播 burst
//  ----------------------------------------------------------------------------
//  分層（邊行喺邊個核，係呢檔唯一要睈實嘅嘢）：
//    · 觀測回調 = nimble_host（core0／pri21，main.cpp:524–531 有源碼出處）。只做
//      「解 AD → 入表 → 計數」，唔印 Serial、唔配置堆、唔叫其他模組。
//    · 排程 tick = taskReadSerial（core1，同 `naviAncsTick()` 同一個位置）。每輪至多
//      一句非阻塞 NimBLE 呼叫 ⇒ 唔准食佇列餵食預算。
//      ⚠ 一定要三參數非阻塞多載：`scan->start(0, false)` 會解析到阻塞版
//        （NimBLEScan.h:65–66）＋duration 0 轉 BLE_HS_FOREVER ⇒ 餵食點永久卡死。
//        呢條指紋寫喺 NaviANCS.cpp:859–863，本檔照同一條規走。
//    · 廣播 = 只准自家 company id 0xFFFF，構造性硬閘見 radarAdvCompanyGuard()。
// ============================================================================
#include "HudFeatures.h"

#if HUD_GHOST_RADAR

#include "HudRadar.h"
#include "HudBleServer.h"      // hudBleServerName()：廣播名稱唯一來源，唔准本檔再抄一次字面量
#include "FlightLog.h"

#include <NimBLEDevice.h>
#include <cstdio>
#include <cstring>
#include <cmath>

// FlightLog：Serial 輸出同時鏡射到 flash（見 FlightLog.h）
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// ---- 參數 -------------------------------------------------------------------
#define RADAR_SCAN_ON_MS        300u    // 每輪掃描窗（30% duty；留返 70% 俾其他三個消費者）
#define RADAR_SCAN_OFF_MS       900u
#define RADAR_STALE_MS          3500u   // 超過一個半窗冇再見到 ⇒ 當佢走咗
#define RADAR_MIN_RSSI          (-95)   // 弱到呢度以下嘅包唔入表（噪聲，唔係「遠嘅設備」）
#define RADAR_RSSI_AT_1M        (-59)   // 對數路徑模型參考值（得返枱架實測先至值得改呢行）
#define RADAR_PATH_EXP          (2.5f)  // 路徑損耗指數 n
#define RADAR_BURST_DEF_MS      100u    // 用家拍板嘅預設時長（單次，唔重複）
#define RADAR_BURST_CEIL_MS     250u    // 硬上限：dur_ms 俾用家傳，呢行係唯一天花板
#define RADAR_BURST_COOLDOWN_MS 2000u
#define RADAR_LOG_PERIOD_MS     5000u
#define RADAR_OWN_COMPANY_ID    0xFFFFu // Bluetooth SIG「實驗用途」段；唔係任何廠商註冊值
#define RADAR_MARKER_VER        0x01u
#define RADAR_ADV_PAYLOAD_MAX   31u     // BLE 傳統廣播 AD 結構上限

#define RADAR_MFG_AD_TYPE       0xFFu
#define RADAR_APPLE_CID_LO      0x4Cu   // 0x004C little-endian 第一字節
#define RADAR_APPLE_CID_HI      0x00u

// ---- 設備表（靜態，零 heap）--------------------------------------------------
struct RadarTrack {
    uint8_t  mac[6];
    uint8_t  kind;
    int8_t   rssi;
    uint16_t ang10;        // 由 MAC hash 嚟 ⇒ 同一部機永遠同一角度（裝飾，唔係測向）
    uint16_t dist10;       // 0.0 m 單位
    uint32_t lastSeenMs;
    bool     used;
};

static RadarTrack      s_track[RADAR_TRACK_CAP];
static portMUX_TYPE    s_mux = portMUX_INITIALIZER_UNLOCKED;   // 表＋計數唯一閘
static RadarState      s_state    = RAD_OFF;
static uint32_t        s_stateMs  = 0;
static uint32_t        s_lastLogMs = 0;
static bool            s_parkWant = false;

static uint32_t s_seenTotal = 0;
static uint32_t s_drops     = 0;
static uint32_t s_malformed = 0;
static uint32_t s_advReject = 0;

// burst 狀態
static uint32_t s_burstUntilMs = 0;
static uint32_t s_burstLastMs  = 0;   // 結束時刻，冷卻基準
static uint32_t s_burstDone    = 0;
static uint32_t s_burstSeq     = 0;
static bool     s_advWasOn     = false;
static char     s_advHex[3u * RADAR_ADV_PAYLOAD_MAX + 4u] = "";

// ---- 小工具 -----------------------------------------------------------------
static uint16_t radarAng10Of(const uint8_t* mac)
{
    // FNV-1a 32→0.1°：穩定、便宜、唔需要存額外狀態。BLE 冇測向能力，呢個角度
    // 只保證「同一部機唔會跳位」，唔代表佢真係喺嗰個方向。
    uint32_t h = 2166136261u;
    for (uint8_t i = 0; i < 6; ++i) { h ^= mac[i]; h *= 16777619u; }
    return (uint16_t)(h % 3600u);
}

static uint16_t radarDist10Of(int8_t rssi)
{
    // d = 10^((RSSI@1m − RSSI) / 10n)，鉗 0.3..30 m。呢個數係**可視化尺度**，
    // 唔係量度值；介面唔准把它講成「距離實測」。
    const float expo = ((float)RADAR_RSSI_AT_1M - (float)rssi) / (10.0f * RADAR_PATH_EXP);
    float d = powf(10.0f, expo);
    if (d < 0.3f) d = 0.3f;
    if (d > 30.0f) d = 30.0f;
    return (uint16_t)(d * 10.0f + 0.5f);
}

/** 行 AD 結構搵 Apple company id。回 1=Apple／0=非 Apple／-1=AD 截短（唔准猜）。
 *  唔用 `getManufacturerData()`：1.4.3 佢 return `field->length - 1`
 *  （NimBLEAdvertisedDevice.cpp:165–177），長度口徑同佢自己嘅例子唔一致；
 *  自己行結構就冇呢份歧義，而且零 std::string 分配（回調喺 Core 0）。 */
static int8_t radarClassify(const uint8_t* p, size_t len)
{
    size_t i = 0;
    while (i + 1u < len) {
        const uint8_t adLen = p[i];
        if (adLen == 0) break;
        if (i + 1u + adLen > len) return -1;              // 截短 ⇒ 呢包當冇數據
        const uint8_t type = p[i + 1u];
        const uint8_t* data = &p[i + 2u];
        const uint8_t dlen = (uint8_t)(adLen - 1u);
        if (type == RADAR_MFG_AD_TYPE && dlen >= 2u &&
            data[0] == RADAR_APPLE_CID_LO && data[1] == RADAR_APPLE_CID_HI) {
            return 1;
        }
        i += 1u + adLen;
    }
    return 0;
}

// ---- Core 0：回調只做「解 → 入表」------------------------------------------
class RadarScanCallbacks : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice* dev) override
    {
        if (dev == nullptr) return;
        const int rssi = dev->getRSSI();
        if (rssi < RADAR_MIN_RSSI) return;

        const uint8_t* payload = dev->getPayload();
        const size_t plen = dev->getPayloadLength();
        if (payload == nullptr || plen == 0) return;

        const uint8_t* mac = dev->getAddress().getNative();
        if (mac == nullptr) return;

        const int8_t cls = radarClassify(payload, plen);
        if (cls < 0) { portENTER_CRITICAL(&s_mux); ++s_malformed; portEXIT_CRITICAL(&s_mux); return; }

        const uint32_t now = millis();

        portENTER_CRITICAL(&s_mux);
        RadarTrack* slot = nullptr;
        RadarTrack* lru = &s_track[0];
        for (uint8_t i = 0; i < RADAR_TRACK_CAP; ++i) {
            RadarTrack* t = &s_track[i];
            if (!t->used) { if (slot == nullptr) slot = t; continue; }
            if (memcmp(t->mac, mac, 6) == 0) { slot = t; break; }
            if (t->lastSeenMs < lru->lastSeenMs) lru = t;
        }
        if (slot == nullptr || slot == lru) {
            slot = lru;                 // 表滿 ⇒ 擠走最舊嗰個，唔擴容、唔 alloc
            ++s_drops;
        }
        memcpy(slot->mac, mac, 6);
        slot->kind = (cls == 1) ? RADAR_APPLE : RADAR_OTHER;
        slot->rssi = (int8_t)rssi;
        slot->dist10 = radarDist10Of((int8_t)rssi);
        slot->ang10 = radarAng10Of(mac);
        slot->lastSeenMs = now;
        slot->used = true;
        ++s_seenTotal;
        portEXIT_CRITICAL(&s_mux);
    }
};

static RadarScanCallbacks s_scanCb;

// ---- 讓路判據（同 ANCS 一條規：唔搶單例）------------------------------------
static bool radarScanBusyByOthers()
{
    NimBLEScan* scan = NimBLEDevice::getScan();
    return scan && scan->isScanning();
}

static void radarStartScan()
{
    NimBLEScan* scan = NimBLEDevice::getScan();
    if (scan == nullptr) return;
    scan->setAdvertisedDeviceCallbacks(&s_scanCb, false);   // 每輪自己重設（NaviANCS 檔頭改動 2）
    scan->setActiveScan(true);
    scan->setInterval(400);
    scan->setWindow(24);                    // 比 ANCS 嘅 30 更省：觀測面唔需要食晒服務清單
    scan->start(RADAR_SCAN_ON_MS / 1000, nullptr, false);   // ★ 三參數非阻塞版，見檔頭
    s_state = RAD_SCANNING;
    s_stateMs = millis();
}

static void radarStopScan()
{
    NimBLEScan* scan = NimBLEDevice::getScan();
    if (scan && scan->isScanning()) scan->stop();
    s_state = RAD_REST;
    s_stateMs = millis();
}

// ---- 廣播：只准自家身份 ------------------------------------------------------
static bool radarAdvCompanyGuard(uint16_t companyId)
{
    if (companyId == RADAR_OWN_COMPANY_ID) return true;
    // 構造性硬閘：任何非自家 company id（包含 0x004C＝Apple）一律唔准上 air。
    // 失敗方向＝「冇廣播＋一筆計數」，唔係「照做但收短」。冒充他方近場配對提示
    // 會喺車外每一部陌生手機彈系統級視窗——呢個唔係本模組嘅能力範圍。
    portENTER_CRITICAL(&s_mux);
    ++s_advReject;
    portEXIT_CRITICAL(&s_mux);
    return false;
}

static bool radarAdvPush(uint16_t dur_ms)
{
    if (!radarAdvCompanyGuard(RADAR_OWN_COMPANY_ID)) return false;

    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    if (adv == nullptr) return false;

    const char* name = hudBleServerName();
    const size_t nameLen = strlen(name);

    // marker 前兩字節即 company id（LE），所以 mfg AD 總長 = 2 + sizeof(marker)。
    uint8_t marker[9];
    marker[0] = (uint8_t)(RADAR_OWN_COMPANY_ID & 0xFFu);
    marker[1] = (uint8_t)(RADAR_OWN_COMPANY_ID >> 8);
    marker[2] = RADAR_MARKER_VER;
    marker[3] = (uint8_t)(s_burstSeq & 0xFFu);
    marker[4] = 'R';                 // 「觀測面自身上 air」標記，唔係任何廠商提示
    marker[5] = (uint8_t)dur_ms;
    {
        portENTER_CRITICAL(&s_mux);
        marker[6] = (uint8_t)(s_seenTotal & 0xFFu);
        marker[7] = (uint8_t)((s_seenTotal >> 8) & 0xFFu);
        marker[8] = (uint8_t)(s_drops & 0xFFu);
        portEXIT_CRITICAL(&s_mux);
    }

    // 31 B 上限：flags(3) + name AD(2+nameLen) + mfg AD(2+sizeof(marker))
    const size_t total = 3u + (2u + nameLen) + (2u + sizeof(marker));
    if (total > RADAR_ADV_PAYLOAD_MAX) {
        Serial.printf("[RADAR] burst 負載 %u B > 31 B ⇒ 唔發出（唔准截短包裝）\n", (unsigned)total);
        return false;
    }

    std::vector<uint8_t> mfg(marker, marker + sizeof(marker));

    // ⚠ 用 `setManufacturerData()`＋`reset()`，**唔准**用 `setAdvertisementData()`：
    //   後者係即刻 `ble_gap_adv_set_data()` 並把 `m_customAdvData=true` 永久閂起
    //   （NimBLEAdvertising.cpp:374–384），之後 `start()` 唔再行預設負載組裝路徑
    //   ⇒ 「還原」還唔到開機嗰份（flags／tx power／name_is_complete 全部由預設組裝
    //   先至有）。`reset()`（:46–76）先係真正嘅復原點：name 由
    //   `ble_svc_gap_device_name()`（即 `NimBLEDevice::init()` 個名）重新推，
    //   flags＝GEN_DISC|BREDR_UNSUP、`m_customAdvData=false` ⇒ 逐位返到出廠狀態。
    adv->stop();
    adv->setManufacturerData(mfg);
    const bool on = adv->start();

    // 取證：印我哋**實際-set 嘅 marker 字節**。唔準在這裡砌「完整空中負載」：
    //   flags／name 兩段係 `start()` 入面由預設組裝路徑先至加得落，喺呢度手抄
    //   一次就係一份可能同真相唔符嘅偽證據（要睈真負載請用手機 nRF 掃）。
    if (on) {
        size_t o = 0;
        for (size_t i = 0; i < sizeof(marker) && o + 3u < sizeof(s_advHex); ++i) {
            o += (size_t)snprintf(s_advHex + o, sizeof(s_advHex) - o, "%02X%s",
                                  (unsigned)marker[i], (i + 1u < sizeof(marker)) ? " " : "");
        }
    }
    return on;
}

static void radarAdvRestore()
{
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    if (adv == nullptr) return;
    adv->reset();                                  // 見上面 ⚠ 段：呢先係真・復原點
    if (s_advWasOn) adv->start();
}

// ---- 公開 API ---------------------------------------------------------------
void hudRadarBegin()
{
    memset(s_track, 0, sizeof(s_track));
    s_state = RAD_OFF;
    s_stateMs = millis();
    s_lastLogMs = s_stateMs;
    Serial.printf("[RADAR] 觀測面就緒（cap=%u blips=%u ceil=%ums cool=%ums）\n",
                  (unsigned)RADAR_TRACK_CAP, (unsigned)RADAR_UI_BLIPS,
                  (unsigned)RADAR_BURST_CEIL_MS, (unsigned)RADAR_BURST_COOLDOWN_MS);
}

void hudRadarGateSet(bool parkWant)
{
    if (parkWant == s_parkWant) return;
    s_parkWant = parkWant;
    if (!parkWant && s_state == RAD_SCANNING) radarStopScan();
    // burst 唔靠呢個閘收口：佢有自己嘅 deadline，見 tick。
}

bool hudRadarBurstRequest(uint16_t dur_ms)
{
    if (dur_ms == 0) dur_ms = RADAR_BURST_DEF_MS;
    if (dur_ms > RADAR_BURST_CEIL_MS) dur_ms = RADAR_BURST_CEIL_MS;

    const uint32_t now = millis();
    if (s_burstUntilMs != 0) {
        Serial.println("[RADAR] burst 拒絕：已有一次喺度（單次語義，唔排佇列）");
        return false;
    }
    if (s_burstLastMs != 0 && (uint32_t)(now - s_burstLastMs) < RADAR_BURST_COOLDOWN_MS) {
        Serial.printf("[RADAR] burst 拒絕：冷卻中（剩 %u ms）\n",
                      (unsigned)(RADAR_BURST_COOLDOWN_MS - (uint32_t)(now - s_burstLastMs)));
        return false;
    }
    if (!s_parkWant) {
        Serial.println("[RADAR] burst 拒絕：泊車閘未開（P＋泊定＋車況鏈未連）");
        return false;
    }
    NimBLEAdvertising* adv = NimBLEDevice::getAdvertising();
    if (adv == nullptr) {
        Serial.println("[RADAR] burst 拒絕：NimBLE 未就緒（config mode 已 deinit？）");
        return false;
    }

    s_advWasOn = adv->isAdvertising();
    ++s_burstSeq;
    if (!radarAdvPush(dur_ms)) {
        radarAdvRestore();
        Serial.println("[RADAR] burst 失敗：setManufacturerData/start 冇效（已還原）");
        return false;
    }
    s_burstUntilMs = now + dur_ms;
    Serial.printf("[RADAR] burst #%u 自家身份 %ums adv_was_on=%d hex=%s\n",
                  (unsigned)s_burstSeq, (unsigned)dur_ms, s_advWasOn ? 1 : 0, s_advHex);
    return true;
}

void hudRadarTick()
{
    const uint32_t now = millis();

    // ---- burst 出口：唯一收口點係 deadline，唔係呼叫端嘅良心 ----
    if (s_burstUntilMs != 0 && (uint32_t)(now - s_burstUntilMs) < 0x80000000u) {
        radarAdvRestore();
        s_burstUntilMs = 0;
        s_burstLastMs = now;
        ++s_burstDone;
        Serial.printf("[RADAR] burst #%u 結束 ⇒ 已還原正常廣播（done=%lu）\n",
                      (unsigned)s_burstSeq, (unsigned long)s_burstDone);
    }

    // ---- 掃描排程 ----
    if (s_parkWant) {
        switch (s_state) {
        case RAD_OFF:
            if (radarScanBusyByOthers()) { s_state = RAD_REST; s_stateMs = now; }
            else radarStartScan();
            break;
        case RAD_SCANNING: {
            NimBLEScan* scan = NimBLEDevice::getScan();
            if (!scan || !scan->isScanning()) {            // 窗期自己收咗
                s_state = RAD_REST;
                s_stateMs = now;
            } else if ((uint32_t)(now - s_stateMs) >= RADAR_SCAN_ON_MS + 1000u) {
                radarStopScan();                           // 兜底：窗期唔肯自己收 ⇒ 強制停
            }
            break;
        }
        case RAD_REST:
            if ((uint32_t)(now - s_stateMs) >= RADAR_SCAN_OFF_MS) {
                if (radarScanBusyByOthers()) s_stateMs = now;
                else radarStartScan();
            }
            break;
        }
    } else if (s_state == RAD_SCANNING) {
        radarStopScan();
    }

    // ---- 心跳取證：得閘開住先至印（泊車閒置唔准養一條每 5 s 嘅串口流）----
    if (s_parkWant && (uint32_t)(now - s_lastLogMs) >= RADAR_LOG_PERIOD_MS) {
        s_lastLogMs = now;
        uint16_t apple = 0, other = 0;
        portENTER_CRITICAL(&s_mux);
        for (uint8_t i = 0; i < RADAR_TRACK_CAP; ++i) {
            const RadarTrack* t = &s_track[i];
            if (!t->used) continue;
            if ((uint32_t)(now - t->lastSeenMs) > RADAR_STALE_MS) continue;
            if (t->kind == RADAR_APPLE) ++apple; else ++other;
        }
        const uint32_t seen = s_seenTotal, drops = s_drops,
                       mal = s_malformed, rej = s_advReject;
        portEXIT_CRITICAL(&s_mux);
        Serial.printf("[RADAR] st=%s ios=%u other=%u seen=%lu drop=%lu malform=%lu adv_rej=%lu\n",
                      s_state == RAD_SCANNING ? "SCAN" : (s_state == RAD_REST ? "REST" : "OFF"),
                      (unsigned)apple, (unsigned)other, (unsigned long)seen,
                      (unsigned long)drops, (unsigned long)mal, (unsigned long)rej);
    }
}

bool hudRadarSnapshot(RadarSnapshot* out)
{
    if (out == nullptr) return false;
    const uint32_t now = millis();

    // 臨界區內容＝24 項線性掃＋12 項複製（無alloc、無 Serial、無 NimBLE 呼叫）
    // ⇒ 微秒級封頂，唔會構成 §優化#7 嗰類「渲染路徑中央阻塞」。
    portENTER_CRITICAL(&s_mux);
    memset(out, 0, sizeof(*out));
    out->scanState = (uint8_t)s_state;
    out->burstPhase = (s_burstUntilMs != 0) ? 1u : 0u;
    out->seenTotal = s_seenTotal;
    out->drops = s_drops;
    out->advReject = s_advReject;

    RadarTrack* picked[RADAR_UI_BLIPS];
    uint8_t pn = 0;
    for (uint8_t pass = 0; pass < 2; ++pass) {           // Apple 優先落屏，其先其他
        for (uint8_t i = 0; i < RADAR_TRACK_CAP && pn < RADAR_UI_BLIPS; ++i) {
            RadarTrack* t = &s_track[i];
            if (!t->used) continue;
            if ((uint32_t)(now - t->lastSeenMs) > RADAR_STALE_MS) continue;
            if (pass == 0) {
                if (t->kind == RADAR_APPLE) picked[pn++] = t;
            } else if (t->kind != RADAR_APPLE) {
                picked[pn++] = t;
            }
        }
    }
    for (uint8_t k = 0; k < pn; ++k) {
        out->blipKind[k] = picked[k]->kind;
        out->blipRssi[k] = picked[k]->rssi;
        out->blipAng10[k] = picked[k]->ang10;
        out->blipDist10[k] = picked[k]->dist10;
    }
    out->blipN = pn;
    for (uint8_t i = 0; i < RADAR_TRACK_CAP; ++i) {
        const RadarTrack* t = &s_track[i];
        if (!t->used) continue;
        if ((uint32_t)(now - t->lastSeenMs) > RADAR_STALE_MS) continue;
        if (t->kind == RADAR_APPLE) ++out->appleCount; else ++out->otherCount;
    }
    portEXIT_CRITICAL(&s_mux);
    return true;
}

void hudRadarLastAdvHex(char* dst, size_t dstLen)
{
    if (dst == nullptr || dstLen == 0) return;
    snprintf(dst, dstLen, "%s", s_advHex);
}

uint32_t hudRadarBurstDone() { return s_burstDone; }

#endif  // HUD_GHOST_RADAR
