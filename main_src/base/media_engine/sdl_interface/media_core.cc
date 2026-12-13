#include "media_core.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_dialog.h>
#include <SDL3_image/SDL_image.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>
#include "sdl_common.h"
#include "imgui.h"

#if defined(_WIN32)
#include <windows.h>
#endif

namespace media_engine {

namespace {
    const std::unordered_map<SDL_Scancode, EventType> kScancodeMap{
        // 字母键
        {SDL_SCANCODE_A, EventType::A},
        {SDL_SCANCODE_B, EventType::B},
        {SDL_SCANCODE_C, EventType::C},
        {SDL_SCANCODE_D, EventType::D},
        {SDL_SCANCODE_E, EventType::E},
        {SDL_SCANCODE_F, EventType::F},
        {SDL_SCANCODE_G, EventType::G},
        {SDL_SCANCODE_H, EventType::H},
        {SDL_SCANCODE_I, EventType::I},
        {SDL_SCANCODE_J, EventType::J},
        {SDL_SCANCODE_K, EventType::K},
        {SDL_SCANCODE_L, EventType::L},
        {SDL_SCANCODE_M, EventType::M},
        {SDL_SCANCODE_N, EventType::N},
        {SDL_SCANCODE_O, EventType::O},
        {SDL_SCANCODE_P, EventType::P},
        {SDL_SCANCODE_Q, EventType::Q},
        {SDL_SCANCODE_R, EventType::R},
        {SDL_SCANCODE_S, EventType::S},
        {SDL_SCANCODE_T, EventType::T},
        {SDL_SCANCODE_U, EventType::U},
        {SDL_SCANCODE_V, EventType::V},
        {SDL_SCANCODE_W, EventType::W},
        {SDL_SCANCODE_X, EventType::X},
        {SDL_SCANCODE_Y, EventType::Y},
        {SDL_SCANCODE_Z, EventType::Z},
        // 数字键
        {SDL_SCANCODE_0, EventType::NUM_0},
        {SDL_SCANCODE_1, EventType::NUM_1},
        {SDL_SCANCODE_2, EventType::NUM_2},
        {SDL_SCANCODE_3, EventType::NUM_3},
        {SDL_SCANCODE_4, EventType::NUM_4},
        {SDL_SCANCODE_5, EventType::NUM_5},
        {SDL_SCANCODE_6, EventType::NUM_6},
        {SDL_SCANCODE_7, EventType::NUM_7},
        {SDL_SCANCODE_8, EventType::NUM_8},
        {SDL_SCANCODE_9, EventType::NUM_9},
        // 功能键
        {SDL_SCANCODE_F1, EventType::F1},
        {SDL_SCANCODE_F2, EventType::F2},
        {SDL_SCANCODE_F3, EventType::F3},
        {SDL_SCANCODE_F4, EventType::F4},
        {SDL_SCANCODE_F5, EventType::F5},
        {SDL_SCANCODE_F6, EventType::F6},
        {SDL_SCANCODE_F7, EventType::F7},
        {SDL_SCANCODE_F8, EventType::F8},
        {SDL_SCANCODE_F9, EventType::F9},
        {SDL_SCANCODE_F10, EventType::F10},
        {SDL_SCANCODE_F11, EventType::F11},
        {SDL_SCANCODE_F12, EventType::F12},
        // 控制键
        {SDL_SCANCODE_ESCAPE, EventType::ESCAPE},
        {SDL_SCANCODE_TAB, EventType::TAB},
        {SDL_SCANCODE_CAPSLOCK, EventType::CAPSLOCK},
        {SDL_SCANCODE_LSHIFT, EventType::LSHIFT},
        {SDL_SCANCODE_RSHIFT, EventType::RSHIFT},
        {SDL_SCANCODE_LCTRL, EventType::LCTRL},
        {SDL_SCANCODE_RCTRL, EventType::RCTRL},
        {SDL_SCANCODE_LALT, EventType::LALT},
        {SDL_SCANCODE_RALT, EventType::RALT},
        // 导航键
        {SDL_SCANCODE_UP, EventType::UP},
        {SDL_SCANCODE_DOWN, EventType::DOWN},
        {SDL_SCANCODE_LEFT, EventType::LEFT},
        {SDL_SCANCODE_RIGHT, EventType::RIGHT},
        {SDL_SCANCODE_HOME, EventType::HOME},
        {SDL_SCANCODE_END, EventType::END},
        {SDL_SCANCODE_PAGEUP, EventType::PAGEUP},
        {SDL_SCANCODE_PAGEDOWN, EventType::PAGEDOWN},
        {SDL_SCANCODE_INSERT, EventType::INSERT},
        {SDL_SCANCODE_DELETE, EventType::DEL},
        // 常用键
        {SDL_SCANCODE_RETURN, EventType::ENTER},
        {SDL_SCANCODE_SPACE, EventType::SPACE},
        {SDL_SCANCODE_BACKSPACE, EventType::BACKSPACE},
        // 符号键
        {SDL_SCANCODE_MINUS, EventType::MINUS},
        {SDL_SCANCODE_EQUALS, EventType::EQUALS},
        {SDL_SCANCODE_LEFTBRACKET, EventType::LEFTBRACKET},
        {SDL_SCANCODE_RIGHTBRACKET, EventType::RIGHTBRACKET},
        {SDL_SCANCODE_BACKSLASH, EventType::BACKSLASH},
        {SDL_SCANCODE_SEMICOLON, EventType::SEMICOLON},
        {SDL_SCANCODE_APOSTROPHE, EventType::APOSTROPHE},
        {SDL_SCANCODE_GRAVE, EventType::GRAVE},
        {SDL_SCANCODE_COMMA, EventType::COMMA},
        {SDL_SCANCODE_PERIOD, EventType::PERIOD},
        {SDL_SCANCODE_SLASH, EventType::SLASH},
        // 小键盘
        {SDL_SCANCODE_KP_0, EventType::KP_0},
        {SDL_SCANCODE_KP_1, EventType::KP_1},
        {SDL_SCANCODE_KP_2, EventType::KP_2},
        {SDL_SCANCODE_KP_3, EventType::KP_3},
        {SDL_SCANCODE_KP_4, EventType::KP_4},
        {SDL_SCANCODE_KP_5, EventType::KP_5},
        {SDL_SCANCODE_KP_6, EventType::KP_6},
        {SDL_SCANCODE_KP_7, EventType::KP_7},
        {SDL_SCANCODE_KP_8, EventType::KP_8},
        {SDL_SCANCODE_KP_9, EventType::KP_9},
        {SDL_SCANCODE_KP_ENTER, EventType::KP_ENTER},
        {SDL_SCANCODE_KP_PLUS, EventType::KP_PLUS},
        {SDL_SCANCODE_KP_MINUS, EventType::KP_MINUS},
        {SDL_SCANCODE_KP_MULTIPLY, EventType::KP_MULTIPLY},
        {SDL_SCANCODE_KP_DIVIDE, EventType::KP_DIVIDE},
        {SDL_SCANCODE_KP_PERIOD, EventType::KP_PERIOD},
    };
}

static EventType EventConvert(const SDL_Event& sdl_event) {
    if (sdl_event.type != SDL_EVENT_KEY_DOWN)
        return EventType::NONE;
    auto it = kScancodeMap.find(sdl_event.key.scancode);
    return it != kScancodeMap.end() ? it->second : EventType::NONE;
}

void MediaCore::GetKeyboardState(std::vector<EventType>& event_list) {
    auto* keyboardState = SDL_GetKeyboardState(NULL);
    for (const auto& [sc, ev] : kScancodeMap) {
        if (keyboardState[sc])
            event_list.push_back(ev);
    }
}


void MediaCore::MediaInit() {
    SdlResource::Instance().Init();

    LoadSharedChineseFont();
    LoadSharedEmojiFont();

    last_timestamp_ns_ = SDL_GetTicksNS();
    frame_duration_ns_ = 1e9 / FPS_; // 纳秒转换
}

void MediaCore::SetFPS(uint64_t FPS) {
    FPS_ = FPS;
    frame_duration_ns_ = 1e9 / FPS_; // 纳秒转换
}

void MediaCore::FPSControl() {
    // 帧率控制
    uint64_t elapsed = SDL_GetTicksNS() - last_timestamp_ns_;
    if (elapsed < frame_duration_ns_) {
        uint64_t left_sleep = frame_duration_ns_ - elapsed;
        SDL_DelayNS(left_sleep);
        delta_s_ = frame_duration_ns_ / 1.0e9;
        // LOG_INFO("TaskManager", "{}, {}", frame_duration_ns_, delta_s_);
    }
    else {
        delta_s_ = elapsed / 1.0e9;
    }

    // RuntimeFPS_ = 1e9 / (SDL_GetTicksNS() - last_timestamp_ns_);
    // LOG_INFO(SDL_LOG_CATEGORY_APPLICATION, "{}, {}, {}, {}, {}", SDL_GetTicksNS(), last_timestamp_ns_, elapsed, frame_duration_ns_, RuntimeFPS_);

    last_timestamp_ns_ = SDL_GetTicksNS();
}


float MediaCore::GetDeltaTimeS() { return delta_s_; }

void MediaCore::LoadSharedChineseFont() {
    if (!shared_font_.data.empty()) return;
    // Try TTF fonts first (more compatible), then TTC
    const char* font_paths[] = {
        // Windows — 现代中文字形优先（雅黑 UI），再回退黑体/宋体
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/msyh.ttf",
        "C:/Windows/Fonts/msyhbd.ttf",
        "C:/Windows/Fonts/simhei.ttf",
        "C:/Windows/Fonts/simsun.ttc",
        "C:/Windows/Fonts/simsunb.ttf",
        // Linux — common CJK fonts
        // Fedora (DroidSansFallback is a regular TTF, preferred over VF TTC)
        "/usr/share/fonts/google-droid-sans-fonts/DroidSansFallbackFull.ttf",
        "/usr/share/fonts/google-noto-sans-cjk-vf-fonts/NotoSansCJK-VF.ttc",
        // Debian/Ubuntu (truetype)
        "/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
        "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
        // Debian/Ubuntu (opentype)
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJKsc-Regular.otf",
        // Arch Linux
        "/usr/share/fonts/truetype/wqy/wqy-microhei.ttc",
        "/usr/share/fonts/wqy-microhei/wqy-microhei.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
        // macOS — common CJK fonts
        "/System/Library/Fonts/PingFang.ttc",
        "/System/Library/Fonts/STHeiti Light.ttc",
        "/Library/Fonts/Arial Unicode.ttf",
        "~/Library/Fonts/NotoSansCJKsc-Regular.otf",
    };
    for (const auto* path : font_paths) {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) continue;
        auto sz = f.tellg();
        shared_font_.data.resize(static_cast<std::size_t>(sz));
        f.seekg(0);
        f.read(reinterpret_cast<char*>(shared_font_.data.data()), sz);
        LOG_INFO("[MediaCore] Loaded CJK font ({} bytes) from {}", static_cast<std::size_t>(sz), path);
        return;
    }
    LOG_WARN("[MediaCore] No Chinese font found, atlas will be default");
}

