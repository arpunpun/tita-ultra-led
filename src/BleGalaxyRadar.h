// ============================================================================
//  BleGalaxyRadar.h — P 檔背景「藍牙星系粒子流＋脈衝衝擊波」（編譯期閘：HUD_BLEGALAXY）
//  ----------------------------------------------------------------------------
//  定位：車輛＝圓心 (233,233) 嘅引力中心。每條被掃到嘅 BLE 廣播化為一顆軌道粒子：
//    RSSI→軌道半徑（越近越靠圓心、越轉越快，開普勒式）、廠商公司 ID→品牌霓虹＋彗星
//    拖尾（§185 每個品牌 3 條同系色、陌生星塵 4 條暗色系，由 MAC hash 固定揀一條）；
//    陌生設備→暗灰藍星塵。⚠ **§181 用家「P 檔掃描的紅色發射框取消」**：原本「每
//    5 秒自動爆一次血紅脈衝環（R=60→225，掃過嘅粒子激發閃白）」嘅**自動排程已停**——
//    波前推到 r≈225 時正好貼住圓幕邊，喺實車上就係用戶眼入面嗰個「紅色框」。環本體、
//    self-erase 憑證同激發路徑全部保留，但只由 `~BLE=burst` 手動觸發（枱架劇本入口）。
//
//  ⚠ 射頻邊界（呢條係**功能紅線**，唔係作風問題）：本模組**只讀**射頻（被動观察），
//    絕唔發任何偽造配對／Continuity 廣播包。向隔籬陌路人嘅手機派配對彈窗屬對第三方
//    設備嘅無差別騷擾，本倉唔做。⇒ 原規格書 §3「BLE Spam 脈衝衝擊波」嘅**射頻半段已
//    整條移除**，只交視覺半段（§181 起視覺半段亦唔自動，只喺 `~BLE=burst` 落令時爆）。
//
//  ⚠ 射頻擁有權（§25 四條根因教訓，呢度係結構性約束而唔係偏好）：
//    NimBLEScan 係**單例**、只有一個 callback 槽。本模組**唔另開第三條掃描路**——
//    觀察窗由 TeslaSerial::requestObservedScanWindow() 用**車況鏈自己嗰份 callback**
//    起（同 interval/window 參數），所以窗入面每條 result 照樣餵車況鏈匹配、
//    照樣餵燈帶順風車（LedLink）、照樣計 scanCount／scanHit ⇒ 冇人可以餓死。
//    未被動觀察時，粒子純食「搭車況鏈掃描順風車」（同 §25 燈帶同一個模式）。
//
//  ⚠ 渲染路徑：照 CyberStarfield（§146／§147）實證口徑——唔行 LVGL 物件路
//    （每粒一物件＝撐爆物件樹；一粒全屏物件＋DRAW_MAIN＝每幀 invalidate 全屏 ⇒
//    本板實測 ~116 ms/幀）。改做**複寫路徑**：flush 掛鉤 composite() 搭順風車＋
//    閒置幀 present() 用同一對 fb()/push_rect() 自主補推（§106g：X 恆 0..465 全寬，
//    只准 Y 收窄）。
//
//  ⚠ 前景安全雙閘（兩條都要守，誰先誰後都有意義）：
//    ① 禁區：r² < BG_R_IN² 唔寫（中央留俾 P 檔大字＋品牌統計）；r² > BG_R_OUT² 唔寫；
//    ② 黑像素先寫：目標非 0x0000 ⇒ 跳過。AMOLED 背景恆黑 ⇒ 呢條先係「粒子永遠喺最底」
//       嘅真正載體（讀取＋條件寫入，唔係 alpha RMW，鐵律：冇混合）。
//    ⚠ P 檔充電 hero（uni_80；§173 起成個 repo 已冇渲染層食 uni_105）墨跡構造上會伸出 60 px
//      ⇒ 真正保住前景嘅係閘 ②，
//      唔係禁區半徑；上板若見到粒子壓字，只准郁 BG_R_IN 一粒（向 105 靠攏，同星場對齊），
//      唔准加第二條遮罩。
//    ⚠ **閘 ② 有硬前置**：P 檔背景車圖 `lv_bg_neon_car` 必須用
//      `tools/png_to_lvgl565.py … --black-point 8` 重焗（實測舊 asset 環境漸層底係
//      G=4/255＝`0x0020`，非 0x0000 ⇒ 143,516 粒環帶像素有 96,906 粒（67.5%）被佢
//      蓋死，雷達喺 P 檔就係「完全冇顯示」）。重焗後餘 40.6% 係車身實際筆畫＝**應該**
//      蓋住。改圖只准改 assets/ 再重跑腳本，唔准手改 generated .c。
//      ⚠ 2026-10-19 更新（用家「P 檔刪除中間車的圖片」）：車身圖物件已從 NaviUI
//      刪除 ⇒ P 檔背景構造上恆 0x0000，呢條重焗前置再冇嘢可守；環帶入面先前被
//      車身筆畫蓋住嘅 40.6% 而家全部變返可寫。**唔准**因為「背景黑晒」而調閘 ②
//      或禁區半徑——佢哋仍然係「粒子永遠喺最底」嘅載體（充電 hero 字伸出 60 px）。
//
//  ⚠ §153 self-erase（照 §152 星場嗰套，唔另發第二套規則）：fb／陰影面板係**持久鏡像**，
//    LVGL 只重繪髒區 ⇒ 舊星像素冇人清，而閘 ② 又令新星畫唔過舊星頭上 ⇒ 條碼堆積。
//    每粒記低「上幀打算畫嘅幾何」，繪製前擦回 0x0000（條件 `*px == 上幀呢度嘅色`），
//    推送帶＝「待擦 ∪ 待畫」聯集；上幀痕跡未成條結清 ⇒ 呢幀唔准畫新像素（收斂紅線）。
//    §157：拖尾改弧長解析生成之後，「意圖」收做**一對 (θ, r)**（唔再係 th[]/tr[] 兩條
//    歷史陣）——繪製路徑同聯集路徑食同一個 bg_node_pixels()、同一份輸入 ⇒ 換幾何算法
//    唔使換簿記，構造上唔會出現「畫嘅同擦嘅唔係同一堆像素」呢種 leak。
//
//  ⚠ 定點紀律（鐵律）：全程 int32／Q8.8／Q16 角，池係 DRAM 靜態零 malloc；
//    逐幀迴圈冇 float／sin／cos／sqrt／浮點除法；三角用 256 點 int8 表；距離判定一律
//    平方比較；16 色系 × 6 級 RGB565 實色表（品牌 3 條、陌生 4 條）全部編譯期焗死，
//    唔准運行期砌。
//
//  ⚠ 未收口（上板先至答得到，唔准當已證）：
//    · 推送成本：36 粒分佈滿環帶 ⇒ 聯集行數可能 ~300+，照 §131 模型單次 present
//      ≈ 20 ms；開閘前必須先量 [FRAMESTAT] render p50／[FLUSH_STAT]，落刀次序
//      BG_PUSH_MIN_MS 降頻 → BG_MAX_NODES 減粒 → BG_TRAIL_N 減尾，唔准目測拍板。
//      §157 起 [BG] 行自附三欄成本賬 `plots=`（本幀寫入嘗試，含擦除）`rows=`（最近一次
//      補推帶行數）`push=`（累計補推筆數）⇒ 新舊口徑 A/B 有數可対，唔使再靠目測。
//      ⚠ §157 兩條幾何升級嘅**預期**落筆增量（未上板量之前唔准聲稱「冇代價」）：
//        拖尾 5 格由「常叠喺頭上」變「實際 5 粒唔同像素」⇒ 每粒 +0..+3 粒；
//        脈衝環 3 圈由 768 次嘗試升為 ≈5.66·r·3（r=225 ⇒ ≈3720 次）＝**每次脈衝
//        ~5 倍柵格量**，但只喺 burst 嗰 ~0.46 s 內，且帶早已接近全高（瓶頸照 §155
//        口徑係推送行數 466 行 ≈28 ms，唔係柵格）。
//    · 池大小：§157 實量 BleStarNode = 48 B × 36 ⇒ 1.7 KB DRAM（舊 104 B × 36 ⇒ 3.7 KB；
//      舊註「≈72 B」係估低咗，本批用 host sizeof 量實）。拖尾歷史陣整套撤走
//      −2016 B，1024 點 Q14 弦表 +1792 B ⇒ 成檔淨 **−224 B**。上板照舊睺 [MEM] max_used。
//    · 隨機地址（RPA）輪替嘅 iPhone 會換 MAC ⇒ 換 hash ⇒ 換槽：視覺表現係「舊粒淡出、
//      新粒淡入」。呢個係**訊號本質**唔係 bug，但密度同穩定度要枱架先量到。
// ============================================================================
#ifndef BLE_GALAXY_RADAR_H
#define BLE_GALAXY_RADAR_H

