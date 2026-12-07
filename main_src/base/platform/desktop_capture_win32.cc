// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Windows 桌面采集与输入实现（参考 openakita tools/desktop 的能力面）：
// - 截图：GDI BitBlt 虚拟桌面 + GDI+ PNG 编码（支持等比缩放并回报实际尺寸）
// - 输入：SendInput（鼠标绝对坐标 / Unicode 键盘 / 组合键 / 按住 / 拖拽）
// - 窗口：EnumWindows 枚举 + DWM 可见边框 + PID/类名/进程名 + 模糊标题匹配
// - 显示器：EnumDisplayMonitors + 每显示器 DPI
//
// 坐标约定：所有平台 API 使用「采集坐标空间」——虚拟桌面联合区域左上角
// = (0,0)，进程 PMv2 时单位为物理像素。内部与 Windows 原始虚拟屏坐标
// （可能为负）换算后再交给 GDI / SendInput。
//
// 注意：本文件包含 <windows.h>，依赖 NOMINMAX（prosophor_core 已全局定义）。

#include "platform/desktop_capture.h"

#include <windows.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "common/log_wrapper.h"

namespace prosophor {

namespace {

// ── UTF-8 / UTF-16 ─────────────────────────────────────────────────────────

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), size);
    if (!result.empty() && result.back() == L'\0') result.pop_back();
    return result;
}

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr,
                                         nullptr);
    if (size <= 0) return {};
    std::string result(static_cast<size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, result.data(), size, nullptr, nullptr);
    if (!result.empty() && result.back() == '\0') result.pop_back();
    return result;
}

std::wstring ToLowerWide(std::wstring text) {
    for (auto& ch : text) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return text;
}

// ── 坐标换算 ───────────────────────────────────────────────────────────────

/// Windows 原始虚拟桌面矩形（left/top 可能为负）。
RECT RawVirtualRect() {
    RECT rect{};
    rect.left = GetSystemMetrics(SM_XVIRTUALSCREEN);
    rect.top = GetSystemMetrics(SM_YVIRTUALSCREEN);
    rect.right = rect.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    rect.bottom = rect.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    return rect;
}

DesktopRect ToCaptureRect(const RECT& raw) {
    const RECT origin = RawVirtualRect();
    DesktopRect out;
    out.left = raw.left - origin.left;
    out.top = raw.top - origin.top;
    out.width = raw.right - raw.left;
    out.height = raw.bottom - raw.top;
    return out;
}

RECT ToRawRect(const DesktopRect& capture) {
    const RECT origin = RawVirtualRect();
    RECT raw{};
    raw.left = capture.left + origin.left;
    raw.top = capture.top + origin.top;
    raw.right = raw.left + capture.width;
    raw.bottom = raw.top + capture.height;
    return raw;
}

DesktopRect RectFromWindowRect(HWND hwnd) {
    RECT rect{};
    GetWindowRect(hwnd, &rect);
    return ToCaptureRect(rect);
}

// ── DPI ────────────────────────────────────────────────────────────────────

DesktopDpiMode CurrentDpiMode() {
    const DPI_AWARENESS_CONTEXT context = GetThreadDpiAwarenessContext();
    if (AreDpiAwarenessContextsEqual(context, DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
        return DesktopDpiMode::kPerMonitorAwareV2;
    }
    switch (GetAwarenessFromDpiAwarenessContext(context)) {
        case DPI_AWARENESS_UNAWARE:
            return DesktopDpiMode::kUnaware;
        case DPI_AWARENESS_SYSTEM_AWARE:
            return DesktopDpiMode::kSystemAware;
        case DPI_AWARENESS_PER_MONITOR_AWARE:
            return DesktopDpiMode::kPerMonitorAware;
        default:
            return DesktopDpiMode::kUnaware;
    }
}

struct OwnWindowProbe {
    DWORD process_id = 0;
    bool found = false;
};

BOOL CALLBACK OwnWindowProbeCallback(HWND hwnd, LPARAM lparam) {
    auto* probe = reinterpret_cast<OwnWindowProbe*>(lparam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == probe->process_id && IsWindowVisible(hwnd)) {
        probe->found = true;
        return FALSE;
    }
    return TRUE;
}

bool HasOwnVisibleWindows() {
    OwnWindowProbe probe{GetCurrentProcessId(), false};
    EnumWindows(&OwnWindowProbeCallback, reinterpret_cast<LPARAM>(&probe));
    return probe.found;
}

struct MonitorEnumContext {
    std::vector<DesktopMonitorInfo>* monitors = nullptr;
    int next_index = 1;
    int primary_dpi = 96;
};

BOOL CALLBACK MonitorEnumCallback(HMONITOR monitor, HDC, LPRECT, LPARAM lparam) {
    auto* ctx = reinterpret_cast<MonitorEnumContext*>(lparam);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return TRUE;

    DesktopMonitorInfo entry;
    entry.index = ctx->next_index++;
    entry.device_name = WideToUtf8(info.szDevice);
    entry.bounds = ToCaptureRect(info.rcMonitor);
    entry.work_area = ToCaptureRect(info.rcWork);
    entry.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;

    UINT dpi_x = 96;
    UINT dpi_y = 96;
    if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
        entry.dpi = static_cast<int>(dpi_x);
    }
    if (entry.primary) ctx->primary_dpi = entry.dpi;
    ctx->monitors->push_back(entry);
    return TRUE;
}

