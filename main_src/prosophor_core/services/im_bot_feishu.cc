// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "services/im_bot_internal.h"

#ifndef PROSOPHOR_NO_WS_CLIENT

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>
#include <utility>
#include <vector>

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include "common/log_wrapper.h"
#include "common/time_wrapper.h"
#include "network/curl_client.h"
#include "network/websocket_client.h"

namespace prosophor {

namespace {

constexpr const char* kFeishuOpenApi = "https://open.feishu.cn";
constexpr const char* kTenantTokenPath = "/open-apis/auth/v3/tenant_access_token/internal";
constexpr const char* kWsEndpointPath = "/callback/ws/endpoint";
constexpr const char* kSendMessageUrl =
    "https://open.feishu.cn/open-apis/im/v1/messages?receive_id_type=chat_id";

constexpr int kRecvTimeoutMs = 500;
constexpr size_t kRecentEventCache = 200;
constexpr int kDefaultPingSec = 120;
constexpr int kTokenRefreshMarginSec = 1800;

constexpr int kFragmentMaxParts = 32;
constexpr size_t kFragmentMaxBytes = 1u << 20;
constexpr size_t kFragmentMaxPending = 64;
constexpr int kFragmentTtlMs = 60000;

constexpr int kTokenInvalidCode1 = 99991661;
constexpr int kTokenInvalidCode2 = 99991663;
constexpr int kTokenInvalidCode3 = 99991668;

// ============================================================================
// 最小 protobuf 编解码（飞书长连接 Frame）
//   message Header { string key = 1; string value = 2; }
//   message Frame {
//     uint64 SeqID = 1; uint64 LogID = 2; int32 service = 3; int32 method = 4;
//     repeated Header headers = 5; string payloadEncoding = 6;
//     string payloadType = 7; bytes payload = 8; string LogIDNew = 9;
//   }
// ============================================================================

struct PbFrame {
    uint64_t seq_id = 0;
    uint64_t log_id = 0;
    int32_t service = 0;
    int32_t method = 0;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string payload;
};

void PbVarint(std::string& out, uint64_t value) {
    while (value >= 0x80) {
        out.push_back(static_cast<char>((value & 0x7F) | 0x80));
        value >>= 7;
    }
    out.push_back(static_cast<char>(value));
}

void PbTag(std::string& out, int field, int wire) {
    PbVarint(out, (static_cast<uint64_t>(field) << 3) | static_cast<uint64_t>(wire));
}

void PbVarintField(std::string& out, int field, uint64_t value) {
    PbTag(out, field, 0);
    PbVarint(out, value);
}

void PbLenField(std::string& out, int field, const std::string& data) {
    PbTag(out, field, 2);
    PbVarint(out, data.size());
    out += data;
}

bool PbReadVarint(const std::string& in, size_t& pos, uint64_t& value) {
    value = 0;
    int shift = 0;
    while (pos < in.size() && shift <= 63) {
        const uint8_t byte = static_cast<uint8_t>(in[pos++]);
        value |= (static_cast<uint64_t>(byte & 0x7F) << shift);
        if (!(byte & 0x80)) return true;
        shift += 7;
    }
    return false;
}

bool PbReadLen(const std::string& in, size_t& pos, std::string& out) {
    uint64_t len = 0;
    if (!PbReadVarint(in, pos, len)) return false;
    if (len > in.size() - pos) return false;
    out.assign(in, pos, static_cast<size_t>(len));
    pos += static_cast<size_t>(len);
    return true;
}

bool PbDecodeHeader(const std::string& in, std::string& key, std::string& value) {
    size_t pos = 0;
    while (pos < in.size()) {
        uint64_t tag = 0;
        if (!PbReadVarint(in, pos, tag)) return false;
        const int field = static_cast<int>(tag >> 3);
        const int wire = static_cast<int>(tag & 7);
        if (wire == 2) {
            std::string str;
            if (!PbReadLen(in, pos, str)) return false;
            if (field == 1) {
                key = std::move(str);
            } else if (field == 2) {
                value = std::move(str);
            }
        } else if (wire == 0) {
            uint64_t dummy = 0;
            if (!PbReadVarint(in, pos, dummy)) return false;
        } else {
            return false;
        }
    }
    return true;
}

bool PbDecodeFrame(const std::string& in, PbFrame& frame) {
    size_t pos = 0;
    while (pos < in.size()) {
        uint64_t tag = 0;
        if (!PbReadVarint(in, pos, tag)) return false;
        const int field = static_cast<int>(tag >> 3);
        const int wire = static_cast<int>(tag & 7);
        if (wire == 0) {
            uint64_t value = 0;
            if (!PbReadVarint(in, pos, value)) return false;
            if (field == 1) {
                frame.seq_id = value;
            } else if (field == 2) {
                frame.log_id = value;
            } else if (field == 3) {
                frame.service = static_cast<int32_t>(value);
            } else if (field == 4) {
                frame.method = static_cast<int32_t>(value);
            }
        } else if (wire == 2) {
            std::string str;
            if (!PbReadLen(in, pos, str)) return false;
            if (field == 5) {
                std::string key;
                std::string value;
                if (PbDecodeHeader(str, key, value)) {
                    frame.headers.emplace_back(std::move(key), std::move(value));
                }
            } else if (field == 8) {
                frame.payload = std::move(str);
            }
            // 6/7/9 字段（payloadEncoding/payloadType/LogIDNew）本实现不消费
        } else {
            return false;
        }
    }
    return true;
}

std::string PbEncodeFrame(const PbFrame& frame) {
    std::string out;
    PbVarintField(out, 1, frame.seq_id);
    PbVarintField(out, 2, frame.log_id);
    PbVarintField(out, 3, static_cast<uint64_t>(static_cast<int64_t>(frame.service)));
    PbVarintField(out, 4, static_cast<uint64_t>(static_cast<int64_t>(frame.method)));
    for (const auto& [key, value] : frame.headers) {
        std::string header;
        PbLenField(header, 1, key);
        PbLenField(header, 2, value);
        PbLenField(out, 5, header);
    }
    if (!frame.payload.empty()) PbLenField(out, 8, frame.payload);
    return out;
}

bool WsSendFrame(WebSocketClient& ws, const PbFrame& frame) {
    const std::string data = PbEncodeFrame(frame);
    return ws.Send(reinterpret_cast<const uint8_t*>(data.data()), data.size(), true);
}

std::string HeaderValue(const PbFrame& frame, const std::string& key) {
    for (const auto& [k, v] : frame.headers) {
        if (k == key) return v;
    }
    return "";
}

int64_t ParseServiceId(const std::string& url) {
    const size_t pos = url.find("service_id=");
    if (pos == std::string::npos) return -1;
    size_t end = url.find('&', pos);
    if (end == std::string::npos) end = url.size();
    try {
        return std::stoll(url.substr(pos + 11, end - pos - 11));
    } catch (...) {
        return -1;
    }
}

int ParseIntField(const nlohmann::json& json, const char* key, int fallback) {
    if (!json.contains(key)) return fallback;
    const auto& value = json[key];
    if (value.is_number_integer()) return value.get<int>();
    if (value.is_string()) {
        try {
            return std::stoi(value.get<std::string>());
        } catch (...) {
            return fallback;
        }
    }
    return fallback;
}

// ============================================================================
// 飞书 worker：WebSocket 长连接（无需公网地址）
// ============================================================================

class FeishuBotWorker : public ImBotWorkerBase {
public:
    explicit FeishuBotWorker(ImBotConfig config) : ImBotWorkerBase(std::move(config)) {}

protected:
    bool StartTransport() override;
    void StopTransport() override;
    bool SendText(const Outgoing& msg) override;

private:
    struct Fragment {
        int sum = 0;
        std::map<int, std::string> parts;
        size_t bytes = 0;
        SteadyClock::TimePoint expires = SteadyClock::Now();
    };

