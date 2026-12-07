// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "services/im_bot_internal.h"

#ifndef PROSOPHOR_NO_WS_CLIENT

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include "common/log_wrapper.h"
#include "common/time_wrapper.h"
#include "network/curl_client.h"
#include "network/websocket_client.h"

namespace prosophor {

namespace {

constexpr const char* kTokenUrl = "https://bots.qq.com/app/getAppAccessToken";
constexpr const char* kGatewayUrl = "https://api.sgroup.qq.com/gateway/bot";
constexpr const char* kGroupMessageUrlPrefix = "https://api.sgroup.qq.com/v2/groups/";

/// 群消息事件（GROUP_AND_C2C_EVENT + 群消息权限位）
constexpr int kGroupIntents = (1 << 25) | (1 << 26);
constexpr size_t kRecentMessageCache = 200;
constexpr int kRecvTimeoutMs = 500;

/// 官方 QQ 机器人传输：WebSocket 网关 + 心跳/重连 + 群 @ 入站 + 被动回复。
class QqBotWorker : public ImBotWorkerBase {
public:
    explicit QqBotWorker(ImBotConfig config) : ImBotWorkerBase(std::move(config)) {}

protected:
    bool StartTransport() override;
    void StopTransport() override;
    bool SendText(const Outgoing& msg) override;

private:
    void WsLoop();
    void RunGatewaySession(WebSocketClient& ws, const std::string& token);
    void SendHeartbeat(WebSocketClient& ws, long long last_s);
    void HandleGroupAtMessage(const nlohmann::json& d);
    std::string EnsureAccessToken();
    void InvalidateAccessToken();
    std::string FetchGatewayUrl(const std::string& token);
    bool IsDuplicateMessage(const std::string& msg_id);

    std::thread ws_thread_;

    std::mutex token_mutex_;
    std::string access_token_;
    SteadyClock::TimePoint token_expiry_ = SteadyClock::Now();

