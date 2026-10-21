# G-Force 粒子流（CyberStarfield）原理／代碼／設計 — 交俾外部 AI 分析版

> # ⚠⚠ 本檔全篇 **§172 作廢**（2026-10-21）⚠⚠
>
> 用家直令：「**賽博粒子流全面刪除，G force 改為 html 中的戰鬥機陀螺儀姿態環**」
> （規格書＝ `/Users/arpunpun/Downloads/esp32_466x466_g_force_hud.html` 嘅 `drawMode7AeroGyro()`）。
> 故 `src/CyberStarfield.{h,cpp}` **已從倉中刪除**、`HUD_CYBERSTAR` 閘同 `-cs`／`-cs-rdiag` 兩粒 env
> 一齊拆走；連帶 `tools/cs_field_port.py`（佢現讀 `src/CyberStarfield.h` 嘅常數）亦删；
> D 檔 G 視覺由 **`src/AeroGyro.{h,cpp}`** 接手。
> **現行規格請讀 [`docs/aero-gyro-tech-brief.md`](aero-gyro-tech-brief.md)。**
>
> 以下全文（含 §159／§171／§172 嗰幾輪調參、§173 交棒三條載體、§176「同樹重建 A/B」
> 同 **§175／§177 板級 `[CS]` 實數表**）保留只做一件事：**留返「透視徑向場→平行剪切場點解改口徑、
> 又點解成條場最後俾刪」嘅量法記錄**——§0b 三條根連量法、§7.x 三圈板級判詞全部係用家實車判詞＋
> 參考圖像素級測量得出，唔係审美偏好，之後再改任何「粒子／姿態」形態都應該先睇呢套量法。
> 但裏面所有代碼節錄、`#define` 名、函數名（`cs_dot_tier`／`cs_foot_y`／`updateTelemetry` 嗰套）、
> `CsGPMirror`／`cs_mirror_vs_firmware()` 鏡像閘、`starfield_demo` 劇本、`[cs158]`／`[CS]` 判詞行同
> `-cs` env **喺今日嘅倉構造上已經唔存在** ⇒ 唔准照本檔改碼，亦唔准引用本檔數字做判詞；
> 尤其 **§172／§173 嗰兩組 `CS_FLOW_*`／`CS_FADE_STEP_PER_S` 旋鈕唔再係「板上現況」**。
> 工具側同步：V2 已改食 `AgGPMirror`／`ag_mirror_vs_firmware()`，inject 已改食 `gyro_demo`，
> `[SWITCH]` 交棒載體由 `cs=` 改名 `ag=`（§173 嘅 `CS_FADE_STEP_PER_S` 8→32 加速**冇俾繼承** ⇒
> 2.0 s 淡入重新開返「交棒 delay」呢條假設，判詞見 `docs/aero-gyro-tech-brief.md` §10）。
> 唯留嘅係口徑級嘢：三口徑分工（一個來源只推一樣嘢）、self-erase 憑證回放、
> 推送治理（X 恆 0..465）、鐵律 2／4／5——呢四條 AeroGyro 全部照用。⚠ **§159 嗰半段唔算「隨場刪除」**：
> 「raw76 真值優先＋推算兜底」係用家已板級簽收嘅訊號鏈，而姿態環食嘅正係同一套 tic ⇒
> 本批將 NaviUI 餵方段同一次取大仲裁**原樣繼承俾 AeroGyro**（新 `AG_FB_MIN_Q8`／`AG_FB_MIN_SPEED_KMH`，
> 判詞見 `docs/aero-gyro-tech-brief.md` §3.2 連 host 閘⑥b）。

> 本文件係**自包含**技術簡述：冇 repo 都得分析。代碼節錄自 2026-10-21 嘅 `origin/master`
> （§159 `fafb6b0`、§170 `16f9d2c`、§173–§175 `7e57399`、§176 鏡像尾數 `3a04790` 全部已入倉）；
> **板上而家嘅映像＝`[env:esp32-s3-devkitc-1-charge]`，星場代碼逐字等於 `3a04790` 嗰棵樹**
> （§176 用「同樹重建 A/B」證明板上映像同本樹零代碼差異；判據係**位元組偏移差集＋RAM/Flash 字節數**，
> 唔係 sha256——同樹兩次重建本来就有 65 B 差在時間戳／尾端摘要位）。
> ⚠ 呢段「本地落后／以 origin-master 為準」嘅警告寫落嗰時本檔仲有代碼可改；§172 之後
> `src/CyberStarfield.*` 已刪除 ⇒ 呢條回歸路構造上唔存在，改星場嘅選項已經冇咗。
> 本檔**已入倉**部分＝§158d／§159／§172／§173 全部文字帳（§0／§0c／§2.1／§2.2／§2.4／§3.2～§3.9／
> §4.2／§6／§7.1b／§7.1c／§7.1d／§7.2／§7.4／§8／§9／§10）；**本次新增**＝§7.5（2026-10-21 板級實數）
> ＋九處指向（檔頭／§5.3 取證欄語義／§6 標題／§7.2 開頭／§7.4 標題＋狀態帳／§8.1 三粒掣／§8.4 恒動底／
> §8.8 殭屍欄／§8.10 第二粒板樣本），
> **行號一律唔用**——錨點全部係 `#define` 名／
> 函數段名／分支名（§163⑤ 口徑：行號隨後續改動漂移，段名先係穩定錨點）。
> 版本脈絡：§148–§155 彗星／深度映射／自擦除閉環 → §156 連續丝長＋三段 → §157 城市斜率
> → **§158 幾何改口徑：透視徑向場成條作廢，改「平行剪切場」（warp rain）**
> → §158d 圆點尺寸三帶（用同一粒 `dq` 補返「快嘅大粒、慢嘅細粒」，拉丝形態零改動）
> → **§159 用家實車三條判詞收口：G 來源改成「raw76 真值優先＋推算兜底」、流速由恆正改做
> 帶號向量（落煞＝成場向上掃）、丝長由「只食縱向」改食「合矢量」 |G|、剪切由「只傾斜」升級做
> 成場 X 速度分量、圓點三帶加大一檔＋帶界落調** → §171 向心場 `cf_polar` 位移修正＋刪呼吸環 →
> **§172 星場流速恆動底 40→100 px/s**（用家板上判詞「沒有 G force 只會輕微移動」；呢一條**係調參**，
> 但佢有量出来嘅病灶：0 G、40 km/h 每推送幀位移 3.84 px（泊車 1.32 px）&lt; 圆點本身 5 px
> ⇒ 構造上「睇唔到方向」）→ **§173 P→D 交棒 delay 三條載體＋`CS_FADE_STEP_PER_S` 8→32**
> → §174／§175（充電餘時字串／上限刻記退場，星場零涉及）→ §176（鏡像尾數，固件星場代碼零差異）
> → **本次 §7.5：§159＋§172＋§173 嘅星場常數第一次落板，`starfield_demo` 一圈 51 條 `[CS]` 全部
> 同 `[cs158]` 現算預測對住**（板級收口四條判詞嘅「串口一半」）。
> §158 嘅**根據**係用家實機判詞＋兩張參考圖像素級測量，唔係審美偏好（判詞見 §0b）；
> §159 嘅根據同樣係實車判詞三條（見 §0c），**唔係調參**。
> 舊 §156/§157 文書中「消失點偏移／z 投影／徑向拉絲」全部作廢，**喺本檔唔再存在**；
> §157 唯一原樣搬過嚟嘅係**折線形狀**（而家用家判詞「城市中 0–60 都會緩速」換嚟嘅斜率工作點）。
> 模組：`src/CyberStarfield.h`／`.cpp`；接線：`src/main.cpp`、`src/NaviUI.cpp`。
> 編譯閘：`HUD_CYBERSTAR`（**預設 0 ⇒ 出貨映像零 footprint**）；枱架 env：`-cs`、`-cs-rdiag`。
> 鏡像：`tools/hud_simulator_v2.py::CsGPMirror`（物理鏡像）＋ `cs_mirror_vs_firmware()`
> （逐格對帳閘，§159 起連 `src/NaviUI` 嘅**兜底餵口**常數一並對帳）＋
> `cs_fallback_tics()`（餵口鏡像：Δv/Δt ＋ v²·tanδ/L）；
> 枱架行程：`tools/inject_scenarios.py starfield_demo`（`[cs158]` 判詞行，§159 加 ⑦b 純橫向格）。

---

## 0. 一句定義 ＋ 你要遵守嘅硬約束

**定義（§158 幾何 ＋ §159 口徑）**：Tesla HUD（466×466 圓形 AMOLED）D 檔全螢幕背景星場。場係
**平行剪切場**：粒子由盤頂／盤底外面入場、跟縱向 G 嘅**反號**掃（加速＝向下、落煞＝向上；
唔係由中心爆出去）。**一條來源只准推一樣嘢**（§159 把「一樣嘢」講到最細：方向同大小分開計）：

| 來源 | 只推 | 唔准推 |
|---|---|---|
| 車速 `car.speed` | **流速大小** flow px/s（掃幾快）＋餵 §2.4 兜底推算（Δv/Δt、v²·tanδ/L）與 `CS_FB_MIN_SPEED_KMH` 閘 | 丝長（§158 削除嘅速度加性底，見 §0b 根三）；Y 方向（方向歸縱向 G 反號） |
| 縱向 G（帶號） | **流速方向** `flow_sgn`（行 G 嘅反方向）＋**流速大小加成**（食 \|G\|）＋熱表**方向閘**（`CS_HOT_ON_POS_G`）＋丝長（經合矢量） | 丝長唔准食符號（\|G\| 先入長）；唔准再拖慢成「冇郁」 |
| 橫向 G | **剪切** shear（丝越長越斜）**＋成場 X 速度分量**（`x += \|dy\|·shear/256`，§159）＋丝長（經合矢量） | X 唔准食 sgn（煞車橫漂唔准反號）；唔准偏移消失點（概念已連透視刪走） |
| 合矢量 `\|G\|`（§159） | **丝長** sf px（0 G ⇒ 圓點）＋**熱表門檻**（`CS_HOT_MIN_Q8` 而家食呢粒） | 唔准 `sqrt`／唔准落浮點 ⇒ 八角形近似 `max + (min>>CS_G_MAG_SHIFT)` |
| 逐粒深度 `dq` | 快／長／粗／亮＋**圆點大細**（§158d，§159 三帶加大）五樣單調同向 | 唔准為五樣各開一條旋鈕；大細只准做**離散三帶**，唔准由距離連續推尺度（那係已刪走的透視投影） |

**硬約束（違反任何一條，提案直接作廢，唔使分析）**：
1. 唔准改 LVGL 源碼（本倉鐵律）。
2. 每幀迴圈內唔准出現 float／`sin`／`cos`／`sqrt`／浮點除法；全程 Q8.8 定點＋整數除法。
3. 唔准 `malloc`／動態容器；池係 `DRAM_ATTR` 靜態編譯期常數。
4. 距離判定一律**平方比較**（`dx*dx+dy*dy` vs `R²`）；色彩一律**查表實色**，唔准 alpha／RMW。
5. 一切直寫推送 **X 必須 0..465 全寬，只准 Y 收窄**（§106g／§106h 實證：partial-X 窗口喺
   CO5300 會產生黑凹口）。
6. 唔准為本模組另開第二條推送路（必復用同一對 `hudRingFb`／`hudRingPushRect`）。
7. 唔准喺模組內砌第二份物理／第二份 cache 寫回口徑（判據只准有一份；取證 getter 只准包裝）。
8. 任何性能／視覺結論必須附**可量測判詞**（串口行 ＋ 對照 env ＋ 鏡像斷言），唔准「目測應該冇事」。

---

## 0b. §158 點解要改幾何（先講證據，因為呢條係本檔最大嘅口徑翻轉）

用家實機判詞（`-cs` 映像、D 檔行車）：
> 「在螢幕上看，粒子流幾乎冇『由中心向外加速爆射穿梭（Warp Speed）』嘅流動感，反而好似
> 一張**固定嘅放射狀圖案**跟著中心消失點做整體嘅左右／上下平移（只感覺中心在偏移）。」

兩張參考圖（用家口徑「我期待嘅賽博粒子流係咁嘅」）：111 km/h @ 0 G ＝**青色圓點場**；
160 km/h @ +1.35 G ＝**紅色平行豈列长丝**（逐粒長短有散布、全部偏垂直 ~2.4°）。

三條根，全部用**可量化對照**定案（唔係眼見）：

| # | 診斷 | 量法 | 數 |
|---|---|---|---|
| 根一 | 徑向場本身就係「放射圖案」 | 鏡像逐粒 `corr(丝長, 距中心半徑)` | 舊徑向模型 **+0.92**（丝長∝半徑 ⇒ 構造上就係放射圖案）；參考圖 **+0.09** ⇒ 參考目標唔係透視徑向場 |
| 根二 | 「跟住消失點平移」係第二幾何 | 舊模型同時有「成場幾何平移（消失點偏移）」＋「逐粒徑向 outward」兩條郁嘅嘢 | 平行場**本身已經係平移** ⇒ 冇第二個幾何俾佢跟住郁，呢條賬構造上消失（唔係調參調走） |
| 根三 | 0 G 都有丝 ⇒「油門→拉丝」無從分辨（兩邊都冇講到，鏡像先捉到） | 舊 `CS_STREAK_V_SHIFT` 條**速度加性底**：巡航 len p50 | 實測 **22 px**（0 G 已拉丝）；舊版屏上永遠係嗰舊放射图案。參考圖 0 G 係**純圓點** |

⇒ 本版三刀：① **刪透視投影**（`z_q8`／`CS_FOCAL_Q8`／`CS_Z_NEAR/FAR`／反推出生半徑／消失點偏移
`CS_VP_*_GAIN` 成條路徑移除）；② **流速只食車速**、**丝長只食 |G|**（0 G ⇒ 圓點）；
③ 彎道用整數**剪切**取代偏移。連帶效應：中央禁區 `CS_R_IN` 20→**0**（平行場冇輻射中心，
「防中心過曝」呢條存在理由一齊消失，參考圖 r<60 係有點嘅）——環帶外沿閘照留，
閱讀區保護全部交俾「黑像素先寫」閘（即 §1 嘅閘②）。
⚠ ②嘅「只」字由 **§159 收窄**（用家實車判詞②③，見 §0c）：流速嘅**大小**加返 |縱向 G| 加成、
**方向**改食縱向 G 反號；丝長由「只食縱向」改食**合矢量** |G|。①③ 兩刀嘅立論一字冇改。

---

## 0c. §159 點解要改來源／方向／門檻（用家上車後第一批，三條全部有根）

用家實車判詞（`-cs` 映像、真車行車，2026-10-19／20）：
> ①「粒子太細要加大」
> ②「只有向前加速有 G force 反應，粒子應該係 G force 嘅**反方向**移動」
> ③「加強輕微 G force 嘅效果，例如一般在 20–30 km/h 轉彎，目前完全睇唔到任何效果」

四條根，逐條可對數（唔係眼見）：

