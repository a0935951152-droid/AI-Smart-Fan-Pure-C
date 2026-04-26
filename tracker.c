/*
 * 遲滯追蹤控制器 — 單次 toggle + 漂移偵測 + 看門狗
 *
 * 跟 fan.py 相同的核心邏輯：
 *   偏太遠 → 發一次 IR 啟動擺頭 → 風扇自己擺
 *   到位了 → 發一次 IR 停止擺頭
 *   全程只發單次 IR，不配對，不會有「發兩次=沒動」的問題
 *
 * 安全機制：
 *   - 漂移偵測：以為在擺但 err 沒變 → 強制重設狀態
 *   - 看門狗：搜尋模式定期重發 IR，防止風扇意外停擺
 */
#include "tracker.h"
#include "config.h"
#include "ir_nec.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

void tracker_init(Tracker *t)
{
    memset(t, 0, sizeof(*t));
    t->last_person_ms = now_ms();
}

void tracker_set_active(Tracker *t, bool active)
{
    if (active && !t->active) {
        long now = now_ms();
        t->last_person_ms  = now;
        t->last_drift_ms   = now;
        t->search_start_ms = now;
        t->search_retries  = 0;
        t->err_hist_count  = 0;
        t->err_hist_idx    = 0;
        t->smoothed_err    = 0.0f;
    }
    t->active = active;
    t->locked = false;
}

/* ===== 漂移偵測 ===== */
static void drift_push(Tracker *t, int err)
{
    t->err_history[t->err_hist_idx] = err;
    t->err_hist_idx = (t->err_hist_idx + 1) % DRIFT_CHECK_FRAMES;
    if (t->err_hist_count < DRIFT_CHECK_FRAMES)
        t->err_hist_count++;
}

static int drift_compute(Tracker *t)
{
    if (t->err_hist_count < DRIFT_CHECK_FRAMES)
        return 999;
    int lo = t->err_history[0], hi = t->err_history[0];
    for (int i = 1; i < DRIFT_CHECK_FRAMES; i++) {
        if (t->err_history[i] < lo) lo = t->err_history[i];
        if (t->err_history[i] > hi) hi = t->err_history[i];
    }
    t->drift_value = hi - lo;
    return t->drift_value;
}

static void drift_clear(Tracker *t)
{
    t->err_hist_count = 0;
    t->err_hist_idx = 0;
}

/*
 * 雙向漂移偵測 — 軟體狀態與實體對不齊時強制重設
 *   以為擺 + drift < STILL  → 其實停了
 *   以為停 + drift > MOVING → 其實在擺
 * 修正後需等 DRIFT_COOLDOWN_MS 才能再次觸發，避免連續翻轉。
 */
static bool drift_check_desync(Tracker *t)
{
    long now = now_ms();
    if (now - t->last_drift_ms < DRIFT_COOLDOWN_MS)
        return false;

    int drift = drift_compute(t);
    if (drift == 999)  /* 樣本不足 */
        return false;

    if (t->fan_oscillating && drift < DRIFT_STILL_PX) {
        t->fan_oscillating = false;
        t->correction_count++;
        t->last_drift_ms = now;
        drift_clear(t);
        printf("[Track] Drift fix #%d: drift=%dpx, fan actually STOPPED\n",
               t->correction_count, drift);
        return true;
    }

    if (!t->fan_oscillating && drift > DRIFT_MOVING_PX) {
        t->fan_oscillating = true;
        t->search_start_ms = now;     /* 補打看門狗起點，避免誤觸重發 */
        t->correction_count++;
        t->last_drift_ms = now;
        drift_clear(t);
        printf("[Track] Drift fix #%d: drift=%dpx, fan actually OSCILLATING\n",
               t->correction_count, drift);
        return true;
    }

    return false;
}

