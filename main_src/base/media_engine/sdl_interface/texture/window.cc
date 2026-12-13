// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "media/texture/window.h"
#include <SDL3/SDL.h>
#include <filesystem>
#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"
#include "misc/freetype/imgui_freetype.h"
#include "log_wrapper.h"
#include "media/media_core.h"
#include "media/font/droid_sans_font.h"

#if defined(_WIN32)
#include <windows.h>
#endif

namespace media_engine {

struct Window::Impl {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    ImGuiContext* imgui_ctx = nullptr;
    int width = 0;
    int height = 0;
    bool transparent_bg = false;
    // 仅普通窗口应用 Win11 原生装饰；透明/无边框的 sprite/托盘窗口保持纯净
    bool native_theme = false;
};

namespace {

#if defined(_WIN32)
/// Win11 原生窗口质感：圆角 + 标题栏配色跟随主题（失败时静默忽略）。
void ApplyNativeWindowTheme(SDL_Window* window) {
    if (!window) return;
    SDL_PropertiesID props = SDL_GetWindowProperties(window);
    HWND hwnd = static_cast<HWND>(
        SDL_GetPointerProperty(props, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (!hwnd) return;
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    using DwmSetAttributeFn = HRESULT(WINAPI*)(HWND, DWORD, LPCVOID, DWORD);
    auto set_attr = reinterpret_cast<DwmSetAttributeFn>(
        GetProcAddress(dwm, "DwmSetWindowAttribute"));
    if (!set_attr) {
        FreeLibrary(dwm);
        return;
    }
    const int corner = 2;  // DWMWCP_ROUND
    set_attr(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
    const COLORREF caption = RGB(Colors::CaptionBg.r, Colors::CaptionBg.g, Colors::CaptionBg.b);
    set_attr(hwnd, 35 /*DWMWA_CAPTION_COLOR*/, &caption, sizeof(caption));
    const COLORREF caption_text = RGB(Colors::CaptionText.r, Colors::CaptionText.g, Colors::CaptionText.b);
    set_attr(hwnd, 36 /*DWMWA_TEXT_COLOR*/, &caption_text, sizeof(caption_text));
    const BOOL dark = FALSE;  // 两套主题均为浅色标题栏
    set_attr(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
    FreeLibrary(dwm);
}
#else
void ApplyNativeWindowTheme(SDL_Window*) {}
#endif

void SetupImGui(ImGuiContext* ctx, SDL_Window* window, SDL_Renderer* renderer,
                const WindowConfig& cfg, int width, int height) {
    ImGui::SetCurrentContext(ctx);
    MediaCore::SetupStyle(cfg.transparent_bg);

    ImGuiIO& io = ImGui::GetIO();

    // Base font: 优先系统现代 UI 字体（Segoe UI / SF / Inter），失败回退内嵌 Droid Sans
    bool base_loaded = false;
    {
        const char* ui_fonts[] = {
#if defined(_WIN32)
            "C:/Windows/Fonts/segoeui.ttf",
            "C:/Windows/Fonts/SegUIVar.ttf",
#elif defined(__APPLE__)
            "/System/Library/Fonts/SFNS.ttf",
            "/System/Library/Fonts/SFNSDisplay.ttf",
#endif
            "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
        };
        for (const char* path : ui_fonts) {
            if (!path) continue;
            std::error_code ec;
            if (!std::filesystem::exists(path, ec) || ec) continue;
            if (io.Fonts->AddFontFromFileTTF(path, 20.0f) != nullptr) {
                base_loaded = true;
                break;
            }
        }
    }
    if (!base_loaded) {
        ImFontConfig base_cfg;
        base_cfg.FontDataOwnedByAtlas = false;
        io.Fonts->AddFontFromMemoryTTF(
            const_cast<uint8_t*>(s_droid_sans_ttf), s_droid_sans_ttf_size, 20.0f, &base_cfg);
    }
    // Merge: CJK font for Chinese characters (if available)
    if (cfg.use_shared_font) {
        auto& shared = MediaCore::Instance().GetSharedChineseFont();
        if (!shared.data.empty()) {
            ImFontConfig merge_cfg;
            merge_cfg.MergeMode = true;
            merge_cfg.FontDataOwnedByAtlas = false;
            io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(shared.data.data()),
                static_cast<int>(shared.data.size()), 20.0f, &merge_cfg,
                io.Fonts->GetGlyphRangesChineseFull());
        }
        // Merge: Emoji font (Segoe UI Emoji etc.) for emoji characters
        auto& emoji = MediaCore::Instance().GetSharedEmojiFont();
        if (!emoji.data.empty()) {
            ImFontConfig merge_cfg;
            merge_cfg.MergeMode = true;
            merge_cfg.FontDataOwnedByAtlas = false;
            merge_cfg.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LoadColor
                                      | ImGuiFreeTypeLoaderFlags_Bitmap;
            static const ImWchar emoji_ranges[] = {
                0x2000, 0x206F,  // General Punctuation (ZWJ)
                0x2600, 0x27BF,  // Misc Symbols + Dingbats
                0xFE00, 0xFE0F,  // Variation Selectors
                0x1F000, 0x1FFFF, // SMP — most emoji
                0
            };
            io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(emoji.data.data()),
                static_cast<int>(emoji.data.size()), 20.0f, &merge_cfg, emoji_ranges);
        }
    }

    if (!ImGui_ImplSDL3_InitForSDLRenderer(window, renderer)) {
        LOG_ERROR("[Window] Failed to init SDL3 backend");
    }
    if (!ImGui_ImplSDLRenderer3_Init(renderer)) {
        LOG_ERROR("[Window] Failed to init SDLRenderer3 backend");
    }

    LOG_INFO("[Window] Window + ImGui created ({}x{}, transparent={})",
             width, height, cfg.transparent_bg);
}

} // anonymous namespace

Window::Window(const char* title, int width, int height,
               const WindowConfig& cfg)
    : impl_(std::make_unique<Impl>()) {
    impl_->width = width;
    impl_->height = height;
    impl_->transparent_bg = cfg.transparent_bg;
    impl_->native_theme = !cfg.borderless && !cfg.transparent_window && !cfg.skip_taskbar;

    uint32_t sdl_flags = 0;
    if (cfg.resizable)          sdl_flags |= SDL_WINDOW_RESIZABLE;
    if (cfg.borderless)         sdl_flags |= SDL_WINDOW_BORDERLESS;
    if (cfg.transparent_window) sdl_flags |= SDL_WINDOW_TRANSPARENT;
    if (cfg.skip_taskbar)       sdl_flags |= SDL_WINDOW_UTILITY;
    if (cfg.always_on_top)      sdl_flags |= SDL_WINDOW_ALWAYS_ON_TOP;

    if (!SDL_CreateWindowAndRenderer(title, width, height, sdl_flags,
                                      &impl_->window, &impl_->renderer)) {
        LOG_ERROR("[Window] Failed to create window '{}': {}", title, SDL_GetError());
        return;
    }

    // 以 SDL 实际窗口尺寸为准（高 DPI / 屏幕限制可能与请求值不同），避免布局超出边框
    int actual_w = width, actual_h = height;
    SDL_GetWindowSize(impl_->window, &actual_w, &actual_h);
    if (actual_w > 0 && actual_h > 0) {
        impl_->width = actual_w;
        impl_->height = actual_h;
    }

    impl_->imgui_ctx = ImGui::CreateContext();
    SetupImGui(impl_->imgui_ctx, impl_->window, impl_->renderer, cfg,
               impl_->width, impl_->height);
    if (impl_->native_theme) ApplyNativeWindowTheme(impl_->window);
}

void Window::ApplyNativeTheme() {
    if (impl_ && impl_->window && impl_->native_theme) ApplyNativeWindowTheme(impl_->window);
}

Window::~Window() {
    if (impl_ && impl_->imgui_ctx) {
        ImGui::SetCurrentContext(impl_->imgui_ctx);
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext(impl_->imgui_ctx);
        impl_->imgui_ctx = nullptr;
    }
    if (impl_) {
        if (impl_->renderer) SDL_DestroyRenderer(impl_->renderer);
        if (impl_->window) SDL_DestroyWindow(impl_->window);
    }
}

Window::Window(Window&& other) noexcept
    : impl_(std::move(other.impl_)) {}

SDL_Window* Window::GetSDLWindow() const { return impl_->window; }
SDL_Renderer* Window::GetSDLRenderer() const { return impl_->renderer; }
int Window::GetWidth() const { return impl_->width; }
int Window::GetHeight() const { return impl_->height; }

void Window::SetWindowSize(int w, int h) {
    impl_->width = w;
    impl_->height = h;
    if (impl_->window) SDL_SetWindowSize(impl_->window, w, h);
}

void Window::BeginFrame(uint8_t clear_r, uint8_t clear_g,
                         uint8_t clear_b, uint8_t clear_a) {
    if (!impl_->renderer || !impl_->imgui_ctx) return;
    SDL_SetRenderDrawColor(impl_->renderer, clear_r, clear_g, clear_b, clear_a);
    SDL_RenderClear(impl_->renderer);
    ImGui::SetCurrentContext(impl_->imgui_ctx);
    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

void Window::EndFrame() {
    if (!impl_->renderer || !impl_->imgui_ctx) return;
    ImGui::SetCurrentContext(impl_->imgui_ctx);
    ImGui::Render();
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), impl_->renderer);
    SDL_RenderPresent(impl_->renderer);
}

void Window::RenderFrame(const std::function<void()>& ui_fn,
                          uint8_t clear_r, uint8_t clear_g,
                          uint8_t clear_b, uint8_t clear_a) {
    if (!ui_fn || !impl_->renderer || !impl_->imgui_ctx) return;

    SDL_SetRenderDrawColor(impl_->renderer, clear_r, clear_g, clear_b, clear_a);
    SDL_RenderClear(impl_->renderer);

    auto* prev = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(impl_->imgui_ctx);

    ImGui_ImplSDLRenderer3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();

    ui_fn();

    ImGui::Render();
    ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), impl_->renderer);

