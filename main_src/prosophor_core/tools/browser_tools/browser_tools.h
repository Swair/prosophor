// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

namespace prosophor {

class ToolRegistry;

/// 注册 browser_* 工具族（内建浏览器自动化，CDP 直连 Chrome/Edge）。
/// 调用方负责检查 browser.enabled；本函数无副作用地登记 schema 与 executor。
void RegisterBrowserTools(ToolRegistry& registry);

}  // namespace prosophor
