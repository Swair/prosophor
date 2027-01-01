// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

// 语音相关配置：ASR/TTS provider 与语音闭环共用。
// 从 prosophor_core/config/config.h 下沉，使 base/voice_interaction 不反向依赖 core。

#include <cstddef>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace prosophor {

/// Configuration for aidvoice (MeloTTS) local NPU TTS backend
struct AidVoiceTtsConfig {
    std::string model_dir;    // 模型目录（config.json 里的 type 决定中/英模型）
    double speed = 1.0;       // 语速倍率（>0；1.0 = 模型原生速度）
    int timeout_ms = 30000;   // 单次合成等待上限（长句 + 板载负载需要余量）
};

/// settings.json tts.tts_providers 里单个 provider 的配置（key = backend_id）。
/// 字段按 backend_id 区分语义（edge-tts 用 default_voice/voice_list，本地模型用 model_dir 等）。
struct TtsProviderConfig {
    // edge-tts：role 未指定 voice 时用 default_voice；voice_list 供 UI 下拉
    std::string default_voice = "zh-CN-XiaoxiaoNeural";
    std::vector<std::string> voice_list;

    // 本地模型 provider（sherpa-onnx / aidvoice / lvdou）
    std::string model_dir;
    int speaker_id = 0;      // sherpa-onnx 说话人 ID
    float speed = 1.0f;      // 语速倍率（sherpa-onnx / aidvoice / lvdou）
    int num_threads = 0;     // sherpa-onnx：0 = auto
    int timeout_ms = 30000;  // aidvoice：单次合成等待上限

    // lvdou 变声：preset 套用内置模板（whisper/child/... 或中文名；空 = 原声），
    // 数值旋钮非默认值时覆盖模板（对应 web/js/engine.js 的 PLAIN）
    std::string preset;
    float pitch = 0.0f;      // 音高（半音，±12 = 一个八度）
    float range = 1.0f;      // 语调起伏倍数（0 = 平调/机器人）
    float tract = 1.0f;      // 声道（>1 更细更年轻，<1 更粗）
    float cord = 1.0f;       // 声带音量（0 = 气声/悄悄话）
    float air = 1.0f;        // 气流音量
    float shake = 0.0f;      // 颤抖幅度（半音）
    int crowd = 1;           // 人数（>=2：多声部混音）

    static TtsProviderConfig FromJson(const nlohmann::json& json);
    /// 只写该 backend_id 相关的字段，保持 settings.json 各 provider 段干净
    nlohmann::ordered_json ToJson(const std::string& backend_id) const;
};

/// Configuration for TTS (Text-to-Speech)
/// settings.json 的 tts 段：enabled + default_backend_id + tts_providers（provider 池，key = backend_id）。
/// role.tts.backend_id 选择 provider；tts.default_backend_id 是 role 未指定时的默认。
struct TtsConfig {
    bool enabled = true;
    std::string default_backend_id = "edge-tts";
    std::unordered_map<std::string, TtsProviderConfig> tts_providers;

    static TtsConfig FromJson(const nlohmann::json& json);
    nlohmann::ordered_json ToJson() const;
};

/// provider 池的固定展示顺序：已知后端（edge-tts → sherpa-onnx → aidvoice → lvdou），其余按名字排序。
/// UI 下拉与配置序列化共用，避免 unordered_map 顺序抖动。
std::vector<std::string> OrderedTtsProviders(
    const std::unordered_map<std::string, TtsProviderConfig>& providers);

/// Configuration for aidvoice (SenseVoice) local NPU ASR backend
struct AidVoiceAsrConfig {
    std::string model_dir;       // 模型目录（含 config.json 与 *.aidem）
    int echo_ms = 15000;         // 单轮推理窗口；SenseVoice 上限 15000
    int timeout_ms = 20000;      // 单句等待 FINAL 上限（超时返回空串，不阻塞主循环）
    bool reuse_instance = true;  // false = 每句重建实例（1.6s/句，E1 反例时的退路开关）
};

