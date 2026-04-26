#ifndef TRACKER_H
#define TRACKER_H

#include <stdbool.h>
#include "config.h"

typedef struct {
    bool  active;
    bool  locked;
    bool  fan_oscillating;     /* 軟體追蹤的擺頭狀態 */
    float smoothed_err;
    int   last_err_x;
    int   last_delay_ms;

    /* 漂移偵測 (驗證風扇是否真的在動) */
    int   err_history[DRIFT_CHECK_FRAMES];
    int   err_hist_idx;
    int   err_hist_count;
    int   drift_value;
    int   correction_count;

    /* 時間戳 */
    long  last_tx_ms;
    long  last_drift_ms;
    long  last_person_ms;
    long  search_start_ms;     /* 進入搜尋模式的時間 (看門狗用) */
    int   search_retries;      /* 看門狗已重試次數 (見人歸零) */
} Tracker;

void tracker_init(Tracker *t);
bool tracker_update(Tracker *t, int err_x, int hot_pixels);

/*
 * 切換啟動狀態。由 false→true 的啟動瞬間會重置無人計時、
 * 漂移歷史與看門狗重試計數，避免 stale 狀態觸發誤搜尋。
 */
void tracker_set_active(Tracker *t, bool active);

#endif
