// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <mutex>
#include <string>

namespace prosophor {
namespace desktop_internal {

/// 桌面是进程级共享资源：截图/输入/窗口操作全部串行化。
/// recursive_mutex 允许 batch 外层持锁后复用同一套动作实现。
std::recursive_mutex& Mutex();

/// 当前工具回合是否有视觉能力（在工具回合外返回 false）。
bool VisionAvailable();

}  // namespace desktop_internal
}  // namespace prosophor
