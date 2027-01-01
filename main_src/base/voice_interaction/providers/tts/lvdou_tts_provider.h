// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

// LvdouTtsProvider：绿豆 TTS 本地推理（89 KB 量化模型 + 芝麻 G2P）
// 纯 CPU、自包含（无第三方依赖），输出 24 kHz 单声道 PCM。
// 推理引擎内嵌（vendored）自上游两个仓库的单文件实现（.cc 内有完整说明）：
//   绿豆 TTS   https://github.com/di404/lvdou-tts
//   芝麻 G2P   https://github.com/di404/zhima-tts
// 注意：两个上游仓库当前没有 LICENSE 文件，商用/分发前需确认授权。

#include <memory>
#include <string>
#include <vector>

#include "providers/tts/tts_provider.h"

namespace prosophor {

/// 绿豆 TTS 变声旋钮（对应上游 web/js/engine.js 的 PLAIN/VOICES 参数；默认值 = 原声）
struct LvdouVoiceParams {
    float speed = 1.0f;   // 语速倍率
    float pitch = 0.0f;   // 音高（半音，±12 = 一个八度）
    float range = 1.0f;   // 语调起伏倍数（0 = 平调/机器人）
    float tract = 1.0f;   // 声道（>1 更细更年轻，<1 更粗）
    float cord = 1.0f;    // 声带音量（0 = 气声/悄悄话）
    float air = 1.0f;     // 气流音量
    float shake = 0.0f;   // 颤抖幅度（半音）
    int crowd = 1;        // 人数（>=2：多声部混音）
};

/// 套用绿豆内置声音模板（id 或中文名：lvdou/绿豆、whisper/悄悄话、robot/机器人、
/// child/小朋友、uncle/大叔、giant/巨人、elf/小精灵、drama/戏精、sleepy/没睡醒、
/// cold/冻僵了、crowd/一群绿豆）。成功返回 true，未知名字返回 false（voice 不变）。
bool ApplyLvdouVoicePreset(const std::string& preset, LvdouVoiceParams& voice);

/// 随机生成一组变声旋钮（preset "random" / 界面的「随机」选项）
void RandomizeLvdouVoice(LvdouVoiceParams& voice);

/// 内置变声预设 id 列表（与 ApplyLvdouVoicePreset 的命名一致；UI 音色下拉用）
const std::vector<std::string>& LvdouPresetIds();

class LvdouTtsProvider final : public TtsProvider {
public:
    /// model_dir：含 .lvd 语音模型与 .zg2u 拼音模型的目录（或单个模型文件路径）
    LvdouTtsProvider(std::string model_dir, LvdouVoiceParams voice);
    ~LvdouTtsProvider() override;

    std::string GetProviderName() const override { return "lvdou"; }

    bool WarmUp(std::string& error) override;

    TtsResponse Synthesize(const TtsRequest& request) override;

private:
    bool EnsureReady(std::string& error);

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace prosophor
