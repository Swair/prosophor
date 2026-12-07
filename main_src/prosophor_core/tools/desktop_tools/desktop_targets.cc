// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "tools/desktop_tools/desktop_targets.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace prosophor {
namespace desktop_targets {

namespace {

std::string Trim(const std::string& text) {
    size_t begin = 0;
    while (begin < text.size() &&
           std::isspace(static_cast<unsigned char>(text[begin]))) {
        ++begin;
    }
    size_t end = text.size();
    while (end > begin &&
           std::isspace(static_cast<unsigned char>(text[end - 1]))) {
        --end;
    }
    return text.substr(begin, end - begin);
}

bool StartsWithNoCase(const std::string& text, const char* prefix) {
    const size_t len = std::char_traits<char>::length(prefix);
    if (text.size() < len) return false;
    for (size_t i = 0; i < len; ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

bool TryParseCoordinate(const std::string& text, int& x, int& y) {
    const size_t comma = text.find(',');
    if (comma == std::string::npos) return false;
    try {
        const std::string left = Trim(text.substr(0, comma));
        const std::string right = Trim(text.substr(comma + 1));
        if (left.empty() || right.empty()) return false;
        size_t pos = 0;
        x = std::stoi(left, &pos);
        if (pos != left.size()) return false;
        y = std::stoi(right, &pos);
        if (pos != right.size()) return false;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::string Truncate(const std::string& text, size_t max_chars) {
    if (text.size() <= max_chars) return text;
    return text.substr(0, max_chars) + "...";
}

std::string FormatRect(const DesktopRect& rect) {
    return "(" + std::to_string(rect.left) + "," + std::to_string(rect.top) + ") " +
           std::to_string(rect.width) + "x" + std::to_string(rect.height);
}

}  // namespace

bool ParseTarget(const std::string& target, bool allow_coordinates,
                 ParsedTarget& out, std::string& error) {
    out = {};
    error.clear();
    const std::string trimmed = Trim(target);
    if (trimmed.empty()) {
        error = "target 不能为空。";
        return false;
    }

    if (TryParseCoordinate(trimmed, out.x, out.y)) {
        if (!allow_coordinates) {
            error = "该工具不接受坐标目标，请提供元素描述（如 name:保存）。";
            return false;
        }
        out.is_coordinate = true;
        return true;
    }

    const auto set_exact = [&](const std::string& value) {
        out.has_query = true;
        out.query.name_exact = value;
    };
    if (StartsWithNoCase(trimmed, "name:")) {
        set_exact(Trim(trimmed.substr(5)));
    } else if (StartsWithNoCase(trimmed, "id:")) {
        out.has_query = true;
        out.query.automation_id = Trim(trimmed.substr(3));
    } else if (StartsWithNoCase(trimmed, "type:")) {
        out.has_query = true;
        out.query.control_type = Trim(trimmed.substr(5));
    } else if (StartsWithNoCase(trimmed, "class:")) {
        out.has_query = true;
        out.query.class_name = Trim(trimmed.substr(6));
    } else {
        out.has_query = true;
        out.query.name_contains = trimmed;
    }

    const bool has_field = !out.query.name_exact.empty() ||
                           !out.query.name_contains.empty() ||
                           !out.query.automation_id.empty() ||
                           !out.query.class_name.empty() ||
                           !out.query.control_type.empty();
    if (!has_field) {
        error = "target 解析为空，请提供 \"x,y\" 或元素描述。";
        return false;
    }
    return true;
}

std::string FormatElement(const DesktopElementInfo& element,
                          const std::string& source) {
    std::string out = "元素: \"" + element.name + "\" [" + element.control_type + "]";
    if (!element.automation_id.empty()) out += " id=" + element.automation_id;
    if (!element.class_name.empty()) out += " class=" + element.class_name;
    if (element.handle != 0) {
        char buffer[32] = {};
        std::snprintf(buffer, sizeof(buffer), "0x%08llX",
                      static_cast<unsigned long long>(element.handle));
        out += " handle=";
        out += buffer;
    }
    if (element.process_id != 0) {
        out += " pid=" + std::to_string(element.process_id);
    }
    out += "\n  位置(桌面坐标): " + FormatRect(element.rect);
    out += "，中心: (" +
           std::to_string(element.rect.left + element.rect.width / 2) + "," +
           std::to_string(element.rect.top + element.rect.height / 2) + ")";
    out += "\n  状态: ";
    out += element.enabled ? "可用" : "禁用";
    out += element.visible ? ", 可见" : ", 不可见";
    if (element.focused) out += ", 有焦点";
    if (!element.value.empty()) out += "；值: \"" + Truncate(element.value, 80) + "\"";
    out += "；来源: " + source;
    return out;
}

}  // namespace desktop_targets
}  // namespace prosophor
