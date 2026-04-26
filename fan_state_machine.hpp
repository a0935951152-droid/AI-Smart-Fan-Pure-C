#ifndef FAN_STATE_MACHINE_HPP
#define FAN_STATE_MACHINE_HPP

#include <iostream>
#include <algorithm>
#include <string>

class FanStateMachine {
private:
    bool power_on;
    bool oscillating;
    int speed;
    int mode;       // 0: 一般風, 1: 自然風, 2: 睡眠風
    int timer_h;    // 0: 不定時, 1-8: 定時小時

    const int MAX_SPEED = 3;
    const int MIN_SPEED = 1;
    const int MAX_TIMER = 8;

public:
    FanStateMachine() : power_on(false), oscillating(false), speed(1), mode(0), timer_h(0) {}

    void process_command(uint32_t hex_code) {
        if (hex_code == 0x10e7e01f) { 
            power_on = !power_on;
            std::cout << "\n🔌 [狀態機] 電源切換: " << (power_on ? "開啟" : "關閉") << std::endl;
            if (!power_on) return; 
        }

        if (!power_on) {
            std::cout << "⚠️ [狀態機] 風扇未開機，忽略指令。" << std::endl;
            return;
        }

        switch (hex_code) {
            case 0x10e738c7: oscillating = !oscillating; break;
            case 0x10e7f807: mode = (mode + 1) % 3; break;
            case 0x10e7b847: speed = std::min(speed + 1, MAX_SPEED); break;
            case 0x10e77887: speed = std::max(speed - 1, MIN_SPEED); break;
            case 0x10e7c837: timer_h = std::min(timer_h + 1, MAX_TIMER); break;
            case 0x10e76897: timer_h = std::max(timer_h - 1, 0); break;
            case 0x10e7ff00: std::cout << "💡 [狀態機] 觸發燈光/靜音" << std::endl; break;
        }

        print_current_status();
    }

    void print_current_status() const {
        if (!power_on) return;

        std::string mode_str = (mode == 0) ? "一般風" : ((mode == 1) ? "自然風" : "睡眠風");
        std::string timer_str = (timer_h == 0) ? "無" : std::to_string(timer_h) + " 小時";

        std::cout << "===============================" << std::endl;
        std::cout << "🌀 風扇當前狀態儀表板" << std::endl;
        std::cout << "===============================" << std::endl;
        std::cout << "  電源: " << (power_on ? "ON 🟢" : "OFF 🔴") << std::endl;
        std::cout << "  風量: 檔位 " << speed << std::endl;
        std::cout << "  模式: " << mode_str << std::endl;
        std::cout << "  擺頭: " << (oscillating ? "ON ↔️" : "OFF ⏸️") << std::endl;
        std::cout << "  定時: " << timer_str << std::endl;
        std::cout << "===============================\n" << std::endl;
    }
};

#endif // FAN_STATE_MACHINE_HPP