    struct WsEndpoint {
        std::string url;
        int64_t service_id = -1;
        int ping_interval_sec = kDefaultPingSec;
    };

    void WsLoop();
    void RunSession(WebSocketClient& ws, int64_t service_id, int ping_interval_sec);
    bool FetchWsEndpoint(WsEndpoint& endpoint);
    void HandleEvent(const nlohmann::json& envelope);
    bool RetrievePayload(const PbFrame& frame, std::string& payload);
    bool IsDuplicateEvent(const std::string& event_id);
    void AckFrame(WebSocketClient& ws, const PbFrame& frame);
    std::string EnsureTenantToken();
    void InvalidateTenantToken();

    std::thread ws_thread_;

    std::mutex token_mutex_;
    std::string tenant_token_;
    SteadyClock::TimePoint token_expiry_ = SteadyClock::Now();

    // ── ws 线程独占 ──
    std::map<std::string, Fragment> fragments_;
    std::deque<std::string> recent_event_ids_;
    std::unordered_set<std::string> recent_event_id_set_;
};

bool FeishuBotWorker::StartTransport() {
    ws_thread_ = std::thread([this]() { WsLoop(); });
    return true;
}

void FeishuBotWorker::StopTransport() {
    if (ws_thread_.joinable()) ws_thread_.join();
}

void FeishuBotWorker::WsLoop() {
    int backoff_ms = 1000;
    while (!IsStopping()) {
        WsEndpoint endpoint;
        if (!FetchWsEndpoint(endpoint)) {
            SleepInterruptible(backoff_ms);
            backoff_ms = std::min(backoff_ms * 2, 60000);
            continue;
        }

        WebSocketClient ws;
        if (!ws.Connect(endpoint.url)) {
            LOG_WARN("ImBot[{}]: feishu websocket connect failed: {}", config().id,
                     ws.last_error());
            SleepInterruptible(backoff_ms);
            backoff_ms = std::min(backoff_ms * 2, 60000);
            continue;
        }

        LOG_INFO("ImBot[{}]: feishu websocket connected (ping {}s)", config().id,
                 endpoint.ping_interval_sec);
        backoff_ms = 1000;
        RunSession(ws, endpoint.service_id, endpoint.ping_interval_sec);
        ws.Close();

        if (IsStopping()) break;
        SleepInterruptible(backoff_ms);
        backoff_ms = std::min(backoff_ms * 2, 60000);
    }
}

void FeishuBotWorker::RunSession(WebSocketClient& ws, int64_t service_id,
                                 int ping_interval_sec) {
    SteadyClock::TimePoint next_ping =
        SteadyClock::Now() + Seconds(std::max(1, ping_interval_sec));

    while (!IsStopping()) {
        std::vector<uint8_t> chunk;
        int flags = 0;
        curl_off_t bytesleft = 0;
        CURLcode rc = ws.Recv(chunk, &flags, kRecvTimeoutMs, &bytesleft);
        if (rc == CURLE_AGAIN) {
            if (SteadyClock::Now() >= next_ping) {
                PbFrame ping;
                ping.service = static_cast<int32_t>(service_id);
                ping.method = 0;
                ping.headers.emplace_back("type", "ping");
                if (!WsSendFrame(ws, ping)) {
                    LOG_WARN("ImBot[{}]: feishu ping send failed", config().id);
                    return;
                }
                next_ping = SteadyClock::Now() + Seconds(std::max(1, ping_interval_sec));
            }
            continue;
        }
        if (rc != CURLE_OK) {
            LOG_WARN("ImBot[{}]: feishu recv error: {}", config().id, ws.last_error());
            return;
        }

        std::string binary(chunk.begin(), chunk.end());
        while (bytesleft > 0 && !IsStopping()) {
            std::vector<uint8_t> more;
            curl_off_t more_left = 0;
            CURLcode rc2 = ws.Recv(more, &flags, 5000, &more_left);
            if (rc2 != CURLE_OK) {
                LOG_WARN("ImBot[{}]: feishu fragmented recv error: {}", config().id,
                         ws.last_error());
                return;
            }
            binary.append(more.begin(), more.end());
            bytesleft = more_left;
        }

        PbFrame frame;
        if (!PbDecodeFrame(binary, frame)) {
            LOG_DEBUG("ImBot[{}]: feishu frame decode failed ({} bytes)",
                      config().id, binary.size());
            continue;
        }

        const std::string type = HeaderValue(frame, "type");
        if (frame.method == 0) {  // control
            if (type == "ping") {
                PbFrame pong;
                pong.service = frame.service;
                pong.method = 0;
                pong.headers.emplace_back("type", "pong");
                WsSendFrame(ws, pong);
            }
            continue;
        }
        if (frame.method != 1 || type != "event") continue;

        std::string payload;
        if (!RetrievePayload(frame, payload)) continue;

        auto envelope = nlohmann::json::parse(payload, nullptr, false);
        if (!envelope.is_discarded() && envelope.is_object()) {
            HandleEvent(envelope);
        }
        AckFrame(ws, frame);  // 平台要求 ACK，否则会重推

        if (SteadyClock::Now() >= next_ping) {
            PbFrame ping;
            ping.service = static_cast<int32_t>(service_id);
            ping.method = 0;
            ping.headers.emplace_back("type", "ping");
            if (!WsSendFrame(ws, ping)) {
                LOG_WARN("ImBot[{}]: feishu ping send failed", config().id);
                return;
            }
            next_ping = SteadyClock::Now() + Seconds(std::max(1, ping_interval_sec));
        }
    }
}

bool FeishuBotWorker::RetrievePayload(const PbFrame& frame, std::string& payload) {
    // 单帧事件（无分片头）
    const std::string sum_str = HeaderValue(frame, "sum");
    if (sum_str.empty()) {
        payload = frame.payload;
        return true;
    }
    int total = 1;
    try {
        total = std::stoi(sum_str);
    } catch (...) {
        total = 1;
    }
    int seq = 0;
    const std::string seq_str = HeaderValue(frame, "seq");
    if (!seq_str.empty()) {
        try {
            seq = std::stoi(seq_str);
        } catch (...) {
            seq = 0;
        }
    }
    if (total <= 1) {
        payload = frame.payload;
        return true;
    }
    if (total > kFragmentMaxParts || seq < 0 || seq >= total ||
        frame.payload.size() > kFragmentMaxBytes) {
        LOG_WARN("ImBot[{}]: feishu invalid fragment (sum={} seq={})", config().id,
                 total, seq);
        return false;
    }

    const auto now = SteadyClock::Now();
    for (auto it = fragments_.begin(); it != fragments_.end();) {
        if (now >= it->second.expires) {
            it = fragments_.erase(it);
        } else {
            ++it;
        }
    }

    const std::string message_id = HeaderValue(frame, "message_id");
    auto existing = fragments_.find(message_id);
    if (existing == fragments_.end() && fragments_.size() >= kFragmentMaxPending) {
        LOG_WARN("ImBot[{}]: feishu fragment cache full", config().id);
        return false;
    }

    auto& entry = fragments_[message_id];
    if (entry.sum == 0) {
        entry.sum = total;
        entry.expires = now + Milliseconds(kFragmentTtlMs);
    } else if (entry.sum != total) {
        fragments_.erase(message_id);
        return false;
    }
    if (entry.parts.find(seq) == entry.parts.end()) {
        entry.bytes += frame.payload.size();
        entry.parts.emplace(seq, frame.payload);
    }
    if (entry.bytes > kFragmentMaxBytes) {
        fragments_.erase(message_id);
        return false;
    }
    if (static_cast<int>(entry.parts.size()) < total) return false;

    payload.clear();
    for (int i = 0; i < total; ++i) payload += entry.parts[i];
    fragments_.erase(message_id);
    return true;
}

void FeishuBotWorker::HandleEvent(const nlohmann::json& envelope) {
    if (!envelope.contains("header") || !envelope["header"].is_object()) return;
    const auto& header = envelope["header"];
    if (header.value("event_type", "") != "im.message.receive_v1") return;

    const std::string app_id = header.value("app_id", "");
    if (!app_id.empty() && app_id != config().app_id) {
        LOG_DEBUG("ImBot[{}]: feishu event for another app {} ignored", config().id,
                  app_id);
        return;
    }

    const std::string event_id = header.value("event_id", "");
    if (!event_id.empty() && IsDuplicateEvent(event_id)) return;

    if (!envelope.contains("event") || !envelope["event"].is_object()) return;
    const auto& event = envelope["event"];
    if (!event.contains("message") || !event["message"].is_object()) return;
    const auto& message = event["message"];

    // 仅处理群聊 @（group / topic），单聊按产品要求忽略
    const std::string chat_type = message.value("chat_type", "");
    if (chat_type != "group" && chat_type != "topic") return;
    if (message.value("message_type", "") != "text") return;

    const std::string chat_id = message.value("chat_id", "");
    const std::string message_id = message.value("message_id", "");
    if (chat_id.empty() || message_id.empty()) return;
    if (!config().allowed_groups.empty() &&
        std::find(config().allowed_groups.begin(), config().allowed_groups.end(),
                  chat_id) == config().allowed_groups.end()) {
        LOG_DEBUG("ImBot[{}]: feishu chat {} not in allowed_groups", config().id,
                  chat_id);
        return;
    }

    std::string text;
    auto content = nlohmann::json::parse(message.value("content", ""), nullptr, false);
    if (content.is_object()) {
        text = content.value("text", "");
    }
    // 去掉 @ 占位符（@_user_1 / @_all …）
    if (message.contains("mentions") && message["mentions"].is_array()) {
        for (const auto& mention : message["mentions"]) {
            if (!mention.is_object()) continue;
            const std::string key = mention.value("key", "");
            if (key.empty()) continue;
            size_t pos = 0;
            while ((pos = text.find(key, pos)) != std::string::npos) {
                text.erase(pos, key.size());
            }
        }
    }
    text = ImBotTrim(std::move(text));
    if (text.empty()) return;

    std::string sender_id;
    if (event.contains("sender") && event["sender"].is_object()) {
        const auto& sender = event["sender"];
        if (sender.value("sender_type", "user") != "user") return;  // 忽略其他机器人
        if (sender.contains("sender_id") && sender["sender_id"].is_object()) {
            sender_id = sender["sender_id"].value("open_id", "");
        }
    }

    const std::string prefix = "[飞书群 " + ImBotShortTag(chat_id, 6) + " · " +
                               ImBotShortTag(sender_id, 6) + "] ";
    TrackReplyTarget(chat_id, message_id);
    LOG_INFO("ImBot[{}]: feishu group={} sender={} text='{}'", config().id, chat_id,
             sender_id, text);
    SendInbound(prefix + text, sender_id, "");
}

bool FeishuBotWorker::IsDuplicateEvent(const std::string& event_id) {
    if (recent_event_id_set_.find(event_id) != recent_event_id_set_.end()) return true;
    recent_event_ids_.push_back(event_id);
    recent_event_id_set_.insert(event_id);
    while (recent_event_ids_.size() > kRecentEventCache) {
        recent_event_id_set_.erase(recent_event_ids_.front());
        recent_event_ids_.pop_front();
    }
    return false;
}

void FeishuBotWorker::AckFrame(WebSocketClient& ws, const PbFrame& frame) {
    PbFrame ack = frame;
    ack.headers.emplace_back("biz_rt", "0");
    ack.payload = R"({"code":200})";
    if (!WsSendFrame(ws, ack)) {
        LOG_WARN("ImBot[{}]: feishu ack send failed", config().id);
    }
}

// ── 出站 ────────────────────────────────────────────────────────────────────

bool FeishuBotWorker::SendText(const Outgoing& msg) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        const std::string token = EnsureTenantToken();
        if (token.empty()) return false;

