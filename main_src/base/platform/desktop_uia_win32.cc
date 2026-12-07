// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
//
// Windows UI Automation 实现（raw COM，无 C++/WinRT）：
// - 每线程 CoInitializeEx(MTA) + IUIAutomation（优先 CUIAutomation8）
// - 精确条件查询 + ControlViewWalker 有界递归（深度/节点/截止时间）
// - 元素 rect 统一转换为采集坐标空间（虚拟桌面左上 = 0,0）
//
// 元素只以 DesktopElementInfo 快照返回；COM 指针全部在调用内释放，
// 不跨工具调用持有。

#include "platform/desktop_uia.h"

#include <windows.h>
#include <objbase.h>
#include <initguid.h>
#include <uiautomationclient.h>

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <string>
#include <thread>
#include <vector>

#include "common/log_wrapper.h"

namespace prosophor {

namespace {

// ── COM 指针 RAII ──────────────────────────────────────────────────────────

template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }

    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;

    ComPtr(ComPtr&& other) noexcept : ptr_(other.ptr_) { other.ptr_ = nullptr; }
    ComPtr& operator=(ComPtr&& other) noexcept {
        if (this != &other) {
            Reset();
            ptr_ = other.ptr_;
            other.ptr_ = nullptr;
        }
        return *this;
    }

    T* get() const { return ptr_; }
    T* operator->() const { return ptr_; }
    explicit operator bool() const { return ptr_ != nullptr; }

    T** out() {
        Reset();
        return &ptr_;
    }

    void Reset() {
        if (ptr_) {
            ptr_->Release();
            ptr_ = nullptr;
        }
    }

private:
    T* ptr_ = nullptr;
};

// ── 线程状态 ───────────────────────────────────────────────────────────────

struct UiaThreadState {
    bool com_owned = false;
    IUIAutomation* automation = nullptr;
};

thread_local UiaThreadState g_uia;

bool EnsureAutomation() {
    if (g_uia.automation) return true;

    const HRESULT com_hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (SUCCEEDED(com_hr)) {
        g_uia.com_owned = true;
    } else if (com_hr != RPC_E_CHANGED_MODE) {
        LOG_DEBUG("desktop uia: CoInitializeEx failed hr=0x{:08X}",
                  static_cast<unsigned long>(com_hr));
        return false;
    }
    // RPC_E_CHANGED_MODE: 线程已是 STA（SDL 主线程可能如此）；UIA 会自行编组。

    IUIAutomation* automation = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_CUIAutomation8, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IUIAutomation,
                                  reinterpret_cast<void**>(&automation));
    if (FAILED(hr) || !automation) {
        hr = CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER,
                              IID_IUIAutomation,
                              reinterpret_cast<void**>(&automation));
    }
    if (FAILED(hr) || !automation) {
        LOG_DEBUG("desktop uia: CoCreateInstance failed hr=0x{:08X}",
                  static_cast<unsigned long>(hr));
        if (g_uia.com_owned) {
            CoUninitialize();
            g_uia.com_owned = false;
        }
        return false;
    }

    IUIAutomation2* automation2 = nullptr;
    if (SUCCEEDED(automation->QueryInterface(
            IID_IUIAutomation2, reinterpret_cast<void**>(&automation2))) &&
        automation2) {
        automation2->put_ConnectionTimeout(2000);
        automation2->put_TransactionTimeout(5000);
        automation2->Release();
    }

    g_uia.automation = automation;
    return true;
}

IUIAutomation* Automation() {
    return EnsureAutomation() ? g_uia.automation : nullptr;
}

// ── 字符串 ─────────────────────────────────────────────────────────────────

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

std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (size <= 0) return {};
    std::wstring result(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, result.data(), size);
    if (!result.empty() && result.back() == L'\0') result.pop_back();
    return result;
}

std::string BstrToUtf8(BSTR value) {
    if (!value) return {};
    const std::wstring wide(value, SysStringLen(value));
    return WideToUtf8(wide);
}

std::string ToLowerAscii(std::string text) {
    for (auto& ch : text) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return text;
}

bool ContainsInsensitive(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    return ToLowerAscii(haystack).find(ToLowerAscii(needle)) != std::string::npos;
}

bool StartsWithInsensitive(const std::string& text, const std::string& prefix) {
    if (prefix.empty()) return true;
    const std::string lower_text = ToLowerAscii(text);
    const std::string lower_prefix = ToLowerAscii(prefix);
    return lower_text.rfind(lower_prefix, 0) == 0;
}