    // ── ws 线程独占 ──
    std::deque<std::string> recent_msg_ids_;
    std::unordered_set<std::string> recent_msg_id_set_;
    int heartbeat_interval_ms_ = 30000;
};

bool QqBotWorker::StartTransport() {
    ws_thread_ = std::thread([this]() { WsLoop(); });
    return true;
}

void QqBotWorker::StopTransport() {
    if (ws_thread_.joinable()) ws_thread_.join();
}

// ── WebSocket 主循环 ────────────────────────────────────────────────────────

void QqBotWorker::WsLoop() {
    int backoff_ms = 1000;
    while (!IsStopping()) {
        std::string token = EnsureAccessToken();
        if (token.empty()) {
            SleepInterruptible(backoff_ms);
            backoff_ms = std::min(backoff_ms * 2, 60000);
            continue;
        }

        std::string gateway_url = FetchGatewayUrl(token);
        if (gateway_url.empty()) {
            SleepInterruptible(backoff_ms);
            backoff_ms = std::min(backoff_ms * 2, 60000);
            continue;
        }

        WebSocketClient ws;
        HeaderList headers;
        const std::string auth = "Authorization: QQBot " + token;
        headers.append(auth.c_str());
        if (!ws.Connect(gateway_url, headers.get())) {
            LOG_WARN("ImBot[{}]: websocket connect failed: {}", config().id,
                     ws.last_error());
            SleepInterruptible(backoff_ms);
            backoff_ms = std::min(backoff_ms * 2, 60000);
            continue;
        }

        LOG_INFO("ImBot[{}]: QQ websocket connected", config().id);
        backoff_ms = 1000;
        RunGatewaySession(ws, token);
        ws.Close();

        if (IsStopping()) break;
        SleepInterruptible(backoff_ms);
        backoff_ms = std::min(backoff_ms * 2, 60000);
    }
}

void QqBotWorker::RunGatewaySession(WebSocketClient& ws, const std::string& token) {
    long long last_s = 0;
    bool heartbeat_scheduled = false;
    SteadyClock::TimePoint next_heartbeat = SteadyClock::Now();

    while (!IsStopping()) {
        std::vector<uint8_t> chunk;
        int flags = 0;
        curl_off_t bytesleft = 0;
        CURLcode rc = ws.Recv(chunk, &flags, kRecvTimeoutMs, &bytesleft);

        if (rc == CURLE_AGAIN) {
            if (heartbeat_scheduled && SteadyClock::Now() >= next_heartbeat) {
                SendHeartbeat(ws, last_s);
                next_heartbeat = SteadyClock::Now() + Milliseconds(heartbeat_interval_ms_);
            }
            continue;
        }
        if (rc != CURLE_OK) {
            LOG_WARN("ImBot[{}]: websocket recv error: {}", config().id,
                     ws.last_error());
            return;
        }

        std::string payload(chunk.begin(), chunk.end());
        while (bytesleft > 0 && !IsStopping()) {
            std::vector<uint8_t> more;
            curl_off_t more_left = 0;
            CURLcode rc2 = ws.Recv(more, &flags, 5000, &more_left);
            if (rc2 != CURLE_OK) {
                LOG_WARN("ImBot[{}]: websocket fragmented recv error: {}", config().id,
                         ws.last_error());
                return;
            }
            payload.append(more.begin(), more.end());
            bytesleft = more_left;
        }

        auto event = nlohmann::json::parse(payload, nullptr, false);
        if (event.is_discarded() || !event.is_object()) continue;
        if (event.contains("s") && event["s"].is_number()) {
            last_s = event["s"].get<long long>();
        }

        const int op = event.value("op", -1);
        if (op == 10) {
            const auto& hello = event["d"];
            if (hello.is_object() && hello.contains("heartbeat_interval") &&
                hello["heartbeat_interval"].is_number()) {
                heartbeat_interval_ms_ = hello["heartbeat_interval"].get<int>();
            }
            nlohmann::json identify = {
                {"op", 2},
                {"d", {
                    {"token", "QQBot " + token},
                    {"intents", kGroupIntents},
                    {"shard", {0, 1}},
                    {"properties", nlohmann::json::object()}
                }}
            };
            if (!ws.SendText(identify.dump())) {
                LOG_WARN("ImBot[{}]: identify send failed: {}", config().id,
                         ws.last_error());
                return;
            }
            heartbeat_scheduled = true;
            next_heartbeat = SteadyClock::Now() + Milliseconds(heartbeat_interval_ms_);
            LOG_INFO("ImBot[{}]: QQ identify sent (heartbeat {}ms)", config().id,
                     heartbeat_interval_ms_);
        } else if (op == 0) {
            const std::string type = event.value("t", "");
            if (type == "GROUP_AT_MESSAGE_CREATE" && event.contains("d")) {
                HandleGroupAtMessage(event["d"]);
            } else if (type == "READY") {
                LOG_INFO("ImBot[{}]: QQ gateway ready", config().id);
            }
        } else if (op == 7 || op == 9) {
            LOG_WARN("ImBot[{}]: QQ gateway requested reconnect (op {})", config().id,
                     op);
            return;
        }

        if (heartbeat_scheduled && SteadyClock::Now() >= next_heartbeat) {
            SendHeartbeat(ws, last_s);
            next_heartbeat = SteadyClock::Now() + Milliseconds(heartbeat_interval_ms_);
        }
    }
}

void QqBotWorker::SendHeartbeat(WebSocketClient& ws, long long last_s) {
    nlohmann::json heartbeat = {
        {"op", 1},
        {"d", last_s > 0 ? nlohmann::json(last_s) : nlohmann::json(nullptr)}
    };
    if (!ws.SendText(heartbeat.dump())) {
        LOG_WARN("ImBot[{}]: heartbeat send failed: {}", config().id, ws.last_error());
    }
}

// ── 入站 ────────────────────────────────────────────────────────────────────

void QqBotWorker::HandleGroupAtMessage(const nlohmann::json& d) {
    if (!d.is_object()) return;

    const std::string msg_id = d.value("id", "");
    const std::string group_openid = d.value("group_openid", "");
    std::string content = ImBotTrim(d.value("content", ""));

    std::string sender_id;
    std::string sender_name;
    if (d.contains("author") && d["author"].is_object()) {
        const auto& author = d["author"];
        sender_id = author.value("member_openid", author.value("id", ""));
        sender_name = author.value("nickname", "");
    }

    if (group_openid.empty() || content.empty()) return;
    if (!msg_id.empty() && IsDuplicateMessage(msg_id)) {
        LOG_DEBUG("ImBot[{}]: duplicate message {} ignored", config().id, msg_id);
        return;
    }
    if (!config().allowed_groups.empty() &&
        std::find(config().allowed_groups.begin(), config().allowed_groups.end(),
                  group_openid) == config().allowed_groups.end()) {
        LOG_DEBUG("ImBot[{}]: group {} not in allowed_groups", config().id,
                  group_openid);
        return;
    }

    const std::string group_tag = ImBotShortTag(group_openid, 6);
    const std::string speaker =
        sender_name.empty() ? ImBotShortTag(sender_id, 6) : sender_name;
    const std::string text =
        "[QQ群 " + group_tag + " · " + speaker + "] " + content;

    TrackReplyTarget(group_openid, msg_id);
    LOG_INFO("ImBot[{}]: QQ group={} sender={} text='{}'", config().id, group_openid,
             sender_id, content);
    SendInbound(text, sender_id, sender_name);
}

bool QqBotWorker::IsDuplicateMessage(const std::string& msg_id) {
    if (recent_msg_id_set_.find(msg_id) != recent_msg_id_set_.end()) return true;
    recent_msg_ids_.push_back(msg_id);
    recent_msg_id_set_.insert(msg_id);
    while (recent_msg_ids_.size() > kRecentMessageCache) {
        recent_msg_id_set_.erase(recent_msg_ids_.front());
        recent_msg_ids_.pop_front();
    }
    return false;
}

// ── 出站 ────────────────────────────────────────────────────────────────────

bool QqBotWorker::SendText(const Outgoing& msg) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        const std::string token = EnsureAccessToken();
        if (token.empty()) return false;

