# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Build & Run

```bash
cd build && cmake .. && make smart_fan
./smart_fan                 # 完整模式 (UDP → Flask dashboard)
./smart_fan --no-flask      # 不送 UDP
./smart_fan --voice         # 啟動時就開語音 (預設關閉，需遙控器 0xffa25d 開啟)
```

Optional dashboard (separate terminal):
```bash
python3 flask_dashboard.py  # http://<pi>:5000
```

No lint / test suite. 變更靠在樹莓派上實機驗證。`build/` 不入 Git，需自己 `mkdir build && cmake ..`。

`smart_fan` 啟動時會自動 `kill -9` 其他殘留的 `smart_fan` 進程以釋放 GPIO（見 `main.c:281` `kill_stale_instances`），所以不需要手動清理。

## Architecture

純 C 邊緣 AI 風扇，跑在 Raspberry Pi 5（GPIO chip 是 `gpiochip4`，見 `config.h:7`）。`main.c` 是唯一入口，產出 `smart_fan` 執行檔。

四個並行 context：

1. **IR RX background thread**（在 `ir_nec.c:79` `rx_thread_func`，由 `ir_init()` 啟動）— libgpiod edge-detect 解 NEC，存入 ring buffer 給 `ir_recv_poll()` 拉。
2. **Sensor thread** (`main.c:147` `sensor_loop`) — `mlx_sensor_read()` 取 32×24 熱影像 + 質心 → 若熱像素少於 `MIN_HOT_PIXELS` 改用 `yolo_detect()` ONNX 回退 → 餵 `tracker_update()` → 打 UDP packet 給 Flask。週期 `FRAME_INTERVAL_MS` (62 ms ≈ 16 Hz)。
3. **Voice thread** (`main.c:51` `voice_loop`) — always-on listener。當 `voice_enabled==1` 時連續錄 `VOICE_DURATION` 秒 → Vosk STT → 規則式意圖分類，結果用 atomic `voice_pending`/`voice_result` 推給主迴圈。
4. **Main thread** — 輪詢 `ir_recv_poll()`、消費 voice 結果、讀鍵盤、5 ms idle。

### IR loopback 是「狀態真值來源」

風扇沒有編碼器、馬達狀態 API，所以 **Pi 自己發出的 IR 也會被自己的 RX 收到**，靠這個 echo 回到 `dispatch_ir()` (`main.c:213`) 經 `fan_state_process()` 更新 `FanState` struct。意義：

- 不要在發 IR 後立刻寫入軟體狀態 — 讓 echo 來更新，避免雙重寫造成漂移
- `dispatch_ir()` 用前綴區分：`0x10e7xxxx` = 風扇遙控碼回波（只更新狀態），`0x00ffxxxx` = 使用者第二支遙控器（控追蹤/語音系統，不直接控風扇）
- IR selftest (`ir_selftest()`) 失敗的話，整個系統會「認為自己沒在動」— 啟動時會印 WARN 但仍繼續

### Tracker：single-toggle + 延遲偏移 + 漂移看門狗

風扇沒辦法指定角度，只能 IR 切換內建擺頭。Tracker (`tracker.c`) 用三層機制：

- **遲滯帶**（`START_THRESHOLD_PX` / `STOP_THRESHOLD_PX`）— `|err| > START` 才發 IR 啟動擺頭，`|err| < STOP` 才煞停。中間區間什麼都不做。
- **雙向漂移驗證**（`DRIFT_*` 系列）— 觀察 `DRIFT_CHECK_FRAMES` 個 err_x 的變動量。「以為在擺但實際停了」或「以為停了但實際在擺」都會強制重設軟體狀態。
- **搜尋看門狗**（`SEARCH_WATCHDOG_MS` / `WATCHDOG_MAX_RETRIES`）— 連續 `NO_PERSON_TIMEOUT_MS` 沒人，進搜尋模式發擺頭 IR；過了 watchdog 沒看到人就重發一次（最多 retry 一次，避免持續干擾）。

### 語音

`voice_brain.c` 用 `arecord` (ALSA) 錄 16 kHz S16_LE WAV → 跳過 44-byte WAV header → 餵 `libvosk` C API → 規則式中文關鍵字 → `VoiceDecision` enum。意圖列舉與舊 Python 版相同（`voice_brain.h:16`）。語音預設 OFF，靠 `--voice` flag 或遙控器 `0xffa25d` 開啟。

語音是「使用者明確意圖」— `execute_voice_decision()` 無條件發 IR，不檢查當前狀態。實際結果一樣靠 IR echo 更新 `FanState`。

### YOLO 回退

`yolo_bridge.c` 用 ONNX Runtime C API 載 `best.onnx`（YOLOv8，DFL 層，OpenCV DNN 不支援所以不能用）。輸入是 `YOLO_INPUT_SIZE` (160) 灰階。**前處理必須逐項對齊 `~/fan/best.py` 的 `temp_to_gray`**（這是訓練時用的轉換）— 不對齊會推論失準。

