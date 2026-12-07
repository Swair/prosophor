// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace prosophor {

struct BrowserConfig;

namespace browser_detect {

/// 解析浏览器可执行文件：显式配置 → Chrome → Edge → PATH 扫描。
/// 成功返回全路径；失败返回空串并填充中文 error。
std::string ResolveBrowserExecutable(const BrowserConfig& config, std::string& error);

/// 专用 profile 目录（配置为空时 <BaseDir>/browser/profile）。
/// 独立 profile 用于避免接管用户正在运行的浏览器实例。
std::filesystem::path ResolveProfileDir(const BrowserConfig& config);

/// 截图目录（配置为空时 <BaseDir>/browser/screenshots）。
std::filesystem::path ResolveScreenshotDir(const BrowserConfig& config);

/// 在 PATH 列表串（按平台分隔符）中查找首个存在的可执行文件；
/// 供单元测试与 PATH 兜底共用。
std::string FindOnPath(const std::string& path_env, const std::vector<std::string>& file_names);

}  // namespace browser_detect
}  // namespace prosophor
