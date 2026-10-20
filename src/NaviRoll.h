#pragma once
#include <lvgl.h>
#include <stdint.h>

// ==============================================================================
// NaviRoll — 數字滾動插值器（時速/電量/測距用；原 Tesla HUD 數字係滾動唔係閃變）
// [紅線] 唔准用 lv_anim / lv_timer：一律喺 update() 以 millis() 手動積分，維持單一更新路徑。
// [紅線] 只在顯示值真改變先寫 label：逐幀無條件 lv_label_set_text = 髒矩形風暴（本專案明令禁止）。
// 收斂後 atTarget()=true ⇒ 呼叫端可跳過推進。max_value 防呆：目標超上限視為離群值直接跳唔滾。
// 用法：r.init(max); int shown=r.update(target, now_ms); if (r.changed()) lv_label_set_text_fmt(lbl,"%d",shown);
//       一步到位：NaviRoll::apply(lbl, "%d", r, target, now_ms);
// ==============================================================================

class NaviRoll {
public:
    /** init：max_value 上限（目標超過視為離群如開場/連線恢復，直接跳唔滾）；step_delay_ms 每步間隔；step_size 每步量。 */
    void init(int max_value, uint32_t step_delay_ms = 24, int step_size = 1);

    /** 推進一格並回傳應顯示值（純函式，唔改 label）；now_ms 由呼叫端传入以維持單一時間源。 */
    int update(int target, uint32_t now_ms);

    /** 本幀 update() 是否真的改變了顯示值。呼叫端據此決定要不要寫 label。 */
    bool changed() const { return m_changed; }

    /** 是否已收斂到目標（收斂後呼叫端可跳過整個流程）。 */
    bool atTarget() const { return m_shown == m_target; }

    /** 目前顯示值。 */
    int shown() const { return m_shown; }

    /** 立即跳到目標（不滾動）。用於切換版面、還原初始狀態。 */
    void jumpTo(int v);

    /** 要求下次 update() 直接對齊唔滾動（切版面 P→D、連線恢復等「中間過程唔該被看見」）。 */
    void resync() { m_resync = true; }

    /** 套用至 label：僅顯示值改變先寫，回傳有冇寫入；fmt 須含恰好一個 %d。 */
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
    // [紅線] m_resync：下次 update 直接對齊唔滾。初值 true⇒開機第一幀唔由 0 滾上來。
    // 離群值（target 超 max）亦設回 true：否則收到 9999 恢復正常會由 9999 一路滾落，時速表爬幾分鐘。
    bool     m_resync     = true;
};