#include <stdint.h>
#include "HudFeatures.h"

#if HUD_BLEGALAXY

// ---- 面板／幾何（466×466 圓幕，0..465 制，同 main.cpp SCREEN_WIDTH 口徑）----
#define BG_SCREEN        466
#define BG_C             233
#define BG_R_IN          60                      // 中央禁區（規格書值；見檔頭 ⚠）
#define BG_R_OUT         226                     // 像素硬邊（粒子數據上限 222，脈衝 225）
#define BG_R_IN2         (BG_R_IN  * BG_R_IN)    // 距離判定一律平方比較（唔准 sqrt）
#define BG_R_OUT2        (BG_R_OUT * BG_R_OUT)
#define BG_R_DATA_MIN    65                      // §157（舊 60）：中點圓／弧長 snap 嘅徑向誤差 ≤0.5 px ⇒ 落喺 r=60 會俾閘 ①（r²<3600）成片彈走（host 實量：r=60 脈衝環 344 粒彈 120、拖尾 6 粒彈 5）。留 5 px 餘裕 ⇒ 環帶內幾何全部構造上收得到
#define BG_R_DATA_MAX    222                     // 距硬邊 226 有 4 px 餘裕（實量彈走 0）
#define BG_R_BURST_END   225

// ---- 粒子池（鐵律：編譯期常數、DRAM 靜態、零 malloc）----
#define BG_MAX_NODES     36
#define BG_TRAIL_N       6                       // 拖尾取樣上限（品牌決定實際長度）
// §157 弧長拖尾（取代舊 BG_TRAIL_TICK_MS 40 ms 時間取樣）：拖尾唔再記歷史，
//   每格直接由「當前 (θ, r) 倒退固定弧長」反算角度 ⇒ 內外圈像素密度一律：
//     dθ = BG_TRAIL_ARC_PX · k · BG_TH_PER_PX_Q0 / r   （全整數，冇三角函數）
//   舊口徑實測（同 r 範圍、同 8 桶）：內圈 r=70 尾距 3.52 px＝虛線、外圈 r=212 尾距
//   2.01 px＋int8 snap＝5 尾全叠喺 3 px 亮核頭上＝睇落單粒。呢两条就係「觀感單調」
//   嘅真根因，同色表／半徑參數無關。
#define BG_TRAIL_ARC_PX  3                       // §157 每格弧長。host 全帶掃描（r 65..222 × 1024 相位，16 萬組）：3 px ⇒ 相鄰尾粒重合 0.00%、步距 1.41..3 px；2 px ⇒ 0.09% 會塌返同一格（1024 點表角度格距 1.36 px @r=222 唔撑得住 2 px 步进）
#define BG_TH_PER_PX_Q0  10430u                  // = 65536/(2π)：Q16 角每弧度；Δθ_unit = px·10430/r

