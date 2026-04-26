#ifndef UDP_SENDER_H
#define UDP_SENDER_H

#include <stdint.h>

typedef struct __attribute__((packed)) {
    /* 熱影像 */
    float    temps[768];
    float    bg_ema;
    int32_t  err_x;
    int32_t  hot_pixels;
    int32_t  tracking_mode;     /* 0=質心, 1=YOLO */

    /* 系統狀態 */
    int32_t  fan_power;
    int32_t  fan_speed;
    int32_t  fan_oscillating;
    int32_t  tracker_active;
    int32_t  tracker_locked;    /* 目標已鎖定 */
    int32_t  delay_ms;
    int32_t  voice_enabled;     /* 語音系統開啟 */
    int32_t  last_ir_cmd;
    int32_t  last_voice_decision;
} UDPPacket;

int  udp_sender_init(void);
void udp_sender_send(const UDPPacket *pkt);
void udp_sender_close(void);

#endif
