// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "services/im_bot.h"

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "agent_engine.h"
#include "common/file_utils.h"
#include "common/log_wrapper.h"
#include "config/config.h"
#include "services/im_bot_internal.h"

namespace prosophor {

namespace {

bool IsValidBotId(const std::string& id) {
    if (id.empty() || id.size() > 48) return false;
    for (char c : id) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                        c == '_' || c == '-';
        if (!ok) return false;
    }
    return true;
}

}  // namespace

// ============================================================================
// ImBotConfig / 文件存储（不依赖 websocket，任何形态都编译）
// ============================================================================

ImBotConfig ImBotConfig::FromJson(const nlohmann::json& json) {
    ImBotConfig bot;
    bot.id = json.value("id", "");
    bot.name = json.value("name", "");
    bot.type = json.value("type", "qq");
    bot.enabled = json.value("enabled", false);
    bot.app_id = json.value("app_id", "");
    bot.client_secret = json.value("client_secret", "");
    bot.role = json.value("role", "default");
    if (json.contains("allowed_groups") && json["allowed_groups"].is_array()) {
        bot.allowed_groups = json["allowed_groups"].get<std::vector<std::string>>();
    }
    return bot;
}

nlohmann::ordered_json ImBotConfig::ToJson() const {
    nlohmann::ordered_json json;
    json["id"] = id;
    json["name"] = name;
    json["type"] = type;
    json["enabled"] = enabled;
    json["app_id"] = app_id;
    json["client_secret"] = client_secret;
    json["role"] = role;
    json["allowed_groups"] = allowed_groups;
    return json;
}

std::filesystem::path ImBotsDir() {
    return ProsophorConfig::BaseDir() / "im_bots";
}

std::vector<ImBotConfig> LoadImBots() {
    const auto dir = ImBotsDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    std::vector<ImBotConfig> bots;
    if (std::filesystem::is_directory(dir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (!entry.is_regular_file() || entry.path().extension() != ".json") continue;
            auto json = ReadJson(entry.path().string());
            if (!json) continue;
            ImBotConfig bot = ImBotConfig::FromJson(*json);
            if (bot.id.empty()) bot.id = entry.path().stem().string();
            if (!IsValidBotId(bot.id)) {
                LOG_WARN("ImBot: skip '{}' (invalid id; allowed [a-z0-9_-])", bot.id);
                continue;
            }
            // 保持 ${ENV} 原文：展开放在 Worker::Start（避免 UI 保存时把密钥明文写回）
            bots.push_back(std::move(bot));
        }
    }
    std::sort(bots.begin(), bots.end(),
              [](const auto& a, const auto& b) { return a.id < b.id; });

    // 旧 settings.json "qq" 段一次性迁移（新体系唯一来源是 im_bots/*.json）
    if (bots.empty()) {
        const auto& legacy = ProsophorConfig::GetInstance().qq;
        if (!legacy.app_id.empty()) {
            ImBotConfig bot;
            bot.id = "default";
            bot.name = "QQ Bot";
            bot.type = "qq";
            bot.enabled = legacy.enabled;
            bot.app_id = legacy.app_id;
            bot.client_secret = legacy.client_secret;
            bot.role = legacy.role.empty() ? "default" : legacy.role;
            bot.allowed_groups = legacy.allowed_groups;
            if (SaveImBot(bot)) {
                LOG_INFO("ImBot: migrated legacy qq config to im_bots/default.json");
                bots.push_back(std::move(bot));
            }
        }
    }
    return bots;
}

bool SaveImBot(const ImBotConfig& bot) {
    if (!IsValidBotId(bot.id)) {
        LOG_ERROR("ImBot: invalid id '{}' (allowed [a-z0-9_-])", bot.id);
        return false;
    }
    const auto dir = ImBotsDir();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return WriteOrderedJson((dir / (bot.id + ".json")).string(), bot.ToJson(), 2);
}

bool DeleteImBot(const std::string& id) {
    if (!IsValidBotId(id)) return false;
    std::error_code ec;
    return std::filesystem::remove(ImBotsDir() / (id + ".json"), ec);
}

// ============================================================================
// 运行时：多 bot 管理（websocket 不可用的形态只保留 stub）
// ============================================================================

