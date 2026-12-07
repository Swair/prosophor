// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "core/vision_service.h"

#include <stdexcept>
#include <utility>

#include "common/log_wrapper.h"
#include "config/config.h"
#include "core/agent_session.h"

namespace prosophor {

VisionCapability QueryVisionCapability(const AgentSession& session) {
    VisionCapability capability;
    auto provider = session.GetProvider();
    if (!provider) {
        capability.reason = "provider 未初始化";
        return capability;
    }
    if (!provider->SupportsImageTransport()) {
        capability.reason = "当前 provider 无图片传输通道（进程内 llamacpp 未接 mtmd）";
        return capability;
    }
    if (provider->HasVisionConfig()) {
        capability.available = true;
        return capability;
    }

    const AgentRole* role = session.GetRole();
    if (!role) {
        capability.reason = "会话未绑定角色，无法确认模型视觉能力";
        return capability;
    }
    const std::string provider_name =
        role->provider_prot.empty() ? provider->GetProviderName() : role->provider_prot;
    if (role->model.empty()) {
        capability.reason = "会话未解析出模型名，无法确认视觉能力";
        return capability;
    }
    if (ProsophorConfig::GetInstance().ModelSupportsImageInput(provider_name,
                                                               role->model)) {
        capability.available = true;
        return capability;
    }
    capability.reason = "模型 " + provider_name + "/" + role->model + " 未声明图像输入";
    return capability;
}

std::string AnalyzeImages(AgentSession& session, const ToolVisionRequest& request) {
    const VisionCapability capability = QueryVisionCapability(session);
    if (!capability.available) {
        throw std::runtime_error("视觉分析不可用：" + capability.reason);
    }
    if (request.image_paths.empty()) {
        throw std::runtime_error("视觉分析请求缺少图片路径。");
    }

    auto provider = session.GetProvider();
    const AgentRole* role = session.GetRole();
    if (!provider) throw std::runtime_error("视觉分析失败：provider 未初始化");

    ChatRequest chat_request;
    chat_request.model = role ? role->model : "";
    chat_request.base_url = session.GetBaseUrl();
    chat_request.api_key = session.GetApiKey();
    chat_request.timeout = session.GetTimeout() > 0 ? session.GetTimeout() : 60;
    chat_request.max_tokens = request.max_tokens;
    chat_request.temperature = request.temperature;
    chat_request.stream = false;
    chat_request.thinking = false;
    chat_request.tool_choice_auto = false;
    chat_request.agent_chat = false;

    MessageSchema message;
    message.role = "user";
    for (const auto& path : request.image_paths) {
        message.AddImageContent(path);
    }
    if (!request.prompt.empty()) {
        message.AddTextContent(request.prompt);
    }
    chat_request.messages.push_back(std::move(message));

    const ChatResponse response = provider->Chat(chat_request);
    if (!response.error_msg.empty()) {
        throw std::runtime_error("视觉分析失败: " + response.error_msg);
    }
    if (response.content_text.empty()) {
        throw std::runtime_error("视觉分析返回空结果（模型可能不支持图片输入）。");
    }
    return response.content_text;
}

ToolExecutionContext BuildToolExecutionContext(AgentSession& session) {
    ToolExecutionContext context;
    context.session_id = session.GetSessionId();

    const VisionCapability capability = QueryVisionCapability(session);
    context.vision_available = capability.available;
    context.vision_unavailable_reason = capability.reason;
    if (capability.available) {
        // 工具执行是同步的；会话在工具执行期间保证存活。
        context.analyze_image = [&session](const ToolVisionRequest& request) {
            return AnalyzeImages(session, request);
        };
    }
    return context;
}

}  // namespace prosophor
