// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "tools/browser_tools/browser_tools.h"

#include <string>

#include <nlohmann/json.hpp>

#include "config/config.h"
#include "tools/browser_tools/browser_session.h"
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

}  // namespace

void RegisterBrowserTools(ToolRegistry& registry) {
    // ── browser_open ───────────────────────────────────────────────────────
    registry.RegisterTool(
        "browser_open",
        "启动或复用内建浏览器（Chrome/Edge）并返回当前页面状态。"
        "浏览器已在运行时不重复启动；visible=false 使用无头模式。",
        MakeSchema({{"visible", Prop("boolean", "true（默认）=有界面窗口，false=无头模式")}},
                   nlohmann::json::array()),
        [](const nlohmann::json& params) {
            const bool visible =
                params.value("visible", ProsophorConfig::GetInstance().browser.visible);
            const BrowserPageState page = BrowserSession::GetInstance().Open(visible);
            std::string result = std::string("✅ 浏览器已就绪（") +
                                 (visible ? "有界面模式" : "无头模式") + "）";
            if (!page.url.empty()) result += "\n当前页面: " + page.url;
            if (!page.title.empty()) result += "\n标题: " + page.title;
            result += "\n提示: 有界面模式仅表示未使用无头模式，不代表窗口位于桌面前台。";
            return result;
        });

    // ── browser_navigate ──────────────────────────────────────────────────
    registry.RegisterTool(
        "browser_navigate",
        "在浏览器中打开 URL（不带协议时自动补 https://）。"
        "搜索类任务建议直接拼 URL 参数（如 https://www.baidu.com/s?wd=关键词）。"
        "返回页面标题与最终 URL。",
        MakeSchema({{"url", Prop("string", "要访问的完整 URL（必须包含协议）")}},
                   nlohmann::json::array({"url"})),
        [](const nlohmann::json& params) {
            const std::string url = params.value("url", "");
            if (url.empty()) throw std::runtime_error("URL 不能为空。");
            const BrowserPageState page = BrowserSession::GetInstance().Navigate(url);
            std::string result = "✅ 已打开页面";
            if (!page.title.empty()) result += ": " + page.title;
            result += "\nURL: " + page.url;
            return result;
        });

    // ── browser_get_content ───────────────────────────────────────────────
    registry.RegisterTool(
        "browser_get_content",
        "读取当前页面内容（文本或 HTML）。selector 为空时读取整页；"
        "内容过长会被截断并给出提示。用于阅读页面、抓取数据或确认页面状态。",
        MakeSchema({{"selector", Prop("string", "元素 CSS 选择器（可选，不填读整页）")},
                    {"format", {{"type", "string"},
                                {"enum", {"text", "html"}},
                                {"description", "text（默认，纯文本）或 html（源码）"}}},
                    {"max_length", Prop("integer", "最大返回字符数（默认取配置值，范围 1000~48000）")}},
                   nlohmann::json::array()),
        [](const nlohmann::json& params) {
            const std::string selector = params.value("selector", "");
            const std::string format = params.value("format", "text");
            const int max_length = params.value(
                "max_length", ProsophorConfig::GetInstance().browser.max_content_length);
            return BrowserSession::GetInstance().GetContent(selector, format == "html",
                                                            max_length);
        });

    // ── browser_click ─────────────────────────────────────────────────────
    registry.RegisterTool(
        "browser_click",
        "点击当前页面上的元素（真实鼠标事件）。用 CSS 选择器或可见文本定位，"
        "两者至少提供一个。点击后如内容异步加载，可用 browser_wait 或 "
        "browser_get_content 确认结果。",
        MakeSchema({{"selector", Prop("string", "元素 CSS 选择器（如 'button.submit'）")},
                    {"text", Prop("string", "元素可见文本（如 '登录'），selector 未命中时兜底")}},
                   nlohmann::json::array()),
        [](const nlohmann::json& params) {
            const std::string selector = params.value("selector", "");
            const std::string text = params.value("text", "");
            return "✅ " + BrowserSession::GetInstance().Click(selector, text);
        });

    // ── browser_type ──────────────────────────────────────────────────────
    registry.RegisterTool(
        "browser_type",
        "向输入框输入文本（默认先清空）。selector 需指向 input/textarea/"
        "contenteditable 元素。",
        MakeSchema({{"selector", Prop("string", "输入框 CSS 选择器")},
                    {"text", Prop("string", "要输入的文本")},
                    {"clear", Prop("boolean", "是否先清空输入框（默认 true）")}},
                   nlohmann::json::array({"selector", "text"})),
        [](const nlohmann::json& params) {
            const std::string selector = params.value("selector", "");
            const std::string text = params.value("text", "");
            const bool clear = params.value("clear", true);
            return "✅ " +
                   BrowserSession::GetInstance().Type(selector, text, clear);
        });

    // ── browser_scroll ────────────────────────────────────────────────────
    registry.RegisterTool(
        "browser_scroll",
        "向上/向下滚动页面指定像素。",
        MakeSchema({{"direction", {{"type", "string"},
                                   {"enum", {"up", "down"}},
                                   {"description", "滚动方向，默认 down"}}},
                    {"amount", Prop("integer", "滚动像素数（默认 500，范围 1~10000）")}},
                   nlohmann::json::array()),
        [](const nlohmann::json& params) {
            const std::string direction = params.value("direction", "down");
            const int amount = params.value("amount", 500);
            return "✅ " + BrowserSession::GetInstance().Scroll(direction, amount);
        });

    // ── browser_wait ──────────────────────────────────────────────────────
    registry.RegisterTool(
        "browser_wait",
        "等待指定 CSS 选择器的元素出现（适用于点击后的异步加载）。",
        MakeSchema({{"selector", Prop("string", "要等待的元素 CSS 选择器")},
                    {"timeout", Prop("integer", "超时毫秒数（默认 30000）")}},
                   nlohmann::json::array({"selector"})),
        [](const nlohmann::json& params) {
            const std::string selector = params.value("selector", "");
            const int timeout = params.value("timeout", 30000);
            BrowserSession::GetInstance().WaitForSelector(selector, timeout);
            return "✅ 元素已出现: " + selector;
        });

    // ── browser_execute_js ────────────────────────────────────────────────
    registry.RegisterTool(
        "browser_execute_js",
        "在当前页面上下文执行 JavaScript 并返回序列化结果。"
        "可用于提取 DOM 数据或调用页面函数。",
        MakeSchema({{"script", Prop("string", "要执行的 JavaScript 代码")}},
                   nlohmann::json::array({"script"})),
        [](const nlohmann::json& params) {
            const std::string script = params.value("script", "");
            return "✅ 执行结果:\n" + BrowserSession::GetInstance().ExecuteJs(script);
        });

    // ── browser_screenshot ────────────────────────────────────────────────
    registry.RegisterTool(
        "browser_screenshot",
        "截取当前页面 PNG（可选整页），保存到本地并返回路径、尺寸与页面文本摘要。",
        MakeSchema({{"full_page", Prop("boolean", "true=整页（含滚动区域），默认 false 只截可视区")},
                    {"path", Prop("string", "保存路径（可选，不填自动生成）")}},
                   nlohmann::json::array()),
        [](const nlohmann::json& params) {
            const bool full_page = params.value("full_page", false);
            const std::string path = params.value("path", "");
            std::string saved_path;
            std::string result =
                BrowserSession::GetInstance().Screenshot(full_page, path, &saved_path);
            if (!saved_path.empty()) {
                ToolRegistry::AttachImageToToolResult(saved_path);
            }
            return "✅ " + result;
        });

    // ── browser_close ─────────────────────────────────────────────────────
    registry.RegisterTool(
        "browser_close",
        "关闭浏览器并释放资源。自行拉起的浏览器进程会被关闭；"
        "连接到外部已开调试端口的浏览器时只断开连接。",
        MakeSchema(nlohmann::json::object(), nlohmann::json::array()),
        [](const nlohmann::json&) {
            BrowserSession::GetInstance().Close();
            return std::string("✅ 已关闭或断开浏览器连接。");
        });
}

}  // namespace prosophor