        nlohmann::json content = {{"text", msg.content}};
        nlohmann::json body = {
            {"receive_id", msg.chat_id},
            {"msg_type", "text"},
            {"content", content.dump()}
        };

        HeaderList headers;
        headers.append("Content-Type: application/json");
        const std::string auth = "Authorization: Bearer " + token;
        headers.append(auth.c_str());

        HttpResponse response =
            HttpClient::Instance().Post(kSendMessageUrl, body.dump(), headers.get(), 15);
        if (response.status_code == 401) {
            InvalidateTenantToken();
            continue;
        }
        if (response.failed()) {
            LOG_WARN("ImBot[{}]: feishu send failed http={} error={}", config().id,
                     response.status_code, response.error_msg);
            return false;
        }

        auto result = nlohmann::json::parse(response.body, nullptr, false);
        if (result.is_discarded() || !result.is_object()) {
            LOG_WARN("ImBot[{}]: feishu send returned invalid body: {}", config().id,
                     response.body);
            return false;
        }
        const int code = result.value("code", 0);
        if (code == 0) {
            LOG_INFO("ImBot[{}]: feishu reply sent (chat={} seq={})", config().id,
                     msg.chat_id, msg.seq);
            return true;
        }
        if (code == kTokenInvalidCode1 || code == kTokenInvalidCode2 ||
            code == kTokenInvalidCode3) {
            InvalidateTenantToken();
            continue;
        }
        LOG_WARN("ImBot[{}]: feishu send rejected code={} msg={}", config().id, code,
                 result.value("msg", ""));
        return false;
    }
    return false;
}

