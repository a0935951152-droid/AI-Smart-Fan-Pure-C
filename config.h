#ifndef CONFIG_H
#define CONFIG_H

/* ===== GPIO Pins (BCM) ===== */
#define IR_TX_PIN       18      /* IR LED 發射腳位 */
#define IR_RX_PIN       11      /* IR 接收器腳位   */
#define GPIO_CHIP       "gpiochip4"

/* ===== MLX90640 ===== */
#define MLX_I2C_ADDR    0x33
#define MLX_WIDTH       32
#define MLX_HEIGHT      24
#define MLX_PIXELS      (MLX_WIDTH * MLX_HEIGHT)  /* 768 */

/* ===== 熱影像追蹤參數 ===== */
#define EMA_ALPHA       0.03f   /* 背景溫度 EMA 平滑係數 */
#define TEMP_THRESH     4.5f    /* 高於背景多少度算熱源   */
#define MIN_HOT_PIXELS  40      /* 熱源最低像素數 (低於此啟動 YOLO) */

/* ===== YOLO ONNX ===== */
#define YOLO_ONNX_PATH  "/home/test/Fan_0415/model/best.onnx"
#define YOLO_CONF_THRESH 0.50f
#define YOLO_INPUT_SIZE 160

/* ===== 追蹤控制 (Single-Toggle + 雙向漂移 + 看門狗) ===== */
/*
 * 遲滯帶決定「何時發 IR」：
 *   |err| > START → 發一次 IR 啟動擺頭
 *   |err| < STOP  → 發一次 IR 煞停
 *   中間不動作
 *
 * 雙向漂移驗證軟體狀態是否跟實體同步：
 *   以為在擺 + drift < STILL  → 風扇其實停了，強制重設
 *   以為停了 + drift > MOVING → 風扇其實在擺，強制重設
 *
 * 看門狗：搜尋模式下每隔 SEARCH_WATCHDOG_MS 重發一次 IR，
 * 防止風扇意外停擺造成系統空轉。
 */
#define START_THRESHOLD_PX  10   /* 偏差超過此值才觸發修正 */
#define STOP_THRESHOLD_PX   4    /* 偏差低於此值才鎖定     */
#define COMMAND_COOLDOWN_MS 1200 /* 兩次 IR 最短間隔 */
#define ERR_EMA_ALPHA       0.7f /* 誤差平滑係數 (新值權重) */
#define NO_PERSON_TIMEOUT_MS 6000 /* 無人超時→擺頭搜尋 */
#define SEARCH_WATCHDOG_MS  5000 /* 搜尋看門狗：首次搜尋後的重試等待 */
#define WATCHDOG_MAX_RETRIES 1   /* 一次性重試，避免連續介入干擾正常擺頭 */
#define DRIFT_CHECK_FRAMES  8    /* 漂移偵測觀察幀數 */
#define DRIFT_STILL_PX      3    /* drift < 此值 → 判定為停 */
#define DRIFT_MOVING_PX     6    /* drift > 此值 → 判定為擺 (STILL 兩倍做遲滯) */
#define DRIFT_COOLDOWN_MS   2000 /* 漂移修正後的冷卻，避免連續翻轉 */

/* ===== 風扇 IR 遙控碼 (NEC, 發射給風扇) ===== */
#define FAN_CODE_POWER      0x10e7e01f
#define FAN_CODE_OSCILLATE  0x10e738c7
#define FAN_CODE_MODE       0x10e7f807
#define FAN_CODE_SPEED_UP   0x10e7b847
#define FAN_CODE_SPEED_DOWN 0x10e77887
#define FAN_CODE_TIMER_UP   0x10e7c837
#define FAN_CODE_TIMER_DOWN 0x10e76897
#define FAN_CODE_LIGHT      0x10e7ff00

/* ===== 使用者遙控器碼 (NEC, 從第二支遙控器接收) ===== */
/* 此遙控器只控制 Pi 的追蹤/語音系統，不直接控制風扇 */
#define USER_CODE_TOGGLE_TRACK  0xff629d    /* 追蹤系統 開/關 */
#define USER_CODE_VOICE_ON      0xffa25d    /* 語音系統 開啟 (錄音+辨識) */
#define USER_CODE_VOICE_MUTE    0xffe21d    /* 語音系統 靜音 */

/* ===== UDP 串流 (到 Flask) ===== */
#define UDP_IP          "127.0.0.1"
#define UDP_PORT        5005

/* ===== 語音模組 ===== */
#define VOICE_CARD          1       /* arecord card 號碼 (AB13X USB Audio) */
#define VOICE_DEVICE        0       /* arecord device 號碼 */
#define VOICE_DURATION      4       /* 預設錄音秒數 */
#define VOSK_MODEL_PATH     "/home/test/Fan_0415/model/vosk-model-small-cn-0.22"
#define VOSK_PYTHON         "/home/test/fan/.venv/bin/python3"

/* ===== 主迴圈 ===== */
#define FRAME_INTERVAL_MS  62   /* ~16 Hz MLX 讀取週期 */

#endif /* CONFIG_H */
