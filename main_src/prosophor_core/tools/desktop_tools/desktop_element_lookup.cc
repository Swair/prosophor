// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "tools/desktop_tools/desktop_element_lookup.h"

#include <algorithm>
#include <cctype>

#include "tools/desktop_tools/desktop_vision.h"
#include "tools/tool_context.h"

namespace prosophor {
namespace desktop_element_lookup {

namespace {

std::string Lower(std::string text) {
    for (auto& ch : text) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return text;
}

std::string DescribeQuery(const DesktopElementQuery& query) {
    if (!query.name_contains.empty()) return query.name_contains;
    if (!query.name_exact.empty()) return "name:" + query.name_exact;
    if (!query.automation_id.empty()) return "id:" + query.automation_id;
    if (!query.class_name.empty()) return "class:" + query.class_name;
    if (!query.control_type.empty()) return "type:" + query.control_type;
    return "目标元素";
}

bool VisionUsable(std::string& reason) {
    const ToolExecutionContext* context = CurrentToolExecutionContext();
    if (!context) {
        reason = "当前不在 agent 工具回合中";
        return false;
    }
    if (!context->vision_available) {
        reason = context->vision_unavailable_reason.empty()
                     ? "当前模型未声明图像输入"
                     : context->vision_unavailable_reason;
        return false;
    }
    return true;
}

}  // namespace

bool Lookup(const Options& options, DesktopElementInfo& out,
            std::string& source, std::string& error) {
    source.clear();
    error.clear();

    const std::string method = Lower(options.method);
    if (method != "auto" && method != "uia" && method != "vision") {
        error = "method 必须是 auto/uia/vision。";
        return false;
    }

    std::string uia_error;
    auto try_uia = [&]() -> bool {
        if (!PlatformUia::IsSupported()) {
            uia_error = "当前平台不支持 UI Automation";
            return false;
        }
        if (!PlatformUia::Initialize()) {
            uia_error = "UI Automation 初始化失败";
            return false;
        }
        DesktopElementQuery query = options.query;
        const bool found =
            options.timeout_ms > 0
                ? PlatformUia::WaitFor(query, options.timeout_ms, 300, out)
                : PlatformUia::FindFirst(query, out);
        if (!found) uia_error = "UIA 未找到匹配元素";
        return found;
    };

    auto try_vision = [&]() -> bool {
        std::string reason;
        if (!VisionUsable(reason)) {
            error = "视觉定位不可用：" + reason;
            return false;
        }
        desktop_vision::CaptureForVision capture;
        desktop_vision::CaptureTarget capture_target;
        capture_target.window_title = options.window_title;
        capture_target.include_self = options.include_self;
        std::string capture_error;
        if (!desktop_vision::CaptureAndSave(capture_target, capture,
                                            capture_error)) {
            error = capture_error;
            return false;
        }
        const std::string target = options.target_text.empty()
                                       ? DescribeQuery(options.query)
                                       : options.target_text;
        const desktop_vision::VisionElementMatch match =
            desktop_vision::FindElement(capture, target);
        if (!match.found) {
            error = "视觉未找到元素";
            if (!match.reasoning.empty()) error += "：" + match.reasoning;
            return false;
        }
        out = match.element;
        return true;
    };

    if (method == "uia") {
        if (try_uia()) {
            source = "uia";
            return true;
        }
        error = uia_error;
        return false;
    }
    if (method == "vision") {
        if (try_vision()) {
            source = "vision";
            return true;
        }
        return false;
    }

    // auto：UIA 优先；失败且视觉可用时兜底
    if (try_uia()) {
        source = "uia";
        return true;
    }
    std::string vision_reason;
    if (VisionUsable(vision_reason)) {
        if (try_vision()) {
            source = "vision";
            return true;
        }
        error = uia_error + "；" + error;
        return false;
    }
    error = uia_error + "（视觉兜底不可用：" + vision_reason + "）";
    return false;
}

}  // namespace desktop_element_lookup
}  // namespace prosophor
