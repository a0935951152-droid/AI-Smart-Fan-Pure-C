#ifndef VOICE_BRAIN_H
#define VOICE_BRAIN_H

/*
 * 語音決策模組
 *
 * 流程：arecord 錄音 → Vosk STT 語音轉文字 → 規則式意圖分類
 *
 * 意圖輸出 (與 Python 版相同):
 *   POWER_ON / POWER_OFF / TRACK_ON / TRACK_OFF
 *   OSCILLATE_ON / OSCILLATE_OFF / AVOID / CENTER
 *   TURN_LEFT / TURN_RIGHT / IGNORE
 */

/* 決策結果列舉 */
typedef enum {
    VOICE_IGNORE = 0,
    VOICE_POWER_ON,
    VOICE_POWER_OFF,
    VOICE_TRACK_ON,
    VOICE_TRACK_OFF,
    VOICE_OSCILLATE_ON,
    VOICE_OSCILLATE_OFF,
    VOICE_AVOID,
    VOICE_CENTER,
    VOICE_TURN_LEFT,
    VOICE_TURN_RIGHT
} VoiceDecision;

/* 初始化語音模組 (Vosk 模型路徑) */
int voice_init(const char *vosk_model_path);

/*
 * 錄製 duration 秒音檔後進行 STT + 意圖分類
 * 回傳決策列舉值
 */
VoiceDecision voice_listen_and_decide(int duration);

/* 對已存在的音檔進行 STT + 意圖分類 */
VoiceDecision voice_process_file(const char *wav_path);

/* 取得決策名稱字串 */
const char *voice_decision_name(VoiceDecision d);

void voice_cleanup(void);

#endif /* VOICE_BRAIN_H */
