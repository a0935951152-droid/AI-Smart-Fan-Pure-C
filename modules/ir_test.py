#!/usr/bin/env python3
"""
IR 接收測試工具 — 用 libgpiod (ctypes) 解碼 NEC 紅外線
跟 C 程式 ir_nec.c 用完全相同的底層，不需要 RPi.GPIO 或 pigpio。

用法：
  python3 modules/ir_test.py
  python3 modules/ir_test.py --pin 17   # 指定其他腳位
  python3 modules/ir_test.py --chip gpiochip0

按 Ctrl+C 結束
"""
import ctypes
import ctypes.util
import time
import sys
import signal

# ===== 預設參數 =====
GPIO_CHIP = "gpiochip4"
IR_PIN = 11

# ===== 已知碼對照表 =====
KNOWN_CODES = {
    0xff629d:   "追蹤 開/關",
    0xffa25d:   "語音 開啟",
    0xffe21d:   "語音 靜音",
    0x10e7e01f: "風扇 電源",
    0x10e738c7: "風扇 擺頭",
    0x10e7f807: "風扇 模式",
    0x10e7b847: "風扇 風速+",
    0x10e77887: "風扇 風速-",
    0x10e7c837: "風扇 定時+",
    0x10e76897: "風扇 定時-",
    0x10e7ff00: "風扇 燈光",
}

# ===== libgpiod ctypes bindings =====
lib = ctypes.CDLL("libgpiod.so.2")


class gpiod_line_event(ctypes.Structure):
    """struct gpiod_line_event { struct timespec ts; int event_type; }"""
    class timespec(ctypes.Structure):
        _fields_ = [("tv_sec", ctypes.c_long), ("tv_nsec", ctypes.c_long)]
    _fields_ = [("ts", timespec), ("event_type", ctypes.c_int)]


# Function signatures
lib.gpiod_chip_open_by_name.restype = ctypes.c_void_p
lib.gpiod_chip_open_by_name.argtypes = [ctypes.c_char_p]

lib.gpiod_chip_get_line.restype = ctypes.c_void_p
lib.gpiod_chip_get_line.argtypes = [ctypes.c_void_p, ctypes.c_uint]

lib.gpiod_line_request_falling_edge_events.restype = ctypes.c_int
lib.gpiod_line_request_falling_edge_events.argtypes = [ctypes.c_void_p, ctypes.c_char_p]

lib.gpiod_line_event_wait.restype = ctypes.c_int
lib.gpiod_line_event_wait.argtypes = [ctypes.c_void_p, ctypes.POINTER(gpiod_line_event.timespec)]

lib.gpiod_line_event_read.restype = ctypes.c_int
lib.gpiod_line_event_read.argtypes = [ctypes.c_void_p, ctypes.POINTER(gpiod_line_event)]

lib.gpiod_line_release.argtypes = [ctypes.c_void_p]
lib.gpiod_chip_close.argtypes = [ctypes.c_void_p]


