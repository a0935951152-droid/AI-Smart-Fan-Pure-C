#include "ir_nec.h"
#include "config.h"

#include <gpiod.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>

/* ===== 內部狀態 ===== */
static struct gpiod_chip *chip = NULL;
static struct gpiod_line *tx_line = NULL;
static struct gpiod_line *rx_line = NULL;

static pthread_t rx_thread;
static volatile int rx_running = 0;
static atomic_uint_least32_t rx_last_code;

/* ===== 精準微秒延遲 (busy-wait) ===== */
static void delay_us(int us)
{
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    long target_ns = (long)us * 1000L;
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed = (now.tv_sec - start.tv_sec) * 1000000000L
                     + (now.tv_nsec - start.tv_nsec);
        if (elapsed >= target_ns) break;
    }
}

/* ===== 38 kHz 載波脈衝 ===== */
static void pulse_38khz(int duration_us)
{
    struct timespec start, now;
    clock_gettime(CLOCK_MONOTONIC, &start);
    long target_ns = (long)duration_us * 1000L;

    for (;;) {
        gpiod_line_set_value(tx_line, 1);
        delay_us(13);
        gpiod_line_set_value(tx_line, 0);
        delay_us(13);

        clock_gettime(CLOCK_MONOTONIC, &now);
        long elapsed = (now.tv_sec - start.tv_sec) * 1000000000L
                     + (now.tv_nsec - start.tv_nsec);
        if (elapsed >= target_ns) break;
    }
}

static void space(int duration_us)
{
    gpiod_line_set_value(tx_line, 0);
    delay_us(duration_us);
}

/* ===== NEC 發射 ===== */
void ir_send_nec(uint32_t code)
{
    pulse_38khz(9000);
    space(4500);

    for (int i = 31; i >= 0; --i) {
        int bit = (code >> i) & 1;
        pulse_38khz(560);
        space(bit ? 1690 : 560);
    }

    pulse_38khz(560);
    gpiod_line_set_value(tx_line, 0);
}

/* ===== NEC 接收 (背景執行緒) ===== */
static void *rx_thread_func(void *arg)
{
    (void)arg;
    uint64_t last_time = 0;
    int      bit_count = -1;
    uint32_t decoded   = 0;

    struct timespec timeout = { .tv_sec = 1, .tv_nsec = 0 };

    while (rx_running) {
        struct gpiod_line_event event;
        int ret = gpiod_line_event_wait(rx_line, &timeout);
        if (ret <= 0) continue;

        if (gpiod_line_event_read(rx_line, &event) != 0) continue;

        uint64_t now_ns = (uint64_t)event.ts.tv_sec * 1000000000ULL
                        + (uint64_t)event.ts.tv_nsec;

        if (last_time != 0) {
            uint64_t delta_us = (now_ns - last_time) / 1000;

            /* Leader: 9ms pulse + 4.5ms space = ~13.5ms between edges */
            if (delta_us > 12000 && delta_us < 15000) {
                bit_count = 0;
                decoded   = 0;
            } else if (bit_count >= 0 && bit_count < 32) {
                if (delta_us > 1600 && delta_us < 3000) {
                    /* bit 1: ~2.25ms */
                    decoded = (decoded << 1) | 1;
                    bit_count++;
                } else if (delta_us > 500 && delta_us < 1600) {
                    /* bit 0: ~1.12ms */
                    decoded = (decoded << 1) | 0;
                    bit_count++;
                } else {
                    bit_count = -1;
                }

                if (bit_count == 32) {
                    printf("[IR RX] decoded: 0x%08x\n", decoded);
                    atomic_store(&rx_last_code, decoded);
                    bit_count = -1;
                }
            }
        }
        last_time = now_ns;
    }
    return NULL;
}

