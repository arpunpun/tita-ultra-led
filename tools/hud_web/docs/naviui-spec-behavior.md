# NaviUI 動態/行為規格（由固件源碼抽取，逐條引用原文）

來源：`src/NaviUI.cpp`（4759 行）、`src/NaviUI.h`、`src/NaviRoll.h/.cpp`、`src/main.cpp`、`src/TeslaSerial.h`、`src/HudFeatures.h`。
行號以抽取當時嘅檔案為準。所有數值／色值／字串均逐字出自源碼；未搵到或已停用嘅行為會明寫「源碼冇 / 已停用」。

## 0. 全域前提（必讀）

- **LVGL 弧角度語義**（NaviUI.h L41-48 註明，引用 lvgl `lv_draw_arc.c`）：
  `x_offset = sin(angle + 90) · r = cos(angle) · r`、`y_offset = sin(angle) · r`（螢幕 y 向下）。
  ⇒ **0° = 3 點鐘、90° = 6 點鐘、180° = 9 點鐘、270° = 12 點鐘**；角度遞增 = 順時針。
- **半徑語義**：`r = min(w,h)/2 − pad`；筆畫帶 = `[r−width, r]`。466×466 物件 ⇒ r=233。
- **寫入紅線（write-only-on-change）**：所有 label 文字／顏色／幾何／弧色／arc_opa 都係先讀回實際值、比較、唔同先寫（`navi_show` L30-62、`navi_label_set_text`、`navi_set_text_font/color/arc_color`、`navi_align/navi_set_pos` L64-135）。
  `full_refresh=1` 之下任何「真改動」＝整屏 466×466（434KB）推送 ⇒ 規格入面每個「節流/最短間隔/變更先寫」都係源碼明文。
- **顯示層 z-order**（由底到頂）：`s_bg_layer` → `s_bg_car_img` → `s_aeb_layer` → `s_pedal_layer` → `s_traffic_light_circle` → `s_ap_warning_box` → `s_rim_layer`（r_border_flash, light_arc, brake_ring, brake_light_arc, arc_ap, bsm arcs/bands, turn boxes）→ `s_drive_layer`（speed_box, fsd_carpet, loading/charging/reverse 盒）→ TPMS 膠囊 → limit/temp labels → 門弧 → `lv_layer_top`（gear_box, heading_box, sentry_flash）。
- **功能旗標**（HudFeatures.h）：`HUD_DEBUG_UI` 預設 `1`（L36-38）；`HUD_AUX_BADGES` 預設 `0`（L40-42，「關閉：能耗條＋驅動模式徽章（用家要求刪除）」）⇒ **能耗條同駕駛模式徽章默認唔渲染**。
- **§128 翻相口徑（全域，取代所有牆鐘 modulo 相位）**：屏上每一組明暗交替都食同一個最小保持狀態機 `blink_hold_step(BlinkHold&, active, toggle_ms, now)`（`NaviUI.cpp:751`），**唔准再用 `(now/period)%2` 或 `el%cycle<on` 呢類牆鐘相位推算**。語義：`active` 由 false→true 或 `toggle_ms` 改變 ⇒ 重錨定、`on=true`（第一拍必亮）、`toggle_ms=now`；否則 `now − toggle_ms ≥ toggle_ms` 先翻相並錨喺呢一刻；`active==false` ⇒ `was_active=false`、回 `on=true`（下次入場重錨）。**本檔涉及嘅七個點**：AP 環（§3.13，§127 Exp-B 先行）、R 邊框慢閃（§3.2）、AP 頂帶（§3.14）、AEB（§3.18）、交通燈雙閃（§3.19）、TPMS 低壓（§3.12）、哨兵三下（§3.21）。動機：實測幀距 143–300 ms，牆鐘口徑之下暗拍會整段消失（急警告睇落長亮）、週期 ≈2× 半週期時整拍漏閃。**web sim 單一來源**：`lib/hud/sim/geom.ts` 導出 `BlinkHold`／`newBlinkHold()`／`blinkHoldStep()`，`overlay.ts`／`drive.ts`／`rims.ts` 一律 import，唔准各檔自己複製狀態機。
- **§128／§128b 幀預算閘（`HUD_FRAME_GOVERNOR`，預設 0 ⇒ 出貨 env 行為不變）**：`gov_tick(now, hi_prio_active)` 喺 `NaviUI::update()` 開頭呼叫一次（`NaviUI.cpp:3225`），壓力訊號 = update() 兩次呼叫嘅間距（**`GOV_GAP_MS=120`**；§128b 枱架定標：300 ms 係推測值，實測 `gap=` 70–148 ms ⇒ 從未觸發。120 ms ＝一個全幀 pass 嘅渲染成本 ~116 ms）；`hi_prio_active` = 上一幀口徑「光毯未收（`s_fsd_opa!=0`）或車速大數字 500 ms 內寫過（`s_speed_digit_ms`）」。兩個條件同時成立先降檔，`GOV_CALM_FRAMES=8` 拍唔超閘、或高優先級層收咗 ⇒ 放檔。降檔期間低優先級**幾何**寫入壓到 `GOV_LOWPRIO_MS=200` 網格，放行查詢 `gov_lowprio_due()`；**使用點只有兩個**：功率帶高度（§3.20）＋交通燈 `set_size`（§3.19）。**合約「凍幾何唔凍色」**：色／opa／安全脈動／歸零寫入一概唔經閘；TPMS（§3.12）實裝時明確豁免。default env 之下 `s_gov_slot` 恆 true ⇒ 模擬器唔使鏡像閘門行為（`overlay.ts` 只留註解）。取證欄：`[UI] … gov=<降檔幀數>/<被壓住嘅幾何寫入數> gap=<ms>`（`naviui_gov_stat_128()`，需 `HUD_DEBUG_UI`；§128b 改成**窗口累計**＋印完即清，舊版印 instantaneous 旗標 ⇒ 慢場景一律 `gov=0` 假死）；A/B env＝`[env:esp32-s3-devkitc-1-gov]`（同 mf 只差 `HUD_FRAME_GOVERNOR`）。**§128b 對測結論（2026-10-13 枱架）**：`carpet_sweep_d` `gov=122/0`（有降檔、無低優先級寫入可挡、`px/push` 同 fps 兩邊一致）、`traffic_light` `gov=0/0`（`gap_max=111` 唔跨線）、新增 `carpet_pedal_stress`（光毯每拍重繪＋功率帶行程同時存在）`gov=18/15` 而 `-mf`/`-gov` 推送數 200/199、`t/push` 9.1/9.1 ms ⇒ **目前只證實咗「唔傷」，未證實「有收益」**。

## 1. 更新節奏（main.cpp）

### 1.1 TaskDisplay tick / apply（main.cpp L355-362，L2078-2085）
```c
#define HUD_TICK_DRIVE_MS        16u
#define HUD_APPLY_DRIVE_MS  HUD_TELEM_APPLY_MIN_MS   // 50
#define HUD_TICK_P_IDLE_MS       50u
#define HUD_APPLY_P_IDLE_MS     400u
#define HUD_TICK_P_CHARGE_MS     33u
#define HUD_APPLY_P_CHARGE_MS   150u
#define HUD_TICK_PANEL_OFF_MS   100u
#define HUD_APPLY_PANEL_OFF_MS 1000u
```
- 行車態（非 P）：tick 16 ms、連續值套用最快 50 ms（`HUD_TELEM_APPLY_MIN_MS`，main.cpp L270-271）。
- P 檔充電：tick 33 ms、套用 150 ms。
- P 檔怠速（未充電）：tick 50 ms、套用 400 ms。
- 熄屏：tick 100 ms、套用 1000 ms。

### 1.2 update() 呼叫閘（main.cpp L1696-1698）
```c
if (!farewell_now && targetBrightness != 0) { g_NaviUI.update(car); }
```
⇒ **熄屏同告別畫面（5 秒，`HUD_FAREWELL_MS 5000u` L336）期間 update() 完全停呼**。

### 1.3 平滑動畫例外（main.cpp，anim_must_be_smooth）
充電環動畫、哨兵閃、狀態探針命中時 tick 強制回 16 ms（詳見 main.cpp L1287+）。

### 1.4 [UI] 除錯行（main.cpp L1815-1824，每 2000 ms 一印）
格式逐字：
```
"[UI] gear=%c speed=%d hold=%d soc=%d%% range=%d ap=%d/%d gate=%d park=%d mode=%d linked=%d | flush=%u frames=%u fps=%.1f | bleRx=%u drop=%u"
```
另有 `lag=` / `rg=` / `slg=` 後綴（HUD_DEBUG_UI 探針；`slg=` 屬 §106f 掃描閘，同 §128 無關）。**§128b 末尾兩欄**：`gov=<降檔幀數>/<被壓住嘅幾何寫入數>`（窗口累計，印完即清；預設 env 旗標熄 ⇒ 恆 `0/0`）＋ `gap=<ms>`（本窗口最壞 `NaviUI::update()` 間距，印完即清）；判詞喺 `[env:esp32-s3-devkitc-1-gov]` 條（同 mf 單變數對照）。⚠ 舊版 `gov=%u` 印 instantaneous 旗標，慢幀場景一律讀到 `gov=0`（假死），已經淘汰。

