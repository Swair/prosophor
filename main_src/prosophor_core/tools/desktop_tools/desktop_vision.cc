// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
//
// 桌面视觉辅助：抓帧 + 提示词 + 宽松 JSON 解析。
// 真正的模型调用走 ToolRegistry/AgentCore 注入的视觉回调（RunToolVisionAnalysis），
// 本文件不含代理器逻辑，避免工具层直接依赖 provider。

#include "tools/desktop_tools/desktop_vision.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "common/time_wrapper.h"
#include "config/config.h"
#include "tools/desktop_tools/desktop_internal.h"
#include "tools/tool_context.h"

namespace prosophor {
namespace desktop_vision {

namespace {

std::string Truncate(const std::string& text, size_t max_chars) {
    if (text.size() <= max_chars) return text;
    return text.substr(0, max_chars) + "...";
}

std::string ExtractJsonBlock(const std::string& raw) {
    const size_t json_fence = raw.find("```json");
    if (json_fence != std::string::npos) {
        const size_t begin = json_fence + 7;
        const size_t end = raw.find("```", begin);
        if (end != std::string::npos) return raw.substr(begin, end - begin);
    }
    const size_t fence = raw.find("```");
    if (fence != std::string::npos) {
        const size_t begin = raw.find('\n', fence);
        if (begin != std::string::npos) {
            const size_t end = raw.find("```", begin + 1);
            if (end != std::string::npos) return raw.substr(begin + 1, end - begin - 1);
        }
    }
    const size_t first = raw.find('{');
    const size_t last = raw.rfind('}');
    if (first != std::string::npos && last != std::string::npos && last > first) {
        return raw.substr(first, last - first + 1);
    }
    return raw;
}

bool ParseJsonLoose(const std::string& raw, nlohmann::json& out) {
    try {
        out = nlohmann::json::parse(ExtractJsonBlock(raw));
        return true;
    } catch (const std::exception&) {
    }
    try {
        out = nlohmann::json::parse(raw);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool BboxToDesktop(const nlohmann::json& bbox, const DesktopImageLayout& layout,
                   DesktopRect& out) {
    if (!bbox.is_array() || bbox.size() != 4) return false;
    try {
        double x = bbox[0].get<double>();
        double y = bbox[1].get<double>();
        double width = bbox[2].get<double>();
        double height = bbox[3].get<double>();
        if (width <= 0.0 || height <= 0.0) return false;
        x = std::clamp(x, 0.0, static_cast<double>(layout.saved_width - 1));
        y = std::clamp(y, 0.0, static_cast<double>(layout.saved_height - 1));
        const double right =
            std::clamp(x + width, x + 1.0, static_cast<double>(layout.saved_width));
        const double bottom =
            std::clamp(y + height, y + 1.0, static_cast<double>(layout.saved_height));

        int left = 0;
        int top = 0;
        int right_desktop = 0;
        int bottom_desktop = 0;
        if (!layout.ImageToDesktop(x, y, left, top)) return false;
        if (!layout.ImageToDesktop(right, bottom, right_desktop, bottom_desktop)) {
            return false;
        }
        out.left = left;
        out.top = top;
        out.width = std::max(1, right_desktop - left);
        out.height = std::max(1, bottom_desktop - top);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::string FindPrompt(const CaptureForVision& capture, const std::string& target) {
    return "你是一个桌面 UI 定位助手。图像尺寸为 " +
           std::to_string(capture.layout.saved_width) + "x" +
           std::to_string(capture.layout.saved_height) +
           " 像素（图像坐标原点在左上角）。\n"
           "请在图中找到用户描述的目标：" + target + "\n"
           "只输出一个 JSON 对象（不要其他文字）：\n"
           "{\"found\": true 或 false, \"bbox\": [x, y, w, h], "
           "\"name\": \"目标上的可见文字\", \"control_type\": \"Button/Edit/MenuItem 等\", "
           "\"reasoning\": \"一句话说明\"}\n"
           "bbox 使用图像像素坐标；找不到时 found=false、bbox=[0,0,0,0]。";
}

std::string AnalyzePrompt(const CaptureForVision& capture, const std::string& query) {
    std::string prompt =
        "你是桌面视觉分析助手。图像尺寸为 " +
        std::to_string(capture.layout.saved_width) + "x" +
        std::to_string(capture.layout.saved_height) + " 像素。\n";
    if (query.empty()) {
        prompt +=
            "请概述屏幕内容、当前前台应用与可操作控件。只输出 JSON："
            "{\"answer\":\"...\",\"summary\":\"...\"}";
    } else {
        prompt += "请分析截图并回答：" + query +
                  "\n只输出 JSON：{\"answer\":\"...\",\"summary\":\"...\"}";
    }
    return prompt;
}

std::string OcrPrompt(const CaptureForVision& capture) {
    return "请提取图像中的所有可见文字。图像尺寸为 " +
           std::to_string(capture.layout.saved_width) + "x" +
           std::to_string(capture.layout.saved_height) +
           " 像素（图像坐标原点在左上角）。\n"
           "只输出 JSON：{\"text\":\"按阅读顺序合并的文本\", "
           "\"lines\":[{\"text\":\"...\",\"bbox\":[x,y,w,h]}]}。不要解释。";
}

ToolVisionRequest MakeRequest(const CaptureForVision& capture,
                              const std::string& prompt, int max_tokens) {
    ToolVisionRequest request;
    request.image_paths.push_back(capture.path.string());
    request.prompt = prompt;
    request.max_tokens = max_tokens;
    request.temperature = 0.1;
    return request;
}

}  // namespace

bool CaptureAndSave(const CaptureTarget& target, CaptureForVision& out,
                    std::string& error) {
    error.clear();
    out = {};
    DesktopCaptureOptions options;
    options.exclude_self =
        ProsophorConfig::GetInstance().desktop.exclude_self_window &&
        !target.include_self;

    {
        std::lock_guard<std::recursive_mutex> lock(desktop_internal::Mutex());
        if (!target.window_title.empty()) {
            DesktopWindowInfo window;
            if (!PlatformDesktop::FindWindowByTitleFuzzy(target.window_title, window)) {
                error = "未找到窗口: " + target.window_title;
                return false;
            }
            if (window.minimized) {
                error = "窗口已最小化: " + window.title;
                return false;
            }
            if (!PlatformDesktop::CaptureWindow(window.handle, out.capture, options)) {
                error = "窗口截图失败: " + window.title;
                return false;
            }
        } else if (target.has_region) {
            if (target.region.width <= 0 || target.region.height <= 0) {
                error = "region 的 width/height 必须大于 0。";
                return false;
            }
            if (!PlatformDesktop::CaptureRegion(target.region, out.capture, options)) {
                error = "区域截图失败。";
                return false;
            }
        } else if (target.monitor_index > 0) {
            if (!PlatformDesktop::CaptureMonitor(target.monitor_index, out.capture,
                                                 options)) {
                error = "显示器截图失败: monitor=" +
                        std::to_string(target.monitor_index);
                return false;
            }
        } else if (!PlatformDesktop::CaptureScreen(out.capture, options)) {
            error = "桌面截图失败（可能运行在没有交互桌面的会话中）。";
            return false;
        }
    }

    const DesktopConfig& config = ProsophorConfig::GetInstance().desktop;
    const std::filesystem::path directory =
        ProsophorConfig::BaseDir() / "desktop" / "cache";
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);

    const std::string timestamp = SystemClock::FormatCurrentTime("%Y%m%d_%H%M%S");
    const int64_t millis = SystemClock::GetCurrentTimeMillis() % 1000;
    out.path = directory / ("vision_" + timestamp + "_" + std::to_string(millis) + ".png");
    if (!PlatformDesktop::SaveCaptureToPng(out.capture, out.path.string(),
                                           config.max_image_width,
                                           config.max_image_height, out.layout)) {
        error = "视觉截图保存失败: " + out.path.string();
        return false;
    }
    return true;
}

VisionElementMatch FindElement(const CaptureForVision& capture,
                               const std::string& target) {
    VisionElementMatch match;
    const std::string raw = RunToolVisionAnalysis(
        MakeRequest(capture, FindPrompt(capture, target), 512));

    nlohmann::json json;
    if (!ParseJsonLoose(raw, json) || !json.is_object()) {
        match.reasoning = "视觉返回无法解析: " + Truncate(raw, 200);
        return match;
    }
    try {
        match.found = json.value("found", false);
        match.reasoning = json.value("reasoning", "");
        if (!match.found) return match;

        DesktopRect rect;
        if (!json.contains("bbox") ||
            !BboxToDesktop(json["bbox"], capture.layout, rect)) {
            match.found = false;
            match.reasoning = "视觉返回的 bbox 无效";
            return match;
        }
        match.element.rect = rect;
        match.element.name = json.value("name", "");
        match.element.control_type = json.value("control_type", "Unknown");
        match.element.visible = true;
        match.element.enabled = true;
    } catch (const std::exception&) {
        match.found = false;
        match.reasoning = "视觉 JSON 字段解析失败";
    }
    return match;
}

std::string Analyze(const CaptureForVision& capture, const std::string& query) {
    const std::string raw = RunToolVisionAnalysis(
        MakeRequest(capture, AnalyzePrompt(capture, query), 1024));
    nlohmann::json json;
    if (ParseJsonLoose(raw, json) && json.is_object()) {
        try {
            std::string answer = json.value("answer", "");
            if (answer.empty()) answer = json.value("summary", "");
            if (!answer.empty()) return answer;
        } catch (const std::exception&) {
        }
    }
    return raw;
}

OcrResult ExtractText(const CaptureForVision& capture, bool include_boxes,
                      int max_chars) {
    OcrResult result;
    const std::string raw = RunToolVisionAnalysis(
        MakeRequest(capture, OcrPrompt(capture), 2048));

    nlohmann::json json;
    if (!ParseJsonLoose(raw, json) || !json.is_object()) {
        result.text = Truncate(raw, static_cast<size_t>(std::max(200, max_chars)));
        return result;
    }
    try {
        result.text = json.value("text", "");
        if (include_boxes && json.contains("lines") && json["lines"].is_array()) {
            for (const auto& line : json["lines"]) {
                if (!line.is_object()) continue;
                DesktopRect rect;
                if (!line.contains("bbox") ||
                    !BboxToDesktop(line["bbox"], capture.layout, rect)) {
                    continue;
                }
                result.lines.emplace_back(line.value("text", ""), rect);
            }
        }
    } catch (const std::exception&) {
        result.lines.clear();
    }
    if (result.text.empty()) result.text = raw;
    if (static_cast<int>(result.text.size()) > max_chars) {
        result.text = result.text.substr(0, static_cast<size_t>(max_chars)) + "...";
    }
    return result;
}

}  // namespace desktop_vision
}  // namespace prosophor
