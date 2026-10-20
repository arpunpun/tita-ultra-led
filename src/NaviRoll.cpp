#include "NaviRoll.h"

// 設計取捨：
// ① 固定步進＋固定時距（唔係「依剩餘距離算步長」）：後者喺目標頻變（時速每 100ms）時步長
//    忽大忽小會抖；實機 HUD 係穩定節拍 ⇒ 用固定步進。
// ② 首次 update 直接對齊：唔樣開機第一幀會由 0 滾到 85 睇落似故障；目標超 max 都直接跳。
// ②' 離群值唔准毒化狀態機：除自己跳外要將 m_resync 設回 true，否則一次 9999 會讓時速表由
//    9999 一路滾落（每步 24ms×步長1 ⇒ 幾分鐘）——比唔修仲糟。
// ③ 唔准用 abs() 判收斂，改方向比較：整數加減唔會溢位，又避 abs(INT_MIN) 邊界問題。

void NaviRoll::init(int max_value, uint32_t step_delay_ms, int step_size) {
    m_max      = (max_value > 0) ? max_value : 999;
    m_delay_ms = (step_delay_ms > 0) ? step_delay_ms : 24;
    m_step     = (step_size > 0) ? step_size : 1;
    m_resync   = true;
    m_changed  = false;
}

void NaviRoll::jumpTo(int v) {
    m_shown   = v;
    m_target  = v;
    m_changed = true;
    m_resync  = true;   // 已對齊，除非呼叫端明確要求，否則不再多滾
}

int NaviRoll::update(int target, uint32_t now_ms) {
    m_changed = false;

    // 離群值守衛：target 超上限（含負值）唔滾、直接對齊，並要求下次都直接對齊（唔准毒化後續）。
    if (target < 0 || target > m_max) {
        if (m_shown != target) {
            m_shown   = target;
            m_changed = true;
        }
        m_target  = target;
        m_last_ms = now_ms;
        m_resync  = true;
        return m_shown;
    }

    // 對齊幀：首次呼叫、離群值之後、或呼叫端要求 resync()
    if (m_resync) {
        m_resync  = false;
        m_target  = target;
        m_last_ms = now_ms;
        if (m_shown != target) {
            m_shown   = target;
            m_changed = true;
        }
        return m_shown;
    }

    m_target = target;

    // 已收斂：什麼都不做（呼叫端通常也會先用 atTarget() 跳過）
    if (m_shown == m_target) return m_shown;

    // 節流：未到時距不推進
    if ((uint32_t)(now_ms - m_last_ms) < m_delay_ms) return m_shown;

    // ★ 一次補足「實際過咗幾個步距」唔係「每幀一步」：節拍獨立於渲染幀率（光毯重繪把 TaskDisplay
    //   壓到 ~1.4 Hz 照追得切）。m_last_ms 用 `+=` 唔係 `= now_ms` 先唔會漂拍；steps 先被 gap 夾住
    //   ⇒ 唔補過頭、亦唔會因長時間停頓跑空迴圈。
    int gap = (m_shown < m_target) ? (m_target - m_shown) : (m_shown - m_target);
    int steps = (int)((uint32_t)(now_ms - m_last_ms) / m_delay_ms);
    if (steps > gap) steps = gap;
    m_last_ms += (uint32_t)steps * m_delay_ms;

    // 朝目標前進，但不得越過
    if (m_shown < m_target) {
        int next = m_shown + m_step * steps;
        m_shown = (next > m_target) ? m_target : next;
    } else {
        int next = m_shown - m_step * steps;
        m_shown = (next < m_target) ? m_target : next;
    }
    m_changed = true;
    return m_shown;
}

bool NaviRoll::apply(lv_obj_t* label, const char* fmt, NaviRoll& r,
                     int target, uint32_t now_ms) {
    if (!label || !fmt) return false;
    r.update(target, now_ms);
    if (!r.changed()) return false;          // 沒變就不碰 label（效能紅線）
    lv_label_set_text_fmt(label, fmt, r.shown());
    return true;
}