## 2. 充電版面（P 檔）

### 2.1 進場判準（NaviUI.cpp L340-342）
```c
static inline bool charge_view_active(const TeslaCarStatus& car) {
    return car.isChargingNow || (car.chargeStatusCode >= 1u && car.chargeStatusCode <= 5u);
}
```
### 2.2 P 檔主視圖分派（L3945-3947）
```c
static bool s_has_ever_linked = false;
if (car.isLinked || car.batterySoc > 0) s_has_ever_linked = true;
const bool p_main_view = s_has_ever_linked || charge_view_active(car);
```
- `p_main_view == true` → 顯示充電盒 `s_p_charging_box`（L4215）。
- `false` → 顯示 Loading 盒 `s_p_loading_box`（L4222-4223）。

### 2.3 背景車身圖（L3924）
僅 `gear == 'P'` 時顯示 `s_bg_car_img`（443×443 置中 (11,11)，BG_CAR_X/Y = 0）。

### 2.4 時鐘（L4205-4210）
- 條件：充電盒內恆顯示。
- 格式：`snprintf(clk_buf, 8, "%02d:%02d", car.hour, car.minute)`（**冇秒**）。
- 字體 ms_28、白色、置中 x `(466 − w_clk)/2`、y = `CHG_Y_CLOCK = 44`。
- 更新時機：每次 update 走 write-only-on-change（文字無變唔寫）。

### 2.5 SOC 大字 + %（L3978-4008）
- 文字：`"%d"` uni_80（+ 旁邊 ms_28 「%」label），y = `CHG_Y_SOC = 92`，同閃電圖示成組水平置中：
  `group_w = ink_right + icon_gap + (icon_w − 2*icon_pad_x)`，`start_x = (466 − group_w)/2`。
- 顏色分級（L3999-4006）：
  ```c
  car.batterySoc <= 10 ? lv_color_make(255, 30, 56)
  : (car.batterySoc <= 25 ? lv_color_make(255, 149, 0) : lv_color_white())
  ```
- 白↔灰脈動（僅呢個條件）：
  ```c
  if (actively_charging && car.batterySoc > 25 && ((now / 500) % 2 == 0))
      soc_col = lv_color_make(0x8A, 0x93, 0xA0);   // 灰 0x8A93A0
  ```
  ⇒ 500 ms 一拍、白半拍→灰半拍；紅/琥珀檔唔閃。

### 2.6 閃電圖示（L3978 附近）
64×64 `s_charge_lightning` 恆同 SOC 數字並排（`start_x + ink_right + icon_gap − icon_pad_x`, y=92）。
源碼**冇**任何隱藏/閃爍邏輯 ⇒ 靜態常顯。

### 2.7 續航（L4193-4204）
- 數字：`snprintf(rng_buf, 16, "%d", car.remainRangeKm)`，ms_48，y = `CHG_Y_RANGE = 382`
  （行序歷史：§91② 346 喺狀態字上面 → §139 用家「兩行互換」346→402 → §141 用家「P 擋公里數向上 20px」402→382）。
- 單位字：`lv_label_set_text(s_charge_km_lbl, "km")`（**小寫 "km"**，ms_28 白色），
  `rng_x = (466 − (w_rng + km_gap(6) + 40))/2`；單位 y = `382 + montserrat_48.line_height − montserrat_28.line_height − 3`。
- 源碼**冇** km/mile 切換：此處文字恆 "km"，唔理 `car.unitIsMph`。

### 2.8 狀態字（L4179-4191，y = CHG_Y_STATUS = 346，ms_16 ls2，綠 0x00E6,0x76）
```c
const char* charge_lbl = "";
if (!charging_view)                charge_lbl = "";
else if (car.chargeComplete)       charge_lbl = "CHARGE COMPLETE";
else if (car.chargeStatusCode == 5u) charge_lbl = "CHARGE STOPPED";
else if (car.isChargingNow && car.chargeRemainMin > 0) {
    snprintf(remain_buf, 16, "%dH%02dM LEFT", mins / 60, mins % 60);
}
```
- 逐字字串只有 4 種：`""`、`"CHARGE COMPLETE"`、`"CHARGE STOPPED"`、`"<H>H<MM>M LEFT"`。
- **源碼冇 "CHARGING" 字串**（註釋 L341-347 明言：`"CHARGING" 只由 ~CHG 載體驅動`，b37 只承載 COMPLETE/STOPPED）。

### 2.9 充電環（L4036-4177；常量 NaviUI.h L50-74）

環常量：`CHARGE_RING_W 10`、`CHARGE_RING_R_IN 222`、`CHARGE_RING_R_OUT 232`、`CHARGE_RING_ROT 270`（0% 起 12 點鐘順時針）、`CHARGE_RING_TAIL_DEG 20`、`CHARGE_RING_SWEEP_MS 3000`。

#### 2.9.1 分級色（L258-262）
```c
static lv_color_t charge_ring_color(int soc_pct) {
    if (soc_pct > CHARGE_RING_SOC_GREEN_ABOVE /*50*/) return lv_color_make(0x00, 0xE6, 0x76);
    if (soc_pct > CHARGE_RING_SOC_RED_ABOVE   /*20*/) return lv_color_make(255, 149, 10);
    return lv_color_make(255, 30, 56);
}
```
⇒ SOC > 50 綠 (0,230,118)；21–50 橙 (255,149,10)；0–20 紅 (255,30,56)。**50 歸橙**（`>`，NaviUI.h L56-57 明文）。

#### 2.9.2 模式判定（L3989-3996）
```c
const bool actively_charging = car.isChargingNow && !car.chargeComplete && (car.chargeStatusCode != 5u);
const bool comet = actively_charging && s_ring_px && s_charge_ring_cv;
int soc_ring = car.batterySoc < 0 ? 0 : (car.batterySoc > 100 ? 100 : car.batterySoc);
const uint16_t total_q4 = (uint16_t)((uint32_t)soc_ring * 4u * 360u / 100u);  // 0..1440
```
- `comet == true` → **彗星帶動畫**（僅真入電時；COMPLETE/STOPPED 唔動）。
- 否則 → **靜態 SOC 弧**。

#### 2.9.3 彗星帶逐像素（charge_ring_repaint L281-332）
```c
const uint32_t TAIL_Q4 = (uint32_t)CHARGE_RING_TAIL_DEG * 4u;   // 20°×4 = 80
int32_t dist = (int32_t)head_q4 - (int32_t)deg_q4;
if (dist < 0) dist += 1440;                     // 環上取模（修 §105 bug）
uint32_t a = 0u;
if ((uint32_t)dist < TAIL_Q4)
    a = (uint32_t)(TAIL_Q4 - (uint32_t)dist) * 255u / TAIL_Q4;
out = (a >= 255u) ? tier.full
      : (a == 0u) ? track.full
                  : lv_color_mix(tier, track, (lv_opa_t)a).full;
```
- 頭位（L4077）：`head_q4 = (1440u * (now % CHARGE_RING_SWEEP_MS)) / CHARGE_RING_SWEEP_MS` ⇒ **3 s 一圈（360°/3s = 120°/s），無限循環，無 GAP**。
- 帶長 20°：頭 = 全 tier 色；頭後 20° 內線性混向軌跡色；20° 外 = 軌跡色。
- 軌跡色（同 `s_arc_charging` MAIN 同色）：`lv_color_make(0x0b, 0x3a, 0x27)`。

#### 2.9.4 靜態模式（同一函式 else 分支）
```c
out = (deg_q4 < arc_end_q4) ? tier.full : track.full;
```
`arc_end_q4 = total_q4` = `soc × 4 × 360 / 100` ⇒ 0% 起 12 點鐘順時針至 SOC% 實色分級；其餘軌跡暗綠。

#### 2.9.5 繪製/推送路徑
- 1/4° 解析度逐像素 draw buffer（`s_ring_buf` 真相源 + `s_ring_px` LUT, r∈[222,232]）。
- 彗星動畫幀**繞過 LVGL**：直寫 buffer + 只推本幀改變像素嘅 bbox rect（外擴 2px 安全邊，L4119-4127）。
- 降級路徑（PSRAM 攞唔起）：`lv_arc_set_angles(s_arc_charging, 0, soc_ring*360/100)` + INDICATOR 色 = 分級色（L4170-4176）。
- **任何外環提示弧（車門/BSM/轉向/煞車/大燈）或 AP 頂帶可見 ⇒ 退回 canvas 弄髒路徑**（提示弧永遠贏過充電環）。

### 2.10 Loading 畫面（未連過線嘅 P 檔；建立於 L2346-2382）
- 弧：464×464、stroke 8px、angles 0..360（全圓）、MAIN 色 (20,30,45)、INDICATOR 色 (0x00,0xE6,0x76)。
- **源碼冇任何逐幀改角度/轉動嘅代碼**（NaviUI.h 舊註「角度逐幀變」已過時）⇒ Loading 環係**靜態**。
- 文字：`"CONNECTING"` ms_28 白 @CENTER(0,-128)；`"WAITING FOR VEHICLE"` ms_16 (140,170,205) @CENTER(0,-100)。

