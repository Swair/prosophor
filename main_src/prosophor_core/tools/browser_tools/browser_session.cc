// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "tools/browser_tools/browser_session.h"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include "common/crypto_utils.h"
#include "common/file_utils.h"
#include "common/log_wrapper.h"
#include "common/time_wrapper.h"
#include "network/curl_client.h"
#include "platform/platform.h"
#include "tools/browser_tools/browser_detect.h"
#include "tools/browser_tools/browser_js.h"

namespace prosophor {

namespace {

constexpr const char* kLocalNoProxy = "localhost,127.0.0.1,::1";
constexpr int kLockTimeoutSeconds = 300;
constexpr int kLaunchTimeoutMs = 15000;
constexpr int kLaunchPollIntervalMs = 200;
constexpr int kNavigationTimeoutMs = 30000;
constexpr int kNavigationPollIntervalMs = 250;
constexpr size_t kMaxWsMessageBytes = 64 * 1024 * 1024;
constexpr int kScreenshotMaxWidth = 4000;
constexpr int kScreenshotMaxHeight = 10000;
constexpr size_t kExecuteJsMaxChars = 48000;

const char* kDisconnectMessage =
    "浏览器连接已断开（可能被用户关闭或崩溃）。请先调用 browser_open 重新启动浏览器，再重试。";

bool IsRetryableNavigationError(const std::string& message) {
    return message.find("页面正在跳转或刷新") != std::string::npos ||
           message.find("超时") != std::string::npos;
}

bool IsDisconnectMessage(const std::string& message) {
    return message.find("浏览器连接已断开") != std::string::npos;
}

std::string MapCdpError(const std::string& method, int code, const std::string& message) {
    if (code == -32601) {
        return "浏览器不支持该操作（CDP 方法不可用）: " + method;
    }
    if (message.find("Cannot find context") != std::string::npos ||
        message.find("Execution context was destroyed") != std::string::npos ||
        message.find("Inspected target navigated or closed") != std::string::npos) {
        return "页面正在跳转或刷新，请稍后重试。";
    }
    if (message.find("Target closed") != std::string::npos ||
        message.find("Session closed") != std::string::npos ||
        message.find("Connection closed") != std::string::npos) {
        return kDisconnectMessage;
    }
    return "浏览器操作失败（" + method + "）: " + browser_js::TruncateUtf8(message, 300);
}

std::string MapNavigationError(const std::string& url, const std::string& error_text) {
    if (error_text.find("ERR_NAME_NOT_RESOLVED") != std::string::npos) {
        return "域名解析失败，请检查网址拼写或网络连接。";
    }
    if (error_text.find("ERR_CONNECTION_REFUSED") != std::string::npos ||
        error_text.find("ERR_CONNECTION_TIMED_OUT") != std::string::npos ||
        error_text.find("ERR_CONNECTION_RESET") != std::string::npos ||
        error_text.find("ERR_CONNECTION_CLOSED") != std::string::npos) {
        return "无法连接到网站: " + url + "。";
    }
    if (error_text.find("ERR_INTERNET_DISCONNECTED") != std::string::npos) {
        return "网络已断开，无法打开页面。";
    }
    if (error_text.find("ERR_ABORTED") != std::string::npos) {
        return "页面导航被中止（可能触发了下载或被浏览器拦截）。";
    }
    if (error_text.find("ERR_CERT_") != std::string::npos) {
        return "网站证书错误，浏览器拒绝访问: " + url + "。";
    }
    if (error_text.find("ERR_INVALID_URL") != std::string::npos) {
        return "URL 格式无效: " + url + "。";
    }
    return "页面打开失败: " + browser_js::TruncateUtf8(error_text, 300);
}

struct PngSize {
    uint32_t width = 0;
    uint32_t height = 0;
};

PngSize ParsePngSize(const std::vector<uint8_t>& bytes) {
    PngSize size;
    static const uint8_t signature[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    if (bytes.size() < 24) return size;
    if (!std::equal(std::begin(signature), std::end(signature), bytes.begin())) return size;
    if (bytes[12] != 'I' || bytes[13] != 'H' || bytes[14] != 'D' || bytes[15] != 'R') {
        return size;
    }
    size.width = (static_cast<uint32_t>(bytes[16]) << 24) |
                 (static_cast<uint32_t>(bytes[17]) << 16) |
                 (static_cast<uint32_t>(bytes[18]) << 8) | static_cast<uint32_t>(bytes[19]);
    size.height = (static_cast<uint32_t>(bytes[20]) << 24) |
                  (static_cast<uint32_t>(bytes[21]) << 16) |
                  (static_cast<uint32_t>(bytes[22]) << 8) | static_cast<uint32_t>(bytes[23]);
    return size;
}

std::optional<int> ReadDevToolsActivePort(const std::filesystem::path& profile_dir) {
    std::ifstream file(profile_dir / "DevToolsActivePort");
    if (!file.is_open()) return std::nullopt;
    std::string port_line;
    std::getline(file, port_line);
    try {
        const int port = std::stoi(port_line);
        if (port > 0) return port;
    } catch (const std::exception&) {
        // 文件还在写/格式异常，下一轮再试
    }
    return std::nullopt;
}

std::string ReadBodyTextBrief() {
    return "(() => (document.body ? document.body.innerText : '')"
           ".replace(/\\s+/g, ' ').trim().slice(0, 500))()";
}

}  // namespace

BrowserSession& BrowserSession::GetInstance() {
    static BrowserSession instance;
    return instance;
}

BrowserSession::BrowserSession() {
    // 先构造 HttpClient 单例：保证 curl_global_cleanup 发生在 WebSocketClient
    // 清理之后（静态析构顺序与构造顺序相反）。
    HttpClient::Instance();
}

std::unique_lock<std::timed_mutex> BrowserSession::AcquireLock() {
    std::unique_lock<std::timed_mutex> lock(mutex_, std::defer_lock);
    if (!lock.try_lock_for(std::chrono::seconds(kLockTimeoutSeconds))) {
        throw std::runtime_error("浏览器正被其他会话使用，等待超时，请稍后重试。");
    }
    return lock;
}

// ── 生命周期 ────────────────────────────────────────────────────────────────

BrowserPageState BrowserSession::Open(bool visible) {
    auto lock = AcquireLock();
    return OpenLocked(visible);
}

BrowserPageState BrowserSession::OpenLocked(bool visible) {
    external_disconnect_ = false;

    if (state_ == State::ready) {
        if (visible == visible_) {
            try {
                return ReadPageStateLocked(3000);
            } catch (const std::exception& e) {
                LOG_WARN("BrowserSession: health check failed: {}", e.what());
                ReleaseResourcesLocked();
            }
        } else {
            CloseLocked();
        }
    }

    StartLocked(visible);
    return ReadPageStateLocked(3000);
}

void BrowserSession::Close() {
    auto lock = AcquireLock();
    CloseLocked();
}

void BrowserSession::CloseLocked() {
    const bool launched_by_us = launched_by_us_;
    const int pid = pid_;

    if (state_ == State::ready && launched_by_us && ws_.IsConnected()) {
        try {
            SendCommandLocked("Browser.close", nlohmann::json::object(), 3000);
        } catch (const std::exception& e) {
            LOG_DEBUG("BrowserSession: Browser.close failed: {}", e.what());
        }
        for (int waited = 0; waited < 15 && pid > 0 && Platform::IsProcessAlive(pid); ++waited) {
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        }
    }

    ws_.Close();
    if (launched_by_us && pid > 0 && Platform::IsProcessAlive(pid)) {
        Platform::KillProcess(pid, true);
    }
    ReleaseResourcesLocked();
    LOG_INFO("BrowserSession: closed");
}

void BrowserSession::StartLocked(bool visible) {
    const BrowserConfig& config = ProsophorConfig::GetInstance().browser;
    if (!config.enabled) {
        throw std::runtime_error("浏览器工具已在配置中禁用（browser.enabled=false）。");
    }

    state_ = State::starting;
    visible_ = visible;

    try {
        // 端口已有 CDP 服务：用户日常浏览器开了调试端口，或上次的进程仍存活
        if (ProbeDevToolsPortLocked(config.port, 800)) {
            AttachToExistingLocked(config);
            return;
        }

        try {
            LaunchLocked(config, visible, false);
        } catch (const std::exception& e) {
            if (visible) throw;
            LOG_WARN("BrowserSession: headless=new 启动失败({})，回退旧 --headless 重试", e.what());
            ReleaseResourcesLocked();
            state_ = State::starting;
            LaunchLocked(config, visible, true);
        }
    } catch (...) {
        ReleaseResourcesLocked();
        state_ = State::error;
        throw;
    }
}

void BrowserSession::AttachToExistingLocked(const BrowserConfig& config) {
    port_ = config.port;
    ConnectToPageTargetLocked(port_);
    launched_by_us_ = false;
    pid_ = -1;
    state_ = State::ready;
    LOG_INFO("BrowserSession: attached to existing CDP endpoint at 127.0.0.1:{}", port_);
}

void BrowserSession::LaunchLocked(const BrowserConfig& config, bool visible,
                                  bool legacy_headless) {
    std::string error;
    const std::string executable = browser_detect::ResolveBrowserExecutable(config, error);
    if (executable.empty()) {
        throw std::runtime_error(error);
    }

    const std::filesystem::path profile_dir = browser_detect::ResolveProfileDir(config);
    std::error_code ec;
    std::filesystem::create_directories(profile_dir, ec);
    // 清理上一次异常退出留下的端口文件，避免读到过期端口
    std::filesystem::remove(profile_dir / "DevToolsActivePort", ec);

    std::vector<std::string> args;
    args.push_back(executable);
    args.push_back("--remote-debugging-port=" + std::to_string(config.port));
    args.push_back("--user-data-dir=" + profile_dir.string());
    args.push_back("--no-first-run");
    args.push_back("--no-default-browser-check");
    args.push_back("--disable-background-networking");
    args.push_back("--disable-blink-features=AutomationControlled");
    if (!visible) {
        args.push_back(legacy_headless ? "--headless" : "--headless=new");
        args.push_back("--disable-gpu");
    }
    args.push_back("about:blank");

    LOG_INFO("BrowserSession: launching {} (visible={}, profile={})", executable, visible,
             profile_dir.string());
    const Subprocess proc = Platform::LaunchProcess(args);
    if (proc.pid <= 0) {
        throw std::runtime_error("无法启动浏览器进程: " + executable);
    }

    int resolved_port = 0;
    bool handed_off = false;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(kLaunchTimeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        const int probe_port = ReadDevToolsActivePort(profile_dir).value_or(config.port);
        if (ProbeDevToolsPortLocked(probe_port, 600)) {
            resolved_port = probe_port;
            break;
        }

        if (!Platform::IsProcessAlive(proc.pid)) {
            // Chrome 可能把启动请求交接给已有实例后自身退出；
            // 若配置端口此时有 CDP 服务，按 attach 语义处理。
            if (ProbeDevToolsPortLocked(config.port, 600)) {
                resolved_port = config.port;
                handed_off = true;
                break;
            }
            throw std::runtime_error(
                "浏览器进程启动后立即退出。可能原因：调试端口被占用、"
                "配置文件被其他浏览器实例锁定，或被安全软件拦截。");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kLaunchPollIntervalMs));
    }

