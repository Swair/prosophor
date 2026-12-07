// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

#include "platform/desktop_capture.h"

namespace prosophor {
namespace desktop_coords {

/// 记录一次截图的实际图像布局，返回 screenshot_id（如 "shot-3"）。
/// 注册表按 session 保留最近若干张，15 分钟过期。
std::string StoreScreenshotLayout(const DesktopImageLayout& layout,
                                  const std::string& session_id);

/// 截图图像像素 → 桌面坐标。
/// screenshot_id 为空时取该会话最近一张截图；无记录时返回 false 并给出提示。
bool ResolveImagePoint(const std::string& screenshot_id,
                       const std::string& session_id, double image_x,
                       double image_y, int& desktop_x, int& desktop_y,
                       std::string& error);

/// 取该会话最近一张截图的布局（vision 定位换算用）。
bool ResolveLastImageLayout(const std::string& session_id, DesktopImageLayout& out);

/// 测试用：清空注册表。
void ClearAllForTest();

}  // namespace desktop_coords
}  // namespace prosophor