int PrimaryMonitorDpi() {
    std::vector<DesktopMonitorInfo> monitors;
    MonitorEnumContext ctx{&monitors, 1, 96};
    EnumDisplayMonitors(nullptr, nullptr, &MonitorEnumCallback,
                        reinterpret_cast<LPARAM>(&ctx));
    return ctx.primary_dpi;
}

std::once_flag g_dpi_once;
DesktopDpiInfo g_dpi_info;

void DetectDpiOnce() {
    g_dpi_info.system_dpi = static_cast<int>(GetDpiForSystem());
    g_dpi_info.mode = CurrentDpiMode();

    // 只有进程还没有自有可见窗口时才调整 DPI 感知：SDL 窗口一旦创建，
    // 再改变进程 DPI 会打乱已有窗口布局。
    if (g_dpi_info.mode != DesktopDpiMode::kPerMonitorAwareV2 &&
        !HasOwnVisibleWindows()) {
        if (SetProcessDpiAwarenessContext(
                DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {
            g_dpi_info.mode = DesktopDpiMode::kPerMonitorAwareV2;
        }
    }

    g_dpi_info.capture_is_physical =
        (g_dpi_info.mode == DesktopDpiMode::kPerMonitorAwareV2);
    if (!g_dpi_info.capture_is_physical) {
        g_dpi_info.warning =
            "进程 DPI 感知不是 per-monitor-v2，截图/UIA 坐标可能受系统缩放影响";
    }
}

// ── 自身窗口隐藏（exclude-self）────────────────────────────────────────────

std::vector<HWND> HideOwnWindows(HWND skip) {
    struct HideContext {
        DWORD process_id = 0;
        HWND skip = nullptr;
        std::vector<HWND>* hidden = nullptr;
    };
    std::vector<HWND> hidden;
    HideContext ctx{GetCurrentProcessId(), skip, &hidden};
    EnumWindows(
        [](HWND hwnd, LPARAM lparam) -> BOOL {
            auto* context = reinterpret_cast<HideContext*>(lparam);
            if (hwnd == context->skip || !IsWindowVisible(hwnd)) return TRUE;
            DWORD pid = 0;
            GetWindowThreadProcessId(hwnd, &pid);
            if (pid != context->process_id) return TRUE;
            ShowWindow(hwnd, SW_HIDE);
            context->hidden->push_back(hwnd);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
    if (!hidden.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return hidden;
}

void RestoreHiddenWindows(const std::vector<HWND>& hidden) {
    for (HWND hwnd : hidden) {
        if (IsWindow(hwnd)) ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    }
}

// ── 截图 ───────────────────────────────────────────────────────────────────

bool CaptureDib(const RECT& raw_rect, std::vector<uint8_t>& bgra) {
    const int width = raw_rect.right - raw_rect.left;
    const int height = raw_rect.bottom - raw_rect.top;
    if (width <= 0 || height <= 0) return false;

    HDC screen_dc = GetDC(nullptr);
    if (!screen_dc) return false;
    HDC mem_dc = CreateCompatibleDC(screen_dc);

    bool ok = false;
    HBITMAP bitmap = nullptr;
    if (mem_dc) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = -height;  // top-down
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        bitmap = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (bitmap && pixels) {
            HGDIOBJ old = SelectObject(mem_dc, bitmap);
            // CAPTUREBLT: 连同分层窗口（部分叠加层）一起抓
            if (BitBlt(mem_dc, 0, 0, width, height, screen_dc, raw_rect.left, raw_rect.top,
                       SRCCOPY | CAPTUREBLT)) {
                const size_t bytes = static_cast<size_t>(width) * height * 4;
                const auto* src = static_cast<const uint8_t*>(pixels);
                bgra.assign(src, src + bytes);
                ok = true;
            }
            SelectObject(mem_dc, old);
        }
    }

    if (bitmap) DeleteObject(bitmap);
    if (mem_dc) DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
    return ok;
}

/// 窗口 BitBlt 常见全黑（DWM 合成/Chromium/UWP）；回退 PrintWindow。
bool CapturePrintWindowToDib(HWND hwnd, int width, int height,
                             std::vector<uint8_t>& bgra) {
    if (!hwnd || width <= 0 || height <= 0) return false;

    HDC screen_dc = GetDC(nullptr);
    if (!screen_dc) return false;
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    bool ok = false;
    HBITMAP bitmap = nullptr;
    if (mem_dc) {
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = width;
        bmi.bmiHeader.biHeight = -height;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* pixels = nullptr;
        bitmap = CreateDIBSection(screen_dc, &bmi, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (bitmap && pixels) {
            HGDIOBJ old = SelectObject(mem_dc, bitmap);
            BOOL printed = PrintWindow(hwnd, mem_dc, PW_RENDERFULLCONTENT);
            if (!printed) printed = PrintWindow(hwnd, mem_dc, 0);
            if (printed) {
                const size_t bytes = static_cast<size_t>(width) * height * 4;
                const auto* src = static_cast<const uint8_t*>(pixels);
                bgra.assign(src, src + bytes);
                ok = true;
            }
            SelectObject(mem_dc, old);
        }
    }
    if (bitmap) DeleteObject(bitmap);
    if (mem_dc) DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
    return ok;
}

/// 抽样检测全黑图（8M 像素全扫太慢，按固定步长采样即可）。
bool IsLikelyBlack(const std::vector<uint8_t>& bgra) {
    const size_t pixel_count = bgra.size() / 4;
    if (pixel_count == 0) return true;
    const size_t step = 97;
    for (size_t i = 0; i < pixel_count; i += step) {
        const size_t base = i * 4;
        if (bgra[base] || bgra[base + 1] || bgra[base + 2]) return false;
    }
    return true;
}

bool CapturePixels(const DesktopRect& desktop_rect, HWND fallback_window,
                   const DesktopCaptureOptions& options, DesktopCapture& out) {
    if (desktop_rect.width <= 0 || desktop_rect.height <= 0) return false;
    const RECT raw_rect = ToRawRect(desktop_rect);

    HWND self_target = nullptr;
    DWORD self_target_pid = 0;
    HWND target_window = fallback_window ? fallback_window : nullptr;
    if (target_window) {
        GetWindowThreadProcessId(target_window, &self_target_pid);
        if (self_target_pid == GetCurrentProcessId()) self_target = target_window;
    }

    const std::vector<HWND> hidden =
        options.exclude_self ? HideOwnWindows(self_target) : std::vector<HWND>{};
    std::vector<uint8_t> pixels;
    const bool captured = CaptureDib(raw_rect, pixels);
    RestoreHiddenWindows(hidden);
    if (!captured) return false;

    if (target_window && options.printwindow_fallback && IsLikelyBlack(pixels)) {
        std::vector<uint8_t> window_pixels;
        if (CapturePrintWindowToDib(target_window, desktop_rect.width,
                                    desktop_rect.height, window_pixels) &&
            !IsLikelyBlack(window_pixels)) {
            pixels = std::move(window_pixels);
        }
    }

    out.bgra = std::move(pixels);
    out.desktop_rect = desktop_rect;
    out.width = desktop_rect.width;
    out.height = desktop_rect.height;
    return true;
}

int GetEncoderClsid(const WCHAR* mime, CLSID* out) {
    UINT count = 0;
    UINT size = 0;
    Gdiplus::GetImageEncodersSize(&count, &size);
    if (size == 0) return -1;
    std::vector<uint8_t> buffer(size);
    auto* codecs = reinterpret_cast<Gdiplus::ImageCodecInfo*>(buffer.data());
    Gdiplus::GetImageEncoders(count, size, codecs);
    for (UINT i = 0; i < count; ++i) {
        if (wcscmp(codecs[i].MimeType, mime) == 0) {
            *out = codecs[i].Clsid;
            return static_cast<int>(i);
        }
    }
    return -1;
}

// ── 输入 ───────────────────────────────────────────────────────────────────

void SendMouseInput(DWORD flags, LONG dx, LONG dy, DWORD data) {
    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    input.mi.mouseData = data;
    input.mi.dwFlags = flags;
    SendInput(1, &input, sizeof(INPUT));
}

/// 采集空间坐标 → SendInput 绝对坐标（0..65535，基于虚拟桌面）。
bool ResolveAbsolutePoint(int x, int y, LONG& abs_x, LONG& abs_y) {
    const DesktopRect screen = PlatformDesktop::GetVirtualScreen();
    if (x < 0 || y < 0 || x >= screen.width || y >= screen.height) return false;
    abs_x = static_cast<LONG>((static_cast<long long>(x) * 65535) /
                              std::max(1, screen.width - 1));
    abs_y = static_cast<LONG>((static_cast<long long>(y) * 65535) /
                              std::max(1, screen.height - 1));
    return true;
}

bool ResolveButtonFlags(const std::string& button, DWORD& down_flag, DWORD& up_flag) {
    if (button == "right") {
        down_flag = MOUSEEVENTF_RIGHTDOWN;
        up_flag = MOUSEEVENTF_RIGHTUP;
        return true;
    }
    if (button == "middle") {
        down_flag = MOUSEEVENTF_MIDDLEDOWN;
        up_flag = MOUSEEVENTF_MIDDLEUP;
        return true;
    }
    if (button == "left" || button.empty()) {
        down_flag = MOUSEEVENTF_LEFTDOWN;
        up_flag = MOUSEEVENTF_LEFTUP;
        return true;
    }
    return false;
}

bool LookupVirtualKey(const std::string& name, WORD& vk, bool& extended) {
    extended = false;
    if (name.size() == 1) {
        const char c = name[0];
        if (c >= 'a' && c <= 'z') {
            vk = static_cast<WORD>(std::toupper(static_cast<unsigned char>(c)));
            return true;
        }
        if (c >= '0' && c <= '9') {
            vk = static_cast<WORD>(c);
            return true;
        }
        return false;
    }

    static const std::unordered_map<std::string, WORD> kKeys = {
        {"ctrl", VK_CONTROL},      {"alt", VK_MENU},        {"shift", VK_SHIFT},
        {"win", VK_LWIN},          {"enter", VK_RETURN},    {"tab", VK_TAB},
        {"escape", VK_ESCAPE},     {"space", VK_SPACE},     {"backspace", VK_BACK},
        {"delete", VK_DELETE},     {"insert", VK_INSERT},   {"home", VK_HOME},
        {"end", VK_END},           {"pageup", VK_PRIOR},    {"pagedown", VK_NEXT},
        {"up", VK_UP},             {"down", VK_DOWN},       {"left", VK_LEFT},
        {"right", VK_RIGHT},       {"printscreen", VK_SNAPSHOT}, {"scrolllock", VK_SCROLL},
        {"pause", VK_PAUSE},       {"capslock", VK_CAPITAL}, {"numlock", VK_NUMLOCK},
        {"f1", VK_F1},   {"f2", VK_F2},   {"f3", VK_F3},   {"f4", VK_F4},
        {"f5", VK_F5},   {"f6", VK_F6},   {"f7", VK_F7},   {"f8", VK_F8},
        {"f9", VK_F9},   {"f10", VK_F10}, {"f11", VK_F11}, {"f12", VK_F12},
    };
    auto it = kKeys.find(name);
    if (it == kKeys.end()) return false;
    vk = it->second;
    extended = (vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT ||
                vk == VK_HOME || vk == VK_END || vk == VK_PRIOR || vk == VK_NEXT ||
                vk == VK_INSERT || vk == VK_DELETE);
    return true;
}

// ── 窗口 ───────────────────────────────────────────────────────────────────

std::string ProcessNameFromPid(DWORD pid) {
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!handle) return {};
    wchar_t path[MAX_PATH * 2] = {};
    DWORD size = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
    std::string name;
    if (QueryFullProcessImageNameW(handle, 0, path, &size)) {
        std::wstring path_str(path, size);
        const size_t slash = path_str.find_last_of(L"\\/");
        if (slash != std::wstring::npos) path_str = path_str.substr(slash + 1);
        name = WideToUtf8(path_str);
    }
    CloseHandle(handle);
    return name;
}

bool GetFrameBoundsRaw(HWND hwnd, RECT& out) {
    RECT raw{};
    const HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &raw,
                                             sizeof(raw));
    if (SUCCEEDED(hr) && raw.right > raw.left && raw.bottom > raw.top) {
        out = raw;
        return true;
    }
    if (!GetWindowRect(hwnd, &raw)) return false;
    out = raw;
    return out.right > out.left && out.bottom > out.top;
}

DesktopWindowInfo MakeWindowInfo(HWND hwnd,
                                 std::unordered_map<DWORD, std::string>* process_cache) {
    DesktopWindowInfo info;
    info.handle = reinterpret_cast<intptr_t>(hwnd);
    wchar_t title[512] = {};
    GetWindowTextW(hwnd, title, 512);
    info.title = WideToUtf8(title);

    wchar_t class_name[256] = {};
    GetClassNameW(hwnd, class_name, 256);
    info.class_name = WideToUtf8(class_name);

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    info.process_id = static_cast<int>(pid);
    info.is_self = (pid == GetCurrentProcessId());
    if (pid != 0) {
        if (process_cache) {
            auto it = process_cache->find(pid);
            if (it == process_cache->end()) {
                it = process_cache->emplace(pid, ProcessNameFromPid(pid)).first;
            }
            info.process_name = it->second;
        } else {
            info.process_name = ProcessNameFromPid(pid);
        }
    }

    RECT frame{};
    if (GetFrameBoundsRaw(hwnd, frame)) {
        info.bounds = ToCaptureRect(frame);
    } else {
        info.bounds = RectFromWindowRect(hwnd);
    }
    info.window_rect = RectFromWindowRect(hwnd);
    info.dpi = static_cast<int>(GetDpiForWindow(hwnd));
    if (info.dpi <= 0) info.dpi = 96;
    info.minimized = IsIconic(hwnd) != FALSE;
    info.maximized = IsZoomed(hwnd) != FALSE;
    info.focused = GetForegroundWindow() == hwnd;
    return info;
}

struct WindowEnumContext {
    std::vector<DesktopWindowInfo>* windows = nullptr;
    bool visible_only = true;
    std::unordered_map<DWORD, std::string> process_cache;
};

BOOL CALLBACK EnumWindowsCallback(HWND hwnd, LPARAM lparam) {
    auto* ctx = reinterpret_cast<WindowEnumContext*>(lparam);
    if (ctx->visible_only && !IsWindowVisible(hwnd)) return TRUE;
    wchar_t title[16] = {};
    if (GetWindowTextW(hwnd, title, 15) <= 0) return TRUE;  // 跳过无标题工具窗
    ctx->windows->push_back(MakeWindowInfo(hwnd, &ctx->process_cache));
    return TRUE;
}

std::vector<DesktopWindowInfo> EnumerateWindows(bool visible_only) {
    std::vector<DesktopWindowInfo> windows;
    WindowEnumContext ctx{&windows, visible_only, {}};
    EnumWindows(&EnumWindowsCallback, reinterpret_cast<LPARAM>(&ctx));
    return windows;
}

bool TitleMatches(const std::string& title, const std::wstring& needle_lower) {
    if (needle_lower.empty()) return false;
    const std::wstring haystack = ToLowerWide(Utf8ToWide(title));
    return haystack.find(needle_lower) != std::wstring::npos;
}

}  // namespace

// ── 布局映射 ───────────────────────────────────────────────────────────────

bool DesktopImageLayout::ImageToDesktop(double image_x, double image_y,
                                        int& desktop_x, int& desktop_y) const {
    if (scale_x <= 0.0 || scale_y <= 0.0) return false;
    desktop_x = desktop_rect.left + static_cast<int>(std::lround(image_x / scale_x));
    desktop_y = desktop_rect.top + static_cast<int>(std::lround(image_y / scale_y));
    return true;
}

bool DesktopImageLayout::DesktopToImage(int desktop_x, int desktop_y, double& image_x,
                                        double& image_y) const {
    image_x = (desktop_x - desktop_rect.left) * scale_x;
    image_y = (desktop_y - desktop_rect.top) * scale_y;
    return true;
}

bool DesktopImageLayout::ContainsImagePoint(double image_x, double image_y) const {
    return image_x >= 0.0 && image_y >= 0.0 && image_x < saved_width &&
           image_y < saved_height;
}

// ── 能力 / DPI ─────────────────────────────────────────────────────────────

bool PlatformDesktop::IsSupported() {
    return true;
}

int PlatformDesktop::CurrentProcessId() {
    return static_cast<int>(GetCurrentProcessId());
}

bool PlatformDesktop::Initialize() {
    std::call_once(g_dpi_once, DetectDpiOnce);
    return true;
}

DesktopDpiInfo PlatformDesktop::GetDpiInfo() {
    Initialize();
    DesktopDpiInfo info = g_dpi_info;
    info.primary_monitor_dpi = PrimaryMonitorDpi();
    return info;
}

DesktopRect PlatformDesktop::GetVirtualScreen() {
    const RECT raw = RawVirtualRect();
    DesktopRect out;
    out.width = raw.right - raw.left;
    out.height = raw.bottom - raw.top;
    return out;
}

DesktopRect PlatformDesktop::GetVirtualScreenPhysical() {
    const RECT raw = RawVirtualRect();
    DesktopRect out;
    out.left = raw.left;
    out.top = raw.top;
    out.width = raw.right - raw.left;
    out.height = raw.bottom - raw.top;
    return out;
}

std::vector<DesktopMonitorInfo> PlatformDesktop::ListMonitors() {
    std::vector<DesktopMonitorInfo> monitors;
    MonitorEnumContext ctx{&monitors, 1, 96};
    EnumDisplayMonitors(nullptr, nullptr, &MonitorEnumCallback,
                        reinterpret_cast<LPARAM>(&ctx));

    DesktopMonitorInfo union_monitor;
    union_monitor.index = 0;
    union_monitor.device_name = "virtual-desktop";
    union_monitor.bounds = GetVirtualScreen();
    union_monitor.work_area = union_monitor.bounds;
    union_monitor.primary = false;
    union_monitor.dpi = ctx.primary_dpi;
    monitors.insert(monitors.begin(), union_monitor);
    return monitors;
}

// ── 抓屏 ───────────────────────────────────────────────────────────────────

bool PlatformDesktop::CaptureScreen(DesktopCapture& out,
                                    const DesktopCaptureOptions& options) {
    out = {};
    DesktopRect screen = GetVirtualScreen();
    if (screen.width <= 0 || screen.height <= 0) return false;
    return CapturePixels(screen, nullptr, options, out);
}

bool PlatformDesktop::CaptureMonitor(int monitor_index, DesktopCapture& out,
                                     const DesktopCaptureOptions& options) {
    out = {};
    if (monitor_index == 0) return CaptureScreen(out, options);
    for (const auto& monitor : ListMonitors()) {
        if (monitor.index == monitor_index) {
            return CaptureRegion(monitor.bounds, out, options);
        }
    }
    return false;
}

bool PlatformDesktop::CaptureRegion(const DesktopRect& region, DesktopCapture& out,
                                    const DesktopCaptureOptions& options) {
    out = {};
    if (region.width <= 0 || region.height <= 0) return false;
    return CapturePixels(region, nullptr, options, out);
}

bool PlatformDesktop::CaptureWindow(intptr_t handle, DesktopCapture& out,
                                    const DesktopCaptureOptions& options) {
    out = {};
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!IsWindow(hwnd) || IsIconic(hwnd)) return false;

    DesktopRect frame;
    if (!GetWindowFrameBounds(handle, frame)) return false;
    return CapturePixels(frame, hwnd, options, out);
}

bool PlatformDesktop::SaveCaptureToPng(const DesktopCapture& capture,
                                       const std::string& path_utf8, int max_width,
                                       int max_height, DesktopImageLayout& layout_out) {
    layout_out = {};
    const int width = capture.width;
    const int height = capture.height;
    if (width <= 0 || height <= 0 || path_utf8.empty()) return false;
    const size_t expected = static_cast<size_t>(width) * height * 4;
    if (capture.bgra.size() < expected) return false;

    const std::wstring wide_path = Utf8ToWide(path_utf8);
    if (wide_path.empty()) return false;

    // GDI+ 要求 GdiplusStartup/Shutdown 在同一线程成对调用；每次编码配对一次。
    Gdiplus::GdiplusStartupInput startup_input;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &startup_input, nullptr) != Gdiplus::Ok) {
        LOG_ERROR("desktop capture: GdiplusStartup failed");
        return false;
    }

    bool ok = false;
    int saved_width = width;
    int saved_height = height;
    CLSID png_clsid{};
    if (GetEncoderClsid(L"image/png", &png_clsid) >= 0) {
        // Bitmap 不接管像素内存：存活期覆盖 Save 调用即可
        Gdiplus::Bitmap source(width, height, width * 4, PixelFormat32bppRGB,
                               const_cast<BYTE*>(capture.bgra.data()));
        double scale = 1.0;
        if (max_width > 0 && width > max_width) {
            scale = std::min(scale, static_cast<double>(max_width) / width);
        }
        if (max_height > 0 && height > max_height) {
            scale = std::min(scale, static_cast<double>(max_height) / height);
        }
        if (scale >= 1.0) {
            ok = source.Save(wide_path.c_str(), &png_clsid, nullptr) == Gdiplus::Ok;
        } else {
            saved_width = std::max(1, static_cast<int>(std::lround(width * scale)));
            saved_height = std::max(1, static_cast<int>(std::lround(height * scale)));
            Gdiplus::Bitmap scaled(saved_width, saved_height, PixelFormat32bppRGB);
            Gdiplus::Graphics graphics(&scaled);
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
            graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
            graphics.DrawImage(&source, 0, 0, saved_width, saved_height);
            ok = scaled.Save(wide_path.c_str(), &png_clsid, nullptr) == Gdiplus::Ok;
        }
    }

    Gdiplus::GdiplusShutdown(token);
    if (!ok) return false;

    layout_out.desktop_rect = capture.desktop_rect;
    layout_out.source_width = width;
    layout_out.source_height = height;
    layout_out.saved_width = saved_width;
    layout_out.saved_height = saved_height;
    layout_out.scale_x =
        static_cast<double>(saved_width) / static_cast<double>(width);
    layout_out.scale_y =
        static_cast<double>(saved_height) / static_cast<double>(height);
    return true;
}

