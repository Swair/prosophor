// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "common/noncopyable.h"

namespace prosophor {

/// IM 机器人配置（每个 bot 一个文件：~/.prosophor/im_bots/<id>.json）
struct ImBotConfig {
    std::string id;                 // [a-z0-9_-]，兼作会话 owner 段（im_bot_<id>）
    std::string name;
    std::string type = "qq";        // 当前仅支持 "qq"
    bool enabled = false;
    std::string app_id;
    std::string client_secret;      // 支持 ${ENV} 环境变量引用
    std::string role = "default";   // 空 = default_role[0]
    std::vector<std::string> allowed_groups;

    static ImBotConfig FromJson(const nlohmann::json& json);
    nlohmann::ordered_json ToJson() const;
};

/// Bot 配置目录：~/.prosophor/im_bots
std::filesystem::path ImBotsDir();
/// 扫描目录加载全部 bot（含旧 qq 配置的一次性迁移）。
std::vector<ImBotConfig> LoadImBots();
/// 写入 <id>.json；id 非法（非 [a-z0-9_-]）返回 false。
bool SaveImBot(const ImBotConfig& bot);
bool DeleteImBot(const std::string& id);

/// 多 IM Bot 运行时：每个 bot 一个 Worker（WS 网关 + 发送线程），
/// 每个 bot 一个全局单会话（所有 QQ 群/用户共享，owner=im_bot_<id>）。
class ImBotManager : public Noncopyable {
public:
    static ImBotManager& GetInstance();

    /// 启动所有 enabled 且有凭据的 bot；幂等。
    void StartAll();
    /// 停止全部 worker 并解除会话映射。
    void StopAll();
    /// StopAll + StartAll（bot 文件保存/删除后调用）。
    void ReloadAll();
    bool IsRunning(const std::string& bot_id) const;

private:
    ImBotManager();
    ~ImBotManager();

    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace prosophor