### 2.11 BLE 除錯面板（naviui_render_ble_debug L2664-2746；僅 HUD_DEBUG_UI，只喺 Loading 盒內）
- 1 s 節流；面板 340×180 @CENTER(0,30)、bg (10,16,26) opa 80、border (40,60,85) 1px、r12；label ms_12 (160,220,255)。
- 行格式（逐字）：
  - `"FW %s\n"`（firmware 字串）
  - `"[%s] T+%u:%02u  %us\n"`（state 名、boot mm:ss（`d.bootMs`）、stateElapsedMs/1000）
  - `"tgt:%s\n"`（mac 或 `"(none)"`）
  - `"ERR:%s  retry:%u/%u\n"`
  - `"scan: 0 devices\n"` 或 `"scan:%u dev%s\n"` + 最多 3 行 `" %s%.15s %ddBm%s\n"`（`*` 標記或 `"(noname)"`、rssi、命中尾綴 `" HIT"`）+ `" ...+%u more\n"`
- state 名：IDLE/SCANNING/CONN_SCAN/LINKED/FAILED；失敗名：「"-"/"CONN no reply"/"CONN rejected"」（TeslaSerial.cpp L130-152）。

### 2.12 【§S5】P 檔黑膠唱片（`HUD_NAV_ANCS=1` 先存在；建立 L3259-3351，update L5319-5445）

- **存在前提**：全部物件只喺 `HUD_NAV_ANCS=1`（`-navi` env）編入 ⇒ 出貨映像 `nm` 零符號；枱架預設面唔准畫呢節任何嘢。
- 數據源唯一：`naviAmsLast()` 靜態快照（Core 0 BLE 回調寫、Core 1 讀）＋ `naviAmsSeq()`／`naviAmsUpdateMs()`／`naviAmsReady()`。**冇 queue、冇新任務**（§143 #7 嗰類渲染路徑阻塞根唔准再犯）。
- 幾何（`NaviUI.h:184-206`）：盤 136×136 @CENTER(0,+2) ⇒ x165..301／y167..303；弧 130、筆畫帶 [59,65]、`VINYL_ROT_DEG 270`（0% 喺 12 點鐘，同充電環同口徑）；唱針 8×8 喺 r=`VINYL_NEEDLE_R 62`；歌名 200×19 @CENTER(0,+82) ⇒ y305..323；歌手 200×15 @(0,+101) ⇒ y326..340。
- **圓心三份必須同點**（本節最容易寫錯嘅一條）：`vinyl_draw_cb` 嘅 `cx = a.x1 + width/2 = 68`、`lv_arc.c:777-790 get_center() = coords.x1 + 130/2`（弧置中後 x1＝盒內 +3 ⇒ 3+65＝**68**）、針位 `VINYL_DISC_C = 136/2 = 68`。舊寫法食 67 ⇒ 針同弧中心線差 1 px（枱架睇到「針冇插喺弧嗰度」）。sim 鏡像 `media.ts:23`。
- 寫入閘（canvas 要逐條還原）：
  1. 露面＝`vinyl_want = (gear=='P') ∧ has_media ∧ !s_brief_card_on`（邊沿快取）；`has_media = (mseq!=0) ∧ (title[0]!='\0')`。
  2. 文字：`vinyl_put_text()` 只喺 **seq 邊沿**呼叫（入場 `:5380` ＋ 在屏換號 `:5401`），唔靠「有冇新 Progress」猜 ⇒ 泊車切歌照換字，唔會留陳舊歌名。
  3. 進度：`key = elapsed*1000/duration`（鉗 0..1000）；`durationSec<=0 ∨ elapsedSec<0` ⇒ **key=-1 當 0%，唔准猜**；`key != s_vinyl_prog_done` 先寫一次 `lv_arc_set_angles` ＋一次 `navi_set_pos`（**同一個 key 管兩件**）。入場 `s_vinyl_prog_done=-1` 強制重寫一次。
  4. 暫停：`md.status==2` ⇒ 弧 `arc_opa`／針 `bg_opa` 一次寫 `LV_OPA_40`，否則 `LV_OPA_COVER`（bool 快取 `s_vinyl_paused`，唔係逐幀）。
  5. 角度→針位：`rad = (270 + angle) · π/180`，`x = 68 + cos(rad)·62`、`y = 68 + sin(rad)·62`（螢幕 y 向下 ⇒ 值遞增係順時針）。
- 優先序（寫死）：**簡報卡 > 黑膠 > 車身剪影**；`bg_car_on = (gear=='P') ∧ !s_vinyl_on ∧ !s_brief_card_on`（`:5763`，呢段必須喺媒體段之後）。
- ⚠ **唔准 `lv_anim`／唔准整盤旋轉**：136>128 過唔到 `hudAnimAdmit()`；逐幀轉又係整區重繪。

### 2.13 【§S6】P 檔車主簡報卡（建立 L3352-3395，update L5240-5317）

- 盒 **280×72** @CENTER(0,+2) ⇒ x93..372／y199..270（同 §115 車身剪影帶同區 ⇒ 簡報係「蓋住車圖嘅一張卡」，唔係第三個位置）；卡內本地 y：天氣 `10..28`、行程 `36..54`，兩行一律 `lv_font_cjk_16`（行高 19），行闊 `BRIEF_TEXT_W 256`；border 1 px 內縮規則同 §3.25。
- 數據：`naviAncsBrief()` mailbox ＋ `naviAncsBriefSeq()`／`naviAncsBriefUpdateMs()`；`has_brief = (bseq!=0) ∧ (weatherHit ∨ scheduleHit)`。
- 倒數：`alive = has_brief ∧ (now < bms + BRIEF_HOLD_MS 12000)`，錨點＝**Core 0 落信箱嗰一刻**嘅 millis，唔係 UI「第一次睺到」嘅時間（跨檔位重入兩者差好遠 ⇒ 會報舊聞）。
- 冇檔位邊沿旗標：`card_want = alive ∧ gear=='P'`、`line_want = alive ∧ !brief_ap_on ∧ (D ∨ N)` 每幀重算。
- 一行寫入 `brief_put_line(lbl, txt)`（L797-806）：`navi_label_set_text`（讀回比較）＋ **冇內容即 HIDDEN**（LVGL 8 `add_flag(HIDDEN)` 冇變更偵測，每幀照加＝逐幀重繪，呢度必須自己閂）。得返一行時照置中：喺有嗰行先清 HIDDEN，位置唔靠「得邊行」改座標。
- ⚠ 280>128 ⇒ 唔准 `lv_anim`；12 s 後整卡 HIDDEN，唔准留「淡出半成品」。

## 3. 主畫面（非 P）

### 3.1 開機自測（§130 已取消）
- 用家撤回「開機畫面全部外框都顯示幾秒」呢條要求 ⇒ 假訊號自檢**連調試版一齊熄**：
  `in_self_test`／`fade_k`／`s_boot_time` 已由 `NaviUI.cpp` 刪除，屏上任何指示弧／轉向／
  BSM／胎壓膠囊**只由真實 raw76 訊號驅動**，開機第一幀就係行車態判詞。
- `apply_indicator` 得返一條路徑：即時 `COVER↔TRANSP`（逐幀 ±20 漸變分支已刪）。

### 3.2 背景（L2877-3000）
- **R 檔 type4**：`d = radarValid ? radarDistanceM : 2.5f`（clamp 0.2..2.5）；
  `k = (2.5−d)/2.3`；`cur_r = 80+150k`；`cur_b = 12k`；`cur_opa = LV_OPA_60+(COVER−60)*k`；
  premultiply 成純色後量化 `&=~0x1F / ~0x07 / ~0x1F`；200 ms 節流。
  ⚠ `radarValid` 永 false（見 §7）⇒ 實際恆 `d=2.5, k=0, cur_r=80, cur_b=0, opa=60`。
- **N 檔**：type1 premul (65,70,80)、opa 70。
- **D 檔**：透明。
- **R 邊框慢閃**（§115③ 觸發解封）：顯示條件 `(radarValid && radarDistanceM <= 2.0) || speed >= 6`；
  `period_ms = 120 + powf(fmaxf(0,(d−0.2f)/1.8f),1.3f)*950`，下限 240；**§128：`flash_on = blink_hold_step(s_border_hold, true, period_ms/2u, now)`**（舊 `((now%period) < (period/2))` 牆鐘相位已淘汰 ⇒ 亮／暗各自 period/2 且錨喺真上屏）；
  亮= 4px opa COVER、暗= 2px opa 20；色 (255,30,56)，466×466 圓。
  `radarValid` 永 false ⇒ d 恆 2.5 ⇒ **period≈1426 ms**（倒車車速 ≥6 km/h 先慢閃）；
  熄滅路徑（閘關／非 R 檔）會隱藏＋將 `s_last_border_flash_on` 歸 −1＋`s_border_hold.was_active=false`（下次入場重錨、第一拍必亮），重新展示即重寫樣式。⚠ `s_border_hold` 係 **update() 層 static**（要跨 R 閃／R 停閃／非 R 三條分支），唔准落返入 if 區塊。web sim 鏡像 `drive.ts`（模組頂層 `sBorderHold`）。

