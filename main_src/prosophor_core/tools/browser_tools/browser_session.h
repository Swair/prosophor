// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <chrono>
#include <mutex>
#include <optional>
#include <string>

#include <nlohmann/json.hpp>

#include "common/noncopyable.h"
#include "config/config.h"
#include "network/websocket_client.h"

namespace prosophor {

/// 一次页面操作后的上下文快照（附带给 LLM 的当前页面信息）。
struct BrowserPageState {
    std::string url;
    std::string title;
};

/// 内建浏览器会话：CDP (Chrome DevTools Protocol) over WebSocket。
///
/// 进程级单例，所有前端（TUI/SDL/Web）与全部会话共享同一个浏览器；
/// 公开方法以 timed_mutex 串行化，保证"定位元素 → 派发输入事件"的原子性。
/// 首次 Open() 时 attach 已存在的调试端口，否则拉起独立 profile 的 Chrome/Edge。
class BrowserSession : public Noncopyable {
public:
    static BrowserSession& GetInstance();

    /// 启动或复用浏览器，返回当前页面状态。visible=false 使用无头模式。
    BrowserPageState Open(bool visible);

    /// 关闭浏览器。自行拉起的进程会被关闭；attach 到的外部浏览器只断开连接。
    void Close();

    BrowserPageState Navigate(const std::string& url);
    std::string GetContent(const std::string& selector, bool html, int max_length);
    /// 点击元素（selector 优先，text 兜底），返回可读结果描述。
    std::string Click(const std::string& selector, const std::string& text);
    /// 向输入框输入文本，返回可读结果描述。
    std::string Type(const std::string& selector, const std::string& text, bool clear);
    std::string Scroll(const std::string& direction, int amount);
    /// 等待元素出现；超时抛错。
    void WaitForSelector(const std::string& selector, int timeout_ms);
    /// 执行 JS 并返回序列化结果（已自截断）。
    std::string ExecuteJs(const std::string& script);
    /// 截图保存为 PNG，返回路径与尺寸描述。
    /// out_path 非空时回填保存路径（供工具层挂载视觉回传）。
    std::string Screenshot(bool full_page, const std::string& path,
                           std::string* out_path = nullptr);

private:
    BrowserSession();
    ~BrowserSession() = default;

    enum class State { idle, starting, ready, error };

    // ── 串行化入口（*Locked 约定：调用方已持有 mutex_）──────────────
    std::unique_lock<std::timed_mutex> AcquireLock();

    BrowserPageState OpenLocked(bool visible);
    void CloseLocked();
    void StartLocked(bool visible);
    void AttachToExistingLocked(const BrowserConfig& config);
    void LaunchLocked(const BrowserConfig& config, bool visible, bool legacy_headless);
    void ConnectToPageTargetLocked(int port);
    bool ProbeDevToolsPortLocked(int port, int timeout_ms);
    void EnsureReadyLocked();
    void MarkDisconnectedLocked(const std::string& reason);
    void ReleaseResourcesLocked();

    // ── CDP 传输 ───────────────────────────────────────────────────
    nlohmann::json SendCommandLocked(const std::string& method,
                                     const nlohmann::json& params, int timeout_ms);
    CURLcode RecvMessageLocked(std::string& out,
                               std::chrono::steady_clock::time_point deadline);
    nlohmann::json EvaluateLocked(const std::string& expression, int timeout_ms);
    std::optional<nlohmann::json> EvaluateValueLocked(const std::string& expression,
                                                      int timeout_ms);
    BrowserPageState ReadPageStateLocked(int timeout_ms);

    // ── 本地调试端口 HTTP 辅助（/json/*）────────────────────────────
    std::string GetDevToolsHttpLocked(int port, const std::string& path, bool put,
                                      int timeout_ms);

    std::timed_mutex mutex_;

    State state_ = State::idle;
    bool visible_ = true;
    bool launched_by_us_ = false;
    bool external_disconnect_ = false;
    int pid_ = -1;
    int port_ = 0;
    int next_id_ = 0;

    WebSocketClient ws_;
};

}  // namespace prosophor
