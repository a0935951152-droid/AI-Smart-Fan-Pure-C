/*
 * YOLO ONNX 推論 — 使用 ONNX Runtime C API (純 C)
 *
 * 取代原本的 OpenCV DNN (不支援 YOLOv8 DFL Reshape on OpenCV 4.6)
 * ONNX Runtime 完整支援 YOLOv8 ONNX 模型。
 */
#include "yolo_bridge.h"
#include "config.h"
#include "onnxruntime_c_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

static const OrtApi *ort = NULL;
static OrtEnv *env = NULL;
static OrtSession *session = NULL;
static OrtSessionOptions *opts = NULL;
static OrtMemoryInfo *mem_info = NULL;
static int loaded = 0;

/* 錯誤檢查巨集 */
#define ORT_CHECK(expr) do { \
    OrtStatus *_s = (expr); \
    if (_s) { \
        fprintf(stderr, "[YOLO ORT] %s\n", ort->GetErrorMessage(_s)); \
        ort->ReleaseStatus(_s); \
        return -1; \
    } \
} while(0)

/* 忽略回傳值 (suppress warn_unused_result) */
#define ORT_IGNORE(expr) do { OrtStatus *_s = (expr); if(_s) ort->ReleaseStatus(_s); } while(0)

int yolo_init(const char *onnx_path)
{
    ort = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (!ort) {
        fprintf(stderr, "[YOLO] OrtGetApi failed\n");
        return -1;
    }

    ORT_CHECK(ort->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "smart_fan", &env));
    ORT_CHECK(ort->CreateSessionOptions(&opts));
    ORT_IGNORE(ort->SetIntraOpNumThreads(opts, 2));

    OrtStatus *st = ort->CreateSession(env, onnx_path, opts, &session);
    if (st) {
        fprintf(stderr, "[YOLO] Model load failed: %s\n", ort->GetErrorMessage(st));
        ort->ReleaseStatus(st);
        return -1;
    }

    ORT_CHECK(ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem_info));

    loaded = 1;
    printf("[YOLO] ONNX Runtime model loaded: %s\n", onnx_path);
    return 0;
}

/*
 * 溫度矩陣 → 歸一化 RGB blob → ONNX 推論 → 解析 YOLOv8 輸出
 */
/*
 * 3x3 二值 morphology (OpenCV 預設 BORDER_CONSTANT=0 語意)
 *   dilate: 任一鄰居 (含自己) 為 1 則為 1；越界視為 0
 *   erode : 所有鄰居 (含自己) 為 1 才為 1；越界視為 0 → 邊界會被吃掉
 */
static void morph_3x3(const unsigned char *src, unsigned char *dst, int dilate)
{
    for (int y = 0; y < MLX_HEIGHT; ++y) {
        for (int x = 0; x < MLX_WIDTH; ++x) {
            unsigned char v = dilate ? 0u : 1u;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    int ny = y + dy, nx = x + dx;
                    unsigned char nv = 0;
                    if (ny >= 0 && ny < MLX_HEIGHT && nx >= 0 && nx < MLX_WIDTH)
                        nv = src[ny * MLX_WIDTH + nx];
                    if (dilate) { if (nv) v = 1; }
                    else        { if (!nv) v = 0; }
                }
            }
            dst[y * MLX_WIDTH + x] = v;
        }
    }
}