// ---- RSSI → 軌道半徑（規格書 §2：鉗 [-95,-35]，Q4 定點 EMA α=1/4）----
#define BG_RSSI_FLOOR    (-95)
#define BG_RSSI_CEIL     (-35)
#define BG_RSSI_Q4(v)    ((v) * 16)
#define BG_RSSI_ZERO_Q4  (35 * 16)                   // |CEIL| 嘅 Q4：nrm = −rssi_q4 − 560
#define BG_RSSI_SPAN_Q4  (60 * 16)                   // (-35)−(-95) = 60 dB，Q4 ⇒ 960
#define BG_R_SPAN_Q8     ((BG_R_DATA_MAX - BG_R_DATA_MIN) * 256)   // 162*256 = 41472
#define BG_R_TAU_MS      220u                    // 顯示半徑逼近時間常数（手機靠近=>螺旋收縮）

// ---- §168 亮核尺寸：距離三帶（近場／中距／外圍）＋呼吸＋雷達掃描扇 ----
//   用家 2026-10-19 參考圖拍板：粒子要**圓粒實色＋一圈光暈**，尺寸按訊號強弱分三帶，
//   同埋要有「雷達掃描」效果（前緣亮、背後漸暗嘅回轉扇形）。
//   分帶判據食**顯示半徑**，唔食 rssi_q4 本身：r 同 RSSI 係單調一一映射
//   （bg_step_node：r = 65 + (−rssi−35)·157/60 ⇒ 118 px ⇔ −55 dBm、170 px ⇔ −75 dBm），
//   而渲染路徑一讀射頻核寫嘅欄位就做咗第二份真相（§25⑦ 分岔形態）⇒ 只准食 r。
//     r ≤ 118 px（rssi ≥ −55 dBm）＝近場   → 半徑 7 px（實粒 ~151 px ＋ 光 50 px）
//     r ≤ 170 px（rssi ≥ −75 dBm）＝中距   → 半徑 4 px（實粒 ~53 px ＋ 光暈 30 px）
//     其餘                          ＝外圍   → 半徑 2 px（實粒 ~13 px ＋ 光暈 19 px）
//   ⚠ 檔位口徑演进（全部枱架實測，唔准目測拍板）：
//     第一版「層數 3/2/1」steady plots 424 vs 基線 439 ＝**冇變大**（外圍帶 1 px 把舊
//     5 px 十字削走，而枱架 ambient 全部弱訊號）；第二版「層數 4/3/2」596（+36%）；
//     參考圖要嘅係**圓粒**，故呢版改成直接給半徑，外圍帶 2 px 半徑＝5 px 直徑起步。
#define BG_TIER_NEAR_R   118                     // 近場／中距 分界（px）
#define BG_TIER_MID_R    170                     // 中距／外圍 分界（px）
#define BG_RAD_NEAR      7                       // 近場基礎半徑（px）
#define BG_RAD_MID       4
#define BG_RAD_FAR       2
#define BG_RAD_MIN       2                       // 硬下限：用家判詞「要睇到大粒」⇒ 唔准退回 1 px 微光
//   呼吸：正弦三段量化（Q14 鉗 ±16384/3 ⇒ ≈39% 大一格／22% 原狀／39% 細一格）。
//   相位＝幀時基鋸齒 ＋ 節點 id 哈希 ⇒ 成屏唔會同步閃（同步＝當眼係「盞燈」唔係「呼吸」）。
#define BG_BREATH_PERIOD_MS 1600u
#define BG_BREATH_Q14      5461u                 // = 16384/3：sin 過呢條線先升／降一格