#ifndef PROSOPHOR_NO_WS_CLIENT

struct ImBotManager::Impl {
    void StartAll();
    void StopAll();
    void ReloadAll();
    bool IsRunning(const std::string& bot_id) const;
    void Dispatch(const std::string& session_id, AgentRuntimeState state,
                  const std::string& state_msg,
                  const std::optional<MessageSchema>& reply);

    mutable std::mutex mutex_;
    std::unordered_map<std::string, std::unique_ptr<ImBotWorkerBase>> workers_;
    std::unordered_map<std::string, std::string> session_to_bot_;
    bool callback_registered_ = false;
};

void ImBotManager::Impl::StartAll() {
    std::lock_guard<std::mutex> lock(mutex_);

    // 输出回调用 manager 级单例注册：worker 会在 Reload 时销毁，per-worker 回调会悬空。
    if (!callback_registered_) {
        AgentEngine::GetInstance().AddOutputCallback(
            [this](const std::string& session_id, const std::string& /*role_id*/,
                   AgentRuntimeState state, const std::string& state_msg,
                   const std::optional<MessageSchema>& reply, const std::string& /*delta*/) {
                Dispatch(session_id, state, state_msg, reply);
            });
        callback_registered_ = true;
    }

    for (const auto& bot : LoadImBots()) {
        if (!bot.enabled) continue;
        if (bot.app_id.empty() || bot.client_secret.empty()) {
            LOG_WARN("ImBot[{}]: app_id/client_secret not configured", bot.id);
            continue;
        }
        if (workers_.find(bot.id) != workers_.end()) continue;

        std::unique_ptr<ImBotWorkerBase> worker;
        if (bot.type == "qq") {
            worker = MakeQqBotWorker(bot);
        } else if (bot.type == "feishu") {
            worker = MakeFeishuBotWorker(bot);
        } else {
            LOG_WARN("ImBot[{}]: unsupported type '{}'", bot.id, bot.type);
            continue;
        }
        if (!worker || !worker->Start()) continue;

        session_to_bot_[worker->session_id()] = bot.id;
        workers_[bot.id] = std::move(worker);
    }
    LOG_INFO("ImBotManager: {} bot(s) running", workers_.size());
}

void ImBotManager::Impl::StopAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [id, worker] : workers_) {
        (void)id;
        worker->Stop();
    }
    workers_.clear();
    session_to_bot_.clear();
}

void ImBotManager::Impl::ReloadAll() {
    StopAll();
    StartAll();
}

bool ImBotManager::Impl::IsRunning(const std::string& bot_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = workers_.find(bot_id);
    return it != workers_.end() && it->second->running();
}

void ImBotManager::Impl::Dispatch(const std::string& session_id,
                                  AgentRuntimeState state,
                                  const std::string& state_msg,
                                  const std::optional<MessageSchema>& reply) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto session_it = session_to_bot_.find(session_id);
    if (session_it == session_to_bot_.end()) return;  // 非 IM 会话 / worker 已停
    auto worker_it = workers_.find(session_it->second);
    if (worker_it == workers_.end()) return;
    worker_it->second->HandleOutput(state, state_msg, reply);
}

#else  // PROSOPHOR_NO_WS_CLIENT

struct ImBotManager::Impl {
    void StartAll() {
        LOG_WARN("ImBot: websocket client not available in this build; bots disabled");
    }
    void StopAll() {}
    void ReloadAll() {}
    bool IsRunning(const std::string&) const { return false; }
};

#endif  // PROSOPHOR_NO_WS_CLIENT

// ============================================================================
// 单例门面
// ============================================================================

ImBotManager& ImBotManager::GetInstance() {
    static ImBotManager instance;
    return instance;
}

ImBotManager::ImBotManager() : impl_(std::make_unique<Impl>()) {}

ImBotManager::~ImBotManager() {
    if (impl_) impl_->StopAll();
}

void ImBotManager::StartAll() {
    impl_->StartAll();
}

void ImBotManager::StopAll() {
    impl_->StopAll();
}

void ImBotManager::ReloadAll() {
    impl_->ReloadAll();
}

bool ImBotManager::IsRunning(const std::string& bot_id) const {
    return impl_->IsRunning(bot_id);
}

}  // namespace prosophor
