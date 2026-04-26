#include <iostream>
#include <vector>
#include <chrono>
#include <thread>
#include <algorithm>
#include <numeric>
#include <cmath>
#include <cstring>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

// 🌟 引入 OpenCV DNN 模組
#include <opencv2/opencv.hpp>
#include <opencv2/dnn.hpp>

extern "C" {
    #include "MLX90640_API.h"
}

const int MLX_I2C_ADDR = 0x33;
const int WIDTH = 32;
const int HEIGHT = 24;
const float EMA_ALPHA = 0.03f;
const float TEMP_THRESH = 4.5f;
const int MIN_PIXELS = 40;
const float YOLO_CONF_THRESH = 0.50f; // YOLO 信心度門檻

// 封包更新：加入 mode 旗標 (3088 bytes)
struct __attribute__((packed)) UDPPacket {
    float temps[768];  
    float bg_ema;      
    int err_x;         
    int hot_pixels;    
    int tracking_mode; // 0 = 熱源質心, 1 = YOLO
};

int main() {
    std::cout << "=== MLX90640 雙腦視覺引擎 (Centroid + YOLO ONNX) ===" << std::endl;

    // 1. 初始化 UDP
    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in servaddr;
    memset(&servaddr, 0, sizeof(servaddr));
    servaddr.sin_family = AF_INET;
    servaddr.sin_port = htons(5005);
    servaddr.sin_addr.s_addr = inet_addr("127.0.0.1");

    // 2. 🌟 載入 YOLO 模型
    cv::dnn::Net yolo_net;
    try {
        // 請確保路徑正確，或將 best.onnx 複製到 AI-Smart-Fan 資料夾中
        yolo_net = cv::dnn::readNetFromONNX("/home/test/Fan_0415/model/best.onnx");
        yolo_net.setPreferableBackend(cv::dnn::DNN_BACKEND_OPENCV);
        yolo_net.setPreferableTarget(cv::dnn::DNN_TARGET_CPU);
        std::cout << "🎯 YOLO 模型 (best.onnx) 載入成功！" << std::endl;
    } catch (const std::exception& e) {
        std::cerr << "❌ YOLO 模型載入失敗，請檢查路徑: " << e.what() << std::endl;
        return -1;
    }

    // 3. 初始化 MLX90640
    uint16_t eeMLX90640[832];
    float mlx90640To[768];
    uint16_t frame[834];
    
    MLX90640_SetRefreshRate(MLX_I2C_ADDR, 0x05); 
    MLX90640_SetChessMode(MLX_I2C_ADDR);
    MLX90640_DumpEE(MLX_I2C_ADDR, eeMLX90640);
    paramsMLX90640 mlx90640;
    MLX90640_ExtractParameters(eeMLX90640, &mlx90640);

    float bg_ema = -1.0f;
    UDPPacket pkt;
    int frame_count = 0;

    std::cout << "🚀 雙層容錯引擎啟動中..." << std::endl;

    while (true) {
        auto start_time = std::chrono::high_resolution_clock::now();

        int read_status = -1;
        for (int v = 0; v < 2; ++v) {
            read_status = MLX90640_GetFrameData(MLX_I2C_ADDR, frame);
            if (read_status < 0) continue;
            float eTa = MLX90640_GetTa(frame, &mlx90640);
            MLX90640_CalculateTo(frame, &mlx90640, 0.95, eTa, mlx90640To);
        }

        if (read_status < 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            continue;
        }

        std::vector<float> sorted_temps(mlx90640To, mlx90640To + 768);
        std::sort(sorted_temps.begin(), sorted_temps.end());
        float median_temp = sorted_temps[384];
        if (bg_ema < 0) bg_ema = median_temp;
        else bg_ema = (1.0f - EMA_ALPHA) * bg_ema + EMA_ALPHA * median_temp;

        float threshold = bg_ema + TEMP_THRESH;
        float sum_x = 0;
        int hot_pixels = 0;

        for (int y = 0; y < HEIGHT; ++y) {
            for (int x = 0; x < WIDTH; ++x) {
                float t = mlx90640To[y * WIDTH + (WIDTH - 1 - x)]; 
                pkt.temps[y * WIDTH + x] = t;
                if (t >= threshold) {
                    sum_x += x;
                    hot_pixels++;
                }
            }
        }

        int err_x = 0;
        int mode = 0; // 0 = 質心, 1 = YOLO

        // =========================================
        // 🌟 雙層容錯架構
        // =========================================
        if (hot_pixels >= MIN_PIXELS) {
            // 第一層：熱源質心算法 (95% 場景)
            err_x = (int)(sum_x / hot_pixels) - (WIDTH / 2);
            mode = 0;
        } else {
            // 第二層：YOLO DNN 回退 (5% 場景)
            mode = 1;
            
            try {
                // 1. 🌟 重現 Python 裡的 temp_to_gray 演算法 (高對比強化)
                cv::Mat img8U(HEIGHT, WIDTH, CV_8UC1);
                float lo = bg_ema - 6.0f;
                float hi = bg_ema + 18.0f;
                
                for (int i = 0; i < HEIGHT * WIDTH; ++i) {
                    float t = pkt.temps[i];
                    // 基礎灰階對應
                    float norm = std::max(0.0f, std::min(1.0f, (t - lo) / (hi - lo)));
                    int pixel = (int)(norm * 255.0f);
                    
                    // 針對 34~38 度 (HUMAN_LO ~ HUMAN_HI) 進行增強 (對應你的 boost 邏輯)
                    if (t >= 34.0f && t <= 38.0f) {
                        float boost = std::max(0.0f, std::min(1.0f, 1.0f - std::abs(t - 36.0f) / 2.0f));
                        pixel += (int)(boost * 140.0f);
                    }
                    img8U.data[i] = (uchar)std::min(255, pixel);
                }

                // 將 32x24 放大到 384x288 (對應你 Python 裡的 SCALE=12)
                cv::Mat resized, imgBGR;
                cv::resize(img8U, resized, cv::Size(384, 288), 0, 0, cv::INTER_CUBIC);
                cv::cvtColor(resized, imgBGR, cv::COLOR_GRAY2BGR);

                // 2. 🌟 關鍵修正：強迫使用 640x640 餵給 ONNX 模型
                cv::Mat blob = cv::dnn::blobFromImage(imgBGR, 1.0/255.0, cv::Size(640, 640), cv::Scalar(0,0,0), true, false);
                yolo_net.setInput(blob);
                
                // 3. 執行推論
                std::vector<cv::Mat> outs;
                yolo_net.forward(outs, yolo_net.getUnconnectedOutLayersNames());
                
                // 4. 解析 8400 個錨點的結果
                if (!outs.empty() && outs[0].dims >= 2) {
                    cv::Mat out = outs[0];
                    int rows = (out.dims == 3) ? out.size[1] : out.size[0];
                    int cols = (out.dims == 3) ? out.size[2] : out.size[1]; 
                    
                    if (rows >= 5 && cols > 0) {
                        cv::Mat out_flat(rows, cols, CV_32F, out.data);
                        cv::Mat conf_row = out_flat.row(4); // 第 4 列為信心度
                        
                        double minVal, maxVal;
                        cv::Point minLoc, maxLoc;
                        cv::minMaxLoc(conf_row, &minVal, &maxVal, &minLoc, &maxLoc);

                        // 找到最大信心度的目標
                        if (maxVal > YOLO_CONF_THRESH) {
                            float cx = out_flat.at<float>(0, maxLoc.x); 
                            // 🌟 將 YOLO 的 640 寬度映射回我們的 32 寬度，並換算為偏差值
                            err_x = (int)(cx * (32.0f / 640.0f)) - 16;
                        }
                    }
                }
            } catch (const cv::Exception& e) {
                // 安全防護網，避免整個 C++ 引擎當機
                std::cerr << "\n[YOLO 警告] 推理失敗: " << e.what() << std::endl;
                err_x = 0; 
            }
        }

        pkt.bg_ema = bg_ema;
        pkt.err_x = err_x;
        pkt.hot_pixels = hot_pixels;
        pkt.tracking_mode = mode;
        
        sendto(sockfd, &pkt, sizeof(pkt), 0, (const struct sockaddr *)&servaddr, sizeof(servaddr));

        auto end_time = std::chrono::high_resolution_clock::now();
        auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(end_time - start_time);
        if (duration.count() < 62) std::this_thread::sleep_for(std::chrono::milliseconds(62 - duration.count()));
    }
    return 0;
}