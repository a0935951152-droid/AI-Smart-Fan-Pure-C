# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Run

```bash
source ~/test/env/bin/activate
python main_supervisor.py
```

Opens a Flask MJPEG stream on `http://<host>:5000/`. No build / lint / test suite exists — changes are validated by running on the Raspberry Pi hardware.

Interactive keys in the terminal running `main_supervisor.py`:
- `e` — record 4s from mic and send to the voice brain
- `m` — process an existing audio file path
- `q` — quit

## Architecture

The project is an edge-AI smart fan running entirely on a Raspberry Pi (no cloud). `main_supervisor.py` is the single entry point and orchestrator — all hardware objects are instantiated there as module-level singletons, and global state (`sys_power`, `sys_tracking`, `sys_oscillating`, `sys_status_text`) lives in that file.

Three concurrent execution contexts share that global state:

1. **`hardware_control_loop`** (daemon thread) — polls `IRReceiver` for NEC remote commands, drives auto-oscillation, and runs YOLO-based tracking: reads `VisionTracker.get_tracking_data()` → `(person_count, err_x, frame)` and nudges the stepper via `MotorController.rotate()` when `|err_x| > DEAD_ZONE` (50 px), stepping `TURN_DEG` (8°) at a time.
2. **Flask server** (daemon thread) — `generate_frames()` consumes the same `vision.get_tracking_data()`, overlays status/angle text, and streams JPEG frames at `/video_feed`.
3. **Main thread** — terminal key loop. On `e`, records via `MicrophoneController`, hands the audio to `VoiceBrain.process_audio(audio, current_angle, p_count, err_x)`, which returns a string decision. The main loop maps decisions (`POWER_ON/OFF`, `TRACK_ON/OFF`, `AVOID`, `CENTER`, `TURN_LEFT`, `TURN_RIGHT`) to mutations on the globals and calls into `fan` / `motor`.

`VoiceBrain` composes Faster-Whisper (STT, `tiny` model) + `llama_cpp` running Qwen2.5-0.5B-Instruct Q8 GGUF for intent classification; it takes the current hardware state as context so the LLM can filter nonsensical commands. `MotorController` enforces a ±60° safety limit and tracks `current_angle` so both oscillation reversal and `center()` work without encoders.

### Model weights

`main_supervisor.py` loads weights from `weights/yolo/best.pt` and `weights/qwen/qwen2.5-0.5b-instruct-q8_0.gguf` (paths relative to CWD). The actual checkpoints live one level up at `../model/` (`best.pt`, `best.onnx`, `qwen2.5-0.5b-instruct-q8_0.gguf`) plus the Vosk zh model at `../model/vosk-model-small-cn-0.22/`. A `weights/` symlink or directory is expected at runtime.

### Hardware pins (BCM)

- `BUTTON_PIN = 12` (PUD_DOWN, 3.3 V wake button)
- `IR_PIN = 23` (NEC IR receiver)
- Fan H-bridge: GPIO 24 / 25
- Stepper + MLX90640 thermal sensor over I²C — see `modules/motor_ctrl.py` / `vision_tracker.py`

## Tuning knobs

- `DEAD_ZONE`, `TURN_DEG` — tracking responsiveness (top of `hardware_control_loop`)
- `duration=4` on `mic.record()` — voice capture length
- `VoiceBrain(n_threads=4, n_ctx=512)` — llama.cpp CPU / RAM trade-off
- `MotorController(max_angle=60)` — physical safety limit
