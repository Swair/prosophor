// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "providers/asr_tts_provider_factory.h"

#ifdef PROSOPHOR_HAS_AIDVOICE
#include "providers/asr/aidvoice_asr_provider.h"
#include "providers/tts/aidvoice_tts_provider.h"
#endif
#ifdef PROSOPHOR_HAS_SHERPA
#include "providers/asr/sherpa_asr_provider.h"
#include "providers/tts/sherpa_tts_provider.h"
#endif
#ifndef PROSOPHOR_NO_EDGE_TTS
#include "providers/tts/edge_tts_provider.h"
#endif
// 绿豆 TTS 纯 CPU 自包含，所有形态都编译
#include "providers/tts/lvdou_tts_provider.h"
#include "common/log_wrapper.h"

namespace prosophor {

namespace {

#if defined(PROSOPHOR_HAS_AIDVOICE)
constexpr bool has_aidvoice = true;
#else
constexpr bool has_aidvoice = false;
#endif

#if defined(PROSOPHOR_HAS_SHERPA)
constexpr bool has_sherpa = true;
#else
constexpr bool has_sherpa = false;
#endif

// CMake 在 libcurl < 7.86 或终端形态剔除 edge_tts_provider.cc 时定义该宏
#if defined(PROSOPHOR_NO_EDGE_TTS)
constexpr bool has_edge_tts = false;
#else
constexpr bool has_edge_tts = true;
#endif

// 不做任何自动回退：backend 必须由配置显式指定，且对当前构建可用；
// 不可用就报错返回 nullptr，避免“配错了却悄悄用了别的后端”。
}  // namespace

std::vector<std::string> AsrProviderFactory::AvailableBackends() {
    std::vector<std::string> backends;
    if (has_sherpa) backends.push_back("sherpa-onnx");
    if (has_aidvoice) backends.push_back("aidvoice");
    return backends;
}

std::string AsrProviderFactory::EffectiveBackend(const AsrConfig& config) {
    return config.backend_id;
}

std::unique_ptr<AsrProvider> AsrProviderFactory::CreateProvider(
    const AsrConfig& config) {
    const std::string& backend_id = config.backend_id;
    const auto provider_it = config.asr_providers.find(backend_id);
    if (provider_it == config.asr_providers.end()) {
        LOG_ERROR("ASR backend '{}' 未在 asr.asr_providers 中配置（检查 settings.json）",
                  backend_id.empty() ? "（未配置）" : backend_id.c_str());
        return nullptr;
    }
    const AsrProviderConfig& provider_cfg = provider_it->second;
    (void)provider_cfg;   // 无任何 ASR 后端的构建（TUI）只走到下面的报错分支

#ifdef PROSOPHOR_HAS_SHERPA
    // 本地离线后端（SenseVoice）：模型缺失在首次识别时给出明确错误
    if (backend_id == "sherpa-onnx") {
        LOG_INFO("AsrProviderFactory: using local SenseVoice backend -> {}",
                 provider_cfg.model_dir);
        return std::make_unique<SherpaAsrProvider>(config, provider_cfg);
    }
#endif

#ifdef PROSOPHOR_HAS_AIDVOICE
    // 本地 NPU 后端（aidvoice/SenseVoice）：模型目录缺失是配置错误，
    // 响亮报错并返回 nullptr（调用方判空）
    if (backend_id == "aidvoice") {
        if (provider_cfg.model_dir.empty()) {
            LOG_ERROR("ASR backend 'aidvoice' 但 asr_providers.aidvoice.model_dir 未配置");
            return nullptr;
        }
        AidVoiceAsrConfig aidvoice_cfg;
        aidvoice_cfg.model_dir = provider_cfg.model_dir;
        aidvoice_cfg.echo_ms = provider_cfg.echo_ms;
        aidvoice_cfg.timeout_ms = provider_cfg.timeout_ms;
        aidvoice_cfg.reuse_instance = provider_cfg.reuse_instance;
        return std::make_unique<AidVoiceAsrProvider>(aidvoice_cfg);
    }
#endif

    LOG_ERROR("ASR backend '{}' 不可用（请在 settings.json 的 asr.asr_providers 中配置当前构建支持的后端）",
              backend_id.empty() ? "（未配置）" : backend_id.c_str());
    return nullptr;
}

std::vector<std::string> TtsProviderFactory::AvailableBackends() {
    std::vector<std::string> backends;
    if (has_sherpa) backends.push_back("sherpa-onnx");
    if (has_aidvoice) backends.push_back("aidvoice");
    if (has_edge_tts) backends.push_back("edge-tts");
    backends.push_back("lvdou");
    return backends;
}

std::unique_ptr<TtsProvider> TtsProviderFactory::CreateProvider(
    const std::string& backend_id, const TtsProviderConfig& config) {

#ifdef PROSOPHOR_HAS_SHERPA
    if (backend_id == "sherpa-onnx") {
        return std::make_unique<SherpaTtsProvider>(
            config.model_dir, config.speed, config.speaker_id, config.num_threads);
    }
#endif

    if (backend_id == "aidvoice") {
#ifdef PROSOPHOR_HAS_AIDVOICE
        if (config.model_dir.empty()) {
            LOG_ERROR("TTS backend 'aidvoice' 但 tts_providers.aidvoice.model_dir 未配置");
            return nullptr;
        }
        AidVoiceTtsConfig aidvoice_cfg;
        aidvoice_cfg.model_dir = config.model_dir;
        aidvoice_cfg.speed = config.speed;
        aidvoice_cfg.timeout_ms = config.timeout_ms;
        return std::make_unique<AidVoiceTtsProvider>(aidvoice_cfg);
#else
        LOG_ERROR("TTS backend 'aidvoice' 在当前构建不可用");
        return nullptr;
#endif
    }

    if (backend_id == "edge-tts") {
#ifndef PROSOPHOR_NO_EDGE_TTS
        return std::make_unique<EdgeTtsProvider>();
#else
        LOG_ERROR("TTS backend 'edge-tts' 在当前构建不可用(需 libcurl>=7.86 websocket)");
        return nullptr;
#endif
    }

    // 绿豆 TTS：纯 CPU 自包含（模型目录含 .lvd + .zg2u）；preset 模板 + 变声旋钮
    if (backend_id == "lvdou") {
        LvdouVoiceParams voice;   // 默认 = 原声
        if (config.preset == "random" || config.preset == "随机") {
            RandomizeLvdouVoice(voice);
        } else if (!config.preset.empty() && !ApplyLvdouVoicePreset(config.preset, voice)) {
            LOG_WARN("TTS lvdou 未知 preset '{}'（可用：random/lvdou/whisper/robot/child/"
                     "uncle/giant/elf/drama/sleepy/cold/crowd）", config.preset.c_str());
        }
        // 显式旋钮（非默认值）覆盖 preset
        const LvdouVoiceParams defaults;
        if (config.speed != defaults.speed) voice.speed = config.speed;
        if (config.pitch != defaults.pitch) voice.pitch = config.pitch;
        if (config.range != defaults.range) voice.range = config.range;
        if (config.tract != defaults.tract) voice.tract = config.tract;
        if (config.cord != defaults.cord) voice.cord = config.cord;
        if (config.air != defaults.air) voice.air = config.air;
        if (config.shake != defaults.shake) voice.shake = config.shake;
        if (config.crowd != defaults.crowd) voice.crowd = config.crowd;
        return std::make_unique<LvdouTtsProvider>(config.model_dir, voice);
    }

    LOG_ERROR("TTS backend '{}' 不可用（请在 settings.json 的 tts_providers 中配置当前构建支持的后端）",
              backend_id.empty() ? "（未配置）" : backend_id.c_str());
    return nullptr;
}

}  // namespace prosophor
