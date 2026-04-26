#ifndef FAN_STATE_H
#define FAN_STATE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    bool power_on;
    bool oscillating;
    int  speed;       /* 1~3 */
    int  mode;        /* 0:一般 1:自然 2:睡眠 */
    int  timer_h;     /* 0~8 */
} FanState;

/* 初始化為預設值 */
void fan_state_init(FanState *fs);

/* 處理一筆 IR 指令碼，更新狀態並印出儀表板 */
void fan_state_process(FanState *fs, uint32_t hex_code);

/* 印出目前狀態 */
void fan_state_print(const FanState *fs);

#endif /* FAN_STATE_H */
