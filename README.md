# Edge AI Smart Tracking Fan

Raspberry Pi 邊緣運算智慧風扇。以 C 語言實作核心引擎，透過 IR 紅外線控制市售電風扇，結合 MLX90640 熱感測人體追蹤與離線語音辨識。

---

## 系統架構

```
                    +-----------------------+
                    |     main.c (C)        |
                    |  主控迴圈 + 執行緒管理  |
                    +--+-------+-------+----+
                       |       |       |
          +------------+  +----+----+  +------------+
          |               |         |               |
  +-----------+   +------------+  +-----------+  +----------+
  | ir_nec.c  |   | mlx_sensor |  | voice_    |  | udp_     |
  | IR 發射   |   | + tracker  |  | brain.c   |  | sender.c |
  | IR 接收   |   | 熱影像追蹤  |  | 語音 STT  |  | → Flask  |
  +-----------+   +------------+  +-----------+  +----------+
       |               |                              |
       v               v                              v
  +---------+   +----------+                  +---------------+
  | 市售電扇 |   | MLX90640 |                  | flask_        |
  | (IR控制) |   | 熱感測器  |                  | dashboard.py  |
  +---------+   +----------+                  | (可選, Python) |
                                              +---------------+
```

### 論文對應的三層架構

| 層級 | 功能 | 對應模組 |
|------|------|----------|
| **感測層** | MLX90640 紅外線熱影像擷取 | `mlx_sensor.c` + `i2c_driver.c` |
| **決策層** | 質心追蹤 / YOLO 回退 / 延遲偏移計算 | `tracker.c` + `yolo_bridge.cpp` |
| **執行層** | IR 發射 NEC 指令控制風扇馬達 | `ir_nec.c` + `fan_state.c` |

語音控制為獨立平行通道：麥克風錄音 → Vosk STT → 規則式意圖分類 → IR 指令。

---

## 延遲偏移追蹤 (Delay-Offset Tracking)

市售電風扇的擺頭馬達只能透過 IR 遙控開關，無法直接指定角度。系統以**時間延遲**近似角度補償：

```
1. MLX90640 讀取熱影像 → 計算人體質心 err_x (像素偏差)
2. 若 |err_x| > DEAD_ZONE:
     delay_ms = DELAY_BASE_MS + DELAY_GAIN_MS × |err_x|
3. IR 發射「擺頭 ON」→ usleep(delay_ms) → IR 發射「擺頭 OFF」
4. 冷卻期 TRACK_COOLDOWN_MS，避免過度修正
```

校準參數 (config.h):

| 參數 | 預設值 | 說明 |
|------|--------|------|
| `DEAD_ZONE_PX` | 3 | 質心死區 (像素) |
| `DELAY_BASE_MS` | 80 | 基礎延遲 (系統反應補償) |
| `DELAY_GAIN_MS` | 15 | 每像素延遲 ms (取決於風扇擺頭角速度) |
| `TRACK_COOLDOWN_MS` | 500 | 兩次修正間冷卻時間 |

> `DELAY_GAIN_MS` 需依實際風扇的擺頭角速度校準。方法：量測風扇擺頭全行程 (如 90 度) 所需時間，換算每度毫秒數，再乘以每像素對應的角度。

---

## 語音控制流程

```
麥克風 (arecord) → WAV → Vosk STT (離線中文) → 規則式意圖攔截 → IR 指令
```

支援指令：

| 語音 | 意圖 | 動作 |
|------|------|------|
| 開 / 啟動 | POWER_ON | IR 開機 |
| 關 / 停 | POWER_OFF | IR 關機 |
| 追蹤 / 跟著 / 吹我 | TRACK_ON | 啟動延遲偏移追蹤 |
| 停止追蹤 / 關閉追蹤 | TRACK_OFF | 停止追蹤 |
| 擺頭 / 旋轉 | OSCILLATE_ON | IR 擺頭 |
| 避 / 旁 | AVOID | 反向擺頭避開 |
| 回正 / 中間 | CENTER | 停止並重置 |
| 左 / 右 | TURN | 方向控制 |

STT 使用 Vosk C API (若已安裝 `libvosk`) 或 Python subprocess 回退。

---

## 檔案結構

```
AI-Smart-Fan/
├── main.c              主程式：執行緒管理、鍵盤/IR/語音控制
├── config.h            所有參數集中設定
├── ir_nec.c/h          NEC 紅外線發射 (GPIO 18) / 接收 (GPIO 23)
├── fan_state.c/h       風扇狀態機 (電源/風速/擺頭/模式/定時)
├── mlx_sensor.c/h      MLX90640 熱影像讀取 + 質心計算
├── tracker.c/h         延遲偏移追蹤演算法
├── voice_brain.c/h     語音錄製 + Vosk STT + 意圖分類
├── yolo_bridge.c/h     YOLO ONNX 回退偵測 (ONNX Runtime C API)
├── udp_sender.c/h      UDP 封包送 Flask
├── i2c_driver.c        I2C 底層驅動
├── flask_dashboard.py  Flask 熱影像儀表板 (Python, 可選)
└── CMakeLists.txt      建置設定
```

---

## 啟動方式

### 編譯

```bash
cd build
cmake ..
make smart_fan
```

### 執行

```bash
# 完整模式 (含 Flask 串流)
# Terminal 1:
./smart_fan

# Terminal 2:
python3 flask_dashboard.py
# 瀏覽器開啟 http://<Pi-IP>:5000

# 不啟用 Flask 串流
./smart_fan --no-flask
```

### 鍵盤控制

| 按鍵 | 功能 |
|------|------|
| `e` | 錄音 4 秒 → 語音辨識 → 執行 |
| `t` | 切換追蹤模式 |
| `p` | 切換電源 (IR) |
| `o` | 切換擺頭 (IR) |
| `+` / `-` | 風速加減 (IR) |
| `q` | 離開 |

---

## 硬體接線 (BCM)

| 功能 | GPIO | 說明 |
|------|------|------|
| IR 發射 (TX) | 18 | NEC 38kHz LED → 風扇 |
| IR 接收 (RX) | 23 | 使用者遙控器 → Pi |
| MLX90640 | I2C-1 (SDA/SCL) | 熱感測器 0x33 |

---

## 模型權重

| 模型 | 路徑 | 用途 |
|------|------|------|
| YOLO ONNX | `/home/test/Fan_0415/model/best.onnx` | 人體偵測回退 |
| Vosk zh | `/home/test/Fan_0415/model/vosk-model-small-cn-0.22/` | 中文語音辨識 |

---

## 依賴

- **libgpiod** — GPIO 控制 (`sudo apt install libgpiod-dev`)
- **ONNX Runtime** — YOLO 推論 (已內含於 `ort_lib/`，支援 YOLOv8 DFL 層)
- **MLX90640 Library** — 位於 `/home/test/mlx90640-library/`
- **Vosk** (可選) — 原生 C STT (`libvosk-dev` 或 [GitHub Releases](https://github.com/alphacep/vosk-api/releases))
- **Flask + OpenCV** (可選) — 儀表板 (`pip3 install flask opencv-python`)

> 注意：OpenCV 4.6.0 的 DNN 模組不支援 YOLOv8 的 DFL Reshape 層，因此改用 ONNX Runtime C API。