// ---- §168 雷達掃描扇（純視覺，只在 P 檔跑；同脈衝環一樣食 self-erase 簿記）----
//   前緣一條最亮徑向線 ＋ 背後 BG_SWEEP_LEVELS 級漸暗輻條（每條隔 BG_SWEEP_STEP_R px）。
//   用輻條唔用實心扇：實心扇 32°×(226²−60²) ≈ 13,300 px／幀（×2 含結清）＝拿光柵賬換
//   「睇落係扇」；輻條徑向隔 3 px、角向隔 2.5° ⇒ 外沿空隙 9 px／內沿 2 px，肉眼在暗色
//   下讀做半透扇形，成本 ~700 px／幀。
#define BG_SWEEP_PERIOD_MS 4200u                 // 一轉（順時針，同軌道同向）
#define BG_SWEEP_ARC_DEG   32                    // 拖尾扇張角
#define BG_SWEEP_LEVELS    13                    // 輻條根數（張角/根數＝2.46°）；級 0 係前緣
#define BG_SWEEP_STEP_TH   (65536u * BG_SWEEP_ARC_DEG / 360u / BG_SWEEP_LEVELS)   // 每級角距（Q16）＝457
#define BG_SWEEP_STEP_R    3                     // 每條輻徑向取樣間距（px）
#define BG_SWEEP_BLIP_TH   730u                  // ≈4°（65536/360×4）：前緣掃過呢個角窗 ⇒ 粒子 blip 一下（同脈衝激發共用 260 ms _hold）
#define BG_TIER_DASH_MASK  3                     // 分帶環虛線 duty＝1/(mask+1)（`& 3`＝每 4 px 一點）；判據只食座標 ⇒ 繪製／結清同口徑

