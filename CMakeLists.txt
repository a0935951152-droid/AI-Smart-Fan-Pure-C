cmake_minimum_required(VERSION 3.10)
project(SmartFan C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)
find_package(OpenCV REQUIRED)

# MLX90640 library
set(MLX_LIB_DIR "/home/test/mlx90640-library")
include_directories("${MLX_LIB_DIR}/headers")
include_directories("${CMAKE_SOURCE_DIR}")

set(MLX_SOURCES "${MLX_LIB_DIR}/functions/MLX90640_API.c")

# ONNX Runtime
set(ORT_LIB_DIR "${CMAKE_SOURCE_DIR}/ort_lib")
link_directories("${ORT_LIB_DIR}")

# Vosk C API
set(VOSK_LIB_DIR "${CMAKE_SOURCE_DIR}/vosk_lib")
link_directories("${VOSK_LIB_DIR}")

# RPATH: 讓執行檔找到 ort_lib/ 和 vosk_lib/ 裡的 .so
set(CMAKE_INSTALL_RPATH "${ORT_LIB_DIR};${VOSK_LIB_DIR}")
set(CMAKE_BUILD_RPATH "${ORT_LIB_DIR};${VOSK_LIB_DIR}")
set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)

# ===== 主程式：smart_fan (純 C) =====
add_executable(smart_fan
    main.c
    ir_nec.c
    fan_state.c
    mlx_sensor.c
    tracker.c
    udp_sender.c
    i2c_driver.c
    voice_brain.c
    yolo_bridge.c
    ${MLX_SOURCES}
)
target_link_libraries(smart_fan
    gpiod
    onnxruntime
    vosk
    Threads::Threads
    m
)

# ===== 保留舊測試 (可選) =====
add_executable(test_ir_loopback test_ir_loopback.cpp)
target_link_libraries(test_ir_loopback gpiodcxx Threads::Threads)

add_executable(test_mlx_tracking test_mlx_tracking.cpp linux_i2c_driver.cpp ${MLX_SOURCES})
target_link_libraries(test_mlx_tracking Threads::Threads ${OpenCV_LIBS})