        const std::string url = kGroupMessageUrlPrefix + msg.chat_id + "/messages";
        nlohmann::json body = {
            {"content", msg.content},
            {"msg_type", 0},
            {"msg_id", msg.message_id},
            {"msg_seq", msg.seq}
        };

        HeaderList headers;
        headers.append("Content-Type: application/json");
        const std::string auth = "Authorization: QQBot " + token;
        headers.append(auth.c_str());

        HttpResponse response =
            HttpClient::Instance().Post(url, body.dump(), headers.get(), 15);
        if (response.status_code == 401) {
            InvalidateAccessToken();
            continue;
        }
        if (response.failed()) {
            LOG_WARN("ImBot[{}]: QQ send failed http={} error={}", config().id,
                     response.status_code, response.error_msg);
            return false;
        }

        auto result = nlohmann::json::parse(response.body, nullptr, false);
        if (result.is_discarded() || !result.is_object()) {
            LOG_WARN("ImBot[{}]: QQ send returned invalid body: {}", config().id,
                     response.body);
            return false;
        }
        const int code = result.value("code", 0);
        if (code == 0) {
            LOG_INFO("ImBot[{}]: QQ reply sent (group={} seq={})", config().id,
                     msg.chat_id, msg.seq);
            return true;
        }
        if (code == 100016) {  // 凭证失效：刷新后重试一次
            InvalidateAccessToken();
            continue;
        }
        LOG_WARN("ImBot[{}]: QQ send rejected code={} message={}", config().id, code,
                 result.value("message", ""));
        return false;
    }
    return false;
}

// ── 凭据 / 网关 ─────────────────────────────────────────────────────────────

std::string QqBotWorker::EnsureAccessToken() {
    std::lock_guard<std::mutex> lock(token_mutex_);
    const auto now = SteadyClock::Now();
    if (!access_token_.empty() && now + Seconds(60) < token_expiry_) {
        return access_token_;
    }

    nlohmann::json body = {
        {"appId", config().app_id},
        {"clientSecret", config().client_secret}
    };
    HeaderList headers;
    headers.append("Content-Type: application/json");

    HttpResponse response =
        HttpClient::Instance().Post(kTokenUrl, body.dump(), headers.get(), 15);
    if (response.failed()) {
        LOG_WARN("ImBot[{}]: QQ token request failed http={} error={}", config().id,
                 response.status_code, response.error_msg);
        return "";
    }

    auto result = nlohmann::json::parse(response.body, nullptr, false);
    if (result.is_discarded() || !result.is_object() ||
        !result.contains("access_token")) {
        LOG_WARN("ImBot[{}]: QQ token response invalid: {}", config().id,
                 response.body);
        return "";
    }

    access_token_ = result.value("access_token", "");
    int64_t expires_in = 7200;
    if (result.contains("expires_in")) {
        const auto& value = result["expires_in"];
        if (value.is_string()) {
            try {
                expires_in = std::stoll(value.get<std::string>());
            } catch (...) {
            }
        } else if (value.is_number()) {
            expires_in = value.get<int64_t>();
        }
    }
    token_expiry_ = now + Seconds(std::max<int64_t>(60, expires_in));
    LOG_INFO("ImBot[{}]: QQ access token refreshed (expires_in={}s)", config().id,
             expires_in);
    return access_token_;
}

void QqBotWorker::InvalidateAccessToken() {
    std::lock_guard<std::mutex> lock(token_mutex_);
    access_token_.clear();
}

std::string QqBotWorker::FetchGatewayUrl(const std::string& token) {
    HttpRequest request;
    request.url = kGatewayUrl;
    request.timeout_seconds = 15;

    HeaderList headers;
    const std::string auth = "Authorization: QQBot " + token;
    headers.append(auth.c_str());
    request.headers = headers.get();

    HttpResponse response = HttpClient::Instance().Get(request);
    if (response.failed()) {
        LOG_WARN("ImBot[{}]: QQ gateway request failed http={} error={}", config().id,
                 response.status_code, response.error_msg);
        return "";
    }

    auto result = nlohmann::json::parse(response.body, nullptr, false);
    if (result.is_discarded() || !result.is_object() || !result.contains("url")) {
        LOG_WARN("ImBot[{}]: QQ gateway response invalid: {}", config().id,
                 response.body);
        return "";
    }
    return result.value("url", "");
}

}  // namespace

std::unique_ptr<ImBotWorkerBase> MakeQqBotWorker(const ImBotConfig& config) {
    return std::make_unique<QqBotWorker>(config);
}

}  // namespace prosophor

#endif  // PROSOPHOR_NO_WS_CLIENT
