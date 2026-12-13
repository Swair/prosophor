// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "virtual_sprite/components/chat_panel.h"
#include "common/log_wrapper.h"
#include "common/time_wrapper.h"
#include <vector>

namespace prosophor {

ChatPanel::ChatPanel(float x, float y, float width, float height)
    : media_engine::Widget(x, y, width, height) {
    panel_ = std::make_unique<media_engine::UIPanel>(0, 0, 100, 100, media_engine::PanelStyle::ChatPanel());
    AddChild(panel_.get());
    scroll_window_ = std::make_unique<media_engine::ScrollWindow>(0, 0, 0, 0);
}

ChatPanel::~ChatPanel() = default;

void ChatPanel::OnResize() {
    Widget::OnResize();  // 级联到 panel_ 填满自身
}

void ChatPanel::Render() const {
    if (!visible_) return;
    panel_->Render();
}

void ChatPanel::Render(const media_engine::RenderContext& ctx) {
    if (!visible_) return;
    // 每帧按当前主题刷新面板样式（支持经典/现代即时切换）
    panel_->SetStyle(media_engine::PanelStyle::ChatPanel());
    // Recurse children (panel_ draws background)
    for (auto* child : children_) {
        child->Render(ctx);
    }

    // Messages inside scroll window, positioned at panel's content area
    float win_x = 0.0f, win_y = 0.0f;
    media_engine::ImGuiWindow::GetPos(&win_x, &win_y);
    scroll_window_->SetPosition(win_x + panel_->GetContentX(), win_y + panel_->GetContentY());
    scroll_window_->SetSize(panel_->GetContentWidth(), panel_->GetContentHeight());

    auto _scroll = media_engine::ScopedStyleVar::ScrollbarSize(3.0f);
    auto _msgs = media_engine::ScopedGuard(
        scroll_window_->Begin("______________________________", &media_engine::Colors::CreamLight),
        [this]{ scroll_window_->End(); },
        true);  // BeginChild: always call End
    RenderMessages(snapshot_);

    // Auto-scroll to bottom when new content arrives.
    // Between content updates, user can freely drag the scrollbar.
    size_t msg_count = 0;
    for (const auto& msg : snapshot_.messages) msg_count += msg.content.size();
    if (!snapshot_.streaming_text.empty()) ++msg_count;
    if (!snapshot_.streaming_thinking.empty()) ++msg_count;

    size_t streaming_len = snapshot_.streaming_text.size() + snapshot_.streaming_thinking.size();
    if (msg_count != last_msg_count_ || streaming_len != last_streaming_len_) {
        media_engine::Scroll::SetY(media_engine::Scroll::GetMaxY());
    }
    last_msg_count_ = msg_count;
    last_streaming_len_ = streaming_len;
}

void ChatPanel::SetSnapshot(const RenderSnapshot& snap) {
    if (snap.session_id != last_session_id_) {
        last_session_id_ = snap.session_id;
        display_messages_.clear();
    }
    snapshot_ = snap;
}

void ChatPanel::RenderContent(const RenderSnapshot& snapshot) {
    if (snapshot.session_id != last_session_id_) {
        last_session_id_ = snapshot.session_id;
        display_messages_.clear();
    }
    snapshot_ = snapshot;
    Render(media_engine::RenderContext{});
}

void ChatPanel::RenderContentInRect(float x, float y, float w, float h,
                                     const RenderSnapshot& snapshot) {
    if (!visible_) return;
    scroll_window_->SetPosition(x, y);
    scroll_window_->SetSize(w, h);
    auto _scroll = media_engine::ScopedStyleVar::ScrollbarSize(3.0f);
    auto _msgs = media_engine::ScopedGuard(
        scroll_window_->Begin("______________________________", &media_engine::Colors::CreamLight),
        [this]{ scroll_window_->End(); },
        true);  // BeginChild: always call End
    RenderMessages(snapshot);
    // Auto-scroll to bottom when new content arrives.
    // Between content updates, user can freely drag the scrollbar.
    size_t msg_count = 0;
    for (const auto& msg : snapshot.messages) msg_count += msg.content.size();
    if (!snapshot.streaming_text.empty()) ++msg_count;
    if (!snapshot.streaming_thinking.empty()) ++msg_count;

    size_t streaming_len = snapshot.streaming_text.size() + snapshot.streaming_thinking.size();
    if (msg_count != last_msg_count_ || streaming_len != last_streaming_len_) {
        media_engine::Scroll::SetY(media_engine::Scroll::GetMaxY());
    }
    last_msg_count_ = msg_count;
    last_streaming_len_ = streaming_len;
}

/// Build display text from a message, including formatted tool content.
static std::string BuildMessageDisplayText(const MessageSchema& msg) {
    size_t image_count = 0;
    for (const auto& b : msg.content) {
        if (b.type == "image") ++image_count;
    }

    auto text = msg.text();
    if (!text.empty()) {
        if (image_count > 0) {
            text += "\n[图片 " + std::to_string(image_count) + " 张]";
        }
        return text;
    }
    // No text content — build display from tool_use / tool_result / image blocks.
    for (const auto& b : msg.content) {
        if (b.type == "image") {
            if (!text.empty()) text += "\n";
            text += "[图片]";
        } else if (b.type == "tool_use") {
            if (!text.empty()) text += "\n";
            text += "[Tool: " + b.name + "]";
            if (!b.input.is_null() && !b.input.empty()) {
                auto dump = b.input.dump();
                if (dump.length() > 80) dump = dump.substr(0, 80) + "...";
                text += " " + dump;
            }
        } else if (b.type == "tool_result") {
            if (!text.empty()) text += "\n";
            auto result = b.content;
            // Truncate long tool results to first line + brief preview
            auto nl = result.find('\n');
            if (nl != std::string::npos) result = result.substr(0, nl);
            if (result.length() > 100) result = result.substr(0, 100) + "...";
            text += "[Result] " + result;
        }
    }
    return text;
}

void ChatPanel::RenderMessages(const RenderSnapshot& snapshot) {
    size_t index = 0;
    for (const auto& msg : snapshot.messages) {
        if (!role_filter_.empty() && msg.role != role_filter_) continue;
        auto display_text = BuildMessageDisplayText(msg);
        if (display_text.empty()) continue;
        bool has_thinking = false;
        for (const auto& b : msg.content) {
            if (b.type == "thinking") { has_thinking = true; break; }
        }
        if (has_thinking) {
            std::string combined_thinking, combined_text;
            for (const auto& b : msg.content) {
                if (b.type == "thinking") combined_thinking = b.text;
                else if (b.type == "text") combined_text = b.text;
            }
            std::string combined;
            if (!combined_thinking.empty())
                combined = "【thinking】\n" + combined_thinking;
            if (!combined_text.empty()) {
                if (!combined.empty()) combined += "\n\n";
                combined += combined_text;
            }
            if (!combined.empty())
                RenderMessage("assistant", combined, index++);
        } else {
            RenderMessage(msg.role, display_text, index++);
        }
    }
    // Streaming entries: during thinking→content transition, combine into
    // a single assistant entry matching the final post-completion structure,
    // so the display doesn't jump from two entries to one.
    if (!snapshot.streaming_thinking.empty() && !snapshot.streaming_text.empty() &&
        (role_filter_.empty() || role_filter_ == "assistant")) {
        std::string combined = "【thinking】\n" + snapshot.streaming_thinking
                             + "\n\n" + snapshot.streaming_text;
        RenderMessage("assistant", combined, index++);
    } else {
        if (!snapshot.streaming_thinking.empty() &&
            (role_filter_.empty() || role_filter_ == "thinking")) {
            RenderMessage("thinking", snapshot.streaming_thinking, index++);
        }
        if (!snapshot.streaming_text.empty() &&
            (role_filter_.empty() || role_filter_ == "assistant")) {
            RenderMessage("assistant", snapshot.streaming_text, index);
        }
    }
}

void ChatPanel::RenderMessage(const std::string& role, const std::string& content, size_t index) {
    float fs = media_engine::Layout::GetFontScale();

    if (index > 0) {
        media_engine::Layout::Dummy(0, 4.0f * fs);
    }

    // Store ChatMessage with timestamp on first render (freeze at message-received time)
    if (index >= display_messages_.size()) {
        display_messages_.resize(index + 1);
        display_messages_[index] = ChatMessage{
            role, "", content,
            SystemClock::GetCurrentEpochSeconds()
        };
    }

    // Use content region width (accounts for child window padding + scrollbar)
    // with zeroed FramePadding so the text area = content_region_width,
    // matching CalcWrappedHeight exactly.
    float content_w = media_engine::Layout::GetContentRegionAvailWidth();
    if (content_w < 50.0f) content_w = 50.0f;  // guard against degenerate layout

    // Measure exact message height for background rect
    float h_pad = 8.0f * fs;
    float v_pad = 3.0f * fs;
    float label_h = hide_role_labels_ ? 0 : 20.0f * fs;
    float text_h = media_engine::Text::CalcWrappedHeight(content.c_str(), content_w - h_pad * 2.0f) + v_pad * 2.0f;
    float total_h = (index > 0 ? 4.0f * fs : 0) + label_h + text_h + 2.0f * fs;

    // Choose background color by role（未显式覆盖时跟随主题）
    media_engine::Color bg_color = user_bg_overridden_
        ? user_bg_color_ : media_engine::Colors::UserBubble;
    if (role == "assistant") {
        bg_color = assistant_bg_overridden_
            ? assistant_bg_color_ : media_engine::Colors::AssistantBubble;
    } else if (role == "thinking") {
        bg_color = media_engine::Colors::ThinkingBubble;
    }

    float start_x, start_y;
    media_engine::Layout::GetCursorScreenPos(&start_x, &start_y);
    float msg_radius = media_engine::Theme::MessageRadius() * fs;
    if (!media_engine::Theme::IsClassic()) {
        bool is_user = (role == "user");
        media_engine::DrawList::SoftShadow(start_x, start_y + 1.0f, content_w, total_h,
            msg_radius,
            is_user ? media_engine::Color{59, 123, 255, 46}
                    : media_engine::Color{15, 23, 42, 36},
            is_user ? 6.0f : 5.0f, 3);
    }
    media_engine::DrawList::RoundRect(start_x, start_y - 2.0f * fs, content_w, total_h,
        msg_radius, bg_color);

    // 现代浅色主题:
    //   user     → 主文字 / 次级文字标签
    //   thinking → 主文字 / 弱文字标签
    //   assistant→ 主文字 / 绿色标签
    //   tool     → 主文字 / 蓝色标签
    //   error    → 深红
    media_engine::Color role_color = media_engine::Colors::InkSoft;
    media_engine::Color text_color = media_engine::Colors::Ink;

    if (role == "thinking") {
        role_color = media_engine::Colors::InkMuted;
        text_color = media_engine::Colors::InkSoft;
    } else if (role == "assistant") {
        role_color = media_engine::Colors::SuccessInk;
        text_color = media_engine::Colors::Ink;
    } else if (role == "tool" || role == "function") {
        role_color = media_engine::Colors::InfoInk;
        text_color = media_engine::Colors::Ink;
    } else if (role == "error") {
        role_color = media_engine::Colors::DangerInk;
        text_color = media_engine::Colors::DangerInk;
    }

    if (!hide_role_labels_) {
        std::string label = (role == "assistant" && !assistant_role_name_.empty())
                            ? assistant_role_name_ : role;
        label += " [" + SystemClock::FormatTimestamp(
            static_cast<std::time_t>(display_messages_[index].timestamp), "%H:%M:%S") + "]";
        media_engine::Text::Colored(role_color, label.c_str());
        media_engine::Layout::Dummy(0, 2.0f * fs);
    }
    // Render wrapped text with proper word wrap
    media_engine::Text::Wrapped(content.c_str(), content_w - h_pad * 2.0f, text_color);
    media_engine::Layout::Dummy(0, 2.0f * fs);
}

void ChatPanel::ScrollToBottom() {
    scroll_window_->ScrollToBottom();
}

bool ChatPanel::IsScrolledToBottom() const {
    return scroll_window_->IsScrolledToBottom();
}

}  // namespace prosophor
