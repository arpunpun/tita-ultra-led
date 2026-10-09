// ==============================================================================
// TITA HUD Ultra — 主程式（移除 WiFi / Web / OTA，車況鏈回歸 CH9141 UART）
// ==============================================================================
//
// 架構定位
// --------
// 本版為「移除 WiFi / SoftAP / WebServer / WebOTA」的還原版本。
// 資料來源只有一條：
//
//   車況（速度/檔位/里程/電量…）— 與原廠一致
//     CH9141 BLE 發射器 → UART2 (RX:5 / TX:4) → TeslaSerial 解析 TS$ 幀
//     另可經 USB CDC 注入同格式幀，供無車實測（見 tests/hw_ts_injection.py）
//
//   §71(d)：原本嘅第 2 條「導航（轉向/距離/路名＋限速牌）」已按用家指令整條刪除
//     （iPhone ANCS 通知解析、NaviArrow 向量箭嘴、限速牌與超速閃爍）。佢唯一嘅資料
//     來源就係 ANCS，實車訊號無限速欄位 ⇒ 冇替代來源，所以連版面一併拿掉。
//     BLE 骨幹改由 src/HudBleServer.cpp 持有（BleDebug／LedLink／發射器後備掃描靠佢）。
//
// 執行模型（比照原廠 ELF 的雙核配置）
// ----------------------------------
//   Core 1  taskReadSerial  (Stack 4096, Pri 1) — 讀取並解析車況，覆寫佇列
//   Core 0  TaskDisplay     (Stack 8192, Pri 4) — 取用最新車況，LVGL 渲染
//   兩者以深度 1 的 xQueue 通訊（永遠只保留最新一筆，避免畫面落後）
//
//   註：原廠另有第三個任務 taskSpectrum（含 PSRAM 三角函數表，疑為弧線幾何計算），
//       本版以 LVGL 繪圖取代，未對應建立該任務。詳見 docs/FEATURE_PARITY.md §7.1。
//
// 原廠架構對照（2026-09-17 映像取證）
// ----------------------------------
//   原廠 **沒有原生藍牙協定棧**（NimBLE/esp_ble/GATTS/ANCS 全 0 命中），
//   藍牙完全外掛給 WCH CH9141 模組，以 UART AT 指令控制 —— 此點本版 1:1 一致。
//   故「純 BLE」並非原廠寫照，準確描述是「移除 WiFi／Web／OTA，車況鏈回歸 CH9141 UART」。
//   原廠另有完整 WiFi + 24 條 HTTP 路由 + Web 設定頁 + OTA 伺服器 + LittleFS，
//   本版依 §2 隔離保證全部移除。
//
// 明確不在架構內（勿重新引入）
// --------------------------
//   WiFi / WebServer / DNSServer / HTTPClient / ArduinoOTA / Update
//   → 建置期由 scripts/check_isolation.py 強制檢查，違規即中斷建置
//
//   注意：<Preferences.h> 仍在架構內（僅用於讀取發射器 MAC），
//   它只是 ESP-IDF NVS 的封裝，不會拉入網路棧。
//
// ==============================================================================

#include <Arduino.h>
#include <Arduino_GFX_Library.h>
#include "Tita_CO5300.h"
#include <lvgl.h>
#include "HudBleServer.h"
#include "TeslaSerial.h"
#include "NaviUI.h"
#include "BleDebug.h"
#include <Preferences.h>
#include <esp_heap_caps.h>
#include "FlightLog.h"
// 版本／建置編號：讀取映像內 app_desc.version（由 scripts/version_stamp.py 寫入，
// 固定偏移 0x30，格式 `<version>+b<build>`）。見下方 setup() 的開機橫幅。
#include <esp_ota_ops.h>

// ------------------------------------------------------------------------------
// FlightLog：把後續所有 Serial 輸出同時鏡射到板載 flash（實車調試用）
// ------------------------------------------------------------------------------
// 必須放在**所有 #include 之後**：#include <Arduino.h> 會宣告全域物件
// `HardwareSerial Serial;`，若在此之前就改掉 Serial，那行會變成重複定義。
// 詳細理由見 src/FlightLog.h 的「使用方式」。
#if FLIGHTLOG_ENABLE
#define Serial g_FlightLogSerial
#endif

// LVGL 實際推送到面板的分塊次數 (chunks) 與完整螢幕幀計數 (frames) —— 供 [UI] 診斷行量測真實 FPS。
// g_lvFlushCount: QSPI 總分塊推送次數（chunks）
// g_lvFrameCount: 完整螢幕幀刷新次數（frames，透過 lv_disp_flush_is_last 判定）
static volatile uint32_t g_lvFlushCount = 0;
static volatile uint32_t g_lvFrameCount = 0;

#define SCREEN_WIDTH  466
#define SCREEN_HEIGHT 466

// ==============================================================================
// 1:1 逆向自原廠韌體 ELF (0x42011f17..0x42011f55 / 0x420151b0 / 0x42014ea8)
// ==============================================================================
#define AMOLED_PWR_PIN 18  // 螢幕供電/背光開關 (原廠: 0x420151b2)
#define AMOLED_RST_PIN 9   // 螢幕硬體復位 RST (原廠: 0x42011f4d)
#define AMOLED_CS_PIN  14  // QSPI 片選 CS (原廠: 0x42011f23)
#define AMOLED_SCK_PIN 7   // QSPI 時鐘 SCK (原廠: 0x42011f21)
#define AMOLED_D0_PIN  8   // QSPI 數據 D0 (原廠: 0x42011f1f)
#define AMOLED_D1_PIN  13  // QSPI 數據 D1 (原廠: 0x42011f1d)
#define AMOLED_D2_PIN  6   // QSPI 數據 D2 (原廠: 0x42011f1b)
#define AMOLED_D3_PIN  12  // QSPI 數據 D3 (原廠: 0x42011f17)

#define PAIR_BTN_PIN   47  // 配對/重置按鍵 (原廠: 0x42014e60)

Arduino_DataBus *bus = new Arduino_ESP32QSPI(AMOLED_CS_PIN, AMOLED_SCK_PIN, AMOLED_D0_PIN, AMOLED_D1_PIN, AMOLED_D2_PIN, AMOLED_D3_PIN);
// 1:1 原廠 ELF (0x42011f3c / 0x42011f55): col_offset1 = 6, row_offset1 = 0
Arduino_GFX *gfx = new Tita_CO5300(bus, AMOLED_RST_PIN, 0 /* rotation */, false, SCREEN_WIDTH, SCREEN_HEIGHT, 6, 0, 0, 0);


// LVGL 雙緩衝顯存 (配置在 8MB Octal PSRAM 中)
static lv_disp_draw_buf_t draw_buf;
static lv_color_t *buf1;
static lv_color_t *buf2;

// 0 = 原本行為（PSRAM 滿屏雙緩衝）；>0 = §49 A/B：強制內部 SRAM、指定行數
#ifndef HUD_DRAW_BUF_LINES
#define HUD_DRAW_BUF_LINES 0
#endif

// ★ §50 殘影驗證器（ghost verifier）：1 = 在 PSRAM 另外維護一份「影子面板」，
//   由每次 flush 的區域重組出「我們認為面板現在長什麼樣子」，並在輸入靜音
//   （車輛狀態 500 ms 沒變）時**強制整屏重繪**取得真值，逐像素比對兩者。
//   目的：把「縮小 invalidated 區域」這條優化從「必須用眼睛看螢幕」變成
//   「`[INVCHK] diff=0` 才算過」的機器守衛——任何漏繪都會以**座標**形式露出來。
//   成本只活在驗證版：影子面板 2 × 434 KB PSRAM ＋每秒一次全屏重繪。
#ifndef HUD_INV_VERIFY
#define HUD_INV_VERIFY 0
#endif

#if HUD_INV_VERIFY
static uint16_t *s_panelShadow = nullptr;   // flush 區域重組 → 我們以為面板的樣子
static uint16_t *s_panelTruth = nullptr;    // 強制全屏重繪之後的樣子（真值）
static bool s_primed = false;               // 影子是否已被一次全屏重繪填滿
#define PANEL_PX (SCREEN_WIDTH * SCREEN_HEIGHT)
#endif

// FreeRTOS 雙核通訊佇列 (比照原廠 0x3fca93c8)
static QueueHandle_t s_telemetryQueue = nullptr;

// §63d TS$ 套用節流（跳幀／合併）：
//   連續數值（speed / radarDistanceM / steeringAngle / SOC…）最快每 HUD_TELEM_APPLY_MIN_MS
//   才套用一次到 UI；其間到達的更新封包被佇列覆寫合併，只保留最新值。
//   效果：把「25 Hz 車速流逐個數值失效重繪」壓到 ≤20 Hz 資料驅動重繪，
//   直接降低 QSPI 推屏頻率（全螢幕 434 KB @ 80 MHz 有 ~43 ms 硬下限）。
//   事件欄位（檔位／HOLD／車門／轉向／AP／連線／單位／錯誤碼）不受限，即時套用——
//   呢啲先係安全相關、而且本身already觸發大面積層切換。
#ifndef HUD_TELEM_APPLY_MIN_MS
#define HUD_TELEM_APPLY_MIN_MS 50
#endif

// §67「一幀一推」＝**預設開**（2026-09-25 枱架 A/B 實測定案）。
//   開：真車回放＋轉向燈 50 s ⇒ Δflush/Δframes **恆等 1.000**（0 個多區幀、
//       冇一條 [FR_FRAME]），fps 6.3。
//   關：同一場景 ⇒ 平均 1.28、P95 2.14，157 幀被拆區，區間渲染等待
//       （面板上「A 新 B 舊」同時可見嘅時間）**中位 22–23 ms、P90 113–168 ms、
//       最大 492 ms**，其中 139 個 >16.7 ms（一個掃描週期）⇒ 肉眼可見撕裂；
//       fps 7.0。
//   ⇒ 撕裂由「構造上不可能」取代「靠运气」，而 fps 差異喺量測噪音內
//     （兩者都俾 ~1 Mpx/s 嘅渲染＋推屏吞吐上限釘住，見 §67 報告）。
//   要還原舊行為做對比量測：`-DHUD_FULL_REFRESH=0`。
#ifndef HUD_FULL_REFRESH
#define HUD_FULL_REFRESH 1
#endif

// ==============================================================================
// §66（2026-09-25）顯示電源政策：熄屏／喚醒／日夜亮度（單一真相 = hud_spec.json:display_policy）
// ------------------------------------------------------------------------------
//   常數喺度改、`tools/hud_spec.json` 嘅 `display_policy` 都要同步改，
//   `tools/check_consistency.py` 會逐條對數（包括 JS 側 `decideDisplayPolicy` 用嘅同一組）。
//   四條熄屏證據（全部都要「P 檔＋速 0」或「完全無封包 ≥3 min」呢類正向證據，
//   行車中永不熄屏 —— 缺陷 #2 嘅安全紅線）：
//     ① 斷流 ≥8 s ＋ P 檔静止              → 離車／發射器断电
//     ② 完全無封包 ≥180 s（唔使等 P 證據） → 車輛已休眠、殘值過期
//     ③ §66 新增：封包照送但**內容指紋凍結 ≥120 s** ＋ P 檔静止
//        → 車機螢幕關咗但 App 仍喺背景輪詢同一份快照相（用家回報「屏夜晚長亮」嘅真因）
//     ④ §75d 新增：見過「開門→全部關門」嘅落車邊沿，之後 ≥45 s 冇再開門、
//        一直 P 檔靜止、內容指紋亦冇變 → 判定人已離開、車輛進入待機（③ 嘅快速版）
//   喚醒硬性條件（§75d）：封包仲 fresh 而門開住 ⇒ **永不熄屏**（上車／落貨／等人）。
//   亮度：大燈亮起（來源見 TeslaSerial §66 `~LIGHT=<byte>:<bit>`）或夜間時間窗 → 75；
//   白天無大燈 → 200；熄屏 → 0 ＋ 面板 Display OFF(0x28)。
//   ★ §91①（2026-10-10）升級：車機螢幕 fresh 時改用**車燈開關**分早／晚兩個模式——
//   晚上照 §81（車機亮度 ×2、托底 75），早上＝車機亮度 ×2 **+56**、托底 200（用家實測
//   「早上屏幕的亮度不夠」根因：舊托底值係**夜間** 75）。取證行加 `ls=`（lightSwitch 原值）。
// ==============================================================================
#define HUD_BRIGHT_DAY            200   // 白天（無大燈）亮度 0–255
#define HUD_BRIGHT_NIGHT           75   // 夜間／大燈亮起 → 降低亮度
#define HUD_BRIGHT_DAY_BOOST       56   // §91①：早上模式喺「車機亮度×2」之上再加嘅量
#define HUD_LINK_IDLE_OFF_MS    8000u   // ① 斷流門檻
#define HUD_NO_PKT_FORCE_OFF_MS 180000u // ② 完全無封包門檻
#define HUD_DATA_FROZEN_OFF_MS 120000u  // ③ 內容指紋凍結門檻
#define HUD_EGRESS_OFF_MS       45000u  // ④ 落車（關門）後待機熄火門檻
#define HUD_NIGHT_HOUR_START       19   // 夜間時間窗起（含）
#define HUD_NIGHT_HOUR_END          6   // 夜間時間窗止（不含）

