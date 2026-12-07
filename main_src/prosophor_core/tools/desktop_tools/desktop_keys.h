// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>
#include <vector>

namespace prosophor {
namespace desktop_keys {

/// 键名别名归一（小写、去空白）：return→enter、esc→escape、control→ctrl、
/// cmd/windows/command→win、pgup→pageup、pgdn→pagedown、del→delete、ins→insert 等。
std::string NormalizeKeyName(const std::string& name);

/// 归一后的键名是否受支持（字母/数字单键或别名表内的规范名）。
bool IsKnownKey(const std::string& normalized_name);

/// 组合键字符串（"Ctrl + Shift + T"）→ 归一化键列表。
/// 非法输入返回 false，并在 error 中给出中文原因。
bool ParseKeyCombo(const std::string& combo, std::vector<std::string>& keys,
                   std::string& error);

}  // namespace desktop_keys
}  // namespace prosophor
