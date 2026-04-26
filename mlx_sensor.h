#ifndef MLX_SENSOR_H
#define MLX_SENSOR_H

#include <stdint.h>

/* 初始化 MLX90640 (I2C + 校準參數) */
int mlx_sensor_init(void);

/*
 * 讀取一幀溫度資料，並計算熱源質心。
 *
 * 輸出：
 *   temps[768] — 溫度矩陣 (已水平翻轉)
 *   bg_ema     — 背景 EMA 溫度
 *   err_x      — 質心相對中心的偏差 (像素)
 *   hot_pixels — 高於門檻的像素數
 *
 * 回傳 0 成功，-1 讀取失敗。
 */
int mlx_sensor_read(float *temps, float *bg_ema, int *err_x, int *hot_pixels);

#endif /* MLX_SENSOR_H */