void my_disp_flush(lv_disp_drv_t *disp, const lv_area_t *area, lv_color_t *color_p) {
    // Xtensa 記憶體屏障：確保 CPU 渲染寫入已完全 Commit
    __asm__ __volatile__ ("memw" : : : "memory");

    uint32_t t0 = micros();
    uint32_t w = (area->x2 - area->x1 + 1);
    uint32_t h = (area->y2 - area->y1 + 1);
    gfx->draw16bitRGBBitmap(area->x1, area->y1, (uint16_t *)&color_p->full, w, h);
    uint32_t dt_flush_us = micros() - t0;

#if HUD_INV_VERIFY
    // 影子面板：把這一次推的區域原樣抄進「我們認為面板現在的樣子」。
    // 只在驗證版存在（交付版 HUD_INV_VERIFY=0 ⇒ 整段不存在，零開銷）。
    if (s_panelShadow) {
        const uint16_t *src = (const uint16_t *)&color_p->full;
        for (uint32_t row = 0; row < h; row++) {
            memcpy(&s_panelShadow[(uint32_t)(area->y1 + row) * SCREEN_WIDTH + area->x1],
                   &src[row * w], (size_t)w * sizeof(uint16_t));
        }
    }
#endif

    static uint32_t s_last_flush_log = 0;
    // ★ §49：以「每秒彙總」取代「每秒取樣第一條」。
    //   舊寫法一次只看一條 flush，實測看到 29/45 條是全屏，但那 45 條是
    //   「每秒抽樣」的樣本 —— 它無法回答「每秒到底推了多少像素」，
    //   也無法区分「1 條全屏」與「4 條小區域」（兩者畫素可能相同）。
    //   流暢度的成本模型是 `Σ 區域畫素 × 每畫素匯流排時間`，所以要的是加總量。
    static uint32_t s_fs_n = 0, s_fs_full = 0, s_fs_px = 0, s_fs_px_max = 0;
    static uint32_t s_fs_t = 0, s_fs_t_max = 0;
    uint32_t now = millis();
    {
        const uint32_t px = w * h;
        s_fs_n++;
        s_fs_px += px;
        s_fs_t += dt_flush_us;
        if (px > s_fs_px_max) s_fs_px_max = px;
        if (dt_flush_us > s_fs_t_max) s_fs_t_max = dt_flush_us;
        if (w == SCREEN_WIDTH && h == SCREEN_HEIGHT) s_fs_full++;
    }
    if (now - s_last_flush_log >= 1000) {
        s_last_flush_log = now;
        // ★ §47 流暢度：這一行原本無條件走 `Serial.printf` ⇒ 在**渲染路徑正中央**
        //   做 USB CDC 輸出。主機端讀得慢時 HWCDC 的 TX 環滿就會阻塞，
        //   而這個阻塞同時計進 [PERF] 的 lv_timer_handler 時間裡
        //   （實測同一個 466x466 flush：27 ms 與 166 ms 交替出現）。
        //   預設改成「只進 FlightLog 環」（微秒級、不碰 USB）；
        //   要線上串流除錯時在 platformio.ini 加 -DHUD_RENDER_DIAG=1。
#if HUD_RENDER_DIAG
        Serial.printf("[FLUSH_STAT] n=%u full=%u px_sum=%u px_max=%u t_sum=%u us t_max=%u us src=bg%u,show%u,flash%u,arc%u\n",
                      (unsigned)s_fs_n, (unsigned)s_fs_full, (unsigned)s_fs_px,
                      (unsigned)s_fs_px_max, (unsigned)s_fs_t, (unsigned)s_fs_t_max,
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_BG],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_SHOW],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_FLASH],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_ARCOPA]);
#else
        flightLogPrintf("[FLUSH_STAT] n=%u full=%u px_sum=%u px_max=%u t_sum=%u us t_max=%u us src=bg%u,show%u,flash%u,arc%u",
                      (unsigned)s_fs_n, (unsigned)s_fs_full, (unsigned)s_fs_px,
                      (unsigned)s_fs_px_max, (unsigned)s_fs_t, (unsigned)s_fs_t_max,
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_BG],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_SHOW],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_FLASH],
                      (unsigned)g_navi_fullinv[NAVI_FULLINV_ARCOPA]);
#endif
        s_fs_n = s_fs_full = s_fs_px = s_fs_px_max = s_fs_t = s_fs_t_max = 0;
        for (int i = 0; i < NAVI_FULLINV_N; i++) g_navi_fullinv[i] = 0;
    }

#if HUD_RENDER_DIAG
    // §62.8c 每幀嚴格歸因（只活在 renderdiag env；量產 HUD_RENDER_DIAG 未定義⇒ #if 為 0，整段不存在）：
    //   FLUSH_STAT 以「每秒」彙總，分不清「同一幀 2 區＝拼接窗口」與「兩幀各 1 區」。
    //   `lv_disp_flush_is_last` 畀咗每幀邊界 ⇒ 逐幀統計：r=區數、px=幀推送總面積、
    //   bus=推送總時間、gap_max=對上區推送完 → 下一區推送開始嘅间隔（區間渲染等待＝
    //   文檔 §62.8b 講嘅「A 新 B 舊」窗口，呢個先係多區拼接嘅直接觀測量）。
    static uint32_t s_fr_r = 0, s_fr_px = 0, s_fr_bus = 0, s_fr_gap_max = 0, s_fr_prev_end = 0;
    {
        const uint32_t px_now = w * h;
        if (s_fr_prev_end) {
            uint32_t gap = t0 - s_fr_prev_end;   // micros 單調（同 dt_flush_us 同一 wrap 假設）
            if (gap > s_fr_gap_max) s_fr_gap_max = gap;
        }
        s_fr_r++;
        s_fr_px += px_now;
        s_fr_bus += dt_flush_us;
        s_fr_prev_end = t0 + dt_flush_us;
    }
    g_lvFlushCount++;
    if (lv_disp_flush_is_last(disp)) {
        g_lvFrameCount++;
#if HUD_DEBUG_UI
        naviui_speed_lag_pixel_75i(millis());   // §75k：數字到呢一刻先至真係上咗屏
#endif
        if (s_fr_r >= 2) {
            Serial.printf("[FR_FRAME] r=%u px=%u bus=%u gap_max=%u us\n",
                          (unsigned)s_fr_r, (unsigned)s_fr_px,
                          (unsigned)s_fr_bus, (unsigned)s_fr_gap_max);
        }
        s_fr_r = s_fr_px = s_fr_bus = s_fr_gap_max = s_fr_prev_end = 0;
    }
#else
    g_lvFlushCount++;
    if (lv_disp_flush_is_last(disp)) {
        g_lvFrameCount++;
#if HUD_DEBUG_UI
        naviui_speed_lag_pixel_75i(millis());   // §75k：數字到呢一刻先至真係上咗屏
#endif
    }
#endif
    lv_disp_flush_ready(disp);
}

// 原廠 Core 1 串口與藍牙通訊任務: taskReadSerial (Stack 3072, Pri 1, Core 1)
#ifdef ENABLE_LED_LINK
#include "LedLink.h"
#endif

