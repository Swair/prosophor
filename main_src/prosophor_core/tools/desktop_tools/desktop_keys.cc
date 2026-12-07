// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "tools/desktop_tools/desktop_keys.h"

#include <cctype>
#include <unordered_map>

namespace prosophor {
namespace desktop_keys {

namespace {

std::string Trim(const std::string& text) {
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(begin, end - begin);
}

std::string ToLower(std::string text) {
    for (auto& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

/// 别名表（参考 openakita desktop actions/keyboard.py 的 KEY_ALIASES）
const std::unordered_map<std::string, std::string>& AliasMap() {
    static const std::unordered_map<std::string, std::string> kAliases = {
        // 功能键
        {"enter", "enter"},     {"return", "enter"},      {"tab", "tab"},
        {"escape", "escape"},   {"esc", "escape"},        {"space", "space"},
        {"backspace", "backspace"}, {"delete", "delete"}, {"del", "delete"},
        {"insert", "insert"},   {"ins", "insert"},
        // 修饰键
        {"ctrl", "ctrl"},       {"control", "ctrl"},      {"alt", "alt"},
        {"shift", "shift"},     {"win", "win"},           {"windows", "win"},
        {"cmd", "win"},         {"command", "win"},
        // 方向键
        {"up", "up"},           {"down", "down"},         {"left", "left"},
        {"right", "right"},     {"pageup", "pageup"},     {"pgup", "pageup"},
        {"pagedown", "pagedown"}, {"pgdn", "pagedown"},   {"home", "home"},
        {"end", "end"},
        // 其他
        {"printscreen", "printscreen"}, {"prtsc", "printscreen"},
        {"scrolllock", "scrolllock"},   {"pause", "pause"},
        {"capslock", "capslock"},       {"numlock", "numlock"},
        // 功能键 F1-F12
        {"f1", "f1"},   {"f2", "f2"},   {"f3", "f3"},   {"f4", "f4"},
        {"f5", "f5"},   {"f6", "f6"},   {"f7", "f7"},   {"f8", "f8"},
        {"f9", "f9"},   {"f10", "f10"}, {"f11", "f11"}, {"f12", "f12"},
    };
    return kAliases;
}

}  // namespace

std::string NormalizeKeyName(const std::string& name) {
    const std::string key = ToLower(Trim(name));
    const auto& aliases = AliasMap();
    auto it = aliases.find(key);
    return it != aliases.end() ? it->second : key;
}

bool IsKnownKey(const std::string& normalized_name) {
    if (normalized_name.size() == 1) {
        const char c = normalized_name[0];
        return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    }
    for (const auto& [alias, canonical] : AliasMap()) {
        (void)alias;
        if (canonical == normalized_name) return true;
    }
    return false;
}

bool ParseKeyCombo(const std::string& combo, std::vector<std::string>& keys,
                   std::string& error) {
    keys.clear();
    error.clear();
    if (Trim(combo).empty()) {
        error = "按键组合不能为空。";
        return false;
    }

    size_t start = 0;
    while (start <= combo.size()) {
        size_t end = combo.find('+', start);
        if (end == std::string::npos) end = combo.size();

        const std::string part = Trim(combo.substr(start, end - start));
        if (part.empty()) {
            error = "按键组合格式错误（存在空键名）。";
            return false;
        }
        const std::string key = NormalizeKeyName(part);
        if (!IsKnownKey(key)) {
            error = "不支持的按键: " + part;
            return false;
        }
        keys.push_back(key);

        if (end == combo.size()) break;
        start = end + 1;
    }

    if (keys.empty()) {
        error = "按键组合不能为空。";
        return false;
    }
    return true;
}

}  // namespace desktop_keys
}  // namespace prosophor
