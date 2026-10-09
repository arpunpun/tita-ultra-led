#pragma once
#include <lvgl.h>
#include "TeslaSerial.h"
// ★ §86④（2026-10-09 取證修復，重要）：本頭檔**用** `#if HUD_DEBUG_UI`／`#if HUD_DRAW_STATS`
//   去閂調試欄位嘅宣告，但一直冇 include 定義呢啲旗標嘅 HudFeatures.h。
//   C/C++ 對「未定義巨集」喺 `#if` 之下靜靜當 0 ⇒ 任何只 include 本檔嘅 TU（= **main.cpp**）
//   睇到嘅 HUD_DEBUG_UI 永远係 0：
//     · `[UI]` 行嘅 `lag=/c=/f=/p=/q=/w=` 後綴自 §75k 起從未編譯入映像（實測抓行證實：
//       行尾只有 `fev=`，而 `fev=` 係故意放喺 `#if` 之外嗰段 ⇒ 兩者一齊出先搵到根因）；
//     · flush 尾區嗰兩行 `naviui_speed_lag_pixel_75i()` 同樣唔喺度 ⇒ `q` 就算印出嚟都係死數。
//   即係話：過去幾輪「debug 欄位冇出現」全部係**量測面自己壞咗**，唔係「量到冇延遲」。
//   HudFeatures.h 檔頭本来就用一段字寫明呢個陷阱（「一條忘記帶 -D 嘅新 env 就會令成輪
//   測試假綠／全紅」），而呢次唔係漏 `-D`，係漏 `#include` ⇒ 補返，並且由頭檔自己負責。
#include "HudFeatures.h"

// ==============================================================================
// 轉向指示燈局部髒矩形常數規格 (72x280 局部繪圖盒，消除 442x442 全屏重繪撕裂)
// ★ §89（2026-10-09 取證修復）：半徑語義由頭**一直計錯**，呢度先寫死正確定義。
//   `.pio/.../lvgl/src/draw/sw/lv_draw_sw_arc.c:85–95`：
//       area_out = center ± radius            ← radius 係**墨跡外緣**
//       area_in  = area_out 四邊各縮 dsc->width ← 筆畫係 [radius−width, radius]
//   即 LVGL 8 嘅 `radius` 參數**唔係**筆畫中心線，舊註「224+19/2=233.5」同 §84b
//   「226+19/2=235.5 削至 233」全部用咿個錯模型，所以：
//       TURN_ARC_RADIUS 226 ⇒ 黑框實際只畫到 r=226 ⇒ 左側 x=233−226=**7px 空白**
//       （右鏡像同理），而 §63 已經把盒推到 L 0..71／R 394..465 ⇒ 盒邊界根本唔係
//         元兇（`make_clean_box` 已 `pad_all 0`，且 LVGL clip 用**物件座標**而唔係
//         content 區 ⇒ padding／margin 對呢條弧零影響）。用家三次回報「未貼邊」
//         （§63②／§84b／§89）全部源自同一個語義錯誤，唔係盒唔夠大。
//   修法：外緣直接 = 屏幕半徑 233 ⇒ x1=233−233=0、x2=233+233−1=465（LVGL 嘅 −1
//   係因為中心列已屬左／下），左右恰好各佔最外一列，盒尺寸／髒矩形面積完全唔變。
#define TURN_BOX_W           72
#define TURN_BOX_H           280
#define TURN_BOX_Y           93
#define TURN_BOX_L_X         0
#define TURN_BOX_R_X         394
#define TURN_ARC_RADIUS      233  // §89 貼邊：外緣=屏半徑 233（黑框 band 214..233）
#define TURN_ARC_CENTER_X    233
#define TURN_ARC_CENTER_Y    233
#define TURN_ARC_BG_WIDTH    19
#define TURN_ARC_FG_WIDTH    13
#define TURN_ARC_FG_RADIUS   233  // §89 貼邊：綠芯同外緣 233（band 220..233）

// ============================================================================
// §51 全屏失效來源計數（取證用；成本＝每次觸發一次自增，無分支無 I/O）
// ----------------------------------------------------------------------------
// 為什麼需要：`[FLUSH_STAT]` 只能告訴我們「這一秒推了幾次全螢幕」，答不了
//   「是誰讓整屏變髒」。§47 已把已知的逐幀寫入全部改成先讀回才寫，剩下的
//   全屏失效必須**先歸因再優化**（§48/§49 兩度教訓：未取證就先改，改錯方向）。
// 計數點＝「會讓 466x466 物件整體失效」的那幾條路徑，呼叫端自己 +1：
//   BG    : s_bg_layer 的底色／漸變套用（§47 已有 200 ms 節流）
//   SHOW  : navi_show() 真的清掉 HIDDEN、且該物件本身是滿屏尺寸
//   FLASH : R 檔邊框急閃翻色（466x466 物件）
//   ARCOPA: 指示弧 arc_opa 變更（門弧／AP／BSM 皆 466x466）
// 由 main.cpp 的 [FLUSH_STAT] 每秒印出並清零（src=bgN,showN,flashN,arcN）。
// ============================================================================
enum NaviFullInvSrc {
    NAVI_FULLINV_BG = 0,
    NAVI_FULLINV_SHOW,
    NAVI_FULLINV_FLASH,
    NAVI_FULLINV_ARCOPA,
    NAVI_FULLINV_N
};
extern uint32_t g_navi_fullinv[NAVI_FULLINV_N];