bool PlatformDesktop::GetWindowFrameBounds(intptr_t handle, DesktopRect& out) {
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!IsWindow(hwnd)) return false;
    RECT raw{};
    if (!GetFrameBoundsRaw(hwnd, raw)) return false;
    out = ToCaptureRect(raw);
    return out.width > 0 && out.height > 0;
}

// ── 鼠标 ───────────────────────────────────────────────────────────────────

bool PlatformDesktop::MoveMouse(int x, int y) {
    LONG abs_x = 0;
    LONG abs_y = 0;
    if (!ResolveAbsolutePoint(x, y, abs_x, abs_y)) return false;
    SendMouseInput(MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK, abs_x,
                   abs_y, 0);
    return true;
}

bool PlatformDesktop::ClickMouse(int x, int y, const std::string& button,
                                 int click_count) {
    if (!MoveMouse(x, y)) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));  // 悬停稳定

    DWORD down_flag = 0;
    DWORD up_flag = 0;
    if (!ResolveButtonFlags(button, down_flag, up_flag)) return false;

    const int count = click_count <= 0 ? 1 : click_count;
    for (int i = 0; i < count; ++i) {
        SendMouseInput(down_flag, 0, 0, 0);
        SendMouseInput(up_flag, 0, 0, 0);
        if (count > 1 && i + 1 < count) {
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
    }
    return true;
}

