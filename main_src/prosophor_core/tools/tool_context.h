// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace prosophor {

/// 工具发起的二次视觉分析请求（截图 analyze / OCR / vision 定位共用）。
struct ToolVisionRequest {
    std::vector<std::string> image_paths;  // 通常为一张本地 PNG
    std::string prompt;
    int max_tokens = 1024;
    double temperature = 0.1;
};

/// 一次工具回合的执行上下文：工具执行器默认只有 JSON 参数，
/// 需要会话信息（截图坐标归属、视觉能力）时从这里取。
struct ToolExecutionContext {
    std::string session_id;
    bool vision_available = false;
    std::string vision_unavailable_reason;
    /// 由 AgentCore 注入，内部走当前会话 provider 的一次性 Chat 调用。
    std::function<std::string(const ToolVisionRequest&)> analyze_image;
};

/// thread-local 压栈，工具执行期间生效；与 pending tool images 同机制。
class ScopedToolExecutionContext {
public:
    explicit ScopedToolExecutionContext(ToolExecutionContext context);
    ~ScopedToolExecutionContext();

    ScopedToolExecutionContext(const ScopedToolExecutionContext&) = delete;
    ScopedToolExecutionContext& operator=(const ScopedToolExecutionContext&) = delete;

private:
    bool pushed_ = false;
};

/// 当前线程是否处在 agent 工具回合中；不在时返回 nullptr。
const ToolExecutionContext* CurrentToolExecutionContext();

/// 当前工具回合的会话 id（不在回合中返回空字符串）。
std::string CurrentToolSessionId();

/// 调用当前回合注入的视觉回调；不可用时抛 std::runtime_error（含可操作提示）。
std::string RunToolVisionAnalysis(const ToolVisionRequest& request);

}  // namespace prosophor
