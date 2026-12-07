// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
//
// 桌面自动化工具（参考 openakita tools/desktop 的工具面）：
// 截图 / 点击（坐标或元素）/ 文本输入 / 组合键 / 滚动 / 拖拽 / 窗口管理 /
// 等待（窗口或元素）/ 批量操作。
// 是否调用完全由 agent 决定；不提供后台持续监控。
// 截图会经 ToolRegistry 挂载到工具结果，AgentCore 对视觉模型注入 image 块。
//
// 坐标契约：截图 PNG 可能被等比缩小，desktop_screenshot 会返回实际图像尺寸、
// 缩放与 screenshot_id；desktop_click/scroll/drag 支持 coordinate_space="image"
// 按图像像素换算，默认仍使用桌面坐标。

#include "tools/desktop_tools/desktop_tools.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <nlohmann/json.hpp>

#include "common/file_utils.h"
#include "common/log_wrapper.h"
#include "common/time_wrapper.h"
#include "config/config.h"
#include "platform/desktop_capture.h"
#include "platform/desktop_uia.h"
#include "tools/desktop_tools/desktop_coords.h"
#include "tools/desktop_tools/desktop_element_lookup.h"
#include "tools/desktop_tools/desktop_internal.h"
#include "tools/desktop_tools/desktop_keys.h"
#include "tools/desktop_tools/desktop_targets.h"
#include "tools/desktop_tools/desktop_vision.h"
#include "tools/tool_context.h"
#include "tools/tool_registry.h"

namespace prosophor {

namespace desktop_internal {

std::recursive_mutex& Mutex() {
    static std::recursive_mutex instance;
    return instance;
}

bool VisionAvailable() {
    const ToolExecutionContext* context = CurrentToolExecutionContext();
    return context != nullptr && context->vision_available;
}

}  // namespace desktop_internal

namespace {

nlohmann::json MakeSchema(nlohmann::json properties, nlohmann::json required) {
    return {{"type", "object"},
            {"properties", std::move(properties)},
            {"required", std::move(required)}};
}

nlohmann::json Prop(const char* type, const char* description) {
    return {{"type", type}, {"description", description}};
}

/// 批量操作可复用的动作实现（与单个工具注册的 lambda 是同一份）。
std::unordered_map<std::string, std::function<std::string(const nlohmann::json&)>>
    g_action_dispatch;

const std::unordered_set<std::string>& BatchAllowedTools() {
    static const std::unordered_set<std::string> kAllowed = {
        "desktop_click", "desktop_type", "desktop_hotkey", "desktop_scroll",
        "desktop_wait"};
    return kAllowed;
}

size_t CountUtf8Chars(const std::string& text) {
    size_t chars = 0;
    for (unsigned char c : text) {
        if ((c & 0xC0) != 0x80) ++chars;
    }
    return chars;
}

std::string JoinKeys(const std::vector<std::string>& keys) {
    std::string joined;
    for (const auto& key : keys) {
        if (!joined.empty()) joined += "+";
        joined += key;
    }
    return joined;
}

/// 桌面截图默认路径（对齐 openakita：优先 ~/Desktop，无桌面目录则落 BaseDir）。
std::filesystem::path ResolveScreenshotPath(const DesktopConfig& config,
                                            const std::string& requested) {
    if (!requested.empty()) {
        return std::filesystem::path(ExpandHome(requested));
    }

    std::filesystem::path directory;
    if (!config.screenshot_dir.empty()) {
        directory = std::filesystem::path(ExpandHome(config.screenshot_dir));
    } else {
        const std::filesystem::path desktop_dir =
            std::filesystem::path(ExpandHome("~/Desktop"));
        std::error_code ec;
        if (std::filesystem::is_directory(desktop_dir, ec)) {
            directory = desktop_dir;
        } else {
            directory = ProsophorConfig::BaseDir() / "desktop" / "screenshots";
        }
    }
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);

    const std::string timestamp = SystemClock::FormatCurrentTime("%Y%m%d_%H%M%S");
    const int64_t millis = SystemClock::GetCurrentTimeMillis() % 1000;
    return directory / ("desktop_screenshot_" + timestamp + "_" + std::to_string(millis) +
                        ".png");
}

std::string FormatRect(const DesktopRect& rect) {
    return "(" + std::to_string(rect.left) + "," + std::to_string(rect.top) + ") " +
           std::to_string(rect.width) + "x" + std::to_string(rect.height);
}

std::string ShortHandle(intptr_t handle) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "0x%08llX",
                  static_cast<unsigned long long>(handle));
    return buffer;
}

