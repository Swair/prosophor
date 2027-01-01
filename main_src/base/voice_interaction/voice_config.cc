// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "voice_interaction/voice_config.h"

#include <algorithm>

#include "common/file_utils.h"

namespace prosophor {

namespace {

// 旧版 tts 段的默认 provider 键：tts.provider[0].backend 优先，其次扁平 tts.backend
std::string LegacyBackendId(const nlohmann::json& tts_json) {
    if (tts_json.contains("provider") && tts_json["provider"].is_array() &&
        !tts_json["provider"].empty() && tts_json["provider"][0].is_object()) {
        return tts_json["provider"][0].value("backend", "");
    }
    return tts_json.value("backend", "");
}

// 旧版 settings.json 的 tts 段：扁平的 sherpa_*/aidvoice_* 字段 + 挂在 provider
// 数组上的 edge-tts voice_list。迁移为 provider 池；已废弃的 gs_*（GPT-SoVITS）丢弃。
std::unordered_map<std::string, TtsProviderConfig> MigrateLegacyTtsProviders(
    const nlohmann::json& tts_json) {
    std::unordered_map<std::string, TtsProviderConfig> providers;

    // 旧版 provider 数组优先于扁平字段（与旧 FromJson 一致）
    const nlohmann::json* voice_source = &tts_json;
    if (tts_json.contains("provider") && tts_json["provider"].is_array() &&
        !tts_json["provider"].empty() && tts_json["provider"][0].is_object()) {
        voice_source = &tts_json["provider"][0];
    }

    // edge-tts：default_voice + voice_list（"none" 是 role 级静音哨兵，不入池）
    TtsProviderConfig edge;
    edge.default_voice = voice_source->value("voice", edge.default_voice);
    if (voice_source->contains("voice_list") && (*voice_source)["voice_list"].is_array()) {
        for (const auto& v : (*voice_source)["voice_list"]) {
            const std::string voice = v.get<std::string>();
            if (voice != "none") edge.voice_list.push_back(voice);
        }
    }
    providers["edge-tts"] = std::move(edge);

    // sherpa-onnx：旧扁平 sherpa_* 字段
    TtsProviderConfig sherpa;
    sherpa.model_dir = ExpandHome(tts_json.value(
        "sherpa_model_dir", std::string("~/models/sherpa-onnx/vits-melo-tts-zh_en")));
    sherpa.speaker_id = tts_json.value("sherpa_speaker_id", sherpa.speaker_id);
    sherpa.speed = tts_json.value("sherpa_speed", sherpa.speed);
    sherpa.num_threads = tts_json.value("sherpa_num_threads", sherpa.num_threads);
    providers["sherpa-onnx"] = std::move(sherpa);

    // aidvoice：旧扁平 aidvoice_* 字段
    TtsProviderConfig aidvoice;
    aidvoice.model_dir = ExpandHome(tts_json.value("aidvoice_model_dir", std::string("")));
    aidvoice.speed = static_cast<float>(tts_json.value("aidvoice_speed", 1.0));
    providers["aidvoice"] = std::move(aidvoice);

    return providers;
}

// 旧版 settings.json 的 asr 段：扁平 sherpa_* 字段 + 扁平 aidvoice 字段（model_dir/echo_ms...）。
// 迁移为 asr_providers 池。
std::unordered_map<std::string, AsrProviderConfig> MigrateLegacyAsrProviders(
    const nlohmann::json& asr_json) {
    std::unordered_map<std::string, AsrProviderConfig> providers;

    // sherpa-onnx（SenseVoice）
    AsrProviderConfig sherpa;
    sherpa.model_dir = ExpandHome(asr_json.value(
        "sherpa_model_dir",
        std::string("~/models/sherpa-onnx/sherpa-onnx-sense-voice-zh-en-ja-ko-yue-int8-2024-07-17")));
    sherpa.num_threads = asr_json.value("sherpa_num_threads", sherpa.num_threads);
    sherpa.prefer_fp32 = asr_json.value("sherpa_prefer_fp32", sherpa.prefer_fp32);
    providers["sherpa-onnx"] = std::move(sherpa);

    // aidvoice：旧扁平 model_dir（更早的键名 model_path）/ echo_ms / timeout_ms / reuse_instance
    AsrProviderConfig aidvoice;
    aidvoice.model_dir = ExpandHome(
        asr_json.value("model_dir", asr_json.value("model_path", std::string(""))));
    aidvoice.echo_ms = asr_json.value("echo_ms", aidvoice.echo_ms);
    aidvoice.timeout_ms = asr_json.value("timeout_ms", aidvoice.timeout_ms);
    aidvoice.reuse_instance = asr_json.value("reuse_instance", aidvoice.reuse_instance);
    providers["aidvoice"] = std::move(aidvoice);

    return providers;
}

}  // namespace

TtsProviderConfig TtsProviderConfig::FromJson(const nlohmann::json& json) {
    TtsProviderConfig config;
    // 新键名 default_voice；兼容误写成 voice 的配置
    config.default_voice = json.value(
        "default_voice", json.value("voice", config.default_voice));
    if (json.contains("voice_list") && json["voice_list"].is_array()) {
        for (const auto& v : json["voice_list"]) {
            config.voice_list.push_back(v.get<std::string>());
        }
    }
    config.model_dir = ExpandHome(json.value("model_dir", std::string("")));
    config.speaker_id = json.value("speaker_id", config.speaker_id);
    config.speed = json.value("speed", config.speed);
    config.num_threads = json.value("num_threads", config.num_threads);
    config.timeout_ms = json.value("timeout_ms", config.timeout_ms);
    // lvdou 变声：preset 模板 + 数值旋钮（未配 = 原声默认值）
    config.preset = json.value("preset", config.preset);
    config.pitch = json.value("pitch", config.pitch);
    config.range = json.value("range", config.range);
    config.tract = json.value("tract", config.tract);
    config.cord = json.value("cord", config.cord);
    config.air = json.value("air", config.air);
    config.shake = json.value("shake", config.shake);
    config.crowd = json.value("crowd", config.crowd);
    return config;
}

nlohmann::ordered_json TtsProviderConfig::ToJson(const std::string& backend_id) const {
    nlohmann::ordered_json json;
    if (backend_id == "edge-tts") {
        json["default_voice"] = default_voice;
        nlohmann::ordered_json voices = nlohmann::ordered_json::array();
        for (const auto& v : voice_list) voices.push_back(v);
        json["voice_list"] = std::move(voices);
    } else if (backend_id == "sherpa-onnx") {
        json["model_dir"] = model_dir;
        json["speaker_id"] = speaker_id;
        json["speed"] = speed;
        json["num_threads"] = num_threads;
    } else if (backend_id == "aidvoice") {
        json["model_dir"] = model_dir;
        json["speed"] = speed;
        if (timeout_ms != TtsProviderConfig{}.timeout_ms) json["timeout_ms"] = timeout_ms;
    } else if (backend_id == "lvdou") {
        // 变声参数全部显式写出，方便在 settings.json 里直接调
        json["model_dir"] = model_dir;
        json["speed"] = speed;
        json["preset"] = preset;
        json["pitch"] = pitch;
        json["range"] = range;
        json["tract"] = tract;
        json["cord"] = cord;
        json["air"] = air;
        json["shake"] = shake;
        json["crowd"] = crowd;
    } else {
        // 未知 provider：非默认字段原样回写，保证往返不丢
        const TtsProviderConfig defaults;
        if (default_voice != defaults.default_voice) json["default_voice"] = default_voice;
        if (!voice_list.empty()) {
            nlohmann::ordered_json voices = nlohmann::ordered_json::array();
            for (const auto& v : voice_list) voices.push_back(v);
            json["voice_list"] = std::move(voices);
        }
        if (!model_dir.empty()) json["model_dir"] = model_dir;
        if (speaker_id != defaults.speaker_id) json["speaker_id"] = speaker_id;
        if (speed != defaults.speed) json["speed"] = speed;
        if (num_threads != defaults.num_threads) json["num_threads"] = num_threads;
        if (timeout_ms != defaults.timeout_ms) json["timeout_ms"] = timeout_ms;
    }
    return json;
}

TtsConfig TtsConfig::FromJson(const nlohmann::json& json) {
    TtsConfig config;
    config.enabled = json.value("enabled", true);
    // 新键名 default_backend_id；兼容旧版 tts.backend / tts.provider[0].backend
    const std::string legacy_backend = LegacyBackendId(json);
    config.default_backend_id = json.value(
        "default_backend_id",
        json.value("backend_id", legacy_backend.empty() ? config.default_backend_id
                                                        : legacy_backend));

    // tts_providers 池（key = backend_id）；旧版扁平 tts 段走迁移
    if (json.contains("tts_providers") && json["tts_providers"].is_object() &&
        !json["tts_providers"].empty()) {
        for (const auto& [backend_id, value] : json["tts_providers"].items()) {
            if (value.is_object()) {
                config.tts_providers[backend_id] = TtsProviderConfig::FromJson(value);
            }
        }
    } else {
        config.tts_providers = MigrateLegacyTtsProviders(json);
    }
    return config;
}

std::vector<std::string> OrderedTtsProviders(
    const std::unordered_map<std::string, TtsProviderConfig>& providers) {
    static constexpr const char* known_order[] = {"edge-tts", "sherpa-onnx", "aidvoice", "lvdou"};
    std::vector<std::string> names;
    for (const char* name : known_order) {
        if (providers.count(name) != 0) names.emplace_back(name);
    }
    std::vector<std::string> extras;
    for (const auto& [name, unused] : providers) {
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            extras.push_back(name);
        }
    }
    std::sort(extras.begin(), extras.end());
    names.insert(names.end(), extras.begin(), extras.end());
    return names;
}

