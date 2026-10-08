#include "NaviRoll.h"

// ------------------------------------------------------------------------------
// 設計取捨
// ------------------------------------------------------------------------------
// ① **固定步進 + 固定時距**，而不是「依剩餘距離算步長」。
//    後者看似平滑，但在目標頻繁變動（時速每 100ms 就變）時會產生
//    「步長忽大忽小」的抖動感。實機 HUD 的數字滾動是穩定的節拍感，
//    固定步進才對味。
//
// ② **首次 update 直接對齊**。若不這麼做，開機第一幀會從 0 滾到 85，
//    看起來像故障。同理，目標超出 max 時（連線剛恢復、封包異常）
//    也直接跳，不滾 —— 滾一個離群值只會讓使用者一頭霧水。
//
// ②' **離群值不得毒化狀態機**。離群值除了自己跳之外，還會把 `m_resync`
//     設回 true，讓下一個正常值也直接對齊。少了這一步，一次 9999 的
//     異常封包會讓時速表從 9999 一路滾下來（每步 24ms、步長 1 → 好幾分鐘
//     才回到正常值），比不修還糟。
//
// ③ **不用 abs() 判斷收斂**，改以方向比較。整數加減不會溢位，
//    且避免 abs(INT_MIN) 的邊界問題。
// ------------------------------------------------------------------------------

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

    // 離群值守衛：超出上限（含負值）不滾動，直接對齊。
    // 並且要求下一次 update() 也直接對齊 —— 不可讓離群值毒化後續滾動。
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

    // ★ §75（2026-10-06）：一次補足「實際過咗幾個步距」，唔再「每幀一步」。
    //   舊寫法把節拍綁喺**渲染幀率**：光毯重繪可以把 TaskDisplay 壓到 ~1.4 Hz，
    //   於是一格數字都要等一整幀 ⇒ 用家回報「<=15 km/h 跳數慢半秒」有相當部分
    //   唔係資料到得慢，係滾動器追得慢。設計取捨①（固定步進＋固定時距）照留：
    //   每 m_delay_ms 行一步，m_last_ms 用 `+=` 而不係 `= now_ms`，先至唔會漂拍。
    //   steps 先被 gap 夾住 ⇒ 唔會補過頭、亦唔會因長時間停頓而跑空迴圈。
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
