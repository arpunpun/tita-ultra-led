#pragma once
#include <lvgl.h>
#include <stdint.h>

// ==============================================================================
// NaviRoll — 數字滾動插值器（可重用）
// ------------------------------------------------------------------------------
// 【為什麼存在】時速 / 電量 / 測距等數字若直接 `lv_label_set_text_fmt("%d", v)`，
//   數值一跳就整格換掉，視覺上是「閃一下」。原始 Tesla HUD 的數字是**滾動**的。
//
// 【設計原則】完全遵守本專案的效能紅線：
//   - **不使用 `lv_anim` / `lv_timer`**，一律在 `update()` 內以 `millis()` 手動積分，
//     維持單一更新路徑（與既有 HOLD 閃爍、呼吸點、超速閃爍一致）。
//   - **只在顯示值真的改變時才寫入 label**。逐幀無條件 `lv_label_set_text` 會
//     讓 LVGL 每幀重繪該物件，是本專案明令禁止的髒矩形風暴來源。
//   - 收斂後自動停止推進（`atTarget()` 為 true 時呼叫端可完全跳過）。
//
// 【用法】
//     NaviRoll r;                       // 或放在 static 區域
//     r.init(1400);                     // 上限（防呆；超過視為離群值直接跳）
//     ...
//     int shown = r.update(car.speed, now_ms);
//     // shown 只在「顯示值改變」時才需要寫 label
//     if (r.changed()) lv_label_set_text_fmt(lbl, "%d", shown);
//
//   或一步到位：
//     NaviRoll::apply(lbl, "%d", r, car.speed, now_ms);
// ==============================================================================

class NaviRoll {
public:
    /** 設定參數。
     *  @param max_value  上限；目標超過此值視為離群（如開場/連線恢復），直接跳不滾動
     *  @param step_delay_ms 每步間隔；太小會來不及看，太大會遲滯
     *  @param step_size  每步前進的量（單位同被滾動的數值） */
    void init(int max_value, uint32_t step_delay_ms = 24, int step_size = 1);

    /** 推進一格並回傳目前應顯示的值（純函式，不改 label）。
     *  @param target  目標值
     *  @param now_ms  當前時間（呼叫端傳入，便於測試與維持單一時間源）
     *  @return 目前應顯示的值 */
    int update(int target, uint32_t now_ms);

    /** 本幀 update() 是否真的改變了顯示值。呼叫端據此決定要不要寫 label。 */
    bool changed() const { return m_changed; }

    /** 是否已收斂到目標（收斂後呼叫端可跳過整個流程）。 */
    bool atTarget() const { return m_shown == m_target; }

    /** 目前顯示值。 */
    int shown() const { return m_shown; }

    /** 立即跳到目標（不滾動）。用於切換版面、還原初始狀態。 */
    void jumpTo(int v);

    /** 要求下一次 update() 直接對齊、不要滾動。
     *  用於切換版面（P→D）、連線恢復等「中間過程不該被看見」的情境。 */
    void resync() { m_resync = true; }

    /** 套用至 label：僅在顯示值改變時才寫入，回傳是否有寫入。
     *  @param fmt  printf 格式，須含恰好一個 %d */
    static bool apply(lv_obj_t* label, const char* fmt, NaviRoll& r,
                      int target, uint32_t now_ms);

private:
    int      m_shown      = 0;
    int      m_target     = 0;
    int      m_max        = 999;
    uint32_t m_last_ms    = 0;
    uint32_t m_delay_ms   = 24;
    int      m_step       = 1;
    bool     m_changed    = false;
    // 「下一次 update() 直接對齊、不要滾動」。
    // 初值 true：開機第一幀不從 0 滾上來。
    // 離群值（target 超出 max）也會把它設回 true —— 否則一旦收到 9999 這種
    // 異常封包，恢復正常後會從 9999 一路滾下來，時速表要爬好幾分鐘才回神。
    bool     m_resync     = true;
};
