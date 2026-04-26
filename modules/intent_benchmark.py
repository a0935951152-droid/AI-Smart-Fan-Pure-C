"""攔截網 + Qwen 命中測試（Vosk 版）。

吃 stt_benchmark 留下的 50 個音檔，走 *C 產線相同的 STT*（Vosk zh-cn），
再做三組命中 ablation：

  1. net_only : Vosk 文字 → 攔截網（純規則，= 近似 voice_brain.c classify_intent）
  2. qwen_raw : Vosk 文字 → Qwen 原始輸出（無攔截網救援）
  3. final    : Qwen + 攔截網（合體字串走規則，= voice_brain.py decide() 行為）

攔截網關鍵字與順序對齊 voice_brain.c，簡繁都認。

檔名格式：r001_TRACK_ON.wav → expected = TRACK_ON
用法（從專案根目錄）:
    python3 -m modules.intent_benchmark [AUDIO_DIR]
不指定 AUDIO_DIR 時自動找 logs/ 下最新的 stt_bench_*_audio/
"""
import os
import sys
import glob
import json
import time
import wave
from collections import defaultdict
from datetime import datetime

from vosk import Model as VoskModel, KaldiRecognizer, SetLogLevel
from llama_cpp import Llama

VOSK_PATH = "/home/test/Fan_0415/model/vosk-model-small-cn-0.22"
GGUF = "/home/test/Fan_0415/model/qwen2.5-0.5b-instruct-q8_0.gguf"

VALID = {"POWER_ON", "POWER_OFF", "TRACK_ON", "TRACK_OFF",
         "AVOID", "TURN_LEFT", "TURN_RIGHT",
         "OSCILLATE_ON", "OSCILLATE_OFF", "CENTER", "IGNORE"}


def run_net(check: str):
    """對齊 voice_brain.c classify_intent 的規則與順序（簡繁關鍵字皆列）。

    每個意圖分兩層：上排正規詞 + 下排 Vosk 推理變體（雙層防禦）。"""
    if not check:
        return None
    # L1 複合詞 ---------------------------------------------------------
    if any(w in check for w in [
        # 正規
        "停止追蹤", "停止追踪", "關閉追蹤", "关闭追踪",
        "取消追蹤", "取消追踪", "別追", "别追",
        # Vosk 推理
        "停止这", "停止這", "关闭追", "關閉追", "取消", "据追", "據追",
    ]):
        return "TRACK_OFF"
    if any(w in check for w in ["關閉風扇", "关闭风扇", "關掉風扇", "关掉风扇"]):
        return "POWER_OFF"
    if any(w in check for w in ["打開風扇", "打开风扇", "開啟風扇", "开启风扇"]):
        return "POWER_ON"
    if any(w in check for w in [
        # 正規
        "回到中央", "回正", "中間", "中间",
        # Vosk 推理
        "回到", "转到", "轉到", "伪证", "偽證", "为证", "為證",
    ]):
        return "CENTER"
    # L2 動作詞 ---------------------------------------------------------
    if any(w in check for w in [
        # 正規
        "追蹤", "追踪", "跟著", "跟着", "吹我",
        # Vosk 推理
        "最终我", "最終我",
    ]):
        return "TRACK_ON"
    if any(w in check for w in [
        # 正規
        "擺頭", "摆头", "旋轉", "旋转",
        # Vosk 推理
        "白头", "白頭",
    ]):
        return "OSCILLATE_ON"
    if any(w in check for w in ["避", "旁"]):
        return "AVOID"
    # L3 單字 -----------------------------------------------------------
    if any(w in check for w in ["關閉", "关闭", "關掉", "关掉", "關", "关", "停"]):
        return "POWER_OFF"
    if any(w in check for w in ["打開", "打开", "開", "开", "啟動", "启动"]):
        return "POWER_ON"
    if "左" in check:
        return "TURN_LEFT"
    if any(w in check for w in [
        # 正規
        "右",
        # Vosk 推理
        "有变", "有變", "网友", "網友",
    ]):
        return "TURN_RIGHT"
    return None


class VoskSTT:
    def __init__(self, model_path: str):
        SetLogLevel(-1)
        print(f"👂 [Vosk] 載入模型: {model_path}")
        self.model = VoskModel(model_path)

    def transcribe(self, path: str) -> str:
        with wave.open(path, "rb") as wf:
            if wf.getnchannels() != 1 or wf.getsampwidth() != 2:
                raise ValueError(f"{path} 不是 mono 16-bit PCM")
            rec = KaldiRecognizer(self.model, wf.getframerate())
            while True:
                data = wf.readframes(4000)
                if len(data) == 0:
                    break
                rec.AcceptWaveform(data)
            result = json.loads(rec.FinalResult())
        return result.get("text", "").replace(" ", "")