// ---- 開普勒式角速度：8 個軌道桶，T ∝ R^1.5（最內圈 5.0 s，最外 26.3 s）----
#define BG_OMEGA_BUCKETS 8
#define BG_OMEGA_DIV     1000u                   // dθ = ω·dt_ms / 1000（ω 單位＝θ 單位/秒）
#define BG_TH_FULL       65536u                  // uint16 自然回繞＝一整圈（順時針＝递增）

// ---- 生命週期（規格書 §2 TTL）----
#define BG_TTL_MS        6000u                   // 超過 6 s 冇再掃到 ⇒ 回收
#define BG_LEVELS        6                       // 淡入/淡出級數（= LUT 長度，冇混合）
#define BG_FADE_STEP_PER_S 6                     // 6 級/秒 ⇒ 入場 1 s、退場 1 s
#define BG_TTL_FADE_PER_S  12                    // 過 TTL 之後退得Fast啲（0.5 s 收皮）

// ---- 脈衝衝擊波（純視覺；**§181 起唔自動**，唯一入口＝`~BLE=burst`）----
//   ⚠ `BG_BURST_PERIOD_MS` 由今 C 側冇消費者，照留唔准删：`tools/inject_scenarios.py`
//   現讀呢粒常數砌 `radar_demo` 預期值（「工具刮 src 符號」條規，同 §115 素材留倉口徑）。
#define BG_BURST_PERIOD_MS 5000u
#define BG_BURST_SPEED_PX_S 360u                 // =「每幀 +6 px」@60 fps 嘅幀率無關寫法
#define BG_BURST_EXCITE_PX  8                    // |r_粒子 − r_波前| ≤ 8 px ⇒ 激發
#define BG_EXCITE_HOLD_MS   260u

// ---- 射頻觀察窗（規格書答案：TITA HUD 板自己嗰粒 NimBLE；只在射頻真閒置時起）----
//   ⚠ 窗長要係 1000 ms 嘅整數倍：requestObservedScanWindow 以「秒」做單位上單例，
//     1200 ms 會俾 ceiling 成 2 s ⇒ 佔射頻倍一倍（連住車時 25% duty）。
#define BG_WINDOW_MS       1000u
#define BG_WINDOW_PERIOD_MS 8000u

// ---- 推送節流（唔准拖累前景；量完先可以收緊）----
#define BG_PUSH_MIN_MS     33u