    if (resolved_port == 0) {
        if (Platform::IsProcessAlive(proc.pid)) {
            Platform::KillProcess(proc.pid, true);
        }
        throw std::runtime_error("浏览器启动超时（15 秒）。调试端口 " +
                                 std::to_string(config.port) + " 未就绪。");
    }

    pid_ = handed_off ? -1 : proc.pid;
    launched_by_us_ = !handed_off;
    port_ = resolved_port;
    ConnectToPageTargetLocked(port_);
    state_ = State::ready;
    LOG_INFO("BrowserSession: browser ready on port {} (launched_by_us={}, headless={})",
             port_, launched_by_us_, !visible);
}

bool BrowserSession::ProbeDevToolsPortLocked(int port, int timeout_ms) {
    try {
        const std::string body =
            GetDevToolsHttpLocked(port, "/json/version", false, timeout_ms);
        const nlohmann::json version = nlohmann::json::parse(body);
        return version.contains("webSocketDebuggerUrl");
    } catch (const std::exception&) {
        return false;
    }
}

void BrowserSession::ConnectToPageTargetLocked(int port) {
    auto select_page = [](const nlohmann::json& targets, std::string& ws_url) -> bool {
        if (!targets.is_array()) return false;
        for (const auto& target : targets) {
            if (!target.is_object()) continue;
            if (target.value("type", "") != "page") continue;
            const std::string url = target.value("url", "");
            if (url.rfind("devtools://", 0) == 0) continue;
            const std::string debugger_url = target.value("webSocketDebuggerUrl", "");
            if (debugger_url.empty()) continue;
            ws_url = debugger_url;
            return true;
        }
        return false;
    };

    std::string ws_url;
    const std::string list_body = GetDevToolsHttpLocked(port, "/json/list", false, 3000);
    nlohmann::json targets;
    try {
        targets = nlohmann::json::parse(list_body);
    } catch (const std::exception&) {
        targets = nlohmann::json::array();
    }

    if (!select_page(targets, ws_url)) {
        const std::string new_body = GetDevToolsHttpLocked(port, "/json/new?about:blank", true, 3000);
        const nlohmann::json created = nlohmann::json::parse(new_body);
        ws_url = created.value("webSocketDebuggerUrl", "");
        if (ws_url.empty()) {
            throw std::runtime_error("无法在浏览器中创建调试页面。");
        }
    }

    if (!ws_.Connect(ws_url, nullptr, kLocalNoProxy)) {
        throw std::runtime_error("已检测到浏览器调试端口 " + std::to_string(port) +
                                 "，但 WebSocket 连接失败: " + ws_.last_error());
    }
    next_id_ = 0;  // 新连接从 1 开始分配请求 id
}

void BrowserSession::EnsureReadyLocked() {
    if (state_ == State::ready) {
        const bool transport_alive = ws_.IsConnected();
        const bool process_alive =
            !launched_by_us_ || pid_ <= 0 || Platform::IsProcessAlive(pid_);
        if (transport_alive && process_alive) return;
        MarkDisconnectedLocked("浏览器连接已断开");
    }

    if (external_disconnect_) {
        throw std::runtime_error(kDisconnectMessage);
    }

    StartLocked(ProsophorConfig::GetInstance().browser.visible);
}

void BrowserSession::MarkDisconnectedLocked(const std::string& reason) {
    LOG_WARN("BrowserSession: disconnected: {}", reason);
    external_disconnect_ = true;
    if (launched_by_us_ && pid_ > 0 && Platform::IsProcessAlive(pid_)) {
        Platform::KillProcess(pid_, true);
    }
    ws_.Close();
    state_ = State::error;
    launched_by_us_ = false;
    pid_ = -1;
    port_ = 0;
}

void BrowserSession::ReleaseResourcesLocked() {
    if (launched_by_us_ && pid_ > 0 && Platform::IsProcessAlive(pid_)) {
        Platform::KillProcess(pid_, true);
    }
    ws_.Close();
    state_ = State::idle;
    launched_by_us_ = false;
    external_disconnect_ = false;
    pid_ = -1;
    port_ = 0;
}

// ── CDP 传输 ────────────────────────────────────────────────────────────────

std::string BrowserSession::GetDevToolsHttpLocked(int port, const std::string& path, bool put,
                                                  int timeout_ms) {
    HttpRequest request;
    request.url = "http://127.0.0.1:" + std::to_string(port) + path;
    request.timeout_ms = timeout_ms;
    request.connect_timeout_ms = std::min(timeout_ms, 1500);
    request.no_proxy = kLocalNoProxy;

    HttpResponse response = put ? HttpClient::Instance().Put(request)
                                : HttpClient::Instance().Get(request);
    if (response.failed()) {
        throw std::runtime_error(
            "浏览器调试端口请求失败: " + path +
            (response.error_msg.empty()
                 ? " (HTTP " + std::to_string(response.status_code) + ")"
                 : " (" + response.error_msg + ")"));
    }
    return response.body;
}

nlohmann::json BrowserSession::SendCommandLocked(const std::string& method,
                                                 const nlohmann::json& params,
                                                 int timeout_ms) {
    if (!ws_.IsConnected()) {
        MarkDisconnectedLocked("WebSocket 未连接");
        throw std::runtime_error(kDisconnectMessage);
    }

    const int id = ++next_id_;
    nlohmann::json request;
    request["id"] = id;
    request["method"] = method;
    request["params"] = params;
    if (!ws_.SendText(request.dump())) {
        MarkDisconnectedLocked("发送失败: " + ws_.last_error());
        throw std::runtime_error(kDisconnectMessage);
    }

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    while (true) {
        std::string message;
        const CURLcode recv_code = RecvMessageLocked(message, deadline);
        if (recv_code == CURLE_AGAIN) {
            throw std::runtime_error("浏览器操作超时（" + method + "，" +
                                     std::to_string(timeout_ms) +
                                     " 毫秒）。可尝试 browser_close 后重新 browser_open。");
        }
        if (recv_code != CURLE_OK) {
            MarkDisconnectedLocked("接收失败");
            throw std::runtime_error(kDisconnectMessage);
        }

        nlohmann::json response;
        try {
            response = nlohmann::json::parse(message);
        } catch (const std::exception&) {
            LOG_WARN("BrowserSession: 忽略非 JSON 的 CDP 消息");
            continue;
        }

        // 不带 id 的 method 消息是 CDP 事件（未 enable 各域时几乎不会出现）
        if (response.contains("method") && !response.contains("id")) {
            const std::string event = response.value("method", "");
            if (event == "Inspector.detached" || event == "Target.detachedFromTarget") {
                MarkDisconnectedLocked(event);
                throw std::runtime_error(kDisconnectMessage);
            }
            continue;
        }

        if (!response.contains("id") || !response["id"].is_number_integer()) continue;
        if (response["id"].get<int>() != id) {
            LOG_DEBUG("BrowserSession: 丢弃过期响应 id={}", response["id"].dump());
            continue;
        }

        if (response.contains("error")) {
            const nlohmann::json& error = response["error"];
            const int code = error.value("code", 0);
            const std::string message_text = error.value("message", "unknown error");
            const std::string mapped = MapCdpError(method, code, message_text);
            if (IsDisconnectMessage(mapped)) {
                MarkDisconnectedLocked(message_text);
            }
            throw std::runtime_error(mapped);
        }
        return response.value("result", nlohmann::json::object());
    }
}

CURLcode BrowserSession::RecvMessageLocked(std::string& out,
                                           std::chrono::steady_clock::time_point deadline) {
    out.clear();
    while (std::chrono::steady_clock::now() < deadline) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        const int remaining_ms = static_cast<int>(remaining.count());
        if (remaining_ms <= 0) break;

        int flags = 0;
        curl_off_t bytesleft = 0;
        std::vector<uint8_t> chunk;
        const CURLcode recv_code = ws_.Recv(chunk, &flags, remaining_ms, &bytesleft);
        if (recv_code == CURLE_AGAIN) continue;
        if (recv_code != CURLE_OK) return recv_code;

        if (flags & CURLWS_CLOSE) return CURLE_GOT_NOTHING;
        if (flags & (CURLWS_PING | CURLWS_PONG)) continue;

        out.append(reinterpret_cast<const char*>(chunk.data()), chunk.size());
        if (out.size() > kMaxWsMessageBytes) return CURLE_WRITE_ERROR;

        // 帧内还有数据（bytesleft > 0）或后续还有分片（CURLWS_CONT）时继续收
        if (bytesleft == 0 && (flags & CURLWS_CONT) == 0) return CURLE_OK;
    }
    return CURLE_AGAIN;
}

