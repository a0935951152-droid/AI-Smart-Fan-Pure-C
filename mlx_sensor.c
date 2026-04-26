#include "mlx_sensor.h"
#include "config.h"
#include "MLX90640_API.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static uint16_t ee_data[832];
static paramsMLX90640 mlx_params;
static uint16_t frame_buf[834];
static float    raw_temps[MLX_PIXELS];
static float    bg_ema_val = -1.0f;

/* 簡易排序用於中位數 */
static int cmp_float(const void *a, const void *b)
{
    float fa = *(const float *)a;
    float fb = *(const float *)b;
    return (fa > fb) - (fa < fb);
}

int mlx_sensor_init(void)
{
    printf("[MLX] Initializing MLX90640...\n");

    MLX90640_SetRefreshRate(MLX_I2C_ADDR, 0x05);  /* 16 Hz */
    MLX90640_SetChessMode(MLX_I2C_ADDR);

    if (MLX90640_DumpEE(MLX_I2C_ADDR, ee_data) != 0) {
        fprintf(stderr, "[MLX] DumpEE failed\n");
        return -1;
    }
    if (MLX90640_ExtractParameters(ee_data, &mlx_params) != 0) {
        fprintf(stderr, "[MLX] ExtractParameters failed\n");
        return -1;
    }

    bg_ema_val = -1.0f;
    printf("[MLX] MLX90640 ready\n");
    return 0;
}

int mlx_sensor_read(float *temps, float *bg_ema, int *err_x, int *hot_pixels)
{
    /* 讀取兩個子頁 */
    int status = -1;
    for (int v = 0; v < 2; ++v) {
        status = MLX90640_GetFrameData(MLX_I2C_ADDR, frame_buf);
        if (status < 0) continue;
        float eTa = MLX90640_GetTa(frame_buf, &mlx_params);
        MLX90640_CalculateTo(frame_buf, &mlx_params, 0.95f, eTa, raw_temps);
    }
    if (status < 0) return -1;

    /* 水平翻轉 + 複製到輸出 */
    for (int y = 0; y < MLX_HEIGHT; ++y)
        for (int x = 0; x < MLX_WIDTH; ++x)
            temps[y * MLX_WIDTH + x] = raw_temps[y * MLX_WIDTH + (MLX_WIDTH - 1 - x)];

    /* 中位數 → 背景 EMA */
    float sorted[MLX_PIXELS];
    memcpy(sorted, temps, sizeof(sorted));
    qsort(sorted, MLX_PIXELS, sizeof(float), cmp_float);
    float median = sorted[MLX_PIXELS / 2];

    if (bg_ema_val < 0.0f)
        bg_ema_val = median;
    else
        bg_ema_val = (1.0f - EMA_ALPHA) * bg_ema_val + EMA_ALPHA * median;

    *bg_ema = bg_ema_val;

    /* 質心計算 */
    float threshold = bg_ema_val + TEMP_THRESH;
    float sum_x = 0.0f;
    int   count = 0;

    for (int y = 0; y < MLX_HEIGHT; ++y) {
        for (int x = 0; x < MLX_WIDTH; ++x) {
            if (temps[y * MLX_WIDTH + x] >= threshold) {
                sum_x += (float)x;
                count++;
            }
        }
    }

    *hot_pixels = count;

    if (count >= MIN_HOT_PIXELS)
        *err_x = (int)(sum_x / count) - (MLX_WIDTH / 2);
    else
        *err_x = 0;

    return 0;
}