bool EqualsInsensitive(const std::string& a, const std::string& b) {
    return ToLowerAscii(a) == ToLowerAscii(b);
}

// ── 控制类型 ───────────────────────────────────────────────────────────────

std::string ControlTypeName(CONTROLTYPEID type) {
    switch (type) {
        case UIA_ButtonControlTypeId: return "Button";
        case UIA_CalendarControlTypeId: return "Calendar";
        case UIA_CheckBoxControlTypeId: return "CheckBox";
        case UIA_ComboBoxControlTypeId: return "ComboBox";
        case UIA_EditControlTypeId: return "Edit";
        case UIA_HyperlinkControlTypeId: return "Hyperlink";
        case UIA_ImageControlTypeId: return "Image";
        case UIA_ListItemControlTypeId: return "ListItem";
        case UIA_ListControlTypeId: return "List";
        case UIA_MenuControlTypeId: return "Menu";
        case UIA_MenuBarControlTypeId: return "MenuBar";
        case UIA_MenuItemControlTypeId: return "MenuItem";
        case UIA_ProgressBarControlTypeId: return "ProgressBar";
        case UIA_RadioButtonControlTypeId: return "RadioButton";
        case UIA_ScrollBarControlTypeId: return "ScrollBar";
        case UIA_SliderControlTypeId: return "Slider";
        case UIA_SpinnerControlTypeId: return "Spinner";
        case UIA_StatusBarControlTypeId: return "StatusBar";
        case UIA_TabControlTypeId: return "Tab";
        case UIA_TabItemControlTypeId: return "TabItem";
        case UIA_TextControlTypeId: return "Text";
        case UIA_ToolBarControlTypeId: return "ToolBar";
        case UIA_ToolTipControlTypeId: return "ToolTip";
        case UIA_TreeControlTypeId: return "Tree";
        case UIA_TreeItemControlTypeId: return "TreeItem";
        case UIA_CustomControlTypeId: return "Custom";
        case UIA_GroupControlTypeId: return "Group";
        case UIA_ThumbControlTypeId: return "Thumb";
        case UIA_DataGridControlTypeId: return "DataGrid";
        case UIA_DataItemControlTypeId: return "DataItem";
        case UIA_DocumentControlTypeId: return "Document";
        case UIA_SplitButtonControlTypeId: return "SplitButton";
        case UIA_WindowControlTypeId: return "Window";
        case UIA_PaneControlTypeId: return "Pane";
        case UIA_HeaderControlTypeId: return "Header";
        case UIA_HeaderItemControlTypeId: return "HeaderItem";
        case UIA_TableControlTypeId: return "Table";
        case UIA_TitleBarControlTypeId: return "TitleBar";
        case UIA_SeparatorControlTypeId: return "Separator";
        default: return "Control(" + std::to_string(type) + ")";
    }
}

// ── 元素读取 ───────────────────────────────────────────────────────────────

DesktopRect UiaRectToCapture(const RECT& rect) {
    DesktopRect out;
    out.left = rect.left - GetSystemMetrics(SM_XVIRTUALSCREEN);
    out.top = rect.top - GetSystemMetrics(SM_YVIRTUALSCREEN);
    out.width = rect.right - rect.left;
    out.height = rect.bottom - rect.top;
    return out;
}

