// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "tools/browser_tools/browser_detect.h"

#include <cstdlib>

#include "common/file_utils.h"
#include "config/config.h"

namespace prosophor {
namespace browser_detect {

namespace {

bool IsExistingFile(const std::filesystem::path& path) {
    std::error_code ec;
    return std::filesystem::is_regular_file(path, ec);
}

std::string EnvOr(const char* name, const char* fallback) {
    const char* value = std::getenv(name);
    return (value != nullptr && value[0] != '\0') ? std::string(value)
                                                  : std::string(fallback);
}

std::string FirstExisting(const std::vector<std::filesystem::path>& candidates) {
    for (const auto& candidate : candidates) {
        if (IsExistingFile(candidate)) return candidate.string();
    }
    return "";
}

char PathListSeparator() {
#ifdef _WIN32
    return ';';
#else
    return ':';
#endif
}

std::vector<std::string> BrowserFileNames() {
#ifdef _WIN32
    return {"chrome.exe", "msedge.exe"};
#else
    return {"google-chrome", "google-chrome-stable", "chromium", "chromium-browser",
            "microsoft-edge"};
#endif
}

std::vector<std::filesystem::path> KnownInstallCandidates() {
    std::vector<std::filesystem::path> candidates;
#if defined(_WIN32)
    const std::string program_files = EnvOr("ProgramFiles", "C:\\Program Files");
    const std::string program_files_x86 = EnvOr("ProgramFiles(x86)", "C:\\Program Files (x86)");
    const std::string local_app_data = EnvOr("LOCALAPPDATA", "");
    candidates.push_back(std::filesystem::path(program_files) / "Google" / "Chrome" /
                         "Application" / "chrome.exe");
    candidates.push_back(std::filesystem::path(program_files_x86) / "Google" / "Chrome" /
                         "Application" / "chrome.exe");
    if (!local_app_data.empty()) {
        candidates.push_back(std::filesystem::path(local_app_data) / "Google" / "Chrome" /
                             "Application" / "chrome.exe");
    }
    candidates.push_back(std::filesystem::path(program_files_x86) / "Microsoft" / "Edge" /
                         "Application" / "msedge.exe");
    candidates.push_back(std::filesystem::path(program_files) / "Microsoft" / "Edge" /
                         "Application" / "msedge.exe");
    if (!local_app_data.empty()) {
        candidates.push_back(std::filesystem::path(local_app_data) / "Microsoft" / "Edge" /
                             "Application" / "msedge.exe");
    }
#elif defined(__APPLE__)
    candidates.emplace_back("/Applications/Google Chrome.app/Contents/MacOS/Google Chrome");
    candidates.emplace_back("/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge");
    candidates.emplace_back("/Applications/Chromium.app/Contents/MacOS/Chromium");
#else
    candidates.emplace_back("/usr/bin/google-chrome");
    candidates.emplace_back("/usr/bin/google-chrome-stable");
    candidates.emplace_back("/usr/bin/chromium");
    candidates.emplace_back("/usr/bin/chromium-browser");
    candidates.emplace_back("/usr/bin/microsoft-edge");
    candidates.emplace_back("/opt/google/chrome/chrome");
    candidates.emplace_back("/snap/bin/chromium");
#endif
    return candidates;
}

}  // namespace

std::string FindOnPath(const std::string& path_env, const std::vector<std::string>& file_names) {
    const char separator = PathListSeparator();
    size_t start = 0;
    while (start <= path_env.size()) {
        size_t end = path_env.find(separator, start);
        if (end == std::string::npos) end = path_env.size();

        const std::string dir = path_env.substr(start, end - start);
        if (!dir.empty()) {
            for (const auto& name : file_names) {
                const auto candidate = std::filesystem::path(dir) / name;
                if (IsExistingFile(candidate)) return candidate.string();
            }
        }

        if (end == path_env.size()) break;
        start = end + 1;
    }
    return "";
}

std::string ResolveBrowserExecutable(const BrowserConfig& config, std::string& error) {
    error.clear();

    if (!config.executable.empty()) {
        const auto configured = std::filesystem::path(ExpandHome(config.executable));
        if (IsExistingFile(configured)) return configured.string();
        error = "配置的 browser.executable 不存在: " + config.executable;
        return "";
    }

    std::string found = FirstExisting(KnownInstallCandidates());
    if (!found.empty()) return found;

    found = FindOnPath(EnvOr("PATH", ""), BrowserFileNames());
    if (!found.empty()) return found;

    error =
        "未检测到可用的浏览器（Chrome / Edge）。请安装 Chrome 或 Edge，"
        "或在设置中把 browser.executable 指向 chrome.exe / msedge.exe。";
    return "";
}

std::filesystem::path ResolveProfileDir(const BrowserConfig& config) {
    if (!config.profile_dir.empty()) {
        return std::filesystem::path(ExpandHome(config.profile_dir));
    }
    return ProsophorConfig::BaseDir() / "browser" / "profile";
}

std::filesystem::path ResolveScreenshotDir(const BrowserConfig& config) {
    if (!config.screenshot_dir.empty()) {
        return std::filesystem::path(ExpandHome(config.screenshot_dir));
    }
    return ProsophorConfig::BaseDir() / "browser" / "screenshots";
}

}  // namespace browser_detect
}  // namespace prosophor