void taskReadSerial(void *pvParameters) {
    Serial.println("[FreeRTOS] taskReadSerial started on Core 1");
    TeslaCarStatus lastSentStatus;

    while (true) {
        g_TeslaSerial.update();

        TeslaCarStatus currentStatus = g_TeslaSerial.getStatus();
        if (s_telemetryQueue != nullptr) {
            // 發送至顯示佇列，覆寫舊數據
            xQueueOverwrite(s_telemetryQueue, &currentStatus);
        }

#ifdef ENABLE_LED_LINK
        // LED 燈帶（TL$）：BLE client 狀態機＋信號→燈效映射。
        // 掛本任務而非開新任務：內部 SRAM 只剩 ~36 KB，再養一支 6 KB 棧的任務
        // 要過 §49 的 xTaskCreate 實測閘門；tick 本身非阻塞（connect 除外，低頻）。
        // ★ §86（用家「倒車時會 hang 機」）：connect／掃描雖然喺本任務內係**阻塞**
        //   呼叫 ⇒ 一发起，上面嗰兩行（update／xQueueOverwrite）就停擺，畫面凍喺
        //   最後一幀。行車／倒車期間先把「发起權」閂咗（燈帶照推送，唔中斷）：
        //   只有 P 檔泊定（或未接到車況）先准扫描/重連。
        const bool led_drive_busy = currentStatus.isLinked &&
            (currentStatus.gear == 'R' || currentStatus.gear == 'D' ||
             currentStatus.speed > 0);
        ledLinkSetDriveGate(led_drive_busy);
        ledLinkTick();
        ledLinkMapSignals(currentStatus);
#endif

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

#include <nvs_flash.h>

static void initNVS() {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    if (ret == ESP_OK) {
        Serial.println("[NVS] Flash storage initialized successfully.");
    } else {
        Serial.printf("[NVS] Warning: nvs_flash_init: 0x%x\n", ret);
    }
}

// ==============================================================================
// 開機原因記錄（2026-09-22 新增）
// ------------------------------------------------------------------------------
// 背景：實車測試回報「系統會自動重啟」，但 FlightLog 裡**看不到任何 panic 痕跡**。
//   原因是 panic backtrace 由 ESP-ROM 直接寫 UART，**不經過 Arduino 的 Serial 物件**，
//   因此不會被 FlightLog 的鏡射攔到。要判定重啟種類，唯一可靠來源是開機時讀
//   `esp_reset_reason()`（硬體暫存器，不受前一次當機影響）。
//
// 為什麼要「累計」而不只看單次：單次 `ESP_RST_TASK_WDT` 可能只是偶發；
//   連續多次同一原因 = 穩定重現的缺陷。計數存在 NVS（每次開機最多寫一次）。
//
// ⚠ 順序要求：必須在 FlightLog 掛載之後、且在任何可能失敗的初始化之前呼叫，
//   這樣即使後面的初始化把板子搞掛，日誌尾端仍留有本次開機原因。
// ==============================================================================
#include <esp_system.h>
#include <esp_sleep.h>
#include <rom/rtc.h>

static const char* resetReasonText(esp_reset_reason_t r) {
    switch (r) {
        case ESP_RST_UNKNOWN:   return "UNKNOWN";
        case ESP_RST_POWERON:   return "POWERON (正常上電)";
        case ESP_RST_EXT:       return "EXT (外部腳位復位)";
        case ESP_RST_SW:        return "SW (軟體呼叫 esp_restart)";
        case ESP_RST_PANIC:     return "PANIC (異常/斷言 → abort)";
        case ESP_RST_INT_WDT:   return "INT_WDT (中斷看門狗)";
        case ESP_RST_TASK_WDT:  return "TASK_WDT (任務看門狗)";
        case ESP_RST_WDT:       return "WDT (其他看門狗)";
        case ESP_RST_DEEPSLEEP: return "DEEPSLEEP (深睡喚醒)";
        case ESP_RST_BROWNOUT:  return "BROWNOUT (供電電壓不足)";
        case ESP_RST_SDIO:      return "SDIO";
        default:                return "?";
    }
}

static bool resetReasonIsCrash(esp_reset_reason_t r) {
    return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT ||
           r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
}

static void logBootCause() {
    esp_reset_reason_t reason = esp_reset_reason();
    // rtc_get_reset_reason 給的是更細的硬體層原因（與上面互補，不是替代）
    uint32_t rtc0 = (uint32_t)rtc_get_reset_reason(0);
    esp_sleep_wakeup_cause_t wake = esp_sleep_get_wakeup_cause();

    Serial.println("-------------------------------------------------------");
    Serial.printf("[BOOT] reset_reason = %d (%s)\n", (int)reason, resetReasonText(reason));
    Serial.printf("[BOOT] rtc_reset_reason(0) = %u | wakeup_cause = %d\n",
                  (unsigned)rtc0, (int)wake);
    Serial.printf("[BOOT] heap free = %u B | min free = %u B\n",
                  (unsigned)esp_get_free_heap_size(),
                  (unsigned)esp_get_minimum_free_heap_size());

    if (resetReasonIsCrash(reason)) {
        Serial.println("[BOOT] *** 上一次執行不是正常結束（當機/看門狗/掉電）***");
        Serial.println("[BOOT] *** 請看本行之前日誌的最後 20 行 = 死亡位置 ***");
    }

    // 累計當機次數（NVS；只在異常復位時 +1，正常上電不動計數）
    // ★ 種類都要同時落 NVS：得返計數嘅話，「異常復位 N 次」永遠分唔到係 TASK_WDT
    //   定 BROWNOUT ⇒ 判唔到「穩定重現」定「一次性供電事故」。呢個欄位 2026-09-26
    //   先加入，所以**之前 accumulate 嘅計數查唔返原因**，唔好當佢哋有實證。
    Preferences diagPrefs;
    uint32_t lastCrashR    = 255;   // 255 = 無紀錄（唔係任何 esp_reset_reason_t 值）
    uint32_t lastCrashBoot = 0;
    if (diagPrefs.begin("diag", false)) {
        uint32_t crashCnt = diagPrefs.getUInt("crashCnt", 0);
        uint32_t bootCnt  = diagPrefs.getUInt("bootCnt", 0) + 1;
        // 先讀後寫：要嘅係**之前**嗰次嘅種類；本次若係崩潰，下面會即刻覆蓋。
        lastCrashR    = diagPrefs.getUInt("lastCrashR", 255);
        lastCrashBoot = diagPrefs.getUInt("lastCrashBoot", 0);
        if (resetReasonIsCrash(reason)) {
            crashCnt++;
            diagPrefs.putUInt("lastCrashR", (uint32_t)reason);
            diagPrefs.putUInt("lastCrashBoot", bootCnt);
        }
        diagPrefs.putUInt("bootCnt", bootCnt);
        diagPrefs.putUInt("crashCnt", crashCnt);
        diagPrefs.end();
        Serial.printf("[BOOT] 累計開機 %u 次 / 異常復位 %u 次\n",
                      (unsigned)bootCnt, (unsigned)crashCnt);
    } else {
        Serial.println("[BOOT] WARNING: NVS namespace 'diag' 開啟失敗，無法累計當機次數");
    }

    // 上一次異常復位的種類，供跨開機比對（「每次都是 TASK_WDT」= 穩定重現）
    Serial.printf("[BOOT] 本次判定：%s\n", resetReasonIsCrash(reason) ? "異常復位" : "正常開機");
    if (resetReasonIsCrash(reason)) {
        Serial.printf("[BOOT] 本次崩潰種類：%s（已落 NVS，下次開機可追溯）\n",
                      resetReasonText(reason));
    } else if (lastCrashR == 255) {
        Serial.println("[BOOT] 無異常復位類型紀錄（類型欄位為新增；之前嘅計數查唔返原因）");
    } else {
        Serial.printf("[BOOT] 最近一次異常復位：%s（發生喺第 %u 次開機）\n",
                      resetReasonText((esp_reset_reason_t)lastCrashR),
                      (unsigned)lastCrashBoot);
    }
    Serial.println("-------------------------------------------------------");
}

// ============================================================================
// §67c 撕裂「移動縫」光學探針（規格／理由見 NaviUI.h 嗰段註解）
// 狀態全部只喺 TaskDisplay（Core 0）用：啟動來自指令任務，但真正改 LVGL 物件
//   一律喺 loop 度做 ⇒ 唔使鎖，亦唔會撞渲染任務。
// ============================================================================
#define HUD_SEAM_BAR_H      6u      // 亮線粗（畫素）
#define HUD_SEAM_STEP_MS    40u     // 移動節拍（推送跟唔上時 LVGL 自然合併）
#define HUD_SEAM_STEP_PX    8u      // 每步下落幾多畫素（466/8 ⇒ 一掃 ~2.3 s）
#define HUD_SEAM_DEF_S      20u     // 預設時長
#define HUD_SEAM_MAX_S      60u     // 上限：唔准无限期佔住畫面

static lv_obj_t* s_seam_dim  = nullptr;   // 壓暗背景（純黑、無閃爍）
static lv_obj_t* s_seam_bar  = nullptr;   // 掃落嘅亮線
static uint32_t  s_seam_until = 0;
static uint32_t  s_seam_next  = 0;
static uint16_t  s_seam_y     = 0;
static uint32_t  s_seam_ticks = 0;
static bool      s_seam_stop_req = false;
static const char* s_seam_stop_why = nullptr;

bool hudSeamProbeActive() {
    // 「已經武装」都算 active：啟動同起物件之間隔住一個 loop，如果只認物件，
    //   探針剛好喺熄屏狀態啟動時會俾 §66 政策慢一步 ⇒ 白掃一秒黑屏。
    return (s_seam_until != 0) && !s_seam_stop_req;
}

void hudSeamProbeStop(const char* why) {
    // 只記「要求」，實際刪除交俾 TaskDisplay：指令任務唔准直接動 LVGL 物件。
    // ⚠ 條件一定要連 `s_seam_until` 一齊睇：物件係**惰性**起（要等渲染迴圈行到
    //   嗰度先起），所以「已武装但未起物件」係一個真實存在嘅中間態。舊寫法只認
    //   `s_seam_bar || s_seam_stop_req` ⇒ 行車中啟動 `~SEAM` 時，安全紅線嗰次
    //   `hudSeamProbeStop()` 會被自己嘅 guard 吞咗 ⇒ 探針永久卡喺武装狀態，而
    //   `hudSeamProbeActive()` 會因為 `(until != 0) && !stop_req` 恆真 ⇒ **§66 熄屏
    //   政策被永久壓住**（熄唔到屏＝AMOLED 烙印＋耗電）。更糟：連「預設時長完結」
    //   同用家嘅 `~SEAM=OFF` 都同樣被吞 ⇒ 行車期間冇任何嘢救返，唯一出路係 reboot；
    //   喺車上「泊返好車」嗰一刻會突然自己起白線（因為嗰時先補到 stop ⇒ 但已多掃咗）。
    //   枱架 `tests/hw_seam_safety.py` 嘅 C/E 兩步實測曝出（2026-09-26，陽性對照用
    //   故意改返舊 guard 嘅 b195：C ✗／E ✗；修好之後 C ✓／E ✓）。
    if (!s_seam_bar && !s_seam_stop_req && !s_seam_until) return;
    s_seam_stop_req = true;
    s_seam_stop_why = why ? why : "stop";
}

bool hudSeamProbeStart(uint32_t dur_ms) {
    if (dur_ms == 0) dur_ms = HUD_SEAM_DEF_S * 1000u;
    uint32_t secs = (dur_ms + 999u) / 1000u;
    if (secs > HUD_SEAM_MAX_S) secs = HUD_SEAM_MAX_S;
    if (s_seam_bar || s_seam_stop_req) hudSeamProbeStop("重新啟動");
    s_seam_ticks = 0;
    s_seam_y     = 0;
    s_seam_until = millis() + secs * 1000u;
    s_seam_next  = 0;                       // 0 ⇒ 落返 loop 即刻行第一步
    Serial.printf("[SEAM] 探針啟動：%u s。望住螢幕：正常見到**一條**白線由上掃落；"
                  "如果白線**斷成兩條**／有橫跨螢幕嘅移動界線 ⇒ 面板係邊寫邊掃描"
                  "（真・撕裂），請即刻記低時間。\n", (unsigned)secs);
    flightLogPrintf("[SEAM] probe start secs=%u", (unsigned)secs);
    return true;
}

// 喺 lv_timer_handler() 之前呼叫：改物件 ⇒ 同一輪就推出螢幕。
static void hudSeamProbeTick(uint32_t now_ms, const TeslaCarStatus& car) {
    if (s_seam_stop_req) {
        const char* why = s_seam_stop_why ? s_seam_stop_why : "stop";
        s_seam_stop_req = false;
        s_seam_stop_why = nullptr;
        if (s_seam_bar) lv_obj_del(s_seam_bar);
        if (s_seam_dim) lv_obj_del(s_seam_dim);
        s_seam_bar = nullptr;
        s_seam_dim = nullptr;
        s_seam_until = 0;
        Serial.printf("[SEAM] 探針結束：%s（共 %u 步）\n", why, (unsigned)s_seam_ticks);
        flightLogPrintf("[SEAM] probe end: %s ticks=%u", why, (unsigned)s_seam_ticks);
        lv_obj_invalidate(lv_scr_act());    // 交返整屏俾正式 UI
        return;
    }
    if (!s_seam_bar && !s_seam_until) return;

    // 安全紅線：行車中絕對唔准有探針（遮挡行車資訊）⇒ 即時退出，唔使等用家。
    if (car.gear != 'P' || car.speed != 0) {
        hudSeamProbeStop("安全紅線：非 P 檔静止 ⇒ 即時退出");
        return;
    }
    if ((int32_t)(now_ms - s_seam_until) >= 0) {
        hudSeamProbeStop("預設時長完結");
        return;
    }
    if (!s_seam_bar) {
        // 起物件：dim 底（靜態黑、純壓暗，無閃爍）＋亮線。兩者都放 top layer，
        // 建嘅次序即 z 序 ⇒ dim 先起、亮線後起先至會喺最上面。
        s_seam_dim = lv_obj_create(lv_layer_top());
        lv_obj_set_size(s_seam_dim, SCREEN_WIDTH, SCREEN_HEIGHT);
        lv_obj_set_pos(s_seam_dim, 0, 0);
        lv_obj_set_style_radius(s_seam_dim, 0, 0);
        lv_obj_set_style_bg_color(s_seam_dim, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(s_seam_dim, LV_OPA_90, 0);
        lv_obj_set_style_border_width(s_seam_dim, 0, 0);
        lv_obj_clear_flag(s_seam_dim, LV_OBJ_FLAG_SCROLLABLE);

        s_seam_bar = lv_obj_create(lv_layer_top());
        lv_obj_set_size(s_seam_bar, SCREEN_WIDTH, HUD_SEAM_BAR_H);
        lv_obj_set_style_radius(s_seam_bar, 0, 0);
        lv_obj_set_style_bg_color(s_seam_bar, lv_color_white(), 0);
        lv_obj_set_style_bg_opa(s_seam_bar, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(s_seam_bar, 0, 0);
        lv_obj_set_style_pad_all(s_seam_bar, 0, 0);
        lv_obj_clear_flag(s_seam_bar, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_y(s_seam_bar, 0);
    }
    if ((int32_t)(now_ms - s_seam_next) < 0) return;
    s_seam_next = now_ms + HUD_SEAM_STEP_MS;
    s_seam_y = (uint16_t)((s_seam_y + HUD_SEAM_STEP_PX) % SCREEN_HEIGHT);
    lv_obj_set_y(s_seam_bar, s_seam_y);
    s_seam_ticks++;
}

// 原廠 Core 0 螢幕渲染任務: TaskDisplay (Stack 8192, Pri 4, Core 0)
#if HUD_INV_VERIFY
// §50 殘影驗證器。原理：
//   影子面板（由每次 flush 的區域重組）= 「我們認為面板現在的樣子」A
//   強制整屏重繪                     = 真值 B
//   再強制一次                        = 真值 B2（用來辨識「正在動的像素」）
//   ghost    = A≠B 且 B==B2  ⇒ 這個像素在真值裡是**穩定**的，卻和面板上抄到的不一樣
//              ⇒ 元件改了畫面卻沒 invalidate（真正的漏繪／殘影）
//   unstable = B≠B2          ⇒ 這像素本來就在動（雷達掃描、車門弧脈衝…），不列入判定
//   ⇒ 有 unstable 這個遮罩之後，「持續動畫的狀態」（R 檔雷達、開門脈衝）也能受驗；
//     代價是每 1 s 多兩次全屏重繪，且快速往復的動畫可能被誤歸類為 unstable（漏看，
//     不會誤報）。
static void hudInvCheck(uint32_t now_ms) {
    if (!s_panelShadow || !s_panelTruth) return;

    static uint32_t s_lastChk = 0;
    static uint16_t *s_b2 = nullptr;
    if (!s_b2) {
        s_b2 = (uint16_t *)heap_caps_malloc((size_t)PANEL_PX * sizeof(uint16_t),
                                           MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_b2) { Serial.println("[INVCHK] WARNING: mask alloc failed"); return; }
    }

    if (!s_primed) {
        // 開機時影子面板只被部分區域寫過（邊角從未推過），先強制整屏重繪一次，
        // 讓影子變成完整的一幀，之後的比對才有效。
        lv_obj_invalidate(lv_scr_act());
        lv_refr_now(lv_disp_get_default());
        memcpy(s_panelTruth, s_panelShadow, (size_t)PANEL_PX * sizeof(uint16_t));
        s_primed = true;
        Serial.println("[INVCHK] verifier armed (shadow primed)");
        return;
    }

    if (now_ms - s_lastChk < 1000) return;        // 每 1 s 最多檢查一次
    s_lastChk = now_ms;

    // A：目前認為面板長這樣 → B：第一次真值 → B2：第二次真值
    memcpy(s_b2, s_panelShadow, (size_t)PANEL_PX * sizeof(uint16_t));   // A
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(lv_disp_get_default());                                 // shadow := B
    memcpy(s_panelTruth, s_panelShadow, (size_t)PANEL_PX * sizeof(uint16_t));  // B
    lv_obj_invalidate(lv_scr_act());
    lv_refr_now(lv_disp_get_default());                                 // shadow := B2

    uint32_t ghost = 0, unstable = 0;
    int x1 = SCREEN_WIDTH, y1 = SCREEN_HEIGHT, x2 = -1, y2 = -1;
    for (int y = 0; y < SCREEN_HEIGHT; y++) {
        const uint32_t base = (uint32_t)y * SCREEN_WIDTH;
        const uint16_t *bNow = &s_panelShadow[base];   // B2
        const uint16_t *bRef = &s_panelTruth[base];    // B
        const uint16_t *aRef = &s_b2[base];            // A
        for (int x = 0; x < SCREEN_WIDTH; x++) {
            if (bNow[x] != bRef[x]) { unstable++; continue; }   // 正在動 → 不列入判定
            if (bRef[x] == aRef[x]) continue;                   // 面板已經是對的
            ghost++;
            if (x < x1) x1 = x;
            if (x > x2) x2 = x;
            if (y < y1) y1 = y;
            if (y > y2) y2 = y;
        }
    }
    Serial.printf("[INVCHK] ghost=%u unstable=%u bbox=%d,%d-%d,%d\n",
                  (unsigned)ghost, (unsigned)unstable, x1, y1, x2, y2);
}
#endif

// §63d 事件欄位摘要：只有「離散、安全相關、本來就會触发整層切換」的欄位。
//   連續數值（speed/radar/steering/SOC）刻意不入鑰匙——由 HUD_TELEM_APPLY_MIN_MS 節流合併。
static uint32_t telemEventKey(const TeslaCarStatus& c) {
    uint32_t doors = (uint32_t)(c.doorDriverOpen ? 1u : 0u)
                   | (uint32_t)(c.doorPassOpen ? 1u : 0u) << 1
                   | (uint32_t)(c.doorRearLeftOpen ? 1u : 0u) << 2
                   | (uint32_t)(c.doorRearRightOpen ? 1u : 0u) << 3
                   | (uint32_t)(c.frunkOpen ? 1u : 0u) << 4
                   | (uint32_t)(c.trunkOpen ? 1u : 0u) << 5;
    uint32_t k = (uint32_t)(uint8_t)c.gear;
    k |= (uint32_t)(c.isHold        ? 1u : 0u) << 8;
    k |= (uint32_t)(c.isLinked      ? 1u : 0u) << 9;
    k |= (uint32_t)(c.unitIsMph     ? 1u : 0u) << 10;
    k |= (uint32_t)(c.isTurnLeft    ? 1u : 0u) << 11;
    k |= (uint32_t)(c.isTurnRight   ? 1u : 0u) << 12;
    k |= (uint32_t)(c.blindSpotLeft ? 1u : 0u) << 13;
    k |= (uint32_t)(c.blindSpotRight? 1u : 0u) << 14;
    k |= (uint32_t)(c.cornerRadarLeft  ? 1u : 0u) << 15;
    k |= (uint32_t)(c.cornerRadarRight ? 1u : 0u) << 16;
    k |= (uint32_t)(c.apEngaged     ? 1u : 0u) << 17;
    k |= (uint32_t)(c.apAttention   ? 1u : 0u) << 18;
    k |= doors << 20;              // 6 bits → 20..25
    k |= (uint32_t)(c.errorCode & 0x3u) << 26;
    // ★ §68：即時閘門狀態轉變／RESYNC 事件都要「即時套用」，不受 50ms 節流延後。
    //   epoch 只取低 4 位元（28..31）：两次佇列快照間 jump 16 個 RESYNC 屬不可能。
    k |= (uint32_t)(c.telemStale ? 1u : 0u) << 19;
    // §82：超速閃爍屬安全提示類閘（同 AP attention 同級）⇒ 轉變即時套用，唔挨 50ms 節流。
    //   其餘新增欄位（powerBarPx／speedLimitKmh／temps／chargeRemainMin）全部屬
    //   「連續數值」類別，照既有設計挨 ≤50ms 合併，唔佔 key 位。bit 27＝最後一個空位。
    k |= (uint32_t)(c.speeding ? 1u : 0u) << 27;
    k |= (uint32_t)(c.resyncEpoch & 0xFu) << 28;
    return k;
}

void TaskDisplay(void *pvParameters) {
    Serial.println("[FreeRTOS] TaskDisplay render loop started on Core 0");
    TeslaCarStatus car = g_TeslaSerial.getStatus();
    uint8_t lastBrightness = 0xFF; // 強制第一次同步
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xPeriod = pdMS_TO_TICKS(16); // 16ms 週期節拍 (鎖定 60~62.5 FPS)

    // ==================================================================
    // 開機立即回饋（2026-09-21，§28；對應待辦 A-②）
    // ------------------------------------------------------------------
    // 為什麼需要：TaskDisplay 之前的所有前置（面板初始化、LVGL 雙緩衝
    // 配置、NaviUI::init() 建 60+ 個物件）都在 setup() 內同步完成，
    // 之後才 xTaskCreate。在那之前面板是「通電但全黑」。
    // 這行讓「第一幀」不再是正常 UI（它要等 P 檔 Loading 分支才出現），
    // 而是一個明確的「開機中」訊號 —— 即使後續某個功能卡住，
    // 使用者看到的也是「開機中卡住」而不是「壞掉不亮」。
    //
    // ⚠ 這是**單次**（呼叫後不再進入）：不是每幀判斷的條件，也不佔後續效能。
    //    文字用 ASCII 大寫 —— 本專案字型（montserrat_48）只有 0x20–0x7E
    //    與 U+F0xx，不存在中文字與任何箭頭字符（見 MEMORY.md 字型陷阱）。
    // ==================================================================
    {
        lv_obj_t* boot_lbl = lv_label_create(lv_scr_act());
        lv_obj_set_style_text_font(boot_lbl, &lv_font_montserrat_48, 0);
        lv_obj_set_style_text_color(boot_lbl, lv_color_white(), 0);
        lv_label_set_text(boot_lbl, "BOOTING");
        lv_obj_center(boot_lbl);

        // 立即刷新一次，讓「BOOTING」在 TaskDisplay 的第一個週期就上屏，
        // 而不是等 lv_timer_handler() 的下一輪（差異約 16ms，但這行同時
        // 也確保 splash 先於之後 NaviUI 的 P 檔 Loading 層被繪出）。
        lv_timer_handler();

        // 給一個明確的最短顯示時間，避免後續 UI 立刻覆蓋造成閃一下。
        // 用 vTaskDelay 而非 busy-wait（不阻塞 Core 0 的 IDLE）。
        vTaskDelay(pdMS_TO_TICKS(600));

        lv_obj_del(boot_lbl);
        lv_timer_handler();
    }

    while (true) {
        // §63d：從佇列讀取車輛狀態 —— 事件即時、連續數值 ≤1/HUD_TELEM_APPLY_MIN_MS 合併套用。
        //   用 peek 而非 receive：未被套用的快照留在佇列，下一條 TS$ 封包
        //   照样 xQueueOverwrite 覆寫 ⇒ 任何時刻套用的都是「最新值」，
        //   天然合併掉中間跳動（不會堆積、不會用到舊幀）。
        uint32_t now_ms = millis();
        if (s_telemetryQueue != nullptr) {
            static TeslaCarStatus s_pending;
            static uint32_t s_lastApplyMs   = 0;
            static uint32_t s_lastEventKey  = 0xFFFFFFFF;  // 強制首次套用
            if (xQueuePeek(s_telemetryQueue, &s_pending, 0) == pdTRUE) {
                const uint32_t ev_key = telemEventKey(s_pending);
                const bool event_ready = (ev_key != s_lastEventKey);
                const bool cadence_ready =
                    ((uint32_t)(now_ms - s_lastApplyMs) >= HUD_TELEM_APPLY_MIN_MS);
                if (event_ready || cadence_ready) {
                    car = s_pending;
                    s_lastEventKey = ev_key;
                    // 只在節流窗口到期才重置 lastApplyMs：事件直通不重設窗口，
                    // 令離散欄位高頻翻轉（如轉向燈 1 Hz＋車速流）時，
                    // 連續數值仍嚴格 ≤1/HUD_TELEM_APPLY_MIN_MS。
                    if (cadence_ready) s_lastApplyMs = now_ms;
                }
            }
        }

        // 離車熄屏 + 上車喚醒 + 車機大燈/晝夜自動亮度調整 (Auto Day/Night & Headlight Brightness Sync)
        // 開機尋接階段 (lastUpdateMs == 0) 或連線中/8秒內有數據為活躍狀態；
        // 熄屏另需「最後快照為 P 檔靜止」或「≥3 分鐘完全無封包」的正向證據（見下）。
        const uint32_t t_loop0 = now_ms;   // ★ §46 防禦：判斷本迭代是否已吃掉整個 16 ms 週期
        // ★ §75n：`car` 系從佇列攞嘅解析端快照，`lastUpdateMs`／`dataChangedMs` 由
        //   **另一顆核**喺本輪 `now_ms` 取樣之後才寫 ⇒ 裸 `now_ms - ts` 會回捲成
        //   ≈49.7 天，即「啱啱收到封包」被讀成「180 秒完全冇封包」。
        //   ⚠ 呢個唔係純觀感問題：`long_dead` 係**唔使 P 檔證據**嘅熄屏路徑，
        //   而 `is_active` 又靠 `isLinked`／`lastUpdateMs` 兩者撐住 ⇒ 舊版喺
        //   `isLinked` 以封包節奏翻轉（見 TeslaSerial §75n）嘅期間，行車中理論上
        //   可以一次取樣就湊齊 `!is_active && long_dead` ⇒ 缺陷 #2 條紅線（行車中
        //   唔准全黑）係靠概率撐住，唔係靠構造。全部改走 helper 之後回捲消失，
        //   `isLinked` 亦唔會再無故翻轉 ⇒ 紅線重新變成構造上唔可能。
        bool is_active = car.isLinked || (car.lastUpdateMs == 0) ||
                         (hud_elapsed_ms(car.lastUpdateMs, now_ms) < HUD_LINK_IDLE_OFF_MS);

        // 缺陷 #2 修法：熄屏不能只看 is_active。
        // 為什麼：行車中 BLE 斷流 >8 秒（手機離開、2.4G 干擾、發射器瞬斷）是常見事件，
        //   純 is_active 判定會把「斷流」誤當成「離車」→ 儀表在行駛中直接全黑，
        //   這是行車安全上的一票否決級缺陷。故改用最後一次收到的 car 快照做正向證據：
        //   gear 為 'P'（char 型別，'P'/'R'/'N'/'D'）且 speed（int，整數值、無需再四捨五入）為 0，
        //   才算「確定停車」，此時斷流熄屏才是預期行為。
        bool park_idle = (car.gear == 'P') && (car.speed == 0);
        // 防呆 fallback：斷流後 gear/speed 是殘值（例如收工流程瞬間檔位殘留非 P），
        //   單靠 park_idle 可能永遠不成立 → 螢幕常亮耗電且 AMOLED 有烙印風險。
        //   ≥180 秒完全無封包 ≈ 車輛已休眠（sleep）、人已離開，此時殘值早已過期不可信，
        //   即便是非 P 殘值也一律允許熄屏省電。門檻取 180s（遠大於 8s 活躍窗口）
        //   是為了排除「行車中偶發長斷流」仍被誤熄的窗口。
        bool long_dead = (car.lastUpdateMs != 0) &&
                         (hud_elapsed_ms(car.lastUpdateMs, now_ms) >= HUD_NO_PKT_FORCE_OFF_MS);

        // ★ §66（2026-09-25）第三條熄屏證據：**車機螢幕關／車輛休眠但封包照送**。
        //   舊嘅兩條都係「斷流」證據；用家回報嘅實車症狀正好相反 —— 屏一直唔關。
        //   原因：熄屏条件要 `!is_active`，即要 BLE 真的靜 >8 s。發射器由手機 App 餵
        //   （車→App→BLE→發射器，取證文檔 §3），車機螢幕熄咗之後 App 常常仲喺背景
        //   輪詢同一份快照相 ⇒ 封包唔會斷 ⇒ 條件永不成立 ⇒ HUD 通宵長亮（AMOLED 烙印
        //   ＋耗電）。修法：睇「內容」而唔係「封包」—— TeslaSerial §66 對記錄做指紋
        //   （剔除時間戳＋輪流/抖動欄位），指紋凍結 ≥120 s ＋ P 檔静止 ⇒ 判定車機已熄屏/休眠。
        //   ⚠ 方向性保守：任何一格真・live 欄位變咗就會喚醒，所以最壞情況係「該熄未熄」，
        //   唔會出現行車中被熄呢種安全問題（同缺陷 #2 同一條紅線）。
        bool data_frozen = (car.dataChangedMs != 0) &&
                           (hud_elapsed_ms(car.dataChangedMs, now_ms) >= HUD_DATA_FROZEN_OFF_MS);
        bool head_unit_off = park_idle && data_frozen;

        // ★ §75d（2026-10-05，用家要求③「待機時應黑屏，直到開車門上車」）：
        //   把「人在唔喺車上」呢格用**車門**講清楚，而唔係只等指紋凍結 120 s。
        //   ① `door_open_live`（硬性喚醒）：封包仲 fresh（<8 s）而門開住 ⇒ 永不熄屏。
        //      上車、落貨、等人全部喺呢個窗口內，呢段時間面板必須亮。
        //      ⚠ 只喺「封包 fresh」時可信：斷流後嘅殘值門位一律唔准當「有人開住門」，
        //        否則「收工前最後一個幀剛好開住門」會令 HUD 通宵長亮 —— 正正係 §66
        //        要擋嘅 AMOLED 烙印情境。證據①②本來就要 `!is_active`（封包已靜 >8 s），
        //        所以同呢條喚醒硬性條件結構上唔會衝突。
        //   ② `egress_off`（熄屏證據④）：見過一次「有門開 → 全部關」嘅邊沿（呢一刻記做
        //      落車），之後 45 s 內 ①冇再開門 ②一直 P 檔速 0 ③內容指紋亦冇變
        //      ⇒ 判為「人已離開、車機進入待機」。呢條係證據③嘅**快速版**：真車 log
        //      （spec display_policy.data_fingerprint.measured）已量到泊車時指紋可以
        //      40 s 零變化，所以「關門後 45 s 完全冇變化」先係「人離開」而唔係
        //      「人坐喺車入面郁嘢」嘅分別點；人坐喺車入面只要掇檔／重新開門／車機有
        //      任何 live 欄位變動，④即刻唔成立。
        //   ⚠ 方向性：兩條新規則都只准「延後熄屏／提前喚醒」，非 P 或 speed>0 會把
        //      落車錨點清零 ⇒ 行車中被熄嘅路徑結構上唔存在（缺陷 #2 紅線）。
        bool any_door_open = car.doorDriverOpen || car.doorPassOpen ||
                             car.doorRearLeftOpen || car.doorRearRightOpen;
        bool door_open_live = any_door_open && (car.lastUpdateMs != 0) &&
                              (hud_elapsed_ms(car.lastUpdateMs, now_ms) < HUD_LINK_IDLE_OFF_MS);
        static bool s_door_open_seen = false;      // 開住門 ⇒ 未算落車
        static uint32_t s_egress_closed_ms = 0;    // 「門全部關咗」嘅時刻；0＝未構成落車事件
        if (any_door_open) {
            s_door_open_seen = true;
            s_egress_closed_ms = 0;
        } else if (s_door_open_seen) {
            s_door_open_seen = false;
            s_egress_closed_ms = now_ms;           // 落車邊沿
        }
        if (!park_idle) s_egress_closed_ms = 0;    // 郁車／非 P ⇒ 錨點作廢，要重新開門先再成立
        bool data_quiet = (car.dataChangedMs != 0) &&
                          (hud_elapsed_ms(car.dataChangedMs, now_ms) >= HUD_EGRESS_OFF_MS);
        bool egress_off = park_idle && !any_door_open && (s_egress_closed_ms != 0) &&
                          // ★ §75y（2026-10-06，自我更正）：呢度**唔准**經 `hud_elapsed_ms()`。
                          //   §75n 嘅 helper 專治「時間戳喺 `now` 取樣**之後**先寫」（跨核佇列／
                          //   同核後續賦值）⇒ `then > now` 時裸減法回捲成 ≈49.7 日假「早就過咗」。
                          //   但落車錨點只喺**同一輪、同一個 `now_ms`** 之下寫（上面 `= now_ms`），
                          //   構造上永遠唔會係未來時間戳 ⇒ 裸減法先係正確嘅模運算口徑：錨點喺回捲前、
                          //   `now_ms` 喺回捲後時，`now_ms - anchor` 照樣俾返真正經過嘅毫秒數。
                          //   反過嚟用 helper 嘅 `now >= then` 上限位會持續返 0，而且係**返足
                          //   49.7 日**（直到 `now_ms` 再次行到該值）⇒ 證據④條 45 s 快速倒數整個
                          //   死咗（方向只係「該熄未熄」，唔會提早熄 ⇒ 冇碰缺陷 #2 紅線，但 ③ 嘅
                          //   快速路徑會靜靜變成永不成立）。
                          (now_ms - s_egress_closed_ms >= HUD_EGRESS_OFF_MS) && data_quiet;

        // §67c：撕裂光學探針期間唔准熄屏（熄咗就無嘢好望，探針形同白做）。
        //   探針本身只喺 P 檔静止先准運行（見 hudSeamProbeTick 嘅安全紅線），
        //   所以呢條豁免唔會打開「行車中被熄／行車中被遮」嗰條紅線；探針一停
        //   （手停或到時自動收工），下面三條證據即刻恢復原樣。
        //   ⚠ 豁免寫成獨立一行、唔塞入上面嗰個三元運算式：check_consistency 的
        //   §66 紅線閘門以正規表示式釘住 `screen_off = !is_active ? (park_idle ||
        //   long_dead) : standby_off` 呢個形狀（改咗就要過閘門，唔許悄悄繞過）。
        //   §75d：行車中（is_active）分支由 `head_unit_off` 升做 `standby_off`
        //   ＝「(③指紋凍結 || ④落車待機) && !門開住」，只准加閘、唔准減閘。
        bool standby_off = (head_unit_off || egress_off) && !door_open_live;
        bool screen_off = !is_active ? (park_idle || long_dead) : standby_off;
        // ★ §78（2026-10-07，用家實車「上車插電後黑屏」）：斷流窗口唔准憑殘值熄屏。
        //   `!is_active` 只要封包靜 >8 s 就成立，而 `park_idle` 係睺**最後一幀殘值**
        //   （gear=='P' && speed==0）⇒ 收工時最後一幀係 P 檔（天天如此）嘅話，
        //   隔親早一上車、發射器未 reconnect（＝要求⑥嗰條慢初次連線）就已經
        //   「靜 >8 s ＋殘值 P」＝熄屏；而唯一嘅硬性喚醒 `door_open_live` 要
        //   fresh 封包 ⇒ 開住門都叫唔返 ⇒ 全黑＋零提示＋零自救，要等封包先返嚟。
        //   修法：斷流時只准用證據②（≥180 s 完全冇封包，先係真·車輛休眠）熄屏。
        //   方向性：呢行只准「延後熄屏／提前喚醒」，唔准減閘 ⇒ 冇碰缺陷 #2 紅線；
        //   通宵泊車（封包完全靜）照樣喺 180 s 後熄，§66 證據③／④（有封包但
        //   內容凍結／關門待機）行於 `is_active` 分支，完全唔受影響。
        if (!is_active && !long_dead) screen_off = false;
        if (hudSeamProbeActive()) screen_off = false;

        // ★ §81（2026-10-08，用家要求「車機螢幕狀態 = HUD 待機」）：raw76 bit64
        //   （car.displayOn）==0 ＝ 車機螢幕自己熄咗 ⇒ HUD 跟住待機。三重閘：
        //   封包 fresh（殘值唔算）＋泊車＋冇門開 —— 缺任何一閘都可能行車中熄屏
        //   （缺陷 #2 紅線）或開門時黑屏（§75d 硬喚醒優先）。只做 OFF 方向：
        //   bit64==1 唔准叫醒 —— 否則車機任何一次亮屏都壓過 §66 證據③
        //   （指紋凍結熄屏），AMOLED 燒屏窗口重開。
        bool raw76_disp_fresh = (car.lastUpdateMs != 0) &&
                                (hud_elapsed_ms(car.lastUpdateMs, now_ms) < HUD_LINK_IDLE_OFF_MS);
        if (raw76_disp_fresh && park_idle && !door_open_live && !car.displayOn) screen_off = true;

        uint8_t targetBrightness = 0;
        // §91①：mode 判據要喺 `if` 之外——下面嘅 `[DISP]` 取證行（只喺狀態轉換時印）
        //   都要落 `night=`／`ls=`，放喺 block 內就睇唔到。
        const bool lights_lit = car.isHeadlightOn ||
                                car.lightSwitch == LS_ON ||
                                car.lightSwitch == LS_PARKING;
        if (!screen_off) {
            // ★ §81：車機亮度同步（raw76 bit67，7-bit 0–127）×2 ⇒ 0–254 送 0x51；
            //   下限 HUD_BRIGHT_NIGHT（75）—— HUD 係行車安全件，車機校到最暗都
            //   唔會暗過夜間值；上限 254（127×2，避免 0xFF 特殊值）。後備＝時間窗：
            //   斷流／車機螢幕熄／bit67=0 時行返 §66 夜間 19:00~06:00 政策。
            // ★ §91①（2026-10-10，用家「早上屏幕的亮度不夠」）：**用車燈開關分早／晚**
            //   兩個模式，而唔再靠時間窗判「早上」：
            //     早上（冇任何燈著＋開關唔喺 ON／PARKING）
            //         ⇒ 車機亮度 ×2 **外加亮**（+HUD_BRIGHT_DAY_BOOST），托底 HUD_BRIGHT_DAY(200)
            //     晚上（亮燈）⇒ **照 §81 現狀**，一個 bit 冇改（×2、下限 75、上限 254）
            //   根因（唔係面板推唔到頂）：§81 條映射嘅托底值本来就係**夜間** 75，而早上
            //   車機通常校到 20–40 ⇒ ×2 得 40–80，俾 75 一托 ⇒ 白天實際跑嘅係夜間亮度。
            //   面板上限：0x51 係 8-bit（開機寫 0xFF、init 都寫 0xFF），254 只係軟件留底。
            bool is_night = lights_lit ||
                            (car.timestamp > 0 && (car.hour >= HUD_NIGHT_HOUR_START
                                                   || car.hour < HUD_NIGHT_HOUR_END));
            if (raw76_disp_fresh && car.displayOn) {
                int sync_bright = (int)car.displayBrightness * 2;
                if (lights_lit) {
                    if (sync_bright < HUD_BRIGHT_NIGHT) sync_bright = HUD_BRIGHT_NIGHT;
                } else {
                    sync_bright += HUD_BRIGHT_DAY_BOOST;   // §91①：早上外加亮
                    if (sync_bright < HUD_BRIGHT_DAY) sync_bright = HUD_BRIGHT_DAY;
                }
                if (sync_bright > 254) sync_bright = 254;
                targetBrightness = (uint8_t)sync_bright;
            } else {
                targetBrightness = is_night ? HUD_BRIGHT_NIGHT : HUD_BRIGHT_DAY;
            }
            car.screenBrightness = targetBrightness;
        }

        if (targetBrightness != lastBrightness) {
            Tita_CO5300* co5300 = static_cast<Tita_CO5300*>(gfx);
            // ★ §66：熄屏由「只 setBrightness(0)」升級做**面板級 Display OFF (0x28)**。
            //   只差一格電流：0x51=0 係 PWM 壓暗、像素驅動照舊（AMOLED 依然有電流、
            //   長時間靜態圖像會烙印）；0x28 先係真正停掉顯示掃描。喚醒時 0x29(Display ON)
            //   再補返 0x51（displayOn() 內含 0xFF），所以要喺佢之後先 setBrightness。
            //   GRAM 唔會因 0x28 清空 ⇒ 喚醒即刻見到原本嗰幀，唔使強制全屏重繪。
            if (targetBrightness == 0) {
                co5300->setBrightness(0);
                co5300->displayOff();
            } else {
                // ★ §78：`lastBrightness` 開機初值是 0xFF（「強制第一次同步」），
                //   舊寫法只喺 `== 0` 嘅邊沿發 0x29 ⇒ 第一次同步只 setBrightness、
                //   **永遠唔會補發 Display ON**。一旦面板喺 setup() 之後被任何
                //   （而家睇唔到嘅）路徑置成 OFF，就係「板仔活、LVGL 照畫、螢幕全黑」
                //   且冇任何自救邊沿。0x29 冪等 ⇒ 首輪都要當「由熄屏喚醒」處理。
                if (lastBrightness == 0 || lastBrightness == 0xFF) co5300->displayOn();
                co5300->setBrightness(targetBrightness);
            }
            // ★ §67：呢條係「熄屏／喚醒」嘅**取證行**，交付版都要喺車上睇到 ⇒
            //   一定要有一份落 Serial。之前只入 FlightLog，而枱架實測证明 FlightLog
            //   嘅落盤唔可靠（`~L` 匯出得返 `bytes=269 / dropped=321115`，完全冇
            //   [DISP] 行）⇒ §D1–D4 根本冇嘢對帳。一次狀態轉換先印一行（泊車 2 分鐘
            //   先至一條），唔屬於 §47 嗰種「渲染路徑正中央每秒彙總」⇒ 唔會拖慢渲染。
            //   格式字串只寫一次，兩路共用（避免 Serial／FlightLog 兩份格式漂移）。
            char disp_line[136];
            // §91① 欄位預算（可證最壞）：`[DISP] `7 ＋ `OFF`3 ＋ ` bright=254`11 ＋
            //   ` night=1`8 ＋ ` headlight=1`12 ＋ ` ls=4`5 ＋ `(src=1)`7 ＋
            //   ` frozen=4294967295`18 ＋ ` door=1`7 ＋ ` egress=4294967295`18 ＋
            //   ` dp=1`5 ＋ ` br=127`7 ＋ NUL = **119** ≤ 136。新加欄要重算呢條數。
            //   `night=` 而家＝§91① mode（燈著咗＝1），唔再係「亮度==75」嘅事後推論；
            //   `ls=` ＝ raw76 lightSwitch 原值，實車早上／夜晚各跑一次先分得到 AUTO 有冇誤判。
            snprintf(disp_line, sizeof(disp_line),
                     "[DISP] %s bright=%u night=%d headlight=%d ls=%d(src=%d) frozen=%lus door=%d egress=%lus dp=%d br=%u",
                     targetBrightness == 0 ? "OFF" : "ON",
                     (unsigned)targetBrightness,
                     lights_lit ? 1 : 0,
                     car.isHeadlightOn ? 1 : 0, (int)car.lightSwitch, car.headlightSourceSet ? 1 : 0,
                     // §75n：取證行都要用 helper —— 否則 `frozen=` 會印出 ≈4,294,967 秒
                     // （回捲），而呢行正正係 §66 證據③喺實車 log 對帳嘅唯一數字來源。
                     (unsigned long)(car.dataChangedMs ? hud_elapsed_ms(car.dataChangedMs, now_ms) / 1000 : 0),
                     any_door_open ? 1 : 0,
                     // §75y：同證據④ —— 自寫自比嘅錨點用裸模減法。經 helper 嘅話，跨回捲錨點之後
                     //   `egress=` 會印 0 印足 49.7 日（＝「啱啱先關門」講成永久），都係假佐證。
                     (unsigned long)(s_egress_closed_ms ? (now_ms - s_egress_closed_ms) / 1000 : 0),
                     // §81：車機螢幕電源（bit64）＋車機 raw 亮度（bit67，0–127）——
                     //   歸因「車機叫熄／車機亮度幾多」嘅實車 log 來源（同 [RAW76] br= 同義）。
                     car.displayOn ? 1 : 0, (unsigned)car.displayBrightness);
            Serial.println(disp_line);
            flightLogPrintf("%s", disp_line);
            lastBrightness = targetBrightness;
        }

        g_NaviUI.update(car);

        // §67c 撕裂光學探針：喺渲染之前改物件 ⇒ 同一輪 lv_timer_handler 就推出螢幕
        hudSeamProbeTick(now_ms, car);

        uint32_t t_refr0 = micros();
        lv_timer_handler();
        uint32_t t_refr_us = micros() - t_refr0;
#if HUD_DRAW_STATS
        naviui_draw_stats_tick(now_ms);   // §52：內部限速每秒一行，不影響非量測版
#endif
        static uint32_t s_last_refr_log = 0;
        if (now_ms - s_last_refr_log >= 1000 && t_refr_us > 1000) {
            s_last_refr_log = now_ms;
#if HUD_RENDER_DIAG
            Serial.printf("[PERF] lv_timer_handler time = %u us (%.1f ms)\n", (unsigned)t_refr_us, t_refr_us / 1000.0f);
#else
            // 同 [FLUSH_PERF]：渲染迴圈正中央不碰 USB，只進 FlightLog 環
            flightLogPrintf("[PERF] lv_timer_handler time = %u us (%.1f ms)", (unsigned)t_refr_us, t_refr_us / 1000.0f);
#endif
        }

#if HUD_INV_VERIFY
        // §50 殘影驗證：放在 [PERF] 之後——它自己那次全屏重繪不該計進渲染耗時。
        hudInvCheck(millis());
#endif

        // ---- 渲染診斷（每 2 秒一行）----
        // 為什麼需要：日誌裡的 `[Tesla]` 行只證明「解碼鏈」正確，**不證明渲染鏈有跟上**。
        // 沒有攝影機時，兩者的落差只能靠這行區分：
        //   · 這行有變化 且 flush/frames 遞增 → 渲染層正常，面板應該已經變了
        //   · 這行沒變化                     → NaviUI 沒收到新狀態（queue／update 的問題）
        //   · flush/frames 不遞增           → LVGL 沒有刷新面板（顯示層的問題）
        // 同時以真實幀計數 (frames) 量測實際 FPS，解決分塊傳輸導致 FPS 虛高的問題。
        static uint32_t s_dbg_t0 = 0, s_dbg_frame0 = 0;
        now_ms = millis();
        if (now_ms - s_dbg_t0 >= 2000) {
            uint32_t f = g_lvFlushCount;
            uint32_t frames = g_lvFrameCount;
            uint32_t dt = now_ms - s_dbg_t0;
            float fps = (s_dbg_t0 == 0 || dt == 0)
                            ? 0.0f : (float)(frames - s_dbg_frame0) * 1000.0f / (float)dt;
            uint32_t rx = 0, drop = 0;
            bleDebugStats(&rx, &drop);
            // §75w／§75w-3：476 = 基底格式可證最壞 297 ＋ `lag_suf` 可證最壞 130
            //   ＋ `fev_suf` 可證最壞 48 ＋ NUL。320 係「而家啱好冇截到」而非
            //   「構造上冇得截」：`snprintf` 先寫基底、兩段 `strncat` 再補後綴，
            //   一旦 `flush=`／`frames=` 累計到 8–10 位數，被截走嘅正正係行尾嘅
            //   `fev=` —— 即實車唯一嘅軸③儀表。
            //   預算由 `tools/check_consistency.py` 嘅 `ui_line_fit_75w` 閘從源碼算
            //   （佢同時驗 `fev=` 唔准喺 `#if HUD_DEBUG_UI` 範圍內），再加欄位時佢會紅。
            char ui_line[512];
            snprintf(ui_line, sizeof(ui_line),
                     "[UI] gear=%c speed=%d hold=%d soc=%d%% range=%d "
                     "ap=%d/%d gate=%d park=%d mode=%d linked=%d "
                     "| flush=%u frames=%u fps=%.1f | bleRx=%u drop=%u",
                     car.gear, car.speed, car.isHold ? 1 : 0,
                     car.batterySoc, car.remainRangeKm,
                     car.apStateCode, car.apMainState,
                     car.apDisplayGate ? 1 : 0, car.autoParkFlag ? 1 : 0,
                     car.driveMode, car.isLinked ? 1 : 0,
                     (unsigned)f, (unsigned)frames, fps, (unsigned)rx, (unsigned)drop);
#if HUD_DEBUG_UI
            // §75i：車速顯示延遲（需求②）。`lag=` 依序係 max/avg/n，`t=` 係段內最大落後
            //   格數，`o=` 係「未收結段已經飄咗幾耐」（用家講「慢半秒」通常就係呢個），
            //   `c=` 係 §75c 目前重繪節拍、`f=` 係光毯透明度、`p=` 係本窗口最大幀距
            //   （`NaviUI::update()` 之間）⇒ 一眼分得出慢喺邊一層。
            //   ⚠ `lag` 係端到端（資料抵達→畫出），但注入同渲染喺同一個 iteration 排空時
            //     佢只會淨低幀內幾十 ms；真正嘅等待喺 `p=`。兩個一齊睇先至唔會假綠。
            //   §75k 再加兩欄：`q=` 抵達→**真係推完上屏**（用家個眼到嘅延遲），
            //   `w=` 係呢個窗口有幾多次數字更新真係上咗屏（q 冇樣本就係量測冇蓋到）。
            //   用 strncat 而唔改上面嗰個 snprintf：產品版一行字都唔多印，調試版先加後綴。
            //   §75w 再加 `fev=<wr>/<fs>/<busy_ms>/<max_ms>`：本窗口嘅 littlefs
            //     write()/flush() 事件數同「cache 暫停」總/單次最長毫秒。
            //     呢欄存在嘅理由：`[FLLOG]` 只出 USB ⇒ 實車冇接線就傾唔到軸③
            //     （flash 寫入 ↔ 幀距尖峰），而 `[UI]` 行有鏡射入 flash，事後匯出先睇到。
            //     ⚠ `lag_suf` 由 96 放大到 192 = 全部 `%u` 取 10 位數嘅最壞長度（175+1），
            //       即「字串構造上唔會俾人截短」⇒ `w=`/`fev=` 唔會因為前面爆位而消失。
            //   ⚠ §75w-3：`fev=` 已經搬咗出呢個 `#if`（下面嗰個塊）⇒ 呢度唔准再放返入去。
            {
                uint32_t lag_max = 0, lag_avg = 0, open_ms = 0, cad_ms = 0, fsd_opa = 0, tick_ms = 0;
                uint32_t pix_max = 0;
                uint16_t lag_n = 0, lag_trail = 0, pix_n = 0;
                naviui_speed_lag_read_75i(now_ms, &lag_max, &lag_avg, &lag_n,
                                          &lag_trail, &open_ms, &cad_ms, &fsd_opa, &tick_ms,
                                          &pix_max, &pix_n);
                char lag_suf[192];
                snprintf(lag_suf, sizeof(lag_suf),
                         " | lag=%u/%u/%u t=%u o=%u c=%u f=%u p=%u q=%u w=%u",
                         (unsigned)lag_max, (unsigned)lag_avg, (unsigned)lag_n,
                         (unsigned)lag_trail, (unsigned)open_ms,
                         (unsigned)cad_ms, (unsigned)fsd_opa, (unsigned)tick_ms,
                         (unsigned)pix_max, (unsigned)pix_n);
                size_t used = strlen(ui_line);
                strncat(ui_line, lag_suf, sizeof(ui_line) - used - 1);
            }
#endif
            // §75w-3（2026-10-06）：`fev=` 一定要喺 `#if HUD_DEBUG_UI` **之外**。
            //   舊版把呢欄同 `lag=` 擺同一個 debug 後綴 ⇒ 車上跑交貨／出廠版
            //   （`esp32-s3-devkitc-1-factory` 係 `-DHUD_DEBUG_UI=0`）時 `fev=` 構造上冇可能出現，
            //   而 §75w 成條軸③嘅取證路徑寫明就係「實車冇 USB 線 ⇒ 匯出 flash 日誌食 `fev=`」
            //   ⇒ 嗰版連儀表都唔存在，②嘅歸因會靜靜變返「未測」。
            //   呢度只多印 4 個 `%u`（可證最壞 49 字），換到交貨版都有軸③；`lag=` 那些
            //   端到端欄位照舊只喺調試版出（佢哋先係大頭）。
            //   ⚠ `flightLogFlashEventsWindow()` 係**取走即清零** ⇒ 全檔只准呢一個呼叫點，
            //     而調試版都唔准喺 `#if` 內再呼叫第二次（`ui_line_fit_75w` 閘釘住呼叫次數）。
            {
                uint32_t fl_wr = 0, fl_fs = 0, fl_busy = 0, fl_max = 0;
                flightLogFlashEventsWindow(&fl_wr, &fl_fs, &fl_busy, &fl_max);
                char fev_suf[64];
                snprintf(fev_suf, sizeof(fev_suf), " fev=%u/%u/%u/%u",
                         (unsigned)fl_wr, (unsigned)fl_fs,
                         (unsigned)fl_busy, (unsigned)fl_max);
                size_t used = strlen(ui_line);
                strncat(ui_line, fev_suf, sizeof(ui_line) - used - 1);
            }
            Serial.println(ui_line);
            bleDebugNotify(ui_line);

            // ---- LVGL 內部堆積水位（2026-09-22 新增）--------------------------
            // 為什麼需要：內部 SRAM 只剩 ~36 KB，而 LVGL 的靜態堆積
            //   LV_MEM_SIZE = 192 KB 佔 DRAM 靜態用量約 60%（src/lv_conf.h 的說明）。
            //   目前唯一能釋放它的手段是 C1（改配置於 PSRAM），但 C1 有 −22.7% 的
            //   動態 FPS 代價；若實測水位遠低於 192 KB，直接調降 LV_MEM_SIZE 可以
            //   **零效能代價**換到內部 SRAM。此前全專案沒有任何 lv_mem_monitor 呼叫
            //   ⇒ 這個決策一直沒有數據支撐。
            // 安全性：本行與 update()／lv_timer_handler() 同在 TaskDisplay（Core 0）
            //   同一任務內，不與其他核心競爭 LVGL 堆積；且 lv_mem_monitor 是唯讀統計。
            //   LV_MEM_CUSTOM != 0（C1 開啟）時 LVGL 會回傳全 0，屬預期行為、不會編譯失敗。
            {
                lv_mem_monitor_t mon;
                lv_mem_monitor(&mon);
                char mem_line[192];
                snprintf(mem_line, sizeof(mem_line),
                         "[MEM] lv_mem used=%u/%u (%u%%) max_used=%u frag=%u%% "
                         "| int_heap_free=%u min_free=%u\n",
                         (unsigned)(mon.total_size - mon.free_size), (unsigned)mon.total_size,
                         (unsigned)mon.used_pct, (unsigned)mon.max_used, (unsigned)mon.frag_pct,
                         (unsigned)esp_get_free_heap_size(),
                         (unsigned)esp_get_minimum_free_heap_size());
                Serial.println(mem_line);
                bleDebugNotify(mem_line);
            }

            // §86③（2026-10-09）：光毯繪製成本**逐組分解**（quad／edge／center／ruler）。
            //   點解要獨立一行：`[UI]` 得悉「光毯幀 143–227 ms」，但成個 §85④／§86①②嘅
            //   修正都建喺「錢花喺邊一組圖元」呢個**未有數**嘅前提上。下一刀（削段數、
            //   削 round cap、定削標尺）由呢行決定，唔准再靠推測。
            //   `cb=` 係本窗口光毯真係被 raster 嘅次數（§86① 噪音閘生效后，直線倒車
            //   應該見到 cb 跌到接近 0；如果仲係每幀一次，即死區俾實車抖動穿越 ⇒ 要再收）。
            //   只在 HUD_DEBUG_UI 編譯；出廠映像零變化。
#if HUD_DEBUG_UI
            {
                uint32_t cb_n = 0, q_ms = 0, e_ms = 0, c_ms = 0, r_ms = 0, a_ms = 0, clip_k = 0;
                naviui_fsd_draw_read_86(&cb_n, &q_ms, &e_ms, &c_ms, &r_ms, &a_ms, &clip_k);
                // ⚠ 一律印行（包括 cb=0）：「冇呢行」同「有呢行但 cb=0」係兩個唔同判詞——
                //   前者可能係光毯根本唔喺螢幕上（要配 `[UI]` 嘅 `f=` 透明度先判得到），
                //   後者先係 §86① 噪音閘生效嘅正面證據。
                {
                    const uint32_t d86 = cb_n ? cb_n : 1u;   // cb=0 唔准除零
                    char fsd_line[160];
                    snprintf(fsd_line, sizeof(fsd_line),
                             "[FSD86] cb=%u ms/cb=%u quad=%u edge=%u ctr=%u rul=%u arr=%u clip=%u\n",
                             (unsigned)cb_n,
                             (unsigned)((q_ms + e_ms + c_ms + r_ms + a_ms) / d86),
                             (unsigned)(q_ms / d86), (unsigned)(e_ms / d86),
                             (unsigned)(c_ms / d86), (unsigned)(r_ms / d86),
                             (unsigned)(a_ms / d86),
                             (unsigned)(clip_k / d86));
                    Serial.println(fsd_line);
                }
            }
#endif

            s_dbg_t0 = now_ms;
            s_dbg_frame0 = frames;

            // BLE 連線診斷（2026-09-20）：與螢幕面板同一份資料。
            // 每 2 秒一次，只在未連線時輸出 —— 連上之後就不必再刷。
            // 這條日誌是「實車沒接 USB、事後才插線取證」時唯一能拿到的線索。
            if (!car.isLinked) {
                BleDiagnostics bd = g_TeslaSerial.getBleDiag();
                char ble_line[320];
                snprintf(ble_line, sizeof(ble_line),
                         "[BLEDBG] T+%u.%us state=%s(%u.%us) fail=%s "
                         "tgt=%s scan=%u hit=%d retry=%u/%u\n",
                         (unsigned)(bd.bootMs / 1000), (unsigned)((bd.bootMs % 1000) / 100),
                         bleStateNamePublic((uint8_t)bd.state),
                         (unsigned)(bd.stateElapsedMs / 1000),
                         (unsigned)((bd.stateElapsedMs % 1000) / 100),
                         bleFailNamePublic((uint8_t)bd.lastFail),
                         bd.targetMac[0] ? bd.targetMac : "(none)",
                         (unsigned)bd.scanCount, bd.scanHit ? 1 : 0,
                         (unsigned)bd.attempts, (unsigned)bd.totalAttempts);
                Serial.println(ble_line);
                bleDebugNotify(ble_line);

                for (uint8_t i = 0; i < bd.scanCount; i++) {
                    char sc[128];
                    snprintf(sc, sizeof(sc), "[BLEDBG]   scan#%u %s %s rssi=%d%s",
                             (unsigned)(i + 1),
                             bd.scan[i].name[0] ? bd.scan[i].name : "(noname)",
                             bd.scan[i].mac, (int)bd.scan[i].rssi,
                             bd.scan[i].matched ? "  <== MATCH" : "");
                    // ★ §47 同源取捨：這批明細是**開機期最大的日誌流量**
                    //   （每 2 s × 8 條 ≈ 0.9 KB/s），實測把鏡像環灌到丟棄
                    //   62 KB／105 s，把真正要留證的 [FLUSH_STAT]／[UI] 全擠掉。
                    //   掃描**結果**已經由上面那條 `[BLEDBG] T+…` 摘要行進 flash
                    //   （scan=N hit=…），明細留在 USB 即夠台架除錯 ⇒ 只走 USB。
                    //   代價：實車事後取證看不到「掃到哪些 MAC」——那是刻意取捨。
#if FLIGHTLOG_ENABLE
                    Serial.printlnUSB(sc);
#else
                    // 日誌關閉版（`-DFLIGHTLOG_ENABLE=0`）：`Serial` 未被鏡射成
                    // 替身，就係原生 USB 本體 ⇒ 沒有 flash 鏡像可跳過，直接 println。
                    // （缺呢個分支會令 renderdiag-nolog 環境自 §47 起無法編譯：
                    //   'class HWCDC' has no member named 'printlnUSB'。）
                    Serial.println(sc);
#endif
                }
            }
        }

        // 週期節拍鎖定 60 FPS (16ms 週期)，同時保證 FreeRTOS IDLE 任務有空檔執行看門狗餵狗
        //
        // ★ 2026-09-23 §46 實機防禦（task_wdt abort 根因之一）：
        //   vTaskDelayUntil 在本迭代耗時 ≥ 16 ms 時「不讓步直接返回」
        //   （xTicksToDelay==0 分支不調用 vTaskDelay）。若渲染負載連續超過週期
        //   （實測：D 檔穩定態每幀 30–150 ms 重繪 × 連續 5 秒），Core 0 的 IDLE
        //   將**完全拿不到時間片** ⇒ task_wdt 判 IDLE 餓死 ⇒ abort() 重啟。
        //   修法：只要本迭代已吃掉整個週期，就顯式 vTaskDelay(1) 強制讓出一格，
        //   IDLE 無論渲染多重都保證 ≥1 kHz 的餵狗窗口。
        //   ⚠ 這**不是**替代「找出重繪源」的藉口 —— 重繪源另計（見 TASKS §46 待辦）。
        if (millis() - t_loop0 >= 16) {
            vTaskDelay(1);
        }
        vTaskDelayUntil(&xLastWakeTime, xPeriod);
    }
}

void setup() {
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0); // 核心防禦：設定 USB CDC 為非阻塞寫入（超時 0ms），緩衝區滿時不卡死 FreeRTOS 任務
    delay(500); // 等待 USB CDC 完成連線枚舉
    Serial.println("\n=======================================================");
    Serial.println("   TITA HUD ULTRA 466x466 (1:1 原廠韌體復刻架構)");
    // 版本 + 建置編號（2026-09-22 新增）
    //   來源是映像內 app_desc.version，由 scripts/version_stamp.py 在建置後寫入。
    //   放在 FlightLog 掛載**之前**，所以這一行不會進 flash 日誌 —— 這是刻意的：
    //   要在日誌裡查版本，請看 flightLogBegin() 之後的那一行（見下）。
    Serial.printf("   版本 %s\n", esp_ota_get_app_description()->version);
    Serial.println("=======================================================");

    // 2. ★ §78（2026-10-07，用家實車回報「今早上車插電後黑屏、沒有顯示」）：
    //    面板供電＋CO5300 初始化＋Display ON 挪到 setup() 的最前面，
    //    在 NVS／SPIFFS 掛載（flightLogBegin）／NVS 讀取（Preferences 取 MAC）
    //    之前完成。
    //    為什麼：原本呢三樣嘢排喺面板初始化前面，而面板喺 TaskDisplay 之前
    //    一直係「通電但全黑」（見下面 §28 嗰段註解）⇒ 任何一步（壞 flash 檔系統、
    //    NVS 回讀、Mount 重試）阻塞或 panic 重啟，用家見到嘅都係**純黑**，
    //    同「塊板死咗」完全無法區分 —— 正正係今早嘅症狀。
    //    順序改咗之後：板仔只要跑到 setup() 就必定有點亮嘅螢幕，
    //    跑到呢度但未進 TaskDisplay 就係藍屏（=「活咗但初始化卡住」），
    //    「一次點亮」由「靠後面所有步驟都唔好卡」變返構造性保證。
    //    ⚠ 開機畫面唔准用 BLACK：黑屏無法與熄屏／死機區分（§78 閘門釘住呢一點）。
    Serial.println("[Display] Powering on AMOLED panel (GPIO 18 HIGH)...");
    pinMode(AMOLED_PWR_PIN, OUTPUT);
    digitalWrite(AMOLED_PWR_PIN, HIGH);
    delay(20);

    Serial.println("[Display] Initializing QSPI AMOLED panel at 80MHz...");
    gfx->begin(80000000);
    gfx->setRotation(0);
    gfx->displayOn();
    // 開機預設亮度 50% (0x80)，避免夜間啟動時刺眼；後續由 TaskDisplay 依車況同步
    static_cast<Tita_CO5300*>(gfx)->setBrightness(0x80);
    gfx->fillScreen(BLUE);
    Serial.println("[Display] AMOLED panel lit (BLUE boot canvas, pre-init).");

    // 1. 初始化 NVS 快閃記憶體
    //    直接呼叫 ESP-IDF 的 nvs_flash_init()，不經由 WiFi 的初始化路徑。
    //    （本版已移除 WiFi；此處僅為後續 Preferences 讀取做準備）
    initNVS();

    // 1.5 實車調試日誌（FlightLog）
    //     必須在 initNVS() 之後（SPIFFS 與 NVS 共用同一個 flash 驅動），
    //     且在後續任何 Serial 輸出之前 —— 這樣連「讀取發射器 MAC」的訊息
    //     都會進日誌。實車沒接 USB 時，這是唯一的證據來源。
    //
    //     ⚠ 注意：本行之後的所有 Serial 輸出才會被鏡射。
    //       flightLogBegin() 自己印的幾行是「已掛載」的證明，會出現在
    //       USB 上但不進 flash（此時檔案才剛開好）。
#if FLIGHTLOG_ENABLE
    flightLogBegin();
#endif

    // 1.6 開機原因與異常復位累計（2026-09-22 新增）
    //     必須在 FlightLog 之後（才會寫進 flash）、在其它初始化之前（越早越可靠）。
    logBootCause();

    // 1.7 版本 + 建置編號（2026-09-22 新增）
    //     刻意放在 FlightLog **之後** ⇒ 這一行會寫進 flash 日誌。
    //     實車沒接 USB 時，用 tools/fetch_flightlog.py 匯出的日誌就能回答
    //     「這台裝置跑的到底是哪一版」—— 這是排查「改了卻沒生效」的第一個問題，
    //     而過去只能靠猜。
    Serial.printf("[BOOT] 韌體版本 %s\n", esp_ota_get_app_description()->version);
    // §78：面板喺 NVS／SPIFFS 掛載之前就已點亮 ⇒ 呢度補一行入 flash 日誌，
    //   令「讀取發射器 MAC」之前嘅取證順序喺實車匯出檔都睇到（排查黑屏用：
    //   有呢行＝面板初始化跑到；冇＝死喺 NVS/SPIFFS 之前）。
    Serial.println("[Display] panel lit before NVS/FS (boot-visible guarantee).");

    // 讀取原廠儲存的發射器 MAC (globalConfig -> wchAddress)
    // ⚠ 預設值統一引用 TeslaSerial.h 的 TITA_TX_DEFAULT_MAC（2026-09-21 §27 去重）
    Preferences prefs;
    String senderMac = TITA_TX_DEFAULT_MAC;
    if (prefs.begin("globalConfig", true)) {
        senderMac = prefs.getString("wchAddress", TITA_TX_DEFAULT_MAC);
        prefs.end();
    }
    Serial.println("\nPro Board Configured.\nType-C Connected.");
    Serial.printf("WCH BAUD: 115200 | SENDER MAC: %s\n\n", senderMac.c_str());

    // 4. 初始化 LVGL 8.3 (優先使用 8MB PSRAM，若失敗自動切換內部 SRAM 避免崩潰)
    Serial.println("[LVGL] Initializing LVGL 8.3 with PSRAM Draw Buffer...");
    lv_init();

    uint32_t buf_lines = SCREEN_HEIGHT; // 466 行滿屏全畫格雙緩衝 (466x466x2 = 434KB x 2 = 868KB PSRAM，徹底消除水平分塊撕裂)
    size_t buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);

#if HUD_DRAW_BUF_LINES
    // §49 A/B 量測用：把繪圖緩衝**強制**放進內部 SRAM（行數由建置旗標給）。
    //   動機：§49 實測 [PERF] 96.6 ms 中只有 26% 是 QSPI 推屏，其餘 74% 是
    //   LVGL 軟體渲染 —— 而渲染就是「逐畫素寫進繪圖緩衝」。PSRAM 與 SPI flash
    //   共用 SPI0，任何 flash 存取（FlightLog 寫入）期間 cache 關閉，PSRAM
    //   跟著凍結 ⇒ 渲染被拖慢。SRAM 不受 cache 影響，故這條 A/B 能直接回答
    //   「74% 的渲染成本裡有多少是 PSRAM／cache 造成的」。
    //   失敗時不崩潰：回退到原本的 PSRAM 滿屏配置。
    buf_lines = HUD_DRAW_BUF_LINES;
    buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);
    buf1 = (lv_color_t *)heap_caps_aligned_alloc(16, buf_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    buf2 = (lv_color_t *)heap_caps_aligned_alloc(16, buf_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (buf1 && buf2) {
        Serial.printf("[LVGL] A/B: draw buffer forced to internal SRAM (%u lines x %u B x2)\n",
                      (unsigned)buf_lines, (unsigned)buf_bytes);
    } else {
        Serial.println("[LVGL] A/B: internal SRAM draw buffer unavailable, falling back to PSRAM");
        if (buf1) { free(buf1); buf1 = nullptr; }
        if (buf2) { free(buf2); buf2 = nullptr; }
        buf_lines = SCREEN_HEIGHT;
        buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);
    }
#endif

    // Tier 1: 嘗試配置 466 行滿屏 PSRAM 雙緩衝 (64 位元組快取行對齊)
    if (!buf1) buf1 = (lv_color_t *)heap_caps_aligned_alloc(64, buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf2) buf2 = (lv_color_t *)heap_caps_aligned_alloc(64, buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (!buf1 || !buf2) {
        Serial.println("[LVGL] Warning: PSRAM alloc 466 lines failed, cleaning up and trying 233 lines...");
        if (buf1) { free(buf1); buf1 = nullptr; }
        if (buf2) { free(buf2); buf2 = nullptr; }

        // Tier 2: 降級嘗試配置 233 行 PSRAM 雙緩衝
        buf_lines = 233;
        buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);
        buf1 = (lv_color_t *)heap_caps_aligned_alloc(64, buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        buf2 = (lv_color_t *)heap_caps_aligned_alloc(64, buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }

    if (!buf1 || !buf2) {
        Serial.println("[LVGL] Warning: PSRAM alloc failed completely, fallback to internal SRAM!");
        if (buf1) { free(buf1); buf1 = nullptr; }
        if (buf2) { free(buf2); buf2 = nullptr; }

        // Tier 3: 嘗試配置 15 行內部 SRAM 雙緩衝 (16 位元組對齊, ~27.3 KB)
        buf_lines = 15;
        buf_bytes = SCREEN_WIDTH * buf_lines * sizeof(lv_color_t);
        buf1 = (lv_color_t *)heap_caps_aligned_alloc(16, buf_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        buf2 = (lv_color_t *)heap_caps_aligned_alloc(16, buf_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);

        // Tier 4: 若雙緩衝亦不足，嘗試單緩衝
        if (!buf1 && buf2) { buf1 = buf2; buf2 = nullptr; }
        if (buf1 && !buf2) {
            Serial.println("[LVGL] Warning: SRAM double buffer failed, operating in single buffer mode!");
        }
    }

    if (!buf1) {
        Serial.println("[LVGL] CRITICAL ERROR: Failed to allocate ANY display buffer!");
        while (true) { delay(1000); }
    }

    Serial.printf("[LVGL] Draw buffer initialized: %u lines (%u bytes/buf x %d) in %s\n",
                  (unsigned)buf_lines, (unsigned)buf_bytes, buf2 ? 2 : 1,
                  esp_ptr_external_ram(buf1) ? "PSRAM" : "Internal SRAM");

    lv_disp_draw_buf_init(&draw_buf, buf1, buf2, SCREEN_WIDTH * buf_lines);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = SCREEN_WIDTH;
    disp_drv.ver_res = SCREEN_HEIGHT;
    disp_drv.flush_cb = my_disp_flush;
    disp_drv.draw_buf = &draw_buf;
    // §67「一幀一推」：舊行為就算有 466x466 滿屏雙緩衝，LVGL 仍會把同一幀的
    //   多個不相交髒區**逐區渲染＋逐區推送**（`lv_refr.c:666` 迴圈 ⇒ 每區一次
    //   flush）。推完 A 區要先用 CPU 渲染 B 區先推得出 B ⇒ 中間「A 新 B 舊」
    //   同時喺面板上，實測中位 22–23 ms、最大 492 ms（撕裂嘅直接觀測量）。
    //   `full_refresh` 係 LVGL 唯一構造上唔可能拼接嘅模式：任何失效都升格為
    //   整屏髒區（`lv_refr.c:235`）⇒ 一幀一次 flush、一次推完整屏，兩塊全尺寸
    //   PSRAM 緩衝做前後緩衝交換。取捨同 A/B 實測數見上方 `HUD_FULL_REFRESH`。
    // ★ full_refresh 嘅**前提**：緩衝真係容得下一整屏。LVGL 8.3 嘅 `refr_area()`
    //   喺 full_refresh 之下把 0,0…465,465 成幅直接寫入 `buf_act`，**唔會**再按
    //   `draw_buf->buf_size` 分塊（見 `.pio/libdeps/.../lvgl/src/core/lv_refr.c:636-645`）
    //   ⇒ 緩衝細過一屏（上面 Tier 2/3/4 降級、或 `HUD_DRAW_BUF_LINES=15` 呢類 A/B
    //   環境）時，呢度唔係「變慢」而是**寫穿緩衝＝記憶體毀損**。§67 把預設改做 1
    //   之後，`esp32-s3-devkitc-1-srambuf`／`-renderdiag-sram` 兩條環境正正踩喺呢度。
    //   所以以**實際幾何**為準：夠一屏＋有第二緩衝先准一幀一推；否則退回逐區推送
    //   （會拼接，但 bench 嘅 T6／T13 會即刻報紅 ⇒ 唔會靜默），並喺開機印一行警告。
    const bool s_full_buf_ok = (buf2 != NULL) && (buf_lines >= SCREEN_HEIGHT);
    if (HUD_FULL_REFRESH && !s_full_buf_ok) {
        Serial.println("[LVGL] WARN: full_refresh 需要整屏雙緩衝 (466x466 x2); "
                       "實際緩衝細過一屏 => 退回逐區推送（會拼接，hw_tear_bench 會報紅）");
    }
    disp_drv.full_refresh = (HUD_FULL_REFRESH && s_full_buf_ok) ? 1 : 0;
    lv_disp_drv_register(&disp_drv);

#if HUD_INV_VERIFY
    // §50 影子面板（各 466x466x2 = 434 KB PSRAM）：交付版不會走到這裡。
    s_panelShadow = (uint16_t *)heap_caps_malloc((size_t)PANEL_PX * sizeof(uint16_t),
                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_panelTruth  = (uint16_t *)heap_caps_malloc((size_t)PANEL_PX * sizeof(uint16_t),
                                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_panelShadow || !s_panelTruth) {
        Serial.println("[INVCHK] WARNING: shadow alloc failed, verifier disabled");
        free(s_panelShadow); free(s_panelTruth);
        s_panelShadow = nullptr; s_panelTruth = nullptr;
    } else {
        memset(s_panelShadow, 0, (size_t)PANEL_PX * sizeof(uint16_t));
        memset(s_panelTruth, 0, (size_t)PANEL_PX * sizeof(uint16_t));
        Serial.println("[INVCHK] shadow panels allocated (2 x 434 KB PSRAM)");
    }
#endif

    // 5. 初始化 1:1 UI
    Serial.println("[UI] Initializing 1:1 NaviUI components...");
    g_NaviUI.init();
#if HUD_DRAW_STATS
    naviui_attach_draw_stats();   // §52：UI 建好之後掛事件，逐物件量渲染畫素
#endif
    Serial.println("[UI] NaviUI initialized.");

    // 6. 建立車況通訊佇列
    s_telemetryQueue = xQueueCreate(1, sizeof(TeslaCarStatus));

    // 7. 啟動發射器串口，並把目標 MAC 交給驅動（**不在這裡連線**）
    //
    //    ★ 2026-09-21（§27）修正：此處原本是同步阻塞的 connectTransmitter()，
    //      最壞情況會讓 setup() 卡 12,700 ms，而 TaskDisplay 建立在其後 →
    //      實車「HUD 先開機、發射器還沒上電」時會黑屏約 13.7 秒，與『壞掉』無法區分。
    //
    //      逆向 HUD_Ultra_Screen.elf 後的實證：原廠 setup()（0x42014d60–0x4201554c）
    //      只做兩件事就返回 ——
    //        xTaskCreatePinnedToCore(0x42014094, "taskReadSerial", 3072, 0, prio 1, core0)
    //        xTaskCreatePinnedToCore(0x4201375c, "TaskDisplay",   8192, 0, prio 4, core0)
    //      然後 vTaskDelete(NULL)。setup() 全函式體**不含**任何 AT+CONN / AT+SCAN 引用，
    //      連線完全由 taskReadSerial 負責（其本體即 0x42014094，內含 CH9141 AT 指令序列）。
    //      → 複刻版此處原本是**偏離原廠**，不是複刻。故改為只設 MAC、不連線。
    //
    //      註：舊註解聲稱「1:1 復刻原廠 0x42014b00」為不實陳述；
    //          0x42014b00 落在輔助函式 0x42014ae8 中段，既非連線呼叫也非任務建立點。
    g_TeslaSerial.begin();
    g_TeslaSerial.setTargetMac(senderMac.c_str());

    // 8. 啟動藍牙骨幹（GATT server＋MTU 247＋廣播＋無線調試 BleDebug；§71(d) 起骨幹住喺 HudBleServer）
    hudBleServerBegin();

    // 9. 建立雙核 FreeRTOS 任務
    //    ★ 內部堆余量在此留一行取證：`-DHUD_DRAW_BUF_LINES`（繪圖緩衝搬進內部 SRAM）
    //      那一輪兩個任務都 `created: FAIL`，但只看 FAIL 無法定位「差多少」。
    //      任務堆疊需求：taskReadSerial 6144 + TaskDisplay 8192（單位＝word，×4 B）。
    Serial.printf("[System] internal heap: free=%u largest=%u B\n",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    //    原廠對應位址（逐位元組驗證，2026-09-21 §27）：
    //      "taskReadSerial" 的字串載入在原廠 0x4201545d；"TaskDisplay" 在 0x42015476。
    //    ⚠ 注意：複刻版把 taskReadSerial 放在 **Core 1**、原廠放在 **Core 0**。
    //      這是刻意的架構改動（車況鏈與 UI 分核，避免互相搶 CPU），並非複刻，
    //      故不應為了「對齊原廠位址」而改回 Core 0。
    BaseType_t r1 = xTaskCreatePinnedToCore(
        taskReadSerial,
        "taskReadSerial",
        6144, // 擴充堆疊由 4096 至 6144，提供高頻封包解析與 NimBLE 呼叫充裕空間
        NULL,
        1,
        NULL,
        1 // Core 1
    );
    Serial.printf("[System] taskReadSerial created: %s\n", (r1 == pdPASS) ? "OK" : "FAIL");

    BaseType_t r2 = xTaskCreatePinnedToCore(
        TaskDisplay,
        "TaskDisplay",
        8192,
        NULL,
        4,
        NULL,
        0 // Core 0
    );
    Serial.printf("[System] TaskDisplay created: %s\n", (r2 == pdPASS) ? "OK" : "FAIL");

    Serial.println("[System] System Ready! CH9141 car-link + BLE debug active.");
}

void loop() {
    vTaskDelay(pdMS_TO_TICKS(100));
}
