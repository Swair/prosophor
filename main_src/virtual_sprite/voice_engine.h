// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "common/noncopyable.h"

#include <memory>
#include <string>

namespace prosophor {

namespace voice {
class VoiceInteraction;
}  // namespace voice

/// VoiceEngine: SDL 形态的语音门面。
///
/// 实际编排在 voice_interaction::VoiceInteraction：
///   - VAD：vad::WebRtcVad（WebRTC 算法在 rtc_wrapper/rtc）
///   - 播放：MediaEngineAudioOutput（下混/重采样到 16k → VoiceChannel）
///   - 采集：media_engine::VoiceChannel 回调直接 FeedFrame
///   - provider 在 Init 时按配置创建（桌面端不做模型预热）
class VoiceEngine : public Noncopyable {
public:
    static VoiceEngine& GetInstance();
    ~VoiceEngine();

    /// Poll for the latest transcription result (interim or final, thread-safe).
    std::string PollAsrLatest();

    // ── Audio Capture (mic) — delegates to VoiceChannel ──
    void StartCapture();
    void StopCapture();

    // ── Audio Playback (TTS → VoiceChannel → AudioStreamer) ──
    /// backend_id/voice 为空 = 用配置默认（settings.tts.default_backend_id / provider 默认 voice）
    /// style：空 = 正常朗读；"sing" = 唱歌 / "rap" = 说唱（lvdou）
    void Speak(const std::string& text,
               const std::string& backend_id = "",
               const std::string& voice = "",
               const std::string& style = "");

private:
    VoiceEngine();

    /// 设置面板改了 TTS 配置（默认后端 / 变声参数…）后热生效：
    /// 与上次应用的配置签名比对，有变化就重载 provider 池
    void SyncTtsConfig();

    std::unique_ptr<voice::VoiceInteraction> interaction_;
    std::string applied_tts_sig_;
};

}  // namespace prosophor
