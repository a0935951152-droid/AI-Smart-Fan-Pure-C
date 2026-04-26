#ifndef IR_NEC_H
#define IR_NEC_H

#include <stdint.h>

/* 初始化 IR 發射 (TX) 與接收 (RX) GPIO */
int  ir_init(void);

/* 發送一筆 NEC 32-bit 指令給風扇 */
void ir_send_nec(uint32_t code);

/*
 * 非阻塞式接收：回傳最近一筆解碼完成的 NEC 碼。
 * 若無新指令回傳 0。
 * 內部由背景執行緒持續監聽 falling edge。
 */
uint32_t ir_recv_poll(void);

/*
 * 開機自檢：TX 發射測試碼 → RX 接收並比對。
 * 需要 IR LED 與接收器物理上能互相看到。
 * 回傳 0 = PASS, -1 = FAIL
 */
int ir_selftest(void);

/* 釋放 GPIO 資源 */
void ir_cleanup(void);

#endif /* IR_NEC_H */