// ---- 品牌（分類判據只准有一份：BleGalaxyRadar.cpp::bgClassify）----
enum BleGalaxyBrand : uint8_t {
    BRAND_APPLE = 0,      // 公司 ID 0x004C（+ 0x10/0x0C 活躍子類型）
    BRAND_XIAOMI,         // 0x038F 或服務 0xFE95
    BRAND_GOOGLE,         // 0x00E0 或服務 0xFE2C / 0xFEF3
    BRAND_OTHER_PHONE,    // 0x0075 Samsung / 0x027D Huawei
    BRAND_UNKNOWN,        // 其他一切 ⇒ 暗灰藍星塵
    BRAND_COUNT           // = 5
};

// 一條廣播嘅**純資料**快照（由呼叫端喺 NimBLE 對象還活著嗰一刻打包）。
// ⚠ 判「係咪自己人」用**現有嗰兩條判據**嘅結果（isHit／advertisesLedService），
//   本模組唔再抄一份名稱比對——分岔就係 §25⑦ 講嗰類缺陷。
struct BleGalaxyAdv {
    uint8_t  mac_b[6];         // 位址原Byte（FNV-1a 輸入；唔靠字串大小寫）
    int16_t  rssi;             // dBm
    uint16_t company_id;       // Manufacturer Specific Data 頭 2 Bytes（Little-Endian）
    uint8_t  has_company;      // 0 ⇒ 無厂商數據（company_id 不可信）
    uint8_t  apple_subtype;    // 廠商數據第 3 Byte（僅 has_company 時有意義）
    uint8_t  svc_miot;         // 0xFE95 (Xiaomi MiOT)
    uint8_t  svc_fastpair;     // 0xFE2C (Google Fast Pair)
    uint8_t  svc_nearby;       // 0xFEF3 (Google Nearby)
    uint8_t  own_car_link;     // 命中車況鏈判據（TITA 發射器／已知 MAC）⇒ 唔入星系
    uint8_t  own_led;          // 命中燈帶服務判據 ⇒ 唔入星系
};

// 品牌統計（供中央疊字／取證行；只讀，唔係第二份狀態）
struct BleRadarStats {
    uint16_t count[BRAND_COUNT];
    uint16_t alive;            // 池內活跃節點數
    uint32_t ingested;         // 收咗幾多條廣播（餵料水位）
    uint32_t evicted;          // 池滿踢槽次數（密度過高嘅證據）
    uint32_t windows;          // 觀察窗成功起過幾多輪
    uint32_t windowRefused;    // 俾射頻閘擋低咗幾多次（唔係 bug，係讓路）
    uint8_t  burstActive;
    // §157 落筆賬（視覺升級要自證成本，唔准拿「睇落冇慢」當證據）：
    //   plots＝本幀寫入嘗試（含 self-erase 擦除；updateFrame 歸零，跨 composite/present 累積）
    //   rows ＝最近一次自主補推嘅推送帶行數（§155 實測 466 行 ≈28 ms ⇒ 呢個先係大頭）
    //   pushes＝累計自主補推筆數（同 [FRAMESTAT] 幀數對帳，判有冇拖累前景）
    uint16_t plots;
    uint16_t rows;
    uint32_t pushes;
    // §158 歸因欄（只讀上面嗰啲檔案靜態，唔砌第二份狀態）：枱架第一輪實測見
    //   `plots=0` 而 `rows=419`、`push=` 仍以 ~2/s 遞增 ⇒ 舊三欄分唔清「誰 held 住推送
    //   帶」。pend＝本幀待擦痕跡嘅節點數；pb＝脈衝環有冇未結清痕跡；prows＝累計推送行
    //   （對時間軸微分就係 §131 嗰條 0.06 ms/行 嘅推送賬，同 [FRAMESTAT] period 對帳）。
    uint16_t pend;
    uint8_t  pb;
    uint32_t prows;
};

class NimBLEAdvertisedDevice;   // 前向宣告：只有 TeslaSerial 會見到呢個類型

class BleGalaxyRadar {
public:
    // 同 §106 環直寫／CyberStarfield 完全同形：复用 hudRingFb／hudRingPushRect，
    //   唔另開第二條推送路。
    struct Port {
        uint16_t* (*fb)(void);
        void (*push_rect)(int x0, int y0, int x1, int y1);
    };

