#!/usr/bin/env python3
"""
AI Smart Fan — Flask Dashboard
Receives UDP packets from C engine, displays thermal heatmap + full system status.
"""
import socket
import struct
import time
import cv2
import numpy as np
from flask import Flask, Response, render_template_string

app = Flask(__name__)

UDP_IP = "127.0.0.1"
UDP_PORT = 5005
sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind((UDP_IP, UDP_PORT))
sock.settimeout(0.5)

# 封包格式 (對應 C 端 UDPPacket struct)
PACKET_FORMAT = '768f f i i i  i i i i i i i i i'
PACKET_SIZE = struct.calcsize(PACKET_FORMAT)
SCALE = 15

# 語音決策名稱對照
VOICE_NAMES = [
    "IGNORE", "POWER_ON", "POWER_OFF",
    "TRACK_ON", "TRACK_OFF",
    "OSCILLATE_ON", "OSCILLATE_OFF",
    "AVOID", "CENTER", "TURN_LEFT", "TURN_RIGHT"
]

# 最近狀態 (給 /status API)
latest_status = {}


def get_waiting_frame():
    img = np.zeros((24 * SCALE, 32 * SCALE, 3), dtype=np.uint8)
    cv2.putText(img, "WAITING FOR C ENGINE...", (20, (24 * SCALE) // 2),
                cv2.FONT_HERSHEY_SIMPLEX, 0.8, (0, 0, 255), 2)
    cv2.putText(img, "Run: ./smart_fan", (60, (24 * SCALE) // 2 + 40),
                cv2.FONT_HERSHEY_SIMPLEX, 0.6, (150, 150, 150), 1)
    ret, buf = cv2.imencode('.jpg', img, [cv2.IMWRITE_JPEG_QUALITY, 80])
    return buf.tobytes()


def generate_frames():
    global latest_status
    print(f"[Flask] Expecting packet size: {PACKET_SIZE} bytes")

    while True:
        try:
            data, _ = sock.recvfrom(65535)

            if len(data) != PACKET_SIZE:
                print(f"[Flask] Packet size mismatch: got {len(data)}, expected {PACKET_SIZE}")
                continue

            unpacked = struct.unpack(PACKET_FORMAT, data)

            # 解析各欄位
            temps         = np.array(unpacked[:768]).reshape((24, 32))
            bg_ema        = unpacked[768]
            err_x         = unpacked[769]
            hot_pixels    = unpacked[770]
            tracking_mode = unpacked[771]
            fan_power     = unpacked[772]
            fan_speed     = unpacked[773]
            fan_oscillating = unpacked[774]
            tracker_active  = unpacked[775]
            tracker_locked  = unpacked[776]
            delay_ms      = unpacked[777]
            voice_enabled = unpacked[778]
            last_ir_cmd   = unpacked[779]
            last_voice    = unpacked[780]

            # 更新狀態
            voice_name = VOICE_NAMES[last_voice] if 0 <= last_voice < len(VOICE_NAMES) else "?"
            latest_status = {
                "bg_ema": bg_ema, "err_x": err_x, "hot_pixels": hot_pixels,
                "tracking_mode": tracking_mode, "fan_power": fan_power,
                "fan_speed": fan_speed, "fan_oscillating": fan_oscillating,
                "tracker_active": tracker_active, "tracker_locked": tracker_locked,
                "delay_ms": delay_ms, "voice_enabled": voice_enabled,
                "last_ir_cmd": last_ir_cmd, "last_voice": voice_name,
            }

            # === 熱影像 ===
            vmin, vmax = bg_ema - 3.0, bg_ema + 10.0
            norm_temp = np.clip((temps - vmin) / (vmax - vmin), 0, 1)
            img_uint8 = (norm_temp * 255).astype(np.uint8)
            heatmap = cv2.applyColorMap(img_uint8, cv2.COLORMAP_JET)
            vis = cv2.resize(heatmap, (32 * SCALE, 24 * SCALE), interpolation=cv2.INTER_CUBIC)

            H, W = vis.shape[:2]
            CX = W // 2

            # 中線
            cv2.line(vis, (CX, 0), (CX, H), (255, 255, 255), 1, cv2.LINE_AA)

            # === 頂部狀態列 (黑底) ===
            HEADER = 90
            canvas = np.zeros((H + HEADER, W, 3), dtype=np.uint8)
            canvas[HEADER:, :] = vis

            # Row 1: 系統狀態
            pwr_str = "ON" if fan_power else "OFF"
            pwr_clr = (0, 255, 0) if fan_power else (0, 0, 255)
            trk_str = "ON" if tracker_active else "OFF"
            trk_clr = (0, 255, 0) if tracker_active else (150, 150, 150)
            osc_str = "ON" if fan_oscillating else "OFF"
            osc_clr = (255, 0, 255) if fan_oscillating else (150, 150, 150)
            mode_str = "Centroid" if tracking_mode == 0 else "YOLO"

            cv2.putText(canvas, f"PWR:", (5, 20), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (200, 200, 200), 1)
            cv2.putText(canvas, pwr_str, (50, 20), cv2.FONT_HERSHEY_SIMPLEX, 0.5, pwr_clr, 2)
            cv2.putText(canvas, f"TRK:", (100, 20), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (200, 200, 200), 1)
            cv2.putText(canvas, trk_str, (145, 20), cv2.FONT_HERSHEY_SIMPLEX, 0.5, trk_clr, 2)
            cv2.putText(canvas, f"OSC:", (200, 20), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (200, 200, 200), 1)
            cv2.putText(canvas, osc_str, (245, 20), cv2.FONT_HERSHEY_SIMPLEX, 0.5, osc_clr, 2)
            cv2.putText(canvas, f"SPD:{fan_speed}", (310, 20), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 255), 1)
            cv2.putText(canvas, f"Mode:{mode_str}", (400, 20), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (255, 200, 0), 1)

            # Row 2: 感測數據
            cv2.putText(canvas, f"BG:{bg_ema:.1f}C", (5, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (200, 200, 200), 1)
            cv2.putText(canvas, f"Hot:{hot_pixels}px", (130, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (200, 200, 200), 1)

            err_clr = (0, 255, 0) if abs(err_x) <= 3 else (0, 255, 255) if abs(err_x) <= 8 else (0, 0, 255)
            cv2.putText(canvas, f"Err_X:{err_x}px", (260, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, err_clr, 2)
            cv2.putText(canvas, f"Delay:{delay_ms}ms", (400, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 200, 255), 1)

            # Row 3: 最近指令 + 語音狀態
            if last_ir_cmd != 0:
                cv2.putText(canvas, f"IR:0x{last_ir_cmd:08x}", (5, 70), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (255, 150, 50), 1)
            else:
                cv2.putText(canvas, f"IR:--", (5, 70), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (100, 100, 100), 1)
            cv2.putText(canvas, f"Voice:{voice_name}", (200, 70), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (150, 255, 150), 1)
            mic_str = "MIC:ON" if voice_enabled else "MIC:MUTE"
            mic_clr = (0, 255, 0) if voice_enabled else (0, 0, 255)
            cv2.putText(canvas, mic_str, (420, 70), cv2.FONT_HERSHEY_SIMPLEX, 0.5, mic_clr, 2)

            # Row 4: 追蹤狀態指示 (大字) — 使用 tracker_locked
            if tracker_active and tracker_locked:
                cv2.putText(canvas, "TARGET LOCKED", (5, HEADER + 25),
                            cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 0), 2)
            elif tracker_active and hot_pixels >= 40:
                cv2.putText(canvas, "TRACKING...", (5, HEADER + 25),
                            cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 255), 2)
            elif tracker_active:
                cv2.putText(canvas, "SEARCHING...", (5, HEADER + 25),
                            cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 0, 255), 2)

            # 目標指示線
            if hot_pixels >= 40:
                target_x = CX + (err_x * SCALE)
                target_x = max(0, min(W - 1, target_x))
                ty = HEADER + H // 2
                cv2.circle(canvas, (target_x, ty), 8, (0, 255, 0), -1)
                cv2.line(canvas, (CX, ty), (target_x, ty), (0, 255, 255), 2)

            ret, buffer = cv2.imencode('.jpg', canvas, [cv2.IMWRITE_JPEG_QUALITY, 85])
            yield (b'--frame\r\n'
                   b'Content-Type: image/jpeg\r\n\r\n' + buffer.tobytes() + b'\r\n')

        except socket.timeout:
            frame_bytes = get_waiting_frame()
            yield (b'--frame\r\n'
                   b'Content-Type: image/jpeg\r\n\r\n' + frame_bytes + b'\r\n')


@app.route('/video_feed')
def video_feed():
    return Response(generate_frames(), mimetype='multipart/x-mixed-replace; boundary=frame')


@app.route('/')
def index():
    return render_template_string('''
    <html>
    <head>
      <title>AI Smart Fan Dashboard</title>
      <meta http-equiv="refresh" content="0; url=/dashboard">
      <style>
        body { background: #111; color: white; font-family: monospace; margin: 0; }
      </style>
    </head>
    <body></body>
    </html>
    ''')


@app.route('/dashboard')
def dashboard():
    return render_template_string('''
    <html>
    <head>
      <title>AI Smart Fan Dashboard</title>
      <style>
        * { box-sizing: border-box; margin: 0; padding: 0; }
        body { background: #0a0a0a; color: #e0e0e0; font-family: 'Courier New', monospace; }
        .container { max-width: 900px; margin: 0 auto; padding: 10px; }
        h1 { text-align: center; color: #00ccff; font-size: 1.3em; padding: 10px 0; }
        .video-box { text-align: center; margin-bottom: 10px; }
        .video-box img { border: 2px solid #333; border-radius: 6px; max-width: 100%; }
        .status-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 8px; }
        .status-card { background: #1a1a1a; border: 1px solid #333; border-radius: 6px; padding: 10px; }
        .status-card h3 { color: #00ccff; font-size: 0.85em; margin-bottom: 6px; }
        .status-card .row { display: flex; justify-content: space-between; padding: 2px 0; font-size: 0.8em; }
        .status-card .val { color: #0f0; font-weight: bold; }
        .val.off { color: #f44; }
        .val.warn { color: #ff0; }
        #status-data .row .val { transition: color 0.3s; }
        .legend { text-align: center; margin-top: 8px; font-size: 0.7em; color: #666; }
      </style>
    </head>
    <body>
      <div class="container">
        <h1>AI Smart Fan - C Engine Dashboard</h1>
        <div class="video-box">
          <img src="/video_feed" alt="Thermal View">
        </div>
        <div class="status-grid" id="status-data">
          <div class="status-card">
            <h3>Fan State</h3>
            <div class="row"><span>Power</span><span class="val" id="s-pwr">--</span></div>
            <div class="row"><span>Speed</span><span class="val" id="s-spd">--</span></div>
            <div class="row"><span>Oscillating</span><span class="val" id="s-osc">--</span></div>
          </div>
          <div class="status-card">
            <h3>Tracking</h3>
            <div class="row"><span>Active</span><span class="val" id="s-trk">--</span></div>
            <div class="row"><span>Locked</span><span class="val" id="s-lock">--</span></div>
            <div class="row"><span>Mode</span><span class="val" id="s-mode">--</span></div>
            <div class="row"><span>Err_X</span><span class="val" id="s-err">--</span></div>
          </div>
          <div class="status-card">
            <h3>Sensor</h3>
            <div class="row"><span>BG Temp</span><span class="val" id="s-bg">--</span></div>
            <div class="row"><span>Hot Pixels</span><span class="val" id="s-hot">--</span></div>
            <div class="row"><span>Delay Offset</span><span class="val" id="s-delay">--</span></div>
          </div>
          <div class="status-card">
            <h3>Last Command</h3>
            <div class="row"><span>IR Code</span><span class="val" id="s-ir">--</span></div>
            <div class="row"><span>Voice</span><span class="val" id="s-voice">--</span></div>
            <div class="row"><span>Mic</span><span class="val" id="s-mic">--</span></div>
          </div>
        </div>
        <p class="legend">UDP {{ port }} | Packet {{ pkt_size }} bytes | Auto-refresh 500ms</p>
      </div>

      <script>
        function fetchStatus() {
          fetch('/api/status')
            .then(r => r.json())
            .then(d => {
              setText('s-pwr', d.fan_power ? 'ON' : 'OFF', d.fan_power);
              setText('s-spd', d.fan_speed, true);
              setText('s-osc', d.fan_oscillating ? 'ON' : 'OFF', d.fan_oscillating);
              setText('s-trk', d.tracker_active ? 'ON' : 'OFF', d.tracker_active);
              setText('s-lock', d.tracker_locked ? 'LOCKED' : '--', d.tracker_locked);
              setText('s-mode', d.tracking_mode === 0 ? 'Centroid' : 'YOLO', true);
              var err = d.err_x;
              var errOk = Math.abs(err) <= 3;
              document.getElementById('s-err').textContent = err + ' px';
              document.getElementById('s-err').className = 'val' + (errOk ? '' : Math.abs(err) > 8 ? ' off' : ' warn');
              setText('s-bg', d.bg_ema.toFixed(1) + ' C', true);
              setText('s-hot', d.hot_pixels + ' px', d.hot_pixels >= 40);
              setText('s-delay', d.delay_ms + ' ms', true);
              document.getElementById('s-ir').textContent = d.last_ir_cmd !== 0 ? '0x' + d.last_ir_cmd.toString(16) : '--';
              setText('s-voice', d.last_voice, d.last_voice !== 'IGNORE');
              setText('s-mic', d.voice_enabled ? 'ON' : 'MUTE', d.voice_enabled);
            })
            .catch(() => {});
        }
        function setText(id, text, isOn) {
          var el = document.getElementById(id);
          el.textContent = text;
          el.className = 'val' + (isOn ? '' : ' off');
        }
        setInterval(fetchStatus, 500);
        fetchStatus();
      </script>
    </body>
    </html>
    ''', port=UDP_PORT, pkt_size=PACKET_SIZE)


@app.route('/api/status')
def api_status():
    import json
    return json.dumps(latest_status), 200, {'Content-Type': 'application/json'}


if __name__ == '__main__':
    print(f"[Flask] Dashboard starting on http://0.0.0.0:5000")
    print(f"[Flask] Expected packet: {PACKET_SIZE} bytes")
    app.run(host='0.0.0.0', port=5000, threaded=True)