def qwen_decide(llm: Llama, text: str):
    """複製 voice_brain.py decide() 的 Qwen 呼叫，回傳 (qwen_raw, final)。"""
    if not llm or not text:
        return "N/A", "IGNORE"
    user_content = f"【狀態】馬達:0度,人數:1,位置:正中央【語音】{text}"
    messages = [
        {"role": "system", "content":
            "你是風扇晶片。僅輸出: POWER_ON, POWER_OFF, TRACK_ON, TRACK_OFF, "
            "AVOID, TURN_LEFT, TURN_RIGHT, OSCILLATE_ON, OSCILLATE_OFF, CENTER, IGNORE"},
        {"role": "user", "content": "【狀態】馬達:15度,人數:1,位置:畫面偏右【語音】轉到旁邊去"},
        {"role": "assistant", "content": "AVOID"},
        {"role": "user", "content": "【狀態】馬達:60度,人數:0,位置:沒看到人【語音】關閉風陣"},
        {"role": "assistant", "content": "POWER_OFF"},
        {"role": "user", "content": user_content},
    ]
    result = llm.create_chat_completion(
        messages=messages, max_tokens=5, temperature=0.0,
        stop=["\n", "<|im_end|>"],
    )
    qwen_raw = result["choices"][0]["message"]["content"].strip().upper()
    # 合體字串進攔截網（Qwen 輸出 + STT 原文一起查關鍵字）
    net = run_net(qwen_raw + " " + text)
    if net is not None:
        return qwen_raw, net
    if qwen_raw in VALID:
        return qwen_raw, qwen_raw
    return qwen_raw, "IGNORE"


def intent_from_name(path: str) -> str:
    base = os.path.basename(path).rsplit(".", 1)[0]  # r001_TRACK_ON
    parts = base.split("_", 1)
    return parts[1] if len(parts) == 2 else "UNKNOWN"


def find_latest_audio_dir():
    dirs = sorted(glob.glob("logs/stt_bench_*_audio"))
    return dirs[-1] if dirs else None


def main():
    audio_dir = sys.argv[1] if len(sys.argv) > 1 else find_latest_audio_dir()
    if not audio_dir or not os.path.isdir(audio_dir):
        print(f"❌ 找不到音檔目錄: {audio_dir}")
        sys.exit(1)
    files = sorted(glob.glob(f"{audio_dir}/r*.wav"))
    if not files:
        print(f"❌ {audio_dir} 裡沒有 r*.wav")
        sys.exit(1)
    print(f"📂 音檔來源: {audio_dir} ({len(files)} 檔)")

    stt = VoskSTT(VOSK_PATH)
    print(f"🧠 [Qwen] 載入 {os.path.basename(GGUF)}...")
    llm = Llama(model_path=GGUF, n_threads=4, n_ctx=512, verbose=False)

    os.makedirs("logs", exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
    log_path = f"logs/intent_bench_vosk_{stamp}.log"
    log = open(log_path, "w", encoding="utf-8")
    header = (
        f"# Intent Benchmark (Vosk 版) {datetime.now():%Y-%m-%d %H:%M:%S}\n"
        f"# 音檔: {audio_dir}\n"
        f"# STT: {os.path.basename(VOSK_PATH)} | LLM: {os.path.basename(GGUF)}\n"
        f"# 攔截網：對齊 voice_brain.c classify_intent（簡繁皆認）\n"
        f"# 欄位: net_only / qwen_raw / final  ([Y]=命中 expected)\n\n"
    )
    sys.stdout.write(header)
    log.write(header)
    log.flush()

    n = 0
    net_hit = qwen_hit = final_hit = 0
    total_time = 0.0
    per_intent = defaultdict(lambda: {"n": 0, "net": 0, "qwen": 0, "final": 0})
    confusion = []

    for path in files:
        n += 1
        expected = intent_from_name(path)
        t0 = time.time()
        text = stt.transcribe(path)
        qwen_raw, final = qwen_decide(llm, text)
        dt = time.time() - t0
        total_time += dt

        net = run_net(text) or "IGNORE"

        ok_n = net == expected
        ok_q = qwen_raw == expected
        ok_f = final == expected
        net_hit += ok_n
        qwen_hit += ok_q
        final_hit += ok_f

        pi = per_intent[expected]
        pi["n"] += 1
        pi["net"] += ok_n
        pi["qwen"] += ok_q
        pi["final"] += ok_f

        mark = lambda b: "Y" if b else "n"
        line = (f"[{n:02d}] exp={expected:13s} | stt=【{text}】\n"
                f"     net={net:13s}[{mark(ok_n)}] | "
                f"qwen={qwen_raw:13s}[{mark(ok_q)}] | "
                f"final={final:13s}[{mark(ok_f)}] | {dt:.2f}s")
        print(line)
        log.write(line + "\n")
        log.flush()
        if not ok_f:
            confusion.append((expected, text, net, qwen_raw, final))

    summary = [
        f"\n==== SUMMARY ({n} 個) ====",
        f"net_only  命中: {net_hit:3d}/{n} ({100*net_hit/n:5.1f}%)  Vosk → 攔截網（模擬 C 產線）",
        f"qwen_raw  命中: {qwen_hit:3d}/{n} ({100*qwen_hit/n:5.1f}%)  Vosk → Qwen 原始輸出",
        f"final     命中: {final_hit:3d}/{n} ({100*final_hit/n:5.1f}%)  Vosk → Qwen + 攔截網",
        f"平均耗時:       {total_time/n:.2f}s/檔（含 STT + Qwen）",
        "",
        "== 各意圖命中 ==",
        f"{'intent':<15}{'n':>4}{'net':>6}{'qwen':>7}{'final':>8}",
    ]
    for intent, pi in sorted(per_intent.items()):
        summary.append(
            f"{intent:<15}{pi['n']:>4}"
            f"{pi['net']:>6}{pi['qwen']:>7}{pi['final']:>8}"
        )
    if confusion:
        summary.append("\n== final 失誤明細 ==")
        for expected, text, net, qwen, final in confusion:
            summary.append(
                f"  exp={expected:13s} stt=【{text}】  "
                f"net={net} qwen={qwen} final={final}"
            )

    out = "\n".join(summary) + "\n"
    print(out)
    log.write(out)
    log.close()
    print(f"Log: {log_path}")


if __name__ == "__main__":
    main()