DesktopElementInfo ReadElementInfo(IUIAutomationElement* element) {
    DesktopElementInfo info;
    if (!element) return info;

    BSTR value = nullptr;
    if (SUCCEEDED(element->get_CurrentName(&value))) {
        info.name = BstrToUtf8(value);
        SysFreeString(value);
    }
    value = nullptr;
    if (SUCCEEDED(element->get_CurrentAutomationId(&value))) {
        info.automation_id = BstrToUtf8(value);
        SysFreeString(value);
    }
    value = nullptr;
    if (SUCCEEDED(element->get_CurrentClassName(&value))) {
        info.class_name = BstrToUtf8(value);
        SysFreeString(value);
    }

    CONTROLTYPEID control_type = 0;
    if (SUCCEEDED(element->get_CurrentControlType(&control_type))) {
        info.control_type = ControlTypeName(control_type);
    }

    RECT rect{};
    if (SUCCEEDED(element->get_CurrentBoundingRectangle(&rect))) {
        info.rect = UiaRectToCapture(rect);
    }

    BOOL flag = FALSE;
    if (SUCCEEDED(element->get_CurrentIsEnabled(&flag))) info.enabled = flag != FALSE;
    flag = TRUE;
    if (SUCCEEDED(element->get_CurrentIsOffscreen(&flag))) info.visible = flag == FALSE;
    flag = FALSE;
    if (SUCCEEDED(element->get_CurrentHasKeyboardFocus(&flag))) {
        info.focused = flag != FALSE;
    }

    int process_id = 0;
    if (SUCCEEDED(element->get_CurrentProcessId(&process_id))) {
        info.process_id = process_id;
    }

    UIA_HWND native_handle = nullptr;
    if (SUCCEEDED(element->get_CurrentNativeWindowHandle(&native_handle))) {
        info.handle = reinterpret_cast<intptr_t>(native_handle);
    }

    IUIAutomationValuePattern* value_pattern = nullptr;
    if (SUCCEEDED(element->QueryInterface(
            IID_IUIAutomationValuePattern,
            reinterpret_cast<void**>(&value_pattern))) &&
        value_pattern) {
        BSTR current = nullptr;
        if (SUCCEEDED(value_pattern->get_CurrentValue(&current))) {
            info.value = BstrToUtf8(current);
            SysFreeString(current);
        }
        value_pattern->Release();
    }
    return info;
}

// ── 条件与匹配 ─────────────────────────────────────────────────────────────

ComPtr<IUIAutomationCondition> BuildExactCondition(const DesktopElementQuery& query) {
    IUIAutomation* automation = Automation();
    if (!automation) return {};

    ComPtr<IUIAutomationCondition> combined;
    auto add_property = [&](PROPERTYID property_id, const std::string& value) {
        if (value.empty()) return;
        VARIANT variant;
        VariantInit(&variant);
        variant.vt = VT_BSTR;
        const std::wstring wide = Utf8ToWide(value);
        variant.bstrVal = SysAllocString(wide.c_str());
        ComPtr<IUIAutomationCondition> condition;
        const HRESULT hr = automation->CreatePropertyCondition(
            property_id, variant, condition.out());
        VariantClear(&variant);
        if (FAILED(hr) || !condition) return;

        if (!combined) {
            combined = std::move(condition);
            return;
        }
        ComPtr<IUIAutomationCondition> merged;
        if (SUCCEEDED(automation->CreateAndCondition(combined.get(), condition.get(),
                                                     merged.out())) &&
            merged) {
            combined = std::move(merged);
        }
    };

    add_property(UIA_NamePropertyId, query.name_exact);
    add_property(UIA_AutomationIdPropertyId, query.automation_id);
    add_property(UIA_ClassNamePropertyId, query.class_name);
    return combined;
}

bool MatchesElement(const DesktopElementInfo& info,
                    const DesktopElementQuery& query) {
    if (query.exclude_process_id != 0 &&
        info.process_id == query.exclude_process_id) {
        return false;
    }
    if (query.visible_only && !info.visible) return false;
    if (query.enabled_only && !info.enabled) return false;
    if (!query.name_exact.empty() && info.name != query.name_exact) return false;
    if (!query.name_contains.empty() &&
        !ContainsInsensitive(info.name, query.name_contains)) {
        return false;
    }
    if (!query.automation_id.empty() &&
        info.automation_id != query.automation_id) {
        return false;
    }
    if (!query.class_name.empty() && info.class_name != query.class_name) {
        return false;
    }
    if (!query.control_type.empty() &&
        !EqualsInsensitive(info.control_type, query.control_type)) {
        return false;
    }
    return true;
}

int ScoreElement(const DesktopElementInfo& info, const DesktopElementQuery& query) {
    int score = 0;
    if (!query.name_contains.empty()) {
        if (info.name == query.name_contains) {
            score += 100;
        } else if (StartsWithInsensitive(info.name, query.name_contains)) {
            score += 80;
        } else {
            score += 60;
        }
    } else {
        score += 60;
    }

    static const std::vector<std::string> kClickableTypes = {
        "Button", "MenuItem", "Hyperlink", "ListItem", "TabItem", "CheckBox",
        "RadioButton", "Edit", "ComboBox", "TreeItem", "SplitButton"};
    for (const auto& type : kClickableTypes) {
        if (EqualsInsensitive(info.control_type, type)) {
            score += 20;
            break;
        }
    }
    if (info.focused) score += 5;
    if (info.enabled) score += 2;
    if (info.visible) score += 1;
    return score;
}