std::string DpiReportLine() {
    const DesktopDpiInfo dpi = PlatformDesktop::GetDpiInfo();
    std::string line = "DPI: " + std::to_string(dpi.primary_monitor_dpi);
    if (dpi.capture_is_physical) {
        line += "（per-monitor-v2，物理像素）";
    } else {
        line += "（警告: " + dpi.warning + "）";
    }
    return line;
}

/// 坐标参数解析：coordinate_space=desktop（默认）或 image。
bool ResolveInputPoint(const nlohmann::json& params, int image_x, int image_y,
                       const std::string& session_id, int& desktop_x,
                       int& desktop_y, std::string& error) {
    const std::string space = params.value("coordinate_space", "desktop");
    if (space == "desktop" || space.empty()) {
        desktop_x = image_x;
        desktop_y = image_y;
        return true;
    }
    if (space != "image") {
        error = "coordinate_space 必须是 \"desktop\" 或 \"image\"。";
        return false;
    }
    const std::string screenshot_id = params.value("screenshot_id", "");
    return desktop_coords::ResolveImagePoint(screenshot_id, session_id, image_x,
                                             image_y, desktop_x, desktop_y, error);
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

/// 把 target（坐标或元素描述）解析为桌面坐标点。
bool ResolveTargetPoint(const nlohmann::json& params, const std::string& target,
                        int& desktop_x, int& desktop_y, std::string& source,
                        std::string& error) {
    source.clear();
    desktop_targets::ParsedTarget parsed;
    if (!desktop_targets::ParseTarget(target, true, parsed, error)) {
        return false;
    }
    if (parsed.is_coordinate) {
        if (!ResolveInputPoint(params, parsed.x, parsed.y, CurrentToolSessionId(),
                               desktop_x, desktop_y, error)) {
            return false;
        }
        source = "coordinate";
        return true;
    }

    desktop_element_lookup::Options options;
    options.query = BuildElementQuery(parsed, params.value("window_title", ""),
                                      params.value("include_self", false));
    options.method = params.value("method", "auto");
    options.timeout_ms = std::clamp(params.value("timeout", 0), 0, 120) * 1000;
    options.target_text = target;
    options.window_title = params.value("window_title", "");
    options.include_self = params.value("include_self", false);

    DesktopElementInfo element;
    if (!desktop_element_lookup::Lookup(options, element, source, error)) {
        return false;
    }
    if (element.rect.width <= 0 || element.rect.height <= 0) {
        error = "元素没有可点击区域: " + desktop_targets::FormatElement(element, source);
        return false;
    }
    desktop_x = element.rect.left + element.rect.width / 2;
    desktop_y = element.rect.top + element.rect.height / 2;
    source = "element(" + source + "): \"" + element.name + "\"";
    return true;
}

}  // namespace

