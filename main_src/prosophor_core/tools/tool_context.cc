// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "tools/tool_context.h"

#include <stdexcept>
#include <utility>

namespace prosophor {

namespace {

thread_local std::vector<ToolExecutionContext> g_tool_context_stack;

}  // namespace

ScopedToolExecutionContext::ScopedToolExecutionContext(ToolExecutionContext context) {
    g_tool_context_stack.push_back(std::move(context));
    pushed_ = true;
}

ScopedToolExecutionContext::~ScopedToolExecutionContext() {
    if (pushed_ && !g_tool_context_stack.empty()) {
        g_tool_context_stack.pop_back();
    }
}

const ToolExecutionContext* CurrentToolExecutionContext() {
    if (g_tool_context_stack.empty()) return nullptr;
    return &g_tool_context_stack.back();
}

std::string CurrentToolSessionId() {
    const ToolExecutionContext* context = CurrentToolExecutionContext();
    return context ? context->session_id : std::string{};
}

std::string RunToolVisionAnalysis(const ToolVisionRequest& request) {
    const ToolExecutionContext* context = CurrentToolExecutionContext();
    if (!context) {
        throw std::runtime_error(
            "当前不在 agent 工具回合中，无法进行视觉分析（缺少会话上下文）。");
    }
    if (!context->vision_available || !context->analyze_image) {
        std::string reason = context->vision_unavailable_reason;
        if (reason.empty()) reason = "当前模型未声明图像输入";
        throw std::runtime_error(
            "当前模型不支持图片输入，无法进行视觉分析：" + reason +
            "。请在 设置→LLM 提供商→模型 勾选“图像输入”，或改用支持视觉的模型。");
    }
    return context->analyze_image(request);
}

}  // namespace prosophor
