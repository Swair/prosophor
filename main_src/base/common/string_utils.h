// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <string>

namespace prosophor {

// ============================================================================
// String Encoding Utilities
// ============================================================================

/// IsUtf8 - Check if a string is valid UTF-8 encoded
/// @param input String to check
/// @return true if valid UTF-8, false otherwise
bool IsUtf8(const std::string& input);

/// SanitizeUtf8 - 把非法 UTF-8 字节替换为 U+FFFD，NUL 替换为空格。
/// 用于工具输出/外部输入进入 JSON 前的兜底（nlohmann dump 遇到非法字节会抛异常）。
std::string SanitizeUtf8(const std::string& input);

/// TruncateUtf8 - 按字节上限截断，但保证不切断 UTF-8 多字节字符。
/// 用于 prompt/记忆摘要等按长度截断后再做 JSON 序列化的场景。
std::string TruncateUtf8(const std::string& input, size_t max_bytes);

// ============================================================================
// Case Conversion
// ============================================================================

/// ToLower - ASCII 小写转换（非 ASCII 字节原样保留，UTF-8 多字节不受损）
/// @param text 待转换文本（按值传入，便于就地转换后返回）
/// @return 小写副本
std::string ToLower(std::string text);

/// ToUpper - ASCII 大写转换，语义同 ToLower
std::string ToUpper(std::string text);

/// EqualsIgnoreCase - ASCII 大小写无关比较
bool EqualsIgnoreCase(const std::string& lhs, const std::string& rhs);

}  // namespace prosophor
