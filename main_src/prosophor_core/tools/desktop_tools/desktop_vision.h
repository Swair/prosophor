// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include "platform/desktop_capture.h"
#include "platform/desktop_uia.h"

namespace prosophor {
namespace desktop_vision {

/// 为视觉分析抓取一帧并落盘。
struct CaptureForVision {
    DesktopCapture capture;
    DesktopImageLayout layout;
    std::filesystem::path path;
};

struct CaptureTarget {
    std::string window_title;   // 非空 = 窗口截图
    int monitor_index = 0;      // >0 = 指定显示器
    bool has_region = false;
    DesktopRect region;         // has_region = 区域截图
    bool include_self = false;
};

bool CaptureAndSave(const CaptureTarget& target, CaptureForVision& out,
                    std::string& error);

struct VisionElementMatch {
    bool found = false;
    DesktopElementInfo element;
    std::string reasoning;
};

/// 视觉模型定位元素；bbox 以截图图像像素返回，内部换算为桌面坐标。
VisionElementMatch FindElement(const CaptureForVision& capture,
                               const std::string& target);

/// 截图分析 / 问答（analyze_query 可空 = 概述屏幕）。
std::string Analyze(const CaptureForVision& capture, const std::string& query);

struct OcrResult {
    std::string text;
    std::vector<std::pair<std::string, DesktopRect>> lines;
};

OcrResult ExtractText(const CaptureForVision& capture, bool include_boxes,
                      int max_chars);

}  // namespace desktop_vision
}  // namespace prosophor