/* ===== 公開 API ===== */
int ir_init(void)
{
    chip = gpiod_chip_open_by_name(GPIO_CHIP);
    if (!chip) {
        fprintf(stderr, "[IR] FAIL: cannot open %s\n", GPIO_CHIP);
        perror("[IR]");
        return -1;
    }

    /* TX */
    tx_line = gpiod_chip_get_line(chip, IR_TX_PIN);
    if (!tx_line) {
        fprintf(stderr, "[IR] FAIL: cannot get TX line (GPIO %d)\n", IR_TX_PIN);
        return -1;
    }
    if (gpiod_line_request_output(tx_line, "IR_TX", 0) < 0) {
        fprintf(stderr, "[IR] FAIL: cannot request TX output (GPIO %d)\n", IR_TX_PIN);
        perror("[IR]");
        return -1;
    }

    /* RX */
    rx_line = gpiod_chip_get_line(chip, IR_RX_PIN);
    if (!rx_line) {
        fprintf(stderr, "[IR] FAIL: cannot get RX line (GPIO %d)\n", IR_RX_PIN);
        return -1;
    }
    if (gpiod_line_request_falling_edge_events(rx_line, "IR_RX") < 0) {
        fprintf(stderr, "[IR] FAIL: cannot request RX events (GPIO %d)\n", IR_RX_PIN);
        perror("[IR]");
        return -1;
    }

    atomic_store(&rx_last_code, 0);
    rx_running = 1;
    if (pthread_create(&rx_thread, NULL, rx_thread_func, NULL) != 0) {
        perror("[IR] FAIL: pthread_create");
        return -1;
    }

    printf("[IR] TX (GPIO %d) + RX (GPIO %d) initialized\n", IR_TX_PIN, IR_RX_PIN);
    return 0;
}

/*
 * 開機自檢迴環測試
 * TX 發射一筆已知碼 → RX 應收到並比對
 * 測試 3 次，有任一次成功即 PASS
 */
int ir_selftest(void)
{
    const uint32_t TEST_CODE = 0xDEADBEEF;
    const int MAX_TRIES = 3;

    printf("[IR Selftest] Loopback test: TX sends 0x%08x, RX should decode it\n", TEST_CODE);

    for (int attempt = 1; attempt <= MAX_TRIES; attempt++) {
        /* 清空 RX buffer */
        atomic_store(&rx_last_code, 0);
        usleep(50000);

        /* TX 發射 */
        printf("[IR Selftest] Attempt %d/%d: sending...\n", attempt, MAX_TRIES);
        ir_send_nec(TEST_CODE);

        /* 等待 RX 解碼 (最多 500ms) */
        for (int wait = 0; wait < 50; wait++) {
            usleep(10000);  /* 10ms */
            uint32_t received = atomic_load(&rx_last_code);
            if (received != 0) {
                if (received == TEST_CODE) {
                    printf("[IR Selftest] PASS! TX->RX loopback OK (0x%08x)\n", received);
                    atomic_store(&rx_last_code, 0);  /* 清掉測試碼 */
                    return 0;
                } else {
                    printf("[IR Selftest] Received 0x%08x, expected 0x%08x (mismatch)\n",
                           received, TEST_CODE);
                    atomic_store(&rx_last_code, 0);
                    break;  /* 試下一輪 */
                }
            }
        }
        printf("[IR Selftest] Attempt %d: no response\n", attempt);
    }

    printf("[IR Selftest] FAIL! TX->RX loopback failed after %d attempts\n", MAX_TRIES);
    printf("[IR Selftest] Check: IR LED (GPIO %d) and receiver (GPIO %d) must face each other\n",
           IR_TX_PIN, IR_RX_PIN);
    return -1;
}

uint32_t ir_recv_poll(void)
{
    return atomic_exchange(&rx_last_code, 0);
}

void ir_cleanup(void)
{
    rx_running = 0;
    pthread_join(rx_thread, NULL);

    if (tx_line) gpiod_line_release(tx_line);
    if (rx_line) gpiod_line_release(rx_line);
    if (chip)    gpiod_chip_close(chip);

    tx_line = NULL;
    rx_line = NULL;
    chip    = NULL;
}
