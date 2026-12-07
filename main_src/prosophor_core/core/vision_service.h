// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

#include "tools/tool_context.h"

namespace prosophor {

class AgentSession;

/// 当前会话模型是否接受图像输入（provider 传输能力 + 模型声明）。
struct VisionCapability {
    bool available = false;
    std::string reason;  // 不可用时的可操作原因
};

VisionCapability QueryVisionCapability(const AgentSession& session);

/// 一次性视觉分析：单条 user 消息（图片 + prompt）直接调用 provider->Chat，
/// 无工具、无思考、不写会话历史 —— 结构上不会触发工具递归。
std::string AnalyzeImages(AgentSession& session, const ToolVisionRequest& request);

/// 组装工具执行上下文（AgentCore 在每次工具调用前压栈）。
ToolExecutionContext BuildToolExecutionContext(AgentSession& session);

}  // namespace prosophor