nlohmann::json BrowserSession::EvaluateLocked(const std::string& expression, int timeout_ms) {
    nlohmann::json params = {
        {"expression", expression},
        {"returnByValue", true},
        {"awaitPromise", true},
        {"userGesture", true},
    };
    nlohmann::json result = SendCommandLocked("Runtime.evaluate", params, timeout_ms);
    if (result.contains("exceptionDetails")) {
        std::string description;
        const nlohmann::json& details = result["exceptionDetails"];
        if (details.contains("exception") && details["exception"].contains("description")) {
            description = details["exception"]["description"].get<std::string>();
        } else {
            description = details.value("text", "unknown error");
        }
        throw std::runtime_error("JavaScript 执行出错: " +
                                 browser_js::TruncateUtf8(description, 500));
    }
    return result.value("result", nlohmann::json::object());
}

std::optional<nlohmann::json> BrowserSession::EvaluateValueLocked(
    const std::string& expression, int timeout_ms) {
    const nlohmann::json result = EvaluateLocked(expression, timeout_ms);
    if (result.value("type", "") == "undefined") return std::nullopt;
    if (result.contains("value")) return result["value"];
    if (result.contains("unserializableValue")) {
        return result["unserializableValue"].dump();
    }
    return std::nullopt;
}

BrowserPageState BrowserSession::ReadPageStateLocked(int timeout_ms) {
    BrowserPageState page;
    const std::optional<nlohmann::json> value = EvaluateValueLocked(
        "(() => ({url: location.href, title: document.title}))()", timeout_ms);
    if (value && value->is_object()) {
        page.url = value->value("url", "");
        page.title = value->value("title", "");
    }
    return page;
}