| # | 判詞 | 根（讀代碼實名） | §159 修法 | 量法／實數 |
|---|---|---|---|---|
| 根一 | ②「得向前有反應」 | (a) `flow` 構造上**恆正**（舊檔頭白紙黑字寫「flow 恆正 ⇒ 只可能由底邊出場」）⇒ 落煞／回收只係「稍微慢咗＋轉熱表」，方向一字冇改；(b) 場**只**食 raw76 `accelLongitudinal/accelLateral`，而橫向嗰欄喺實車好可能恆近零（÷30 刻度得一日單樣本＝§8.1 懸案） | (a) 流速改做**帶號向量**：`flow_sgn = (g_lon<0)?−1:+1`、`y += sgn·\|dy\|`，下限改食 `\|vy\|`；(b) 新增**推算兜底餵口**（§2.4），仲裁＝一次取大、唔准相加／平均 | 枱架 `CsGPMirror`：−19 tic（實車回收真值）⇒ `vy=−153.2 px/s`（向上掃）同 `+19` 嘅 `\|vy\|` 對稱＝15360 Q8；旧版呢度 sgn 恆 +1 |
| 根二 | ③「20–30 km/h 轉彎冇反應」 | **三條串埋一齊**先至「完全睇唔到」：(i) 橫 G 入唔到丝長（旧版丝長只食縱向）；(ii) sf=0 時全場圓點，圓點被斜切構造上睇唔到（剪切需要有丝先睇得見）；(iii) 熱表門檻 32 q8＝0.125 G，城市彎道（+4 tic≈0.13 G）啱啱卡喺門檻外 | 丝長改食**合矢量** \|G\|；`CS_LEN_K1` 46→**60**（低段加敏 ≈30%）；`CS_TILT_K` 90→**140**（≈55%）；`CS_HOT_MIN_Q8` 32→**16**（食合矢量）；再加兜底橫向（v²·tanδ/L）令 raw76 恆零都有數 | inject `[cs158] ⑦b`（v=25、rl=0、rr=+4）⇒ sf **7 px**（旧 0）＋shear −18/256（≈−4°）＋熱表；閘 7a' 釘死 `g_lon_q8==0` |
| 根三 | ①「粒子太細」 | §158d 三帶實算外接高 2/4/6 px，近帶喺屏上得 6 粒 ⇒「大粒」喺屏上偏稀＝用家讀成「全部一樣細」 | 三帶加大一檔（3×3／5×5／5×5＋四支暗暈臂＝外接 7×7）＋帶界 256/512→**192/384**（近帶**池** span 25.1%→**50.1%**）。⚠「密度」呢條拍板嘅落刀點係**帶界**，唔係池粒數：`CS_MAX_PARTICLES` 52 一字冇改（§158 校住參考圖 33 粒／屏，改粒數會連 ink 賬一齊郁＝違反單變量）；`CS_DOT_CORE_BOOST` 判據由 `lw != 0` 改做 **t ≥ 2**（而家 t=0／t=1 都係無核心實心盒，食抬級會令「最遠嗰一粒」變全場最亮＝深度判詞反轉）；⚠ **本批新舊實測對唔返嘅嗰筆要老實記**：池 50.1% ≠ 屏上佔比，屏上仲要食停留時間 ⇒ 端口 ①b 實測屏上 遠/中/近 = 8.5/12.8/**11.2** 粒（§158d 舊版近帶 3 粒 → §159 **11 粒**：加敏有效，但離「期望 26」好遠，嗰個 26 構造上落唔到屏，見 §8.7；⚠ 3 粒嗰數出自**一次性**端口 `/tmp/cs158/fw158.py`（冇入倉、計法係「按 dq 分帶數屏上」），同 ①b 同口徑但唔係同一份代碼 ⇒ 呢條對比算**同向旁證**，唔算逐位對帳）| V2 閘 7d：三帶全部 reachable＋無一帶少過 10%＋近帶 ≥40%（**池 span** 實算 12.5/37.4/50.1）＋`li(far,0) < li(mid,0) < li(near,BOOST)`；屏上計數由 `tools/cs_field_port.py` gate ①b 出（每幀食 `pdrawn` 憑證，唔食 `visible`）| 
| 根四 | ②③ 共用嘅**符號**未收口 | 落屏方向有兩粒旋鈕：`CS_LAT_SIGN`（橫向 G → 斜度同 vx 嘅符號）同 `CS_ACCEL_LON_SIGN/LAT_SIGN`（raw76 → 場嘅符號）。用家口徑「粒子行 G 嘅反方向」先係**唯一**已拍板嘅一條 | 出廠 `CS_LAT_SIGN = −1`（右彎＝橫 G＋ ⇒ 場向左飄＋丝向右斜）；符號改唔到串口 ⇒ 呢條一定要重燒先答到 | 板級 `[CS]` rr=/er= 對帳（§7.2）；枱架閘 6 釘「對稱＋鉗位＋**煞車唔准反 X**」 |

⚠ 本批**冇動**嘅三條立論：`CS_R_IN = 0`（平行場）、黑像素先寫閘、§152 self-erase 閉環。
⚠ §159 新帶嚟嘅**推送賬代價**要老實講：每粒行 footprint **+1 行**（三帶 2/4/6 → 3/5/7）、
X 由「恆定」改做「每幀累積」，但 X 一律全寬 0..465（鐵律 5）⇒ 推送行數賬只喺 Y，構造上冇多一行。

---

## 1. 點解要呢個架構（本倉用實證換嚟嘅前提，§158 冇動呢一段）

| 事實 | 數值／出處 |
|---|---|
| 面板 | CO5300 466×466 RGB565 圓屏，QSPI 4-line @80 MHz |
| LVGL | 8.3.11，`full_refresh=1` ⇒ **任何一次 invalidate = 整屏 466×466 重組＋推送** |
| 整屏幀成本 | 實測 111–136 ms/幀（≈7–9 fps），§134／§140 枱架實測 |
| 推送模型 | ≈0.06 ms/行（§131），全屏 466 行 ≈ 28 ms 純匯流排 |
| 物件路之死 | 「1 粒全屏物件＋`DRAW_MAIN` 回調」每幀 invalidate 全屏 ⇒ ~116 ms/幀（§106／§122 充電環舊路徑死因）|
| 每粒子一物件 | 撐爆物件樹＋排版 ⇒ 直接否決 |

⇒ 本模組採**複寫路徑（fb 直寫）**：
- 有幀上屏時：搭 LVGL flush 順風車，喺 `flush_cb` 嘅「行距 466 切片」上直接改像素（`CyberStarfield::composite`，零額外推送）；
- 冇幀上屏（閒置幀）時：`CyberStarfield::present()` 自己用環直寫 API 推一條全寬 Y 帶（`CS_PUSH_MIN_MS` 節流 ≈30 Hz）。

**前景安全雙閘＋自擦除閉環**（誰先誰後都有意義，三條都要守）：
- ① 環帶外沿閘：`cs_in_band()` 平方比較，`r² > CS_R_OUT²`（226²）唔寫；§158 起 `CS_R_IN2 == 0`
  ⇒ 只剩外沿，但**判據形式唔准開第二份**（中央閱讀區保護全部由②承擔）；
- ② 黑像素先寫：目標 `*px != 0` ⇒ 跳過。AMOLED 背景恆黑，前景任何墨（數字／弧／環軌跡／光毯／徽章）
  落筆後必非黑 ⇒ 呢條先係「粒子永遠喺最底」嘅**真正載體**（讀取＋條件寫入，唔係 alpha 混合，鐵律 4）；
- ③ §152 self-erase：`hudRingFb()` 返回嘅 shadow 係**持久鏡像**（LVGL 只重繪髒區），舊星像素冇人清，
  而②又令新星畫唔過舊星頭上 ⇒「條碼堆積」係構造問題、唔係調參問題。
  每幀繪畫前先把「上幀**實際寫入**嘅一筆」逐像素擦回 0（條件 `*px == 上幀復原色`，精確匹配，§4.3）；
  推送帶＝「待擦 ∪ 待畫」聯集（`cs_active_band()`）；退 D 檔（`level→0`）照推一次把殘影擦清。

---

## 2. 訊號來源與刻度（含懸案）

### 2.1 來源鏈（錨點用符號，唔用行號）
```
raw76 車況幀
  → Raw76Codec：欄位註冊表 `X(accelLongitudinal, 432, 8, true)` ／ `X(accelLateral, 440, 8, true)`
  → Raw76Codec：`snap.accelLongitudinal = int8_t(vdfGetS(...))`（有號 8-bit tic）
  → Raw76Codec：`car.accelLongitudinal = s.accelLongitudinal`
  → NaviUI::update() 段尾（本模組**全倉唯一**呼叫點，同 gmeter 同一個 tick）：
       CyberStarfield::updateTelemetry((uint16_t)car.speed, (uint8_t)car.gear, now,
                                       car.accelLongitudinal, car.accelLateral);
       CyberStarfield::present(now);
```
兩欄係 **int8 tic**（±127）。§149 之前模組曾用 Δv/Δt 同 `v²·tanδ/L` 推算 ⇒ 成條由**模組內**刪除；
§159 把同一組式**搬返去呼叫端**（`NaviUI` 星場段，即 §2.4 嘅兜底餵口），模組本體照舊
**冇自己嘅第二份物理**（硬約束 7）：`CyberStarfield` 只收「兩粒 int8 tic 輸入 ＋ 一條取大仲裁」，
零 `tanf`、零 Δv 狀態。
⚠ 呼叫順序係接線口徑：**先 `set_g_fallback()` 後 `updateTelemetry()`**（仲裁喺 update 每幀一次）。

### 2.2 刻度（÷30 ≈ G）
```c
// CyberStarfield.h：CS_ACCEL_NUM_Q8 / CS_ACCEL_DEN / CS_G_CEIL_Q8 / CS_FB_MIN_Q8
#define CS_ACCEL_NUM_Q8 128           // raw·128/15 ≡ raw/30 G
#define CS_ACCEL_DEN    15
#define CS_G_CEIL_Q8    768           // ±3.0 G 鉗位（raw ±127 ⇒ 理論 ±4.2 G）
#define CS_FB_MIN_Q8      8           // 仲裁閘：|raw76 g_q8| ≤ 呢格（≈0.03 G）⇒ 食兜底
#define CS_ACCEL_LON_SIGN (+1)       // ⚠ 未收口 A/B：raw76 縱向落屏符號（只食 raw76）
#define CS_ACCEL_LAT_SIGN (+1)       // ⚠ 未收口 A/B：raw76 橫向落屏符號（只食 raw76）
```
```cpp
// CyberStarfield::updateTelemetry（§149 訊號衛生 ＋ §159 一次取大仲裁）
const int32_t raw_lon_q8 = cs_clampi(((int32_t)(accel_lon * CS_ACCEL_LON_SIGN) * CS_ACCEL_NUM_Q8)
                                     / CS_ACCEL_DEN, -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
const int32_t raw_lat_q8 = cs_clampi(((int32_t)(accel_lat * CS_ACCEL_LAT_SIGN) * CS_ACCEL_NUM_Q8)
                                     / CS_ACCEL_DEN, -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
const int32_t fb_lon_q8  = cs_clampi(((int32_t)s_fb_lon * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                      -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
const int32_t fb_lat_q8  = cs_clampi(((int32_t)s_fb_lat * CS_ACCEL_NUM_Q8) / CS_ACCEL_DEN,
                                      -CS_G_CEIL_Q8, CS_G_CEIL_Q8);
//   一次取大：raw 有數（≥ 閘）⇒ 真值優先；raw 冇數而兜底又細過 raw ⇒ 照用 raw
//   ⇒ eff ∈ {raw, fb}，構造上唔會係第三個數（唔准相加＝雙重計數、唔准平均＝拖慢跟手）
const int32_t al_r = (raw_lon_q8 < 0) ? -raw_lon_q8 : raw_lon_q8;
const int32_t al_f = (fb_lon_q8  < 0) ? -fb_lon_q8  : fb_lon_q8;
const int32_t aa_r = (raw_lat_q8 < 0) ? -raw_lat_q8 : raw_lat_q8;
const int32_t aa_f = (fb_lat_q8  < 0) ? -fb_lat_q8  : fb_lat_q8;
s_eff_lon_q8 = (al_r >= CS_FB_MIN_Q8 || al_f <= al_r) ? raw_lon_q8 : fb_lon_q8;
s_eff_lat_q8 = (aa_r >= CS_FB_MIN_Q8 || aa_f <= aa_r) ? raw_lat_q8 : fb_lat_q8;
const int32_t lon_target_q8 = s_eff_lon_q8;      // 之後 EMA／熱表保持窗全部食仲裁**之後**嘅數
const int32_t lat_raw_q8    = s_eff_lat_q8;
```
⚠ 兩粒 `CS_ACCEL_*_SIGN` **只食 raw76、唔食兜底**（兜底嘅語義喺餵方已定義：縱向正＝加速、
橫向正＝向右彎）⇒ 實車校符號只准郁呢兩粒，唔准郁餵方。
**刻度依據只有 2026-10-10 一日實車單樣本**（`Raw76Codec` 胎壓／加速度段原註）：
> 縱向在加速/動能回收時約在 +25 ~ −19 之間跳動；橫向過彎時約在 ±17 之間跳動。
> 可除以常數 30 來模擬 0.X G（例如 +25/30 ≈ +0.83G 加速）。

⇒ 常用換算（`g_q8 = raw·128/15`，C 向零截斷；**`sf` ＝深度 1.0 時嘅丝長 px，§159 起佢食「合矢量」
|G| ＝ `max + (min>>CS_G_MAG_SHIFT)`，唔再食單軸**）：

| raw tic | G | g_q8 | §159 下呢一格有乜（`sf`／色／流速）|
|---|---|---|---|
| 0 | 0 | 0 | `sf=0` ⇒ **全場圓點**（`CS_DOT_LEN=2` 以下走 dot 分支）；色＝青表；**三帶大細 3/5/7 px**（帶界 192/384 ⇒ 近帶佔**池**跨度 50.1%、佔**屏上** 34.5%，兩條數唔准混，見 §0c 根三／§8.7）；流速 `\|vy\| = 100 px/s` 恆動（§172：40→100；`flow_sgn=+1` ⇒ 向下）|
| +4 | ≈0.13 | 34 | `sf = 34·60>>8 = 7` px（§158 呢度 6）；`34 ≥ CS_HOT_MIN_Q8(16)` ⇒ **食熱表**（⚠ §8.3 懸案加劇）|
| +8 | ≈0.25 | 68 | 轉折點 `CS_LEN_KNEE_Q8=64` 之上 ⇒ `sf = (64·60 + 4·11)>>8 = 15` |
| +25 | ≈0.83 | 213 | 倉內「日常加速」參考值 ⇒ `sf = (3840 + 149·11)>>8 = 21` |
| +41 | ≈1.35 | 349 | **參考圖檔** ⇒ `sf = (3840 + 285·11)>>8 = 27` px（近粒 `27·640>>8 = 67`）|
| +90（鉗 768）| 3.0 | 768 | `sf = (3840 + 704·11)>>8 = 45` ⇒ **`CS_LEN_MAX=72` 未頂死，留頭份**（近粒 45·640>>8=112 ⇒ 鉗到 72）|
| −19 | ≈−0.63 | −162 | `\|G\|` 食 ⇒ `sf = (3840 + 98·11)>>8 = 19`；⚠ **§159 判詞②主格**：`flow_sgn=−1` ⇒ `vy=−232 px/s`＝成場**向上**掃（旧版呢度只係「慢咗」；§172 抬底之後呢格 153.2→232.2）|
| 橫 ±17 | ≈±0.57 | ±145 | 橫向常見值 ⇒ 剪切 `shear_q8 = −(145·140>>8) = −79` ⇒ **17.2°**（§158：11.1°）＋**橫漂**＝`\|dy\|·79/256` px/px（即半速）|
| 橫 ±4（rl=0）| ≈±0.13 | ±34 | ⚠ **判詞③正檔**（25 km/h 城市彎）⇒ `sf=7`＋`shear=−18`（4°）＋熱表；§158 呢度三樣全部＝0／冇 ⇒「完全睇唔到」嘅實數根據 |
| ±127 | ≈±4.2 | ±768（鉗位）| 訊號衛生上限；剪切鉗 `CS_TILT_MAX=128`（±0.5 px/px ≈26.6°）|

（呢張表唔係人眼抄手：`hud_simulator_v2.py` 用同一組常數逐格斷言（§159 新閘 **5b** 仲裁四條、
**5c** 餵口五條、**6** 剪切＋「煞車唔准反 X」、**7/7a'/7b/7c** 向量流速＋合矢量丝長、**7d** 三帶、
**8** 退場歸零），`inject_scenarios --selfcheck` 閘 ⑧ 再委託 `cs_mirror_vs_firmware()` 對帳
（§159 起 `compared=` 50 格，連 `src/NaviUI` 六粒餵口常數）⇒ 固件郁一粒而鏡像冇跟，selfcheck 即報。）

### 2.4 §159 推算兜底餵口（`NaviUI` 星場段，唔喺模組內）

用家實車判詞②「只有向前加速有反應」＋③「20–30 km/h 轉彎冇反應」指向同一件事：**raw76 橫向
嗰欄喺實車好可能構造上近零**（刻度得一日單樣本＝§8.1 懸案，板未答）。所以本批將 §149 刪咗嘅
兩條推算式**搬返去呼叫端**，做成一個「餵口」，由模組做一次取大仲裁（§2.2）。
⚠ 呢度就係紅線 8 本次最易漏嘅一格：**餵口有代碼、冇鏡像 ⇒ 判詞③喺枱架構造上無法驗**。
故 `tools/hud_simulator_v2.py` 有 `cs_fallback_state()`／`cs_fallback_tics()` 逐行鏡像，
`cs_mirror_vs_firmware()` 連 `src/NaviUI.h`／`.cpp` 嘅六粒常數一齊對帳。

```cpp
// NaviUI.cpp `#if HUD_CYBERSTAR` 段（全倉唯一餵口；之後先 call updateTelemetry）
//  縱向＝Δv/Δt「衝量」：車速欄係整數 km/h ⇒ 天生唔連續，所以要帶新鮮期
//    tic = G·30 = (Δv/3.6)/(dt/1000·9.81)·30 = Δv·849.1/dt ⇒ 整數式 Δv·849/dt（截斷誤差 0.01% 級）
if ((int)car.speed != s_cs_fb_v_prev) {
    uint32_t dtv = now - s_cs_fb_v_seen_ms;
    if (dtv >= GM_MIN_DT_MS && dtv <= GM_MAX_DT_MS) {
        int32_t tic = ((int32_t)car.speed - s_cs_fb_v_prev) * 849 / (int32_t)dtv;   // 鉗 ±127
        s_cs_fb_lon = (int8_t)tic;  s_cs_fb_lon_ms = now;
    } else if (dtv > GM_MAX_DT_MS) { s_cs_fb_lon_ms = 0; }   // 陳舊對：寧可冇數，唔造假 G
    s_cs_fb_v_prev = (int)car.speed;  s_cs_fb_v_seen_ms = now;
}
if (now - s_cs_fb_lon_ms >= GM_SAMPLE_HOLD_MS) { s_cs_fb_lon = 0; ... }  // 衝量退場：一次 Δv 唔准講成持續 G

//  橫向＝v²·tanδ/L：連續量 ⇒ 每幀算（⚠ 唔准用「舵角有冇變化」判新唔新鮮，穩態彎舵角恆定照樣有數）
float steer = clamp(car.steeringAngle, ±FSD_STEER_CEIL_DEG);            // 訊號衛生（借用，唔碰光毯幾何）
float g_lat = v_mps² · tanf((steer/GM_STEER_RATIO)·π/180) / (GM_WHEELBASE_M·9.81);
g_lat = clamp(g_lat, ±3.0f);                                            // 同 CS_G_CEIL_Q8 同寬 ⇒ tic ≤ 90
s_cs_fb_lat = (car.speed < CS_FB_MIN_SPEED_KMH) ? 0 : (int8_t)(g_lat * 30.0f);
```

三條口徑要一齊記：
1. **符語義喺餵方定死**：縱向正＝加速、橫向正＝向右彎；星場唔再反號（反號只准落 `CS_LAT_SIGN`）。
2. **非 D 檔 ⇒ 全部歸零＋釋放樣本**：下次入場由「冇推算值」起手，唔准帶住上一段行程嘅陳舊 Δv
   （§141 登記過「跨隱藏期陳舊值」呢類陷阱；V2 閘 5c 第五條直接釘 `state == fresh`）。
3. **唔准喺模組內重砌**：`CS_FB_MIN_SPEED_KMH` 只准喺餵方讀；`CyberStarfield.cpp` 零 `tanf`
   （鐵律 2）。同一組 `GM_MIN_DT_MS`／`GM_MAX_DT_MS`／`GM_SAMPLE_HOLD_MS`／`GM_STEER_RATIO`／
   `GM_WHEELBASE_M`／`FSD_STEER_CEIL_DEG` 係 §S G 球／光毯用過嘅**同一條物理式**，本批復用、
   唔砌第二份（`GM_STEER_RATIO`／`GM_WHEELBASE_M`／`GM_SAMPLE_HOLD_MS`／`GM_MIN_DT_MS`／
   `GM_MAX_DT_MS` 喺 `NaviUI.h` G 球段，`FSD_STEER_CEIL_DEG` 喺 `NaviUI.cpp` 光毯段，六粒全部
   **冇 `#if` 保護** ⇒ 借用唔會執咗；`cs_mirror_vs_firmware()` 用**逐名正則**抽出，唔准抄值）。

實數（枱架現 probe；閘 5c 斷言嘅係「>15／==0／同 fresh 一致」呢類方向性判據，唔准把下面呢啲值
當第二份真相）：25 km/h 滿舵 360° ⇒ `fb_lat = 35 tic`（≈1.17 G）；19 km/h ⇒ **0**（`CS_FB_MIN_SPEED_KMH`）；
20 km/h ⇒ 22（閘啱好過咗）；Δv＝+10 km/h 用 100 ms ⇒ `fb_lon = 84 tic`（≈2.8 G——int km/h 欄嘅代價，
所以衝量一定帶新鮮期）；過咗 `GM_SAMPLE_HOLD_MS` ⇒ 縱向歸零；非 D ⇒ 五隻 static 全清。

### 2.3 速度／檔位
- `car.speed` 單位係 **km/h**（`TeslaSerial.h` 欄註）。
- `car.gear` 係字元 `'D'/'P'/'R'/'N'`；固件檔位仲裁（`TeslaSerial::ingestRaw76` 檔位段）：raw code 4 ⇒ `'D'`，
  而 **raw P 但 speed>0 ⇒ 修正成 `'D'`**（`OVR-SPEED` 分支），`HOLD` 時亦 ⇒ `'D'`。
- 本模組入場條件只有一句：`want_on = (gear == 'D')` ⇒ HOLD／低速蠕行都會入場（呢條係用家拍板，唔係 bug）。

---

## 3. 每幀管線（`updateTelemetry`，逐段）

呼叫點：**全倉唯一**一处（`NaviUI::update()` 段尾 `#if HUD_CYBERSTAR` 段），之後即刻
`CyberStarfield::present(now)`。本函數**只推幾何，唔碰 framebuffer**（寫入由
`composite`／`present` 兩條路負責）。

### 3.1 dt ＋幀號
```cpp
uint32_t dt = (s_last_now_ms == 0) ? 16u : (uint32_t)(now_ms - s_last_now_ms);
s_last_now_ms = now_ms;
s_frame_id++;                          // §152：self-erase 判「同幀唔准重擦」
dt = cs_clampi((int)dt, 8, 250);       // 幀距鉗位（同 §106 環口徑）
```
⚠ `cs_clampi((int)dt, 8, 250)` 呢兩個字面值就係 `CS_FRAME_DT_MIN/MAX` 嘅鏡像來源——
`cs_mirror_vs_firmware()` 係用正則由 `.cpp` 嗰條 literal 抽出嚟（呢度冇第二份常數可抄）。

### 3.2 淡入／淡出（唔准 alpha 混合 ⇒ LUT 上限逐級收）
```cpp
const bool want_on = (gear == 'D');
if (want_on) { if (s_level < CS_LEVELS) { static uint32_t acc = 0; acc += dt;
            while (acc >= 1000u / CS_FADE_STEP_PER_S && s_level < CS_LEVELS) {
                acc -= 1000u / CS_FADE_STEP_PER_S; s_level++; } } }
else if (s_level > 0) { static uint32_t acc_off = 0; acc_off += dt;
            while (acc_off >= 1000u / CS_FADE_STEP_PER_S && s_level > 0) {
                acc_off -= 1000u / CS_FADE_STEP_PER_S; s_level--; }
            if (s_level == 0) { s_g_lon_q8 = 0; s_g_lat_q8 = 0; s_brake_hold_until = 0;
                                s_hot = 0; s_shear = 0; } }   // 呢兩粒只俾「畫」用；擦除食逐粒憑證
if (s_level == 0) return;              // 完全退場唔算物理（省電）；殘影由 present() 擦
```
`CS_LEVELS 16`、`CS_FADE_STEP_PER_S 32`（§173：8→32）⇒ 入／退場各 **≈0.5 s**。累計用 dt 而唔靠
幀數 ⇒ 幀率浮動唔會改淡入速度。

**§173 交棒 delay 載體帳**（用家「目前 P 檔掃描時，切到 D 檔會有 delay」）：三條候选各有各嘅
時間常数，用眼分唔到邊條食咗嗰一格——① 射頻窗尾（窗一經起身就食足 `BG_WINDOW_MS 1000`，
而檔位幀就係經同一條車況鏈送落嚟 ⇒ §173 改為離開 P 即刻 `releaseObservedScanWindow()`）；
② 雷達退場 ramp（BG 12 級/秒、≤6 級 ⇒ 上限 0.5 s，冇改）；③ **星場入場 ramp**（舊 8 級/秒
＝16 級 2.00 s，而 `ceiling=(s_level-1)-CS_DOT_CORE_BOOST` 再令近帶圆點要到 `level>=11` 先食返
原級 ⇒ 實算 1.375 s 先有全級近粒 ⇒ 呢條先係用家眼入面嘅「D 檔慢慢先郁返」）。本批抬 ③，
①收窗尾，②照守；取證落喺 `main.cpp` 嘅 `[SWITCH] %c>%c first=/bg=/cs=`（檔位邊沿起手，
三條 ramp 一次量齊；`0`＝未成立、`-1`＝本次唔適用）。閘：V2 selfcheck 新 7f 條「ramp ≤0.6 s」
（退返 8 級/秒即響）。

### 3.3 EMA 跟隨（＋§151 微步補償）
```cpp
const int32_t a_lon = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LON_MS);   // τ=90 ms
int32_t step = ((lon_target_q8 - s_g_lon_q8) * a_lon) >> 8;
if (step == 0 && lon_target_q8 != s_g_lon_q8) step = (lon_target_q8 > s_g_lon_q8) ? 1 : -1;
s_g_lon_q8 += step;
const int32_t a_lat = (256 * (int32_t)dt) / ((int32_t)dt + CS_TAU_LAT_MS);   // τ=90 ms
step = ((lat_raw_q8 - s_g_lat_q8) * a_lat) >> 8;
if (step == 0 && lat_raw_q8 != s_g_lat_q8) step = (lat_raw_q8 > s_g_lat_q8) ? 1 : -1;
s_g_lat_q8 += step;
```
- 縱向 τ 90 ms（§157 由 180 收細：城市 0–60 緩速要 ≈0.36 s 落定）、橫向 τ 90 ms（入彎剪切唔准慢半拍）。
- 微步補償解決「`>>8` 截 0 ⇒ 永遠差住唔到目標」呢條停滯（§150 前實測停喺 −12 Q8 ≈ 0.05 G）；
  符號由 target 比較決定 ⇒ 構造上**過唔到頭**（唔會振鈴）。
- ⚠ 微步代表 0.004 G/幀嘅永久慢步：目標恆定時最終以 1 Q8 步爬，理論上會掠過目標 1 格再返返嚟；
  呢條係**已知取態**，唔係 bug。
- 負 G 先寫窗（§159 改口徑）：`if (lon_target_q8 < 0) s_brake_hold_until = now_ms + CS_BRAKE_HOLD_MS;`
  ——食仲裁**之後**嘅目標，唔食 `accel_lon` 原樣（旧版食 raw ⇒ 兜底落煞構造上開唔到窗）。
  照樣唔食 EMA 後值 ⇒ 見 §8.11（呢條懸案 §159 之後要多答一層：兜底上位時窗應唔應該照開）。

### 3.4 流速：**帶號向量**（大小＝車速＋|縱向 G| 加成；方向＝縱向 G **反號**）
```cpp
const int32_t v_q8 = ((int32_t)speed_kmh * 640) / 9;          // km/h→m/s 嘅 Q8（×256/3.6）
int32_t flow_mag = CS_FLOW_BASE_Q8 + ((v_q8 * CS_FLOW_K_Q8) >> 8);
const int32_t ag_lon = (s_g_lon_q8 < 0) ? -s_g_lon_q8 : s_g_lon_q8;
flow_mag += (flow_mag * ag_lon) >> CS_FLOW_G_SHIFT;           // ⚠ 食 |G| ⇒ 永遠係**加成**，恒正
if (flow_mag < CS_FLOW_MIN_Q8) flow_mag = CS_FLOW_MIN_Q8;
const int32_t flow_sgn = (s_g_lon_q8 < 0) ? -1 : 1;           // 行 G 嘅反方向（用家判詞②）
s_flow_mag_q8 = flow_mag;   s_vy_q8 = flow_sgn * flow_mag;    // mag=／vy= 兩欄就係呢度嘅取證
```
**§159 呢一段係判詞②嘅本體**：旧版 `flow` 構造上恆正 ⇒「落煞／回收」只係「稍微慢咗＋轉熱表」，
方向一字冇改 ⇒ 用家讀做「得向前加速有反應」。新版（行號 space，y 越大越落屏）：
加速（含 0）⇒ `sgn=+1` ⇒ 頭**向下**掃；落煞／回收 ⇒ `sgn=−1` ⇒ 成場**向上**掃。
⚠ `flow_sgn` 係**全檔唯一**嘅 Y 方向真相：`s_vy_q8` 就係佢嘅取證欄，逐粒 `dy_q8` 同 `present`
推進全部食呢一粒，唔准出現第二個符號判斷（§152 self-erase 靠 `p.psgn` 憑證復原 ⇒ 方向一亂就留渣）。

實算（`CS_FLOW_BASE_Q8=25600` ＝ **§172 抬底後 100 px/s**；`CS_FLOW_K_Q8=1760` ＝斜率
6.875·(m/s)＝1.91 px/s per km/h；全部由 `CsGPMirror` 現算，唔係手抄）：v=0 ⇒ **100 px/s**
（D 檔停紅燈都係活嘅場，唔准凍成壁紙）；40 km/h ⇒ **176.4**；111 km/h ⇒ **312.0**（參考圖
~240 同量級）；160 km/h ⇒ **405.5**；160 km/h ＋1.35 G ⇒ `flow += flow·349/512` ⇒ **682.0 px/s**
（穿梭感主載體）；40 km/h **−19 tic**（實車回收真值）⇒ `|vy| = 232.2 px/s`、`vy` **負** ⇒ 向上掃
（判詞②主格）。
⚠ **§172 抬嘅係 base、唔係 K**（用家板上判詞「沒有 G force 只會輕微移動」）：K 抬 2× ⇒ 160 km/h
嗰格一齊爆（近帶 43 px/幀），而用家鬧嘅低中速無 G 段 K 食唔到（v=0 時 K·v≡0）；抬 base 係全速域
加同一個 60 px/s ⇒ 40 km/h 每推送幀位移 3.84→5.82 px（深度 1.0 粒），而穿梭格 160 km/h@1.35 G 只
由 581→682 px/s（1.17×）。量法＋全部對帳見 §8.4。
⚠ `CS_FLOW_MIN_Q8=5120`（20 px/s）由 §159 起**構造上休眠**：`flow_mag` 恒 ≥ base 25600（加成唔會減）。
閘唔刪、但口徑改做「`\|vy\| ≥ CS_FLOW_MIN_Q8` 這條不變量」，唔准再預測「拖到下限」呢個板上已唔會發生嘅態。
⚠ 速度**唔准**再入丝長嗰條數：舊 `CS_STREAK_V_SHIFT` 條加性底就係 §0b 根三。

### 3.5 丝長：**食「合矢量」|G|**（0 G ⇒ 圓點；§157 折線形狀原樣搬嚟，§159 換輸入）
```cpp
const int32_t ag_lon = (s_g_lon_q8 < 0) ? -s_g_lon_q8 : s_g_lon_q8;
const int32_t al_lat = (s_g_lat_q8 < 0) ? -s_g_lat_q8 : s_g_lat_q8;
const int32_t gmax = (ag_lon > al_lat) ? ag_lon : al_lat;
const int32_t gmin = (ag_lon > al_lat) ? al_lat : ag_lon;
const int32_t ag = gmax + (gmin >> CS_G_MAG_SHIFT);     // 八角形近似，唔准 sqrt／唔准落浮點
const int32_t lo_seg = (ag < CS_LEN_KNEE_Q8) ? ag : CS_LEN_KNEE_Q8;
const int32_t hi_seg = (ag > CS_LEN_KNEE_Q8) ? (ag - CS_LEN_KNEE_Q8) : 0;
int L = (int)(((lo_seg * CS_LEN_K1) + (hi_seg * CS_LEN_K2)) >> 8);
L = cs_clampi(L, 0, CS_LEN_MAX);
s_streak_f = L;                               // 真相：深度 1.0 時嘅丝長 px（[CS] sf=）
s_ext_ladder = L / CS_LEN_EXT_STEP;           // ext= 貶做取證桶（0..6）
```
`CS_LEN_K1=60`（§159：46→60，低段 ≤`CS_LEN_KNEE_Q8=64`＝0.25 G＝日常城市帶加敏 ≈30%）、
`CS_LEN_K2=11`（高段收斂，唔准一踩就頂死）、`CS_LEN_MAX=72`（封頂 ⇒ 光柵步數有界＋`CS_RAIL` 定義）、
`CS_G_MAG_SHIFT=2`（|G| ≈ max + min/4；閉式極值 `f(t)=(1+t/4)/√(1+t²)`，`t=min/max∈[0,1]` ⇒
單軸 0%、`t=0.25` **+6.1%**（最大高估）、等分量 45° **−11.6%**（最大低估）；城市彎道 4/4 tic
差 −12% ≈ 0.03 G 級 ⇒ 屬調參級，唔准 `sqrt`、唔准落浮點）。

**呢條先係判詞③嘅第二根**：旧版丝長只食縱向 ⇒「20–30 km/h 轉彎」橫 G 再大都入唔到丝長，
而 sf=0 時全場圓點、圓點被斜切構造上睇唔到（§0c 根二 (i)(ii)）。改食合矢量之後：
`rl=0／rr=+4 tic`（25 km/h 城市彎）⇒ `sf=7` px（旧 0）；閘 **7a'** 直接釘 `g_lon_q8==0`
（即「純橫向攞到數」係斷言，唔係靠車速乘出來）。

轉折點實測**連續**：`rl=+7 → sf=13`、`+8 → 15`（§158 嗰對係 10／11 ⇒ K1 抬咗之後兩格都上移，
「唔准死住一截再爆一檔」呢條賬照守——§156 已收嗰條；兩格由 `hud_simulator_v2 --selfcheck` 斷言）。
⚠ 逐粒再乘 `dq`（0.5..2.5×）⇒ 屏上長短係一個**散布**，`sf=` 永遠只係「深度 1.0 那格」嘅 reference。

### 3.6 彎道剪切：**同時**推丝條斜度同頭位橫漂（零三角函數、零逐粒除法）
```cpp
s_shear = cs_clampi(CS_LAT_SIGN * ((s_g_lat_q8 * CS_TILT_K) >> 8), -CS_TILT_MAX, CS_TILT_MAX);
...
p.y_q8 += dy_q8;                                        // dy_q8 = (base_q8·dq>>8)·flow_sgn
p.x_q8 += (int)(((dy_q8 < 0 ? -dy_q8 : dy_q8) * s_shear) >> 8);   // ⚠ 只食 |dy|，唔食 sgn
```
`shear_q8` 嘅含義＝「每**郁 1 px（|dy|）**，X 橫移幾多 Q8 px」⇒ **丝越長越斜、成場平行**
（正正係參考圖形態）。**§159 升級**：呢一粒唔再只係繪製輸入，而係**成場嘅 X 速度分量**——
由頭數第 i 格落喺 `(x − shear·i/256, y − sgn·i)`，正好係「s 幀之前嘅頭位」⇒ 斜度＝實際行過嘅路徑，
§152 self-erase 嗰份「一筆復原」口徑構造上唔破。呢條係 X 由「恆定」改做「每幀累積」嘅**唯一**合法寫法：
另外砌一條同 `|dy|` 冇関係嘅 `vx` ⇒ 擦除唔跟 ⇒ 留渣（＝§152 條碼根因嘅變體）。
⚠ 剪切**只准郁 X**：Y 方向嘅形態就係推送賬（§131 0.06 ms/行），X 一律全寬 0..465（§106g／鐵律 5）
⇒ 本節全部改動對推送行數零影響。
⚠ **只食 |dy| 唔食 sgn**：煞車（`sgn=−1`）時橫漂唔准反號——反咗就係「同一個彎、踏唔踏剎車場會倒轉」，
物理上冇呢回事（V2 閘 6 第三條直接釘：`_feed(m, −30, 15)` 同 `_feed(m, +30, 15)` 嘅 shear 逐位相同、
`sgn` 相反）。

`CS_LAT_SIGN`（§159 出廠 **−1**）：右彎＝橫 G＋ ⇒ 場**向左**飄＋丝向右斜＝「行虛擬力方向」
（用家拍板口徑「粒子行 G 嘅反方向」）。⚠ 未收口：枱架 A/B 只准郁呢粒（佢管**落屏**嘅橫向符號，
斜度同 vx 一齊反；`accelLateral` 本身另有 `CS_ACCEL_LAT_SIGN`）。

實數（`CS_TILT_K` §159：90→**140**；下表全部由 `CsGPMirror` 現算，唔係手抄；
斜角＝`atan(|shear|/256)`、橫移＝`72·|shear|/256`＝封頂丝長，`|shear|/256` 同時係「橫漂／流速」比）：

| 橫向 raw tic | g_q8 | shear_q8 | 斜角 | 72 px 丝橫移 | 橫漂＝\|vx\|/\|vy\| |
|---|---|---|---|---|---|
| +2（≈0.05 G）| 17 | −9 | 2.0° | 2 px | 0.035 |
| +4（判詞③城市彎）| 34 | −18 | **4.0°** | 5 px | 0.070 |
| +8 | 68 | −37 | 8.2° | 10 px | 0.145 |
| +15（0.5 G）| 128 | −70 | 15.3° | 19 px | 0.273 |
| +17（實車彎道常見）| 145 | −79 | **17.1°** | 22 px | 0.309 |
| +27 | 230 | −125 | 26.0° | 35 px | 0.488 |
| ≥+28（≈0.93 G↑）| 238↑ | **−128（鉗死）** | 26.6° | 36 px | 0.500 |

⚠ `CS_TILT_MAX=128` 而家**同時係斜度上限同橫向速度上限**（`|vx| ≤ 半速`）——呢個耦合係刻意：
斜過 45° 就讀做「橫雨」而唔係「彎道張力」；唔准為咗「彎中郁快啲」抬佢（抬佢＝一齊抬斜度＝
違反單變量 A/B）。要橫向更狠只准郁 `CS_TILT_K`（未鉗嗰段）。
⚠ §159 加敏之後 **0.93 G 就頂死**（旧版要 ≈1.42 G）：大彎斜度飽和得更早，斜率工作點懸案由 §8.2
升級（唔准當已證）。
⚠ 第二條未收口（§8.2）：**參考圖嗰 2.4° 冇橫向 G 佐證**——用家俾嘅 2.4° 絲條偏斜出自「160 km/h @ +1.35 G」嗰張圖，
而本模型嘅縱向 G **唔推任何斜度**（只推丝長＋色＋流速）⇒ 嗰 2.4° 只能係「該幀另有 ~0.05 G 橫向」
（本表第 1 行 2.0°，已經比參考略大）或者「參考圖絲條本身唔嚴格垂直」，兩樣都未定。
`CS_TILT_K`／`CS_LAT_SIGN` 一律留做枱架 A/B 旋鈕，唔准靠呢張表宣稱已對齊。

### 3.7 色調表：一刀決定成場係「青」定「紅雨」
```cpp
const bool brake_hold = ((uint32_t)s_last_now_ms < s_brake_hold_until);
s_hot = ((ag >= CS_HOT_MIN_Q8 && (CS_HOT_ON_POS_G || s_g_lon_q8 < 0)) || brake_hold) ? 1 : 0;
```
- 逐粒形態**唔再揀表** ⇒ 唔留第二份口徑（要嘛全場紅、要嘛全場青）。
- `CS_HOT_MIN_Q8`（§159：32→**16** ⇒ 門檻 0.125 G→**0.0625 G**）**食合矢量** `ag` ⇒ 純橫向 0.06 G
  都夠數（判詞③「輕微 G 都要有反應」）。0 G 構造上仍然留返青點（`ag==0 < 16`）⇒「圓點→紅雨」對比照在。
- ⚠ `CS_HOT_ON_POS_G=1` 跟用家參考圖（+1.35 G 係紅），同 §148「只有回收先紅」**直接衝突** ⇒
  做掣唔做辯論，枱架目測先收口（§8.3）。⚠ §159 把門檻減半 ⇒ **呢條懸案加劇**：raw **+2 tic**
  （≈0.06 G，比「手指搭落油門」仲細）就成場轉紅。嫌太紅**只准**郁 `CS_HOT_MIN_Q8`（抬返上 ≈0.3 G）
  或 `CS_HOT_ON_POS_G=0`（退回 §148），唔准順手改丝長、唔准兩邊都改。
- 煞車保持窗（`CS_BRAKE_HOLD_MS=500`）照 §155 口徑食熱表，§159 起窗嘅觸發食仲裁**之後**嘅目標
  （兜底落煞都開到窗）；丝長同色**兩條閘唔混用**。

### 3.8 逐粒推進＋形態（每粒四次移位乘法、零除法；§159 由「純向下」改成**向量**推進）
```cpp
const int base_q8 = (int)((flow_mag * (int32_t)dt) / 1000);   // 深度 1.0 每幀 |位移|（Q8）
for (int i = 0; i < CS_MAX_PARTICLES; i++) {
    CsParticle& p = s_p[i];
    const int dy_q8 = (int)(((int32_t)base_q8 * (int32_t)p.dq) >> 8) * flow_sgn;
    p.y_q8 += dy_q8;                                          // Y：食帶號 flow_sgn（＝縱向 G 反號）
    p.x_q8 += (int)(((dy_q8 < 0 ? -dy_q8 : dy_q8) * s_shear) >> 8);   // X：食 |dy|·shear／256
    // 兩個方向都照舊走 2·CS_RAIL 嘅行程先重生（唔准向上嗰邊縮短軌道，否則密度 asym）
    if ((flow_sgn < 0) ? ((int)(p.y_q8 >> 8) < CS_C - CS_RAIL)
                       : ((int)(p.y_q8 >> 8) > CS_C + CS_RAIL)) { cs_respawn(p, flow_sgn); continue; }
    // 軌道唔準伸出盤外：橫漂到 x 安全區之外 ⇒ 由 G 反方向嗰邊重新入場
    if (p.x_q8 < ((CS_C - CS_R_OUT) << 8) || p.x_q8 > ((CS_C + CS_R_OUT) << 8)) { cs_respawn(p, flow_sgn); continue; }

    int ln = (int)((L * (int32_t)p.dq) >> 8);
    if (ln > CS_LEN_MAX) ln = CS_LEN_MAX;                     // 封頂 ⇒ 光柵步數有界
    p.ln = (uint8_t)ln;

    const int hy = (int)(p.y_q8 >> 8);
    const int hx = (int)(p.x_q8 >> 8);
    const int t = (ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq) : 0;
    p.visible = cs_band_ok_stroke(hx, hy, ln, t, flow_sgn, s_shear) ? 1 : 0;
}
```
§159 改咗四條口徑（逐條都有「舊點解唔得」跟喺後面）：
1. **`x` 由「重生後恆定」改成逐粒 Q8 累積**（`x_q8`）⇒ 橫漂係粒**真行過嘅路徑**：丝條斜度同
   頭位位移同食 `|dy|·shear/256`，畫出嚟嘅斜線就等於走過嚟嘅線。旧版只有列 `x`（int16、恆定），
   彎道只能「扮斜」——頭唔郁、得丝身歪 ⇒ 用家讀唔到「畀力推去一邊」。
   ⚠ 橫移一律食 `|dy|`（唔食帶號 `dy`）⇒ 煞車反號嗰陣**斜度唔會掉轉**（掉轉就係第二份方向真相）。
2. **出場由「淨底邊一條平面」改成「y 兩個 wrap 平面 ∪ x 安全區」**。旧版 flow 恆正 ⇒ 頂邊出場
   構造上唔存在；§159 flow 可反號 ⇒ 唔准只寫一條方向，亦唔准向上嗰邊縮短軌道（密度會 asym）。
3. **可見性交俾 `cs_band_ok_stroke()`**（同 §4.2 footprint、§5.2 推送帶聯集食**同一份**函數）。
   旧版喺呢度手計「頭／尾兩點」＝第二份判據；§159 起 x 會出界，手計只能計 y ⇒ 必然同光柵分岔。
   y 出邊係**縮短**（帶閘逐格自然裁切），x 出邊要**整筆唔畫**（斜線伸盤外會留半條＝self-erase 收唔到口）。
4. ⚠ **唔准開第三條離帶閘**：`CS_RAIL = CS_R_OUT + CS_LEN_MAX`（226+72）本身已保證「頭一過出口平面
   ⇒ 成筆（尾最多落後 `CS_LEN_MAX`）必然全喺盤外」。本批第一版曾加多一條
   `if (p.y_q8 < ln_cap_q8 || p.y_q8 > -ln_cap_q8)` 想「縮短軌道」，呢條拿**絕對 y** 同**相對位移上限**
   比（量綱唔同）＝「y<73 px 就重生」⇒ 全場永遠活唔到、屏上一粒都冇、串口照印 `lvl=/rows=`
   ＝「冇行」級失效（實測見 §7.1c）。要縮短軌道只准郁 `CS_RAIL`（鐵律 7：判據只准有一份）。

世界模型：**無透視**。每粒得四樣嘢——列 `x_q8`（重生後由 `dx` 定，之後只被 shear 推）、頭行 `y_q8`
（每幀 `+flow·dt·dq·sgn`）、深度 `dq`（Q8.8，`CS_DQ_MIN_Q8=128`..`CS_DQ_MAX_Q8=640`＝0.5..2.5×）、
本幀丝長 `ln`。`dq` 一粒決定**快／長／粗／亮＋圆點大細（§158d）五件事，全部單調同向** ⇒ 唔使五條
旋鈕互相扯皮（參考圖逐粒長短 17..60 px、峰亮 73..248 嘅散布就係呢度嚟）。
⚠ 大細呢條**只喺圆點分支存在**（`ln ≤ CS_DOT_LEN` ⇒ `cs_dot_tier(dq)` 三帶外接 3/5/7 px）；
拉丝形態嘅粗細一向由 `CS_LW_BASE + dq>>8` 管，兩條路靠 `ln` 分流，§158d 冇碰呢邊一個 byte。
_wrap plane_ `CS_RAIL = CS_R_OUT + CS_LEN_MAX = 298`：頭未入帶就唔畫，但尾已經可以落帶
⇒ 帶閘自然裁切（丝出邊係**縮短**，唔係「一離帶就成粒消失」），唔准開第二判據。
推送帶聯集統一由 `cs_active_band()` 計，唔喺呢度積 y。

### 3.9 重生（密度主槓桿；§159 起要分方向入場）
```cpp
static void cs_respawn(CsParticle& p, int sgn) {
    int dx = 0;
    for (int tries = 0; tries < 8; tries++) {
        const int ax = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        const int ay = (int)(cs_rng32() % (2 * CS_R_OUT + 1)) - CS_R_OUT;
        if (ax * ax + ay * ay <= CS_R_OUT2) { dx = ax; break; }
        if (tries == 7) dx = 0;
    }
    p.x_q8 = (int32_t)(CS_C + dx) << 8;
    //   ⚠ 入場平面**必須係出口平面嘅對面**（sgn=+1 向下 ⇒ 由盤頂外入場；sgn=−1 向上 ⇒ 由盤底外入場）
    p.y_q8 = sgn < 0 ? (((int32_t)(CS_C + CS_RAIL) << 8) - 1)
                     : ((int32_t)(CS_C - CS_RAIL) << 8);
    p.dq = (uint16_t)(CS_DQ_MIN_Q8 + (cs_rng32() % (CS_DQ_MAX_Q8 - CS_DQ_MIN_Q8 + 1)));
    p.ln = 0;
    p.visible = 0;
    //   ⚠ 憑證六欄（phx/phy/pln/plw/pli/plut/pshear/psgn）同 pdrawn 一律唔准喺呢度清：
    //     佢哋記嘅係「上幀嗰筆」，唔係「呢粒而家點樣」＝**重生只換位置／深度，唔換記憶**。
}
```
抽樣口徑：喺 `[-226, 226]²` 方內抽、只收盤內 ⇒ **列 dx 嘅邊緣分佈 ∝ 弦長**（中心密、邊緣疏，
同參考圖密度梯度對齊）。⚠ 唔准改做「dx 直接均勻」，否則兩側過密成柵欄。
8 次全唔中嘅兜底係中心列（miss 機率 `(1−π/4)^8 < 4e-6`）——寧願犧牲均勻度都唔准浮點歸一化。
`cs_rng32()` 係 xorshift32（零分配、可重現，seed `0x9E3779B9`）。
`init()` 把成池 `y_q8` 喺成條軌道 `[頂, 底]` 均勻铺开 ⇒ 唔准粒粒由頂邊排成一支隊落嚟。

⚠ **清憑證呢條係本批第三槍**（§159 第一版寫咗 `p.psgn = 0;`，註解仲當佢係「本粒未畫過」旗標）：
粒由出口平面離場嗰一幀，舊筆**必然仲未結清**（頭 531／尾 ≈496，而舊筆尾早已入帶被畫過）⇒
下一幀擦除食住 `psgn=0`，`cs_stroke` 每一格都落返同一行 `hy − 0·i` ⇒ 成條丝淨擦到**一行**，
其餘 `ln−1` 格永久變餘渣；而 `cs_foot_y`／`cs_active_band` 食同一份假憑證 ⇒ 連「要擦邊三行」
都計錯＝§152 收斂紅線破。host 端口實測（§7.1c）：長丝場景 `rr=27` 行 400 幀得 **1 次 coincidence**，
插返呢行清零 ⇒ `residual 0 → 80 px`。**呢條槍 0 G 場景構造上打唔中**（圆點 `ln ≤ CS_DOT_LEN`，
粒未到出口平面早已離帶結清 ⇒ coincidence 恆 0）＝判詞機器都要有場景先至有牙。
「呢粒有冇舊筆」一向只由 `pdrawn` 答；`psgn` 冇第二義、唔准當旗標。

---

## 4. 光柵化／自擦除閉環

### 4.1 單一寫入口（逐像素雙閘）
```cpp
static inline void cs_put(uint16_t* buf, int y_base, int y_first, int y_last,
                          int x, int y, uint16_t col, int erase) {
    if ((uint32_t)x >= CS_SCREEN) return;                    // 一次比較食晒 x<0／x≥466
    if (y < y_first || y > y_last || (uint32_t)y >= CS_SCREEN) return;
    if (!cs_in_band(x, y)) return;                           // 外沿閘（§158：R_IN=0）
    uint16_t* px = &buf[(size_t)(y - y_base) * CS_SCREEN + x];
    if (erase) { if (*px == col) { *px = 0; s_stat_px++; } return; }   // 只認得上幀自己寫嘅色
    if (*px == 0) { *px = col; s_stat_px++; }                // 黑像素先寫（前景墨自保）
}
```

### 4.2 footprint 只有一份真相：`cs_foot_y`／`cs_x_ext`／`cs_band_ok_stroke`
⚠ §159 起呢三條全部搬到**檔內上半部**（逐粒推進段之前）＝全檔唯一形態真相；舊 §158d 喺
`cs_paint_slice` 上面嗰兩條**本地副本已刪走**（留兩份 ±1 就係 §155d 教開嘅訓：收口判據／
推送帶／光柵各寫各嘅，擦除永遠差一行）。
```cpp
// §159：圆點三帶加大一檔（3×3／5×5／5×5＋四支暗暈臂）＋帶界 256/512 → 192/384（判詞①）
static inline int cs_dot_tier(int dq) {
    return (dq >= CS_DOT_T2_Q8) ? 2 : (dq >= CS_DOT_T1_Q8 ? 1 : 0);
}
// 丝條指喺「行過嘅路徑」上：第 i 格＝(頭 x − shear·i/256, 頭 y − sgn·i)
//   ⚠ x 嗰邊**唔准**食 sgn：橫向漂移只由橫 G 決定（右彎一直向左飄），煞車時唔准連橫向都反轉
static inline int cs_tail_x(int hx, int shear, int ln) {
    return (ln > CS_DOT_LEN) ? hx - ((shear * (ln - 1)) >> 8) : hx;
}
static inline void cs_foot_y(int hy, int ln, int t, int sgn, int* lo, int* hi) {
    if (ln > CS_DOT_LEN) {                      // 拉丝：尾＝hy − sgn·(ln−1)（sgn=−1 時向**下**排）
        const int ty = hy - sgn * (ln - 1);
        *lo = (hy < ty) ? hy : ty;  *hi = (hy > ty) ? hy : ty;  return;
    }
    const int hw = (t == 0) ? 1 : ((t == 1) ? 2 : 3);   // 臂使 t=2 外沿到 ±3
    *lo = hy - hw;  *hi = hy + hw;
}
static inline void cs_x_ext(int hx, int ln, int t, int shear, int* xlo, int* xhi) {
    if (ln > CS_DOT_LEN) {
        const int tx = cs_tail_x(hx, shear, ln);
        const int w = (ln > 4) ? (CS_LW_BASE + (CS_DQ_MAX_Q8 >> 8)) : 1;   // 線寬取**最壞值** 4
        *xlo = (hx < tx ? hx : tx) - 1;  *xhi = (hx > tx ? hx : tx) + w;  return;
    }
    const int half = (t == 0) ? 1 : (t == 1 ? 2 : 3);
    *xlo = hx - half;  *xhi = hx + half;
}
static inline bool cs_band_ok_stroke(int hx, int hy, int ln, int t, int sgn, int shear) {
    int lo, hi, xlo, xhi;
    cs_foot_y(hy, ln, t, sgn, &lo, &hi);
    cs_x_ext(hx, ln, t, shear, &xlo, &xhi);
    return (cs_in_band(hx, hy) ||
            cs_in_band(hx, (ln > CS_DOT_LEN) ? hy - sgn * (ln - 1) : hy))
        && cs_in_band(xlo, lo) && cs_in_band(xhi, lo)
        && cs_in_band(xlo, hi) && cs_in_band(xhi, hi);
}
```
三條口徑（§159 新增／改寫）：
- **y 用「頭＋尾兩點落盤內」，x 用「四角全喺圓盤內」**。盤（凸）∩ 帶（凸）係凸集 ⇒ 頭尾兩端合規格，
  中間逐格插值必然合規格 ⇒ 丝出 **x** 邊係**整筆唔畫**（唔會留半條），下一幀自動返嚟；
  出 **y** 邊先係「縮短」。⚠ 呢兩條唔准對調：y 縮短係視覺裁切，x 留半條＝self-erase 收唔到口。
- ⚠ `cs_paint_slice` 嘅**收口判據**同 `cs_active_band` 嘅**推送帶**必須食呢同一個 `cs_foot_y`
  （連 `sgn` 都要同一份）；兩者各寫各嘅 ±1 就構造上收唔到口（§155d 教開嘅訓）。
- ⚠ 線寬喺 `cs_x_ext` 攞**最壞值**（`CS_LW_BASE + CS_DQ_MAX_Q8>>8` = 4），唔食逐粒 `lw`：呢度同
  y 嗰邊用逐粒 `ln` 上界計帶高一樣，係「口徑一致先至收到數」；闊一行屬安全側（漏一格唔會報錯，
  只會留低擦唔走嘅渣）。
- §158d 立嘅「逐帶寫明、唔准用一條公式推大細＋暈」照守（草案第一版用 `side = 2·(t+1)` 一般式、
  footprint 漏手臂兩行 ⇒ 端口 `residual_px=24`）。§159 三帶行數 **3/5/7**（外接高，逐帶寫死喺
  `hw = 1/2/3`），比 §158d 嘅 2/4/6 每帶 **+1 行** ⇒ 帶聯集理論上會微升，實數見 §7.1c
  （port 現算：巡航 rows p50=413／p95=443）。
- 加粗一律只向 **X** ⇒ 拉丝行數完全由 `ln` 決定；橫漂都只郁 X ⇒ **推送賬零增加**（X 恆全寬 0..465，
  §106g 紅線）。

### 4.3 兩形態一筆過：`cs_stroke`（§159：連 Bresenham 都唔使，但**兩條路都要食 `sgn`**）
```cpp
static inline uint16_t cs_stroke_col(const uint16_t* lut, int i, int ln, int li) {
    int k = (i < 3) ? li : (li - (i * li) / ln);   // 頭 3 格食 li（亮頭），之後線性衰到 1（尖尾）
    if (k < 1) k = 1;
    return lut[cs_clampi(k, 0, CS_LEVELS - 1)];
}

static void cs_stroke(uint16_t* buf, int y_base, int y_first, int y_last,
                      int hx, int hy, int ln, int lw, int li,
                      const uint16_t* lut, int shear, int sgn, int erase) {
    if (ln <= CS_DOT_LEN) {                                   // —— 圆點：lw 欄呢度＝尺寸帶 t ——
        const int  t  = lw;                        // 圆點時 lw 欄＝尺寸帶 0/1/2
        const int  hw = (t == 0) ? 1 : 2;          // 盒半徑 ⇒ 3×3／5×5（§159 比 §158d 大一檔）
        const int  cr = (t == 0) ? 0 : 1;          // 亮核半徑（t=0 淨返中心一格）
        // t=0/1 唔准抬級 ⇒ 亮核只喺 t=2（抬咗就「遠嘅細但最亮」，深度判詞反向）
        const uint16_t c_core = lut[cs_clampi(li + (t >= 2 ? CS_DOT_CORE_BOOST : 0),
                                             0, CS_LEVELS - 1)];
        const uint16_t c_box  = lut[cs_clampi(li - 1, 0, CS_LEVELS - 1)];
        for (int dy = -hw; dy <= hw; dy++) {
            for (int dx = -hw; dx <= hw; dx++) {
                const bool core = (dx >= -cr && dx <= cr && dy >= -cr && dy <= cr);
                cs_put(buf, y_base, y_first, y_last, hx + dx, hy + dy, core ? c_core : c_box, erase);
            }
        }
        if (t < 2) return;                                     // t=0/1：盒到此為止
        const uint16_t c_halo = lut[cs_clampi(li - 5, 0, CS_LEVELS - 1)];   // 近：＋四支暗暈臂 ±3 ⇒ 外接 7×7
        static const int8_t kArm[4][2] = { {0, -3}, {0, 3}, {-3, 0}, {3, 0} };
        for (int k = 0; k < 4; k++)
            cs_put(buf, y_base, y_first, y_last, hx + kArm[k][0], hy + kArm[k][1], c_halo, erase);
        return;
    }
    for (int i = 0; i < ln; i++) {                            // —— 丝：指喺行過嘅路徑上 ——
        const int yy = hy - sgn * i;                // 尾指喺「i 幀之前嘅頭位」（sgn=−1 ⇒ 向**下**排）
        const int xx = hx - ((shear * i) >> 8);     // ⚠ 減號：負 shear 向 X+ 斜（算術右移＝確定性）
        const uint16_t col = cs_stroke_col(lut, i, ln, li);
        const int w = (i + 4 < ln) ? lw : 1;                  // 尾 4 格收返 1 px ⇒ 尖尾
        for (int d = 0; d < w; d++)
            cs_put(buf, y_base, y_first, y_last, xx + d, yy, col, erase);
    }
}
```
- 「頭亮尾暗」由**實色梯級**提供（`cs_stroke_col`），唔係 alpha 混合（鐵律 4）；
  繪製／擦除兩條路共用呢個**純函數** ⇒ 色必然對稱。
- **落筆次序＝頭先行**：黑像素閘係先到先得 ⇒ 最亮嘅色必然據住頭位；冪等口徑照守（同輸入＋同次序，
  邊幀、邊個 slice 先畫都一樣）。
- ⚠ `lw` 呢粒欄位係**雙義**嘅（§158d）：拉丝時＝線寬 px（2..4），圆點時＝尺寸帶 t（0/1/2）。
  兩條路靠 `ln ≤ CS_DOT_LEN` 分流，構造上撞唔到；憑證 `plw` 存同一份 ⇒ 擦除必然對稱。
- 深度線索交俾**亮度＋線寬＋圆點尺寸帶**（全部由 `dq` 單調推出），**唔**交俾「近大遠小」嘅
  **透視投影**（z／焦距／反推出生半徑已刪，見 §9）：呢度嘅「大細」係三格離散帶，唔係由距離連續
  推尺度 ⇒ 同 §158 删透視嘅立論冇衝突（透視問題係「射線由中心发散」，唔係「有冇深度」）。

### 4.4 先結清、後繪畫（`cs_paint_slice`）＋ 三條收斂紀律
```cpp
static void cs_paint_slice(uint16_t* buf, int y_base, int y_first, int y_last) {
    const bool drawing = (s_level > 0);
    for (int i = 0; i < CS_MAX_PARTICLES; i++) {
        CsParticle& p = s_p[i];
        if (p.pdrawn && p.phid != s_frame_id) {                 // ① 結清上幀一筆（同幀多區只准擦一次）
            //   ⚠ §159：擦除食**憑證** psgn／pshear，唔准食本幀全域 sgn／s_shear——
            //     入彎中右腳郁咗一下、或煞車令 flow 反號，斜線每一格都會擦錯一位＝留渣。
            cs_stroke(buf, y_base, y_first, y_last, p.phx, p.phy, p.pln, p.plw, p.pli,
                      p.plut ? s_lut_hot : s_lut_cyan, p.pshear, p.psgn, 1);
            int lo, hi; cs_foot_y(p.phy, p.pln, p.plw, p.psgn, &lo, &hi);   // 圆點：plw 存嘅就係尺寸帶
            const int lo_c = cs_clampi(lo, 0, CS_SCREEN - 1);   // §155d：收口必食**鉗後**範圍
            const int hi_c = cs_clampi(hi, 0, CS_SCREEN - 1);
            if (lo_c >= y_first && hi_c <= y_last) p.pdrawn = 0;
        }
        if (!drawing || !p.visible) continue;
        if (p.pdrawn && p.phid != s_frame_id) continue;         // 收斂紅線：未成條結清 ⇒ 唔准畫新筆
        const int hy = (int)(p.y_q8 >> 8);  const int hx = (int)(p.x_q8 >> 8);  const int ln = p.ln;
        const int lw = (ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq)
                                          : CS_LW_BASE + (int)(p.dq >> 8);    // ⚠ lw 雙義（見下）
        int li = cs_clampi(CS_LI_BASE + (int)(p.dq >> 6), 0, CS_LEVELS - 1);   // 7..15，「近嘢亮」
        // 淡入上限要預留核心抬級：§159 抬級只喺 t=2（lw>=2），唔係「所有圆點」（t=0/1 無核可抬）
        const int ceiling = (s_level - 1)
                          - ((ln <= CS_DOT_LEN && lw >= 2) ? CS_DOT_CORE_BOOST : 0);
        if (li > ceiling) li = ceiling;
        if (li < 0) continue;                                   // 淡出中：呢粒已黑到唔使畫
        const int hot = s_hot;
        cs_stroke(buf, y_base, y_first, y_last, hx, hy, ln, lw, li,
                  hot ? s_lut_hot : s_lut_cyan, s_shear, sgn, 0);
        p.phx = (int16_t)hx; p.phy = (int16_t)hy; p.pln = (uint8_t)ln; p.plw = (uint8_t)lw;
        p.pli = (uint8_t)li; p.plut = (uint8_t)hot; p.pshear = (int16_t)s_shear;
        p.psgn = (int8_t)sgn;                         // §159：方向都要落憑證
        p.phid = s_frame_id; p.pdrawn = 1;
    }
}
```
**憑證口徑（§156 紀律照守＋§158 升級＋§159 加方向）**：erase 由**存入嘅繪製輸入**
（`phx/phy/pln/plw/pli/plut/pshear/psgn`）復原，喺擦除嗰幀**唔讀任何會郁嘅全域狀態**。
- §156 之所以要存三粒色值，係因為嗰陣幾何（mid）可重算而色值唔可（`s_level` 兩幀之間會郁 ⇒
  重算色 ≠ 寫入色 ⇒ `*px==col` 唔匹配 ⇒ 條碼漏；鏡像實測：存實際色值殘影 **0**、只存 `li` 重算殘影 **332**）。
- §158 把 `cs_stroke` 做成「輸入 → 逐格色」嘅純函數，而所有輸入嘅浮動源（`s_level`／`s_hot`／`L`／`shear`）
  已經喺落筆嗰幀 capture ⇒ 擦除嗰幀重算必然得出同一個色 ⇒ 存**輸入**就夠（唔使再存色值）。
  同一條規兩版都係：**唔准喺擦除嗰幀讀任何會郁嘅全域狀態。**
- **§159 多加一欄 `psgn`**：方向本身都係會郁嘅全域狀態（`flow_sgn` 由縱向 G 反號決定，煞車即翻號）。
  唔存 ⇒ 煞車嗰一幀擦嘅係「向上排嘅線」而舊筆係「向下排」＝錯 `ln−1` 格。⚠ 代價係**憑證擁有權**：
  存咗就要負責到結清為止，`cs_respawn` **唔准**清呢七＋一欄（本批第三槍，見 §3.9／§7.1c）。
- ⚠ `pshear` 必存**逐粒**值而唔准食全域：`updateTelemetry` 與 `composite`/`present` 嘅呼叫次數配對
  唔係本模組可以假設嘅事；全域剪切一旦跨幀變（入彎中右腳郁），斜線每一列都會擦錯一格 ⇒ **永遠留渣**。

三條收斂紀律（呢度最容易出错，AI 請重點驗）：
1. **partial erase 唔准結清** `pdrawn`（只有成筆喺同一個 slice 內先清旗）；
2. **上幀一筆未成條結清 ⇒ 本幀唔准畫新筆**（否則憑證被覆蓋，舊線餘渣永遠 leak）；
3. 帶聯集（§5.2）必須包含待擦筆 ⇒ 下一幀必然收口。

`§155d` 修正咗呢套紀律入面一個真 bug：舊收口判據攞**未鉗面板**嘅 trace Y 同 slice 比較，而屏外像素
構造上寫唔落 ⇒ 永遠收唔到口，粒永久卡喺 `pdrawn=1`（每幀白擦一筆擦唔到嘅線＋再也画唔出新筆）。
host 鏡像重現：第 ~1800 幀屏上亮粒**歸零**（呢條先係用家「越睇越冇嘢」嘅真兇）。

### 4.5 色彩 LUT（16 級實色，查表即色，冇混合）
```cpp
static DRAM_ATTR uint16_t s_lut_cyan[CS_LEVELS] = {
    0x02CC, 0x032D, 0x036F, 0x03D0, 0x0431, 0x0492, 0x04D4, 0x0535,
    0x0596, 0x05F7, 0x0639, 0x069A, 0x16FB, 0x275C, 0x379E, 0x47FF };
static DRAM_ATTR uint16_t s_lut_hot[CS_LEVELS] = {
    0x3061, 0x3081, 0x38A2, 0x40C2, 0x48E3, 0x5103, 0x6124, 0x6944,
    0x7965, 0x8985, 0x99C6, 0xA9E6, 0xBA87, 0xD348, 0xE4ED, 0xFE92 };
static_assert(CS_LEVELS == 16, "LUTs are 16-entry by construction");
```
- 青（0 G／巡航）：`0x02CC` 暗青（肉眼級）→ 級 11 純青 → 級 12..15 加 R 做白熱頭 → `0x47FF`。
- 熱（§158 重建，由用家參考圖**逐粒取色**反推：body 深紅 (48,12,8) → 中段 (120,44,40) →
  (168,60,48) → 只有頭段先至到琥珀白 (248,208,144)，量化後亮度梯單調）：
  最低一格就係為咇住「底唔准黑到睇唔到」，琥珀只佔頂兩級 ⇒ 成場讀落係「紅雨」唔係「橙霧」。
- §155 條規照守：地基唔准降返落「從純黑無感浮現」嗰三格（用家判詞「在屏上看很不明顯」）。
- ⚠ self-erase 認「上幀色 ＋ 上幀表號 `plut`」兩樣 ⇒ 兩張表就算有同值格都唔會互相擦錯。

---

## 5. 推送路徑（复用 §106 環直寫 API）

### 5.1 attach／composite 掛鉤
```cpp
// main.cpp（`setup()` 內，環直寫 attach 之後順手掛）
static CyberStarfield::Port s_cs_port = { hudRingFb, hudRingPushRect };
CyberStarfield::init();
CyberStarfield::attach(&s_cs_port);

// main.cpp `flush_cb` 三處（合併推送 shadow 切片／draw buffer 切片／整屏）
CyberStarfield::composite(&s_panelShadow[(uint32_t)bb.y1 * SCREEN_WIDTH], bb.y1, bb.y2);
```
順序：環行複寫 → **星場複寫** → `Cache_WriteBack_Addr` ⇒ 星場像素一併落 PSRAM，
而黑像素閘天然贏唔過環／前景。

### 5.2 自主補推（閒置幀）＋ 帶聯集
```cpp
static bool cs_active_band(int* y0o, int* y1o) {
    int y0 = CS_SCREEN, y1 = -1;
    const int sgn = cs_draw_sgn();                      // §159：本幀方向（= s_vy_q8 嘅號，唔准另存）
    for (each particle) {
        int lo, hi;
        if (p.pdrawn && p.phid != s_frame_id) {         // 待擦：食**憑證**方向 psgn（唔准食本幀 sgn）
            cs_foot_y(p.phy, p.pln, p.plw, p.psgn, &lo, &hi);   // plw＝§158d 尺寸帶
        }
        if (s_level > 0 && p.visible) {                 // 待畫：圆點帶要現計（線分支唔食 t）
            const int t = (p.ln <= CS_DOT_LEN) ? cs_dot_tier((int)p.dq) : 0;
            cs_foot_y((int)(p.y_q8 >> 8), p.ln, t, sgn, &lo, &hi);
        }
        // y0 = min(y0, lo); y1 = max(y1, hi);   ← 兩個分支都要攬（漏咗待擦嗰邊就係 §152 條碼根因）
    }
    if (y1 < y0) { s_band_rows = 0; return false; }
    // 帶高一律先鉗返落面板（0..465）先准計——present() 推嘅就係鉗後嘅範圍，
    //   攞原始坐標計會報出 515 呢種「大過塊屏」嘅假賬（枱架 -cs 映像實測見過）。
    const int yc0 = cs_clampi(y0, 0, CS_SCREEN - 1);
    const int yc1 = cs_clampi(y1, 0, CS_SCREEN - 1);
    s_band_rows = yc1 - yc0 + 1;                     // ×0.06 ms（§131）就係推送賬
    *y0o = yc0; *y1o = yc1; return true;
}

bool CyberStarfield::present(uint32_t now_ms) {
    if (!s_port || !s_port->fb || !s_port->push_rect) return false;
    int ry0, ry1;
    if (!cs_active_band(&ry0, &ry1)) return false;   // 冇痕要擦亦冇星要畫 ⇒ 唔碰面板
    if (s_last_push_ms != 0 && (uint32_t)(now_ms - s_last_push_ms) < CS_PUSH_MIN_MS) return false;
    const int y0 = cs_clampi(ry0, 0, CS_SCREEN - 1), y1 = cs_clampi(ry1, 0, CS_SCREEN - 1);
    uint16_t* fb = s_port->fb();  if (!fb) return false;
    cs_paint_slice(fb, 0, y0, y1);
    s_port->push_rect(0, y0, CS_SCREEN - 1, y1);     // X 恆 0..465（§106g 紅線）
    s_last_push_ms = now_ms;  return true;
}
```
`hudRingPushRect` 內部：偶數對齊（CO5300 GRAM 以 2 px 為最小寫入單位）、`RG_YBAND` 模式鎖全寬、
掃描線閘（可選）、`writeAddrWindow` + `writePixels`（1024 px 一筆）。
⚠ 只要仲有 `pdrawn` 未結清，`present()` 就唔准早退（退 D 檔嗰一下就靠呢條把殘影擦走）。

⚠ **計量盲點（AI 必需要知）**：`[FRAMESTAT]`／`[FLUSH_STAT]` 只計 **LVGL flush_cb** 嗰啲輪次，
環直寫推送（星場／雷達）**結構上睇唔到**。星場自己嘅賬只能靠 `[CS] rows=`／`px=` ＋ fps 差推。
同理：靜態前景下（定速行車）`fr=0 render p50=0` ⇒ 呢個 A/B 一定要揾**有动效嘅行程**先有意。

### 5.3 取證行（1 Hz，`HUD_DEBUG_UI`）
```
[CS] lon= lat= lvl= act= v= rl= rr= sf= ext= rows= px= mag= vy= el= er=
```
§159 判詞口徑（**sf= 語義再變一次：改食合矢量**）：
- `sf=` = **深度 1.0 時嘅丝長 px**（0..`CS_LEN_MAX`=72）⇒ §159 起佢食 `\|G\| = max+\|min>>2\|`
  （唔再只食縱向）⇒ 判詞③嘅收口證據係「**橫滑桿單獨推都要有 sf 數**」；0 G 必須落返
  `CS_DOT_LEN` 以下（先至有「圓點→紅雨」對比）。
- `rl=/rr=` ＝總線 raw tic（÷30 ≈ G，仲裁**之前**）；`el=/er=` ＝仲裁**之後**、EMA **之前**嘅目標 tic。
  ⇒ 判「呢一幀究竟係 raw76 定兜底頂上去」只准比 `el/er` 對 `rl/rr`（`el≈rl` ⇒ raw76 食住；
  `el` 同 `rl` 冇關 ⇒ 兜底上場）。呢四欄就係 §2.2 仲裁存在嘅唯一取證面。
- `vy=` **帶號**流速（px/s）＝§159 方向判詞（用家判詞②收口欄）：`<0`＝向上掃／`>0`＝向下掃。
  `mag=`＝\|flow\| ⇒ 判「有冇凍屏」睇 `mag` 唔使睇 `vy`。⚠ **但 `mag` 唔等於 `\|vy\|`**：兩欄分別由
  `flowMagQ8()>>8` 同 `vyQ8()>>8` 落印，正數向零截、負數算術右移向 −∞ 落 ⇒ 落煞格會讀到
  `mag=232`／`vy=−233` 呢類**差 1**（2026-10-21 板級 ⑥ 格實測；屬取證欄表示法，唔係物理差，
  唔准當 bug，亦唔准拿 `|vy|==mag` 做工具斷言）。
- `ext=` = `sf / CS_LEN_EXT_STEP(12)` 取證桶（0..6），前端／工具冇人 parse，改口徑安全。
- `rows=` × 0.06 ms ＝本模組嘅**推送賬**；`px=`（讀後歸零）÷ 幀率 ＝每幀**實際寫入格數（擦＋畫齊計）**。
  ⚠ 2026-10-21 逐字核過 `cs_put`：`s_stat_px++` 只喺**真改到像素**嗰兩條分支發生（erase 支路要先
  `*px == col` 命中、draw 支路要先 `*px == 0`）⇒ 呢欄**唔係**「光柵嘗試格」（舊文同 §7.2 嗰句講錯咗），
  亦因此佢**必然 ≥** 端口 `ink`（`ink = len(fb)` 只數「而家畫住」嘅格、唔計擦）⇒ 板/端口 比值
  就係「呢幀要覆寫幾多舊筆」＝§155d「先結清後繪畫」嘅代價帳（實數見 §7.5）。
  ⚠ §159 橫漂構造上唔入呢條賬（X 恆全寬）；但圆點三帶每帶 +1 行 ⇒ rows 可能微升，要老實計。

---

## 6. 常數總表（值＝**§159 出廠**＋§172 base＋§173 fade，**已上板**＝§7.5；§158／§158d 已被本批改寫嘅行全部重寫）

| 常數 | 值 | 含義 | 郁佢嘅后果 |
|---|---|---|---|
| `CS_SCREEN`/`CS_C` | 466 / 233 | 面板／圓心 | — |
| `CS_R_IN`/`CS_R_IN2` | **0 / 0**（§158）| 中央禁區歸零 | 平行場冇輻射中心 ⇒「防中心過曝」存在理由消失；閱讀區保護全部交俾黑像素閘 |
| `CS_R_OUT`/`2` | 226 / 51076 | 外沿閘（圓半徑 233 − 226 ＝ **7 px** 保護帶）| 影響出帶判定＋`CS_RAIL` 定義 |
| `CS_MAX_PARTICLES` | **52**（§158，44→52；§159 **冇加密度**）| 池 | 密度主槓桿；DRAM 52×28 B＝**1.46 KB**；`static_assert(sizeof(CsParticle)==28)` 鎖死（§159 加 `x_q8`/`psgn` 由填充位吸收，見下面 RAM 帳）|
| `CS_DQ_MIN_Q8`/`MAX` | 128 / 640 | 深度 0.5..2.5×（跨度 5×）| 就係場嘅「深度感」本體：快／長／粗／亮＋圆點大細一次過跟 dq |
| `CS_RAIL` | 298 = `R_OUT + LEN_MAX` | wrap 平面（§159：兩個方向都用同一粒）| 細過 `LEN_MAX` 會喺入帶邊「整條丝突然出現」；**要縮短軌道只准郁呢粒**（唔准加判據，見 §3.8④）|
| `CS_FLOW_BASE_Q8` | **25600（100 px/s）**（§172：10240→25600）| 恆動底（v=0 都郁）| §172 抬呢粒唔抬 K：用家板上判詞「沒有 G force 只會輕微移動」量到嘅病灶係**低中速每推送幀位移**（40 km/h 3.84 px/幀 ⇒ 5.82）；歸零 ⇒ 停紅燈變壁紙（用家判詞：唔准）。未收口見 §8.4／重跑帳見 §7.1d |
| `CS_FLOW_K_Q8` | **1760**（6.875·m/s，§172 一字冇改）| 流速斜率 | 含 base ⇒ 111 km/h 312 px/s、160 ⇒ 406；**未收口**（§8.4）|
| `CS_FLOW_G_SHIFT` | 9 | \|G\| 加流（1.35 G ⇒ ×1.68）| 穿梭感主載體；細=G 對流速越強。⚠ §159 起呢條加成**恆正**（食 `\|g_lon\|`）⇒ 煞車都係加快速度，唔准改回「−G 拖慢」|
| `CS_FLOW_MIN_Q8` | 5120（20 px/s）| \|vy\| **大小**下限 | 反轉向上掃都要郁；⚠ 構造上休眠（`base+K·v ≥ 100 px/s` 已高於佢），留低係不變量唔係工作點（§3.4）|
| `CS_LEN_K1`/`KNEE`/`K2` | **60 / 64 / 11**（§159：K1 46→60）| 丝長折線（低段陡、高段收斂）| 轉折點 0.25 G＝日常城市帶上界；K1 加敏 ⇒ 判詞③「25 km/h 彎道」`rr=+4` 由 sf=0 變 **sf=7 px**（台帳見 §2.2）|
| `CS_LEN_MAX` | 72 | 丝長封頂 | 光柵步數有界＋`CS_RAIL` 定義；3.0 G ⇒ 67 px ⇒ 頭份變窄（未收口 §8.5）|
| `CS_DOT_LEN` | 2 | `ln ≤` 呢格 ⇒ 畫圓點唔畫線 | 0 G 形態由呢條決定；**呢格以下先有「大細」問題** |
| `CS_G_MAG_SHIFT` | 2 | §159 合矢量 `\|G\| ≈ gmax + (gmin>>2)` | 丝長＋色表共同來源；整數八角形近似，誤差 **+6.1% / −11.6%**（解析極值，見 §3.5）⇒ 唔准改 sqrt、唔准落浮點 |
| `CS_LEN_EXT_STEP` | 12 | `[CS] ext=` 取證桶寬（sf/12 ⇒ 0..6）| 僅取證，唔係繪製輸入 |
| `CS_LW_BASE` | 2 | 線寬 = 2 + dq>>8 ⇒ 2..4 px（**僅拉丝**；圆點時 `lw` 欄改承載尺寸帶）| 只向 X 生長 ⇒ 零推送賬；參考實測 2.1..4.8 |
| `CS_LI_BASE` | 5 | 頭部亮度級 = 5 + dq>>6 ⇒ 7..15 | 「近嘢亮」；參考峰 73..248 |
| `CS_DOT_CORE_BOOST` | 3 | 圆點核心抬級（**只食 t=2**）| 淡入上限要預留呢 3 級；§159 判據由 `lw ?` 改做 `t >= 2` ⇒ t=0/1 構造上唔准抬（否則「遠嘅細但最亮」＝深度判詞反轉）|
| `CS_DOT_T1_Q8` | **192**（§159：256→192）| dq &lt; 呢格 ⇒ 最遠帶 t=0（盒 3×3）| 帶界連同大細一齊落調 ⇒ **池（dq span）**佔比 遠 12.5%／中 37.4%／近 50.1%（513 格均勻現算，V2 閘 7d 釘住）；⚠ 呢個唔係**屏上**佔比，見 `CS_DOT_T2_Q8` 嗰行＋§8.7 |
| `CS_DOT_T2_Q8` | **384**（§159：512→384）| dq ≥ 呢格 ⇒ 最近帶 t=2（5×5＋四臂，外接 **7×7**）| 三帶全部比 §158d 大一檔（3/5/7 vs 2/4/6）＝判詞①「太細要加大」；⚠ **池 50.1% ≠ 屏上**：屏上每帶計數仲要食停留時間（`dy ∝ dq` ⇒ 快嗰啲過得快），端口 ①b 實測屏上 遠 **8.5**／中 **12.8**／近 **11.2** 粒＝26/39/35%（dwell 模型 Σ(1/dq) 預測 25.2/43.0/31.8 ⇒ 對埋）⇒ **唔准引用「近帶 26 粒」做板上實數**（§8.7）|
| `CS_TILT_K` | **140**（§159：90→140）| 剪切斜率（斜度＋橫漂共同來源）| **未收口**：加敏之後 0.13 G 已經 4.0°／0.5 G 15.3°；工作點懸案照留（§8.2）|
| `CS_TILT_MAX` | 128（±0.5 px/px ≈26.6°）| 剪切鉗位 | ⚠ §159 起佢**同時**係斜度上限＋橫向速度上限（`\|vx\| ≤ 半速`）⇒ **≈0.93 G 就頂死**（旧版 ≈1.42 G）：大彎斜度飽和得更早（§8.6）|
| `CS_LAT_SIGN` | **−1**（§159：+1→−1）| 剪切符號 | 出廠改做「場行虛擬力方向」（右彎＝橫 G＋ ⇒ 場向左）＝用家判詞②「反方向」；⚠ 仍然係 A/B 旋鈕，最終由用家對住塊板拍板（§8.1）|
| `CS_HOT_MIN_Q8` | **16**（§159：32→16 ⇒ 0.0625 G）| 切熱表門檻（食**合矢量** ag）| 城市輕彎都紅 ⇒ §8.3 由「懸案」升級做「已知代價」；要退回照改呢粒，唔准加第二條閘 |
| `CS_HOT_ON_POS_G` | **1** | 1=加速都食熱表（照參考圖）；0=退回 §148 | 同 §148 衝突 ⇒ 做掣唔做辯論 |
| `CS_ACCEL_NUM_Q8`/`DEN` | 128 / 15 | raw→G（÷30）| **刻度懸案，只准郁呢一对**（§8.1）|
| `CS_G_CEIL_Q8` | 768 | ±3.0 G 鉗位 | 訊號衛生 |
| `CS_FB_MIN_Q8` | **8**（§159 新）| 仲裁閘：`\|raw76 g_q8\| ≤ 呢格`（≈0.03 G）⇒ 允許兜底上位 | 0 ⇒ 永不食兜底（退回 §158）；調大 ⇒ raw76 真值被推走。⚠ 呢條係**取大仲裁**唔係相加／平均（§2.2）|
| `CS_FB_MIN_SPEED_KMH` | **20**（§159 新，喺 **NaviUI 餵方**）| 車速低於呢度 ⇒ 橫向兜底餵 0 | 泊位扭盡舵唔准有反應（判詞③ 閘）；細 ⇒ 泊車起場，大 ⇒ 城市彎道無效 |
| `CS_ACCEL_LON_SIGN`/`LAT_SIGN` | **+1 / +1** | raw76 兩欄落屏符號 A/B 旋鈕 | ⚠ 只校**總線落屏**符號；`set_g_fallback()` 餵方已自帶符號定義 ⇒ 收口時郁呢兩粒、**唔准郁餵方** |
| `CS_TAU_LON_MS`/`LAT` | 90 / 90 | EMA τ | 城市 +4tic 落定 ≈0.36 s；代價＝纹波（丝長抖 <1 px）|
| `CS_BRAKE_HOLD_MS` | 500 | 熱調保持窗 | ⚠ §159 起呢個窗食嘅係**仲裁之後**嘅目標 `lon_t`（旧版食 `accel_lon` 原樣 ⇒ 兜底落煞構造上開唔到窗）|
| `CS_PUSH_MIN_MS` | 33 | 自主補推節流 ≈30 Hz | 落刀次序第一位（最便宜嘅省錢刀）|
| `CS_LEVELS`/`FADE_STEP_PER_S` | 16 / 32 | 淡入級數／速度 | 入退場 ≈0.5 s（§173：8→32，交棒 delay 嘅星場賬）|

**DRAM 帳（§159 老實報）**：池本身 52×28 B 冇變（`x_q8` int32 同 `psgn` int8 全部由原本嘅填充位吸收
⇒ `static_assert(sizeof==28)` 照守）。新增全係**全域 statics**（仲裁四欄 `rl/rr/el/er`、`s_vy_q8`、
兜底 `s_fb_*`、`s_raw_*`）⇒ `-cs` 映像 RAM 147,332 → **147,388 B（+56 B）**，Flash 2,448,981 →
**2,449,349 B（+368 B）**；出貨映像（無 `HUD_CYBERSTAR`）145,744／2,442,917 **逐位冇郁**。

（`CS_VZ_*`／`CS_VP_*_GAIN`／`CS_FOCAL_Q8`／`CS_Z_NEAR/FAR`／`CS_STREAK_V_SHIFT`／`CS_STREAK_F_MAX`
／`CS_PX_WIDE`／`CS_R_SPAWN_OUT` 全部已連同透視路徑一齊刪走——見 §9，唔准当仍然存在。）

---

## 7. 已實測證據（唔係推測；AI 可反駁但請用同一套量法）

### 7.1 鏡像／端口（host，逐字對抄固件整數路徑：xorshift32＋C 向零截斷，`dt=33 ms`）
**形態對帳**（呢條先係 §158 嘅立論基礎）：

| 量 | 舊徑向模型（§157）| 參考圖 | §158 平行剪切場 |
|---|---|---|---|
| `corr(丝長, 距中心半徑)` | **+0.92**（＝放射圖案）| **+0.09** | 結構上無相關（丝長只食 `\|G\|·dq`，同位置脫鈎）|
| 0 G 巡航丝長 | len p50 **22 px**（速度加性底）| 純圓點 | `sf=0` ⇒ dot 分支，35 粒 6 px 圓粒（參考 33 粒 5–6 px）；**§158d 起 35 粒按 `dq` 分三帶 2/4/6 px（12/20/3 粒）⇒ 見 §7.1b，兩版本皆未上板判「大細」** |
| 1.35 G 丝長散布 | 一齊長一齊短（∝半徑）| p10 17／p50 27／p90 39／max 60 | p50 **29**／p90 **49**／max **53** px（`ln = L·dq`）|
| 屏上可見粒數 | — | 33 粒 | 巡航 **35**／+1.35 G **38** 粒（`CS_MAX_PARTICLES` 44→52 嘅依據）|

**成本**：巡航 0 G ink **700 px/幀**；+1.35 G ink **3,026 px/幀**；推送帶 **441..461 行**
⇒ 自主補推上界 ≈27 ms（§131 模型）。**DRAM**：52×28 = **1,456 B**（舊 44×48 = 2,112 B，減 656 B）。
**收斂**：同 §155/§156 嗰套（繪製 ≡ 擦除、退場全黑、`pdrawn` 歸零）——口徑冇改，改嘅係幾何。

### 7.1b §158d 圓點三帶（host 端口 A/B，**未上板**）
（`/tmp/cs158/fw158.py` 係一次性驗證端口、**冇入倉**，每次要用就照 §7.1 口徑逐字重抄固件整數路徑；
掣喺環境變數唔喺源码 ⇒ 兩條命令之外零差別。）
同一端口、同一 xorshift 種子、同一 300 幀，唯一分別係一個環境掣：
`CS_TIERS=off python3 /tmp/cs158/fw158.py` ⇒ 圆點一律食最近帶（幾何逐字退回 §158 原版）；
`CS_TIERS=on`（預設）＝落地版。以下全部係嗰兩條命令嘅實際輸出：

| 量（巡航 111 km/h @0 G）| §158 原版（`off`）| §158d（`on`）| 判嘅係乜 |
|---|---|---|---|
| 屏上粒數 | 35 | **35** | 密度冇郁 ⇒ 本批唔係「把場縮細」，係「把遠嘅收返」|
| 逐粒外接高 h p50/p90/max | **6/6/6**（成場一樣大 ⇒ 遠近淨餘亮度）| **4/4/6** | 「快嘅大粒、慢嘅細粒」呢條賬構造上建立咗 |
| 三帶粒數（按 `dq` 分帶）| — | 遠 12／中 20／近 **3** | ⚠ 見下面第 1 條（樣本偏斜）|
| 峰亮（RGB 最大通道，0..255）| 200..252 | 遠 **168..176**／中 **220..252**／近 **252** | 三帶**零重疊** ⇒ 「近嘅光、遠嘅暗」成立；靠嘅正係 t=0 唔食 `CS_DOT_CORE_BOOST`（否則遠帶反而最亮，判詞反轉）|
| ink | 700 px/幀 | **428 px/幀（−39%）** | 光柵賬落返去 |
| 推送帶 | 441 行 | **438 行** | 帶係聯集，細粒唔使多推行（3 行 = 0.18 ms）|
| city +4tic／warp 1.35 G／regen −19／corner +25+17 嘅 ink | 425／3,026／1,792／1,544 | **一字唔改** | 拉丝分支零改動（`ln > CS_DOT_LEN` 先決定行邊條路）|
| 五條退場路（由上面五格切 P）`residual_px` | 0 ×5 | **0 ×5** | 三帶冇打破 self-erase 收口（§4.2 嗰個 `residual_px=24` 草案就係喺呢度被捉）|
| long-run 4,000 幀混合訊號最大 ink | 1,856 | **1,856** | 冇無界增長 ⇒ 唔係 leak 家族 |

⚠ 兩條要老實講，唔准當已證：
1. **近帶只有 3 粒**（按 `dq` 跨度應該 ~25% 即 ≈9 粒）：52 粒池嘅 xorshift 樣本只得 6 粒
   `dq ≥ 512`（11.5%）⇒ 「大粒」喺板上會偏稀。呢條係**取樣**帳唔係算式帳，但正正因為咁，
   上板判「近嘅大粒太少」時**唔准另開旋鈕**，正解係落調門檻：實測
   `CS_DOT_T2_Q8` 512→448 ⇒ 近帶 3→**6** 粒、h p50 4→6、ink 428→**440**（+12 px/幀）、推送帶照 438 行；
   再落 440 ⇒ 近帶 7 粒、ink 444。成本係線性嘅，眼睛先係閘。
2. §158 嗰版「35 粒 6 px 圓粒」係對住參考圖 33 粒 5–6 px 校出來嘅；§158d 把**遠帶收到 2 px、
   中帶 4 px** ⇒ 平均比參考圖細。若用家判「細得滯」，正解係抬近帶（t=2 加臂長／加盒），
   唔係把三帶改返一格（改返一格＝遠近賬又冇咗）。
⚠ **§159 對上面兩條嘅更正（本檔自身嘅口徑翻轉，唔准再引用舊文）**：
①帶界最終唔係 448/440 而係 **192/384**（同尺寸帶一齊落一档，見 §6）；
②上面第 1 條講「近帶得 3 粒係**取樣**帳」——**呢句係錯嘅**：屏上每帶幾多粒仲要食**停留時間**
  （`dy ∝ dq` ⇒ 大 dq 過得快），故「池期望」同「屏上實數」係兩條數，永遠對唔埋。
  §159 端口 gate ①b 實測屏上 遠 8.5／中 12.8／近 11.2 粒＝26/39/35%（dwell 模型 25.2/43.0/31.8）
  ⇒ 判詞由「取樣方差」改做「結構性 dwell 帳」（§8.7）；舊文嗰句留喺度係為咗記低邊度錯過。

### 7.1c §159 場幾何 host 端口 `tools/cs_field_port.py`（**入倉**，未上板）
舊 §7.1b 嗰粒端口屬一次性驗證、冇入倉 ⇒ 本批將佢升級做**常設判詞機器**（12 條 gate ＋ `--anti` 反證）：
逐字抄 `updateTelemetry` 逐粒段 → `cs_put` 雙閘 → `cs_paint_slice` self-erase，落喺 466×466 抽象
framebuffer 數像素；常數全部 import 自 `hud_simulator_v2`（⇒ 真相仍然一份，呢度只多一個讀法）。

| 判詞 | 場景 | 實測（`py tools/cs_field_port.py`）|
|---|---|---|
| 屏上有粒 | 0 G 巡航 400 幀 | ink 均值 **715 px/幀**（峰 937／尾 636）；重生 0/52；最長存活 **115 幀** |
| **屏上三帶計數（①b，本批新）** | 0 G 巡航 400 幀（後 300 幀均值，食 `pdrawn` 憑證唔食 `visible`）| 遠 **8.5**／中 **12.8**／近 **11.2** 粒＝**26/39/35%**（近帶 min/max **5/17**）；池 span 期望係 12.5/37.4/50.1 ⇒ **兩條數唔准混**：屏上比例仲要食停留時間（`dy ∝ dq`），dwell 模型 Σ(1/dq) 預測 25.2/43.0/31.8% 同實測對埋 ⇒ 「近帶 26 粒」構造上落唔到屏（§8.7）；本 gate **唔設佔比閘**（把模型當真相就係第二份判據），只要求三帶都要有粒 |
| 方向反號 | rl=−19（0.63 G 煞車）| `flow_sgn=−1`、`\|vy\|=153.2 px/s`、ink **1,944** ⇒ 向上掃**照郁**（唔係凍屏）|
| 淨橫向有反應 | v=25 rr=+4 | sf=7、shear=−18、ink **684** |
| 大橫 G 唔准塌 | rr=+30 ×800 幀（x 出口構造上會清空成場）| shear=−128（頂死 `CS_TILT_MAX`）、後段 ink **2,115** |
| 退場收口 | D→P（0 G 圓點）| 入場峰 ink=750 ⇒ **residual 0 px**（落筆總數 376,118）|
| **長丝退場（槍③ 正身）** | rr=27 拉丝 ⇒ 退 P | 「重生時仲拖住舊筆」**1 次**／400 幀 ⇒ **residual 0 px**（插返 `psgn=0` 就變 **80 px**）|
| 長程唔准越睇越冇 | 3000 幀混合訊號（加速／煞車／彎道輪替）| ink 最小值 **265**、零幀數 **0**；翻號後退場 **residual 0** |
| 推送賬 | 巡航／長丝 p95 | rows **443 / 426** 行（×0.06 ms ≈ 26.6 ms／25.6 ms 上界）|

**反證（`--anti`）三槍全部捉到** ⇒ 判詞機器有牙：
| 插返嘅槍 | 症狀 | 邊條 gate 響 |
|---|---|---|
| ① 入場平面寫反 | ink 715→**5**、重生 44/52 | ink＋重生 |
| ② 假 `ln_cap` 第三閘 | ink→**0**、重生 52/52、存活 **0 幀** | ink＋重生＋存活 |
| ③ 重生清 `psgn` | ink 照 2,110（**完全睇唔出**）、退場 residual 0→**80 px** | 只有長丝退場 gate 響 |
⚠ 槍③ 教咗一手：**判詞機器都要有場景先至有牙**。0 G 全場圆點（`ln ≤ CS_DOT_LEN`）構造上撞唔到
「重生拖舊筆」（實測 0 次 coincidence）⇒ 用同一個 0 G 場景去驗 self-erase 閉環係**假綠**；
本批 ⑤／⑤b 兩格並存就係為咗唔准再用 ⑤ 代答 ⑤b。

**端口嘅已知邊界（唔准當已證）**：`_paint` 一律行全帶 `y=0..465`（＝`present()` 嗰條路），
**冇鏡像 `composite()` 嘅 LVGL 分片**（20~24 行一刀、跨刀舊筆要下一刀／下一幀先收口）⇒
「延遲結清」呢條路本端口構造上睇唔到，涉及佢嘅結論全部屬 §8 未收口懸案。

### 7.1d §172 重跑（抬 `CS_FLOW_BASE_Q8` 40→100 px/s，同一份端口、同一組劇本）
用家板上判詞「**賽博粒子流沒有 G force 只會輕微移動**」。量出嚟嘅病灶（推送節拍 33 ms，深度 1.0 粒）：
40 km/h 每幀 **3.84 px**、0 G 泊車 1.32 px ⇒ 圆點三帶外接 3/5/7 px，位移低于一粒本身＝「原地震」，
構造上睇唔到方向。抬 base 之後同一格 5.82 px／3.30 px。**代價帳（三檔 base 逐字對照）**：

| 格 | base 10240（板上 §159）| base 25600（§172）| 判嘅係乜 |
|---|---|---|---|
| ① 0 G 巡航 ink 均值／峰／尾 | 715 / 937 / 636 | **696 / 933 / 705** | 光柵帳冇升（流速只縮停留時間，唔加落筆格數）|
| ① 最長存活 | 115 幀 | **82 幀** | dwell 縮短 ⇒ 重生頻密（本格就係代價本身）|
| ①b 屏上三帶 遠／中／近 | 8.5 / 12.8 / 11.2 | **9.2 / 12.9 / 10.1**（近帶 min/max 5/17→**6/17**）| 快嗰啲過得快 ⇒ 屏上比例微移；**唔准**把呢組數當板上實數（§8.7）|
| ⑤ 退場 residual | 0 px（落筆 376,118）| **0 px**（落筆 361,782）| self-erase 閉環喺新刻度照收口 |
| ⑤b 重生拖舊筆 | 1 次 | **11 次** | ⚠ 流速抬 2.5× ⇒ 「拖舊筆離帶」多 10 倍，而 residual 仍 0 ⇒ 呢條先係新刻度下真正被壓測嘅路（槍③ 家族）|
| ⑥ 3000 幀 ink 最小值 | 265 | **176**、零幀數 0 | 越睇越冇嘅下限被拉低 ⇒ 閘 ⑥ 仍食「>0＋唔准零幀」，唔准改判據 |
| ⑦ 推送帶 rows p50（巡航／長丝）| 413 / 393 | **417 / 395**（p95 442／432）| 推送帳冇郁 ⇒ 「抬 base 唔使重算推送」有實數 |
| 編譯 | RAM 152,640 B／Flash 2,465,781 B | **RAM 152,640 B／Flash 2,465,785 B** | 一粒 #define ⇒ Flash **+4 B**、DRAM **0 B**（對照組＝原樣還返 base 嘅同一棵樹重砌，逐字同板上映像）|
`--anti` 三槍喺 §172 常數下全部照響；V2 新增閘 7e（40 km/h @0 G 每推送幀位移 ≥5 px，舊值 3.84 正響）。

### 7.2 板級 `[CS]`（1 Hz，`-cs` 映像，`LOOP=3 py -u tools/inject_scenarios.py starfield_demo`，2026-10-19）
⚠ **呢張表有兩條時間線，唔准混**：`板回讀` 一欄屬 **§158 映像**嘅實測（嗰版 K1=46、丝長只食縱向、
flow 恆正），§159 未重燒 ⇒ 板值只可以當「§158 嗰版嘅形態對帳」睇，**唔准引用做 §159 判詞**；
`§159 預測` 一欄係**現行** `tools/inject_scenarios.py` 印出嘅 `[cs158]` 行（逐字抄落去）。
⚠ **2026-10-21 指針**：§159／§172／§173 而家先至第一次落板（板入面係 `-charge` 映像，
`HUD_CYBERSTAR=1`；§159 一批自述「未燒未枱架」），第一次喺新常數下**跑完整條 `starfield_demo`**
⇒ 板級實數見 §7.5。本節兩欄都變成歷史帳：`板回讀`＝§158 映像舊數（只作形態對帳）、
`§159 預測`＝已兑现嘅推算；**唔准引用本節「未上板」三個字**。
⚠ **§172 又再移動咗一次**：下表 `|vy|` 全部屬 §159 常數（base 40 px/s）；§172 抬 base 之後同一組劇本嘅 `|vy|` 逐格改做 ① 115.3／② 106.6→228.8／③ 178.2／④ 249.7／⑤ 682.0／⑥ 232.2（vy −232.2 ↑）／⑦b 147.7，`sf`／`shear`／色表**一格冇郁**（分工唯一性嘅實證：抬流速只郁流速帳）。現行數以 §7.1d 嗰張為準。

| 格 | 輸入 | §158 映像板回讀（歷史）| §159 現行 `[cs158]` 預測（未上板）| 判嘅係乜 |
|---|---|---|---|---|
| ① 淡入基線 | v=8 rl=0 | `sf=0`、`lon=0`、`lvl` 爬升 | `sf=0 ext=0 \|vy\|=55.3 vy=+55.3(↓) 色=青` | 0 G 必須係**圓點**（根三收口）＋青表 |
| ② city 0→60 / 14 s | rl=+4 恆定 | `sf=6`、`lon=34` 全程唔郁 | **`sf` 恆 7**；`\|vy\|` 42.7→164.8 px/s 只由車速爬；色=熱 | **速度唔准入丝長**：車速只推流速（K1 46→60 ⇒ 6 變 7，斜率帳照同一條）|
| ③ tip-in | v=30 rl=+8 | `sf=11` | `sf=15 lon=68 \|vy\|=110.2(↓)` | 低段 `CS_LEN_K1`（+8 tic ⇒ 0.267 G）|
| ④ 日常全油門 | v=40 rl=+25 | `sf=17`、`lon=213` | `sf=21 lon=213 \|vy\|=164.8(↓)` | 高段 `CS_LEN_K2` 收斂 |
| ⑤ **參考圖檔** | v=160 rl=+41（1.35 G）| `sf=23`（用家目視＝紅雨）| `sf=27 lon=349 \|vy\|=581.1(↓) 色=熱` | 對住用家第二張圖判形態 |
| ⑥ 動能回收 | v=40 rl=−19 | `sf=15`、`lon=−162`、**flow 79.6 px/s（同速 0 G 係 116.4）＝拖慢** | `sf=19 lon=−162` **`\|vy\|=153.2 vy=−153.2(↑向上＝G 反方向)`** | ⚠ **呢格係 §159 對 §158 嘅口徑反轉**：旧版實測「又長又慢」，新版構造上係「又長**又快手向上**」（判詞②）⇒ 板值同預測必然唔同，唔准當回歸 |
| ⑦ 彎道剪切 | v=40 rl=+25 **rr=+17** | `sf=17`、`lat=145` | `sf=22 lat=145 shear=−0.309 px/px` | 剪切要**有丝先睇到**；sf 由 17→22 係因為食**合矢量**（縱+橫一起計）|
| **⑦b 城市彎道（§159 新格）** | v=25 rl=0 **rr=+4**（0.13 G）| —（旧版呢格 `sf=0`＝完全冇反應，就係判詞③ 嘅原始投訴）| `sf=7 lat=34 shear=−0.070 \|vy\|=87.7(↓)` | **判詞③ 嘅收口欄**：淨橫向都要有丝長＋斜度 ⇒ 上板就係睇呢格有冇數 |
| ⑧ 退 P | gear=P | `lvl→0`、`act=0`、`rows=0`（三圈每條退場行都係 0）、`px` 由 8,513／11,148 歸 **0** | 預期 `lvl→0 rows=0 px=0` | self-erase 閉環收口（面板全黑）|

⚠ 欄位邊啲係板上印、邊啲係鏡像算，要分清楚：`[CS]` **冇** flow／shear／hot 三欄（只有
`lon/lat/lvl/act/v/rl/rr/sf/ext/rows/px`，§159 加 `mag/vy/el/er`）⇒ 流速同剪切係**推出來嘅預測**，
色同形態先係用家目視。要將呢三欄變成板級實測，就得喺 `HUD_DEBUG_UI` 嗰行加欄（改取證行＝改
`NaviUI.cpp`，要重燒）。

本節數值出自 `LOOP=3` 三圈連跑（`/tmp/cs158_loop3.log`：139 條 `[CS]`、退場 7 行），
**三口徑逐格穩定值三圈全數對齊**（②`sf=6` 共 41 抽、③11、④17、⑤23、⑥15、⑦17；`lon` 34/68/213/349/−162）。

**光柵旁證**（`px=` 係光柵**嘗試**粒數/秒，÷ 幀率 ≈30 即每幀粒數；只取 `lvl=16` 淡入完成後嘅抽樣）：

| 格 | 板上 px/秒 p50（max）| ≈ px/幀 | §7.1 端口 | 差 |
|---|---|---|---|---|
| ①/⑧ 0 G 圓點 | 23,011（25,870）| 767 | 700 | +10% |
| ② city（`sf=6` 恆）| 17,785（28,740）| 592 | — | 比圓點格仲細：車速只推 flow，丝長未起 ⇒ 光柵賬由 dq 分布話事 |
| ⑤ 160 km/h +1.35 G | 87,916（**103,952**）| 2,930 | 3,026 | **−3%**（峰值抽 3,465＝+15%）|

⇒ 板上行嘅就係鏡像嗰條路徑（呢條係旁證，唔係抄宣稱）；板級峰值 `px=` **103,952 粒/秒**出自 ⑤，
唔係 ⑥／⑦。

⚠ **1 Hz 取證必食 EMA 瞬態**：τ=90 ms 只係物理落定時間，但取證行每秒先一條 ⇒ 每格**第一條**常讀半值
（第 1、2 圈實測 `sf` 2→6／10→11／15→17／18→23／12→15；第 3 圈格距夠長，首抽即 6/11/17/23/15）。
判詞一律食**穩定值**，唔准拿首抽當漂移。同一條數嘅反證：`rl` 由 +25 退 0 嘅中間抽讀到 `lon=32 sf=5`
＝`CS_LEN_K1` 條數 32·46>>8=5，而 32 正正係 `CS_HOT_MIN_Q8` 嘅色閘邊界 ⇒ 嗰個 G 級已食熱表（落 G 尾，
唔係 bug，但坐實「+4 tic 級別就係紅色」）。

⚠ 兩條賬未清，唔准講「改咗但冇代價」：
① **`render p50` A/B 本批未重跑**（`[FRAMESTAT]` 結構性睇唔到環直寫 ⇒ 要用 `-rdiag` vs `-cs-rdiag`
＋`carpet_sweep_d` 先量到；靜態前景會令兩邊讀 0，唔准用）；
② 板上 `rows=` 三圈實測 **323–466** ⇒ 接近整屏高（場鋪满環），推送賬仍係 §131 嗰筆（≤28 ms），
只係呢條代價主要体现喺**吞吐**而唔係單幀渲染時間（§7.3 已量過）。

⚠ 老問題三圈再現 1 次（139 抽得 1，包喺 clamp 內）：`v=402 rl=0 rr=124 lat=758`——raw76 定時錯位幀，
`CS_G_CEIL_Q8` ±768 收住、該抽 `sf=0` 唔受影響 ⇒ 属**封包層**帳，唔係星場嘅活（§156 已記同一格）。

### 7.3 代價 A/B（**§146 欠住嘅判詞，§155 時代已閉環；數值仍係目前唯一板級成本基線**）
單變量對照：`-rdiag`（無星場）vs `-cs-rdiag`（多 `-DHUD_CYBERSTAR=1`），
同一条 `carpet_sweep_d` 行程，兩邊各 2 抽：

| | render p50 | render mean | 幀吞吐 fps | period p50 |
|---|---|---|---|---|
| `-rdiag`（基線）| 120 ms（桶邊）| 98–122 ms | 7.9–8.0 | 150 ms |
| `-cs-rdiag`（星場）| 120 ms | 99–103 ms | 7.1–7.3 | 150 ms |

⇒ **`render p50` 漲幅 <15% 判詞通過**；真正付嘅係**吞吐 ≈ −8%**（一秒少畫一幀）。
第 1 抽曾見 `period p95=250`，第 2 抽冇復現 ⇒ 判為節拍 aliasing，唔係系統性。
⚠ 呢張表係**徑向模型**量嘅；§158 光柵量同池大小都變咗（52 粒、ink 3,026 px/幀），
故 §158 落板後要重跑一次先准講「一樣嘅代價」。


### 7.4 §159 返板判詞（2026-10-21 **已燒** ⇒ 板級數見 §7.5；本節留低做量法清單）
⚠ 舊標題「全部未燒」已作廢：板入面而家係 `-charge` 映像（星場代碼＝`3a04790` 棵樹），九條狀態改成——
**串口四條（① 取證欄齊／② 判詞③ `sf>0`／③ 判詞② `vy` 反號／⑦ self-erase 串口一半）已喺 §7.5 收口**；
⑥ 仲裁只收到「枱架一半」（`el≡raw76` ⇒ 兜底未上位），**實車總線有冇數仍未證**；
④ 大細＋密度、⑤ 橫向符號、⑦ 嗰半个「面板全黑／冇半條渣」＝**用家目視拍板，未答**；
⑧ 成本 A/B **未跑**（板入面唔係 `-cs-rdiag`，呢條要另燒量測組先量到）；
⑨ 訊號衛生：本次 51 抽零越界（`v ≤ 160`、`|rl| ≤ 41`、`|rr| ≤ 17`）⇒ 舊 `v=402/rr=124` 呢次冇復現，
唔算收口，只算「本次冇碰上」。
本批一改晒喺渲染／取證／閘路徑，枱架答唔到嘅只有下面呢啲；每條都標明係**串口實數**定**目視**。

1. **（串口）先證取證行齊唔齊**：開機 1 Hz `[CS]` 行要出現 §159 新增四欄 `mag= vy= el= er=`。
   冇呢四欄＝燒錯映像（`HUD_DEBUG_UI=0` 或唔係 `-cs`），後面所有判詞作廢。
2. **（串口）判詞③ 收口格**：枱架打 `starfield_demo` 嘅 ⑦b 格（v=25、rl=0、**rr=+4 tic＝0.13 G**）⇒
   板回讀 `sf` 必須 **>0**（§158 之前呢格構造上係 `sf=0`＝用家投訴嘅原始現場）＋`lat` 唔准 0。
   呢條係本批**唯一**「用家實車投訴 → 板級可證」嘅硬判詞。
3. **（串口）判詞② 方向**：同一格由 `rl=+25` 切 `-19` ⇒ `vy=` 必須由正變**負**（成場向上掃），
   唔准只係轉色／變慢。呢條證嘅係「流速帶號」有冇真係落到屏（`flow_sgn` 只喺鏡像／端口有數）。
4. **（目視）判詞① 大細＋密度**：0 G 巡航對住屏數「大粒」有幾多——端口屏上均值 **近帶 11.2 粒
   （最差幀 5 粒）**；嫌稀照 §8.7 嘅合法槓桿（`CS_MAX_PARTICLES`／`CS_DQ_MIN_Q8`，兩條都有代價），
   **唔准另開密度旋鈕**，亦唔准引用「池期望 26 粒」當板上應有數。
5. **（目視，拍板條）橫向符號**：右彎 ⇒ 期望「場向左飄＋丝向右斜」（出廠 `CS_LAT_SIGN=−1`）。
   睇落反咗只准郁呢一粒；`CS_ACCEL_LON_SIGN`／`LAT_SIGN` 係**另一條**（總線落屏符號），
   兩粒唔准一齊改（§8.1）。呢條枱架構造上答唔到——只有用家對住塊板拍板。
6. **（串口）仲裁歸屬**：直路定速行車時 `el≈rl`（raw76 食住）；若 `rl≈0` 而 `el≠0` ⇒ 兜底上位＝
   實車橫向／縱向總線欄位近零，用家投訴②嘅根因假設（§8.8）坐實，屆時先講「兜底要唔要留」。
7. **（目視＋串口）self-erase 閉環**：每次退 P ⇒ `rows=0 px=0` 且面板**全黑**；掃舵／翻號過程中
   唔准見到「上一条丝留低嘅半條渣」（§9 槍③ 就係呢類失效，端口 residual 恒 0 唔代表板上必然，
   因為 `composite()` 分片延遲結清呢條路 host 未鏡像——見 §8.13）。
8. **（串口）成本 A/B 重跑**：`-rdiag` vs `-cs-rdiag` 同一條 `carpet_sweep_d` 各 60 s，判
   `[FRAMESTAT] render p50=`＋幀吞吐（§8.12：舊 −8% 數出自徑向模型，平行場之後唔可以沿用）。
9. **（唔准郁）訊號衛生**：`[CS]` 再見到 `rr=124`／`v=402` 呢類越界抽樣屬**封包層**（§8.14），
   星場已有 `CS_G_CEIL_Q8` 鉗位contain 住 ⇒ 唔准為咗呢啲抽樣喺視覺模組再加第二道 sanity gate。

### 7.5 板級 `[CS]` 實數（2026-10-21，`-charge` 映像＝§173–§175 批，星場代碼逐字等於樹 `3a04790`）
**來源帳（一條冇省）**：行程由 `3a04790` 嗰棵樹嘅**沙箱**跑——`/tmp/box177`（`git archive` 展開），
`tools/inject_scenarios.py` 嗰粒 blob ＝ `548b84e`（即 `3a04790` 入面嗰份）；**唔係**工作樹嗰份
（工作樹本檔已被另一粒 session 重寫到 `starfield_demo`／`[cs158]` 全部唔存在，`git diff` 739/135 行
⇒ 用錯份就係「用舊判詞評新板」）。映像＝`-charge`（`-cs`＋`-blegalaxy`＋`-charge-field` 三旗標刻意同開，
§170 立嘅規格），本次唔重燒：§176 已用「同樹重建 A/B」證明板入面嘅星場代碼同本樹零差異。
一圈行程（非 `LOOP=3`）：`[done] tx_frames=514 silent_ticks=0 rx_lines=692`、`[CS]` **51 條**、
`[cs158]` 預測行 9 條（由 V2 `CsGPMirror` **逐字對抄固件**現算，唔係抄死欄）；板面時鐘 01:45。

⚠ **以下全部板值係本次真讀，唔係抄預測**：每格取 `lvl=16` 之後嘅**穩定值**，每格**首抽**一律當 EMA 瞬態
（§7.2 已立嘅規矩：⑤ 首抽 `sf=26 mag=667`→穩定 27/681；⑦b 首抽 `lon=49 lat=58 sf=15`＝上一格尾）。

| 格 | 輸入（注入器印）| 板穩定值 `[CS]` | `[cs158]` 現算預測 | 判嘅係乜 |
|---|---|---|---|---|
| ① 淡入基線 | v=8 rl=0 rr=0 | `lon=0 lat=0 sf=0 ext=0 mag=115 vy=+115` | `sf=0 \|vy\|=115.3 色=青` | 0 G＝圓點＋青表；`mag` 差 0.3 px/s 係 Q8 向零截斷 |
| ② city 0→60 | rl=+4 恆 | **`sf=7` 14 抽唔郁**、`lon=34`、`mag` 隨車速 103→**220** | `sf` 恆 7／`\|vy\|` 106.6→228.8 | 速度**只**推流速、唔准入丝長；尾抽板 `v=56` ⇒ 現算 `flow(56,lon=34)=220.7` **逐字對住**（228.8 屬 `v=60` 嗰一刻，唔係差）|
| ③ tip-in | v=30 rl=+8 | `sf=15 lon=68 mag=178` | `sf=15 \|vy\|=178.2` | 低段 `CS_LEN_K1=60`（§159：46→60）落板 |
| ④ 日常全油門 | v=40 rl=+25 | `sf=21 lon=213 mag=249` | `sf=21 \|vy\|=249.7` | 高段 `CS_LEN_K2=11` 收斂 |
| ⑤ **參考圖檔** | v=160 rl=+41 | `sf=27 lon=349 mag=681` | `sf=27 \|vy\|=682.0` | 穿梭格形態（色屬目視，板上唔印 `hot`）|
| ⑥ 動能回收 | v=40 rl=−19 | `sf=19 lon=−162 mag=232` **`vy=−233`** | `sf=19 \|vy\|=232.2`（vy −232.2 **↑向上**） | **判詞②／§7.4③ 板級收口**：④→⑥ 同速、`\|lon\|` 同量級，唯一郁嘅係符號 ⇒「帶號流速」真係落到屏（§158 嗰版構造上永遠向下）|
| ⑦ 彎道剪切 | v=40 rl=+25 rr=+17 | `sf=22 lon=213 lat=145 er=16 mag=249` | `sf=22 shear=−0.309` | **合矢量分工板證**：④→⑦ `lon`／`mag` 兩個冇變（213/249）、`lat` 0→145、`sf` 21→22 ⇒ 橫向 G 只入丝長（经 `CS_G_MAG_SHIFT`），構造上入唔到 flow；剪切只郁 X |
| ⑦b 城市彎道 | v=25 rl=0 **rr=+4** | **`sf=7`** `lon=0 lat=34 er=3 mag=147` | `sf=7 \|vy\|=147.7` | **判詞③／§7.4② 板級收口**：淨橫向 0.13 G 都有丝長（§158 呢格 `sf=0` 就係投訴原始現場）|
| ⑧ 退 P | gear=P | `lvl` 16→12→0、`act=0`、`rows` 443→**0**、`px` 7,507→**0**、`v=0` 三抽照讀 `mag=100 vy=100` | `lvl→0 rows=0 px=0` | self-erase 串口一半（全黑屬目視，§7.4⑦）＋**§172 恆動底落板坐實**（見下面第 2 條）|

**五條帳，逐條有數**：
1. **取證行齊（§7.4①）**：51/51 條都有 `mag= vy= el= er=` ⇒ 映像冇燒錯、`HUD_DEBUG_UI=1`、
   `HUD_CYBERSTAR=1` 生效。後面所有判詞嘅前提就係呢條。
2. **恆動底 100 px/s（§172 核心）**：板 `v=0`（⑤→⑥→⑦→⑦b→⑧ 全程嘅停頓抽＋退場中 `lvl=12` 嗰抽）
   一律讀 `mag=100` ⇒ `CS_FLOW_BASE_Q8=25600` 落咗板。⚠ 「夠唔夠郁」仍屬目視（§8.4 只收到算式一半）；
   另外 ①/③/④/⑤/⑥/⑦/⑦b 七格 `mag` 同現算式差 **≤1 px/s** ⇒ §8.4 嗰句「111 km/h 312／160 km/h 406」
   由**推算**升級做**板上已驗嘅算式**（`v=160 rl=+41` 讀 681 vs 406＋1.35 G 加成，同 §6 嗰兩條數一致）。
3. **仲裁歸屬（§7.4⑥，只收到枱架一半）**：14 格逐格 `el` 跟 `rl`、`er` 跟 `rr`，符號全同
   （+4→3、+8→7、+25→24、+41→40、−19→−18、+17→16）。⚠ 呢度有**兩條**要分清楚：
   ①**差 1 tic 唔係數據差**——`NaviUI` 嗰條 printf 印嘅係 `effLonQ8()*15/128`（Q8→tic 整數回乘向零截斷），
   即「取證欄自己嘅表示法」嚟㗎；②**兜底一次都未上位**係因為注入幀本身就帶 `rl/rr` ⇒ 呢條只證
   「有 raw76 時仲裁照讓位」，**唔准引用做「實車總線有數」**（§8.8 條根因假設仍未證，只能實車答）。
4. **推送帶（§8.10 第二粒板樣本）**：`lvl=16` 嘅 46 抽 `rows` ＝ **332–447、中位 415**（峰 447 出喺 ⑥）
   ⇒ 對住端口同口徑 p50 **417**／p95 **442**（§7.1d 嗰格）：**中位差 2 行**，兩邊都唔使改口徑。
   帳仍係 §131（447 × 0.06 ms ≈ 26.8 ms 上界）；⚠ 呢條係**帶高**實數，唔係光柵實數（見下面嗰段）。
5. **訊號衛生（§7.4⑨）**：本次 51 抽零越界（`v ≤ 160`、`|rl| ≤ 41`、`|rr| ≤ 17`、`lon` 峰 349 < 768）
   ⇒ 舊 `v=402 rr=124` 冇復現。**只算冇碰上，唔算收口**（佢屬封包層，見 §8.14）。

⚠ **光柵旁證：八格全部板 ≥ 端口，但本次仍唔收口**（`/tmp/box177/tools` 而家以**同一份端口、同一組常數**
逐格餵到板入面嗰個輸入得嘅數——唔再係 §7.1c/§7.1d 嗰種「場景名相同但輸入唔同速」嘅对照）：

| 格（輸入）| 板 `px=` 樣本 p50（每秒**實際寫入**格：擦＋畫）| ÷30 ⇒ px/幀 | 端口 ink 均值（同速同 tic，400 幀後 300 幀，**只計畫**）| 板/端口 |
|---|---|---|---|---|
| ① v=8 rl=0 | 26,796 | 893 | 734.5 | **+22%** |
| ② v=56 rl=+4 | 21,248 | 708 | 560.1 | +26% |
| ③ v=30 rl=+8 | 46,692 | 1,556 | 1,475.1 | +5% |
| ④ v=40 rl=+25 | 75,911 | 2,530 | 2,027.3 | +25% |
| ⑤ v=160 rl=+41 | 91,488 | 3,050 | 2,629.8 | +16% |
| ⑥ v=40 rl=−19 | 56,871 | 1,896 | 1,851.3 | +2% |
| ⑦ v=40 rl=+25 rr=+17 | 73,317 | 2,444 | 2,120.7 | +15% |
| ⑦b v=25 rr=+4 | 25,520 | 851 | 605.5 | +41% |

方向**八格一致**（板 ≥ 端口，中位 ≈+18%）。呢條唔係「板上做多嘢」，係**兩邊數嘅唔係同一樣嘢**：
逐字核過 `cs_put`——`s_stat_px++` 只喺**真寫落去**嗰兩條分支發生（draw 支 `*px == 0`、erase 支
`*px == col`）⇒ `px=` ＝**實際寫入格數（擦＋畫齊計）**；端口 `ink = len(fb)` 只數「呢幀畫住嘅格」、
**唔計擦** ⇒ 板上口徑構造上必然 ≥ 端口，差额就係 §155d「先結清、後繪畫」要覆寫嘅舊筆帳。

⚠ 呢一手帶出**兩處舊文要改口徑**（唔准留低當冇發生）：
① §5.3 把 `px=` 講做「光柵**嘗試**粒數」係**錯**——進到迴圈但俾三條閘（x 界／slice 界／環帶閘）
`return` 咗嘅格根本唔進賬 ⇒ 已就地改做「實際寫入格數（含擦除）」；
② §7.2 嗰張「板上 px/幀 vs 端口 ink」旁證（＋10%／−3%）本質係拿**含擦**比**唔含擦**：⑤ 格读到
−3% 正正講明呢個對照唔算 apples-to-apples ⇒ 舊文「板上行嘅就係鏡像嗰條路徑」只可以當**形態旁證**，
唔准再當光柵成本對帳。本次八格（同常數、同輸入、同一次端口重跑）先係第一張有資格講比例嘅表。
⚠ 但 **÷30 仍然係約定、唔係量過嘅幀率**（本次 `[UI] … fps=` 讀 0.0/0.5/4.0–4.5 明顯唔能做除數，
`[FLUSH_SEG] refr≈60.4 ms` 又係另一條口徑）⇒ 上面「px/幀」一欄只可用嚟講**比例同方向**，
**唔准引用做板上落筆實數**；要收呢條账，必須連 §7.4⑧ 一齊做：`-rdiag` vs `-cs-rdiag` 同一条
`carpet_sweep_d`，食 `[FRAMESTAT] render p50=` ＋**真幀率**。喺嗰一步之前，§7.2 舊文「−3%／+10%」
同本表都只算**旁證**，唔准當成本已閉環（呢條就係 §8.12／§8.13 欠住嘅野）。

⚠ 交棒旁證（唔算 §173 判詞）：本次同場得 `[SWITCH] P>D first=40 bg=1 cs=147` ＋ `D>P first=0 bg=-1 cs=-1`。
讀法照 `main.cpp` 嗰段紀律：`-1`＝本次唔適用、`0`＝3 s 未收齊照印。`cs=147 ms` ＝由 P→D 邊沿到
`CyberStarfield::level()` 返到 `CS_LEVELS` 嘅時間——⚠ **本次未冷場**（切 D 之前 `lvl` 已係 8，淡入未歸零），
147 ms 對住「由 ≈11 級补返 16 級、32 級/秒」先至啱數；**真正嘅 0→16 應係 ≈500 ms，本次量唔到**。
`D>P` 嗰行 `first=0`＝返 P 之後 3 秒內 `g_lvFlushCount` 冇遞增（P 靜止＋場已退 ⇒ 構造上可以零推送），
本批未逐幀追，**唔准當失效，亦唔准當 §173 判詞收口**（§7.4 嘅手感條仍然只屬目視）。

**本次收咗／未收**：串口判詞 §7.4 第 **1／2／3／7(串口一半)** 條收口，第 **6** 條收到枱架一半，
第 **4／5／8** 條零進展（4、5 屬用家目視，8 要另燒 `-cs-rdiag`）。星場代碼本次**零改**（文書＋取證讀數）。
---

## 8. 未收口懸案（請 AI 逐條挑戰／提可量測驗證法）

⚠ §159 本節成段重寫：舊文嘅值（`CS_TILT_K=90`、`CS_HOT_MIN_Q8=32`、三帶 2/4/6、「近帶 3 粒」）
已被本批出廠值取代，照舊文調參會調錯檔。條文編號係 §6／§0c 引用嘅座標，**郁內容唔准郁次序**。

1. **÷30 刻度＋三粒符號旋鈕全部未上板收口**：一日實車單樣本。枱架用兩粒 G-Force 滑桿打 `rl/rr`，
   `[CS] rl=/rr=/el=/er=` 對帳（§159 新增 `el/er` 兩欄就係為咗呢條：邊條來源贏仲裁板上直接讀到，唔使猜）。
   ⚠ 2026-10-21：呢三粒掣而家**已經喺板度**（§7.5 嗰粒 `-charge` 映像），唔使再等重燒——
   但「上板」唔等於「收口」：符號類判詞构造上只能由用家對住實車／實盤答，枱架注入嘅 `rl/rr` 係
   我哌自己送落去嘅，答唔到「總線正負對應左／右」呢條。
   唔啱只准郁 `CS_ACCEL_NUM_Q8/CS_ACCEL_DEN` 一pair，唔准加第二條來源。符號有**三粒**且管嘅嘢唔同，
   收口時逐粒分清楚：`CS_ACCEL_LON_SIGN`／`CS_ACCEL_LAT_SIGN` 校**raw76 落屏**符號，
   `CS_LAT_SIGN`（現出廠 −1）校**落屏之後**嘅橫向方向（斜度＋橫漂一齊反）⇒
   「絲向邊邊斜」同「總線正負」係兩筆賬，唔准用一粒掣答兩條問題；兩條都只能喺車上答（枱架構造上答唔到）。
2. **剪切工作點＋參考圖 2.4° 嘅歸屬**：`CS_TILT_K=140`（§159：90→140）令 0.13 G ⇒ **4.0°**、
   0.5 G ⇒ 15.3°、**≥0.91 G 頂到** `CS_TILT_MAX`（26.6°）⇒ 城市彎道有斜度、大彎有鉗位。
   未答嘅係**加敏之後嘅工作點**：0.13 G 已經 4.0° 會唔會讀成「成場瀉低」？量法：同格跑兩檔
   `CS_TILT_K`（單變量 A/B 幀）＋`[CS] lat=`／`shear` 同目測斜角對帳。
   而參考圖嗰 **2.4° 偏斜**出自「160 km/h @ +1.35 G **縱向**」嗰張截圖，本模型縱向 G **唔推斜度**
   ⇒ 呢 2.4° 有兩個互斥解釋：①該幀另有 ~0.05 G 橫向（噉現行斜率比參考**仲陡**，`CS_TILT_K` 可能要**落**）；
   ②參考圖丝條本身唔嚴格垂直（掃描／畫筆失真，斜率根本唔使改）。**呢條唔係調參問題，係口徑問題**：
   如果用家認為「踩油門都應該有少少斜」，就要多一條來源入剪切（縱向 G 亦食），正正違反 §0 三口徑分工
   ⇒ 要郁先講點樣唔砌第二份真相。實車嗰邊要一張「已知係直路全油門」嘅相先答到 ①／②。
3. **熱表門檻 0.0625 G＝已知代價（唔再係懸案）**：`CS_HOT_MIN_Q8=16`（§159：32→16）＋
   `CS_HOT_ON_POS_G=1` ⇒ raw **+2 tic**（≈0.067 G，比食油門嘅pedal 死區還細）就**全場轉紅**。
   呢條係判詞③「輕微 G 都要有反應」買返嚟嘅代價，**同 §148「只有回收先紅」正面衝突**（故做掣唔做辯論）。
   嫌太紅只准郁 `CS_HOT_MIN_Q8` 或改 `CS_HOT_ON_POS_G=0`，唔准順手改丝長、唔准兩邊都改。
   量法：枱架 `rl=+2/+4` 兩格目測＋`[CS] mag=/hot` 對帳。
4. **流速刻度（§172 已抬 base，仍未收口）**：`CS_FLOW_BASE_Q8=25600`（恆動 100 px/s，§172 由
   10240 抬上嚟）＋ `CS_FLOW_K_Q8=1760`（斜率 1.91 px/s per km/h）⇒ 111 km/h 312、160 km/h 406 px/s。
   兩條未答：① 用家判詞「沒有 G force 只會輕微移動」係咪已經收口——只能由板上面測拍（100 px/s 係
   「每推送幀 3.30 px（泊）／5.82 px（40 km/h）」，若照樣嫌淡，下一檔 35840＝140 px/s，40 km/h ⇒ 7.14
   px/幀；若泊車／低速嫌「停緊車都落雨」，收返 15360＝60 px/s）；② 「參考圖 240 px/s」本身係從靜態
   截圖反推 ⇒ 穿梭感嗰檔永遠要板上對。⚠ 兩檔都**只准郁 base**，唔准抬 K（K×2 ⇒ 160 km/h 近帶
   43 px/幀＝把已收口嘅穿梭格推過頭，而用家鬧嘅低中速段 K·v 食唔到），亦唔准為「郁得多啲」而俾
   速度入丝長（§0b 根三）。帳見 §7.1d。
   ⚠ **2026-10-21 板級（§7.5）將呢條劈成兩半**：算式一半已證（`v=0 ⇒ mag=100 vy=100`、
   v=8/30/40/160 四格 `mag` 同現算式差 ≤1 px/s ⇒ base＋K 落板冇走樣）；**「夠唔夠郁」屬目視，
   仍未答**（100 px/s 對住 466 px 圓盤＝每幀 3.3 px，係「活」定係「原地震」得用家拍板）。
5. **`CS_LEN_MAX=72` 嘅三處耦合**：封頂一改，wrap 平面（`CS_RAIL = R_OUT + LEN_MAX`）、光柵最壞步數、
   「3.0 G ⇒ 67 px ⇒ 近帶頭份變窄」三筆賬一齊郁 ⇒ `CS_LEN_MAX`／`CS_RAIL`／`CS_DQ_*` 唔准獨立調
   （要郁就三個一齊重新量）。⚠ §159 新加一條同一族嘅耦合：`dy_q8 ∝ dq` ⇒ **封頂同跨度共同決定屏上
   三帶比例**（見 §8.7），所以 `CS_LEN_MAX` 而家唔再只係「丝幾長」，佢都係「屏上睇到幾多大粒」。
6. **`CS_TILT_MAX=128` 嘅雙重身份（§159 新懸案）**：本批 x 由恆定改成 `x += |dy|·shear/256` 之後，
   呢粒掣**同時係斜度上限＋橫向速度上限**（`|vx| ≤ 半速`），而且頂死點由旧版「只斜度」嘅觀感
   變成實數：連續口徑 `g_lat ≥ 234/256 = 0.914 G`；以 raw76 tic 計要 **+28 tic（0.933 G）** 先頂死
   （`g_q8 = raw·128/15`）。後果：大彎（≥0.93 G）斜度＋橫漂**一齊飽和**，再踩舵冇分段反應。
   唔准為咗「彎中郁快啲」抬佢（抬佢＝一齊抬斜度＝違反單變量 A/B；斜過 45° 讀成「橫雨」而唔係彎道張力）；
   要未鉗嗰段更狠只准抬 `CS_TILT_K`。量法：枱架 `rr=+27/+28/+29` 三格讀 `[CS] shear=`，
   睇佢係咪喺 +28 由 127 跳頂＋之後逐格冇變化。
7. **圆點三帶：池佔比 ≠ 屏上佔比（§159 用實測推翻咗舊文）**：三帶 3/5/7 px（帶界 192/384）。
   舊文（§7.1b／§158d）嗰句「近帶期望 26 粒／差到 6 粒係抽樣方差」講錯咗成因：**屏上每帶有幾多粒
   要再乘停留時間**（`dy_q8 ∝ dq` ⇒ 快嗰啲過得快 ⇒ 大 dq 穩態計數天然偏低）。端口 gate ①b 實測
   （0 G 巡航後 300 幀均值）遠 8.5／中 12.8／近 11.2 粒＝**26/39/35%**，dwell 模型（Σ 1/dq 加權）
   預測 25.2/43.0/31.8 ⇒ 兩條數對埋；「50.1%／26 粒」只係**池（dq 抽樣）**口徑。三條仍未答：
   ①板上「大粒夠唔夠多」＝用家目視拍板（屏上均值 11 粒、最差幀得 5 粒 ⇒ 會唔會睇到「近帶得嗰幾粒喺度閃」），
   嫌稀只准郁 `CS_MAX_PARTICLES`（密度主槓桿，連 ink 賬一齊郁）或 `CS_DQ_MIN_Q8`（壓縮 dq 跨度＝**同時**抬高
   最遠帶嘅快／長／粗／亮 ⇒ 遠近對比收窄，唔係免費），**唔准另開「近帶密度」旋鈕**（第六條來源＝判據有第二份）；
   ②平均比參考圖細／大（§158 嗰版 35 粒全 6 px 對住參考 33 粒 5–6 px；§159 三帶 3/5/7）⇒「啱睇」定「粗咗」
   端口答唔到，要用家對住塊板拍板；
   ③「泊車／極慢係咪要仲有場」仍未定（`CS_FLOW_MIN_Q8` 管流速**大小**、唔管有冇場，且構造上休眠）。
8. **推算兜底嘅兩條閘值完全未同實車對帳（§159 新增物，風險最高）**：`CS_FB_MIN_Q8=8`（≈0.03 G ⇒
   raw76 兩欄都近零先准兜底上位）＋`CS_FB_MIN_SPEED_KMH=20`（低於呢度橫向餵 0）全部係**推理出嚟**嘅工作點。
   判詞②「只有向前加速有反應」嘅根因假設（橫向總線欄位近零）**未證**：如果實車 `rr` 其實有數，
   兜底就係多餘嘅第二條來源（違反 §0），要將佢成段關咗（`CS_FB_MIN_Q8=0`）；反之如果 `rr` 恆零，
   20 km/h 閘＋`v²·tanδ/L` 就係唯一橫向真相 ⇒ 用家實車嗰句要由 `[CS] rl=/el=`（縱向兩欄）＋
   `rr=/er=`（橫向兩欄）逐格答。⚠ 舊文呢度寫過嘅 `elat=` 係**殭屍欄**：`NaviUI` 嗰條 printf 只有
   `el/er` 兩粒「仲裁後」欄，構造上冇 `elat`（2026-10-21 逐字核過 `src/NaviUI.cpp` 嗰條 `[CS]`）。
   ⚠ 枱架嗰邊已收口一半：2026-10-21 §7.5 完整行程 51 抽——`el`／`er` 逐格跟住 raw76 嘅 `rl`／`rr`
   （只差 Q8→tic 回乘嘅向零截斷 1 tic）⇒ **兜底一次都
   未上位**，因為注入幀本身就帶 `rl/rr` ⇒ 呢條只能證明「有 raw76 時仲裁照讓位」，**唔准當實車總線有數**。
9. **剪切只郁 X**：呢條係**推送賬**逼出嚟嘅取態（Y 形態＝多推行）。參考圖嘅丝係**接近垂直** ⇒
   目前形態吻合；但如果將來要「斜到睇落有 Y 分量」，就要先講點樣唔破 §106g／唔多推行數。
10. **推送帶策略**：場鋪滿環 ⇒ 聯集行數接近全屏 466（`LOOP=3` 三圈板測 **323–466**；§159 端口同口徑
    實測 rows p50 **413**／p95 **443** ⇒ 兩邊吻合；**§7.5 第二粒板樣本**（`-charge` 映像、完整劇本一圈）
    穩定格（`lvl=16` 46 抽）**332–447、中位 415**、峰值 447 出喺 ⑥ 回收格 ⇒ 又對住端口（p50 417／p95 442），
    兩邊都唔使改口徑）。有冇辦法將「一條連續全寬帶」
    換成「多段 Y 帶」而唔違反 §106g 紅線？（§158／§159 都冇改呢條。）
11. **`brake` 判定用時間窗**（最後一次負 G raw 樣本 + 500 ms），唔係用 EMA 後嘅 `s_g_lon_q8`
    ⇒ 回收停咗之後仲會紅 0.5 s，係特態定缺陷？⚠ §159 起呢扇窗食嘅係**仲裁之後**嘅 `lon_t`
    （旧版食 `accel_lon` 原樣 ⇒ 兜底落煞構造上開唔到窗）⇒ 呢條懸案而家要多答一條：兜底上位時
    保持窗應唔應該照開（用家口徑未定）。
12. **吞吐 −8%（§7.3，徑向時代）**：可接受定用 `CS_PUSH_MIN_MS` 降頻／`CS_MAX_PARTICLES` 減粒換返嚟？
    ⚠ 落刀次序倉內口徑：`CS_PUSH_MIN_MS` → `CS_MAX_PARTICLES` →（線寬只向 X，唔係刀）。
    ⚠ **§159 未重跑 A/B**（平行場＋雙向流速＋橫漂之後吞吐係未知數，舊 −8% 唔可以沿用）。
13. **`composite()` 分片延遲結清：端口構造上睇唔到（判詞缺口）**：本端口 `_paint` 一律行全帶
    （＝`present()` 嗰條路），而板上 LVGL 前景存在時星場係由 `composite()` 食 20~24 行一刀、
    跨刀／跨幀先收口嘅舊筆要點算，host 側**冇一條 gate 答到**。涉及佢嘅任何「self-erase 已閉環」
    宣稱只對 `present()` 路徑成立 ⇒ 板上若見「前景覆蓋區邊界有渣」，第一個嫌疑人就係呢條缺口，
    唔准先改幾何。收口方法只有兩條：喺 `present()`/`composite()` 加一條 `residual` 取證行（要重燒），
    或者將本端口 `_paint` 改成逐 slice 行（工作量大一檔，但可以枱架答）。
14. **訊號衛生旁證**：偶爾見過一行確定性異常 `v=402 rl=0 rr=124`（超速＋越界橫向，三圈 139 抽得 1）
    ⇒ 已判屬 raw76 幀同步／封包層問題（俾 `CS_G_CEIL_Q8=±768` 鉗位 contain 住、該抽 `sf=0` 唔受影響），
    未算本模組職責，但 AI 可評「視覺模組該唔該自己再加一道 sanity gate」。
---

## 9. 已否決方案（有實證，唔准重提）

| 提案 | 判死原因 |
|---|---|
| **透視徑向場（§148–§157 本模組舊形態本身）** | 用家實機判詞＋鏡像量化：`corr(丝長, 半徑)=+0.92` vs 參考圖 `+0.09` ⇒ 徑向場構造上就係「一張放射圖案」，穿梭感嚟自「成排长丝掃過屏幕」而唔係「由中心爆出去」。**自家模組都唔准例外**：呢條係用實測推翻自己上一版 |
| **消失點偏移（`CS_VP_LAT/LON_GAIN` ±55 px）** | 就係用家嗰句「跟住消失點做整體平移」嘅載體；第二個會郁嘅幾何 ⇒ 同「逐粒 outward」疊埋先至有「剛體平移」感。平行場本身已係平移，呢條賬構造上消失 |
| **`CS_STREAK_V_SHIFT`（丝長嘅速度加性底）** | §0b 根三：0 G 巡航 len p50 = 22 px ⇒ 屏上永遠有放射图案、「油門→拉丝」無從分辨。新版：速度只推流速，`\|G\|` 推丝長（0 G ⇒ 圓點）|
| LVGL 物件／`DRAW_MAIN` 回調路（每粒一物件或一粒全屏物件）| 每幀 invalidate 全屏 ⇒ ~116 ms/幀；本倉整屏幀已 111–136 ms |
| alpha 混合／`lv_obj_set_style_*` 淡入 | 鐵律 4：唔准 RMW；改 LUT 上限逐級收 |
| `steer_deg10` 自算橫向 G（`v²·tanδ/L`）| §149 用家直令食總線真值 ⇒ 判據唔准有第二份 |
| 逐粒 int16 世界 z（舊池欄位）| 整數投影遠端會「行 1 px 跳一格」= 可見 judder（§158 連透視一齊唔再需要）|
| partial-X 推送窗口 | §106g 實證：CO5300 column counter 行內折返 ⇒ 純黑凹口 |
| 設計稿「D 檔=3」| 事實：raw76 D=4，固件比較嘅係 `'D'` 字元 |
| 「每幀重繪成個屏」| `full_refresh=1` 下即 27–170 ms 一筆，前景直接死 |
| 逐粒變寬（近大遠小）| self-erase 要擦「上幀實際 footprint」；§158 已用 `plw`（逐粒線寬）解決憑證，但**寬度只食 dq、只向 X 生長**——逐粒變寬如果同時郁 Y 就破 §106g／多推行數 |
| **§156 提案三原文嘅憑證方案（只存 `pli`，擦除時重算三色）**| 同 §156 舊幾何之下：`s_level` 兩幀之間會郁 ⇒ 重算色 ≠ 寫入色 ⇒ `*px==col` 唔匹配；鏡像實測殘影 **332**。§158 之所以可以改存「輸入」，係因為浮動源全部喺落筆嗰幀 capture（紀律冇放寬，只係純函數化）|
| 「dx 直接均勻抽樣」（重生）| 邊緣分佈 ∝ 弦長先對齊參考圖密度梯度；均勻 dx 會兩側過密成柵欄（鏡像逐格核過）|
| **`sqrt`／浮點求合矢量 `\|G\|`** | 鐵律 4＋每幀迴圈唔准 float／sqrt／浮點除法。本批用整數八角形近似 `ag = gmax + (gmin>>CS_G_MAG_SHIFT)`，誤差已量 **+6.1%／−11.6%**（解析極值，§3.5）⇒ 代價寫喺度，唔准用「睇落冇分別」頂掉 |
| **另開「近帶密度」／逐粒 size 旋鈕** | 判據只准有一份（鐵律 7）：`dq` 已經係深度本體（快／長／粗／亮四樣），再加第五粒掣＝同一個物理量有兩份來源。嫌近帶稀嘅合法槓桿只係 `CS_MAX_PARTICLES`／`CS_DQ_MIN_Q8`，而且兩條都有代價（§8.7）|
| **抬 `CS_TILT_MAX` 換「彎中郁快啲」** | §159 起呢粒掣**同時**係斜度上限＋橫向速度上限：抬佢＝斜度一齊抬（違反單變量 A/B），而且斜過 45° 讀成「橫雨」而唔係彎道張力；要未鉗嗰段更狠只准郁 `CS_TILT_K`（§8.6）|
| **喺 `cs_respawn` 清 `psgn`（當「本粒未畫過」旗標用）** | `pdrawn` 先係「有冇舊筆」嘅唯一答案；清 `psgn`＝舊線用反方向擦 ⇒ 一條 22 px 丝塌做 1 行、退場留 `ln−1` px 永久餘渣。端口 `--anti` 槍③ 實測 residual **0→80 px**（ink 完全睇唔出＝最難捉嗰類），本批固件實際中過呢槍（§3.9）|
| **加第三條出口閘「縮短軌道」（`ln_cap` 之類）** | 量綱打架：拿**絕對 y**（面板座標）同**逐粒位移上限**（相對量）比 ⇒ 等如「y<73 px 就重生」。`--anti` 槍② 實測 ink **0**、重生 52/52、最長存活 **0 幀**，而串口 `lvl=/rows=/sf=` 照樣有數＝最惡嘅啞失效。要縮軌道只准郁 `CS_RAIL`（§3.8④）|
| **喺 `cs_respawn` 寫反入場平面（`sgn=+1` 由底邊入場）** | 每粒活一幀即重生 ⇒ 屏上零粒、串口照有數。`--anti` 槍① 實測 ink 715→**5**、重生 46/52（§3.9；呢條係 §159 寫嗰段期間中嘅第一槍）|

---

## 10. 如果你（AI）要提改動，請附齊呢四樣

1. **改邊個常數／邊幾行**（本檔 §6 表已俾晒值）＋點解唔係第二份真相；
2. **算賬**：推送行數（×0.06 ms）、每幀落筆次數、DRAM 字節；
3. **判詞**：邊條串口行（`[CS]` 嗰行，§159 欄表見 §5.3）＋邊條 `tools/inject_scenarios.py` 行程
   （`starfield_demo` 九格，⑦b 係判詞③ 嘅收口格）＋對照 env（必須單變量）
   ＋**兩條 host 判詞機器**：`hud_simulator_v2.py`（全域物理段：G／flow／sf／shear／色）
   同 `tools/cs_field_port.py`（場幾何段：屏上有冇粒／三帶計數／退場有冇渣／推送帶高）。
   ⚠ 邊條歸邊粒要分清楚：郁 G 算式＝改 V2 鏡像斷言；郁逐粒推進／光柵／憑證＝改端口 gate
   （兩粒嘢答唔到對方嗰類問題，V2 構造上數唔到「屏上有幾多粒」，端口構造上唔推 G）；
   涉及 `composite()` 分片嘅結論一律唔准用端口代答（§8.13）。
4. **风险**：會唔會破 §0 八條硬約束任一條／會唔令 self-erase 三條收斂紀律失效／
   會唔會將 §0b 三口徑分工重新混埋（**呢條最易犯**：任何「車速都入丝長」或「G 都入流速」
   嘅寫法就係回到 §158 之前嘅病）。

⚠ 特别提醒：涉及 self-erase／footprint／帶聯集嘅改動，**先講收斂證明**（退 D 檔後面板必須全黑、
`pdrawn` 必須歸零、部分擦除唔准結清旗、`pshear` 必存逐粒值），再講視覺。呢度曾經因為
一條「屏外坐標做收口判據」而令星場跑 1800 幀後全滅（§155d）。

⚠ §159 多兩條要照守嘅紀律（兩條都係本批**實際中過**、唔係假想敵）：
① **`cs_respawn` 只准換位置／深度，唔准換記憶**——舊筆憑證（含 `psgn`）同 `pdrawn` 一律留低，
   等下一幀照憑證結清；清咗任何一格就等於「舊線唔擦」，症狀係退場留 `ln−1` px 永久餘渣＋推送帶計錯
   （`--anti` 槍③ 實測 residual 0→**80 px**，而 ink 完全睇唔出＝只有長丝退場 gate 捉到）；
② **唔准加第三條出口閘**：入場／離場平面只有 `CS_RAIL`（y）＋`CS_R_OUT`（x）兩條，
   想「縮短軌道」只准郁 `CS_RAIL`。本批實測插咗一條 `ln_cap` 閘＝用**絕對 y** 同**相對位移上限**
   比（量綱打架）⇒ 等如「y<73 px 就重生」，ink 直接歸 **0**（`--anti` 槍②），串口照樣有數。

⚠ 工具同步紅線（本倉 紅線 8）：`[CS]` 欄位語義／常數一改，就要同時改
`tools/hud_simulator_v2.py`（`CsGPMirror` ＋ `cs_mirror_vs_firmware()` ＋ selfcheck 斷言）、
**`tools/cs_field_port.py`（§159 新入倉：場幾何端口——`dot_tier`／`foot_y`／`x_ext`／
`band_ok_stroke`／`_advance`／`_stroke`／`_paint`／`active_band` 八條函數係固件嘅讀法副本，
呢度唔同步，判詞即刻變圖章）**、
`tools/inject_scenarios.py`（`_cs_expect_158()`／`[cs158]` 判詞行＋selfcheck 閘 ⑧）、
本檔，以及（若涉及前景版面）`docs/effects-by-gear.md`、`tools/hud_web/docs/naviui-spec-behavior.md`、
README。鏡像對帳而家係**機械化**：`cs_mirror_vs_firmware()` compared=**50**（§159：39→50，
多咗 `CS_G_MAG_SHIFT`／`CS_FB_MIN_Q8`／合矢量段＋餵方 `GM_*`／`FSD_*` 六粒）、殭屍欄 **0**；
`hud_simulator_v2 --selfcheck` 閘 7d 釘住三條圆點賬——①三帶全部 reachable 且**無一帶少過 10%**
（span 口徑，實算 `frac={0: 0.125, 1: 0.374, 2: 0.501}`；舊閘 20% 係 256/512 年代嘅數，
帶界一改唔落調閘值就會假紅／假綠；⚠ 呢三粒數係**池**佔比，屏上佔比另食停留時間，唔准混用，見 §8.7），
②`tier` 對 `dq` 單調非遞減（大細同快慢同向，唔准各開旋鈕；逆轉位數 0），
③t=0 唔食 `CS_DOT_CORE_BOOST` ⇒ far 有效級必低過 near 核心（`far_li=7 < near_core=15`，
即「遠嘅暗、近嘅光」由斷言守住，唔靠人眼）；另有閘 **7f**（§173）——`CS_LEVELS / CS_FADE_STEP_PER_S`
必須 ≤0.6 s（實算 `16/32 = 0.50s`，近帶圆點全級起點 0.34 s），目的係把「入 D 之後 1.4 s 先有全級粒子」
呢條交棒空窗釘死喺數字面，唔准靠改 return 舊值過閘；
`inject_scenarios --selfcheck` scenarios=**47**、states=**4744** 全過（含閘 ⑧ CS 鏡像常數）。
`tools/cs_field_port.py`：**12 條 gate** 全綠＋`--anti` **三槍全部有響**（基地線 residual 必須 0，
否則反證無意義）⇒ 呢粒端口係「判詞機器」唔係第二份口徑：常數全部 import 自 V2，本檔**零** `CS_*`
字面值、G 段一律過 `CsGPMirror`；佢有牙嘅證據係 §7.1c 嗰張反證表（第 3 槍 ink 冇變、只有長丝退場
gate 響 ⇒ 呢條路唔得用 ink 代答）。
`tools/hud_web/lib/hud/sim/render.ts` **冇**星場鏡像（佢嘅註解已寫明「G 視覺由韌體 fb 直寫路徑承接、
sim 未鏡像，枱架目測以板上為準」）⇒ 唔使同步亦唔准喺度砌第四份抄手。

---

### 附：檔內速查（錨點＝符號，唔係行號）
- `src/CyberStarfield.h`：檔頭（**§159** 口徑＋三口徑分工＋③條前景閘＋未收口清單＋判詞① 三帶**池 vs 屏上**
  兩條佔比嘅唯一寫法）、`CS_*` 常數表
- `src/CyberStarfield.cpp`：`s_lut_cyan`／`s_lut_hot`／`struct CsParticle`（＋`static_assert(sizeof==28)`）／
  `cs_rng32`／`cs_clampi`／`cs_in_band`／`cs_respawn`／`CyberStarfield::init`／
  `::updateTelemetry`（dt→fade→**仲裁**→G→flow(帶號)→len(合矢量)→shear(＋橫漂)→hot→逐粒推進）／
  `cs_dot_tier`／`cs_tail_x`／`cs_foot_y`／`cs_x_ext`／`cs_band_ok_stroke`／`cs_put`／`cs_stroke_col`／
  `cs_draw_sgn`／`cs_stroke`／`cs_paint_slice`／`cs_active_band`／`::composite`／`::present`／取證 getter
- 兜底餵口：`src/NaviUI.cpp`（`#if HUD_CYBERSTAR` 段：縱向 Δv/Δt＋橫向 `v²·tanδ/(L·9.81)` 推算 →
  `set_g_fallback()`；閘值 `CS_FB_MIN_SPEED_KMH` 喺呢度）
- 接線：`src/main.cpp`（`s_cs_port = { hudRingFb, hudRingPushRect }`＋`init`/`attach`；`flush_cb` 三處 `composite`；§173 起另有 `#if HUD_DEBUG_UI` 嘅 `[SWITCH]` 檔位交棒秒錶——`first=`／`bg=`／`cs=` 三條 ramp 同邊沿起手）
- tick／取證：`src/NaviUI.cpp`（`#if HUD_CYBERSTAR` 段：`updateTelemetry`＋`present`＋`[CS]` 1 Hz 印行）
- 推送底層：`src/main.cpp`（`hudRingFb`／`hudRingPushRect`，§106 環直寫）
- 來源：`src/Raw76Codec`（`accelLongitudinal` 8s@432／`accelLateral` 8s@440、`ingestRaw76` 語義段）；`src/TeslaSerial.h`（`car.speed` km/h 欄註）
- 閘：`src/HudFeatures.h`（`HUD_CYBERSTAR` 預設 0 段）；env：`platformio.ini`（`-cs`／`-cs-rdiag`／`-bgalaxy-rdiag`）
- 枱架（**三份，職責唔准混**）：
  `tools/hud_simulator_v2.py`＝**全域物理段**鏡像（`CsGPMirror`：G／仲裁／flow／sf／shear／色）
  ＋`cs_mirror_vs_firmware()`（compared=50）＋`--selfcheck`（閘 7d 三條圆點賬＋7f 交棒 ramp 賬）；
  `tools/cs_field_port.py`＝**場幾何段**端口（逐粒推進＋雙閘落筆＋self-erase 落喺 466² 抽象 fb：
  屏上有冇粒／①b 三帶屏上計數／⑤⑤b⑥b 退場渣／⑦ 推送帶高；12 條 gate＋`--anti` 三槍反證；
  常數全部 import 自 V2 ⇒ 本檔零 `CS_*` 字面值）；
  `tools/inject_scenarios.py`＝**場景級**判詞（`starfield_demo` 九格＝`[cs158]`、`g_force_steps`＝`[g149]`、
  `--selfcheck` 閘 ⑧）
