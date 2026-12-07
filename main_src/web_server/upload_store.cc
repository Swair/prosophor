// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "web_server/upload_store.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <random>
#include <vector>

#include "common/log_wrapper.h"

namespace prosophor {

namespace {

bool StartsWith(const std::string& data, const char* sig, size_t len) {
    if (data.size() < len) return false;
    return std::equal(sig, sig + len, data.begin());
}

/// 返回扩展名（不含点）；不支持的类型返回空。
std::string SniffImageExt(const std::string& data) {
    static const char kPng[8] = {'\x89', 'P', 'N', 'G', '\r', '\n', '\x1a', '\n'};
    if (data.size() >= 8 && std::equal(kPng, kPng + 8, data.begin())) return "png";

    static const unsigned char kJpeg[3] = {0xFF, 0xD8, 0xFF};
    if (data.size() >= 3 &&
        std::equal(kJpeg, kJpeg + 3,
                   reinterpret_cast<const unsigned char*>(data.data()))) {
        return "jpg";
    }
    if (StartsWith(data, "GIF87a", 6) || StartsWith(data, "GIF89a", 6)) {
        return "gif";
    }
    if (data.size() >= 12 && StartsWith(data, "RIFF", 4) &&
        data.compare(8, 4, "WEBP") == 0) {
        return "webp";
    }
    return {};
}

std::string RandomHex(size_t chars) {
    static const char kHex[] = "0123456789abcdef";
    std::random_device device;
    std::mt19937 generator(device());
    std::uniform_int_distribution<int> distribution(0, 15);
    std::string out;
    out.reserve(chars);
    for (size_t i = 0; i < chars; ++i) {
        out.push_back(kHex[distribution(generator)]);
    }
    return out;
}

bool IsSafeSegment(const std::string& segment) {
    if (segment.empty() || segment == "." || segment == "..") return false;
    for (unsigned char ch : segment) {
        if (!(std::isalnum(ch) || ch == '-' || ch == '_')) return false;
    }
    return true;
}

}  // namespace

UploadStore& UploadStore::GetInstance() {
    static UploadStore instance;
    return instance;
}

void UploadStore::Initialize(const std::string& data_dir) {
    std::lock_guard<std::mutex> lock(mutex_);
    root_ = (std::filesystem::path(data_dir) / "uploads").string();
    std::error_code ec;
    std::filesystem::create_directories(root_, ec);
}

std::string UploadStore::SafeUserId(const std::string& user_id) const {
    std::string safe;
    safe.reserve(user_id.size());
    for (unsigned char ch : user_id) {
        safe.push_back((std::isalnum(ch) || ch == '-' || ch == '_')
                           ? static_cast<char>(ch)
                           : '_');
    }
    if (safe.empty()) safe = "anonymous";
    return safe;
}

std::optional<std::string> UploadStore::Save(const std::string& user_id,
                                             const std::string& content,
                                             std::string& error) {
    error.clear();
    if (content.empty()) {
        error = "空文件";
        return std::nullopt;
    }
    if (content.size() > kMaxBytes) {
        error = "图片超过 10MB 上限";
        return std::nullopt;
    }
    const std::string ext = SniffImageExt(content);
    if (ext.empty()) {
        error = "仅支持 PNG/JPEG/GIF/WebP 图片";
        return std::nullopt;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (root_.empty()) {
        error = "上传目录未初始化";
        return std::nullopt;
    }

    const std::filesystem::path directory =
        std::filesystem::path(root_) / SafeUserId(user_id);
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);
    if (ec) {
        error = "创建上传目录失败";
        return std::nullopt;
    }

    std::string id;
    for (int attempt = 0; attempt < 5; ++attempt) {
        id = RandomHex(24) + "." + ext;
        const std::filesystem::path path = directory / id;
        if (!std::filesystem::exists(path, ec)) {
            std::ofstream out(path, std::ios::binary);
            out.write(content.data(), static_cast<std::streamsize>(content.size()));
            if (!out.good()) {
                error = "写入上传文件失败";
                std::filesystem::remove(path, ec);
                return std::nullopt;
            }
            LOG_INFO("upload stored: user={} id={} bytes={}", user_id, id,
                     content.size());
            return id;
        }
    }
    error = "生成上传 id 失败";
    return std::nullopt;
}

bool UploadStore::IsValidId(const std::string& id) {
    if (id.empty() || id.size() > 40) return false;
    if (id.find('/') != std::string::npos ||
        id.find('\\') != std::string::npos || id.find("..") != std::string::npos) {
        return false;
    }
    const std::filesystem::path path(id);
    const std::string ext = path.extension().string();
    if (ext != ".png" && ext != ".jpg" && ext != ".jpeg" && ext != ".gif" &&
        ext != ".webp") {
        return false;
    }
    return IsSafeSegment(path.stem().string());
}

std::optional<std::string> UploadStore::ResolveForUser(const std::string& user_id,
                                                       const std::string& id) const {
    if (!IsValidId(id)) return std::nullopt;
    std::lock_guard<std::mutex> lock(mutex_);
    if (root_.empty()) return std::nullopt;
    const std::filesystem::path path =
        std::filesystem::path(root_) / SafeUserId(user_id) / id;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec)) return std::nullopt;
    return path.string();
}

std::optional<std::string> UploadStore::ResolveAny(const std::string& id) const {
    if (!IsValidId(id)) return std::nullopt;
    std::lock_guard<std::mutex> lock(mutex_);
    if (root_.empty()) return std::nullopt;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(root_, ec)) {
        if (!entry.is_directory()) continue;
        const std::filesystem::path path = entry.path() / id;
        if (std::filesystem::is_regular_file(path, ec)) return path.string();
    }
    return std::nullopt;
}

std::string UploadStore::IdFromPath(const std::string& path) {
    const std::string id = std::filesystem::path(path).filename().string();
    return IsValidId(id) ? id : std::string{};
}

std::string UploadStore::MimeForId(const std::string& id) {
    const std::string ext = std::filesystem::path(id).extension().string();
    if (ext == ".png") return "image/png";
    if (ext == ".gif") return "image/gif";
    if (ext == ".webp") return "image/webp";
    return "image/jpeg";
}

}  // namespace prosophor