### 3.3 車速位 D 檔（L4299-4390）
- 單位：`int effective_speed = car.speed;` ⇒ **恆 km/h，冇 mph 換算**（註釋：「介面唔顯示 MPH」；`car.speed` 內部即 km/h）。
- 字體：三位（`>= 100`）uni_270 + letter_space −10；兩位 uni_280 + ls 0。
- 對齊：`navi_align(s_speed_label, LV_ALIGN_CENTER, three_digit ? -12 : 0, -7)`。
- HOLD（§137 用家直令）：**只喺 HOLD 狀態下「0 變 H」**——`speed == 0` ⇒ 0 嘅显示位換做「H」uni_280 @CENTER(0,−7)（同兩位數時速同款字體＋同對齊）；**非 HOLD 嘅 0 唔受影響**（照行數字路徑顯示「0」，H 唔係 0 嘅通用替換符）。`speed > 0`（蠕行）⇒ uni_105 `"HOLD"` @CENTER(0,−5)。兩子態進入都 `s_speed_roll.resync()`；`s_kmh_label` 喺兩種 HOLD 都收起（可見閘 `!isHold` 冇改）。web sim 鏡像 `drive.ts` HOLD 分支。
- 「km/h」小字：**源碼恆隱藏**（唔顯示；R 檔才有 km/h）。
- 滾動（NaviRoll）：
  ```c
  if (s_was_hold || gear_just_switched)      jumpTo(effective_speed);
  else if (abs(effective_speed - shown) > 6) jumpTo(effective_speed);
  else                                        update(effective_speed, now);
  ```
  `init(200, 24, 1)`；`car.resyncEpoch` 變更亦 jumpTo；label `"%d"`。
- tile 快速路徑（L4365-4383）：`want_tile = s_tiles_ready && !car.isHold && s_fsd_opa == 0 && shown >= 10 && shown <= 99` ⇒ 隱藏 label、顯示 strip 影像（只在 `"%d"` 文字不同時重組）；>99 或 HOLD 即釋放回 label。

### 3.4 R 檔（L4226-4270）
- 車速大字同 D 檔同字體規則：`"%d"`，>=(100) uni_270 / 兩位 uni_280，ls −10/0，`navi_align(CENTER, speed>=100?-12:0, -7)`。
- 單位 `"km/h"` ms_18 (200,210,220) @CENTER(0,112)。
- 角標（§140 起為**自繪實心三角**，不再是 label 字形）：盒 21×23 @LEFT_MID(25,0)/RIGHT_MID(−25,0)，
  20×22 尖端朝外、垂直置中 y=233、琥珀 (255,149,0)，`LV_EVENT_DRAW_MAIN` + `lv_draw_polygon`。
  換載體原因：`montserrat_22` 覆蓋 `-r 0x20-0x7F,0xB0,0x2022` ＋ FontAwesome5 碼表，U+25C0/U+25B6 兩樣冇；
  `LV_USE_FONT_PLACEHOLDER` 默認 1 ⇒ LVGL 用文字色畫 1px 空心方（即 R 檔相片「左右兩個方型」）。
  觸發規則唔變：§115④ 由**舵角**驅動——`|θ|>90°` 入、`<75°` 出（遲滯）；θ>0 ⇒ 光毯朝 +x ⇒ 右（同 `updateFsdGeometry` 同向）。
  目前狀態直接讀物件 `LV_OBJ_FLAG_HIDDEN`（唔另開跟蹤器）⇒ P/D/N 分支每幀隱藏自然入帳。
  模擬器 `drive.ts` §115④ 段同几何鏡像（右盒 x 420..440，跟 LVGL 實測盒緣 466−1−25）。
  （舊閘 `cornerRadarLeft/Right` 恆 false 已廢，欄位仍冇寫入點。）
- **無測距膠囊**（註釋 L329-331：raw76 冇測距欄位）。
- 源碼**冇**倒車鏡頭/距離數字。

### 3.5 N 檔（L4386-4402）
- label 交還：`speed_tiles_release()`（否則 strip 疊「N」字）。
- uni_270 `"N"` 白色 @CENTER(0,−7)；resync 滾動器。

### 3.6 檔位徽章（L4404-4467）
- 隱藏條件：`gear_badge_hide = (car.gear == 'P')`（P 檔唔顯示）。
- 文字：`char gear_buf[4] = {car.gear, '\0'};`（D/R/N/P 單字）。
- 色表（bg opa 一律 `LV_OPA_80`）：
  - R：bg (0x32,0x0A,0x0F)、border (0xFF,0x1E,0x38)、text (0xFF,0x64,0x78)
  - N：bg (0x28,0x19,0x05)、border (0xFF,0x95,0x00)、text (0xFF,0xB4,0x32)
  - P：bg (0x0A,0x19,0x3C)、border (0x00,0x70,0xFF)、text (0x40,0xA0,0xFF)
  - D：bg (0x05,0x28,0x14)、border (0x00,0xE6,0x76)、text (0x00,0xE6,0x76)
- 盒：48×44、r12、border 1px、@BOTTOM_MID(0,−44)。
- 切檔彈出（L4440-4466）：`gear_elapsed < 150` 內 zoom：0–75ms `256 + (320−256)*elapsed/75`；75–150ms `320 − (320−256)*(elapsed−75)/75`；150–160ms 復位 256（縮放 256 = 1.0x）。

### 3.7 航向三角（D 檔專屬；L4271-4277 + heading_update_position L606-626 + 繪製 cb L538-590）
- 位置：半徑 213。
  ```c
  cx = 233 + 213*sin(rad);
  cy = 233 − 213*cos(rad);      // rad = vehicleHeading 度→弧度
  ```
  盒 40×40。
- 三角（`tri_h = 20.0f; tri_base = 16.0f`）：
  ```c
  float angle_rad = heading * 3.14159265f / 180.0f;
  tip   = (obj_cx + tri_h*0.5f*sinf(angle_rad),      obj_cy − tri_h*0.5f*cosf(angle_rad));
  left  = (obj_cx + tri_base*0.5f*sinf(angle−2.0944f), obj_cy − tri_base*0.5f*cosf(angle−2.0944f));
  right = (obj_cx + tri_base*0.5f*sinf(angle+2.0944f), obj_cy − tri_base*0.5f*cosf(angle+2.0944f));
  ```
  ⇒ 尖端離中心 10px、底兩角離中心 8px，底角在尖端方向 ∓120°（2.0944 rad = 2π/3）。
- 顏色 **§136 純黃 `lv_color_make(255, 220, 0)`**（`#FFDC00`；同 §121 交通燈閃黃同一份 RGB，靠位置＋實心小三角＋恆亮同交通燈分語義）opa cover，用 `lv_draw_polygon` 畫 3 點。歷史：`#FF3030` 紅（§116② 前）→ `#00E5FF` 冰藍（§116②）→ 黃（§136 用家落令）。
- ⚠ 只在 D 檔顯示；R/N/P 隱藏（L4227-4229 等）。

### 3.8 限速牌＋超速閃（L3282-3321）
- **源碼已停用顯示**：`const int16_t lim = -1;`（L3290）⇒ 恒唔顯示。
- 若啟用（源碼保留嘅邏輯）：文字 ms_16 白 @CENTER(0,−158)；`car.speeding` 時 250 ms 週期紅 (0xFF,0x30,0x38) ↔ 白閃。
- `speeding` 定義（TeslaSerial.h）：`speed >= floor(1.1*limit) && speed >= 60`。

### 3.9 車內外溫度（L3323-3347）
- 隱藏條件：`!any_valid || charge_ui_topband_off`，其中
  `charge_ui_topband_off = (car.gear == 'P' && charge_view_active(car))`。
- 文字：`"%d\xb0|%d\xb0"`（內|外，° 符號）或單值 `"%d\xb0"`；`lroundf` 取整。
- ms_16、(0x8A,0x93,0x9E)、@CENTER(0,−160)。
- 有效條件（TeslaSerial）：insideTempValid/outsideTempValid；SNA raw ∈ {0,2047}。

### 3.10 大燈弧（L3349-3371）
- `pack = (isHighBeam?4:0)|(isLowBeam?2:0)|(isFogLight?1:0)`；顯示條件 `pack & 6`（即 遠光或近光有開；**只開霧燈唔顯示**）。
- 顏色：HI = (0x0A,0x84,0xFF)（遠光）；LO = (0xC7,0xC7,0xCC)（近光）。
- 幾何：弧 225°..315°（頂部），3px 寬，半徑 233 筆畫帶（墨跡 230..233）。
- `s_light_label`（文字標籤）恆隱藏。

### 3.11 煞車環（L3374-3415）
- 顯示條件：`car.driverBrake`（即時，無節流）。
- 減速度分級：每 300 ms 採樣 `drop = hist − speed; kphps = drop*1000/dt`：
  - `>= 8` → band2：寬 9px、opa 255
  - `>= 3` → band1：寬 6px、opa 190
  - 其餘 → band0：寬 3px、opa 110