void MediaCore::LoadSharedEmojiFont() {
    if (!shared_emoji_font_.data.empty()) return;
    // Emoji 字体：Windows → Linux → macOS
    const char* emoji_paths[] = {
        "C:/Windows/Fonts/seguiemj.ttf",                      // Windows Segoe UI Emoji
        "/usr/share/fonts/google-noto-color-emoji-fonts/Noto-COLRv1.ttf", // Fedora
        "/usr/share/fonts/truetype/noto/NotoColorEmoji.ttf",  // Linux Noto Color Emoji
        "/usr/share/fonts/noto/NotoColorEmoji.ttf",           // Linux (alt path)
        "/usr/share/fonts/truetype/noto/NotoEmoji-Regular.ttf",
        "/usr/share/fonts/noto/NotoEmoji-Regular.ttf",
        "/usr/share/fonts/truetype/Symbola.ttf",
        "/usr/share/fonts/truetype/joypixels/JoyPixels.ttf",
        "/System/Library/Fonts/Apple Color Emoji.ttc",       // macOS
        "/Library/Fonts/Apple Color Emoji.ttc",               // macOS (alt)
    };
    for (const auto* path : emoji_paths) {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) continue;
        auto sz = f.tellg();
        shared_emoji_font_.data.resize(static_cast<std::size_t>(sz));
        f.seekg(0);
        f.read(reinterpret_cast<char*>(shared_emoji_font_.data.data()), sz);
        LOG_INFO("[MediaCore] Loaded Emoji font ({} bytes) from {}", static_cast<std::size_t>(sz), path);
        return;
    }
    LOG_WARN("[MediaCore] No Emoji font found, emoji will not render");
}

