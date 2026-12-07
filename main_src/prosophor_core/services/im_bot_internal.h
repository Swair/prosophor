// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "core/agent_types.h"
#include "core/messages_schema.h"
#include "services/im_bot.h"

namespace prosophor {

/// 传输无关的 IM bot worker：
/// - 创建/持有该 bot 的唯一全局会话（owner=im_bot_<id>）
/// - 入站消息格式化后投递到会话
/// - 记录"最近入站"作为单会话回复目标
/// - 出站队列 + 发送线程，终态回复经平台 SendText 发出
///
/// 平台实现（QqBotWorker / FeishuBotWorker）只负责连接、收事件与发送。
class ImBotWorkerBase {
public:
    explicit ImBotWorkerBase(ImBotConfig config);
    virtual ~ImBotWorkerBase() = default;

    bool Start();
    void Stop();
    void HandleOutput(AgentRuntimeState state, const std::string& state_msg,
                      const std::optional<MessageSchema>& reply);

    const std::string& session_id() const { return session_id_; }
    bool running() const { return running_.load(); }

protected:
    struct Outgoing {
        std::string chat_id;
        std::string message_id;
        int seq = 1;
        std::string content;
    };

    const ImBotConfig& config() const { return config_; }
    bool IsStopping() const { return stop_.load(); }

    /// 启动平台连接（起自己的收事件线程）；返回是否成功。
    virtual bool StartTransport() = 0;
    /// 停止并 join 平台线程（由 Stop 在置停止位后调用）。
    virtual void StopTransport() = 0;
    /// 发送一条文本回复；sender 线程调用，可阻塞。
    virtual bool SendText(const Outgoing& msg) = 0;

    /// 记录单会话的回复目标（最近一条入站）。
    void TrackReplyTarget(const std::string& chat_id, const std::string& message_id);
    /// 投递入站文本到全局会话（异步，不阻塞）。
    void SendInbound(const std::string& text, const std::string& sender_id,
                     const std::string& sender_name);
    /// 可中断睡眠（平台重连退避）。
    void SleepInterruptible(int ms);

private:
    void SenderLoop();

    ImBotConfig config_;
    std::string session_id_;

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_{false};
    std::thread sender_thread_;

    std::mutex pending_mutex_;
    bool has_pending_ = false;
    std::string pending_chat_id_;
    std::string pending_message_id_;
    int reply_seq_ = 0;

    std::mutex outbox_mutex_;
    std::condition_variable outbox_cv_;
    std::deque<Outgoing> outbox_;
};

/// 平台 worker 工厂（定义各自平台 .cc；无 ws 构建不提供）。
std::unique_ptr<ImBotWorkerBase> MakeQqBotWorker(const ImBotConfig& config);
std::unique_ptr<ImBotWorkerBase> MakeFeishuBotWorker(const ImBotConfig& config);

/// 平台共用小工具（internal）。
inline std::string ImBotShortTag(const std::string& value, size_t keep) {
    if (value.size() <= keep) return value;
    return value.substr(value.size() - keep);
}

inline std::string ImBotTrim(std::string s) {
    const auto is_space = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    size_t begin = 0;
    while (begin < s.size() && is_space(s[begin])) ++begin;
    size_t end = s.size();
    while (end > begin && is_space(s[end - 1])) --end;
    return s.substr(begin, end - begin);
}

}  // namespace prosophor