- 色 (255,59,48)，466 圓 border。
- 剎車燈底弧（L3417-3427）：45°..135°（底部），3px，(255,59,48)，`car.brakeLightOn` ⇒ opa COVER，否則 TRANSP。

### 3.12 TPMS 膠囊（L3644-3707）
- 數據：`tpms_low = received && (tpms < 2.5f || tpmsWarning[i])`；`tpms_high = received && tpms > 3.2f`；
  `psi = (int)(v*14.503774f + 0.5f)`；`valid = tpmsReceived[i] && v > 0 && v <= 5`（§130：冇自測旗標）。
- 文字：`"%d"` 或 `"--"`（無效時）。
- 顯示條件：`valid && tpms_gear_ok && (tpms_low || tpms_high)`，其中 `tpms_gear_ok = (gear == 'D')` ⇒ **只有 D 檔、只有異常時才顯示**。
- 樣式：
  - band1（低壓或 warning）：bg (120,8,16)、border (255,30,56)
  - band2（高壓）：border (255,149,0)、text (255,190,90)
  - 正常：bg (12,14,18)、border (58,64,74)、白字
- bg opa 閃爍：band1 → **§128 `blink_hold_step(s_tpms_hold, true, 500u, now) ? 215 : 70`**（4 輪共用同一個 `BlinkHold`；舊 `(now/500)%2` 牆鐘相位已淘汰——幀距 143–300 ms 之下暗拍會整段消失）；其餘 180 恆定。⚠ **呢度明確豁免 §128 負載閘**：TPMS 係胎壓告警、唔係低優先級装饰，閘咗等於慢幀之下收咗一次警告。
- 膠囊 82×28、r14；位置 @CENTER 偏移 dx{−115,115,−115,115} dy{−138,−138,125,125}（FL,FR,RL,RR）。
- label：FL/FR/RL/RR ms_12 (0x8A,0x93,0xA0)；值 ms_18 白；單位 `"PSI"` ms_12。
- **源碼冇警告文字膠囊**（低胎壓只有上述視覺變化，無數字提示文字）。

### 3.13 AP 狀態環（L3513-3539 等）
- 分級：
  ```c
  ap_attention_need = (apHandsOnCode>=3 && apHandsOnCode<=4) || (apMainState>=3 && apMainState<=5);
  ap_quit_soon      = apHandsOnCode>=5 || apStateCode==8 || apMainState==6;
  ap_take_over      = apStateCode==14 || apMainState==7;
  ```
- 色/閃/寬：
  - take_over：(255,30,56)、250 ms 閃、14px
  - quit：(255,149,0)、400 ms 閃、12px
  - attention：(0x00,0xA8,0xFF)、500 ms 閃、12px
  - ACC（`apSteeringState == 1`）：(0x4F,0x4F,0x4F)、常亮、7px
  - 其他：(0x00,0xA8,0xFF)、8px
- 顯示條件：`ring_on = ((apDisplayGate || apSteeringState == 1 || ap_quit_soon || ap_take_over) && gear == 'D')`。
- 閃爍相位：**§127 Exp-B 最小保持狀態機**（舊 `((now/flash_period) % 2) == 0` 已淘汰）：進入閃爍／換週期 ⇒ 重錨定、第一拍必亮；否則淨係 `now − 上次實際翻相 ≥ flash_period` 先翻相，翻相時刻錨喺真實格時。web sim 鏡像 `rims.ts`（模組頂層 statics `sApBlinkPeriod/sApToggleMs/sApPhaseOn/sApWasBlink`）。**§128：呢個口徑已由 AP 環一處抽成全域共用件 `blink_hold_step()`（見 §0 末條），AP 頂帶／AEB／交通燈雙閃／TPMS／R 邊框／哨兵六處一率改食佢；AP 環係本檔唯一仲用自己 4 支 statics 嘅實例（佢有 per-state 週期 `flash_period`，語義相同），其餘六處用 `BlinkHold`。**
- 幾何：135°..405°（左中經頂到底，跨 270°），464 盒。

### 3.14 AP 頂帶（§115② 單盒漸變；update 閘 L4469-4504 語義不變）
- `band_on = ((band_take_over || band_quit) && gear == 'D')`（§130：自測旗標已刪）。
- §115②：466×140 **單盒垂直漸變**（舊 10 條 466×14 子帶＋`AP_BAND_FADE[10]` 已刪）：
  頂色 = 端色 col、底色 = col×16/255（等价舊 fade 尾段 16），`LV_DITHER_ORDERED`（零分配）。
  黑底上「色域遞淡 × uniform alpha」同舊「逐條 alpha 階梯」像素等價（C·base·16/255²）。
- base opa（寫入盒嘅 `bg_opa`）：take_over → **§128 `blink_hold_step(s_apband_hold, true, 250u, now) ? LV_OPA_90 : LV_OPA_40`**（舊 `(now/250)%2==0` 已淘汰）；quit → `LV_OPA_50`。閘關／非 D／自測 ⇒ `s_apband_hold.was_active=false` 重錨。sim 鏡像 `overlay.ts`（`sApBandHold`）。
- 色：take_over 紅 (255,30,56)、quit 琥珀 (255,149,0)；方向盤圖示紅 (255,30,56)（裝飾）。
- ⚠ 已知代價：base>0 時盒底段近黑彩色薄紗會蓋住重疊區（交通燈圓），比 §101⑥ 拒用嘅純黑 COVER 漸變薄；枱架觀察項。

### 3.15 BSM 盲區（L3542-3597）
- 條件（逐字）：
  ```c
  bool turn_active_l = (car.turnLevelLeft != 0);
  bool bsm_hazard_l = (turn_active_l && car.blindSpotLeft);     // 右側同理
  ```
- lvl：`bsm_lvl = blindSpot ? (level <= 2 ? level : 2) : 0`（clamp ≤2；3=SNA ⇒ 2）。
- 弧寬：`lvl == 1` → 12px；否則 32px。色：`hazard || lvl >= 2` → 紅 (255,30,56)；否則黃 (255,230,0)。
- 可見性：hazard → 跟 `car.isTurnLeft/Right` 硬件相位閃；否則 `blindSpot` 開關。
- 幾何：弧角度（§124 加長）左 115°..245°、右 295°..425°，墨跡半徑 233；方向燈弧 145..215／325..395 同徑會遮 ⇒ BSM 每端 +15°。
- 側帶：72×280 @左(0,93)/右(394,93)；6 條 12px；`fall = v*(6−i)/6`；
  v：hazard → `(isTurn ? 255 : 80)`；否則 `(lvl>=2 ? 205 : 120)`；色 lvl≥2 紅、否則黃。

### 3.16 轉向弧（L3599-3630；常量 NaviUI.h：TURN_AMBER_MS 400）
- `turn_l_active = car.isTurnLeft`（§130：舊 `in_self_test || …` 已刪；`isTurnLeft` 係 raw76
  `indicator==2` 亮階段口徑，雙閃由 `isHazardActive` 餵同一條欄）⇒ 右同理。
- 幾何：盒 72×280 @(0,93)/(394,93)（TURN_BOX_L_X 0 / R_X 394，TURN_BOX_Y 93）；弧 L 145°..215°、R 325°..395°；radius 233（TURN_ARC_FG_RADIUS），width 13（TURN_ARC_FG_WIDTH）。
- 色：默認綠 (0x00,0xFF,0x66)。
- 琥珀窗口：`(l_session && (now − session_ms) < TURN_AMBER_MS)` ⇒ 打燈後 400 ms 內琥珀 (255,149,0)，之後轉綠常亮。session = `turnLevel != 0 || isHazardActive` 邊沿起計。

### 3.17 車門弧（L3482-3494 + L2630-2649）
- 6 區（紅芯 11px (255,30,56) + 黑底 16px）：
  - frunk 250°..290°；FL 190°..240°；FR 300°..350°；RL 120°..170°；RR 10°..60°；trunk 70°..110°。
- 對應 `TeslaCarStatus.doors` bit（FL/FR/RL/RR/Frunk/Trunk）。
- 顯示：即時（`arc_opa` COVER/TRANSP 直接切）；§130 起連開機都冇 ±20/幀步進漸變。

### 3.18 AEB（L4506-4537）
- `st = fcwWarning>=3 ? 3 : fcwWarning>=2 ? 2 : 0`（§130：自測旗標已刪，直接食真訊號）。
- st2：全屏紅暈 OPA_40 恆亮。st3：300 ms 脈衝 **§128 `blink_hold_step(s_aeb_hold, true, 300u, now)`**（舊 `(now/300)%2` 牆鐘相位已淘汰）— 亮拍 OPA_90、暗拍 OPA_40；`st` 有任何變更（0↔2↔3）⇒ `s_aeb_hold.was_active=false` 重錨定，每次入 3 級第一拍必係亮；st2 常亮檔唔食狀態機。sim 鏡像 `overlay.ts`（`sAebHold`＋`sAebState`）。
- 圖層：466 圓、垂直漸變紅 (255,30,56) → (24,0,4)。