def nec_decode_loop(chip_name, pin, on_code, debug=False):
    """
    跟 ir_nec.c rx_thread_func 完全相同的邏輯：
    監聽 falling edge，用連續兩次 falling edge 間的時間差判斷 NEC bit。
    debug=True 時印出每一個 edge 的原始時序。
    """
    chip = lib.gpiod_chip_open_by_name(chip_name.encode())
    if not chip:
        print(f"ERROR: 無法開啟 {chip_name}")
        sys.exit(1)

    line = lib.gpiod_chip_get_line(chip, pin)
    if not line:
        print(f"ERROR: 無法取得 GPIO {pin}")
        lib.gpiod_chip_close(chip)
        sys.exit(1)

    # 嘗試 both edges 來 debug，falling edge 來解碼
    if debug:
        lib.gpiod_line_request_both_edges_events.restype = ctypes.c_int
        lib.gpiod_line_request_both_edges_events.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
        ret = lib.gpiod_line_request_both_edges_events(line, b"ir_test")
    else:
        ret = lib.gpiod_line_request_falling_edge_events(line, b"ir_test")

    if ret < 0:
        print(f"ERROR: 無法監聽 GPIO {pin} 事件 (是否有其他程式佔用?)")
        lib.gpiod_chip_close(chip)
        sys.exit(1)

    last_ns = 0
    bit_count = -1
    decoded = 0
    timeout = gpiod_line_event.timespec(tv_sec=2, tv_nsec=0)
    event = gpiod_line_event()

    # debug: 收集一次按鍵的所有 edge timing
    debug_edges = []
    debug_idle_count = 0

    try:
        while True:
            ret = lib.gpiod_line_event_wait(line, ctypes.byref(timeout))
            if ret <= 0:
                # timeout — 如果 debug 模式且有收集到 edge，印出來
                if debug and debug_edges:
                    print(f"\n  --- 收到 {len(debug_edges)} 個 edges ---")
                    for i, (dt, etype) in enumerate(debug_edges):
                        label = "FALL" if etype == 2 else "RISE"
                        print(f"    [{i:2d}] {label}  delta={dt:8.0f} us")
                    debug_edges.clear()
                    print()
                elif debug:
                    debug_idle_count += 1
                    if debug_idle_count % 3 == 0:
                        print("  (等待中... 按遙控器試試)")
                continue

            if lib.gpiod_line_event_read(line, ctypes.byref(event)) != 0:
                continue

            now_ns = event.ts.tv_sec * 1_000_000_000 + event.ts.tv_nsec

            if last_ns != 0:
                delta_us = (now_ns - last_ns) / 1000

                if debug:
                    if delta_us > 50000:
                        # 長間隔 = 新按鍵，先印之前的
                        if debug_edges:
                            print(f"\n  --- 收到 {len(debug_edges)} 個 edges ---")
                            for i, (dt, etype) in enumerate(debug_edges):
                                label = "FALL" if etype == 2 else "RISE"
                                print(f"    [{i:2d}] {label}  delta={dt:8.0f} us")
                            debug_edges.clear()
                            print()
                    debug_edges.append((delta_us, event.event_type))

                # NEC 解碼 (只看 falling edge: event_type==2, 或非 debug 模式)
                if not debug or event.event_type == 2:
                    if 12000 < delta_us < 16000:
                        bit_count = 0
                        decoded = 0
                    elif 0 <= bit_count < 32:
                        if 1600 < delta_us < 3000:
                            decoded = (decoded << 1) | 1
                            bit_count += 1
                        elif 500 < delta_us < 1600:
                            decoded = (decoded << 1) | 0
                            bit_count += 1
                        else:
                            bit_count = -1

                        if bit_count == 32:
                            on_code(decoded)
                            bit_count = -1

            last_ns = now_ns

    finally:
        lib.gpiod_line_release(line)
        lib.gpiod_chip_close(chip)


def main():
    pin = IR_PIN
    chip = GPIO_CHIP
    debug = False

    args = sys.argv[1:]
    if "--pin" in args:
        pin = int(args[args.index("--pin") + 1])
    if "--chip" in args:
        chip = args[args.index("--chip") + 1]
    if "--debug" in args or "-d" in args:
        debug = True

    count = 0

    def on_code(code):
        nonlocal count
        count += 1
        code24 = code & 0x00FFFFFF
        name = KNOWN_CODES.get(code, KNOWN_CODES.get(code24, ""))
        print(f"  {count:4d}  0x{code:08x}  0x{code24:06x}    {name}")

    print("=" * 55)
    print(f"  IR 接收測試 | {chip} GPIO {pin} | libgpiod")
    if debug:
        print("  DEBUG 模式：顯示原始 edge 時序")
    print("  對著接收器按遙控器，會顯示收到的 NEC 碼")
    print("  Ctrl+C 結束")
    print("=" * 55)
    print()
    if not debug:
        print(f"  {'#':>4}  {'HEX CODE':>12}  {'24-bit':>10}  {'名稱'}")
        print(f"  {'─'*4}  {'─'*12}  {'─'*10}  {'─'*16}")

    def sigint_handler(sig, frame):
        print(f"\n\n  共收到 {count} 筆有效碼")
        sys.exit(0)

    signal.signal(signal.SIGINT, sigint_handler)

    nec_decode_loop(chip, pin, on_code, debug=debug)


if __name__ == "__main__":
    main()
