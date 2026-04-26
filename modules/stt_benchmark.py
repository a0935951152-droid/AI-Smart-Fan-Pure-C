"""STT 模型對比測試：繁中準確度 + 延遲。

隨機抽題庫中的繁中指令 → 錄音 → 同時給 tiny / zh_tw_small 轉寫 →
記錄每輪 CER、是否含預期詞、意圖關鍵字是否命中、耗時。

用法（從專案根目錄）：
    python -m modules.stt_benchmark
    # 或
    python modules/stt_benchmark.py

Ctrl-C 結束時會印出並寫入 summary。
"""
import os
import sys
import time
import wave
import random
import shutil
from datetime import datetime

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

from faster_whisper import WhisperModel
from modules.microphone_ctrl import MicrophoneController


def load_wav_mono16k(path: str) -> np.ndarray:
    """讀 16-bit PCM mono 16kHz WAV → float32 ndarray，避免依賴 PyAV。"""
    with wave.open(path, "rb") as f:
        sr = f.getframerate()
        nch = f.getnchannels()
        sw = f.getsampwidth()
        frames = f.readframes(f.getnframes())
    if sr != 16000 or nch != 1 or sw != 2:
        raise ValueError(
            f"要求 16kHz mono 16-bit PCM，但拿到 sr={sr} ch={nch} sw={sw*8}bit"
        )
    return np.frombuffer(frames, dtype=np.int16).astype(np.float32) / 32768.0

MODELS = {
    "tiny":        "tiny",
    "zh_tw_small": "/home/test/Fan_0415/model/whisper-small-zh_tw-ct2",
}

# 題庫：直接對齊 voice_brain.c 的意圖分類（改繁體）
INTENT_PHRASES = {
    "POWER_OFF":    ["關閉風扇", "關掉風扇", "幫我關機"],
    "POWER_ON":     ["打開風扇", "啟動風扇", "開風扇"],
    "TRACK_ON":     ["追蹤我", "跟著我", "吹我"],
    "TRACK_OFF":    ["停止追蹤", "關閉追蹤", "取消追蹤"],
    "OSCILLATE_ON": ["開始擺頭", "擺頭", "旋轉"],
    "CENTER":       ["回到中央", "回正", "轉到中間"],
    "AVOID":        ["避開我", "去旁邊"],
    "TURN_LEFT":    ["往左轉", "左邊"],
    "TURN_RIGHT":   ["往右轉", "右邊"],
}

# 對齊 voice_brain.c classify_intent 的關鍵字；任一命中就算意圖通過
INTENT_KEYWORDS = {
    "POWER_OFF":    ["關閉", "關掉", "關機", "停"],
    "POWER_ON":     ["打開", "啟動", "開風", "開啟"],
    "TRACK_ON":     ["追蹤", "跟著", "吹我"],
    "TRACK_OFF":    ["停止追蹤", "關閉追蹤", "取消追蹤", "別追"],
    "OSCILLATE_ON": ["擺頭", "旋轉"],
    "CENTER":       ["中央", "回正", "中間"],
    "AVOID":        ["避", "旁"],
    "TURN_LEFT":    ["左"],
    "TURN_RIGHT":   ["右"],
}

PROMPT = "以下是繁體中文短指令：打開風扇、關閉風扇、追蹤我、擺頭、回到中央、往左、往右。"


def cer(ref: str, hyp: str) -> float:
    """字元錯誤率 = Levenshtein(ref, hyp) / len(ref)"""
    m, n = len(ref), len(hyp)
    if m == 0:
        return 0.0 if n == 0 else 1.0
    dp = [[0] * (n + 1) for _ in range(m + 1)]
    for i in range(m + 1):
        dp[i][0] = i
    for j in range(n + 1):
        dp[0][j] = j
    for i in range(1, m + 1):
        for j in range(1, n + 1):
            if ref[i - 1] == hyp[j - 1]:
                dp[i][j] = dp[i - 1][j - 1]
            else:
                dp[i][j] = 1 + min(dp[i - 1][j], dp[i][j - 1], dp[i - 1][j - 1])
    return dp[m][n] / m