void MediaCore::MainRun() {
    while(!game_exit_) {
        EventProcess();
        Update();

        // Each window: BeginFrame → its own render handlers → EndFrame
        for (auto& w : all_windows_) {
            w->BeginFrame(0, 0, 0, 0);
            auto it = window_handlers_.find(w.get());
            if (it != window_handlers_.end()) {
                for (const auto& handler : it->second) {
                    handler();
                }
            }
            w->EndFrame();
        }

        FPSControl();
    }
}

void MediaCore::RegEventHandler(EventHandler handler) {
    event_handler_list_.push_back(handler);
}

void MediaCore::GetWindowPosition(int* x, int* y) const {
    if (primary_window_) {
        SDL_GetWindowPosition(primary_window_->GetSDLWindow(), x, y);
    }
}

void MediaCore::SetWindowSize(int w, int h) {
    if (!primary_window_) return;
    primary_window_->SetWindowSize(w, h);
}

void MediaCore::GetGlobalMousePosition(float* x, float* y) const {
    SDL_GetGlobalMouseState(x, y);
}

void MediaCore::SetWindowPosition(int x, int y) const {
    if (primary_window_) {
        SDL_SetWindowPosition(primary_window_->GetSDLWindow(), x, y);
    }
}

void MediaCore::CenterWindow(int w, int h) {
    if (!primary_window_) return;
    SDL_Window* win = primary_window_->GetSDLWindow();
    SDL_DisplayID display = SDL_GetDisplayForWindow(win);
    if (display == 0) {
        SetWindowSize(w, h);
        return;
    }
    SDL_Rect bounds;
    if (SDL_GetDisplayBounds(display, &bounds)) {
        primary_window_->SetWindowSize(w, h);
        int cx = bounds.x + (bounds.w - w) / 2;
        int cy = bounds.y + (bounds.h - h) / 2;
        SDL_SetWindowPosition(win, cx, cy);
    }
}

void MediaCore::ClampToDisplay() {
    if (!primary_window_) return;
    SDL_Window* win = primary_window_->GetSDLWindow();
    SDL_DisplayID display = SDL_GetDisplayForWindow(win);
    if (display == 0) return;
    SDL_Rect bounds;
    if (SDL_GetDisplayBounds(display, &bounds)) {
        int wx, wy;
        SDL_GetWindowPosition(win, &wx, &wy);
        int ww = primary_window_->GetWidth(), wh = primary_window_->GetHeight();
        if (wx + ww > bounds.x + bounds.w) wx = bounds.x + bounds.w - ww;
        if (wy + wh > bounds.y + bounds.h) wy = bounds.y + bounds.h - wh;
        if (wx < bounds.x) wx = bounds.x;
        if (wy < bounds.y) wy = bounds.y;
        SDL_SetWindowPosition(win, wx, wy);
    }
}

void MediaCore::RegMouseHandler(Window* window, MouseHandler handler) {
    if (window) {
        mouse_window_handlers_[window].push_back(std::move(handler));
    }
}

bool MediaCore::GetDisplayBoundsForWindow(Window* window, int* x, int* y, int* w, int* h) const {
    if (!window) return false;
    SDL_Window* win = window->GetSDLWindow();
    if (!win) return false;
    SDL_DisplayID display = SDL_GetDisplayForWindow(win);
    if (display == 0) return false;
    SDL_Rect bounds;
    if (!SDL_GetDisplayBounds(display, &bounds)) return false;
    if (x) *x = bounds.x;
    if (y) *y = bounds.y;
    if (w) *w = bounds.w;
    if (h) *h = bounds.h;
    return true;
}

void MediaCore::Quit() {
    game_exit_ = true;
    LOG_INFO("MediaCore, Quit game");
}

void MediaCore::RegUpdateHandler(UpdateHandler handler) {
    update_handlers_list_.push_back(handler);
}

void MediaCore::RegRenderHandler(Window* window, RenderHandler handler) {
    if (window) {
        window_handlers_[window].push_back(std::move(handler));
    }
}

void MediaCore::RegDropFileHandler(Window* window, DropFileHandler handler) {
    if (window) {
        drop_file_handlers_[window].push_back(std::move(handler));
    }
}

