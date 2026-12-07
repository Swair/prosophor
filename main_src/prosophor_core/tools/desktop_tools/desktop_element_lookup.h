// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

#include "platform/desktop_uia.h"

namespace prosophor {
namespace desktop_element_lookup {

struct Options {
    DesktopElementQuery query;
    std::string method = "auto";  // auto | uia | vision
    int timeout_ms = 0;           // >0 时轮询等待
    std::string target_text;      // 自然语言描述（视觉提示词用）
    std::string window_title;     // 视觉抓帧范围（空 = 全屏）
    bool include_self = false;
};

/// UIA 优先、视觉兜底（method=auto）。成功返回 true 并填 source="uia"/"vision"。
bool Lookup(const Options& options, DesktopElementInfo& out,
            std::string& source, std::string& error);

}  // namespace desktop_element_lookup
}  // namespace prosophor