AsrProviderConfig AsrProviderConfig::FromJson(const nlohmann::json& json) {
    AsrProviderConfig config;
    config.model_dir = ExpandHome(json.value("model_dir", std::string("")));
    config.num_threads = json.value("num_threads", config.num_threads);
    config.prefer_fp32 = json.value("prefer_fp32", config.prefer_fp32);
    config.echo_ms = json.value("echo_ms", config.echo_ms);
    config.timeout_ms = json.value("timeout_ms", config.timeout_ms);
    config.reuse_instance = json.value("reuse_instance", config.reuse_instance);
    return config;
}

nlohmann::ordered_json AsrProviderConfig::ToJson(const std::string& backend_id) const {
    nlohmann::ordered_json json;
    if (backend_id == "sherpa-onnx") {
        json["model_dir"] = model_dir;
        json["num_threads"] = num_threads;
        json["prefer_fp32"] = prefer_fp32;
    } else if (backend_id == "aidvoice") {
        json["model_dir"] = model_dir;
        json["echo_ms"] = echo_ms;
        json["timeout_ms"] = timeout_ms;
        json["reuse_instance"] = reuse_instance;
    } else {
        // 未知 provider：非默认字段原样回写，保证往返不丢
        const AsrProviderConfig defaults;
        if (!model_dir.empty()) json["model_dir"] = model_dir;
        if (num_threads != defaults.num_threads) json["num_threads"] = num_threads;
        if (prefer_fp32 != defaults.prefer_fp32) json["prefer_fp32"] = prefer_fp32;
        if (echo_ms != defaults.echo_ms) json["echo_ms"] = echo_ms;
        if (timeout_ms != defaults.timeout_ms) json["timeout_ms"] = timeout_ms;
        if (reuse_instance != defaults.reuse_instance) json["reuse_instance"] = reuse_instance;
    }
    return json;
}