### 3.19 交通燈（L3096-3243）
- 顯示條件：
  ```c
  tl_valid = (car.gear == 'D' && car.speed <= 25 &&
              car.trafficLightDistance < 254 &&
              car.trafficLightState >= 1 && car.trafficLightState <= 2);
  ```
- 目標尺寸：`speed == 0` → 419；distance ≤0 → 419；≥100 → 100；否則 `100 + 319*k, k = (100 − d)/100`。
- 平滑跟隨：`TL_GROW_PX_PER_S = 150.0f`；dt = `(prev && now−prev<400) ? now−prev : 16`；step clamp ≤ max_step；`shown_size` clamp 100..419；寫入最短間隔 60 ms，**＋§128 `gov_lowprio_due()` 閂**（`HUD_FRAME_GOVERNOR=1` 且降檔中 ⇒ `set_size` 壓到 200 ms 網格；色／opa 照寫——合約「凍幾何唔凍色」）。
- 尺寸凍結（§118＋§127 Exp-C）：`tl_size_frozen = tl_flash_active || s_fsd_opa > 0`；**§128：`tl_flash_active` 嘅判詞由「wall 1200 ms 窗口」改做狀態機旗標 `s_tl_flash_run`**（＝雙閃仲有拍未真上屏），跟雙閃實際壽命一致；光毯喺屏期間跟隨器唔步進、唔寫 set_size（**凍尺寸唔凍色**，色／opa 照寫）。web sim `overlay.ts` 讀 `fsdOpa()`（render 次序慢一幀 ≤16 ms，對判詞無影響）。
- 進場/換狀態：`s_tl_size_cur <= 0` 直接對齊目標；進場／出場同時清 `s_tl_flash_count`／`s_tl_flash_run`（收返凍結窗口）。
- 紅→綠轉換閃爍：`s_tl_flash_count = 2`、`s_tl_flash_run = true`。**§128 改最小保持＋按「真上屏亮拍數」收口**：`flash_visible = blink_hold_step(s_tl_hold, true, TL_FLASH_ON_MS=300, now)`，只喺 `flash_visible && !s_tl_prev_on`（呢一下亮拍真係上咗屏）先 `count--`；`count==0 && !flash_visible` ⇒ 散會＋`was_active`/`prev_on` 复位（⇒ 黃、綠**兩下都画過先收**，舊版喺慢幀下第二下（綠）可以整下未上屏就 wall 到期）。**兜底**：`now − s_tl_flash_start_ms > TL_FLASH_PERIOD_MS*8`（4800 ms）仍未收工 ⇒ 強制散會，唔容許尺寸凍結窗口被拖成無限。
  第 1 下（yellow，`count >= 1`）：色 (255,220,0)、opa `flash_visible ? LV_OPA_90 : LV_OPA_30`；第 2 下（green）：色 (22,184,58)（§121 減亮）同 opa 規則。
- 恆常紅燈：色 (255,30,30)、opa `flash_visible ? LV_OPA_60 : LV_OPA_20`。
- 綠燈常態：色 (22,184,58)（§121 原 (30,255,80) ×0.72）、opa 90/30。
- 隱藏（`!tl_valid`）時復位跟隨器（`s_tl_size_cur = 0.0f; s_tl_prev_ms = 0;`），下次直接對齊。

### 3.20 腳踏/功率層（§115② 連續高度）
- `is_regen = car.powerKw < 0.0f; mag = |powerKw|`。
- 目標高度（舊 `pw_h[9]` 8 級階梯已刪）：`gear=='D' && mag>=1.0f` 時
  `h = mag * 233 / full`（full = regen ? 81 : 135），clamp 下限 40（可視地板）、上限 233，
  再 2px 偶數對齊（`h &= ~1u`）；否則 target=0（熄）。
- 平滑：EMA α=0.45，只喺未節流嘅幀推进；本輪首幀（sent==0xFFFF）直接對齊 target 唔由 0 爬；
  target=0 即時熄＋EMA 歸零；應用高度再 clamp [40,232] 偶數。
- 端色：回收 (6,210,120)、輸出 (255,149,10)；垂直漸變（頂黑→底端色），ALIGN_BOTTOM_MID(0,0)。
- 節流：target != 0 時 60 ms 最短寫入間隔；歸零即時放行。**§128 負載閘**：`gov_block_geo = !gov_lowprio_due() && target_h != 0`（`NaviUI.cpp:3576`）⇒ 降檔中高度步進壓到 200 ms 網格，**歸零／端色照樣即時**（凍幾何唔凍色）；旗標 0（全部出貨 env）⇒ 恆放行。
- ⚠ 呢層係**輸出/回收功率**，唔係踏板開度（註釋明文）。

### 3.21 哨兵閃（L3245-3278）
- `SENTRY_ON_MS = 160u; SENTRY_OFF_MS = 140u; SENTRY_BLINKS = 3u;` ⇒ 理想全程 900 ms；**§128 實際節奏 150 ms 亮／150 ms 熄 ×3 ⇒ 全程 ≥900 ms（按真上屏幀計，幀越慢拖越耐）**：`on = blink_hold_step(s_sentry_hold, true, SENTRY_CYCLE_MS/2u, now)`——狀態機只容對稱半週期，160/140 因此收斂成 150/150。
- **收場判詞改「暗拍累計滿 3 下」**（`s_sentry_offs >= SENTRY_BLINKS`，`s_sentry_offs` 只喺 `on` 翻 false 嗰一刻++），唔再靠 `el >= SENTRY_TOTAL_MS`（該常量已刪）；`s_sentry_last_on` 保證進場必寫一次亮拍。
- 亮 opa 80、暗 opa 10；466 全屏圓紅 (255,30,56)，在 top layer。
- ⚠ 觸發來源：只由 `naviui_sentry_flash_request()` 置旗標（~SENT 手動命令）；`sentryModeState` 並**冇**接線到此閃（源碼無此 wiring）⇒ trigger «未接線»。web sim 鏡像 `overlay.ts`（`SENTRY_TOGGLE_MS`／`sSentryHold`／`sSentryOffs`／`sSentryLastOn`）。

### 3.22 燈毯 FSD（光毯）
- 顯示條件（§122 修訂：±5° 顯示閘＋3 秒退場窗口）：
  ```c
  fsd_show_raw = (gear=='R') || (gear=='D' && speed <= 25 && |steeringAngle| > 5);
  // show_raw 真 ⇒ show；D 檔 ≤25 且（opa≠0 或上次顯示）⇒ 3000 ms 倒數，窗口內照跟實時舵角渲染（唔凍）；
  // 窗口內再跨出 ±5° ⇒ 取消倒數續命；倒數完／速度跨 25／離開 D ⇒ 即時隱藏。
  ```
- 淡入：每步 60 ms、步進 +85 opa ⇒ `0→85→170→255` 恰 3 步 = 180 ms。
- 淡出：**即時歸 0**（`fsd_target == 0` 分支直接 `s_fsd_opa = 0;`，L3752-3755，冇過渡；源碼註釋明言「淡出改為『即刻歸零』」）。
- 幾何（updateFsdGeometry L1250-1299）：
  - `steeringAngle` clamp **±360**（§138 訊號衛生閘 `FSD_STEER_CEIL_DEG`）；`K = (angle/260) * 55°`（§132 斜率分母 260，`maxHeadingRad`＝260° 處彎度；360° 處實際 76.2°）。§132 舊版兩處 clamp 都釘 260 ⇒ 260..355 死區 0.000 px/°（用家實測「270..360 冇郁」），§138 拆做「260 俾斜率、360 俾範圍」：0..260 仍 0.217 px/°，260..360 得 0.153 px/°（淨移 15.3 px、單調）。插值目標同樣先 clamp 先比較（**同值**，唔准只改一邊）⇒ 回舵頭一幀唔會「有步長冇幾何變化」；§122 顯示閘（|舵角|>5）照食**原始**舵角。
  - 原點：xCenter 233、yBottom 466、yTop 0、height 466、halfW 80。
  - D：`cy = 466 − dy`；R：`cy = dy`（鏡像）。
  - `dx = (1−cos(Kt))/K * 466`、`dy = sin(Kt)/K * 466`；12 取樣（FSD_SAMPLES=12，§130 舊 20）。
  - 尺標線在自適應索引 `idx = 3 + k·(FSD_SAMPLES−1−3)/4`（§130；12 樣下 {3,5,7,9,11}，R 檔反向），共 5 條（**源碼冇斑馬線/橫道元素**）。
  - 箭頭（L1311-1356）：由 idx FSD_SAMPLES→3 搵 tip（沿切線內縮 14px）+ 兩翼（後退 42、張開 30），全部限制 r ≤ 226。
