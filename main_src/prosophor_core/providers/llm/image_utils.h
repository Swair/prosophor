// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

namespace prosophor {

/// 读取本地图片并编码为 base64（无换行）；失败返回 false。
bool ReadImageBase64(const std::string& path, std::string& out_base64);

/// 按扩展名推断图片 MIME：png/webp/gif，其余按 jpeg。
std::string ImageMediaType(const std::string& path);

/// data URL（data:<mime>;base64,<data>）；读取失败返回空。
std::string ReadImageDataUrl(const std::string& path);

}  // namespace prosophor