/// settings.json asr.asr_providers 里单个 provider 的配置（key = backend_id）。
/// 字段按 backend_id 区分语义。
struct AsrProviderConfig {
    // sherpa-onnx（SenseVoice）：目录含 model.int8.onnx|model.onnx + tokens.txt
    std::string model_dir;
    int num_threads = 0;        // sherpa-onnx：0 = auto
    bool prefer_fp32 = false;   // sherpa-onnx：true = 优先 model.onnx（fp32），否则优先 int8

    // aidvoice（本地 NPU SenseVoice）
    int echo_ms = 15000;        // 单轮推理窗口；SenseVoice 上限 15000
    int timeout_ms = 20000;     // 单句等待 FINAL 上限（超时返回空串，不阻塞主循环）
    bool reuse_instance = true; // false = 每句重建实例（1.6s/句，E1 反例时的退路开关）

    static AsrProviderConfig FromJson(const nlohmann::json& json);
    /// 只写该 backend_id 相关的字段
    nlohmann::ordered_json ToJson(const std::string& backend_id) const;
};

/// Configuration for ASR (Automatic Speech Recognition)
/// asr.backend_id 选 asr.asr_providers 池中的哪个 provider（ASR 无 role 级覆盖）。
struct AsrConfig {
    bool enabled = false;
    bool push_to_talk = true;         // true: hold M to talk; false: VAD full-duplex always-on
    std::string backend_id = "sherpa-onnx";  // "sherpa-onnx"（本地）| "aidvoice"（板端 NPU）
    std::unordered_map<std::string, AsrProviderConfig> asr_providers;

    // ── 会话级识别参数（云端/流式后端使用；本地不支持的项忽略）──
    std::string language;              // 空 = 自动
    std::string prompt;                // 热词/上下文
    bool interim_results = true;       // 中间结果（intermediate_result）
    bool punctuation = true;
    bool inverse_text_normalization = true;
    int max_sentence_silence_ms = 800;
    std::string customization_id;
    std::string vocabulary_id;

    static AsrConfig FromJson(const nlohmann::json& json);
    nlohmann::ordered_json ToJson() const;
};

/// ASR provider 池的固定展示顺序：sherpa-onnx → aidvoice，其余按名字排序
std::vector<std::string> OrderedAsrProviders(
    const std::unordered_map<std::string, AsrProviderConfig>& providers);

/// Configuration for the resident voice loop（常驻语音回路）
struct VoiceConfig {
    std::string capture_device = "plughw:CARD=PowerConf,DEV=0";
    std::string playback_device = "plughw:0,0";
    // auto = nutribot 用 energy（板上已调参）、SDL 用 webrtc；也可显式指定
    std::string vad_backend = "auto";  // "auto" | "energy" | "webrtc"
    int webrtc_vad_mode = 3;           // WebRTC VAD 激进度 0(宽松)~3(激进)
    double vad_rms_dbfs = -38.0;      // 能量 VAD 门限（dBFS）
    int start_confirm_frames = 3;     // 起判确认帧数（90ms）
    int end_silence_ms = 700;         // 句尾静音判定
    int max_utterance_ms = 12000;     // 单句上限（须 < asr.echo_ms）
    int pre_roll_frames = 5;          // 起始回捞帧数（150ms）
    int warmup_discard_frames = 8;    // 开流后丢弃帧数（设备唤醒期可能是数字静音）
    int speak_max_chars = 120;        // 单次播报截断（按字符）
    int speak_min_gap_ms = 10000;     // 主动播报最小间隔
    size_t max_pending_speech = 32;   // TTS 待播队列上限（1 = 只保留最新）
    size_t max_pending_asr_jobs = 8;  // ASR 队列上限（满时拒绝新句）
    size_t tts_cache_bytes = 8 * 1024 * 1024;  // TTS 音频缓存上限；0 = 关闭

    static VoiceConfig FromJson(const nlohmann::json& json);
    nlohmann::ordered_json ToJson() const;
};

}  // namespace prosophor
