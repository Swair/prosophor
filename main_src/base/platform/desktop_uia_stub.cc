// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
//
// 非 Windows 平台的 UIA 空实现：能力探测返回 false，元素工具不注册/不可用。

#include "platform/desktop_uia.h"

namespace prosophor {

bool PlatformUia::IsSupported() {
    return false;
}

bool PlatformUia::Initialize() {
    return false;
}

void PlatformUia::Shutdown() {}

bool PlatformUia::FindFirst(const DesktopElementQuery&, DesktopElementInfo&) {
    return false;
}

bool PlatformUia::FindAll(const DesktopElementQuery&,
                          std::vector<DesktopElementInfo>& out) {
    out.clear();
    return false;
}

bool PlatformUia::WaitFor(const DesktopElementQuery&, int, int,
                          DesktopElementInfo&) {
    return false;
}

bool PlatformUia::GetElementTree(intptr_t, int, bool, int, DesktopElementNode& root,
                                 bool& truncated) {
    root = {};
    truncated = false;
    return false;
}

bool PlatformUia::ElementAtPoint(int, int, DesktopElementInfo&) {
    return false;
}

}  // namespace prosophor
