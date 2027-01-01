// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "virtual_sprite/voice_engine.h"

#include "prosophor_core/public/config.h"
#include "common/log_wrapper.h"
#include "media/audio/voice_channel.h"
#include "providers/asr_tts_provider_factory.h"
#include "virtual_sprite/media_engine_audio_output.h"
#include "voice_interaction/voice_interaction.h"

namespace prosophor {

VoiceEngine& VoiceEngine::GetInstance() {
    static VoiceEngine instance;
    return instance;
}

VoiceEngine::VoiceEngine() {
    const auto& config = ProsophorConfig::GetInstance();

    voice::VoiceInteractionConfig interaction_config;
    interaction_config.asr = config.asr;
    interaction_config.tts = config.tts;
    interaction_config.voice = config.voice;

    // 本地 ASR（sherpa-onnx/aidvoice）每句都要跑一次完整推理，interim 会按增量
    // 反复重跑整句，CPU/延迟不可接受；HTTP 后端保持边说边出。
    const std::string asr_backend =
        AsrProviderFactory::EffectiveBackend(config.asr);
    const bool local_asr =
        asr_backend == "sherpa-onnx" || asr_backend == "aidvoice";

    // 保留虚精灵旧状态机参数：WebRTC VAD、20 帧收句、无最短句/峰值闸、
    // final 不因上一句在飞而丢弃
    interaction_config.tuning.frame_samples = 480;
    interaction_config.tuning.start_confirm_frames = 3;
    interaction_config.tuning.end_silence_frames = 20;
    interaction_config.tuning.max_utterance_frames = 0;
    interaction_config.tuning.pre_roll_frames = 5;
    interaction_config.tuning.min_utterance_frames = 0;
    interaction_config.tuning.min_peak = 0;
    // 短噪声（点击/环境声）会被 WebRTC VAD 起判 3 帧，SenseVoice 对这类
    // 90ms 有声 + 大面积静音的片段会幻觉出 "Yeah."/"。"；要求至少 180ms
    // 的有效有声帧才送识别。
    interaction_config.tuning.min_voiced_frames = 6;
    interaction_config.tuning.drop_utterance_if_asr_busy = false;
    interaction_config.tuning.emit_interim = !local_asr;
    interaction_config.tuning.interim_voiced_frames = 10;
    interaction_config.tuning.interim_silence_flush_frames = 3;
    interaction_config.tuning.interim_max_silence_frames = 3;

    interaction_config.warmup_providers = false;   // 桌面端不做模型预热
    interaction_config.require_providers = false;
    interaction_config.sanitize_tts_text = true;
    interaction_config.default_webrtc_vad = true;   // auto -> WebRTC（桌面默认）
    interaction_config.tts_cache_bytes = config.voice.tts_cache_bytes;

    interaction_ = std::make_unique<voice::VoiceInteraction>();
    std::string error;
    if (!interaction_->Init(interaction_config, /*vad=*/nullptr,
                            /*audio_input=*/nullptr,
                            std::make_unique<voice::MediaEngineAudioOutput>(),
                            error)) {
        LOG_ERROR("[VoiceEngine] 初始化失败: {}", error.c_str());
        interaction_.reset();
        return;
    }
    interaction_->Start();
    applied_tts_sig_ = config.tts.ToJson().dump();   // 已按此配置 Init，无需立即重载
}

VoiceEngine::~VoiceEngine() {
    if (interaction_) {
        interaction_->Stop();
    }
    media_engine::VoiceChannel::GetInstance().Stop();
}

std::string VoiceEngine::PollAsrLatest() {
    std::string latest;
    if (interaction_ != nullptr) {
        interaction_->PollAsrLatest(latest);
    }
    return latest;
}

void VoiceEngine::StartCapture() {
    if (interaction_) {
        interaction_->ResetUtterance();
    }
    media_engine::VoiceChannel::GetInstance().InitCapture(
        [this](const int16_t* data, size_t n) {
            if (n != 480 || interaction_ == nullptr) {
                return;
            }
            // VoiceChannel 没有硬件闭麦；播报期直接丢帧，避免自听
            if (!interaction_->IsSpeaking()) {
                interaction_->FeedFrame(data, n);
            }
        });
}

void VoiceEngine::StopCapture() {
    media_engine::VoiceChannel::GetInstance().EnableCapture(false);
}

void VoiceEngine::SyncTtsConfig() {
    const auto& tts = ProsophorConfig::GetInstance().tts;
    std::string signature = tts.ToJson().dump();
    if (signature == applied_tts_sig_) return;
    applied_tts_sig_ = std::move(signature);
    interaction_->ReloadTts(tts);
}

void VoiceEngine::Speak(const std::string& text,
                         const std::string& backend_id,
                         const std::string& voice,
                         const std::string& style) {
    if (voice == "none" || interaction_ == nullptr) {
        return;  // skip TTS for roles that don't need it
    }
    SyncTtsConfig();   // 面板里改的默认后端 / 变声参数热生效
    interaction_->Speak(voice::SpeechRequest{text, voice, backend_id, style});
}

}  // namespace prosophor
