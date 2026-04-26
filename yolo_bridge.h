#ifndef YOLO_BRIDGE_H
#define YOLO_BRIDGE_H

/*
 * YOLO ONNX 推論橋接層 — 使用 ONNX Runtime C API
 * 實作在 yolo_bridge.c (純 C)
 */

/* 載入 ONNX 模型，回傳 0 成功 */
int yolo_init(const char *onnx_path);

/*
 * 對 32x24 溫度矩陣做 YOLO 推論。
 * temps: 768 個 float (已水平翻轉)
 * bg_ema: 背景 EMA 溫度
 * out_err_x: 輸出偏差值
 * 回傳 1 = 有偵測到人，0 = 無
 */
int yolo_detect(const float *temps, float bg_ema, int *out_err_x);

void yolo_cleanup(void);

#endif /* YOLO_BRIDGE_H */