bool PlatformDesktop::MouseButtonDown(int x, int y, const std::string& button) {
    if (!MoveMouse(x, y)) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    DWORD down_flag = 0;
    DWORD up_flag = 0;
    if (!ResolveButtonFlags(button, down_flag, up_flag)) return false;
    SendMouseInput(down_flag, 0, 0, 0);
    return true;
}

bool PlatformDesktop::MouseButtonUp(const std::string& button) {
    DWORD down_flag = 0;
    DWORD up_flag = 0;
    if (!ResolveButtonFlags(button, down_flag, up_flag)) return false;
    SendMouseInput(up_flag, 0, 0, 0);
    return true;
}

bool PlatformDesktop::DragMouse(int start_x, int start_y, int end_x, int end_y,
                                const std::string& button, int duration_ms) {
    const DesktopRect screen = GetVirtualScreen();
    if (start_x < 0 || start_y < 0 || end_x < 0 || end_y < 0 ||
        start_x >= screen.width || start_y >= screen.height ||
        end_x >= screen.width || end_y >= screen.height) {
        return false;
    }
    DWORD down_flag = 0;
    DWORD up_flag = 0;
    if (!ResolveButtonFlags(button, down_flag, up_flag)) return false;

    if (!MoveMouse(start_x, start_y)) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    SendMouseInput(down_flag, 0, 0, 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(30));

    const int total_ms = std::clamp(duration_ms, 10, 10000);
    const int steps = std::clamp(total_ms / 15, 1, 200);
    for (int i = 1; i <= steps; ++i) {
        const double t = static_cast<double>(i) / steps;
        const int x = static_cast<int>(std::lround(start_x + (end_x - start_x) * t));
        const int y = static_cast<int>(std::lround(start_y + (end_y - start_y) * t));
        MoveMouse(x, y);
        std::this_thread::sleep_for(
            std::chrono::milliseconds(std::max(1, total_ms / steps)));
    }
    SendMouseInput(up_flag, 0, 0, 0);
    return true;
}