void RegisterDesktopTools(ToolRegistry& registry) {
    if (!PlatformDesktop::IsSupported()) return;
    PlatformDesktop::Initialize();

    // ── desktop_screenshot ────────────────────────────────────────────────
    registry.RegisterTool(
        "desktop_screenshot",
        "截取整个桌面 / 指定显示器 / 指定区域 / 指定窗口，保存 PNG 并附带给模型查看。"
        "返回实际图像尺寸、缩放与 screenshot_id；可选 analyze 用视觉模型分析截图。",
        MakeSchema({{"path", Prop("string", "保存路径（可选），不填自动生成")},
                    {"window_title", Prop("string", "只截取指定窗口（标题模糊匹配，可选）")},
                    {"monitor", Prop("integer", "指定显示器序号（0=全部）")},
                    {"region", {{"type", "object"},
                                {"description", "截图区域 {x,y,width,height}（桌面坐标）"},
                                {"properties", {{"x", Prop("integer", "left")},
                                                {"y", Prop("integer", "top")},
                                                {"width", Prop("integer", "宽")},
                                                {"height", Prop("integer", "高")}}},
                                {"required", {"x", "y", "width", "height"}}}},
                    {"include_self", Prop("boolean", "是否把本应用窗口也截进去（默认 false）")},
                    {"analyze", Prop("boolean", "是否用视觉模型分析这张截图（默认 false）")},
                    {"analyze_query", Prop("string", "analyze=true 时的分析问题（可选）")}},
                   nlohmann::json::array()),
        [](const nlohmann::json& params) {
            const DesktopConfig& config = ProsophorConfig::GetInstance().desktop;
            const std::string window_title = params.value("window_title", "");
            const std::string requested_path = params.value("path", "");
            const bool include_self = params.value("include_self", false);
            const int monitor_index = params.value("monitor", 0);
            const bool has_region = params.contains("region") && params["region"].is_object();
            const bool analyze = params.value("analyze", false);
            const std::string analyze_query = params.value("analyze_query", "");

            if (!window_title.empty() && (has_region || params.contains("monitor"))) {
                throw std::runtime_error(
                    "window_title 不能与 region/monitor 同时使用。");
            }

            DesktopCaptureOptions options;
            options.exclude_self = config.exclude_self_window && !include_self;

            DesktopCapture capture;
            DesktopImageLayout layout;
            std::filesystem::path save_path;
            std::string capture_note;
            std::string screenshot_id;

            {
                std::lock_guard<std::recursive_mutex> lock(desktop_internal::Mutex());
                if (!window_title.empty()) {
                    DesktopWindowInfo window;
                    if (!PlatformDesktop::FindWindowByTitleFuzzy(window_title, window)) {
                        throw std::runtime_error(
                            "未找到窗口: " + window_title +
                            "。可用 desktop_window list 查看当前所有窗口。");
                    }
                    if (window.minimized) {
                        throw std::runtime_error(
                            "窗口已最小化，先 desktop_window switch: " + window.title);
                    }
                    if (!PlatformDesktop::CaptureWindow(window.handle, capture,
                                                        options)) {
                        throw std::runtime_error("窗口截图失败: " + window.title);
                    }
                    capture_note = "窗口: \"" + window.title + "\" handle=" +
                                   ShortHandle(window.handle) + " pid=" +
                                   std::to_string(window.process_id) + " class=" +
                                   window.class_name + "\n";
                } else if (has_region) {
                    const auto& region = params["region"];
                    DesktopRect rect;
                    rect.left = region.value("x", 0);
                    rect.top = region.value("y", 0);
                    rect.width = region.value("width", 0);
                    rect.height = region.value("height", 0);
                    if (rect.width <= 0 || rect.height <= 0) {
                        throw std::runtime_error("region 的 width/height 必须大于 0。");
                    }
                    if (!PlatformDesktop::CaptureRegion(rect, capture, options)) {
                        throw std::runtime_error("区域截图失败。");
                    }
                    capture_note = "区域截图。\n";
                } else if (monitor_index > 0) {
                    if (!PlatformDesktop::CaptureMonitor(monitor_index, capture,
                                                         options)) {
                        throw std::runtime_error(
                            "显示器截图失败: monitor=" +
                            std::to_string(monitor_index) + "（先确认显示器序号）。");
                    }
                    capture_note = "显示器 " + std::to_string(monitor_index) +
                                   " 截图。\n";
                } else {
                    if (!PlatformDesktop::CaptureScreen(capture, options)) {
                        throw std::runtime_error(
                            "桌面截图失败（可能运行在没有交互桌面的会话中）。");
                    }
                    capture_note = "全屏截图。\n";
                }

                save_path = ResolveScreenshotPath(config, requested_path);
                if (!save_path.parent_path().empty()) {
                    std::error_code ec;
                    std::filesystem::create_directories(save_path.parent_path(), ec);
                }
                if (!PlatformDesktop::SaveCaptureToPng(capture, save_path.string(),
                                                       config.max_image_width,
                                                       config.max_image_height,
                                                       layout)) {
                    throw std::runtime_error("截图已采集但保存失败: " +
                                             save_path.string());
                }
                screenshot_id = desktop_coords::StoreScreenshotLayout(
                    layout, CurrentToolSessionId());
            }

            // 挂到工具结果：视觉模型会在下一轮上下文中看到这张图
            ToolRegistry::AttachImageToToolResult(save_path.string());

            char scale_text[96] = {};
            std::snprintf(scale_text, sizeof(scale_text), "x%.3f y%.3f",
                          layout.scale_x, layout.scale_y);
            std::string report = "截图已保存: " + save_path.string() + "\n" + capture_note;
            report += "图像: " + std::to_string(layout.saved_width) + "x" +
                      std::to_string(layout.saved_height) + "（源 " +
                      std::to_string(layout.source_width) + "x" +
                      std::to_string(layout.source_height) + "，缩放 " + scale_text +
                      "，screenshot_id=" + screenshot_id + "）\n";
            report += "截图区域(桌面坐标): " + FormatRect(layout.desktop_rect) + "\n";
            report += "坐标约定: 桌面坐标 = 区域左上 + 图像坐标 / 缩放。"
                      "desktop_click 默认使用桌面坐标；若按图像像素点击，传 "
                      "coordinate_space=\"image\" 和 screenshot_id=\"" +
                      screenshot_id + "\"。\n";
            report += DpiReportLine();

            const ToolExecutionContext* context = CurrentToolExecutionContext();
            if (!context || !context->vision_available) {
                report += "\n注意: 当前模型未声明图像输入，截图只落盘不会注入视觉上下文"
                          "（可在 设置→LLM 提供商→模型 勾选“图像输入”）。";
            }

            if (analyze) {
                desktop_vision::CaptureForVision vision_input;
                vision_input.layout = layout;
                vision_input.path = save_path;
                report += "\n视觉分析: " +
                          desktop_vision::Analyze(vision_input, analyze_query);
            }
            return report;
        });

    // ── desktop_click ─────────────────────────────────────────────────────
    auto click_action = [](const nlohmann::json& params) {
        const std::string target = params.value("target", "");
        const std::string button = params.value("button", "left");
        if (button != "left" && button != "right" && button != "middle") {
            throw std::runtime_error("button 必须是 left/right/middle。");
        }
        const bool double_click = params.value("double", false);
        const int hold_ms = std::clamp(params.value("hold_ms", 0), 0, 10000);

        int desktop_x = 0;
        int desktop_y = 0;
        std::string source;
        std::string error;
        if (!ResolveTargetPoint(params, target, desktop_x, desktop_y, source,
                                error)) {
            throw std::runtime_error(error);
        }

        std::lock_guard<std::recursive_mutex> lock(desktop_internal::Mutex());
        // 元素坐标点击需要目标窗口在前台，否则会点到遮挡窗口上。
        const std::string window_title = params.value("window_title", "");
        if (!window_title.empty()) {
            DesktopWindowInfo window;
            if (PlatformDesktop::FindWindowByTitleFuzzy(window_title, window)) {
                PlatformDesktop::ActivateWindow(window.handle);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
            }
        }
        bool ok = false;
        if (hold_ms > 0) {
            ok = PlatformDesktop::MouseButtonDown(desktop_x, desktop_y, button);
            if (ok) {
                std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms));
                ok = PlatformDesktop::MouseButtonUp(button);
            }
        } else {
            ok = PlatformDesktop::ClickMouse(desktop_x, desktop_y, button,
                                             double_click ? 2 : 1);
        }
        if (!ok) {
            throw std::runtime_error(
                "点击失败：坐标超出屏幕范围或输入注入被系统拒绝。");
        }
        const std::string action = hold_ms > 0
                                       ? "按住 " + std::to_string(hold_ms) + "ms"
                                       : (double_click ? "双击" : "点击");
        return "已" + action + " " + button + " 按钮 @ 桌面坐标 (" +
               std::to_string(desktop_x) + "," + std::to_string(desktop_y) +
               ")，目标: " + source;
    };
    registry.RegisterTool(
        "desktop_click",
        "点击桌面：target 可为 \"x,y\" 坐标，或元素描述（name:/id:/type:/class:/"
        "自然语言，method=auto 时 UIA 优先、视觉兜底）。默认桌面坐标；传 "
        "coordinate_space=\"image\" 时按最近截图的像素坐标换算。",
        MakeSchema({{"target", Prop("string", "坐标 \"x,y\" 或元素描述")},
                    {"button", {{"type", "string"},
                                {"enum", {"left", "right", "middle"}},
                                {"description", "鼠标按钮，默认 left"}}},
                    {"double", Prop("boolean", "是否双击，默认 false")},
                    {"hold_ms", Prop("integer", "按住毫秒数（默认 0=普通点击）")},
                    {"method", {{"type", "string"},
                                {"enum", {"auto", "uia", "vision"}},
                                {"description", "元素定位方式，默认 auto"}}},
                    {"window_title", Prop("string", "元素所在窗口（可选）")},
                    {"timeout", Prop("integer", "元素等待秒数（默认 0）")},
                    {"include_self", Prop("boolean", "是否包含本应用窗口（默认 false）")},
                    {"coordinate_space", {{"type", "string"},
                                          {"enum", {"desktop", "image"}},
                                          {"description", "坐标空间，默认 desktop"}}},
                    {"screenshot_id", Prop("string", "coordinate_space=image 时可指定截图 id")}},
                   nlohmann::json::array({"target"})),
        click_action);
    g_action_dispatch["desktop_click"] = click_action;

    // ── desktop_type ──────────────────────────────────────────────────────
    auto type_action = [](const nlohmann::json& params) {
        const std::string text = params.value("text", "");
        if (text.empty()) throw std::runtime_error("要输入的文本不能为空。");
        const bool clear_first = params.value("clear_first", false);

        std::lock_guard<std::recursive_mutex> lock(desktop_internal::Mutex());
        if (clear_first) {
            if (!PlatformDesktop::PressKeyCombo({"ctrl", "a"})) {
                throw std::runtime_error("清空输入框失败（Ctrl+A）。");
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (!PlatformDesktop::TypeText(text)) {
            throw std::runtime_error("文本输入失败。");
        }
        return "已输入 " + std::to_string(CountUtf8Chars(text)) + " 个字符" +
               (clear_first ? "（先全选清空）" : "");
    };
    registry.RegisterTool(
        "desktop_type",
        "向当前前台窗口输入文本（支持中文）。clear_first=true 时先 Ctrl+A 全选再输入。"
        "使用前先 desktop_click 目标输入框获得焦点。",
        MakeSchema({{"text", Prop("string", "要输入的文本")},
                    {"clear_first", Prop("boolean", "是否先全选清空（默认 false）")}},
                   nlohmann::json::array({"text"})),
        type_action);
    g_action_dispatch["desktop_type"] = type_action;

    // ── desktop_hotkey ────────────────────────────────────────────────────
    auto hotkey_action = [](const nlohmann::json& params) {
        std::vector<std::string> keys;
        if (params.contains("keys") && params["keys"].is_array()) {
            for (const auto& item : params["keys"]) {
                if (!item.is_string()) continue;
                keys.push_back(desktop_keys::NormalizeKeyName(item.get<std::string>()));
            }
        }
        if (keys.empty()) {
            throw std::runtime_error(
                "keys 必须是非空字符串数组，如 [\"ctrl\",\"c\"]。");
        }
        for (const auto& key : keys) {
            if (!desktop_keys::IsKnownKey(key)) {
                throw std::runtime_error("不支持的按键: " + key);
            }
        }

        std::lock_guard<std::recursive_mutex> lock(desktop_internal::Mutex());
        if (!PlatformDesktop::PressKeyCombo(keys)) {
            throw std::runtime_error("快捷键执行失败。");
        }
        return "已按下 " + JoinKeys(keys);
    };
    registry.RegisterTool(
        "desktop_hotkey",
        "执行键盘快捷键，keys 是按键数组，如 [\"ctrl\",\"c\"]、[\"alt\",\"f4\"]、[\"win\",\"d\"]。"
        "先按顺序按下，再反序抬起。",
        MakeSchema({{"keys", {{"type", "array"},
                              {"items", {{"type", "string"}}},
                              {"description", "按键组合数组，如 [\"ctrl\",\"c\"]"}}}},
                   nlohmann::json::array({"keys"})),
        hotkey_action);
    g_action_dispatch["desktop_hotkey"] = hotkey_action;

    // ── desktop_scroll ────────────────────────────────────────────────────
    auto scroll_action = [](const nlohmann::json& params) {
        const std::string direction = params.value("direction", "down");
        const int amount = std::clamp(params.value("amount", 3), 1, 100);

        int vertical = 0;
        int horizontal = 0;
        std::string label;
        if (direction == "up") {
            vertical = -amount;
            label = "向上";
        } else if (direction == "down") {
            vertical = amount;
            label = "向下";
        } else if (direction == "left") {
            horizontal = -amount;
            label = "向左";
        } else if (direction == "right") {
            horizontal = amount;
            label = "向右";
        } else {
            throw std::runtime_error("direction 必须是 up/down/left/right。");
        }

        const DesktopRect screen = PlatformDesktop::GetVirtualScreen();
        const bool has_point = params.contains("x") && params.contains("y");
        const int input_x = params.value("x", screen.width / 2);
        const int input_y = params.value("y", screen.height / 2);

        int desktop_x = input_x;
        int desktop_y = input_y;
        if (has_point || params.value("coordinate_space", "desktop") == "image") {
            std::string error;
            if (!ResolveInputPoint(params, input_x, input_y,
                                   CurrentToolSessionId(), desktop_x, desktop_y,
                                   error)) {
                throw std::runtime_error(error);
            }
        }

        std::lock_guard<std::recursive_mutex> lock(desktop_internal::Mutex());
        if (!PlatformDesktop::ScrollWheel(desktop_x, desktop_y, vertical,
                                          horizontal)) {
            throw std::runtime_error("滚动失败：坐标超出屏幕范围。");
        }
        return "已" + label + "滚动 " + std::to_string(amount) + " 格 @ (" +
               std::to_string(desktop_x) + "," + std::to_string(desktop_y) + ")";
    };
    registry.RegisterTool(
        "desktop_scroll",
        "滚动鼠标滚轮。direction: up/down/left/right；amount 为滚动格数（默认 3）。"
        "可选 x,y 指定滚动发生的位置（默认屏幕中心），支持 coordinate_space=image。",
        MakeSchema({{"direction", {{"type", "string"},
                                   {"enum", {"up", "down", "left", "right"}},
                                   {"description", "滚动方向"}}},
                    {"amount", Prop("integer", "滚动格数（默认 3，范围 1~100）")},
                    {"x", Prop("integer", "可选，滚动位置 x")},
                    {"y", Prop("integer", "可选，滚动位置 y")},
                    {"coordinate_space", {{"type", "string"},
                                          {"enum", {"desktop", "image"}},
                                          {"description", "坐标空间，默认 desktop"}}},
                    {"screenshot_id", Prop("string", "coordinate_space=image 时可指定截图 id")}},
                   nlohmann::json::array({"direction"})),
        scroll_action);
    g_action_dispatch["desktop_scroll"] = scroll_action;

    // ── desktop_drag ──────────────────────────────────────────────────────
    registry.RegisterTool(
        "desktop_drag",
        "拖拽鼠标：from/to 可为 \"x,y\" 坐标或元素描述；支持左/右/中键与持续时间。",
        MakeSchema({{"from", Prop("string", "起点 \"x,y\" 或元素描述")},
                    {"to", Prop("string", "终点 \"x,y\" 或元素描述")},
                    {"button", {{"type", "string"},
                                {"enum", {"left", "right", "middle"}},
                                {"description", "鼠标按钮，默认 left"}}},
                    {"duration_ms", Prop("integer", "拖拽时长（默认 500，范围 100~5000）")},
                    {"method", {{"type", "string"},
                                {"enum", {"auto", "uia", "vision"}},
                                {"description", "元素定位方式，默认 auto"}}},
                    {"window_title", Prop("string", "元素所在窗口（可选）")},
                    {"include_self", Prop("boolean", "是否包含本应用窗口（默认 false）")},
                    {"coordinate_space", {{"type", "string"},
                                          {"enum", {"desktop", "image"}},
                                          {"description", "坐标空间，默认 desktop"}}},
                    {"screenshot_id", Prop("string", "coordinate_space=image 时可指定截图 id")}},
                   nlohmann::json::array({"from", "to"})),
        [](const nlohmann::json& params) {
            const std::string from = params.value("from", "");
            const std::string to = params.value("to", "");
            const std::string button = params.value("button", "left");
            if (button != "left" && button != "right" && button != "middle") {
                throw std::runtime_error("button 必须是 left/right/middle。");
            }
            const int duration_ms =
                std::clamp(params.value("duration_ms", 500), 100, 5000);

            int start_x = 0;
            int start_y = 0;
            int end_x = 0;
            int end_y = 0;
            std::string source;
            std::string error;
            if (!ResolveTargetPoint(params, from, start_x, start_y, source,
                                    error)) {
                throw std::runtime_error("起点无效: " + error);
            }
            if (!ResolveTargetPoint(params, to, end_x, end_y, source, error)) {
                throw std::runtime_error("终点无效: " + error);
            }

            std::lock_guard<std::recursive_mutex> lock(desktop_internal::Mutex());
            const std::string window_title = params.value("window_title", "");
            if (!window_title.empty()) {
                DesktopWindowInfo window;
                if (PlatformDesktop::FindWindowByTitleFuzzy(window_title, window)) {
                    PlatformDesktop::ActivateWindow(window.handle);
                    std::this_thread::sleep_for(std::chrono::milliseconds(80));
                }
            }
            if (!PlatformDesktop::DragMouse(start_x, start_y, end_x, end_y, button,
                                            duration_ms)) {
                throw std::runtime_error("拖拽失败：坐标超出屏幕范围。");
            }
            return "已拖拽 " + button + " 按钮 (" + std::to_string(start_x) + "," +
                   std::to_string(start_y) + ") → (" + std::to_string(end_x) +
                   "," + std::to_string(end_y) + ")，时长 " +
                   std::to_string(duration_ms) + "ms";
        });

    // ── desktop_window ────────────────────────────────────────────────────
    registry.RegisterTool(
        "desktop_window",
        "窗口管理：list 列出窗口（含 pid/class/handle）；"
        "switch/minimize/maximize/restore/close 按标题（模糊匹配）、handle 或 pid 操作。",
        MakeSchema({{"action", {{"type", "string"},
                                {"enum", {"list", "switch", "minimize", "maximize",
                                          "restore", "close"}},
                                {"description", "操作类型"}}},
                    {"title", Prop("string", "窗口标题（模糊匹配；list 不需要）")},
                    {"handle", Prop("integer", "窗口句柄（可选，优先于 title）")},
                    {"pid", Prop("integer", "进程 id（可选）")}},
                   nlohmann::json::array({"action"})),
        [](const nlohmann::json& params) {
            const std::string action = params.value("action", "");
            const std::string title = params.value("title", "");
            const int64_t handle = params.value("handle", int64_t{0});
            const int pid = params.value("pid", 0);
            if (action.empty()) {
                throw std::runtime_error(
                    "action 必须是 list/switch/minimize/maximize/restore/close。");
            }

            std::lock_guard<std::recursive_mutex> lock(desktop_internal::Mutex());
            if (action == "list") {
                const std::vector<DesktopWindowInfo> windows =
                    PlatformDesktop::ListWindows(true);
                std::string out = "找到 " + std::to_string(windows.size()) +
                                  " 个窗口:\n";
                const size_t limit = std::min<size_t>(windows.size(), 30);
                for (size_t i = 0; i < limit; ++i) {
                    const auto& window = windows[i];
                    out += "  " + std::to_string(i + 1) + ". \"" + window.title + "\"";
                    if (window.focused) out += " [前台]";
                    if (window.minimized) out += " [最小化]";
                    if (window.is_self) out += " [自身]";
                    out += " @ " + FormatRect(window.bounds) + " pid=" +
                           std::to_string(window.process_id) + " class=" +
                           window.class_name + " handle=" +
                           ShortHandle(window.handle) + "\n";
                }
                if (windows.size() > limit) {
                    out += "  ... 还有 " +
                           std::to_string(windows.size() - limit) + " 个\n";
                }
                return out;
            }

            DesktopWindowInfo window;
            bool found = false;
            if (handle != 0 || pid > 0) {
                for (const auto& candidate : PlatformDesktop::ListWindows(false)) {
                    if (handle != 0 &&
                        static_cast<int64_t>(candidate.handle) == handle) {
                        window = candidate;
                        found = true;
                        break;
                    }
                    if (handle == 0 && pid > 0 &&
                        candidate.process_id == pid) {
                        window = candidate;
                        found = true;
                        break;
                    }
                }
            }
            if (!found) {
                if (title.empty()) {
                    throw std::runtime_error(
                        "该操作需要 title、handle 或 pid 之一。");
                }
                found = PlatformDesktop::FindWindowByTitleFuzzy(title, window);
            }
            if (!found) {
                throw std::runtime_error("未找到窗口: " +
                                         (title.empty() ? std::to_string(pid) : title));
            }

            bool ok = false;
            std::string action_label;
            if (action == "switch") {
                ok = PlatformDesktop::ActivateWindow(window.handle);
                action_label = "切换到";
            } else if (action == "minimize") {
                ok = PlatformDesktop::MinimizeWindow(window.handle);
                action_label = "最小化";
            } else if (action == "maximize") {
                ok = PlatformDesktop::MaximizeWindow(window.handle);
                action_label = "最大化";
            } else if (action == "restore") {
                ok = PlatformDesktop::RestoreWindow(window.handle);
                action_label = "还原";
            } else if (action == "close") {
                ok = PlatformDesktop::CloseWindow(window.handle);
                action_label = "关闭";
            } else {
                throw std::runtime_error("未知窗口操作: " + action);
            }
            if (!ok) {
                throw std::runtime_error(action_label + "窗口失败: " + window.title);
            }
            return "已" + action_label + "窗口: " + window.title;
        });

    // ── desktop_wait ──────────────────────────────────────────────────────
    auto wait_action = [](const nlohmann::json& params) {
        const std::string target = params.value("target", "");
        if (target.empty()) throw std::runtime_error("target 不能为空。");
        const std::string target_type = params.value("target_type", "element");
        const int timeout = std::clamp(params.value("timeout", 10), 1, 120);

        if (target_type == "window") {
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::seconds(timeout);
            while (std::chrono::steady_clock::now() < deadline) {
                DesktopWindowInfo window;
                if (PlatformDesktop::FindWindowByTitleFuzzy(target, window)) {
                    return "窗口已出现: " + window.title;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            }
            throw std::runtime_error("等待窗口超时（" + std::to_string(timeout) +
                                     " 秒）: " + target);
        }
        if (target_type != "element") {
            throw std::runtime_error("target_type 必须是 element 或 window。");
        }

        desktop_targets::ParsedTarget parsed;
        std::string parse_error;
        if (!desktop_targets::ParseTarget(target, false, parsed, parse_error)) {
            throw std::runtime_error(parse_error);
        }

        desktop_element_lookup::Options options;
        options.query = BuildElementQuery(parsed, params.value("window_title", ""),
                                          params.value("include_self", false));
        options.method = params.value("method", "auto");
        options.timeout_ms = timeout * 1000;
        options.target_text = target;
        options.window_title = params.value("window_title", "");
        options.include_self = params.value("include_self", false);

        DesktopElementInfo element;
        std::string source;
        std::string error;
        if (!desktop_element_lookup::Lookup(options, element, source, error)) {
            throw std::runtime_error("等待元素超时（" + std::to_string(timeout) +
                                     " 秒）: " + target + "（" + error + "）");
        }
        return "元素已出现: " +
               desktop_targets::FormatElement(element, source);
    };
    registry.RegisterTool(
        "desktop_wait",
        "等待元素或窗口出现。target_type=element（默认，支持 name:/id:/type:/class:/"
        "自然语言，method=auto 时 UIA 优先、视觉兜底）；target_type=window 按标题模糊匹配。",
        MakeSchema({{"target", Prop("string", "元素描述或窗口标题")},
                    {"target_type", {{"type", "string"},
                                     {"enum", {"element", "window"}},
                                     {"description", "目标类型，默认 element"}}},
                    {"method", {{"type", "string"},
                                {"enum", {"auto", "uia", "vision"}},
                                {"description", "元素定位方式，默认 auto"}}},
                    {"window_title", Prop("string", "元素所在窗口（可选）")},
                    {"include_self", Prop("boolean", "是否包含本应用窗口（默认 false）")},
                    {"timeout", Prop("integer", "超时秒数（默认 10，范围 1~120）")}},
                   nlohmann::json::array({"target"})),
        wait_action);
    g_action_dispatch["desktop_wait"] = wait_action;

    // ── desktop_batch ─────────────────────────────────────────────────────
    const nlohmann::json batch_step_schema = {
        {"type", "object"},
        {"properties",
         {{"tool", Prop("string", "动作工具名")},
          {"params", {{"type", "object"}, {"description", "动作参数"}}}}},
        {"required", {"tool"}}};
    const nlohmann::json batch_actions_schema = {
        {"type", "array"},
        {"description", "动作数组，每项 {\"tool\":\"desktop_click\",\"params\":{...}}"},
        {"items", batch_step_schema}};
    registry.RegisterTool(
        "desktop_batch",
        "批量执行桌面动作（最多 20 步）：actions 为 [{tool,params}]，"
        "仅支持 desktop_click/type/hotkey/scroll/wait；首错中止并返回已完成步骤。"
        "整批只做一次权限确认。",
        MakeSchema({{"actions", batch_actions_schema}},
                   nlohmann::json::array({"actions"})),
        [](const nlohmann::json& params) {
            if (!params.contains("actions") || !params["actions"].is_array()) {
                throw std::runtime_error("actions 必须是数组。");
            }
            const auto& actions = params["actions"];
            if (actions.empty() || actions.size() > 20) {
                throw std::runtime_error("actions 数量必须在 1~20 之间。");
            }

            std::lock_guard<std::recursive_mutex> lock(desktop_internal::Mutex());
            std::string report;
            int step = 0;
            for (const auto& action : actions) {
                ++step;
                if (!action.is_object() || !action.contains("tool") ||
                    !action["tool"].is_string()) {
                    throw std::runtime_error("batch 第 " + std::to_string(step) +
                                             " 步缺少 tool 字段。");
                }
                const std::string tool = action["tool"].get<std::string>();
                if (BatchAllowedTools().count(tool) == 0) {
                    throw std::runtime_error(
                        "batch 不支持工具: " + tool +
                        "（允许 click/type/hotkey/scroll/wait）。");
                }
                const nlohmann::json step_params =
                    action.contains("params") && action["params"].is_object()
                        ? action["params"]
                        : nlohmann::json::object();
                auto dispatch = g_action_dispatch.find(tool);
                if (dispatch == g_action_dispatch.end()) {
                    throw std::runtime_error("batch 动作未注册: " + tool);
                }
                try {
                    const std::string result = dispatch->second(step_params);
                    report += "[" + std::to_string(step) + "] " + tool + ": " +
                              result + "\n";
                } catch (const std::exception& e) {
                    throw std::runtime_error(
                        "batch 第 " + std::to_string(step) + " 步失败 (" + tool +
                        "): " + e.what() + "\n已完成:\n" + report);
                }
            }
            return report;
        });

    RegisterDesktopElementTools(registry);

    LOG_DEBUG(
        "Registered desktop tools (screenshot/click/type/hotkey/scroll/drag/"
        "window/wait/find/inspect/batch)");
}

}  // namespace prosophor
