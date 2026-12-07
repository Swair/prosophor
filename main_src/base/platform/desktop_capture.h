// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace prosophor {

/// 桌面采集坐标空间的矩形：原点 = 虚拟桌面联合区域左上角 (0,0)。
/// 进程为 per-monitor-v2 DPI 感知时单位为物理像素；所有平台返回的
/// monitor/window/UIA/截图区域 rect 与输入 API 的鼠标坐标都在此空间。
struct DesktopRect {
    int left = 0;
    int top = 0;
    int width = 0;
    int height = 0;
};

/// 显示器信息（index=0 表示虚拟桌面联合区域，1..N 为单显示器）。
struct DesktopMonitorInfo {
    int index = 0;
    std::string device_name;   // "\\.\DISPLAY1"
    DesktopRect bounds;        // 采集空间
    DesktopRect work_area;     // 采集空间
    bool primary = false;
    int dpi = 96;
};

/// 顶层窗口信息（handle 为 HWND；跨模块以整数传递，避免头文件暴露 windows.h）。
struct DesktopWindowInfo {
    std::string title;
    intptr_t handle = 0;
    std::string class_name;
    int process_id = 0;
    std::string process_name;      // 可执行文件 basename
    DesktopRect bounds;            // DWM 可见边框（采集空间）
    DesktopRect window_rect;       // GetWindowRect（采集空间）
    int dpi = 96;
    bool minimized = false;
    bool maximized = false;
    bool focused = false;
    bool is_self = false;          // 属于当前进程
};

/// 一次抓屏的像素结果（top-down BGRA，行跨度 = width*4）。
struct DesktopCapture {
    std::vector<uint8_t> bgra;
    DesktopRect desktop_rect;      // 图像对应的桌面区域（采集空间）
    int width = 0;
    int height = 0;
};

/// 保存 PNG 后图像像素与桌面坐标的唯一映射。
/// saved_* 是 GDI+ 实际编码尺寸（可能因 max_width/max_height 等比缩小）。
struct DesktopImageLayout {
    DesktopRect desktop_rect;
    int source_width = 0;
    int source_height = 0;
    int saved_width = 0;
    int saved_height = 0;
    double scale_x = 1.0;
    double scale_y = 1.0;

    /// 图像像素 → 桌面坐标：desktop = desktop_rect.left/top + image / scale。
    bool ImageToDesktop(double image_x, double image_y, int& desktop_x,
                        int& desktop_y) const;
    bool DesktopToImage(int desktop_x, int desktop_y, double& image_x,
                        double& image_y) const;
    bool ContainsImagePoint(double image_x, double image_y) const;
};

struct DesktopCaptureOptions {
    /// 抓图前临时隐藏本进程所有可见顶层窗口（目标为自身窗口时自动跳过）。
    bool exclude_self = true;
    /// 窗口 BitBlt 得到全黑图时回退 PrintWindow(PW_RENDERFULLCONTENT)。
    bool printwindow_fallback = true;
};

enum class DesktopDpiMode {
    kUnaware,
    kSystemAware,
    kPerMonitorAware,
    kPerMonitorAwareV2,
};

struct DesktopDpiInfo {
    DesktopDpiMode mode = DesktopDpiMode::kUnaware;
    int system_dpi = 96;
    int primary_monitor_dpi = 96;
    bool capture_is_physical = false;  // false = 坐标被 DPI 虚拟化，需注意缩放
    std::string warning;               // 空 = 无降级
};

/// 桌面采集与输入抽象（参考 openakita tools/desktop 的能力面；Windows 实现，
/// 其他平台 IsSupported()=false）。
class PlatformDesktop {
public:
    static bool IsSupported();

    /// 当前进程 id（UIA 查询默认排除自身窗口用）；非 Windows 返回 0。
    static int CurrentProcessId();

    /// 幂等：确定 DPI 策略并准备平台资源。首次注册桌面工具时调用。
    static bool Initialize();
    static DesktopDpiInfo GetDpiInfo();

    /// 采集空间边界：{0,0,W,H}；Windows 原始虚拟屏坐标（可能为负）由
    /// GetVirtualScreenPhysical() 提供，供内部 SendInput/截图换算。
    static DesktopRect GetVirtualScreen();
    static DesktopRect GetVirtualScreenPhysical();

    static std::vector<DesktopMonitorInfo> ListMonitors();

    /// 抓屏入口；返回的 pixels.desktop_rect 为采集空间的图像源区域。
    static bool CaptureScreen(DesktopCapture& out,
                              const DesktopCaptureOptions& options = {});
    static bool CaptureMonitor(int monitor_index, DesktopCapture& out,
                               const DesktopCaptureOptions& options = {});
    static bool CaptureRegion(const DesktopRect& region, DesktopCapture& out,
                              const DesktopCaptureOptions& options = {});
    static bool CaptureWindow(intptr_t handle, DesktopCapture& out,
                              const DesktopCaptureOptions& options = {});

    /// BGRA 写 PNG；超出 max_width/max_height 时等比缩小，并把实际编码尺寸与
    /// 缩放写回 layout_out（截图工具据此向模型报告坐标换算）。
    static bool SaveCaptureToPng(const DesktopCapture& capture,
                                 const std::string& path_utf8, int max_width,
                                 int max_height, DesktopImageLayout& layout_out);

    /// DWM 可见边框（采集空间）；取不到时回退 GetWindowRect。
    static bool GetWindowFrameBounds(intptr_t handle, DesktopRect& out);

    // ── 输入（坐标一律为采集空间）──────────────────────────────────────
    static bool MoveMouse(int x, int y);
    static bool ClickMouse(int x, int y, const std::string& button, int click_count);
    static bool MouseButtonDown(int x, int y, const std::string& button);
    static bool MouseButtonUp(const std::string& button);
    static bool DragMouse(int start_x, int start_y, int end_x, int end_y,
                          const std::string& button, int duration_ms);

    /// 滚轮：vertical_lines > 0 向下滚；horizontal_lines > 0 向右滚。
    static bool ScrollWheel(int x, int y, int vertical_lines, int horizontal_lines);

    /// 向当前前台窗口输入 UTF-8 文本（支持中文/emoji，走 KEYEVENTF_UNICODE）。
    static bool TypeText(const std::string& utf8_text);

    /// 按下组合键（键名已由调用方规范化为小写别名；先按顺序按下，再反序抬起）。
    static bool PressKeyCombo(const std::vector<std::string>& keys);

    // ── 窗口管理（标题为 UTF-8；模糊匹配 = 大小写不敏感包含）────────────
    static std::vector<DesktopWindowInfo> ListWindows(bool visible_only = true);
    static bool FindWindowByTitleFuzzy(const std::string& title, DesktopWindowInfo& out);
    static bool ActivateWindow(intptr_t handle);
    static bool MinimizeWindow(intptr_t handle);
    static bool MaximizeWindow(intptr_t handle);
    static bool RestoreWindow(intptr_t handle);
    static bool CloseWindow(intptr_t handle);
};

}  // namespace prosophor