- 顏色/opa（fsd_canvas_render L1524-1598 與 fsd_carpet_draw_cb L1030-1191 一致）：
  - 毯身：R (255,30,56) 近端 opa 110；D (0x00,0xD2,0xFF) 近端 opa 80；遠端 = 近端 ×50%（FSD_FAR_PCT=50）。
  - 邊線：R (255,59,48)/D (0x00,0xFF,0xFF)；寬 3、近端 opa 235。
  - 尺標：R {(255,30,56),(239,68,68),(245,158,11),(251,191,36),(56,189,248)}；D {(0x00,0xE5,0xFF),(0x38,0xBD,0xF8),(0x00,0xB4,0xFF),(0x00,0x90,0xFF),(0x00,0x66,0xCC)}；寬 2（k<3）否則 1；opa 由 240 漸到 50%。
  - 箭頭：R (255,92,84)/D (0x7F,0xE8,0xFF)；寬 6、opa 200。
  - 中軸導引線**唔畫**。
- 幾何更新節奏（L3784-3896）：deadband `FSD_ANGLE_DEADBAND_DEG = 1.5`（§108 噪音閘）；最小間隔 `FSD_MIN_UPDATE_MS_BASE = 45`；幀距 ≥ `FSD_BACKOFF_GAP_MS = 300` 時 backoff ×2（gap>500 時 ×4），上限 `FSD_MIN_UPDATE_MS_MAX = 1200`；**§123C：連續 8 幀（舊 32）平穩後 ÷2 回落**；插值 **§130（取代 §123B）：`|Δ|≤6°` snap、`>6°` 推進 `max(5°, 0.65|Δ|)`**（清場實測 ~1–1.5 fps＝全寬 push 主導，舊 0.6/0.8 增益收斂太慢＝大階梯；60° 3 幀收）。
- 另：digit 移動且 gap ≥120 ms 且 defer_runs < 1 時 defer；**§123D：`|Δ|>15°`（快速打舵中）豁免讓幀**，防泊車減速「畫一幀讓一幀」腰斩光毯幀率。
- §123A 渲染寫入路徑（輸出逐位不變，只削成本）：底帶改 `fsd_cv_poly_wo` 純寫入 scanline（da==0 由構造保證：clear 區 memset ＋凸包 ⊂ geom_bb ＋底帶係第一層）＋每幀 64 相位 dither LUT；src-over 慢路 `/outA` 改 `recip4096` 定點乘、`/255` 改 `fsd_div255`（baseline：底帶 quad=27ms/cb，成幀 ms/cb=32）。

### 3.23 已停用 / 無源碼行為（主畫面）
- 能耗條 + 駕駛模式徽章：`HUD_AUX_BADGES 0`（HudFeatures.h L40-42）⇒ 唔編譯；drive badge 另有 `bool show = false` 硬編碼（L4548）。
- 限速牌：`const int16_t lim = -1;` ⇒ 停用。
- 警告文字膠囊：**源碼冇**（所有警示均為弧/帶/閃框視覺）。

### 3.24 【§S3】D 檔動態 G 值球（`HUD_GMETER=1` **預設開**；建立 L3234-3257，update L5112-5238）

- 靶心 72×72 @CENTER(−101,+119) ⇒ x96..167／y316..387（`gmeter_draw_cb` L669 一次 `DRAW_MAIN`：1.0 G 外圈／0.5 G 內圈／十字 ⇒ **純刻度唔係數據**）；動態只有 8×8 點。
- 閘門（四條，逐位鏡像 L5143-5145）：`gear=='D'` ∧ `speed>25` ∧ `s_fsd_opa==0` ∧ `s_tpms_cap[2]`（RL 胎壓 x77..159／y344..372）HIDDEN。⚠ `s_fsd_opa` 食**上一幀**值（淡出段喺本段之後），同 `gov_tick()` 一口徑 ⇒ 最多慢一幀讓位。
- 縱向：`G_lon = (Δkm/h ÷ 3.6) / ((Δt/1000) · 9.81)`，只喺**整數車速變化**嗰一刻取樣；Δt 鉗 `GM_MIN_DT_MS 50 .. GM_MAX_DT_MS 500`，`Δt>500` ⇒ `s_gm_lon_raw_ms=0`（陳舊對當冇數據，唔造假 G）；樣本新鮮期 `GM_SAMPLE_HOLD_MS 400`，過後 target 歸 0；`HudFollow` 半衰期 400 ms（**用實際 dt**，同 §143 #6 口徑 ⇒ 手感唔俾 93–153 ms 幀距改寫）。
- 橫向：`δ_front = steer / GM_STEER_RATIO 10.3`，`G_lat = v²·tan(δ_front°)/(GM_WHEELBASE_M 2.875 · 9.81)`；每幀算、半衰期 250 ms；舵角上限複用 `FSD_STEER_CEIL_DEG`（唔砌第二份）。
- 合成：`gx=G_lat`、`gy=−G_lon`（加速＝上）；`|G|>1` ⇒ **整條向量等比縮落圓上**（`k=1/mag`），唔准逐分量鉗（會畫出「斜但唔減速」嘅假角）；`px=round(gx·GM_RING_PX 28)`、`py=round(gy·28)`，`px/py` 未跨整數格 ⇒ **零寫入**。
- 取證：1 Hz `[GM] glon= glat= px= py= steer= v= dt=`（`glon/glat` 係 ×100 整數）。
- ⚠ 兩條未收口（都唔准喺 sim 度偷偷修正）：舵角**刻度** 1°/tic 未同實車對數；**符號口徑待實車對調**（枱架只能證「舵角＋ ⇒ 點向右」，見 §117⑦ 羅盤同款翻轉取證）。
- sim 鏡像：`sim/gmeter.ts`（常量 L14-…、`gmeterOn()` L82＝四條閘、`gmeterStep()` L100＝物理、`renderGmeter()` L173＝靶心＋點）。

### 3.25 【§S5／§S6】D／N 一行膠囊（歌名 5 s／簡報借位）

- 膠囊 **170×22** @BOTTOM_MID(+30,−88) ⇒ x178..347／y356..377（`x178..348` 舊寫嘅 348 係 exclusive 上界；170 寬由 178 起 ⇒ 末欄 347），內文字闊 154，`lv_font_cjk_16`，`LV_LABEL_LONG_DOT`。
- ⚠ **border 1 px 畫喺盒入面**（LVGL v8 語義）⇒ sim 嗰邊 `stroke` 一定要內縮 0.5，否則 canvas 嘅筆畫以路徑為中心會向外溢出半格，枱架睇落個盒比固件闊一格。呢條規本倉早就立喺 `sim/drive.ts:445`，§S 兩粒新盒（本膠囊＋§2.13 簡報卡）首版冇跟，由 `dev/offscreen-smoke.js` 嘅「外洩 ink 必須為 0」判詞抓到（實測 177,355..348,378 同 92,198..373,271 ⇒ 已修正，兩者外洩歸零）。⚠ 同一條判詞目前**只覆蓋 §S 兩粒盒**；`sim/overlay.ts:439-444`（胎壓膠囊）＋`sim/loading.ts:44-50` 照舊整數座標 stroke ⇒ 屬本批之前就存在嘅同類溢出，未一齊改（改佢哋要重跑 §116／§106 嗰啲版面取證，唔係本批範圍）。
- 露面條件（L5350-5351）：`(D ∨ N) ∧ has_media ∧ !ap_band_on ∧ !s_brief_line_on ∧ (mseq != s_pill_seq_last ∨ gear_edge)`；`s_pill_off_ms = now + MEDIA_PILL_HOLD_MS 5000`。
- ⚠ **「變咗號但唔准露面」照記 seq**（L5359-5363）：冇呢條就係「返到車道先彈出半舊嘅歌」——舊內容唔應該有露面權。
- 收起（L5366-5371）：`!pill_gear ∨ !has_media ∨ ap_band_on ∨ s_brief_line_on ∨ pill_expired` 任一 ⇒ HIDDEN ＋ `s_pill_off_ms=0`（**全收起**，唔做縮短／濃縮＝拍板④）。
- 簡報 D/N 單行**借同一格**（底＋label 共用，唔起第三個物件）：`br.weather ∧ br.schedule ⇒ "天氣 · 行程"`，只得其一 ⇒ 直接寫嗰段（`BRIEF_JOIN " · "` 係 ASCII，唔食 CJK 字庫）；12 s 窗同 §2.13。
- ⚠ 170>128 ⇒ 唔准 `lv_anim`；同 RL/RR 胎壓膠囊（x307..348 一段）屬**已知共存**，胎壓警告贏 ⇒ 閘門照收膠囊。

## 4. NaviRoll 精確規格（NaviRoll.cpp 全文 L24-95）

- `init(max_value, step_delay_ms, step_size)`：
  `m_max = max>0 ? max : 999; m_delay_ms = delay>0 ? delay : 24; m_step = step>0 ? step : 1; m_resync = true;`
  速度表實用：`s_speed_roll.init(200, 24, 1)`。