/* ===== 單次 IR toggle (核心操作，全系統唯一的發射入口) ===== */
static bool send_toggle(Tracker *t, bool want_on, const char *reason)
{
    long now = now_ms();
    if (now - t->last_tx_ms < COMMAND_COOLDOWN_MS)
        return false;

    ir_send_nec(FAN_CODE_OSCILLATE);
    t->fan_oscillating = want_on;
    t->last_tx_ms = now;
    drift_clear(t);

    if (want_on)
        t->search_start_ms = now;

    printf("[Track] IR sent: %s -> fan %s\n",
           reason, want_on ? "OSCILLATING" : "STOPPED");
    return true;
}

/* ===== 主更新 ===== */
bool tracker_update(Tracker *t, int err_x, int hot_pixels)
{
    if (!t->active) {
        t->locked = false;
        return false;
    }

    long now = now_ms();

    /* ===== 沒人 ===== */
    if (hot_pixels < MIN_HOT_PIXELS) {
        t->locked = false;

        if (now - t->last_person_ms > NO_PERSON_TIMEOUT_MS) {
            if (!t->fan_oscillating) {
                /* 啟動搜尋 */
                send_toggle(t, true, "No person, search");
                t->search_retries = 0;
            } else if (now - t->search_start_ms > SEARCH_WATCHDOG_MS
                       && t->search_retries < WATCHDOG_MAX_RETRIES) {
                /*
                 * 看門狗一次性重試：若首發 IR 可能被漏掉，補發一次。
                 * 之後不再介入，避免連續翻轉干擾正常擺頭。
                 */
                printf("[Track] Watchdog retry #%d\n", t->search_retries + 1);
                t->fan_oscillating = false;
                send_toggle(t, true, "Watchdog retry");
                t->search_retries++;
            }
        }
        return false;
    }

    /* ===== 有人 ===== */
    t->last_person_ms = now;
    t->search_retries = 0;   /* 只要偵測到人就歸零，下一次無人重新計數 */
    t->last_err_x = err_x;

    /* EMA 平滑 */
    t->smoothed_err = ERR_EMA_ALPHA * (float)err_x
                    + (1.0f - ERR_EMA_ALPHA) * t->smoothed_err;
    int err = (int)t->smoothed_err;
    int abs_err = abs(err);
    t->last_delay_ms = abs_err;

    /*
     * 漂移偵測：持續累積歷史但僅在非鎖定狀態下檢查同步。
     * 鎖定時由 |err| < STOP 判據守護，更可靠；
     * MLX 32px 解析度下人體移動和風扇擺動的 drift 幅度重疊，
     * 鎖定狀態下做反向漂移會誤判，連動看門狗把風扇打開。
     */
    drift_push(t, err);
    if (!t->locked && drift_check_desync(t))
        return false;  /* 狀態修正完，下一幀重新判斷 */

    /* ===== 遲滯決策 ===== */

    if (t->fan_oscillating) {
        /*
         * 風扇在擺 → 等 err 靠近才煞停
         * (跟 fan.py 的 is_oscillating + abs(err) < STOP_THRESHOLD 一樣)
         */
        if (abs_err < STOP_THRESHOLD_PX) {
            send_toggle(t, false, "Brake");
            if (!t->locked)
                printf("[Track] TARGET LOCKED (err=%d)\n", err);
            t->locked = true;
            return true;
        }
        /* 還在擺，等風扇自己轉到位 */
        t->locked = false;
        return false;

    } else {
        /*
         * 風扇沒擺 → 偏太遠才啟動
         * (跟 fan.py 的 !is_oscillating + abs(err) > START_THRESHOLD 一樣)
         */
        if (abs_err > START_THRESHOLD_PX) {
            const char *dir = err > 0 ? "R" : "L";
            char reason[48];
            snprintf(reason, sizeof(reason), "Offset %s err=%d", dir, err);
            send_toggle(t, true, reason);
            t->locked = false;
            return false;
        }

        /* 在遲滯帶或 STOP 內 → 鎖定 */
        if (!t->locked && abs_err <= STOP_THRESHOLD_PX)
            printf("[Track] TARGET LOCKED (err=%d)\n", err);
        t->locked = true;
        return true;
    }
}
