/*
 * AI Smart Fan — Main (Pure C)
 *
 * Threads:
 *   1. IR RX     — (inside ir_nec.c) decodes NEC from both remotes
 *   2. Sensor    — MLX90640 → centroid/YOLO → delay-offset → IR TX
 *   3. Voice     — continuous recording → Vosk STT → intent classify
 *   Main         — IR dispatch + keyboard + UDP to Flask
 */
#include "config.h"
#include "ir_nec.h"
#include "fan_state.h"
#include "mlx_sensor.h"
#include "tracker.h"
#include "yolo_bridge.h"
#include "udp_sender.h"
#include "voice_brain.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <termios.h>
#include <stdatomic.h>

/* ===== Global State ===== */
static FanState  fan;
static Tracker   tracker;
static volatile int running = 1;
static int use_udp = 1;

static volatile uint32_t last_ir = 0;
static volatile int last_voice = 0;
static volatile int voice_enabled = 0;  /* 語音預設關閉，遙控器 0xffa25d 開啟 */

/* 語音背景執行緒 → 主迴圈 通訊 */
static atomic_int voice_pending = ATOMIC_VAR_INIT(0);
static atomic_int voice_result  = ATOMIC_VAR_INIT(0);

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)(ts.tv_sec * 1000L + ts.tv_nsec / 1000000L);
}

/* ===== Voice Background Thread ===== */
static void *voice_loop(void *arg)
{
    (void)arg;
    printf("[Voice] Background listener started (always-on)\n");

    while (running) {
        if (!voice_enabled) {
            usleep(500000);
            continue;
        }

        VoiceDecision d = voice_listen_and_decide(VOICE_DURATION);
        if (d != VOICE_IGNORE) {
            atomic_store(&voice_result, (int)d);
            atomic_store(&voice_pending, 1);
            printf("[Voice] Decision ready: %s\n", voice_decision_name(d));
        } else {
            /* 錄音或辨識失敗時退避，避免刷屏 */
            usleep(2000000);  /* 2 秒 */
        }
    }

    printf("[Voice] Background listener exited\n");
    return NULL;
}

/*
 * ===== Execute Voice Decision =====
 *
 * 語音是使用者明確意圖，無條件發送 IR 指令。
 * 風扇硬體狀態由 IR 回波經 fan_state_process() 更新。
 */
static void execute_voice_decision(VoiceDecision d)
{
    last_voice = (int)d;
    printf("[Voice] Executing: %s\n", voice_decision_name(d));

    switch (d) {
    case VOICE_POWER_ON:
        printf("[Voice] -> IR POWER (turn ON)\n");
        ir_send_nec(FAN_CODE_POWER);
        break;

    case VOICE_POWER_OFF:
        printf("[Voice] -> IR POWER (turn OFF)\n");
        ir_send_nec(FAN_CODE_POWER);
        tracker_set_active(&tracker, false);
        break;

    case VOICE_TRACK_ON:
        printf("[Voice] -> Tracking ON\n");
        tracker_set_active(&tracker, true);
        tracker.fan_oscillating = fan.oscillating;  /* 同步實體狀態 */
        if (!fan.power_on)
            ir_send_nec(FAN_CODE_POWER);
        break;

    case VOICE_TRACK_OFF:
        tracker_set_active(&tracker, false);
        break;

    case VOICE_OSCILLATE_ON:
        printf("[Voice] -> IR OSCILLATE\n");
        ir_send_nec(FAN_CODE_OSCILLATE);
        tracker_set_active(&tracker, false);
        break;

    case VOICE_OSCILLATE_OFF:
        printf("[Voice] -> IR OSCILLATE (stop)\n");
        ir_send_nec(FAN_CODE_OSCILLATE);
        break;

    case VOICE_AVOID:
        tracker_set_active(&tracker, false);
        ir_send_nec(FAN_CODE_OSCILLATE);
        usleep(800000);
        ir_send_nec(FAN_CODE_OSCILLATE);
        break;

    case VOICE_CENTER:
        tracker_set_active(&tracker, false);
        ir_send_nec(FAN_CODE_OSCILLATE);
        break;

    case VOICE_TURN_LEFT:
    case VOICE_TURN_RIGHT:
        ir_send_nec(FAN_CODE_OSCILLATE);
        tracker_set_active(&tracker, false);
        break;

    default:
        break;
    }
}

