#include "fan_state.h"
#include "config.h"
#include <stdio.h>

void fan_state_init(FanState *fs)
{
    fs->power_on   = 0;
    fs->oscillating = 0;
    fs->speed      = 1;
    fs->mode       = 0;
    fs->timer_h    = 0;
}

void fan_state_process(FanState *fs, uint32_t hex_code)
{
    if (hex_code == FAN_CODE_POWER) {
        fs->power_on = !fs->power_on;
        printf("[State] Power: %s\n", fs->power_on ? "ON" : "OFF");
        if (!fs->power_on) return;
    }

    if (!fs->power_on) {
        printf("[State] Fan is OFF, ignoring command\n");
        return;
    }

    switch (hex_code) {
    case FAN_CODE_OSCILLATE:
        fs->oscillating = !fs->oscillating;
        break;
    case FAN_CODE_MODE:
        fs->mode = (fs->mode + 1) % 3;
        break;
    case FAN_CODE_SPEED_UP:
        if (fs->speed < 3) fs->speed++;
        break;
    case FAN_CODE_SPEED_DOWN:
        if (fs->speed > 1) fs->speed--;
        break;
    case FAN_CODE_TIMER_UP:
        if (fs->timer_h < 8) fs->timer_h++;
        break;
    case FAN_CODE_TIMER_DOWN:
        if (fs->timer_h > 0) fs->timer_h--;
        break;
    case FAN_CODE_LIGHT:
        printf("[State] Light/Mute toggled\n");
        break;
    }

    fan_state_print(fs);
}

void fan_state_print(const FanState *fs)
{
    if (!fs->power_on) return;

    static const char *mode_names[] = { "Normal", "Natural", "Sleep" };
    printf("===============================\n");
    printf("  Power : %s\n", fs->power_on ? "ON" : "OFF");
    printf("  Speed : %d\n", fs->speed);
    printf("  Mode  : %s\n", mode_names[fs->mode]);
    printf("  Oscil : %s\n", fs->oscillating ? "ON" : "OFF");
    printf("  Timer : %d h\n", fs->timer_h);
    printf("===============================\n");
}
