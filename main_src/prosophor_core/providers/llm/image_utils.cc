// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "providers/llm/image_utils.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <vector>

#include "common/crypto_utils.h"
#include "common/file_utils.h"

namespace prosophor {

bool ReadImageBase64(const std::string& path, std::string& out_base64) {
    std::vector<uint8_t> bytes;
    if (!LoadBinaryFile(path, bytes) || bytes.empty()) return false;
    out_base64 = Base64Encode(bytes);
    return true;
}

std::string ImageMediaType(const std::string& path) {
    const size_t dot = path.rfind('.');
    std::string ext = dot == std::string::npos ? "" : path.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == "png") return "image/png";
    if (ext == "webp") return "image/webp";
    if (ext == "gif") return "image/gif";
    return "image/jpeg";
}

std::string ReadImageDataUrl(const std::string& path) {
    std::string data;
    if (!ReadImageBase64(path, data)) return "";
    return "data:" + ImageMediaType(path) + ";base64," + data;
}

}  // namespace prosophor