    static void init();
    static void attach(const Port* p);

    // —— Core 0（NimBLE host task）入口：唯一寫池嘅射頻路徑 ——
    // 由 TeslaSerial 嗰份 scan callback 轉交（順風車＋觀察窗兩條路都食呢度）。
    static void noteAdvertised(const BleGalaxyAdv& adv);

    // 呼叫端喺 NimBLE 對象活著嗰一刻打包（含廠商數據逐Byte＋三條服務判定），再入池。
    // ⚠ 型別只喺 .cpp 先 include NimBLE，本檔只露前向宣告 ⇒ 視覺代碼同協議棧解耦。
    // ⚠ own_car_link／own_led 一定食**呼叫端已算過**嘅判據（本模組冇第三份名稱比對）。
    static void fillAndNote(NimBLEAdvertisedDevice* dev,
                            uint8_t own_car_link, uint8_t own_led);

    // —— Core 1（渲染任務）：每幀一次，只推幾何，唔碰 framebuffer ——
    //   §170 `charging`＝「而家係咪充電版面」（呼叫端嘅語意，本檔唔猜總線）：非零 ⇒
    //     want-on 落 0，雷達用既成 level→0 淡出＋self-erase 收場（用家 2026-10-19 拍板
    //     「入電即讓路」，因充電版面有自己嘅向心能量場）。
    //   ⚠ 讓嘅係**畫面**，唔係射頻：充電（仍喺 P 檔）期間 radioTick 照舊起觀察窗 ⇒ 拔槍
    //     即刻有資料，唔使由零重新掃。§173 只收「**離開 P 檔**嗰一刻嘅窗尾」，兩條唔同賬：
    //     充電讓路＝檔位冇郁 ⇒ 射頻照行；掇檔＝要即刻食返車況鏈事件幀 ⇒ 窗尾先行退。
    static void updateFrame(uint8_t gear, uint32_t now_ms, int charging);

    // —— 射頻窗：必須喺 taskReadSerial（同 ledLinkTick 同一支任務）呼叫 ——
    //   ⚠ 唔准喺渲染任務叫：起掃雖然非阻塞，但同車況鏈同一把鎖同一份單例。
    static void radioTick(uint8_t gear, uint32_t now_ms);

    // flush 掛鉤（同 naviui_ring_composite_rows 口徑）：buf 行距恆 466、第 0 行對應
    //   絕對行 y_first，只複寫 [y_first, y_last] 內嘅像素。
    static void composite(uint16_t* buf, int y_first, int y_last);

    // 自主補推（冇其他髒區嘅閒置幀）：本幀 y 聯集鎖成全寬帶；內食 BG_PUSH_MIN_MS。
    static bool present(uint32_t now_ms);

    // —— 枱架／取證 ——
    static void requestBurst() { s_burst_request = 1; }   // ~BLE=burst
    static void stats(BleRadarStats* out);
    static bool isActive();
    static int  activeNodes();
    static int  burstRadiusPx();                      // 0＝脈衝唔喺度（取證行用）
    static void setWindowEnabled(bool on);                // ~BLE=win=0 ⇒ 純順風車 A/B
    static bool windowEnabled();

private:
    static volatile uint8_t s_burst_request;
};

// 取證／控制面（`~BLE` 嗰條鏈，由 TeslaSerial 轉交；同 ~LED 同一個口徑）：
//   ~BLE          ⇒ 一行 dump（各品牌計數＋餵料水位＋窗計數）
//   ~BLE=burst    ⇒ 爆一次脈衝（§181 起呢度係**唯一**入口：自動 5 秒節拍已停）
//   ~BLE=win=0|1  ⇒ A/B 射頻觀察窗（0＝純順風車，枱架對比「密度 vs 讓路」）
void bleGalaxyDebugCommand(const char* arg);

#endif  // HUD_BLEGALAXY
#endif  // BLE_GALAXY_RADAR_H