    ImGui::SetCurrentContext(prev);

    SDL_RenderPresent(impl_->renderer);
}

void Window::NotifyResized(int w, int h) {
    impl_->width = w;
    impl_->height = h;
}

void Window::SetAspectRatio(float ratio) {
    if (impl_->window) {
        SDL_SetWindowAspectRatio(impl_->window, ratio, ratio);
    }
}

void Window::SetMinSize(int min_w, int min_h) {
    if (impl_->window) {
        SDL_SetWindowMinimumSize(impl_->window, min_w, min_h);
    }
}

ImGuiContext* Window::GetImGuiContext() const {
    return impl_->imgui_ctx;
}

bool Window::HasTransparentBg() const {
    return impl_->transparent_bg;
}

void Window::Show() {
    if (impl_->window) {
        SDL_ShowWindow(impl_->window);
    }
}

void Window::Hide() {
    if (impl_->window) {
        SDL_HideWindow(impl_->window);
    }
}

bool Window::IsShown() const {
    return impl_->window && SDL_GetWindowFlags(impl_->window) & SDL_WINDOW_HIDDEN == 0;
}

void Window::SetTitle(const char* title) {
    if (impl_->window) SDL_SetWindowTitle(impl_->window, title);
}


void Window::SetPosition(int x, int y) {
    if (impl_->window) SDL_SetWindowPosition(impl_->window, x, y);
}

void Window::GetPosition(int* x, int* y) const {
    if (impl_->window) {
        SDL_GetWindowPosition(impl_->window, x, y);
    } else {
        if (x) *x = 0;
        if (y) *y = 0;
    }
}

bool Window::ProcessEvent(const void* sdl_event) {
    if (!impl_->imgui_ctx || !sdl_event) return false;
    auto* prev = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(impl_->imgui_ctx);
    bool ret = ImGui_ImplSDL3_ProcessEvent(static_cast<const SDL_Event*>(sdl_event));
    ImGui::SetCurrentContext(prev);
    return ret;
}

} // namespace media_engine