def transcribe(model: WhisperModel, audio: np.ndarray):
    t0 = time.time()
    segs, _ = model.transcribe(
        audio, beam_size=5, language="zh", initial_prompt=PROMPT
    )
    text = "".join(s.text for s in segs).strip().replace(" ", "")
    return text, time.time() - t0


def main():
    print("載入模型（首次會比較久）...")
    models = {}
    for name, path in MODELS.items():
        print(f"  - {name}: {path}")
        models[name] = WhisperModel(path, device="cpu", compute_type="int8")
    mic = MicrophoneController(card=1, device=0)

    os.makedirs("logs", exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    log_path = f"logs/stt_bench_{stamp}.log"
    audio_dir = f"logs/stt_bench_{stamp}_audio"
    os.makedirs(audio_dir, exist_ok=True)
    log = open(log_path, "w", encoding="utf-8")

    header = (
        f"# STT Benchmark  開始於 {datetime.now():%Y-%m-%d %H:%M:%S}\n"
        f"# 模型: {list(models.keys())}\n"
        f"# cer=字元錯誤率, hit=含預期詞, intent=任一意圖關鍵字命中\n\n"
    )
    sys.stdout.write(header)
    log.write(header)
    log.flush()

    totals = {n: {"n": 0, "cer": 0.0, "hit": 0, "intent": 0, "time": 0.0} for n in models}
    rnd = 0
    try:
        while True:
            rnd += 1
            intent = random.choice(list(INTENT_PHRASES.keys()))
            phrase = random.choice(INTENT_PHRASES[intent])
            kws = INTENT_KEYWORDS[intent]
            print(f"\n=== Round {rnd} | 請唸: 【{phrase}】  (意圖: {intent}) ===")
            try:
                input("  Enter 開始錄音 (Ctrl-C 結束) ...")
            except EOFError:
                break
            audio_path = mic.record(duration=4)
            if not audio_path:
                continue
            saved = f"{audio_dir}/r{rnd:03d}_{intent}.wav"
            try:
                shutil.copy(audio_path, saved)
            except Exception:
                saved = audio_path
            try:
                audio_np = load_wav_mono16k(audio_path)
            except Exception as e:
                print(f"  [讀檔失敗] {e}")
                continue

            log.write(
                f"[{datetime.now():%H:%M:%S}] Round {rnd}  expected=【{phrase}】  "
                f"intent={intent}  audio={saved}\n"
            )
            for name, m in models.items():
                text, dt = transcribe(m, audio_np)
                c = cer(phrase, text)
                hit = phrase in text
                intent_hit = any(k in text for k in kws)
                t = totals[name]
                t["n"] += 1
                t["cer"] += c
                t["hit"] += int(hit)
                t["intent"] += int(intent_hit)
                t["time"] += dt
                line = (
                    f"  {name:13s} | {dt:5.2f}s | cer={c:.2f} | "
                    f"hit={'Y' if hit else 'n'} | "
                    f"intent={'Y' if intent_hit else 'n'} | 【{text}】"
                )
                print(line)
                log.write(line + "\n")
            log.flush()
    except KeyboardInterrupt:
        print("\n[中斷]")
    finally:
        summary = "\n======= SUMMARY =======\n"
        for name, t in totals.items():
            if t["n"] == 0:
                continue
            summary += (
                f"{name:13s}  rounds={t['n']}  "
                f"avg_cer={t['cer']/t['n']:.2f}  "
                f"hit={t['hit']}/{t['n']}  "
                f"intent={t['intent']}/{t['n']}  "
                f"avg_time={t['time']/t['n']:.2f}s\n"
            )
        print(summary)
        log.write(summary)
        log.close()
        print(f"Log: {log_path}")
        print(f"Audio: {audio_dir}/")


if __name__ == "__main__":
    main()