AsrConfig AsrConfig::FromJson(const nlohmann::json& json) {
    AsrConfig config;
    config.enabled        = json.value("enabled",        false);
    config.push_to_talk   = json.value("push_to_talk",   true);
    // 新键名 backend_id；兼容旧版扁平 asr.backend
    config.backend_id = json.value(
        "backend_id", json.value("backend", config.backend_id));

    // asr_providers 池（key = backend_id）；旧版扁平 asr 段走迁移
    if (json.contains("asr_providers") && json["asr_providers"].is_object() &&
        !json["asr_providers"].empty()) {
        for (const auto& [backend_id, value] : json["asr_providers"].items()) {
            if (value.is_object()) {
                config.asr_providers[backend_id] = AsrProviderConfig::FromJson(value);
            }
        }
    } else {
        config.asr_providers = MigrateLegacyAsrProviders(json);
    }
    // 会话级识别参数（兼容 sibot 的 intermediate_result 键名）
    config.language        = json.value("language", std::string(""));
    config.prompt          = json.value("prompt", std::string(""));
    config.interim_results = json.value(
        "interim_results", json.value("intermediate_result", true));
    config.punctuation     = json.value("punctuation", true);
    config.inverse_text_normalization =
        json.value("inverse_text_normalization", true);
    config.max_sentence_silence_ms = json.value("max_sentence_silence_ms", 800);
    config.customization_id = json.value("customization_id", std::string(""));
    config.vocabulary_id    = json.value("vocabulary_id", std::string(""));
    return config;
}

