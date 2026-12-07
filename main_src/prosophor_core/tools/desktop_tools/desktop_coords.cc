// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "tools/desktop_tools/desktop_coords.h"

#include <algorithm>
#include <chrono>
#include <mutex>
#include <utility>
#include <vector>

namespace prosophor {
namespace desktop_coords {

namespace {

struct ScreenshotEntry {
    std::string id;
    std::string session_id;
    DesktopImageLayout layout;
    std::chrono::steady_clock::time_point created;
};

constexpr size_t kMaxEntries = 16;
constexpr auto kTtl = std::chrono::minutes(15);

std::mutex g_layout_mutex;
std::vector<ScreenshotEntry> g_entries;
int g_sequence = 0;

void PruneLocked() {
    const auto now = std::chrono::steady_clock::now();
    g_entries.erase(
        std::remove_if(g_entries.begin(), g_entries.end(),
                       [&](const ScreenshotEntry& entry) {
                           return now - entry.created > kTtl;
                       }),
        g_entries.end());
    while (g_entries.size() >= kMaxEntries) {
        g_entries.erase(g_entries.begin());
    }
}

const ScreenshotEntry* FindLatestLocked(const std::string& session_id) {
    if (session_id.empty()) {
        if (g_entries.empty()) return nullptr;
        return &g_entries.back();
    }
    for (auto it = g_entries.rbegin(); it != g_entries.rend(); ++it) {
        if (it->session_id == session_id) return &*it;
    }
    return nullptr;
}

}  // namespace

std::string StoreScreenshotLayout(const DesktopImageLayout& layout,
                                  const std::string& session_id) {
    std::lock_guard<std::mutex> lock(g_layout_mutex);
    PruneLocked();

    ScreenshotEntry entry;
    entry.id = "shot-" + std::to_string(++g_sequence);
    entry.session_id = session_id;
    entry.layout = layout;
    entry.created = std::chrono::steady_clock::now();
    const std::string id = entry.id;
    g_entries.push_back(std::move(entry));
    return id;
}

bool ResolveImagePoint(const std::string& screenshot_id,
                       const std::string& session_id, double image_x,
                       double image_y, int& desktop_x, int& desktop_y,
                       std::string& error) {
    error.clear();
    std::lock_guard<std::mutex> lock(g_layout_mutex);
    PruneLocked();

    const ScreenshotEntry* entry = nullptr;
    if (!screenshot_id.empty()) {
        for (const auto& candidate : g_entries) {
            if (candidate.id == screenshot_id) {
                entry = &candidate;
                break;
            }
        }
        if (!entry) {
            error = "找不到截图 " + screenshot_id + "（可能已过期）。请先 desktop_screenshot。";
            return false;
        }
    } else {
        entry = FindLatestLocked(session_id);
        if (!entry) {
            error = "当前会话还没有截图记录；请先 desktop_screenshot，"
                    "或把坐标换算成桌面坐标后使用 coordinate_space=\"desktop\"。";
            return false;
        }
    }

    const DesktopImageLayout& layout = entry->layout;
    if (!layout.ContainsImagePoint(image_x, image_y)) {
        error = "图像坐标 (" + std::to_string(static_cast<long long>(image_x)) + "," +
                std::to_string(static_cast<long long>(image_y)) +
                ") 超出截图图像范围 " + std::to_string(layout.saved_width) + "x" +
                std::to_string(layout.saved_height) + "。";
        return false;
    }
    return layout.ImageToDesktop(image_x, image_y, desktop_x, desktop_y);
}

bool ResolveLastImageLayout(const std::string& session_id,
                            DesktopImageLayout& out) {
    std::lock_guard<std::mutex> lock(g_layout_mutex);
    PruneLocked();
    const ScreenshotEntry* entry = FindLatestLocked(session_id);
    if (!entry) return false;
    out = entry->layout;
    return true;
}

void ClearAllForTest() {
    std::lock_guard<std::mutex> lock(g_layout_mutex);
    g_entries.clear();
    g_sequence = 0;
}

}  // namespace desktop_coords
}  // namespace prosophor
