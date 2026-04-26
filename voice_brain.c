/*
 * 語音決策模組 — 純 C 實作
 *
 * 1. 錄音：透過 arecord (ALSA) 錄製 WAV
 * 2. STT ：透過 Vosk C API 進行離線語音辨識
 * 3. 意圖：規則式關鍵字攔截 (對應論文的意圖分類層)
 */
#include "voice_brain.h"
#include "config.h"
#include "vosk_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static VoskModel *vosk_model = NULL;
static char stt_text[512];
static const char *audio_path = "/tmp/smart_fan_voice.wav";

/* ===== 錄音 (arecord) ===== */
static int record_audio(int duration)
{
    char cmd[256];
    snprintf(cmd, sizeof(cmd),
        "arecord -D plughw:%d,%d -f S16_LE -r 16000 -c 1 -d %d -q %s 2>/dev/null",
        VOICE_CARD, VOICE_DEVICE, duration, audio_path);

    printf("[Voice] Recording %d seconds...\n", duration);
    int ret = system(cmd);
    if (ret != 0) {
        fprintf(stderr, "[Voice] arecord failed (ret=%d)\n", ret);
        return -1;
    }
    printf("[Voice] Recording done\n");
    return 0;
}

/* ===== STT: Vosk C API 離線辨識 ===== */
static int stt_vosk(const char *wav_path)
{
    FILE *fp = fopen(wav_path, "rb");
    if (!fp) {
        fprintf(stderr, "[Voice] Cannot open %s\n", wav_path);
        return -1;
    }

    /* 跳過 WAV 標頭 (44 bytes) */
    fseek(fp, 44, SEEK_SET);

    char buf[4000];
    int nread;

    VoskRecognizer *rec = vosk_recognizer_new(vosk_model, 16000.0f);
    if (!rec) { fclose(fp); return -1; }

    while ((nread = (int)fread(buf, 1, sizeof(buf), fp)) > 0) {
        vosk_recognizer_accept_waveform(rec, buf, nread);
    }
    fclose(fp);

    const char *result = vosk_recognizer_final_result(rec);

    /* 解析 JSON: {"text" : "..."} */
    stt_text[0] = '\0';
    const char *p = strstr(result, "\"text\"");
    if (p) {
        p = strchr(p, ':');
        if (p) {
            p = strchr(p, '"');
            if (p) {
                p++;
                const char *end = strchr(p, '"');
                if (end) {
                    int len = (int)(end - p);
                    if (len >= (int)sizeof(stt_text)) len = (int)sizeof(stt_text) - 1;
                    memcpy(stt_text, p, len);
                    stt_text[len] = '\0';
                }
            }
        }
    }

    vosk_recognizer_free(rec);
    printf("[Voice] STT: \"%s\"\n", stt_text);
    return 0;
}

/* ===== 意圖分類 (規則式攔截網) ===== */
/*
 * 對應論文的語音意圖分類層：
 * 優先匹配複合詞 → 再匹配單字 → 避免誤殺
 */
