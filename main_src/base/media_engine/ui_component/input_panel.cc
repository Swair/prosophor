// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "ui_component/input_panel.h"

#include <chrono>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <mutex>

#include "imgui_widget.h"
#include "media/media_core.h"
#include "time_wrapper.h"   // base/common（media_engine 的 include 根含 ../common）

namespace media_engine {

/// 文件对话框回调可能来自其他线程；先入队，RenderContent 在 UI 线程取走。
struct AttachmentInbox {
    std::mutex mutex;
    std::vector<std::string> paths;
};

namespace {

bool HasImageExtension(const std::string& path) {
    std::string ext = std::filesystem::path(path).extension().string();
    for (auto& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" ||
           ext == ".gif";
}

std::string ShortName(const std::string& path) {
    const std::filesystem::path p(path);
    const std::string name = p.filename().string();
    return name.empty() ? path : name;
}

}  // namespace

InputPanel::InputPanel(float x, float y, float width, float height)
    : Widget(x, y, width, height), inbox_(std::make_shared<AttachmentInbox>()) {
    bg_color_ = Colors::PaperMuted;
    input_text_ = std::make_unique<InputText>("##Input", "", 1024,
        [this](const std::string& /*text*/) {});
    input_text_->SetEnterReturnsTrue(true);

    attach_button_ = std::make_unique<Button>("+", [this]() { OpenAttachDialog(); });
    attach_button_->SetBgColor(Colors::AccentSoft);
    attach_button_->SetHoveredColor(Colors::BlueLight);
    attach_button_->SetActiveColor(Colors::AccentMuted);

    paste_button_ = std::make_unique<Button>("\xf0\x9f\x93\x8b", [this]() {  // 📋 粘贴剪贴板图片
        PasteClipboardImage();
    });
    paste_button_->SetBgColor(Colors::AccentSoft);
    paste_button_->SetHoveredColor(Colors::BlueLight);
    paste_button_->SetActiveColor(Colors::AccentMuted);

    send_button_ = std::make_unique<Button>(send_label_, [this]() { SubmitCurrentInput(); });
    send_button_->SetBgColor(Colors::Accent);
    send_button_->SetHoveredColor(Colors::AccentHover);
    send_button_->SetActiveColor(Colors::AccentActive);
    send_button_->SetTextColor(Colors::White);
    // 未调用 SetSendButtonColor 时，颜色由 ApplyThemeToControls 按主题刷新

    mic_button_ = std::make_unique<Button>("\xf0\x9f\x8e\xa4", [this]() {  // 🎤
        mic_on_ = !mic_on_;
        if (mic_on_) {
            mic_button_->SetLabel("\xf0\x9f\x94\xb4");  // 🔴
            mic_button_->SetBgColor(Colors::RedMid);
            mic_button_->SetHoveredColor(Colors::RedDark);
            mic_button_->SetActiveColor(Colors::DarkRed);
        } else {
            mic_button_->SetLabel("\xf0\x9f\x8e\xa4");  // 🎤
            mic_button_->SetBgColor(Colors::AccentSoft);
            mic_button_->SetHoveredColor(Colors::BlueLight);
            mic_button_->SetActiveColor(Colors::AccentMuted);
        }
        if (on_mic_toggle_) on_mic_toggle_(mic_on_);
    });
    mic_button_->SetBgColor(Colors::AccentSoft);
    mic_button_->SetHoveredColor(Colors::BlueLight);
    mic_button_->SetActiveColor(Colors::AccentMuted);
}

InputPanel::~InputPanel() = default;

void InputPanel::OpenAttachDialog() {
    auto inbox = inbox_;
    MediaCore::Instance().ShowOpenImageDialog(
        {"png", "jpg", "jpeg", "webp", "gif"},
        [inbox](std::vector<std::string> files) {
            std::lock_guard<std::mutex> lock(inbox->mutex);
            for (auto& file : files) inbox->paths.push_back(std::move(file));
        });
}

void InputPanel::DrainIncomingAttachments() {
    std::vector<std::string> incoming;
    {
        std::lock_guard<std::mutex> lock(inbox_->mutex);
        incoming.swap(inbox_->paths);
    }
    for (auto& path : incoming) AddAttachment(path);
}

void InputPanel::AddAttachment(const std::string& path) {
    if (path.empty() || !HasImageExtension(path)) return;
    if (attachments_.size() >= max_attachments_) return;
    attachments_.push_back(path);
}

void InputPanel::ClearAttachments() {
    attachments_.clear();
}

bool InputPanel::PasteClipboardImage() {
    if (attachments_.size() >= max_attachments_) return false;

    std::filesystem::path directory = upload_dir_.empty()
                                          ? std::filesystem::temp_directory_path()
                                          : std::filesystem::path(upload_dir_);
    std::error_code ec;
    std::filesystem::create_directories(directory, ec);

    const auto millis = prosophor::SystemClock::GetCurrentTimeMillis();
    const std::filesystem::path path =
        directory / ("clipboard_" + std::to_string(millis) + ".png");
    if (!MediaCore::Instance().ReadClipboardImageToPng(path.string())) {
        return false;
    }
    AddAttachment(path.string());
    return true;
}

void InputPanel::RenderAttachments() {
    if (attachments_.empty()) return;
    std::string text = "📎 " + std::to_string(attachments_.size()) + " 张: ";
    for (size_t i = 0; i < attachments_.size(); ++i) {
        if (i > 0) text += ", ";
        text += ShortName(attachments_[i]);
    }
    Text::Colored(Colors::Gray55, text.c_str());
}

void InputPanel::SubmitCurrentInput() {
    std::string msg(input_text_->GetText());
    if (msg.empty() && attachments_.empty()) return;

    std::vector<std::string> images = attachments_;
    input_text_->SetText("");
    attachments_.clear();
    if (on_submit_) on_submit_(msg, images);
}

void InputPanel::ApplyThemeToControls() {
    if (!bg_overridden_) bg_color_ = Colors::PaperMuted;
    if (!border_overridden_) border_color_ = Colors::PaperBorder;

    // 发送按钮：跟随主题强调色（未显式指定时）
    if (!send_color_overridden_) {
        Color accent = Colors::Accent;
        auto blend = [](uint8_t a, uint8_t b, float t) -> uint8_t {
            return static_cast<uint8_t>(a + (b - a) * t);
        };
        send_button_->SetBgColor(accent);
        send_button_->SetHoveredColor(
            {blend(accent.r, 255, 0.4f), blend(accent.g, 255, 0.4f),
             blend(accent.b, 255, 0.4f), accent.a});
        send_button_->SetActiveColor(
            {blend(accent.r, 0, 0.4f), blend(accent.g, 0, 0.4f),
             blend(accent.b, 0, 0.4f), accent.a});
        send_button_->SetTextColor(Colors::White);
    }

    // 辅助按钮：经典主题用原版灰，现代主题用品牌淡蓝
    bool classic = Theme::IsClassic();
    Color soft = classic ? Colors::Gray70a : Colors::AccentSoft;
    Color hover = classic ? Colors::Gray78a : Colors::BlueLight;
    Color active = classic ? Colors::Gray63 : Colors::AccentMuted;
    attach_button_->SetBgColor(soft);
    attach_button_->SetHoveredColor(hover);
    attach_button_->SetActiveColor(active);
    paste_button_->SetBgColor(soft);
    paste_button_->SetHoveredColor(hover);
    paste_button_->SetActiveColor(active);
    if (!mic_on_) {
        mic_button_->SetBgColor(soft);
        mic_button_->SetHoveredColor(hover);
        mic_button_->SetActiveColor(active);
    }
}

void InputPanel::RenderContent() {
    if (!visible_) return;

    ApplyThemeToControls();
    DrainIncomingAttachments();

    if (!attachments_.empty()) RenderAttachments();

    float radius = Theme::IsClassic() ? 0.0f : corner_radius_;
    if (!Theme::IsClassic()) {
        DrawList::SoftShadow(x_, y_ + 2.0f, width_, height_, radius,
                             Color{15, 23, 42, 50}, 8.0f, 4);
    }
    DrawList::Panel(x_, y_, width_, height_, radius, bg_color_, border_color_,
                    border_width_);
    if (!Theme::IsClassic() && radius > 0.0f) {
        DrawList::Line(x_ + radius, y_ + 1.0f, x_ + width_ - radius, y_ + 1.0f,
                       Color{255, 255, 255, 150}, 1.0f);
    }

    float cx = x_ + padding_;
    const float input_text_h = multiline_input_ ? multiline_input_h_ : 20.0f;
    float content_w = width_ - padding_ * 2.0f;
    constexpr float kBtnSpacing = 4.0f;
    const float btn_w = 30.0f;

    auto _round = ScopedStyleVar::FrameRounding(Theme::IsClassic() ? 6.0f : 8.0f);

    // 选择器是否显示：chip_label 非空
    auto selector_visible = [](const Selector& sel) {
        return !sel.chip_label.empty();
    };

    // 渲染一个选择器：DSH 风格弹层（chip/图标 + popup）或动作按钮（点击直接回调）
    auto render_selector = [](Selector& sel) {
        auto _w = ScopedItemWidth(sel.width);
        const std::string button_label = sel.chip_label + "##input_chip_" + sel.id;
        if (!sel.on_popup) {
            if (ImGuiWidget::Button(button_label.c_str(), sel.width, 0)) {
                if (sel.on_click) sel.on_click();
            }
            return;
        }
        const std::string popup_id = "##input_popup_" + sel.id;
        if (sel.reopen) {
            sel.reopen = false;
            Popup::Open(popup_id.c_str());
        }
        if (ImGuiWidget::Button(button_label.c_str(), sel.width, 0)) {
            Popup::Open(popup_id.c_str());
        }
        if (Popup::Begin(popup_id.c_str())) {
            sel.on_popup();
            Popup::End();
        }
    };

    // 附件计数直接写在按钮上，紧凑布局也能看到
    attach_button_->SetLabel(attachments_.empty()
                                 ? "+"
                                 : ("+" + std::to_string(attachments_.size())));

    // ── 两行布局（主聊天窗）：上行输入框占满，下行左侧附件/粘贴/图标选择器 + 右侧模型选择/麦克风/发送 ──
    if (height_ >= 68.0f) {
        const float row1_y = y_ + padding_;
        const float row2_y = row1_y + input_text_h + 10.0f;   // 输入框与按钮行的行距

        {
            ScopedItemWidth _(content_w);
            input_text_->Render(cx, row1_y);
        }
        if (input_text_->IsEnterPressed()) SubmitCurrentInput();

        // 右组（右对齐选择器 + 麦克风 + 发送）按上帧实测的按钮宽度定位
        float left_w = attach_button_w_ + paste_button_w_ + kBtnSpacing;  // 附件 + 粘贴
        float right_w = send_button_w_ + mic_button_w_ + kBtnSpacing;     // 麦克风 + 发送
        for (const auto& sel : selectors_) {
            if (!selector_visible(sel)) continue;
            if (sel.align_right) right_w += sel.width + kBtnSpacing;
            else left_w += sel.width + kBtnSpacing;
        }
        float right_x = x_ + width_ - padding_ - right_w;
        const float left_end_x = cx + left_w + kBtnSpacing;
        if (right_x < left_end_x) right_x = left_end_x;

        Layout::SetCursorScreenPos(cx, row2_y);
        attach_button_->Render();
        ImGuiWidget::GetItemRectSize(&attach_button_w_, nullptr);
        Layout::SameLine(0, kBtnSpacing);
        paste_button_->Render();
        ImGuiWidget::GetItemRectSize(&paste_button_w_, nullptr);
        for (auto& sel : selectors_) {
            if (!selector_visible(sel) || sel.align_right) continue;
            Layout::SameLine(0, kBtnSpacing);
            render_selector(sel);
        }

        Layout::SetCursorScreenPos(right_x, row2_y);
        bool first_right = true;
        for (auto& sel : selectors_) {
            if (!selector_visible(sel) || !sel.align_right) continue;
            if (!first_right) Layout::SameLine(0, kBtnSpacing);
            first_right = false;
            render_selector(sel);
        }
        if (!first_right) Layout::SameLine(0, kBtnSpacing);
        mic_button_->Render();
        ImGuiWidget::GetItemRectSize(&mic_button_w_, nullptr);
        Layout::SameLine(0, kBtnSpacing);
        send_button_->Render();
        ImGuiWidget::GetItemRectSize(&send_button_w_, &send_button_h_);

        // 中部状态文本（流式 tok/s 等）：左右两组之间居中
        if (!status_text_.empty()) {
            float status_w = 0.0f, status_h = 0.0f;
            ImGuiWidget::GetTextSize(status_text_.c_str(), &status_w, &status_h);
            const float gap_w = right_x - left_end_x;
            if (gap_w > status_w + kBtnSpacing * 2.0f) {
                Layout::SetCursorScreenPos(left_end_x + (gap_w - status_w) * 0.5f,
                                           row2_y + (send_button_h_ - status_h) * 0.5f);
                Text::Colored(Colors::Gray55, status_text_.c_str());
            }
        }
        return;
    }

    // ── 单行紧凑布局（语音气泡等窄高场景，无选择器）──
    float input_w = content_w * input_ratio_;
    float kBtnW = (content_w - input_w) / 4.0f;
    if (kBtnW > 30.0f) kBtnW = 30.0f;
    if (kBtnW < 16.0f) {
        kBtnW = 16.0f;
        input_w = content_w - kBtnW * 4.0f - kBtnSpacing * 3.0f;
    }
    float cy = y_ + (height_ - input_text_h) / 2.0f;
    ScopedItemWidth _(input_w);
    input_text_->Render(cx, cy);
    if (input_text_->IsEnterPressed()) SubmitCurrentInput();

    Layout::SameLine(0, kBtnSpacing);
    attach_button_->Render();
    Layout::SameLine(0, kBtnSpacing);
    paste_button_->Render();
    for (auto& sel : selectors_) {
        if (!selector_visible(sel)) continue;
        Layout::SameLine(0, kBtnSpacing);
        render_selector(sel);
    }
    Layout::SameLine(0, kBtnSpacing);
    mic_button_->Render();
    Layout::SameLine(0, kBtnSpacing);
    send_button_->Render();
}

void InputPanel::SetInputRatio(float ratio) {
    input_ratio_ = (ratio < 0.0f) ? 0.0f : (ratio > 1.0f) ? 1.0f : ratio;
}

void InputPanel::RequestPopupReopen(const std::string& id) {
    for (auto& sel : selectors_) {
        if (sel.id != id) continue;
        sel.reopen = true;
        return;
    }
}

void InputPanel::SetActionButton(const std::string& id,
                                 std::string chip_label,
                                 std::function<void()> on_click,
                                 float width) {
    for (auto& sel : selectors_) {
        if (sel.id != id) continue;
        sel.chip_label = std::move(chip_label);
        sel.on_popup = nullptr;
        sel.on_click = std::move(on_click);
        sel.width = width;
        sel.align_right = false;
        return;
    }
    Selector sel;
    sel.id = id;
    sel.chip_label = std::move(chip_label);
    sel.on_click = std::move(on_click);
    sel.width = width;
    selectors_.push_back(std::move(sel));
}

void InputPanel::SetPopupSelector(const std::string& id,
                                  std::string chip_label,
                                  std::function<void()> on_popup,
                                  float width,
                                  bool align_right) {
    for (auto& sel : selectors_) {
        if (sel.id != id) continue;
        sel.chip_label = std::move(chip_label);
        sel.on_popup = std::move(on_popup);
        sel.width = width;
        sel.align_right = align_right;
        return;
    }
    Selector sel;
    sel.id = id;
    sel.chip_label = std::move(chip_label);
    sel.on_popup = std::move(on_popup);
    sel.width = width;
    sel.align_right = align_right;
    selectors_.push_back(std::move(sel));
}

std::string InputPanel::GetText() const {
    return input_text_->GetText();
}

void InputPanel::SetText(const std::string& text) {
    input_text_->SetText(text);
}

void InputPanel::SetOnSubmit(SubmitCallback cb) {
    on_submit_ = std::move(cb);
}

void InputPanel::SetSendLabel(const std::string& label) {
    if (label.empty()) return;
    send_label_ = label;
    send_button_->SetLabel(send_label_);
}

void InputPanel::SetMultilineInput(float height) {
    multiline_input_ = true;
    multiline_input_h_ = height > 0.0f ? height : 36.0f;
    input_text_->SetMultiline(true, multiline_input_h_);
}

void InputPanel::SetSendButtonColor(const Color& color) {
    send_color_overridden_ = true;
    send_button_->SetBgColor(color);
    send_button_->SetTextColor(Colors::White);
    auto blend = [](uint8_t a, uint8_t b, float t) -> uint8_t {
        return static_cast<uint8_t>(a + (b - a) * t);
    };
    send_button_->SetHoveredColor(
        {blend(color.r, 255, 0.4f), blend(color.g, 255, 0.4f),
         blend(color.b, 255, 0.4f), color.a});
    send_button_->SetActiveColor(
        {blend(color.r, 0, 0.4f), blend(color.g, 0, 0.4f),
         blend(color.b, 0, 0.4f), color.a});
}

void InputPanel::Render(const RenderContext& /*ctx*/) {
    RenderContent();
}

}  // namespace media_engine
