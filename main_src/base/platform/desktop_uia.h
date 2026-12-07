// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "platform/desktop_capture.h"

namespace prosophor {

/// UIA 元素快照（不持有 COM 指针；rect 为采集空间）。
struct DesktopElementInfo {
    std::string name;
    std::string control_type;   // "Button" / "Edit" / ...；未知时 "Control(<id>)"
    std::string automation_id;
    std::string class_name;
    std::string value;          // ValuePattern/LegacyIAccessible 读到的值
    intptr_t handle = 0;        // 原生 HWND，0 = 无
    int process_id = 0;
    DesktopRect rect;
    bool enabled = true;
    bool visible = true;        // !IsOffscreen
    bool focused = false;
};

/// 元素查询条件。name_exact 优先；其余字段为空表示不限制。
/// name_contains 用于自然语言/模糊描述（大小写不敏感子串）。
struct DesktopElementQuery {
    std::string name_exact;
    std::string name_contains;
    std::string automation_id;
    std::string class_name;
    std::string control_type;   // 规范化名称，如 "Button"；空 = 任意
    intptr_t root_handle = 0;   // 0 = 桌面根；>0 = 窗口子树
    int exclude_process_id = 0; // 跳过该进程的元素（默认由工具层传自身 pid）
    bool visible_only = true;
    bool enabled_only = false;
    int max_depth = 12;
    int max_nodes = 2000;
    int max_results = 20;
    int timeout_ms = 0;         // 仅 WaitFor 使用
};

/// 元素树节点（inspect 输出用）。
struct DesktopElementNode {
    DesktopElementInfo info;
    std::vector<DesktopElementNode> children;
};

/// Windows UI Automation 抽象；非 Windows 平台 IsSupported()=false。
class PlatformUia {
public:
    static bool IsSupported();

    /// 幂等：每线程初始化 COM 与 IUIAutomation。
    static bool Initialize();
    static void Shutdown();

    static bool FindFirst(const DesktopElementQuery& query, DesktopElementInfo& out);
    static bool FindAll(const DesktopElementQuery& query,
                        std::vector<DesktopElementInfo>& out);

    /// 轮询直到命中或超时；interval_ms 默认 300。
    static bool WaitFor(const DesktopElementQuery& query, int timeout_ms,
                        int interval_ms, DesktopElementInfo& out);

    /// 读取窗口/桌面根下的元素树；truncated 表示触碰节点/深度上限。
    static bool GetElementTree(intptr_t root_handle, int max_depth,
                               bool include_invisible, int max_nodes,
                               DesktopElementNode& root, bool& truncated);

    static bool ElementAtPoint(int x, int y, DesktopElementInfo& out);
};

}  // namespace prosophor