static VoiceDecision classify_intent(const char *text)
{
    if (!text || text[0] == '\0')
        return VOICE_IGNORE;

    /*
     * Vosk zh-cn 模型輸出簡體中文，同時保留繁體關鍵字相容性。
     * 優先匹配複合詞 → 再匹配單字 → 避免誤殺
     */

    /* 第一層：複合詞 (最高優先) */

    /* 關閉追蹤 / 关闭追踪 / 停止追踪 / 取消追踪
     * 第二層防禦：Vosk 常把「追蹤」誤聽成「这」「追着」「走」等，
     * 用較短的前綴 / 擬音詞補漁網。                                        */
    if (strstr(text, "\xe5\x81\x9c\xe6\xad\xa2\xe8\xbf\xbd\xe8\xb8\xaa") ||  /* 停止追踪 */
        strstr(text, "\xe5\x85\xb3\xe9\x97\xad\xe8\xbf\xbd\xe8\xb8\xaa") ||  /* 关闭追踪 */
        strstr(text, "\xe9\x97\x9c\xe9\x96\x89\xe8\xbf\xbd\xe8\xb8\xaa") ||  /* 關閉追蹤 */
        strstr(text, "\xe5\x8f\x96\xe6\xb6\x88\xe8\xbf\xbd\xe8\xb8\xaa") ||  /* 取消追踪 */
        strstr(text, "\xe5\x88\xab\xe8\xbf\xbd")                          ||  /* 别追     */
        /* Vosk 推理變體 */
        strstr(text, "\xe5\x81\x9c\xe6\xad\xa2\xe8\xbf\x99")              ||  /* 停止这   (停止追踪) */
        strstr(text, "\xe5\x81\x9c\xe6\xad\xa2\xe9\x80\x99")              ||  /* 停止這   */
        strstr(text, "\xe5\x85\xb3\xe9\x97\xad\xe8\xbf\xbd")              ||  /* 关闭追   (关闭追着) */
        strstr(text, "\xe9\x97\x9c\xe9\x96\x89\xe8\xbf\xbd")              ||  /* 關閉追   */
        strstr(text, "\xe5\x8f\x96\xe6\xb6\x88")                          ||  /* 取消     (取消这一种) */
        strstr(text, "\xe6\x8d\xae\xe8\xbf\xbd")                          ||  /* 据追     */
        strstr(text, "\xe6\x93\x9a\xe8\xbf\xbd"))                             /* 據追     */
        return VOICE_TRACK_OFF;

    /* 关闭风扇 / 关掉风扇 */
    if (strstr(text, "\xe5\x85\xb3\xe9\x97\xad\xe9\xa3\x8e\xe6\x89\x87") ||  /* 关闭风扇 */
        strstr(text, "\xe5\x85\xb3\xe6\x8e\x89\xe9\xa3\x8e\xe6\x89\x87"))    /* 关掉风扇 */
        return VOICE_POWER_OFF;

    /* 打开风扇 / 开启风扇 */
    if (strstr(text, "\xe6\x89\x93\xe5\xbc\x80\xe9\xa3\x8e\xe6\x89\x87") ||  /* 打开风扇 */
        strstr(text, "\xe5\xbc\x80\xe5\x90\xaf\xe9\xa3\x8e\xe6\x89\x87"))    /* 开启风扇 */
        return VOICE_POWER_ON;

    /* 回到中央 / 回正 / 中间
     * 第二層防禦：Vosk 把「中央」聽成「种苗/重要」、「回正」聽成「伪证/为证」。
     * 用「回到」/「轉到」前綴 + 擬音詞收尾。                                */
    if (strstr(text, "\xe5\x9b\x9e\xe5\x88\xb0\xe4\xb8\xad\xe5\xa4\xae") ||  /* 回到中央 */
        strstr(text, "\xe5\x9b\x9e\xe6\xad\xa3")                         ||  /* 回正     */
        strstr(text, "\xe4\xb8\xad\xe9\x97\xb4")                         ||  /* 中间     */
        strstr(text, "\xe4\xb8\xad\xe9\x96\x93")                         ||  /* 中間     */
        /* Vosk 推理變體 */
        strstr(text, "\xe5\x9b\x9e\xe5\x88\xb0")                         ||  /* 回到     (回到种苗) */
        strstr(text, "\xe8\xbd\xac\xe5\x88\xb0")                         ||  /* 转到     (转到总监) */
        strstr(text, "\xe8\xbd\x89\xe5\x88\xb0")                         ||  /* 轉到     */
        strstr(text, "\xe4\xbc\xaa\xe8\xaf\x81")                         ||  /* 伪证     (回正擬音) */
        strstr(text, "\xe5\x81\xbd\xe8\xad\x89")                         ||  /* 偽證     */
        strstr(text, "\xe4\xb8\xba\xe8\xaf\x81")                         ||  /* 为证     */
        strstr(text, "\xe7\x82\xba\xe8\xad\x89"))                            /* 為證     */
        return VOICE_CENTER;

    /* 第二層：動作詞 */

    /* 追踪 / 跟着 / 吹我
     * 第二層防禦：「追蹤我」常被 Vosk 聽成「最終我」。                      */
    if (strstr(text, "\xe8\xbf\xbd\xe8\xb8\xaa")                         ||  /* 追踪     */
        strstr(text, "\xe8\xb7\x9f\xe7\x9d\x80")                         ||  /* 跟着     */
        strstr(text, "\xe8\xb7\x9f\xe8\x91\x97")                         ||  /* 跟著     */
        strstr(text, "\xe5\x90\xb9\xe6\x88\x91")                         ||  /* 吹我     */
        /* Vosk 推理變體 */
        strstr(text, "\xe6\x9c\x80\xe7\xbb\x88\xe6\x88\x91")             ||  /* 最终我   (追蹤我) */
        strstr(text, "\xe6\x9c\x80\xe7\xb5\x82\xe6\x88\x91"))                /* 最終我   */
        return VOICE_TRACK_ON;

    /* 摆头 / 擺頭 / 旋转
     * 第二層防禦：「擺頭」被 Vosk 聽成「白头」。                            */
    if (strstr(text, "\xe6\x91\x86\xe5\xa4\xb4")                         ||  /* 摆头     */
        strstr(text, "\xe6\x93\xba\xe9\xa0\xad")                         ||  /* 擺頭     */
        strstr(text, "\xe6\x97\x8b\xe8\xbd\xac")                         ||  /* 旋转     */
        strstr(text, "\xe6\x97\x8b\xe8\xbd\x89")                         ||  /* 旋轉     */
        /* Vosk 推理變體 */
        strstr(text, "\xe7\x99\xbd\xe5\xa4\xb4")                         ||  /* 白头     (擺頭擬音) */
        strstr(text, "\xe7\x99\xbd\xe9\xa0\xad"))                            /* 白頭     */
        return VOICE_OSCILLATE_ON;

    if (strstr(text, "\xe9\x81\xbf") ||                /* 避       */
        strstr(text, "\xe6\x97\x81"))                  /* 旁       */
        return VOICE_AVOID;

    /* 第三層：單字 (最低優先，避免誤判) */

    /* 关/關/停/关闭/关掉 → POWER_OFF */
    if (strstr(text, "\xe5\x85\xb3\xe9\x97\xad") ||   /* 关闭     */
        strstr(text, "\xe5\x85\xb3\xe6\x8e\x89") ||   /* 关掉     */
        strstr(text, "\xe5\x85\xb3") ||                /* 关       */
        strstr(text, "\xe9\x97\x9c") ||                /* 關       */
        strstr(text, "\xe5\x81\x9c"))                  /* 停       */
        return VOICE_POWER_OFF;

    /* 开/開/打开/启动 → POWER_ON */
    if (strstr(text, "\xe6\x89\x93\xe5\xbc\x80") ||   /* 打开     */
        strstr(text, "\xe5\xbc\x80") ||                /* 开       */
        strstr(text, "\xe9\x96\x8b") ||                /* 開       */
        strstr(text, "\xe5\x90\xaf\xe5\x8a\xa8") ||   /* 启动     */
        strstr(text, "\xe5\x95\x9f\xe5\x8b\x95"))     /* 啟動     */
        return VOICE_POWER_ON;

    if (strstr(text, "\xe5\xb7\xa6"))                  /* 左       */
        return VOICE_TURN_LEFT;

    if (strstr(text, "\xe5\x8f\xb3")                                     ||  /* 右       */
        /* 第二層防禦：右邊 → 有变 / 往右轉 → 网友转 */
        strstr(text, "\xe6\x9c\x89\xe5\x8f\x98")                         ||  /* 有变     */
        strstr(text, "\xe6\x9c\x89\xe8\xae\x8a")                         ||  /* 有變     */
        strstr(text, "\xe7\xbd\x91\xe5\x8f\x8b")                         ||  /* 网友     */
        strstr(text, "\xe7\xb6\xb2\xe5\x8f\x8b"))                            /* 網友     */
        return VOICE_TURN_RIGHT;

    return VOICE_IGNORE;
}