// ── 页面操作 ────────────────────────────────────────────────────────────────

BrowserPageState BrowserSession::Navigate(const std::string& url) {
    auto lock = AcquireLock();
    EnsureReadyLocked();

    const std::string target_url = browser_js::NormalizeUrl(url);
    if (target_url.empty()) {
        throw std::runtime_error("URL 不能为空。");
    }

    // 先打导航标记：跨文档导航后标记消失，可判断新文档是否已提交
    try {
        EvaluateLocked(browser_js::BuildSetNavigationMarkerExpression(GenerateUuid()), 2000);
    } catch (const std::exception& e) {
        LOG_DEBUG("BrowserSession: 设置导航标记失败: {}", e.what());
    }

    const nlohmann::json nav_result =
        SendCommandLocked("Page.navigate", {{"url", target_url}}, 30000);
    const std::string error_text = nav_result.value("errorText", "");
    if (!error_text.empty()) {
        throw std::runtime_error(MapNavigationError(target_url, error_text));
    }

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(kNavigationTimeoutMs);
    while (std::chrono::steady_clock::now() < deadline) {
        std::optional<nlohmann::json> state;
        try {
            state = EvaluateValueLocked(browser_js::BuildNavigationStateExpression(), 3000);
        } catch (const std::exception& e) {
            if (!IsRetryableNavigationError(e.what())) throw;
            std::this_thread::sleep_for(std::chrono::milliseconds(kNavigationPollIntervalMs));
            continue;
        }

        if (state && state->is_object()) {
            const std::string current_url = state->value("url", "");
            const std::string ready_state = state->value("ready", "");
            const std::string marker = state->value("marker", "undefined");

            if (current_url.rfind("chrome-error://", 0) == 0) {
                throw std::runtime_error("页面无法访问（浏览器错误页）: " + current_url);
            }

            const bool new_document = (marker == "undefined");
            const bool same_document = (!new_document && current_url == target_url);
            if ((new_document || same_document) && ready_state == "complete") {
                return BrowserPageState{current_url, state->value("title", "")};
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(kNavigationPollIntervalMs));
    }

    throw std::runtime_error("页面加载超时（30 秒）。可先用 browser_screenshot 查看当前状态，或稍后重试。");
}

std::string BrowserSession::GetContent(const std::string& selector, bool html, int max_length) {
    auto lock = AcquireLock();
    EnsureReadyLocked();

    const std::optional<nlohmann::json> value =
        EvaluateValueLocked(browser_js::BuildGetContentExpression(selector, html), 15000);
    if (!value || !value->is_object() || !value->value("found", false)) {
        if (selector.empty()) {
            throw std::runtime_error("读取页面内容失败。");
        }
        throw std::runtime_error("未找到元素: " + selector +
                                 "。建议先用 browser_get_content（不带 selector）或 "
                                 "browser_screenshot 确认页面结构。");
    }

    const std::string content = value->value("value", std::string(""));
    const size_t max_chars = static_cast<size_t>(std::clamp(max_length, 1000, 48000));

    std::string result;
    try {
        const BrowserPageState page = ReadPageStateLocked(3000);
        result = "当前URL: " + page.url + "\n标题: " + page.title + "\n";
    } catch (const std::exception&) {
        // 页面状态读取失败不阻断内容返回
    }
    result += "选择器: " + (selector.empty() ? std::string("document") : selector) + "\n";
    result += "格式: " + std::string(html ? "html" : "text") + "\n\n";

    const std::string shown = browser_js::TruncateUtf8(content, max_chars);
    result += shown;
    if (shown.size() != content.size()) {
        result += "\n\n[内容已截断: 共 " + std::to_string(browser_js::Utf8Length(content)) +
                  " 字符，仅显示前 " + std::to_string(max_chars) +
                  " 个。可用更精确的 selector 缩小范围。]";
    }
    return result;
}

std::string BrowserSession::Click(const std::string& selector, const std::string& text) {
    auto lock = AcquireLock();
    EnsureReadyLocked();

    if (selector.empty() && text.empty()) {
        throw std::runtime_error("selector 和 text 至少提供一个。");
    }

    const std::optional<nlohmann::json> target =
        EvaluateValueLocked(browser_js::BuildClickExpression(selector, text), 10000);
    if (!target || !target->is_object()) {
        throw std::runtime_error("点击操作无法定位元素。");
    }
    if (target->value("error", "") == "invalid_selector") {
        throw std::runtime_error("selector 不是合法的 CSS 选择器: " + selector);
    }
    if (!target->value("found", false)) {
        if (!selector.empty()) {
            throw std::runtime_error("未找到元素: " + selector +
                                     "。建议先用 browser_get_content（不带 selector）或 "
                                     "browser_screenshot 确认页面结构。");
        }
        throw std::runtime_error("未找到可见文本包含 “" + text + "” 的可点击元素。");
    }
    if (!target->value("visible", true)) {
        throw std::runtime_error("元素存在但不可见: " +
                                 (selector.empty() ? text : selector));
    }

    const double x = target->value("x", 0.0);
    const double y = target->value("y", 0.0);
    SendCommandLocked("Input.dispatchMouseEvent",
                      {{"type", "mouseMoved"}, {"x", x}, {"y", y}, {"button", "none"},
                       {"buttons", 0}},
                      5000);
    SendCommandLocked("Input.dispatchMouseEvent",
                      {{"type", "mousePressed"}, {"x", x}, {"y", y}, {"button", "left"},
                       {"buttons", 1}, {"clickCount", 1}},
                      5000);
    SendCommandLocked("Input.dispatchMouseEvent",
                      {{"type", "mouseReleased"}, {"x", x}, {"y", y}, {"button", "left"},
                       {"buttons", 0}, {"clickCount", 1}},
                      5000);

    std::string label = target->value("text", "");
    if (label.empty()) label = target->value("tag", "");
    return "已点击: " + label + "（坐标 " + std::to_string(static_cast<int>(x)) + "," +
           std::to_string(static_cast<int>(y)) + "）";
}

std::string BrowserSession::Type(const std::string& selector, const std::string& text,
                                 bool clear) {
    auto lock = AcquireLock();
    EnsureReadyLocked();

    if (selector.empty()) throw std::runtime_error("输入框 selector 不能为空。");
    if (text.empty()) throw std::runtime_error("要输入的文本不能为空。");

    const std::optional<nlohmann::json> focus =
        EvaluateValueLocked(browser_js::BuildFocusExpression(selector), 10000);
    if (!focus || !focus->is_object() || !focus->value("found", false)) {
        throw std::runtime_error("未找到元素: " + selector +
                                 "。建议先用 browser_get_content 确认页面结构。");
    }
    if (!focus->value("editable", false)) {
        throw std::runtime_error("目标不是可编辑元素: " + selector + "（" +
                                 focus->value("tag", std::string("unknown")) +
                                 "）。请换用 input/textarea 的选择器。");
    }

    if (clear) {
        EvaluateValueLocked(browser_js::BuildClearExpression(selector), 10000);
    }

    try {
        SendCommandLocked("Input.insertText", {{"text", text}}, 10000);
        return "已向 " + selector + " 输入 " + std::to_string(browser_js::Utf8Length(text)) +
               " 个字符";
    } catch (const std::runtime_error& e) {
        if (IsDisconnectMessage(e.what())) throw;
        LOG_WARN("BrowserSession: Input.insertText 失败({})，回退 JS 注入", e.what());
    }

    const std::optional<nlohmann::json> set =
        EvaluateValueLocked(browser_js::BuildSetValueExpression(selector, text), 10000);
    if (!set || !set->is_object() || !set->value("ok", false)) {
        throw std::runtime_error("输入失败: " + selector + "。");
    }
    return "已向 " + selector + " 输入 " + std::to_string(browser_js::Utf8Length(text)) +
           " 个字符（JS 注入模式）";
}

std::string BrowserSession::Scroll(const std::string& direction, int amount) {
    auto lock = AcquireLock();
    EnsureReadyLocked();

    const bool up = (direction == "up");
    const int pixels = std::clamp(amount, 1, 10000);
    const int delta = up ? -pixels : pixels;
    const std::string expression = "(() => { window.scrollBy(0, " + std::to_string(delta) +
                                   "); return {x: window.scrollX, y: window.scrollY}; })()";

    const std::optional<nlohmann::json> value = EvaluateValueLocked(expression, 10000);
    int scroll_y = 0;
    if (value && value->is_object()) scroll_y = value->value("y", 0);

    return "已" + std::string(up ? "向上" : "向下") + "滚动 " + std::to_string(pixels) +
           "px（scrollY=" + std::to_string(scroll_y) + "）";
}

void BrowserSession::WaitForSelector(const std::string& selector, int timeout_ms) {
    auto lock = AcquireLock();
    EnsureReadyLocked();

    if (selector.empty()) throw std::runtime_error("selector 不能为空。");

    const int timeout = std::clamp(timeout_ms, 100, 120000);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout);
    while (std::chrono::steady_clock::now() < deadline) {
        try {
            const std::optional<nlohmann::json> value =
                EvaluateValueLocked(browser_js::BuildSelectorExistsExpression(selector), 3000);
            if (value && value->is_boolean() && value->get<bool>()) return;
        } catch (const std::exception& e) {
            if (!IsRetryableNavigationError(e.what())) throw;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    throw std::runtime_error("等待元素超时（" + std::to_string(timeout) + " 毫秒）: " +
                             selector + "。页面可能未加载完成或选择器不正确。");
}

std::string BrowserSession::ExecuteJs(const std::string& script) {
    auto lock = AcquireLock();
    EnsureReadyLocked();

    if (script.empty()) throw std::runtime_error("要执行的 JavaScript 不能为空。");

    const std::optional<nlohmann::json> value = EvaluateValueLocked(script, 30000);
    if (!value) return "undefined";

    const std::string serialized = value->is_string() ? value->get<std::string>() : value->dump();
    const std::string shown = browser_js::TruncateUtf8(serialized, kExecuteJsMaxChars);
    if (shown.size() == serialized.size()) return shown;
    return shown + "\n\n[结果已截断: 共 " +
           std::to_string(browser_js::Utf8Length(serialized)) + " 字符，仅显示前 " +
           std::to_string(kExecuteJsMaxChars) + " 个。]";
}

std::string BrowserSession::Screenshot(bool full_page, const std::string& path,
                                       std::string* out_path) {
    if (out_path) out_path->clear();
    auto lock = AcquireLock();
    EnsureReadyLocked();

    BrowserPageState page;
    try {
        page = ReadPageStateLocked(3000);
    } catch (const std::exception&) {
        // 页面状态读不到不阻断截图
    }
    if (page.url.empty() || page.url == "about:blank") {
        throw std::runtime_error("当前是空白页，请先使用 browser_navigate 打开网页后再截图。");
    }

    nlohmann::json params = {{"format", "png"}, {"fromSurface", true}};
    if (full_page) {
        try {
            const nlohmann::json metrics =
                SendCommandLocked("Page.getLayoutMetrics", nlohmann::json::object(), 5000);
            const nlohmann::json size = metrics.contains("cssContentSize")
                                            ? metrics["cssContentSize"]
                                            : metrics.value("contentSize",
                                                            nlohmann::json::object());
            const double width = std::clamp(size.value("width", 800.0), 1.0,
                                            static_cast<double>(kScreenshotMaxWidth));
            const double height = std::clamp(size.value("height", 600.0), 1.0,
                                             static_cast<double>(kScreenshotMaxHeight));
            params["captureBeyondViewport"] = true;
            params["clip"] = {{"x", 0},        {"y", 0},     {"width", width},
                              {"height", height}, {"scale", 1}};
        } catch (const std::exception& e) {
            LOG_WARN("BrowserSession: getLayoutMetrics 失败({})，回退可视区域截图", e.what());
        }
    }

    const nlohmann::json result =
        SendCommandLocked("Page.captureScreenshot", params, 20000);
    const std::string encoded = result.value("data", "");
    if (encoded.empty()) {
        throw std::runtime_error("截图失败：浏览器未返回图像数据。");
    }
    const std::optional<std::vector<uint8_t>> bytes = Base64Decode(encoded);
    if (!bytes) {
        throw std::runtime_error("截图失败：图像数据解码失败。");
    }

    std::filesystem::path save_path;
    if (!path.empty()) {
        save_path = std::filesystem::path(ExpandHome(path));
    } else {
        const std::filesystem::path directory =
            browser_detect::ResolveScreenshotDir(ProsophorConfig::GetInstance().browser);
        EnsureDirectory(directory.string());
        const std::string timestamp = SystemClock::FormatCurrentTime("%Y%m%d_%H%M%S");
        const int64_t millis = SystemClock::GetCurrentTimeMillis() % 1000;
        save_path = directory / ("screenshot_" + timestamp + "_" + std::to_string(millis) +
                                 ".png");
    }

    if (!save_path.parent_path().empty()) {
        std::error_code ec;
        std::filesystem::create_directories(save_path.parent_path(), ec);
    }
    std::ofstream file(save_path, std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("截图已生成但保存失败: " + save_path.string());
    }
    file.write(reinterpret_cast<const char*>(bytes->data()),
               static_cast<std::streamsize>(bytes->size()));
    const bool write_ok = file.good();
    file.close();
    if (!write_ok) {
        throw std::runtime_error("截图已生成但写入失败: " + save_path.string());
    }
    if (out_path) *out_path = save_path.string();

    const PngSize size = ParsePngSize(*bytes);
    std::string result_text = "截图已保存: " + save_path.string();
    if (size.width > 0 && size.height > 0) {
        result_text += "（PNG, " + std::to_string(size.width) + "x" +
                       std::to_string(size.height) + "）";
    }
    result_text += "\n页面: " + page.title + "\nURL: " + page.url;

    try {
        const std::optional<nlohmann::json> brief =
            EvaluateValueLocked(ReadBodyTextBrief(), 3000);
        if (brief && brief->is_string()) {
            const std::string text = brief->get<std::string>();
            if (!text.empty()) result_text += "\n页面文本摘要: " + text;
        }
    } catch (const std::exception&) {
        // 摘要失败不影响截图结果
    }
    return result_text;
}

}  // namespace prosophor