## Hardware pins (BCM)

見 `config.h`：

- `IR_TX_PIN = 18` — IR LED 發射給風扇（與第二支遙控器使用同一通道）
- `IR_RX_PIN = 11` — IR 接收器，同時收風扇遙控與使用者遙控
- MLX90640 — I²C-1，addr `0x33`
- USB 麥克風 — `arecord plughw:1,0`（`VOICE_CARD=1, VOICE_DEVICE=0`，AB13X USB Audio）

GPIO chip 寫死 `gpiochip4`（Pi 5）。改 Pi 4 要動 `config.h:7`。

## Tuning knobs（全在 `config.h`）

| 場景 | 主要參數 |
|------|---------|
| 追蹤靈敏度 | `START_THRESHOLD_PX` (10), `STOP_THRESHOLD_PX` (4), `COMMAND_COOLDOWN_MS` (1200) |
| 誤差平滑 | `ERR_EMA_ALPHA` (0.7) |
| 漂移驗證 | `DRIFT_CHECK_FRAMES` (8), `DRIFT_STILL_PX` (3), `DRIFT_MOVING_PX` (6), `DRIFT_COOLDOWN_MS` (2000) |
| 看門狗 | `NO_PERSON_TIMEOUT_MS` (6000), `SEARCH_WATCHDOG_MS` (5000), `WATCHDOG_MAX_RETRIES` (1) |
| 熱影像 | `EMA_ALPHA` (0.03), `TEMP_THRESH` (4.5), `MIN_HOT_PIXELS` (40) |
| YOLO | `YOLO_CONF_THRESH` (0.5), `YOLO_INPUT_SIZE` (160) |
| 語音 | `VOICE_DURATION` (4) |
| 主迴圈 | `FRAME_INTERVAL_MS` (62) |

## External dependencies & 絕對路徑

- **libgpiod** — `apt install libgpiod-dev`
- **ONNX Runtime** — 預編 `.so` 在 `ort_lib/`（不入 Git，要自己擺進去），CMake 已設好 RPATH
- **Vosk C API** — `vosk_lib/libvosk.so`（同上）
- **MLX90640 library** — 寫死路徑 `/home/test/mlx90640-library`（`CMakeLists.txt:13`）
- **OpenCV** — 只給 `test_mlx_tracking` 用，主程式不需要

模型權重路徑（寫死絕對路徑於 `config.h`）：
- `YOLO_ONNX_PATH = /home/test/Fan_0415/model/best.onnx`
- `VOSK_MODEL_PATH = /home/test/Fan_0415/model/vosk-model-small-cn-0.22`

## 兩支遙控器代碼

**風扇原廠遙控**（`0x10e7` prefix，`config.h:51`）— Pi 也用這組碼發 IR：
```
POWER 0x10e7e01f   OSCILLATE 0x10e738c7   MODE 0x10e7f807
SPEED_UP 0x10e7b847  SPEED_DOWN 0x10e77887
TIMER_UP 0x10e7c837  TIMER_DOWN 0x10e76897   LIGHT 0x10e7ff00
```

**使用者第二支遙控器**（`0xff` prefix，`config.h:61`）— 不直接控風扇，控追蹤/語音系統：
```
0xff629d  Toggle tracking
0xffa25d  Voice ON
0xffe21d  Voice MUTE
```

## Keyboard

`t` tracking on/off ｜ `p` 風扇電源 (IR) ｜ `o` 擺頭 (IR) ｜ `+`/`-` 風速 (IR) ｜ `e` 錄一次語音 ｜ `q` 離開

## 檔案速覽

| 角色 | 檔案 |
|------|------|
| 入口 / 執行緒管理 | `main.c` |
| 全域常數 | `config.h` |
| IR NEC 編解碼 (含 RX thread) | `ir_nec.c/h` |
| 風扇狀態機（吃 IR echo） | `fan_state.c/h` |
| MLX90640 + 質心 | `mlx_sensor.c/h` + `i2c_driver.c` |
| 追蹤策略（遲滯/漂移/看門狗） | `tracker.c/h` |
| YOLO ONNX 推論回退 | `yolo_bridge.c/h` |
| 語音 (arecord + Vosk) | `voice_brain.c/h` |
| UDP 串流 | `udp_sender.c/h` |
| 可選 dashboard | `flask_dashboard.py` |
| C++ 測試 | `test_ir_loopback.cpp`, `test_mlx_tracking.cpp`, `linux_i2c_driver.cpp`, `fan_state_machine.hpp` |
| 舊 Python 版（保留） | `modules/voice_brain.py` 等 — 不再被 `smart_fan` 使用，但 benchmark 腳本 (`modules/intent_benchmark.py`, `stt_benchmark.py`, `ir_test.py`) 仍會 import |