// ============================================================================
// §52 逐物件「渲染畫素」分析器（只在量測 env 編譯：-DHUD_DRAW_STATS=1）
// ---------------------------------------------------------------------------
// 為什麼需要：§4C 說「渲染佔 74%」、§51 說「全屏失效已歸因完」，但兩者都答不了
//   「**那 74% 是哪些物件畫出來的**」。LVGL 每刷新一次髒矩形，就會把**所有相交物件**
//   依 z 序重畫一遍（裁剪到髒矩形）——所以真正要減的是「物件數 × 相交面積」，
//   而這個只能逐物件量。
// 做法：給每個頂層物件掛 `LV_EVENT_DRAW_MAIN`（`lv_refr.c:148` 送這個事件時
//   param 直接就是 `lv_draw_ctx_t*`），在回呼裡累加 `clip_area` 的面積。
//   ⇒ 印出來的就是「這個物件這一秒被真的畫了多少畫素」，與 §4C 的 px_sum 同源可對照。
// 代價：只在量測 env 存在；交付版 `#if` 關掉後不進映像。
// ============================================================================
#if HUD_DRAW_STATS
void naviui_attach_draw_stats();                 // 於 NaviUI::init() 之後呼叫一次
void naviui_draw_stats_tick(uint32_t now_ms);    // TaskDisplay 每幀呼叫（內部每秒印一行）
#endif

// ============================================================================
// §75i 車速顯示延遲計數器（需求②量測面，只在 HUD_DEBUG_UI=1 存在）
// ----------------------------------------------------------------------------
// `[UI]` 行印嘅 `speed=` 係**原始資料**，睇唔到畫面實際跳去幾個數 ⇒ 「慢半秒」呢類
// 回報過去只能靠肉眼。呢兩支函式把「目標變咗 → 顯示追返齊」量成 ms，由 `[UI]` 行帶出，
// 主機端（tests/hw_speed_lag.py）先至做到 15 km/h 上下嘅對照。出廠版不進映像。
// ============================================================================
#if HUD_DEBUG_UI
void naviui_speed_lag_sample_75i(int target, int shown, uint32_t now_ms, uint32_t data_ms);
void naviui_speed_lag_tick_75i(uint32_t now_ms);       // NaviUI::update() 開頭呼叫（量幀距）
// §75k：`lag`／`p` 都推算唔到「幾時真係上屏」⇒ 直接量 `q`（抵達→推完上屏）。
//   mark 喺數字 label 寫入時-call；pixel 喺 flush 尾區完成時-call。
void naviui_speed_lag_mark_75i(uint32_t arrival_ms);
void naviui_speed_lag_pixel_75i(uint32_t now_ms);
void naviui_speed_lag_read_75i(uint32_t now_ms, uint32_t* max_ms, uint32_t* avg_ms,
                               uint16_t* n, uint16_t* trail, uint32_t* open_ms,
                               uint32_t* cad_ms, uint32_t* fsd_opa, uint32_t* tick_ms,
                               uint32_t* pix_ms, uint16_t* pix_n);
// §86③ 光毯繪製成本直測：`fsd_carpet_draw_cb` 逐組累加，main.cpp 2 s 窗口讀出＋清零。
//   add 只喺 NaviUI.cpp 內部用，read 俾 main.cpp 印 `[FSD86]`。
//   §88 加多一組 `arr_ms`＝尾部方向箭嘴（4 條 line）——箭嘴係產品功能，成本要同
//   「削邊線／削段數」條數分開計，先至答得到「加咗箭嘴會唔會更卡」。
void naviui_fsd_draw_read_86(uint32_t* cb_n, uint32_t* quad_ms, uint32_t* edge_ms,
                             uint32_t* ctr_ms, uint32_t* rul_ms, uint32_t* arr_ms,
                             uint32_t* clip_kpx);
#endif
class NaviUI {
public:
    void init();
    void update(const TeslaCarStatus& car);
};

extern NaviUI g_NaviUI;

// ============================================================================
// §67c 撕裂「移動縫」光學探針（由 `~SEAM` 指令啟動，實作喺 src/main.cpp）
// ----------------------------------------------------------------------------
// 為什麼需要：`full_refresh=1` 已經把「軟件套接」結構性消除（枱架計數器可判），
//   但「一筆全屏推送（實測 95–102 ms）喺寫 GRAM 途中俾面板掃描 cross 過」呢種
//   縫**軟件判唔到**（本板無 TE 指令／無 TE 腳位／QSPI 無讀原語，見報告 §6）。
//   只剩光學一條路；而行車 UI 大半係靜態黑底，真係有縫都可能睇唔漏 ⇒ 判詞
//   敏感度不足。探針把測試變成「一条高對比亮線由上掃落」：正常應該見到**一條**；
//   只要寫入途中有掃描，亮線會**斷成兩條**（新舊兩份畫面各一條），冇可能睇唔到。
// 為什麼用掃描線而唔用全屏黑白交替：後者雖然最敏感，但 6–10 Hz 全螢幕閃爍有
//   光敏感癲癇風險，違反本專案「安全紅線優先」；掃描線係靜態亮度、無閃爍。
// 為什麼佢測到嘅就係目標路徑：`full_refresh=1` 之下任何失效都升格成整屏推送
//   ⇒ 探針每幀都行緊「一筆 217,156 畫素」呢條路，同實車畫面同一條路徑。
// 安全：只有 P 檔且車速 0 時允許；一旦非 P／有車速即**即時自動退出**；到時
//   自動收工（預設 20 s，最長 60 s）。
// @param dur_ms 0 = 用預設時長；1..60000 會被鉗位。
// @return true = 探針已啟動（畫面會見到由上掃落嘅白色亮線）。
bool hudSeamProbeStart(uint32_t dur_ms);
void hudSeamProbeStop(const char* why);   // 冪等：未啟動時啥都不做
bool hudSeamProbeActive();