/* ===== 公開 API ===== */
static const char *decision_names[] = {
    "IGNORE", "POWER_ON", "POWER_OFF",
    "TRACK_ON", "TRACK_OFF",
    "OSCILLATE_ON", "OSCILLATE_OFF",
    "AVOID", "CENTER", "TURN_LEFT", "TURN_RIGHT"
};

int voice_init(const char *vosk_model_path)
{
    vosk_set_log_level(-1);  /* 關閉 Vosk LOG 雜訊 */

    vosk_model = vosk_model_new(vosk_model_path);
    if (!vosk_model) {
        fprintf(stderr, "[Voice] Vosk model load failed: %s\n", vosk_model_path);
        return -1;
    }
    printf("[Voice] Vosk model loaded: %s\n", vosk_model_path);
    return 0;
}

VoiceDecision voice_listen_and_decide(int duration)
{
    if (record_audio(duration) != 0)
        return VOICE_IGNORE;

    return voice_process_file(audio_path);
}

VoiceDecision voice_process_file(const char *wav_path)
{
    if (access(wav_path, F_OK) != 0) {
        fprintf(stderr, "[Voice] File not found: %s\n", wav_path);
        return VOICE_IGNORE;
    }

    if (stt_vosk(wav_path) != 0) return VOICE_IGNORE;

    VoiceDecision d = classify_intent(stt_text);
    printf("[Voice] Decision: %s\n", voice_decision_name(d));
    return d;
}

const char *voice_decision_name(VoiceDecision d)
{
    if (d >= 0 && d <= VOICE_TURN_RIGHT)
        return decision_names[d];
    return "UNKNOWN";
}

void voice_cleanup(void)
{
    if (vosk_model) { vosk_model_free(vosk_model); vosk_model = NULL; }
}