/* ===== Sensor + Tracking Thread ===== */
static void *sensor_loop(void *arg)
{
    (void)arg;
    float    temps[MLX_PIXELS];
    float    bg_ema;
    int      err_x, hot_pixels;
    UDPPacket pkt;

    printf("[Sensor] Tracking loop started\n");

    while (running) {
        long t0 = now_ms();

        if (mlx_sensor_read(temps, &bg_ema, &err_x, &hot_pixels) < 0) {
            usleep(20000);
            continue;
        }

        int mode = 0;
        if (hot_pixels < MIN_HOT_PIXELS) {
            int yolo_err = 0;
            if (yolo_detect(temps, bg_ema, &yolo_err)) {
                err_x = yolo_err;
                mode = 1;
            }
        }

        /* Single-toggle tracking */
        if (tracker.active && fan.power_on) {
            tracker_update(&tracker, err_x, hot_pixels);
        }

        /* UDP to Flask */
        if (use_udp) {
            memcpy(pkt.temps, temps, sizeof(pkt.temps));
            pkt.bg_ema            = bg_ema;
            pkt.err_x             = err_x;
            pkt.hot_pixels        = hot_pixels;
            pkt.tracking_mode     = mode;
            pkt.fan_power         = fan.power_on;
            pkt.fan_speed         = fan.speed;
            pkt.fan_oscillating   = fan.oscillating || tracker.fan_oscillating;
            pkt.tracker_active    = tracker.active;
            pkt.tracker_locked    = tracker.locked;
            pkt.delay_ms          = tracker.last_delay_ms;
            pkt.voice_enabled     = voice_enabled;
            pkt.last_ir_cmd       = (int32_t)last_ir;
            pkt.last_voice_decision = last_voice;
            udp_sender_send(&pkt);
        }

        long elapsed = now_ms() - t0;
        if (elapsed < FRAME_INTERVAL_MS)
            usleep((unsigned)((FRAME_INTERVAL_MS - elapsed) * 1000));
    }

    printf("[Sensor] Tracking loop exited\n");
    return NULL;
}

/* ===== IR Dispatch ===== */
/*
 * RX 同時收到兩種碼：
 *   0x10e7xxxx — Pi 自己 TX 發射後的回波 → 更新風扇狀態
 *   0x00ffxxxx — 使用者遙控器 → 控制追蹤/語音系統
 */
static void dispatch_ir(uint32_t code)
{
    last_ir = code;

    /* --- 風扇遙控碼回波 (Pi TX → RX echo) --- */
    if ((code & 0xFFFF0000) == 0x10e70000) {
        fan_state_process(&fan, code);
        /*
         * 把實體擺頭狀態同步回 tracker，涵蓋：
         *   (a) 使用者遙控器手動按擺頭介入
         *   (b) tracker 自己發 IR 後的 echo 確認 (此時值相同，no-op)
         */
        tracker.fan_oscillating = fan.oscillating;
        return;
    }

    /* --- 使用者遙控器 (0xff series) --- */
    /* 去除可能的前綴 00，比對低 24 bits */
    uint32_t code24 = code & 0x00FFFFFF;

    if (code24 == (USER_CODE_TOGGLE_TRACK & 0x00FFFFFF)) {
        tracker_set_active(&tracker, !tracker.active);
        if (tracker.active)
            tracker.fan_oscillating = fan.oscillating;  /* 同步實體狀態 */
        printf("[Remote] Tracking: %s\n", tracker.active ? "ON" : "OFF");

        if (tracker.active && !fan.power_on) {
            ir_send_nec(FAN_CODE_POWER);
            /* fan.power_on 由回波更新 */
            printf("[Remote] -> Auto power ON (IR sent)\n");
        }

    } else if (code24 == (USER_CODE_VOICE_ON & 0x00FFFFFF)) {
        voice_enabled = 1;
        printf("[Remote] Voice ON\n");

    } else if (code24 == (USER_CODE_VOICE_MUTE & 0x00FFFFFF)) {
        voice_enabled = 0;
        printf("[Remote] Voice MUTED\n");

    } else {
        printf("[Remote] Unknown: 0x%08x (24bit: 0x%06x)\n", code, code24);
    }
}

/* ===== Keyboard ===== */
static char get_key(void)
{
    struct termios old, raw;
    tcgetattr(STDIN_FILENO, &old);
    raw = old;
    raw.c_lflag &= ~(ICANON | ECHO);
    raw.c_cc[VMIN]  = 0;
    raw.c_cc[VTIME] = 1;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    char ch = 0;
    read(STDIN_FILENO, &ch, 1);
    tcsetattr(STDIN_FILENO, TCSANOW, &old);
    return ch;
}

static void sig_handler(int sig)
{
    (void)sig;
    running = 0;
}

/* 啟動前清除殘留的 smart_fan (佔住 GPIO 的元兇) */
static void kill_stale_instances(void)
{
    pid_t my_pid = getpid();
    char cmd[128];
    /* 找出其他 smart_fan 程序並 kill -9 */
    snprintf(cmd, sizeof(cmd),
        "ps -eo pid,comm 2>/dev/null | grep smart_fan | "
        "awk '{if($1!=%d)print $1}' | xargs -r kill -9 2>/dev/null",
        (int)my_pid);
    system(cmd);
    usleep(200000);  /* 等 200ms 讓 kernel 釋放 GPIO */
}

