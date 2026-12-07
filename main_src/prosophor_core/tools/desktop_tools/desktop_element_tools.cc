// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
//
// UIA 元素工具：desktop_find_element（元素定位）与 desktop_inspect（元素树）。
// 元素查找统一走 desktop_element_lookup（UIA 优先，视觉兜底）。

#include <algorithm>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "config/config.h"
#include "platform/desktop_capture.h"
#include "platform/desktop_uia.h"
#include "tools/desktop_tools/desktop_element_lookup.h"
#include "tools/desktop_tools/desktop_targets.h"
#include "tools/desktop_tools/desktop_tools.h"
#include "tools/desktop_tools/desktop_vision.h"
#include "tools/tool_registry.h"

namespace prosophor {

namespace {

nlohmann::json MakeSchema(nlohmann::json properties, nlohmann::json required) {
    return {{"type", "object"},
            {"properties", std::move(properties)},
            {"required", std::move(required)}};
}

nlohmann::json Prop(const char* type, const char* description) {
    return {{"type", type}, {"description", description}};
}

std::string TrimLine(std::string text, size_t max_chars) {
    if (text.size() <= max_chars) return text;
    return text.substr(0, max_chars) + "...";
}

std::string FormatTreeLine(const DesktopElementInfo& info, int depth) {
    std::string line(static_cast<size_t>(depth) * 2, ' ');
    line += "[" + info.control_type + "]";
    if (!info.name.empty()) line += " \"" + TrimLine(info.name, 60) + "\"";
    if (!info.automation_id.empty()) line += " id=" + TrimLine(info.automation_id, 40);
    if (!info.class_name.empty()) line += " class=" + TrimLine(info.class_name, 40);
    if (!info.visible) line += " [隐藏]";
    if (info.focused) line += " [焦点]";
    if (!info.value.empty()) line += " 值=\"" + TrimLine(info.value, 40) + "\"";
    line += " @(" + std::to_string(info.rect.left) + "," +
            std::to_string(info.rect.top) + ") " +
            std::to_string(info.rect.width) + "x" +
            std::to_string(info.rect.height);
    return TrimLine(line, 160);
}

struct TreeFormatState {
    std::string out;
    size_t max_chars = 12000;
    bool truncated = false;
};

void AppendTreeNode(const DesktopElementNode& node, int depth,
                    TreeFormatState& state) {
    if (state.truncated) return;
    const std::string line = FormatTreeLine(node.info, depth) + "\n";
    if (state.out.size() + line.size() > state.max_chars) {
        state.truncated = true;
        return;
    }
    state.out += line;
    for (const auto& child : node.children) {
        AppendTreeNode(child, depth + 1, state);
        if (state.truncated) return;
    }
}

DesktopElementQuery BuildElementQuery(const desktop_targets::ParsedTarget& parsed,
                                      const std::string& window_title,
                                      bool include_self) {
    DesktopElementQuery query = parsed.query;
    query.visible_only = true;
    query.exclude_process_id =
        include_self ? 0 : PlatformDesktop::CurrentProcessId();
    query.timeout_ms =
        ProsophorConfig::GetInstance().desktop.uia_timeout_seconds * 1000;
    if (!window_title.empty()) {
        DesktopWindowInfo window;
        if (!PlatformDesktop::FindWindowByTitleFuzzy(window_title, window)) {
            throw std::runtime_error(
                "未找到窗口: " + window_title +
                "。可用 desktop_window list 查看当前所有窗口。");
        }
        query.root_handle = window.handle;
    }
    return query;
}

}  // namespace

void RegisterDesktopElementTools(ToolRegistry& registry) {
    if (!PlatformUia::IsSupported()) return;

    // ── desktop_find_element ──────────────────────────────────────────────
    registry.RegisterTool(
        "desktop_find_element",
        "查找桌面 UI 元素并返回其位置（桌面坐标）与中心点。"
        "target 支持 \"name:保存\" / \"id:btnSave\" / \"type:Button\" / "
        "\"class:Edit\" 或自然语言描述；method=auto 时 UIA 优先、视觉兜底。",
        MakeSchema({{"target", Prop("string", "元素描述（name:/id:/type:/class:/自然语言）")},
                    {"window_title", Prop("string", "限定窗口（标题模糊匹配，可选）")},
                    {"method", {{"type", "string"},
                                {"enum", {"auto", "uia", "vision"}},
                                {"description", "定位方式，默认 auto"}}},
                    {"timeout", Prop("integer", "等待秒数（默认 0=立即查找，范围 0~120）")},
                    {"include_self", Prop("boolean", "是否包含本应用窗口（默认 false）")}},
                   nlohmann::json::array({"target"})),
        [](const nlohmann::json& params) {
            const std::string target = params.value("target", "");
            desktop_targets::ParsedTarget parsed;
            std::string parse_error;
            if (!desktop_targets::ParseTarget(target, false, parsed, parse_error)) {
                throw std::runtime_error(parse_error);
            }

            desktop_element_lookup::Options options;
            options.query = BuildElementQuery(parsed,
                                              params.value("window_title", ""),
                                              params.value("include_self", false));
            options.method = params.value("method", "auto");
            options.timeout_ms =
                std::clamp(params.value("timeout", 0), 0, 120) * 1000;
            options.target_text = target;
            options.window_title = params.value("window_title", "");
            options.include_self = params.value("include_self", false);

            DesktopElementInfo element;
            std::string source;
            std::string error;
            if (!desktop_element_lookup::Lookup(options, element, source, error)) {
                if (options.method == "vision") {
                    throw std::runtime_error(error);
                }
                return "未找到元素: " + target + "（" + error + "）";
            }
            return desktop_targets::FormatElement(element, source);
        });

    // ── desktop_inspect ───────────────────────────────────────────────────
    registry.RegisterTool(
        "desktop_inspect",
        "输出指定窗口（默认前台窗口）的 UI Automation 元素树，"
        "用于了解界面结构后再 desktop_find_element / desktop_click 元素。",
        MakeSchema({{"window_title", Prop("string", "窗口标题（模糊匹配；空=前台窗口）")},
                    {"depth", Prop("integer", "树深度（默认 2，范围 1~6）")},
                    {"include_invisible", Prop("boolean", "是否包含不可见元素（默认 false）")},
                    {"max_nodes", Prop("integer", "节点上限（默认 300，范围 20~2000）")}},
                   nlohmann::json::array()),
        [](const nlohmann::json& params) {
            if (!PlatformUia::Initialize()) {
                throw std::runtime_error("UI Automation 初始化失败。");
            }
            const std::string window_title = params.value("window_title", "");
            const int depth = std::clamp(params.value("depth", 2), 1, 6);
            const bool include_invisible =
                params.value("include_invisible", false);
            const int max_nodes =
                std::clamp(params.value("max_nodes", 300), 20, 2000);

            DesktopWindowInfo window;
            std::string root_label;
            intptr_t root_handle = 0;
            if (!window_title.empty()) {
                if (!PlatformDesktop::FindWindowByTitleFuzzy(window_title, window)) {
                    throw std::runtime_error("未找到窗口: " + window_title);
                }
                root_handle = window.handle;
                root_label = "窗口: \"" + window.title + "\"";
            } else if (PlatformDesktop::FindWindowByTitleFuzzy("", window)) {
                root_handle = window.handle;
                root_label = "前台窗口: \"" + window.title + "\"";
            } else {
                root_label = "桌面根";
            }

            DesktopElementNode root;
            bool truncated = false;
            if (!PlatformUia::GetElementTree(root_handle, depth, include_invisible,
                                             max_nodes, root, truncated)) {
                throw std::runtime_error("读取元素树失败（UIA 不可用或窗口已关闭）。");
            }

            TreeFormatState state;
            AppendTreeNode(root, 0, state);
            std::string out = root_label;
            if (root_handle != 0) {
                char handle_text[32] = {};
                std::snprintf(handle_text, sizeof(handle_text), "0x%08llX",
                              static_cast<unsigned long long>(root_handle));
                out += " handle=";
                out += handle_text;
            }
            out += "（depth=" + std::to_string(depth) + "）：\n" + state.out;
            if (truncated || state.truncated) {
                out += "... [截断: 达到节点/深度/字符上限]\n";
            }
            return out;
        });

    // ── desktop_ocr ───────────────────────────────────────────────────────
    registry.RegisterTool(
        "desktop_ocr",
        "提取屏幕/窗口/区域中的可见文字（视觉模型 OCR）。"
        "include_boxes=true 时附带每行文字的桌面坐标框。",
        MakeSchema({{"window_title", Prop("string", "识别窗口（标题模糊匹配，可选）")},
                    {"monitor", Prop("integer", "显示器序号（默认 0=全部）")},
                    {"region", {{"type", "object"},
                                {"description", "识别区域 {x,y,width,height}（桌面坐标）"},
                                {"properties", {{"x", Prop("integer", "left")},
                                                {"y", Prop("integer", "top")},
                                                {"width", Prop("integer", "宽")},
                                                {"height", Prop("integer", "高")}}},
                                {"required", {"x", "y", "width", "height"}}}},
                    {"include_self", Prop("boolean", "是否包含本应用窗口（默认 false）")},
                    {"include_boxes", Prop("boolean", "是否输出每行坐标（默认 false）")},
                    {"max_chars", Prop("integer", "文本上限（默认 4000，范围 200~20000）")}},
                   nlohmann::json::array()),
        [](const nlohmann::json& params) {
            desktop_vision::CaptureTarget target;
            target.window_title = params.value("window_title", "");
            target.monitor_index = params.value("monitor", 0);
            target.include_self = params.value("include_self", false);
            if (params.contains("region") && params["region"].is_object()) {
                const auto& region = params["region"];
                target.has_region = true;
                target.region.left = region.value("x", 0);
                target.region.top = region.value("y", 0);
                target.region.width = region.value("width", 0);
                target.region.height = region.value("height", 0);
            }
            const bool include_boxes = params.value("include_boxes", false);
            const int max_chars =
                std::clamp(params.value("max_chars", 4000), 200, 20000);

            desktop_vision::CaptureForVision capture;
            std::string error;
            if (!desktop_vision::CaptureAndSave(target, capture, error)) {
                throw std::runtime_error(error);
            }
            const desktop_vision::OcrResult result =
                desktop_vision::ExtractText(capture, include_boxes, max_chars);
            std::string out = "识别文本:\n" + result.text;
            if (include_boxes && !result.lines.empty()) {
                out += "\n\n文本行坐标(桌面坐标):\n";
                for (const auto& line : result.lines) {
                    out += "  \"" + TrimLine(line.first, 80) + "\" @ " +
                           std::to_string(line.second.left) + "," +
                           std::to_string(line.second.top) + " " +
                           std::to_string(line.second.width) + "x" +
                           std::to_string(line.second.height) + "\n";
                }
            }
            return out;
        });
}

}  // namespace prosophor
