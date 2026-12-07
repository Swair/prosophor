// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

namespace prosophor {

class ToolRegistry;

/// 注册 desktop_* 工具（屏幕截图 + 鼠标键盘 + 窗口管理）。
/// 仅 Windows 生效（PlatformDesktop::IsSupported()）；调用方负责检查 desktop.enabled。
void RegisterDesktopTools(ToolRegistry& registry);

/// 注册 UIA 元素工具（desktop_find_element / desktop_inspect）。
void RegisterDesktopElementTools(ToolRegistry& registry);

}  // namespace prosophor