// ── 树遍历 ─────────────────────────────────────────────────────────────────

struct WalkState {
    IUIAutomationTreeWalker* walker = nullptr;
    const DesktopElementQuery* query = nullptr;
    bool find_all = false;
    int visited = 0;
    int max_nodes = 2000;
    int max_depth = 12;
    std::chrono::steady_clock::time_point deadline;
    bool timed_out = false;
    DesktopElementInfo best;
    int best_score = -1;
    std::vector<DesktopElementInfo> results;
};

bool WalkElement(IUIAutomationElement* element, int depth, WalkState& state) {
    if (!element) return false;
    if (state.visited >= state.max_nodes ||
        std::chrono::steady_clock::now() >= state.deadline) {
        state.timed_out = true;
        return true;
    }

    ++state.visited;
    const DesktopElementInfo info = ReadElementInfo(element);
    if (MatchesElement(info, *state.query)) {
        if (state.find_all) {
            state.results.push_back(info);
            if (static_cast<int>(state.results.size()) >=
                state.query->max_results) {
                return true;
            }
        } else {
            const int score = ScoreElement(info, *state.query);
            if (score > state.best_score) {
                state.best_score = score;
                state.best = info;
            }
        }
    }

    if (depth >= state.max_depth) return false;

    ComPtr<IUIAutomationElement> child;
    HRESULT hr = state.walker->GetFirstChildElement(element, child.out());
    while (SUCCEEDED(hr) && child) {
        if (WalkElement(child.get(), depth + 1, state)) return true;
        ComPtr<IUIAutomationElement> next;
        hr = state.walker->GetNextSiblingElement(child.get(), next.out());
        child = std::move(next);
    }
    return false;
}

bool AcquireRoot(const DesktopElementQuery& query,
                 ComPtr<IUIAutomationElement>& root) {
    IUIAutomation* automation = Automation();
    if (!automation) return false;
    if (query.root_handle != 0) {
        HWND hwnd = reinterpret_cast<HWND>(query.root_handle);
        if (!IsWindow(hwnd)) return false;
        return SUCCEEDED(
                   automation->ElementFromHandle(hwnd, root.out())) &&
               root;
    }
    return SUCCEEDED(automation->GetRootElement(root.out())) && root;
}

bool WalkQuery(const DesktopElementQuery& query, bool find_all,
               std::vector<DesktopElementInfo>* results, DesktopElementInfo* out,
               bool& timed_out) {
    IUIAutomation* automation = Automation();
    if (!automation) return false;
    ComPtr<IUIAutomationElement> root;
    if (!AcquireRoot(query, root)) return false;

    // 精确条件快路径（无自然语言模糊条件时）
    if (!find_all && out && query.name_contains.empty()) {
        ComPtr<IUIAutomationCondition> condition = BuildExactCondition(query);
        if (condition) {
            ComPtr<IUIAutomationElement> found;
            if (SUCCEEDED(root->FindFirst(TreeScope_Descendants, condition.get(),
                                          found.out())) &&
                found) {
                const DesktopElementInfo info = ReadElementInfo(found.get());
                if (MatchesElement(info, query)) {
                    *out = info;
                    return true;
                }
            }
        }
    }

    ComPtr<IUIAutomationTreeWalker> walker;
    if (FAILED(automation->get_ControlViewWalker(walker.out())) || !walker) {
        return false;
    }

    WalkState state;
    state.walker = walker.get();
    state.query = &query;
    state.find_all = find_all;
    state.max_nodes = std::max(1, query.max_nodes);
    state.max_depth = std::max(1, query.max_depth);
    state.deadline = std::chrono::steady_clock::now() +
                     std::chrono::milliseconds(query.timeout_ms > 0
                                                   ? query.timeout_ms
                                                   : 3000);
    WalkElement(root.get(), 0, state);
    timed_out = state.timed_out;

    if (find_all && results) {
        *results = std::move(state.results);
        return !results->empty();
    }
    if (out && state.best_score >= 0) {
        *out = state.best;
        return true;
    }
    return false;
}

// ── 元素树 ─────────────────────────────────────────────────────────────────