bool PlatformDesktop::ScrollWheel(int x, int y, int vertical_lines,
                                  int horizontal_lines) {
    if (!MoveMouse(x, y)) return false;
    if (vertical_lines != 0) {
        // Windows: mouseData 正 = 向上滚；调用方语义正 = 向下
        SendMouseInput(MOUSEEVENTF_WHEEL, 0, 0,
                       static_cast<DWORD>(-vertical_lines * WHEEL_DELTA));
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (horizontal_lines != 0) {
        SendMouseInput(MOUSEEVENTF_HWHEEL, 0, 0,
                       static_cast<DWORD>(horizontal_lines * WHEEL_DELTA));
    }
    return vertical_lines != 0 || horizontal_lines != 0;
}

// ── 键盘 ───────────────────────────────────────────────────────────────────

bool PlatformDesktop::TypeText(const std::string& utf8_text) {
    if (utf8_text.empty()) return true;
    const std::wstring wide = Utf8ToWide(utf8_text);
    if (wide.empty()) return false;

    int typed = 0;
    for (wchar_t ch : wide) {
        INPUT inputs[2]{};
        inputs[0].type = INPUT_KEYBOARD;
        inputs[0].ki.wScan = ch;
        inputs[0].ki.dwFlags = KEYEVENTF_UNICODE;
        inputs[1] = inputs[0];
        inputs[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        if (SendInput(2, inputs, sizeof(INPUT)) != 2) return false;
        ++typed;
        if (typed % 32 == 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    }
    return true;
}

bool PlatformDesktop::PressKeyCombo(const std::vector<std::string>& keys) {
    if (keys.empty()) return false;

    struct ResolvedKey {
        WORD vk = 0;
        bool extended = false;
    };
    std::vector<ResolvedKey> resolved;
    resolved.reserve(keys.size());
    for (const auto& name : keys) {
        ResolvedKey key;
        if (!LookupVirtualKey(name, key.vk, key.extended)) {
            LOG_WARN("desktop input: unknown key '{}'", name);
            return false;
        }
        resolved.push_back(key);
    }

    auto send_key = [](const ResolvedKey& key, bool key_up) {
        INPUT input{};
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = key.vk;
        input.ki.dwFlags = 0;
        if (key.extended) input.ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
        if (key_up) input.ki.dwFlags |= KEYEVENTF_KEYUP;
        SendInput(1, &input, sizeof(INPUT));
    };

    for (const auto& key : resolved) send_key(key, false);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    for (auto it = resolved.rbegin(); it != resolved.rend(); ++it) send_key(*it, true);
    return true;
}

// ── 窗口管理 ───────────────────────────────────────────────────────────────

std::vector<DesktopWindowInfo> PlatformDesktop::ListWindows(bool visible_only) {
    return EnumerateWindows(visible_only);
}

bool PlatformDesktop::FindWindowByTitleFuzzy(const std::string& title,
                                             DesktopWindowInfo& out) {
    if (title.empty()) {
        HWND foreground = GetForegroundWindow();
        if (!foreground) return false;
        out = MakeWindowInfo(foreground, nullptr);
        return true;
    }

    const std::wstring needle = ToLowerWide(Utf8ToWide(title));
    if (needle.empty()) return false;

    // 优先可见窗口，再兜底全部
    for (const auto& window : EnumerateWindows(true)) {
        if (TitleMatches(window.title, needle)) {
            out = window;
            return true;
        }
    }
    for (const auto& window : EnumerateWindows(false)) {
        if (TitleMatches(window.title, needle)) {
            out = window;
            return true;
        }
    }
    return false;
}

bool PlatformDesktop::ActivateWindow(intptr_t handle) {
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!IsWindow(hwnd)) return false;
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);

    // 绕过前台锁：临时附着到前台线程
    HWND foreground = GetForegroundWindow();
    const DWORD foreground_thread =
        foreground ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    const DWORD target_thread = GetWindowThreadProcessId(hwnd, nullptr);
    bool attached = false;
    if (foreground_thread && target_thread && foreground_thread != target_thread) {
        attached = AttachThreadInput(foreground_thread, target_thread, TRUE) != FALSE;
    }
    const BOOL activated = SetForegroundWindow(hwnd);
    BringWindowToTop(hwnd);
    if (attached) AttachThreadInput(foreground_thread, target_thread, FALSE);
    return activated != FALSE || GetForegroundWindow() == hwnd;
}

bool PlatformDesktop::MinimizeWindow(intptr_t handle) {
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!IsWindow(hwnd)) return false;
    return ShowWindow(hwnd, SW_MINIMIZE) != FALSE;
}

bool PlatformDesktop::MaximizeWindow(intptr_t handle) {
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!IsWindow(hwnd)) return false;
    return ShowWindow(hwnd, SW_MAXIMIZE) != FALSE;
}

bool PlatformDesktop::RestoreWindow(intptr_t handle) {
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!IsWindow(hwnd)) return false;
    return ShowWindow(hwnd, SW_RESTORE) != FALSE;
}

bool PlatformDesktop::CloseWindow(intptr_t handle) {
    HWND hwnd = reinterpret_cast<HWND>(handle);
    if (!IsWindow(hwnd)) return false;
    return PostMessageW(hwnd, WM_CLOSE, 0, 0) != FALSE;
}

}  // namespace prosophor