void MediaCore::ShowOpenImageDialog(const std::vector<std::string>& extensions,
                                    FileDialogCallback callback) {
    struct DialogContext {
        std::string pattern;
        SDL_DialogFileFilter filter;
        FileDialogCallback callback;
    };
    auto* context = new DialogContext;
    for (const auto& extension : extensions) {
        if (!context->pattern.empty()) context->pattern += ';';
        context->pattern += extension;
    }
    if (context->pattern.empty()) context->pattern = "*";
    context->filter = {"Images", context->pattern.c_str()};
    context->callback = std::move(callback);

    SDL_Window* parent = primary_window_ ? primary_window_->GetSDLWindow() : nullptr;
    SDL_ShowOpenFileDialog(
        [](void* userdata, const char* const* filelist, int /*filter*/) {
            auto* dialog = static_cast<DialogContext*>(userdata);
            PendingDialogResult result;
            result.callback = std::move(dialog->callback);
            if (filelist) {
                for (int i = 0; filelist[i] != nullptr; ++i) {
                    result.files.emplace_back(filelist[i]);
                }
            }
            auto& core = MediaCore::Instance();
            {
                std::lock_guard<std::mutex> lock(core.dialog_mutex_);
                core.pending_dialog_results_.push_back(std::move(result));
            }
            delete dialog;
        },
        context, parent, &context->filter, 1, nullptr, true);
}

