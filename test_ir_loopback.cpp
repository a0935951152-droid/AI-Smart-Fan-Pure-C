#include <iostream>
#include <chrono>
#include <thread>
#include <vector>
#include <gpiod.hpp>
#include "fan_state_machine.hpp"

const std::string CHIP_NAME = "gpiochip4";
const int TX_PIN = 18;
const int RX_PIN = 23;

struct IRCommand {
    std::string name;
    uint32_t code;
};

// 完整測試序列：包含開關、擺頭、風量、模式、燈光與定時
std::vector<IRCommand> test_sequence = {
    {"POWER (開關)", 0x10e7e01f},
    {"OSCILLATE (擺頭)", 0x10e738c7},
    {"SPEED_UP (風量加)", 0x10e7b847},
    {"MODE (模式)", 0x10e7f807},
    {"LIGHT (燈光)", 0x10e7ff00},
    {"TIMER_UP (定時加)", 0x10e7c837}
};

class IRSender {
private:
    gpiod::line tx_line;

    void pulse_38khz(int duration_us) {
        auto start = std::chrono::high_resolution_clock::now();
        auto end = start + std::chrono::microseconds(duration_us);
        while (std::chrono::high_resolution_clock::now() < end) {
            tx_line.set_value(1);
            auto t_high = std::chrono::high_resolution_clock::now() + std::chrono::microseconds(13);
            while (std::chrono::high_resolution_clock::now() < t_high);
            tx_line.set_value(0);
            auto t_low = std::chrono::high_resolution_clock::now() + std::chrono::microseconds(13);
            while (std::chrono::high_resolution_clock::now() < t_low);
        }
    }

    void space(int duration_us) {
        tx_line.set_value(0);
        auto start = std::chrono::high_resolution_clock::now();
        auto end = start + std::chrono::microseconds(duration_us);
        while (std::chrono::high_resolution_clock::now() < end);
    }

public:
    IRSender(gpiod::chip& chip) {
        tx_line = chip.get_line(TX_PIN);
        gpiod::line_request config;
        config.request_type = gpiod::line_request::DIRECTION_OUTPUT;
        config.consumer = "IR_TX";
        tx_line.request(config, 0);
    }

    void send_nec(uint32_t hex_code) {
        pulse_38khz(9000);
        space(4500);
        for (int i = 31; i >= 0; --i) {
            int bit = (hex_code >> i) & 1;
            pulse_38khz(560);
            if (bit == 1) space(1690);
            else space(560);
        }
        pulse_38khz(560);
        tx_line.set_value(0);
    }
};

void ir_receiver_task() {
    try {
        gpiod::chip chip(CHIP_NAME);
        auto rx_line = chip.get_line(RX_PIN);
        gpiod::line_request config;
        config.request_type = gpiod::line_request::EVENT_FALLING_EDGE;
        config.consumer = "IR_RX";
        rx_line.request(config);

        std::cout << "[RX] 接收器與狀態機啟動，等待訊號中..." << std::endl;

        // 宣告狀態機物件
        FanStateMachine fan_state; 

        uint64_t last_time = 0;
        int bit_count = -1;
        uint32_t decoded_data = 0;

        while (true) {
            if (rx_line.event_wait(std::chrono::milliseconds(1000))) {
                auto event = rx_line.event_read();
                uint64_t now = event.timestamp.count(); 
                if (last_time != 0) {
                    uint64_t delta_us = (now - last_time) / 1000;
                    if (delta_us > 13000 && delta_us < 14500) {
                        bit_count = 0;
                        decoded_data = 0;
                    } 
                    else if (bit_count >= 0 && bit_count < 32) {
                        if (delta_us > 1800 && delta_us < 2800) {
                            decoded_data = (decoded_data << 1) | 1;
                            bit_count++;
                        } 
                        else if (delta_us > 700 && delta_us < 1500) {
                            decoded_data = (decoded_data << 1) | 0;
                            bit_count++;
                        } else {
                            bit_count = -1; 
                        }
                        
                        // 收滿 32 bits，交給狀態機處理！
                        if (bit_count == 32) {
                            std::cout << "\n[RX] 🎉 成功解析: 0x" << std::hex << decoded_data << std::dec << std::endl;
                            fan_state.process_command(decoded_data); // <--- 餵給狀態機
                            bit_count = -1; 
                        }
                    }
                }
                last_time = now;
            }
        }
    } catch (const std::exception& e) {
        std::cerr << "[RX] 錯誤: " << e.what() << std::endl;
    }
}

int main() {
    std::cout << "=== 雙腦風扇完整 IR 測試 (C++ v1) ===" << std::endl;
    std::thread rx_thread(ir_receiver_task);
    std::this_thread::sleep_for(std::chrono::seconds(1));

    try {
        gpiod::chip chip(CHIP_NAME);
        IRSender sender(chip);

        for (const auto& cmd : test_sequence) {
            std::cout << "-----------------------------------" << std::endl;
            std::cout << "[TX] 發射 [" << cmd.name << "]: 0x" << std::hex << cmd.code << std::dec << std::endl;
            sender.send_nec(cmd.code);
            std::this_thread::sleep_for(std::chrono::milliseconds(3000));
        }
    } catch (const std::exception& e) {
        std::cerr << "[TX] 錯誤: " << e.what() << std::endl;
    }

    std::this_thread::sleep_for(std::chrono::seconds(1));
    rx_thread.detach();
    std::cout << "測試流程完成。" << std::endl;
    return 0;
}