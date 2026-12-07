// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <mutex>
#include <optional>
#include <string>

namespace prosophor {

/// Web 聊天图片上传存储：{data_dir}/uploads/{user_id}/{id}.{ext}
/// 只接受 PNG/JPEG/GIF/WebP（magic bytes 校验），单文件 ≤10MB，单条消息 ≤4 张。
class UploadStore {
public:
    static UploadStore& GetInstance();

    /// 启动时由 WebServerApp 调用（data_dir = ~/.prosophor/web 或配置值）。
    void Initialize(const std::string& data_dir);

    /// 保存上传内容；成功返回 id（"<24hex>.<ext>"），失败写 error。
    std::optional<std::string> Save(const std::string& user_id,
                                    const std::string& content, std::string& error);

    /// 发送路径校验：id 必须属于该用户。
    std::optional<std::string> ResolveForUser(const std::string& user_id,
                                              const std::string& id) const;

    /// 读图（历史/群聊共享）：id 不可猜且仅需登录，不绑定上传者。
    std::optional<std::string> ResolveAny(const std::string& id) const;

    static bool IsValidId(const std::string& id);
    /// 绝对路径 → id（basename 合法时）；用于历史 JSONL 中的图片映射。
    static std::string IdFromPath(const std::string& path);
    static std::string MimeForId(const std::string& id);

    static constexpr size_t kMaxBytes = 10 * 1024 * 1024;
    static constexpr size_t kMaxPerMessage = 4;

private:
    UploadStore() = default;

    std::string SafeUserId(const std::string& user_id) const;

    mutable std::mutex mutex_;
    std::string root_;  // {data_dir}/uploads
};

}  // namespace prosophor