std::vector<std::string> OrderedAsrProviders(
    const std::unordered_map<std::string, AsrProviderConfig>& providers) {
    static constexpr const char* known_order[] = {"sherpa-onnx", "aidvoice"};
    std::vector<std::string> names;
    for (const char* name : known_order) {
        if (providers.count(name) != 0) names.emplace_back(name);
    }
    std::vector<std::string> extras;
    for (const auto& [name, unused] : providers) {
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            extras.push_back(name);
        }
    }
    std::sort(extras.begin(), extras.end());
    names.insert(names.end(), extras.begin(), extras.end());
    return names;
}

VoiceConfig VoiceConfig::FromJson(const nlohmann::json& json) {
    VoiceConfig config;
    config.capture_device  = json.value("capture_device", config.capture_device);
    config.playback_device = json.value("playback_device", config.playback_device);
    config.vad_backend     = json.value("vad_backend", config.vad_backend);
    config.webrtc_vad_mode = json.value("webrtc_vad_mode", config.webrtc_vad_mode);
    config.vad_rms_dbfs    = json.value("vad_rms_dbfs", config.vad_rms_dbfs);
    config.start_confirm_frames = json.value("start_confirm_frames", config.start_confirm_frames);
    config.end_silence_ms  = json.value("end_silence_ms", config.end_silence_ms);
    config.max_utterance_ms = json.value("max_utterance_ms", config.max_utterance_ms);
    config.pre_roll_frames = json.value("pre_roll_frames", config.pre_roll_frames);
    config.warmup_discard_frames = json.value("warmup_discard_frames", config.warmup_discard_frames);
    config.speak_max_chars = json.value("speak_max_chars", config.speak_max_chars);
    config.speak_min_gap_ms = json.value("speak_min_gap_ms", config.speak_min_gap_ms);
    config.max_pending_speech =
        json.value("max_pending_speech", config.max_pending_speech);
    config.max_pending_asr_jobs =
        json.value("max_pending_asr_jobs", config.max_pending_asr_jobs);
    config.tts_cache_bytes = json.value("tts_cache_bytes", config.tts_cache_bytes);
    return config;
}

nlohmann::ordered_json TtsConfig::ToJson() const {
    nlohmann::ordered_json json;
    json["enabled"] = enabled;
    json["default_backend_id"] = default_backend_id;

    // provider 池：固定顺序输出，避免 unordered_map 顺序抖动
    nlohmann::ordered_json providers_json = nlohmann::ordered_json::object();
    for (const auto& name : OrderedTtsProviders(tts_providers)) {
        providers_json[name] = tts_providers.at(name).ToJson(name);
    }
    json["tts_providers"] = providers_json;
    return json;
}

nlohmann::ordered_json AsrConfig::ToJson() const {
    nlohmann::ordered_json json;
    json["enabled"] = enabled;
    json["backend_id"] = backend_id;

    nlohmann::ordered_json providers_json = nlohmann::ordered_json::object();
    for (const auto& name : OrderedAsrProviders(asr_providers)) {
        providers_json[name] = asr_providers.at(name).ToJson(name);
    }
    json["asr_providers"] = providers_json;

    json["push_to_talk"] = push_to_talk;
    json["language"] = language;
    json["prompt"] = prompt;
    json["interim_results"] = interim_results;
    json["punctuation"] = punctuation;
    json["inverse_text_normalization"] = inverse_text_normalization;
    json["max_sentence_silence_ms"] = max_sentence_silence_ms;
    json["customization_id"] = customization_id;
    json["vocabulary_id"] = vocabulary_id;
    return json;
}

nlohmann::ordered_json VoiceConfig::ToJson() const {
    nlohmann::ordered_json json;
    json["capture_device"] = capture_device;
    json["playback_device"] = playback_device;
    json["vad_backend"] = vad_backend;
    json["webrtc_vad_mode"] = webrtc_vad_mode;
    json["vad_rms_dbfs"] = vad_rms_dbfs;
    json["start_confirm_frames"] = start_confirm_frames;
    json["end_silence_ms"] = end_silence_ms;
    json["max_utterance_ms"] = max_utterance_ms;
    json["pre_roll_frames"] = pre_roll_frames;
    json["warmup_discard_frames"] = warmup_discard_frames;
    json["speak_max_chars"] = speak_max_chars;
    json["speak_min_gap_ms"] = speak_min_gap_ms;
    json["max_pending_speech"] = max_pending_speech;
    json["max_pending_asr_jobs"] = max_pending_asr_jobs;
    json["tts_cache_bytes"] = tts_cache_bytes;
    return json;
}

}  // namespace prosophor