// ── 凭据 / 网关 ─────────────────────────────────────────────────────────────

std::string FeishuBotWorker::EnsureTenantToken() {
    std::lock_guard<std::mutex> lock(token_mutex_);
    const auto now = SteadyClock::Now();
    if (!tenant_token_.empty() &&
        now + Seconds(kTokenRefreshMarginSec) < token_expiry_) {
        return tenant_token_;
    }

    nlohmann::json body = {
        {"app_id", config().app_id},
        {"app_secret", config().client_secret}
    };
    HeaderList headers;
    headers.append("Content-Type: application/json");

    const std::string url = std::string(kFeishuOpenApi) + kTenantTokenPath;
    HttpResponse response =
        HttpClient::Instance().Post(url, body.dump(), headers.get(), 15);
    if (response.failed()) {
        LOG_WARN("ImBot[{}]: feishu token request failed http={} error={}",
                 config().id, response.status_code, response.error_msg);
        return "";
    }

    auto result = nlohmann::json::parse(response.body, nullptr, false);
    if (result.is_discarded() || !result.is_object() ||
        result.value("code", -1) != 0 ||
        !result.contains("tenant_access_token")) {
        LOG_WARN("ImBot[{}]: feishu token response invalid: {}", config().id,
                 response.body);
        return "";
    }

    tenant_token_ = result.value("tenant_access_token", "");
    int expire_sec = ParseIntField(result, "expire", 7200);
    token_expiry_ = now + Seconds(std::max(60, expire_sec));
    LOG_INFO("ImBot[{}]: feishu tenant token refreshed (expire={}s)", config().id,
             expire_sec);
    return tenant_token_;
}