int yolo_detect(const float *temps, float bg_ema, int *out_err_x)
{
    if (!loaded) return 0;
    *out_err_x = 0;

    const int IN = YOLO_INPUT_SIZE;
    float *input_blob = (float *)calloc(1 * 3 * IN * IN, sizeof(float));
    if (!input_blob) return 0;

    float lo = bg_ema - 6.0f;
    float hi = bg_ema + 18.0f;
    float range = (hi - lo > 0.001f) ? (hi - lo) : 1.0f;

    /*
     * 與 best.py temp_to_gray 訓練前處理對齊：
     *   1) gray = clip((t-lo)/24, 0, 1) * (1 - BG_DARKEN=0.25)  → 背景暗化
     *   2) band = 34 <= t <= 38
     *   3) boost = clip(1 - |t-36|/2, 0, 1) * (140/255)         → 人體帶提亮
     *   4) band 做 CLOSE+OPEN morph 後取邊界像素強制為 1.0      → 體輪廓 (近似 Canny)
     */
    float gray_small[MLX_PIXELS];
    unsigned char band[MLX_PIXELS];

    for (int i = 0; i < MLX_PIXELS; ++i) {
        float t = temps[i];
        float norm = (t - lo) / range;
        if (norm < 0.0f) norm = 0.0f;
        if (norm > 1.0f) norm = 1.0f;

        float gray_val = norm * 0.75f;   /* BG_DARKEN = 0.25 */

        band[i] = (t >= 34.0f && t <= 38.0f) ? 1u : 0u;
        if (band[i]) {
            float boost = 1.0f - fabsf(t - 36.0f) / 2.0f;
            if (boost < 0.0f) boost = 0.0f;
            gray_val += boost * (140.0f / 255.0f);
        }
        if (gray_val > 1.0f) gray_val = 1.0f;
        gray_small[i] = gray_val;
    }

    /* morph CLOSE (dilate→erode) → OPEN (erode→dilate) */
    unsigned char tmp[MLX_PIXELS], cleaned[MLX_PIXELS];
    morph_3x3(band,    tmp,     1);  /* dilate */
    morph_3x3(tmp,     cleaned, 0);  /* erode  (= CLOSE 完成) */
    morph_3x3(cleaned, tmp,     0);  /* erode */
    morph_3x3(tmp,     cleaned, 1);  /* dilate (= OPEN 完成) */

    /* 體輪廓：帶內像素且至少一個 4-鄰居不在帶內 (越界視為帶外) */
    for (int y = 0; y < MLX_HEIGHT; ++y) {
        for (int x = 0; x < MLX_WIDTH; ++x) {
            int idx = y * MLX_WIDTH + x;
            if (!cleaned[idx]) continue;

            int is_edge = 0;
            static const int dx4[4] = { -1, 1, 0, 0 };
            static const int dy4[4] = { 0, 0, -1, 1 };
            for (int k = 0; k < 4; ++k) {
                int ny = y + dy4[k], nx = x + dx4[k];
                if (ny < 0 || ny >= MLX_HEIGHT || nx < 0 || nx >= MLX_WIDTH) {
                    is_edge = 1; break;
                }
                if (!cleaned[ny * MLX_WIDTH + nx]) { is_edge = 1; break; }
            }
            if (is_edge) gray_small[idx] = 1.0f;
        }
    }

    /* 雙線性插值放大到 640x640，填入 3 通道 (灰階 R=G=B) */
    for (int y = 0; y < IN; ++y) {
        float src_y = (float)y * (float)MLX_HEIGHT / (float)IN;
        int y0 = (int)src_y;
        int y1 = y0 + 1;
        float fy = src_y - (float)y0;
        if (y1 >= MLX_HEIGHT) y1 = MLX_HEIGHT - 1;

        for (int x = 0; x < IN; ++x) {
            float src_x = (float)x * (float)MLX_WIDTH / (float)IN;
            int x0 = (int)src_x;
            int x1 = x0 + 1;
            float fx = src_x - (float)x0;
            if (x1 >= MLX_WIDTH) x1 = MLX_WIDTH - 1;

            /* 雙線性插值 */
            float val = gray_small[y0 * MLX_WIDTH + x0] * (1 - fy) * (1 - fx)
                      + gray_small[y0 * MLX_WIDTH + x1] * (1 - fy) * fx
                      + gray_small[y1 * MLX_WIDTH + x0] * fy * (1 - fx)
                      + gray_small[y1 * MLX_WIDTH + x1] * fy * fx;

            /* NCHW: channel 0,1,2 都填同一個值 (灰階) */
            int offset = y * IN + x;
            input_blob[0 * IN * IN + offset] = val;  /* R */
            input_blob[1 * IN * IN + offset] = val;  /* G */
            input_blob[2 * IN * IN + offset] = val;  /* B */
        }
    }

    /* 2. 建立 input tensor */
    int64_t input_shape[] = { 1, 3, IN, IN };
    OrtValue *input_tensor = NULL;
    OrtStatus *st = ort->CreateTensorWithDataAsOrtValue(
        mem_info, input_blob, 1 * 3 * IN * IN * sizeof(float),
        input_shape, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &input_tensor);
    if (st) {
        ort->ReleaseStatus(st);
        free(input_blob);
        return 0;
    }

    /* 3. 推論 */
    const char *input_names[]  = { "images" };
    const char *output_names[] = { "output0" };
    OrtValue *output_tensor = NULL;

    st = ort->Run(session, NULL,
                  input_names, (const OrtValue *const *)&input_tensor, 1,
                  output_names, 1, &output_tensor);

    ort->ReleaseValue(input_tensor);
    free(input_blob);

    if (st) {
        fprintf(stderr, "[YOLO] Run failed: %s\n", ort->GetErrorMessage(st));
        ort->ReleaseStatus(st);
        return 0;
    }

    /* 4. 解析輸出: YOLOv8 輸出 shape = [1, 5, 8400] (cx,cy,w,h,conf per anchor) */
    OrtTensorTypeAndShapeInfo *info = NULL;
    ORT_IGNORE(ort->GetTensorTypeAndShape(output_tensor, &info));

    size_t ndims = 0;
    ORT_IGNORE(ort->GetDimensionsCount(info, &ndims));

    int64_t dims[4] = {0};
    ORT_IGNORE(ort->GetDimensions(info, dims, ndims));
    ort->ReleaseTensorTypeAndShapeInfo(info);

    float *out_data = NULL;
    ORT_IGNORE(ort->GetTensorMutableData(output_tensor, (void **)&out_data));

    int detected = 0;

    if (ndims == 3 && dims[1] >= 5) {
        /* shape: [1, rows, cols] — rows=5+(num_classes), cols=8400 */
        int rows = (int)dims[1];
        int cols = (int)dims[2];
        (void)rows;

        /* 找最大信心度的 anchor */
        float best_conf = 0.0f;
        int   best_idx  = -1;

        for (int j = 0; j < cols; ++j) {
            float conf = out_data[4 * cols + j];   /* row 4 = confidence */
            if (conf > best_conf) {
                best_conf = conf;
                best_idx  = j;
            }
        }

        if (best_conf > YOLO_CONF_THRESH && best_idx >= 0) {
            float cx = out_data[0 * cols + best_idx];  /* row 0 = cx */
            /* 將 640 座標映射回 32 寬度的像素偏差 */
            *out_err_x = (int)(cx * ((float)MLX_WIDTH / (float)IN)) - (MLX_WIDTH / 2);
            detected = 1;
        }
    }

    ort->ReleaseValue(output_tensor);
    return detected;
}

void yolo_cleanup(void)
{
    if (session)  { ort->ReleaseSession(session);        session = NULL; }
    if (opts)     { ort->ReleaseSessionOptions(opts);    opts = NULL; }
    if (mem_info) { ort->ReleaseMemoryInfo(mem_info);    mem_info = NULL; }
    if (env)      { ort->ReleaseEnv(env);                env = NULL; }
    loaded = 0;
}
