// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
//
// 非 Windows 平台的桌面采集/输入空实现：能力探测返回 false，工具不注册。

#include "platform/desktop_capture.h"

namespace prosophor {

bool DesktopImageLayout::ImageToDesktop(double, double, int&, int&) const {
    return false;
}

bool DesktopImageLayout::DesktopToImage(int, int, double&, double&) const {
    return false;
}

bool DesktopImageLayout::ContainsImagePoint(double, double) const {
    return false;
}

bool PlatformDesktop::IsSupported() {
    return false;
}

int PlatformDesktop::CurrentProcessId() {
    return 0;
}

bool PlatformDesktop::Initialize() {
    return false;
}

DesktopDpiInfo PlatformDesktop::GetDpiInfo() {
    return {};
}

DesktopRect PlatformDesktop::GetVirtualScreen() {
    return {};
}

DesktopRect PlatformDesktop::GetVirtualScreenPhysical() {
    return {};
}

std::vector<DesktopMonitorInfo> PlatformDesktop::ListMonitors() {
    return {};
}

bool PlatformDesktop::CaptureScreen(DesktopCapture& out, const DesktopCaptureOptions&) {
    out = {};
    return false;
}

bool PlatformDesktop::CaptureMonitor(int, DesktopCapture& out,
                                     const DesktopCaptureOptions&) {
    out = {};
    return false;
}

bool PlatformDesktop::CaptureRegion(const DesktopRect&, DesktopCapture& out,
                                    const DesktopCaptureOptions&) {
    out = {};
    return false;
}

bool PlatformDesktop::CaptureWindow(intptr_t, DesktopCapture& out,
                                    const DesktopCaptureOptions&) {
    out = {};
    return false;
}

bool PlatformDesktop::SaveCaptureToPng(const DesktopCapture&, const std::string&, int,
                                       int, DesktopImageLayout& layout_out) {
    layout_out = {};
    return false;
}

bool PlatformDesktop::GetWindowFrameBounds(intptr_t, DesktopRect& out) {
    out = {};
    return false;
}

bool PlatformDesktop::MoveMouse(int, int) {
    return false;
}

bool PlatformDesktop::ClickMouse(int, int, const std::string&, int) {
    return false;
}

bool PlatformDesktop::MouseButtonDown(int, int, const std::string&) {
    return false;
}

bool PlatformDesktop::MouseButtonUp(const std::string&) {
    return false;
}

bool PlatformDesktop::DragMouse(int, int, int, int, const std::string&, int) {
    return false;
}

bool PlatformDesktop::ScrollWheel(int, int, int, int) {
    return false;
}

bool PlatformDesktop::TypeText(const std::string&) {
    return false;
}

bool PlatformDesktop::PressKeyCombo(const std::vector<std::string>&) {
    return false;
}

std::vector<DesktopWindowInfo> PlatformDesktop::ListWindows(bool) {
    return {};
}

bool PlatformDesktop::FindWindowByTitleFuzzy(const std::string&, DesktopWindowInfo&) {
    return false;
}

bool PlatformDesktop::ActivateWindow(intptr_t) {
    return false;
}

bool PlatformDesktop::MinimizeWindow(intptr_t) {
    return false;
}

bool PlatformDesktop::MaximizeWindow(intptr_t) {
    return false;
}

bool PlatformDesktop::RestoreWindow(intptr_t) {
    return false;
}

bool PlatformDesktop::CloseWindow(intptr_t) {
    return false;
}

}  // namespace prosophor