- `update(target, now)` 順序：
  1. 離群：`target < 0 || target > m_max` ⇒ 直接 `m_shown = target`（changed 若變）+ `m_resync = true`。
  2. `m_resync` ⇒ 直接對齊（首次/跳值後）。
  3. 未到時距 `(now − m_last_ms) < m_delay_ms` ⇒ 唔動。
  4. `gap = |shown − target|`；`steps = (now − m_last_ms)/m_delay_ms`，`steps ≤ gap`；`m_last_ms += steps*m_delay_ms`（防漂移）；`shown ±= m_step*steps`（唔越過目標）。
  5. `m_changed`：只在數值真的變時 true。
- 節拍 = 每 24 ms 走 1；追不上時一次補多步（渲染 1.4 Hz 都追得切）；**冇 easing**（固定步進）。
- `apply(label, fmt, r, target, now)`：`changed()` 為 false ⇒ 唔碰 label。

## 5. 寫入原則輔助（canvas 直接照抄用）

- `navi_show(obj)`：只喺物件 HIDDEN 時 clear flag；否則唔動（避免每幀全屏 invalidate）。
- 全部文字 set：strcmp 無變唔寫；字體/顏色/弧色：讀回實際值比較；位置：比較實際 x/y。
- 弧 `arc_opa` 變更 = 全屏失效來源（車門/AP/BSM 弧都是 466×466 物件），源碼用「只在需要時寫」控成本。

## 6. 數據層事實（canvas 模擬要知）

- `speed`：Raw76Codec 9-bit `[0|510]`，**511 = SNA，永不進入 car.speed**（Raw76Codec.cpp:298）。
- `radarValid` / `cornerRadarLeft/Right`：源碼**冇任何寫入點** ⇒ 恆 false。
- 溫度 SNA raw ∈ {0, 2047}。
- `trafficLightDistance`：254/255 = SNA。
- `chargeStatusCode`：0xFF unknown / 0 DISCONN / 1 NO_POWER / 2 ABOUT_TO_CHARGE / 3 CHARGING / 4 COMPLETE / 5 STOPPED；`isChargingNow = (code >= 2)`。
- `apHandsOnCode`：0 NOT_REQD / 1 REQD_DETECTED / 2 REQD_NOT_DETECTED / 3 REQD_VISUAL / 4 CHIME_1 / 5 CHIME_2 / 6 REQD_SLOWING / 15 SNA。
- `apStateCode`：0 DISABLED / 1 UNAVAILABLE / 2 AVAILABLE / 3-5 ACTIVE_* / 8 ABORTING / 9 ABORTED / 14 FAULT / 15 SNA。
- `apMainState`（衍生）= `apAttention ? 3 : 0`。
- `turnLevelLeft/Right`：0 OFF / 1 dark / 2 bright（isTurn* 只在 phase 2 真）。
- `mph 換算`：僅 render 端 ×0.621371 概念；主速數字**唔用**。
- 【§S】**ANCS／AMS 信箱係跨任務靜態快照，唔准存指針跨任務**（`NaviANCS.h:71`）：Core 0（NimBLE 回調）寫、Core 1（`NaviUI::update`）讀；UI 側只准用 `naviAmsSeq()`／`naviAncsBriefSeq()` 邊沿＋`*UpdateMs()` 保鮮判，唔准自己起第三份計時。
- 【§S】`NaviMedia` 欄位口徑：`status 0..3`（2＝暫停 ⇒ 盤變暗 `LV_OPA_40`）、`rate`、`elapsedSec`、`durationSec`（**−1＝冇資料 ⇒ 進度當 0%，唔准猜**）、`truncated`（歌名 95 B／歌手 63 B，UTF-8 邊界截斷）；`seq` 每次**內容變更**先 +1（內容冇變 ⇒ seq 保 ⇒ 膠囊唔會再彈）。
- 【§S】`NaviBrief` 欄位口徑：`weather`／`schedule` 兩段獨立 `*Hit` ⇒ 得返一行照樣上卡（唔係「兩段齊先算有」）；`seq`／`updateMs` 同上。解析器 `NaviText.h:199-274`（`【HUD】`／`[HUD]` 前綴都認）。
- 【§S】`s_cmdBuf` 尺寸 **`#if HUD_NAV_ANCS ? 96 : 32`**（`TeslaSerial.cpp:290-294`）⇒ 超長行成條丟掉（`:570`「too long, discarded」），sim 嘅注入欄要照呢條口徑出判詞，唔准假裝截短。

## 7. 源碼搵唔到 / 已停用嘅行為（無得模擬，須再查）

1. **Loading 環動畫**：NavIUI.h 舊註聲稱逐幀變角度，但源碼只建一次、從未改角度 ⇒ 靜態。
2. **哨兵真 trigger**：`sentryModeState` → 閃光**冇 wiring**；只可手動 `~SENT`。
3. **倒車測距**：raw76 冇欄位；R 檔只顯示車速，無距離雷達（radarValid 恆 false）。
4. **角距標記**：cornerRadar* 恆 false ⇒ 舊閘死碼；§115④ 已改由舵角觸發（唔再「永不顯示」）；§140 載體由「◀▶ label」換做自繪實心三角（ms22 冇呢兩粒 glyph，placeholder 空心方＝用家 R 檔相片見到的「兩個方型」）。
5. **限速牌**：`lim = -1` 停用。
6. **能耗條 / 驅動模式徽章**：`HUD_AUX_BADGES 0` 唔編譯。
7. **"CHARGING" 狀態字**：源碼冇此字串（只有 COMPLETE/STOPPED/HHMM LEFT）。
8. 【§S】**歌名／歌手／天氣／行程嘅專有名詞缺字**：`lv_font_cjk_*` 係**千字子集**（`tools/build_cjk_set.py --max 1200` ⇒ 字集 1317 粒＝領域詞 345＋語料高頻 855＋ASCII／符號 117，本倉語料覆蓋 **98.90%**（tokens 212,910；coverage 隨語料變，引用前先 `--dry-run` 重量）⇒ 實際焗落 **1306 粒／面**，剩低 11 粒俾 `--check-notdef` 剔走：`帧开当扫数旧时来档进远`——全部係本倉註解混入嘅**簡體碼位**，Noto Sans TC 對呢啲碼位回 `.notdef` 方框 ⇒ 剔除係正確行為，唔係漏焗），唔係全字庫 ⇒ 人名／歌名生僻字結構上會食 LVGL placeholder（1 px 空心方，同 §140 嗰類）。⚠ **實測邊啲會食框**（`tools/check_lv_font_cjk.py` 逐詞查 `tools/cjk_chars.txt`，2026-10-16）：藝人名幾乎全中——`林俊傑`／`周杰倫`／`王菲`／`鄧麗君`／`阿信` 五粒**一字都冇**，`奕迅` 冇；相反最普通嘅粵語高頻字照樣有漏：`屋`（返屋企）、`國`（國道）、`堵`（壅堵）。⇒ 「98.90%」係**語料詞頻覆蓋**，唔係「歌名安全」；判詞一律用 `check_lv_font_cjk.py "成句"`，唔准用覆蓋率反推。**冇固件側 fallback 可模擬**：固件唔逐字探測，sim 要做嘅係「同一份 glyph bitmap ⇒ 缺字就照樣唔畫得出」；唯一合法改進方向＝擴字集重新烘焙（`tools/build_cjk_set.py --max`），唔准喺 sim 度用系統字體代打（嗰個係假覆蓋）。⚠ 烘焙屬**可重跑**：同一條命令（見 `src/lv_font_cjk_16.c` 檔頭 `Opts:`）重跑 ⇒ 輸出逐位相同（glyphs=1306／bitmap=153,450 B／12 px 87,573 B），所以「改咗字集但冇重焗」呢種分岔喺本檔構造上睇到。⚠ 框嘅**尺寸**無真相：`lv_font_get_glyph_dsc_fmt_txt` 對 gid==0 直接 return false 兼唔碰 `dsc_out` ⇒ 實機畫幾闊係未初始化結構體嘅價值，枱架只能證「有框、佔零寬、位置唔郁」（`lvfont.ts:365-375`），所以 `dev/offscreen-smoke.js` 嗰格缺字判詞得一樣嘢講得：「唔准整行消失」。
9. 【§S】**G 球橫向符號／舵角刻度**：兩條都只有枱架證據（「舵角＋ ⇒ 點向右」），實車符號未對調取證 ⇒ sim 照抄固件口徑，唔准自己擰反（見 §3.24）。
10. 【§S】**AMS 真機 payload 形態**：`[AMS]` TLV 解析按 Apple 公開表（entity 0/2、attr 0..3）落，訂閱成咗但對方推乜只有實機先量得到 ⇒ 枱架三條 `~NAVA=／~HUDB=／~MEDIA=` 係**繞過 BLE**直接入同一個落快照函式（`NaviANCS.cpp:734`），所以 sim 面證唔到「協議有冇食到」呢一格；判詞係 `[ANCS]`/`[AMS]` 有冇行，唔係畫面有冇字。
11. **km↔mile 切換**：充電續航恆 "km"；主速恆 km/h；`unitIsMph` 只影響 FSD defer 啟發式（`eff_speed_75j`），唔影響顯示。
12. **警告文字膠囊**、**HK 車牌/斑馬線**：源碼冇。
13. **BMS 6 粒流水點**：註釋明文已取消（L3986）。