/* ===== Main ===== */
int main(int argc, char *argv[])
{
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-flask") == 0)
            use_udp = 0;
        else if (strcmp(argv[i], "--voice") == 0)
            voice_enabled = 1;
    }

    kill_stale_instances();

    signal(SIGINT, sig_handler);
    signal(SIGTERM, sig_handler);
    signal(SIGTSTP, sig_handler);  /* Ctrl+Z 也正常關閉 */

    printf("=== AI Smart Fan (C Engine) ===\n");
    printf("  (stale processes auto-cleaned)\n");
    printf("Flask: %s | Voice: %s | Tracking: OFF | Fan: OFF\n",
           use_udp ? "ON" : "OFF",
           voice_enabled ? "ON" : "OFF");
    printf("  (use remote 0xffa25d or --voice flag to enable voice)\n\n");

    fan_state_init(&fan);
    tracker_init(&tracker);

    if (ir_init() != 0) { fprintf(stderr, "IR init failed\n"); return 1; }

    /* IR loopback self-test */
    if (ir_selftest() != 0) {
        fprintf(stderr, "[WARN] IR selftest FAILED\n\n");
    }

    if (mlx_sensor_init() != 0) { fprintf(stderr, "MLX init failed\n"); return 1; }
    if (use_udp && udp_sender_init() != 0) { fprintf(stderr, "UDP init failed\n"); return 1; }
    if (yolo_init(YOLO_ONNX_PATH) != 0)
        printf("[Main] YOLO disabled, centroid-only\n");

    voice_init(VOSK_MODEL_PATH);

    /* Start threads */
    pthread_t sensor_tid, voice_tid;
    pthread_create(&sensor_tid, NULL, sensor_loop, NULL);
    pthread_create(&voice_tid, NULL, voice_loop, NULL);

    printf("\n");
    printf("  Remote (0xff):\n");
    printf("    0xff629d  Toggle tracking\n");
    printf("    0xffa25d  Voice ON\n");
    printf("    0xffe21d  Voice MUTE\n");
    printf("  Keyboard:\n");
    printf("    t  Toggle tracking     p  Fan power (IR TX)\n");
    printf("    o  Fan oscillate (TX)  e  Voice record once\n");
    printf("    +/-  Fan speed (TX)    q  Quit\n");
    printf("\n");

    /* Main loop */
    while (running) {
        /* 1. IR from either remote */
        uint32_t ir_code = ir_recv_poll();
        if (ir_code != 0)
            dispatch_ir(ir_code);

        /* 2. Voice decision from background thread */
        if (atomic_exchange(&voice_pending, 0)) {
            VoiceDecision d = (VoiceDecision)atomic_load(&voice_result);
            execute_voice_decision(d);
        }

        /* 3. Keyboard */
        char key = get_key();
        switch (key) {
        case 'q': case 'Q':
            running = 0;
            break;
        case 'e': case 'E': {
            VoiceDecision d = voice_listen_and_decide(VOICE_DURATION);
            execute_voice_decision(d);
            break;
        }
        case 't': case 'T':
            tracker_set_active(&tracker, !tracker.active);
            if (tracker.active)
                tracker.fan_oscillating = fan.oscillating;  /* 同步實體狀態 */
            printf("[Key] Tracking: %s\n", tracker.active ? "ON" : "OFF");
            if (tracker.active && !fan.power_on)
                ir_send_nec(FAN_CODE_POWER);
            break;
        case 'p': case 'P':
            ir_send_nec(FAN_CODE_POWER);
            /* fan.power_on 由 IR 回波經 fan_state_process 更新 */
            printf("[Key] Power toggle sent\n");
            break;
        case 'o': case 'O':
            ir_send_nec(FAN_CODE_OSCILLATE);
            tracker_set_active(&tracker, false);
            /* fan.oscillating 由回波更新 */
            printf("[Key] Oscillation toggle sent\n");
            break;
        case '+':
            ir_send_nec(FAN_CODE_SPEED_UP);
            /* fan.speed 由回波更新 */
            printf("[Key] Speed up sent\n");
            break;
        case '-':
            ir_send_nec(FAN_CODE_SPEED_DOWN);
            printf("[Key] Speed down sent\n");
            break;
        }

        usleep(50000);
    }

    /* Cleanup */
    pthread_join(sensor_tid, NULL);
    pthread_join(voice_tid, NULL);
    voice_cleanup();
    yolo_cleanup();
    if (use_udp) udp_sender_close();
    ir_cleanup();

    printf("[Main] Shutdown complete\n");
    return 0;
}