struct TreeState {
    int visited = 0;
    int max_nodes = 300;
    int max_depth = 2;
    bool include_invisible = false;
    bool truncated = false;
};

DesktopElementNode BuildTreeNode(IUIAutomationTreeWalker* walker,
                                 IUIAutomationElement* element, int depth,
                                 TreeState& state) {
    DesktopElementNode node;
    node.info = ReadElementInfo(element);
    ++state.visited;
    if (depth >= state.max_depth) {
        if (!state.truncated) {
            ComPtr<IUIAutomationElement> probe;
            if (SUCCEEDED(walker->GetFirstChildElement(element, probe.out())) &&
                probe) {
                state.truncated = true;
            }
        }
        return node;
    }

    ComPtr<IUIAutomationElement> child;
    HRESULT hr = walker->GetFirstChildElement(element, child.out());
    while (SUCCEEDED(hr) && child) {
        if (state.visited >= state.max_nodes) {
            state.truncated = true;
            break;
        }
        const bool visible = ReadElementInfo(child.get()).visible;
        if (state.include_invisible || visible) {
            node.children.push_back(
                BuildTreeNode(walker, child.get(), depth + 1, state));
        }
        ComPtr<IUIAutomationElement> next;
        hr = walker->GetNextSiblingElement(child.get(), next.out());
        child = std::move(next);
    }
    return node;
}

}  // namespace

// ── 公开接口 ───────────────────────────────────────────────────────────────

bool PlatformUia::IsSupported() {
    return true;
}

bool PlatformUia::Initialize() {
    return EnsureAutomation();
}

void PlatformUia::Shutdown() {
    if (g_uia.automation) {
        g_uia.automation->Release();
        g_uia.automation = nullptr;
    }
    if (g_uia.com_owned) {
        CoUninitialize();
        g_uia.com_owned = false;
    }
}

bool PlatformUia::FindFirst(const DesktopElementQuery& query,
                            DesktopElementInfo& out) {
    bool timed_out = false;
    return WalkQuery(query, false, nullptr, &out, timed_out);
}

bool PlatformUia::FindAll(const DesktopElementQuery& query,
                          std::vector<DesktopElementInfo>& out) {
    out.clear();
    bool timed_out = false;
    return WalkQuery(query, true, &out, nullptr, timed_out);
}

bool PlatformUia::WaitFor(const DesktopElementQuery& query, int timeout_ms,
                          int interval_ms, DesktopElementInfo& out) {
    const int effective_interval = interval_ms > 0 ? interval_ms : 300;
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(std::max(1, timeout_ms));
    while (true) {
        if (FindFirst(query, out)) return true;
        if (std::chrono::steady_clock::now() >= deadline) return false;
        std::this_thread::sleep_for(
            std::chrono::milliseconds(effective_interval));
    }
}

bool PlatformUia::GetElementTree(intptr_t root_handle, int max_depth,
                                 bool include_invisible, int max_nodes,
                                 DesktopElementNode& root_out, bool& truncated) {
    root_out = {};
    truncated = false;
    IUIAutomation* automation = Automation();
    if (!automation) return false;

    ComPtr<IUIAutomationElement> root;
    DesktopElementQuery query;
    query.root_handle = root_handle;
    if (!AcquireRoot(query, root)) return false;

    ComPtr<IUIAutomationTreeWalker> walker;
    if (FAILED(automation->get_ControlViewWalker(walker.out())) || !walker) {
        return false;
    }

    TreeState state;
    state.max_depth = std::clamp(max_depth, 1, 8);
    state.max_nodes = std::clamp(max_nodes, 20, 2000);
    state.include_invisible = include_invisible;
    root_out = BuildTreeNode(walker.get(), root.get(), 0, state);
    truncated = state.truncated;
    return true;
}

bool PlatformUia::ElementAtPoint(int x, int y, DesktopElementInfo& out) {
    IUIAutomation* automation = Automation();
    if (!automation) return false;

    POINT point{};
    point.x = x + GetSystemMetrics(SM_XVIRTUALSCREEN);
    point.y = y + GetSystemMetrics(SM_YVIRTUALSCREEN);
    ComPtr<IUIAutomationElement> element;
    if (FAILED(automation->ElementFromPoint(point, element.out())) || !element) {
        return false;
    }
    out = ReadElementInfo(element.get());
    return true;
}

}  // namespace prosophor
