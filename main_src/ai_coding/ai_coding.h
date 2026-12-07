// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <atomic>
#include <string>
#include <vector>
#include "common/noncopyable.h"
#include "common/input_event.h"

namespace prosophor {

/// AiCoding: Terminal UI frontend.
/// Owns the terminal event loop; delegates business logic to AgentEngine.
class AiCoding : public Noncopyable {
 public:
    static AiCoding& GetInstance();

    int Run();
    void Stop();

 private:
    AiCoding() = default;
    ~AiCoding() = default;

    void RegisterCallbacks();
    void HandleInputEvent(const InputEvent& event);
    /// /image add|list|clear|remove 本地命令（附件托盘，随下一条消息发送）
    void HandleImageCommand(const std::vector<std::string>& args);
    /// 发送文本 + 待发图片；模型不支持图片时剥离并提示
    void SendTextWithAttachments(const std::string& text);

    std::string session_id_;
    std::atomic<bool> interrupted_{false};
    std::vector<std::string> pending_images_;
};

}  // namespace prosophor