bool MediaCore::ReadClipboardImageToPng(const std::string& out_path) {
#if defined(_WIN32)
    if (out_path.empty()) return false;

    bool opened = false;
    for (int attempt = 0; attempt < 3 && !opened; ++attempt) {
        opened = OpenClipboard(nullptr) != FALSE;
        if (!opened) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    if (!opened) return false;

    bool saved = false;

    // 1) 浏览器/部分应用提供原生 PNG 剪贴板格式：直接落盘。
    const UINT png_format = RegisterClipboardFormatW(L"PNG");
    if (png_format != 0 && IsClipboardFormatAvailable(png_format)) {
        HANDLE handle = GetClipboardData(png_format);
        if (handle) {
            const void* data = GlobalLock(handle);
            const SIZE_T size = GlobalSize(handle);
            if (data && size > 8) {
                std::ofstream out(out_path, std::ios::binary);
                out.write(static_cast<const char*>(data),
                          static_cast<std::streamsize>(size));
                saved = out.good();
            }
            if (data) GlobalUnlock(handle);
        }
    }

    // 2) 回退 CF_DIBV5/CF_DIB：解析 24/32 位 DIB，转 top-down XRGB 后存 PNG。
    if (!saved) {
        HANDLE handle = GetClipboardData(CF_DIBV5);
        if (!handle) handle = GetClipboardData(CF_DIB);
        if (handle) {
            auto* header = static_cast<BITMAPINFOHEADER*>(GlobalLock(handle));
            if (header) {
                const int width = header->biWidth;
                const int height = std::abs(header->biHeight);
                const int bpp = header->biBitCount;
                if (width > 0 && height > 0 && (bpp == 24 || bpp == 32)) {
                    size_t pixel_offset = header->biSize;
                    if (header->biCompression == BI_BITFIELDS &&
                        header->biSize == sizeof(BITMAPINFOHEADER)) {
                        pixel_offset += 12;  // 三个颜色掩码
                    }
                    const size_t src_stride =
                        ((static_cast<size_t>(width) * bpp + 31) / 32) * 4;
                    if (GlobalSize(handle) >= pixel_offset + src_stride * height) {
                        SDL_Surface* surface = SDL_CreateSurface(
                            width, height, SDL_PIXELFORMAT_XRGB8888);
                        if (surface) {
                            auto* dst = static_cast<uint8_t*>(surface->pixels);
                            const auto* src =
                                reinterpret_cast<const uint8_t*>(header) + pixel_offset;
                            const bool bottom_up = header->biHeight > 0;
                            const int bytes_per_pixel = bpp / 8;
                            for (int row = 0; row < height; ++row) {
                                const int src_row = bottom_up ? (height - 1 - row) : row;
                                const uint8_t* src_line = src + src_row * src_stride;
                                uint8_t* dst_line = dst + row * surface->pitch;
                                for (int x = 0; x < width; ++x) {
                                    dst_line[x * 4 + 0] = src_line[x * bytes_per_pixel + 0];
                                    dst_line[x * 4 + 1] = src_line[x * bytes_per_pixel + 1];
                                    dst_line[x * 4 + 2] = src_line[x * bytes_per_pixel + 2];
                                    dst_line[x * 4 + 3] = 255;
                                }
                            }
                            saved = IMG_SavePNG(surface, out_path.c_str()) == 0;
                            SDL_DestroySurface(surface);
                        }
                    }
                }
                GlobalUnlock(handle);
            }
        }
    }

    CloseClipboard();
    return saved;
#else
    (void)out_path;
    return false;
#endif
}

void MediaCore::EventProcess() {
    std::vector<EventType> event_list{};
    SDL_Event event;

    while (SDL_PollEvent(&event) != 0) {
        // Route to ImGui + all windows
        for (auto& w : all_windows_) {
            w->ProcessEvent(&event);
        }

        // Helper: match SDL window ID → our Window*
        auto find_win = [&](SDL_WindowID id) -> Window* {
            if (!id) return nullptr;
            for (auto& w : all_windows_) {
                if (SDL_GetWindowID(w->GetSDLWindow()) == id) return w.get();
            }
            return nullptr;
        };

        // Route to mouse handlers
        MouseEvent me{};
        switch (event.type) {
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
            case SDL_EVENT_MOUSE_BUTTON_UP:
                me.type = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN
                              ? MouseEventType::DOWN : MouseEventType::UP;
                me.x = static_cast<int>(event.button.x);
                me.y = static_cast<int>(event.button.y);
                me.button = static_cast<MouseButton>(event.button.button);
                me.window = find_win(event.button.windowID);
                break;
            case SDL_EVENT_MOUSE_MOTION:
                me.type = MouseEventType::MOTION;
                me.x = static_cast<int>(event.motion.x);
                me.y = static_cast<int>(event.motion.y);
                me.dx = static_cast<int>(event.motion.xrel);
                me.dy = static_cast<int>(event.motion.yrel);
                me.window = find_win(event.motion.windowID);
                break;
            case SDL_EVENT_WINDOW_MOUSE_LEAVE:
                me.type = MouseEventType::LEAVE;
                me.window = find_win(event.window.windowID);
                break;
            default:
                break;
        }
        // Per-window mouse handlers
        if (me.window) {
            auto wit = mouse_window_handlers_.find(me.window);
            if (wit != mouse_window_handlers_.end()) {
                for (const auto& handler : wit->second) {
                    handler(me);
                }
            }
        }

        // Skip keyboard events captured by ImGui
        bool is_key = event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP ||
                      event.type == SDL_EVENT_TEXT_INPUT || event.type == SDL_EVENT_TEXT_EDITING;
        if (is_key && ImGui::GetIO().WantCaptureKeyboard) {
            continue;
        }

        // Route to app event list
        switch (event.type) {
            case SDL_EVENT_WINDOW_CLOSE_REQUESTED: {
                auto* src = find_win(event.window.windowID);
                if (src && src == primary_window_) {
                    src->Hide();
                    continue;
                }
                break;
            }
            case SDL_EVENT_QUIT:
                Quit();
                break;
            case SDL_EVENT_DROP_FILE: {
                auto* target = find_win(event.drop.windowID);
                if (target && event.drop.data) {
                    const std::string path(event.drop.data);
                    auto it = drop_file_handlers_.find(target);
                    if (it != drop_file_handlers_.end()) {
                        for (const auto& handler : it->second) {
                            handler(target, path);
                        }
                    }
                }
                continue;
            }
            case SDL_EVENT_WINDOW_RESIZED: {
                auto* src = find_win(event.window.windowID);
                if (src) {
                    src->NotifyResized(event.window.data1, event.window.data2);
                }
                break;
            }
            default: {
                EventType et = EventConvert(event);
                if (et != EventType::NONE) {
                    event_list.push_back(et);
                }
                break;
            }
        }
    }

    for (const auto& handler : event_handler_list_) {
        handler(event_list);
    }
}

void MediaCore::Update() {
    // 文件对话框回调可能来自其他线程；在 UI 线程统一派发。
    std::vector<PendingDialogResult> dialog_results;
    {
        std::lock_guard<std::mutex> lock(dialog_mutex_);
        dialog_results.swap(pending_dialog_results_);
    }
    for (auto& result : dialog_results) {
        if (result.callback) result.callback(std::move(result.files));
    }

    for (const auto& handler : update_handlers_list_) {
        handler();
    }
}




// ============================================================================
// MediaUtil 实现
// ============================================================================

bool MediaUtil::RectHasIntersection(int x1, int y1, int w1, int h1, int x2, int y2, int w2, int h2) {
    SDL_Rect a = {x1, y1, w1, h1};
    SDL_Rect b = {x2, y2, w2, h2};
    return SDL_HasRectIntersection(&a, &b);
}

bool MediaUtil::DrawTextRect(const std::string& text, float x, float y, float w, float h,
                             const Color& color, const char* font_path) {
    int font_size = static_cast<int>(h);
    Font font(font_path, font_size);
    return font.RenderText(text, x, y, color.r / 255.0f, color.g / 255.0f,
                           color.b / 255.0f, color.a / 255.0f);
}



// ============================================================================
// MediaCore ImGui / multi-window
// ============================================================================

void MediaCore::GetPrimaryDisplaySize(int* w, int* h) {
    SDL_DisplayID id = SDL_GetPrimaryDisplay();
    if (id == 0) { if (w) *w = 1920; if (h) *h = 1080; return; }
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(id);
    if (!mode) { if (w) *w = 1920; if (h) *h = 1080; return; }
    if (w) *w = mode->w;
    if (h) *h = mode->h;
}

void MediaCore::GetUsableDisplaySize(int* w, int* h) {
    SDL_Rect bounds{0, 0, 1920, 1080};
    SDL_DisplayID id = SDL_GetPrimaryDisplay();
    if (id == 0 || !SDL_GetDisplayUsableBounds(id, &bounds) ||
        bounds.w <= 0 || bounds.h <= 0) {
        bounds = {0, 0, 1920, 1080};
    }
    if (w) *w = bounds.w;
    if (h) *h = bounds.h;
}

void MediaCore::Shutdown() {
    all_windows_.clear();
    primary_window_ = nullptr;
    shared_font_.data.clear();
}

Window* MediaCore::CreateMediaWindow(const char* title, int w, int h,
                                 const WindowConfig& cfg) {
    ImGuiContext* saved_ctx = ImGui::GetCurrentContext();
    auto win = std::make_unique<Window>(title, w, h, cfg);
    if (!win->GetSDLWindow()) {
        ImGui::SetCurrentContext(saved_ctx);
        return nullptr;
    }
    ImGui::SetCurrentContext(saved_ctx);

    auto* ptr = win.get();
    bool is_first = all_windows_.empty();
    all_windows_.push_back(std::move(win));

    if (is_first) {
        primary_window_ = ptr;
        // Wire up SDL handles for drawer/texture/TTF
        SdlResource::Instance().SetPrimarySDLHandles(
            ptr->GetSDLWindow(), ptr->GetSDLRenderer());
    }

    return ptr;
}

void MediaCore::DestroyMediaWindow(Window* window) {
    if (!window || window == primary_window_) return;
    window_handlers_.erase(window);
    mouse_window_handlers_.erase(window);
    for (auto it = all_windows_.begin(); it != all_windows_.end(); ++it) {
        if (it->get() == window) {
            all_windows_.erase(it);
            break;
        }
    }
}

void MediaCore::ApplyNativeThemeToAllWindows() {
    for (auto& win : Instance().all_windows_) {
        win->ApplyNativeTheme();
    }
}

void MediaCore::ApplyColorOverrides(
    const std::unordered_map<std::string, std::vector<float>>& color_overrides)
{
    ImGuiContext* saved = ImGui::GetCurrentContext();
    for (auto& win : Instance().all_windows_) {
        auto* ctx = win->GetImGuiContext();
        if (!ctx) continue;
        ImGui::SetCurrentContext(ctx);

        // 保存该窗口当前的字体/样式缩放（sprite 等窗口字号较小），重建样式后恢复
        float font_scale = ImGui::GetStyle().FontScaleMain;
        if (!(font_scale > 0.0f)) font_scale = 1.0f;

        SetupStyle(win->HasTransparentBg());
        auto& style = ImGui::GetStyle();

        static const std::unordered_map<std::string, ImGuiCol> kImGuiColMap = {
            {"WindowBg", ImGuiCol_WindowBg},
            {"PopupBg", ImGuiCol_PopupBg},
            {"Text", ImGuiCol_Text},
            {"Border", ImGuiCol_Border},
            {"FrameBg", ImGuiCol_FrameBg},
            {"FrameBgHovered", ImGuiCol_FrameBgHovered},
            {"FrameBgActive", ImGuiCol_FrameBgActive},
            {"TitleBg", ImGuiCol_TitleBg},
            {"TitleBgActive", ImGuiCol_TitleBgActive},
            {"Button", ImGuiCol_Button},
            {"ButtonHovered", ImGuiCol_ButtonHovered},
            {"ButtonActive", ImGuiCol_ButtonActive},
            {"TextSelectedBg", ImGuiCol_TextSelectedBg},
            {"ScrollbarBg", ImGuiCol_ScrollbarBg},
            {"ScrollbarGrab", ImGuiCol_ScrollbarGrab},
            {"ScrollbarGrabHovered", ImGuiCol_ScrollbarGrabHovered},
            {"ScrollbarGrabActive", ImGuiCol_ScrollbarGrabActive},
        };

        for (const auto& [name, rgba] : color_overrides) {
            auto it = kImGuiColMap.find(name);
            if (it != kImGuiColMap.end() && rgba.size() >= 4) {
                style.Colors[it->second] = ImVec4(rgba[0], rgba[1], rgba[2], rgba[3]);
                if (win->HasTransparentBg()) {
                    if (it->second == ImGuiCol_WindowBg || it->second == ImGuiCol_PopupBg) {
                        style.Colors[it->second].w = 0.0f;
                    }
                }
            }
        }

        // 恢复尺寸缩放与字体缩放（避免主题切换后字号/间距发生变化）
        style.ScaleAllSizes(font_scale);
        style.FontScaleMain = font_scale;
    }
    ImGui::SetCurrentContext(saved);
}

void MediaCore::SetupStyle(bool transparent_bg) {
    auto& style = ImGui::GetStyle();
    // 每次从默认样式重建，保证主题切换后无残留
    style = ImGuiStyle();

    auto rgba = [](int r, int g, int b, int a = 255) {
        return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f);
    };
    auto& c = style.Colors;

    if (Theme::IsClassic()) {
        // ── 经典主题：原版暖白 + 橙色强调 ──
        ImGui::StyleColorsLight();
        style.WindowRounding = 0.0f;
        style.FrameRounding = 4.0f;
        c[ImGuiCol_Text] = rgba(0, 0, 0);
        c[ImGuiCol_Border] = rgba(128, 128, 128, 128);
        if (transparent_bg) {
            c[ImGuiCol_WindowBg] = rgba(0, 0, 0, 0);
            c[ImGuiCol_PopupBg] = rgba(0, 0, 0, 0);
            c[ImGuiCol_FrameBg] = rgba(230, 230, 230, 230);
            c[ImGuiCol_FrameBgHovered] = rgba(217, 217, 217, 230);
            c[ImGuiCol_FrameBgActive] = rgba(204, 204, 204, 230);
            c[ImGuiCol_TextSelectedBg] = rgba(77, 128, 204, 128);
            c[ImGuiCol_Button] = rgba(245, 235, 217, 217);
            c[ImGuiCol_ButtonHovered] = rgba(255, 199, 128, 242);
            c[ImGuiCol_ButtonActive] = rgba(235, 173, 102, 255);
        } else {
            c[ImGuiCol_WindowBg] = rgba(245, 245, 245);
            c[ImGuiCol_PopupBg] = rgba(245, 245, 245);
            c[ImGuiCol_FrameBg] = rgba(255, 255, 255);
            c[ImGuiCol_FrameBgHovered] = rgba(242, 242, 242);
            c[ImGuiCol_FrameBgActive] = rgba(230, 230, 230);
            c[ImGuiCol_TextSelectedBg] = rgba(77, 128, 204, 128);
            c[ImGuiCol_Button] = rgba(245, 235, 217);
            c[ImGuiCol_ButtonHovered] = rgba(255, 199, 128);
            c[ImGuiCol_ButtonActive] = rgba(235, 173, 102);
        }
        return;
    }

    // ── 现代主题：浅色玻璃 + 科技艺术光 ──
    ImGui::StyleColorsLight();
    style.WindowRounding = 0.0f;
    style.ChildRounding = 10.0f;
    style.FrameRounding = 8.0f;
    style.PopupRounding = 10.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding = 8.0f;
    style.TabRounding = 8.0f;
    style.WindowBorderSize = 0.0f;
    style.ChildBorderSize = 1.0f;
    style.FrameBorderSize = 0.0f;
    style.FramePadding = ImVec2(10.0f, 6.0f);
    style.ItemSpacing = ImVec2(10.0f, 8.0f);
    style.ScrollbarSize = 8.0f;

    c[ImGuiCol_Text] = rgba(30, 41, 59);
    c[ImGuiCol_TextDisabled] = rgba(148, 163, 184);
    c[ImGuiCol_WindowBg] = rgba(250, 251, 254);
    c[ImGuiCol_ChildBg] = rgba(250, 251, 254, 0);  // 子区透明，面板由组件自绘
    c[ImGuiCol_PopupBg] = rgba(255, 255, 255, 250);
    c[ImGuiCol_Border] = rgba(222, 230, 243);
    c[ImGuiCol_BorderShadow] = rgba(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = rgba(242, 246, 252);
    c[ImGuiCol_FrameBgHovered] = rgba(236, 242, 251);
    c[ImGuiCol_FrameBgActive] = rgba(228, 236, 249);
    c[ImGuiCol_TitleBg] = rgba(250, 251, 254);
    c[ImGuiCol_TitleBgActive] = rgba(255, 255, 255);
    c[ImGuiCol_ScrollbarBg] = rgba(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = rgba(203, 213, 225);
    c[ImGuiCol_ScrollbarGrabHovered] = rgba(176, 189, 210);
    c[ImGuiCol_ScrollbarGrabActive] = rgba(59, 123, 255);
    c[ImGuiCol_CheckMark] = rgba(59, 123, 255);
    c[ImGuiCol_SliderGrab] = rgba(59, 123, 255);
    c[ImGuiCol_SliderGrabActive] = rgba(43, 99, 224);
    c[ImGuiCol_Button] = rgba(229, 239, 255);
    c[ImGuiCol_ButtonHovered] = rgba(214, 230, 255);
    c[ImGuiCol_ButtonActive] = rgba(199, 221, 255);
    c[ImGuiCol_Header] = rgba(229, 239, 255);
    c[ImGuiCol_HeaderHovered] = rgba(214, 230, 255);
    c[ImGuiCol_HeaderActive] = rgba(199, 221, 255);
    c[ImGuiCol_Separator] = rgba(222, 230, 243);
    c[ImGuiCol_SeparatorHovered] = rgba(92, 152, 255);
    c[ImGuiCol_SeparatorActive] = rgba(59, 123, 255);
    c[ImGuiCol_ResizeGrip] = rgba(203, 213, 225, 120);
    c[ImGuiCol_ResizeGripHovered] = rgba(92, 152, 255, 160);
    c[ImGuiCol_ResizeGripActive] = rgba(59, 123, 255, 200);
    c[ImGuiCol_TextSelectedBg] = rgba(59, 123, 255, 60);

    if (transparent_bg) {
        c[ImGuiCol_WindowBg] = rgba(0, 0, 0, 0);
        c[ImGuiCol_PopupBg] = rgba(0, 0, 0, 0);
        c[ImGuiCol_FrameBg] = rgba(255, 255, 255, 238);
        c[ImGuiCol_FrameBgHovered] = rgba(248, 250, 255, 245);
        c[ImGuiCol_FrameBgActive] = rgba(240, 245, 255, 250);
    }
}

void Theme::Set(UiTheme theme) {
    current = theme;
    using namespace Colors;  // 调色板变量都在 Colors 命名空间下

    if (theme == UiTheme::Classic) {
        // ── 原版暖色值（历史配色） ──
        Ink = Color{0, 0, 0, 255};
        InkSoft = Color{100, 100, 100, 255};
        InkFaint = Color{140, 140, 140, 255};
        InkMuted = Color{160, 160, 160, 255};
        Accent = Color{255, 165, 0, 255};
        AccentHover = Color{255, 185, 40, 255};
        AccentActive = Color{230, 150, 0, 255};
        AccentDeep = Color{180, 100, 40, 255};
        AccentSoft = Color{255, 240, 220, 255};
        AccentMuted = Color{255, 225, 195, 255};
        AccentFaint = Color{255, 248, 238, 255};
        Paper = Color{250, 248, 245, 255};
        PaperMuted = Color{255, 225, 195, 255};
        PaperHover = Color{255, 235, 210, 255};
        PaperActive = Color{250, 225, 200, 255};
        PaperBorder = Color{200, 195, 190, 255};
        UserBubble = Color{235, 245, 255, 200};
        AssistantBubble = Color{235, 245, 235, 200};
        ThinkingBubble = Color{50, 50, 50, 160};
        SuccessInk = Color{50, 150, 50, 255};
        InfoInk = Color{0, 128, 128, 255};
        DangerInk = Color{200, 50, 50, 255};
        WarningInk = Color{200, 120, 50, 255};
        GlassPanel = Color{250, 248, 245, 178};
        GlassBorder = Color{0, 0, 0, 0};
        SurfaceCard = Color{255, 255, 255, 255};
        SurfaceField = Color{255, 255, 255, 255};
        CaptionBg = Color{248, 245, 240, 255};
        CaptionText = Color{40, 32, 20, 255};

        Cream = Color{250, 248, 245, 240};
        Cream70 = Color{250, 248, 245, 178};
        CreamTranslucent = Color{250, 248, 245, 128};
        CreamOpaque90 = Color{250, 248, 245, 229};
        CreamLight = Color{240, 238, 235, 255};
        CreamBorder = Color{200, 195, 190, 255};
        CreamDark = Color{180, 175, 170, 230};
        Beige = Color{245, 245, 240, 255};
        Tan = Color{210, 180, 140, 255};
        TanDark = Color{160, 120, 80, 255};
        Taupe = Color{180, 170, 160, 255};
        TaupeDark = Color{150, 140, 130, 255};
        Peach = Color{255, 220, 180, 255};

        Orange = Color{255, 165, 0, 255};
        OrangeLight = Color{255, 225, 195, 255};
        OrangeLightest = Color{255, 240, 220, 255};
        OrangePale = Color{255, 248, 238, 255};
        OrangeWarm = Color{200, 120, 50, 255};
        OrangeDeep = Color{180, 100, 40, 255};

        BlueMid = Color{100, 140, 255, 230};
        BlueSoft = Color{80, 120, 200, 255};
        BlueSlate = Color{50, 80, 150, 180};
        BlueLight = Color{180, 220, 255, 255};
        BlueLightSoft = Color{210, 240, 255, 210};
        BlueMedium = Color{60, 100, 180, 255};
        MilkyWhite = Color{253, 251, 245, 255};
        BluePale = Color{235, 245, 255, 200};
        GreenPale = Color{235, 245, 235, 200};
        Gray20a = Color{50, 50, 50, 160};
    } else {
        // ── 现代：浅色玻璃 + 科技艺术光（不暗夜） ──
        Ink = Color{30, 41, 59, 255};
        InkSoft = Color{82, 96, 120, 255};
        InkFaint = Color{112, 127, 152, 255};
        InkMuted = Color{148, 163, 184, 255};
        Accent = Color{59, 123, 255, 255};
        AccentHover = Color{92, 152, 255, 255};
        AccentActive = Color{43, 99, 224, 255};
        AccentDeep = Color{37, 84, 196, 255};
        AccentSoft = Color{229, 239, 255, 255};
        AccentMuted = Color{199, 221, 255, 255};
        AccentFaint = Color{243, 247, 255, 255};
        Paper = Color{250, 251, 254, 255};
        PaperMuted = Color{242, 246, 252, 255};
        PaperHover = Color{236, 242, 251, 255};
        PaperActive = Color{228, 236, 249, 255};
        PaperBorder = Color{222, 230, 243, 255};
        UserBubble = Color{219, 232, 255, 235};
        AssistantBubble = Color{246, 249, 255, 235};
        ThinkingBubble = Color{237, 242, 250, 255};
        SuccessInk = Color{21, 128, 61, 255};
        InfoInk = Color{37, 99, 235, 255};
        DangerInk = Color{190, 45, 45, 255};
        WarningInk = Color{180, 83, 9, 255};
        GlassPanel = Color{250, 252, 255, 238};
        GlassBorder = Color{214, 226, 244, 190};
        SurfaceCard = Color{255, 255, 255, 245};
        SurfaceField = Color{255, 255, 255, 255};
        CaptionBg = Color{244, 247, 253, 255};
        CaptionText = Color{30, 41, 59, 255};

        Cream = Color{250, 251, 254, 240};
        Cream70 = Color{250, 251, 254, 178};
        CreamTranslucent = Color{250, 251, 254, 128};
        CreamOpaque90 = Color{250, 251, 254, 232};
        CreamLight = Color{243, 246, 251, 255};
        CreamBorder = Color{214, 226, 244, 255};
        CreamDark = Color{203, 213, 225, 230};
        Beige = Color{246, 248, 252, 255};
        Tan = Color{196, 214, 244, 255};
        TanDark = Color{120, 150, 200, 255};
        Taupe = Color{165, 178, 198, 255};
        TaupeDark = Color{125, 140, 165, 255};
        Peach = Color{232, 240, 255, 255};

        Orange = Color{59, 123, 255, 255};
        OrangeLight = Color{242, 246, 252, 255};
        OrangeLightest = Color{229, 239, 255, 255};
        OrangePale = Color{243, 247, 255, 255};
        OrangeWarm = Color{92, 152, 255, 255};
        OrangeDeep = Color{37, 84, 196, 255};

        BlueMid = Color{76, 130, 247, 230};
        BlueSoft = Color{92, 152, 255, 255};
        BlueSlate = Color{59, 123, 255, 90};
        BlueLight = Color{214, 230, 255, 255};
        BlueLightSoft = Color{235, 243, 255, 210};
        BlueMedium = Color{61, 111, 232, 255};
        MilkyWhite = Color{250, 251, 253, 242};
        BluePale = Color{229, 239, 255, 235};
        GreenPale = Color{246, 249, 255, 235};
        Gray20a = Color{237, 242, 250, 255};
    }

    // 重建所有窗口的 ImGui 样式（调色板已更新；各窗口字号在 ApplyColorOverrides 内保留）
    MediaCore::ApplyColorOverrides({});
    MediaCore::ApplyNativeThemeToAllWindows();
}

void MediaCore::SetGlobalFontScale(float scale) {
    scale = std::clamp(scale, kFontScaleMin, kFontScaleMax);
    Instance().global_font_scale_ = scale;
    ImGuiContext* saved = ImGui::GetCurrentContext();
    for (auto& win : Instance().all_windows_) {
        ImGui::SetCurrentContext(win->GetImGuiContext());
        ImGui::GetStyle() = ImGuiStyle();
        SetupStyle(win->HasTransparentBg());
        ImGui::GetStyle().ScaleAllSizes(scale);
        ImGui::GetStyle().FontScaleMain = scale;
    }
    ImGui::SetCurrentContext(saved);
}

float MediaCore::GetGlobalFontScale() {
    return Instance().global_font_scale_;
}

void MediaCore::SetWindowFontScale(Window* window, float scale) {
    if (!window) return;
    scale = std::clamp(scale, kFontScaleMin, kFontScaleMax);
    ImGuiContext* saved = ImGui::GetCurrentContext();
    ImGui::SetCurrentContext(window->GetImGuiContext());
    ImGui::GetStyle().FontScaleMain = scale;
    ImGui::SetCurrentContext(saved);
}

} // namespace media_engine
