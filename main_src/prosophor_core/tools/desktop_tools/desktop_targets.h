// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

#include "platform/desktop_uia.h"

namespace prosophor {
namespace desktop_targets {

/// 点击/查找目标解析结果：坐标或元素查询二选一。
struct ParsedTarget {
    bool is_coordinate = false;
    int x = 0;
    int y = 0;
    bool has_query = false;
    DesktopElementQuery query;
};

/// 解析 target：
/// - "x,y" → 坐标（allow_coordinates=false 时报错）
/// - "name:保存" / "id:btnSave" / "type:Button" / "class:Edit" → 精确字段
/// - 其他文本 → name_contains（自然语言描述）
bool ParseTarget(const std::string& target, bool allow_coordinates,
                 ParsedTarget& out, std::string& error);

/// 单元素多行描述（供工具返回文本）。
std::string FormatElement(const DesktopElementInfo& element,
                          const std::string& source);

}  // namespace desktop_targets
}  // namespace prosophor
