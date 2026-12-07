// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "common/string_utils.h"

#include <algorithm>
#include <cctype>

namespace prosophor {

std::string ToLower(std::string text) {
    // 必须经 unsigned char：直接传 char 给 std::tolower 对负值（非 ASCII 字节）是 UB
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string ToUpper(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

bool EqualsIgnoreCase(const std::string& lhs, const std::string& rhs) {
    return lhs.size() == rhs.size() && ToLower(lhs) == ToLower(rhs);
}

bool IsUtf8(const std::string& input) {
    for (size_t i = 0; i < input.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(input[i]);
        if (c < 0x80) continue;
        if (c >= 0xC2 && c <= 0xDF) {
            if (++i >= input.size() || (input[i] & 0xC0) != 0x80) return false;
        } else if (c >= 0xE0 && c <= 0xEF) {
            if (i + 2 >= input.size() || (input[++i] & 0xC0) != 0x80 || (input[++i] & 0xC0) != 0x80) return false;
        } else if (c >= 0xF0 && c <= 0xF4) {
            if (i + 3 >= input.size() || (input[++i] & 0xC0) != 0x80 || (input[++i] & 0xC0) != 0x80 || (input[++i] & 0xC0) != 0x80) return false;
        } else return false;
    }
    return true;
}

std::string TruncateUtf8(const std::string& input, size_t max_bytes) {
    if (input.size() <= max_bytes) return input;

    // 截断点下一位若是续字节，说明切在多字节字符中间：
    // 回退到该字符的起始字节（前缀边界落在 lead/ASCII 字节之后即安全）。
    size_t cut = max_bytes;
    while (cut > 0 &&
           (static_cast<unsigned char>(input[cut]) & 0xC0) == 0x80) {
        --cut;
    }
    return input.substr(0, cut);
}

std::string SanitizeUtf8(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    size_t i = 0;
    while (i < input.size()) {
        const unsigned char c = static_cast<unsigned char>(input[i]);
        if (c == 0) {
            out.push_back(' ');
            ++i;
            continue;
        }
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
            ++i;
            continue;
        }

        size_t length = 0;
        if (c >= 0xC2 && c <= 0xDF) {
            length = 2;
        } else if (c >= 0xE0 && c <= 0xEF) {
            length = 3;
        } else if (c >= 0xF0 && c <= 0xF4) {
            length = 4;
        }

        bool valid = length > 0 && i + length <= input.size();
        if (valid) {
            for (size_t j = 1; j < length; ++j) {
                if ((static_cast<unsigned char>(input[i + j]) & 0xC0) != 0x80) {
                    valid = false;
                    break;
                }
            }
        }
        if (valid) {
            out.append(input, i, length);
            i += length;
        } else {
            out += "\xEF\xBF\xBD";  // U+FFFD
            ++i;
        }
    }
    return out;
}

}  // namespace prosophor