void FeishuBotWorker::InvalidateTenantToken() {
    std::lock_guard<std::mutex> lock(token_mutex_);
    tenant_token_.clear();
}

bool FeishuBotWorker::FetchWsEndpoint(WsEndpoint& endpoint) {
    nlohmann::json body = {
        {"AppID", config().app_id},
        {"AppSecret", config().client_secret}
    };
    HeaderList headers;
    headers.append("Content-Type: application/json");

    const std::string url = std::string(kFeishuOpenApi) + kWsEndpointPath;
    HttpResponse response =
        HttpClient::Instance().Post(url, body.dump(), headers.get(), 15);
    if (response.failed()) {
        LOG_WARN("ImBot[{}]: feishu ws endpoint request failed http={} error={}",
                 config().id, response.status_code, response.error_msg);
        return false;
    }

    auto result = nlohmann::json::parse(response.body, nullptr, false);
    if (result.is_discarded() || !result.is_object() ||
        result.value("code", -1) != 0 || !result.contains("data") ||
        !result["data"].is_object()) {
        LOG_WARN("ImBot[{}]: feishu ws endpoint response invalid: {}", config().id,
                 response.body);
        return false;
    }

    const auto& data = result["data"];
    endpoint.url = data.value("URL", "");
    if (endpoint.url.empty()) {
        LOG_WARN("ImBot[{}]: feishu ws endpoint missing URL", config().id);
        return false;
    }
    endpoint.service_id = ParseServiceId(endpoint.url);
    if (endpoint.service_id < 0) {
        LOG_WARN("ImBot[{}]: feishu ws endpoint missing service_id", config().id);
        return false;
    }
    if (data.contains("ClientConfig") && data["ClientConfig"].is_object()) {
        endpoint.ping_interval_sec =
            ParseIntField(data["ClientConfig"], "PingInterval", kDefaultPingSec);
    }
    return true;
}

}  // namespace

std::unique_ptr<ImBotWorkerBase> MakeFeishuBotWorker(const ImBotConfig& config) {
    return std::make_unique<FeishuBotWorker>(config);
}

}  // namespace prosophor

#endif  // PROSOPHOR_NO_WS_CLIENT
