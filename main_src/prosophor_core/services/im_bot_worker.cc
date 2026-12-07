// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "services/im_bot_internal.h"

#include <algorithm>
#include <cstdlib>
#include <string>
#include <thread>

#include "agent_engine.h"
#include "common/log_wrapper.h"
#include "common/time_wrapper.h"
#include "config/config.h"

namespace prosophor {

namespace {

constexpr size_t kMaxReplyChars = 1500;
constexpr int kMaxPassiveReplies = 5;

std::string ExpandEnvVars(const std::string& input) {
    std::string out;
    size_t pos = 0;
    while (true) {
        const size_t start = input.find("${", pos);
        if (start == std::string::npos) {
            out += input.substr(pos);
            break;
        }
        out += input.substr(pos, start - pos);
        const size_t end = input.find('}', start);
        if (end == std::string::npos) {
            out += input.substr(start);
            break;
        }
        const std::string name = input.substr(start + 2, end - start - 2);
        const char* value = std::getenv(name.c_str());
        if (value) out += value;
        pos = end + 1;
    }
    return out;
}

std::string TruncateUtf8(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut) + "…";
}

}  // namespace

ImBotWorkerBase::ImBotWorkerBase(ImBotConfig config) : config_(std::move(config)) {}

bool ImBotWorkerBase::Start() {
    config_.app_id = ExpandEnvVars(config_.app_id);
    config_.client_secret = ExpandEnvVars(config_.client_secret);

    const auto& global_config = ProsophorConfig::GetInstance();
    std::string role = config_.role;
    if (role.empty()) {
        role = global_config.default_role.empty() ? "default"
                                                  : global_config.default_role[0];
    }

    try {
        const std::string title =
            "IM bot " + (config_.name.empty() ? config_.id : config_.name);
        session_id_ = AgentEngine::GetInstance().CreateSession(
            role, title, "im_bot_" + config_.id, SessionType::kGroup);
    } catch (const std::exception& e) {
        LOG_ERROR("ImBot[{}]: CreateSession failed: {}", config_.id, e.what());
        return false;
    }

    stop_.store(false);
    running_.store(true);
    sender_thread_ = std::thread([this]() { SenderLoop(); });

    if (!StartTransport()) {
        running_.store(false);
        stop_.store(true);
        outbox_cv_.notify_all();
        if (sender_thread_.joinable()) sender_thread_.join();
        return false;
    }

    LOG_INFO("ImBot[{}]: started ({}, role='{}', session={})", config_.id,
             config_.type, role, session_id_);
    return true;
}

void ImBotWorkerBase::Stop() {
    if (!running_.exchange(false) && !sender_thread_.joinable()) {
        return;
    }
    stop_.store(true);
    outbox_cv_.notify_all();

    StopTransport();
    if (sender_thread_.joinable()) sender_thread_.join();

    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        has_pending_ = false;
    }
    {
        std::lock_guard<std::mutex> lock(outbox_mutex_);
        outbox_.clear();
    }
    LOG_INFO("ImBot[{}]: stopped", config_.id);
}

void ImBotWorkerBase::TrackReplyTarget(const std::string& chat_id,
                                       const std::string& message_id) {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    has_pending_ = true;
    pending_chat_id_ = chat_id;
    pending_message_id_ = message_id;
    reply_seq_ = 0;
}

void ImBotWorkerBase::SendInbound(const std::string& text, const std::string& sender_id,
                                  const std::string& sender_name) {
    try {
        AgentEngine::GetInstance().SendUserMessageAsync(session_id_, text, sender_id,
                                                        sender_name);
    } catch (const std::exception& e) {
        LOG_ERROR("ImBot[{}]: SendUserMessageAsync failed: {}", config_.id, e.what());
    }
}

void ImBotWorkerBase::HandleOutput(AgentRuntimeState state,
                                   const std::string& state_msg,
                                   const std::optional<MessageSchema>& reply) {
    if (!running_.load()) return;

    const bool complete = state == AgentRuntimeState::COMPLETE ||
                          state == AgentRuntimeState::STREAM_MODE_COMPLETE;
    const bool failed = state == AgentRuntimeState::STATE_ERROR;
    if (!complete && !failed) return;

    std::string text;
    if (complete) {
        if (!reply.has_value()) return;
        // 面向 IM 用户：只要正文，不带 thinking 块
        text = ImBotTrim(reply->reply_text());
        if (text.empty()) return;
    } else {
        text = state_msg.empty() ? std::string("⚠ IM 会话出错")
                                 : std::string("⚠ ") + state_msg;
    }

    Outgoing out;
    bool has_reply = false;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        if (has_pending_ && reply_seq_ < kMaxPassiveReplies) {
            out.chat_id = pending_chat_id_;
            out.message_id = pending_message_id_;
            out.seq = ++reply_seq_;
            out.content = TruncateUtf8(text, kMaxReplyChars);
            has_pending_ = false;
            has_reply = true;
        } else if (has_pending_) {
            LOG_WARN("ImBot[{}]: reply limit reached; dropping reply", config_.id);
            has_pending_ = false;
        }
    }

    if (complete) {
        try {
            AgentEngine::GetInstance().FlushSession(session_id_);
        } catch (const std::exception& e) {
            LOG_WARN("ImBot[{}]: FlushSession failed: {}", config_.id, e.what());
        }
    }

    if (has_reply) {
        {
            std::lock_guard<std::mutex> lock(outbox_mutex_);
            outbox_.push_back(std::move(out));
        }
        outbox_cv_.notify_one();
    }
}

void ImBotWorkerBase::SenderLoop() {
    while (true) {
        Outgoing out;
        {
            std::unique_lock<std::mutex> lock(outbox_mutex_);
            outbox_cv_.wait(lock, [this]() { return stop_.load() || !outbox_.empty(); });
            if (stop_.load()) break;
            out = std::move(outbox_.front());
            outbox_.pop_front();
        }
        SendText(out);
    }
}

void ImBotWorkerBase::SleepInterruptible(int ms) {
    for (int waited = 0; waited < ms && !stop_.load(); waited += 100) {
        std::this_thread::sleep_for(Milliseconds(std::min(100, ms - waited)));
    }
}

}  // namespace prosophor
