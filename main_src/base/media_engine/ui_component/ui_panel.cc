// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "ui_component/ui_panel.h"
#include "ui_component/label.h"
#include "drawer.h"
#include "imgui_widget.h"

namespace media_engine {

PanelStyle PanelStyle::Default() {
    PanelStyle style;
    style.background_color = Colors::Paper;
    style.border_color = Colors::PaperBorder;
    style.has_border = true;
    style.corner_radius = Theme::PanelRadius();
    style.padding = 12.0f;
    return style;
}

PanelStyle PanelStyle::InputField() {
    PanelStyle style;
    style.background_color = Colors::PaperMuted;
    style.border_color = Colors::PaperBorder;
    style.corner_radius = Theme::CardRadius();
    style.padding = 10.0f;
    style.has_border = true;
    return style;
}

PanelStyle PanelStyle::StatusBar() {
    PanelStyle style;
    style.background_color = Colors::Paper;
    style.border_color = Colors::PaperBorder;
    style.has_border = true;
    style.padding = 6.0f;
    return style;
}

PanelStyle PanelStyle::ChatPanel() {
    PanelStyle style;
    style.background_color = Colors::Paper;
    style.border_color = Colors::PaperBorder;
    style.has_border = true;
    style.corner_radius = Theme::PanelRadius();
    style.padding = 12.0f;
    return style;
}

PanelStyle PanelStyle::MessageUser() {
    PanelStyle style;
    style.background_color = Colors::UserBubble;
    style.border_color = Colors::AccentSoft;
    style.padding = 8.0f;
    style.has_border = false;
    return style;
}

PanelStyle PanelStyle::MessageAgent() {
    PanelStyle style;
    style.background_color = Colors::AssistantBubble;
    style.border_color = Colors::PaperBorder;
    style.padding = 8.0f;
    style.has_border = false;
    return style;
}

PanelStyle PanelStyle::MessageSystem() {
    PanelStyle style;
    style.background_color = Colors::ThinkingBubble;
    style.border_color = Colors::PaperBorder;
    style.padding = 8.0f;
    style.has_border = false;
    return style;
}

PanelStyle PanelStyle::Card() {
    PanelStyle style;
    style.background_color = Colors::SurfaceCard;
    style.border_color = Colors::PaperBorder;
    style.has_border = true;
    style.corner_radius = Theme::CardRadius();
    style.padding = 14.0f;
    return style;
}

UIPanel::UIPanel(float x, float y, float width, float height, PanelStyle style)
    : Widget(x, y, width, height), style_(style) {
}

void UIPanel::RenderBackground() const {
    if (!visible_) return;
    float r = style_.corner_radius;
    if (r > 0.0f) {
        // 现代主题：柔和阴影 + 毛玻璃感圆角面板
        if (!Theme::IsClassic()) {
            DrawList::SoftShadow(x_, y_ + 2.0f, width_, height_, r,
                                 Color{15, 23, 42, 60}, 10.0f, 5);
        }
        DrawList::RoundRect(x_, y_, width_, height_, r, style_.background_color);
        if (!Theme::IsClassic()) {
            // 内侧顶部高光：模拟玻璃边缘反光
            DrawList::Line(x_ + r, y_ + 1.0f, x_ + width_ - r, y_ + 1.0f,
                           Color{255, 255, 255, 160}, 1.0f);
        }
    } else {
        Drawer::Instance().DrawFilledRectWithBorder(
            x_, y_, width_, height_,
            style_.background_color, Colors::Transparent);
    }
}

void UIPanel::RenderBorder() const {
    if (!visible_ || !style_.has_border) return;
    float r = style_.corner_radius;
    if (r > 0.0f) {
        DrawList::RoundRectOutline(x_, y_, width_, height_, r, style_.border_color, 1.0f);
    } else {
        Drawer::Instance().DrawFilledRectWithBorder(
            x_, y_, width_, height_,
            Colors::Transparent, style_.border_color);
    }
}

void UIPanel::Render() const {
    if (!visible_) return;
    RenderBackground();
    RenderBorder();
}

float UIPanel::GetContentX() const { return x_ + style_.padding; }

float UIPanel::GetContentY() const {
    if (style_.has_header) {
        return y_ + style_.header_height + style_.padding;
    }
    return y_ + style_.padding;
}

float UIPanel::GetContentWidth() const { return width_ - style_.padding * 2; }

float UIPanel::GetContentHeight() const {
    if (style_.has_header) {
        return height_ - style_.header_height - style_.padding * 2;
    }
    return height_ - style_.padding * 2;
}

void UIPanel::SetStyle(const PanelStyle& style) { style_ = style; }

void UIPanel::OnResize() {
    // 所有子组件全用百分比，直接级联解算
    Widget::OnResize();
}

void UIPanel::Render(const RenderContext& ctx) {
    if (!visible_) return;
    RenderBackground();
    RenderBorder();
    for (auto* child : children_) {
        child->Render(ctx);
    }
}
void UIPanel::RenderFloatText(const std::string& text, FloatPosition pos,
                               float offset_x, float offset_y) const {
    if (!visible_) return;

    Label lbl(0, 0, text, Colors::InkMuted);
    float cs = lbl.GetCharStep();
    float ch = lbl.GetCharHeight();

    switch (pos) {
        case FloatPosition::TopLeft:
            lbl.RenderAt(x_ + offset_x, y_ + offset_y);
            return;
        case FloatPosition::TopRight:
            lbl.RenderAt(x_ + width_ - offset_x - text.length() * cs, y_ + offset_y);
            return;
        case FloatPosition::BottomLeft:
            lbl.RenderAt(x_ + offset_x, y_ + height_ - offset_y - ch);
            return;
        case FloatPosition::BottomRight:
            lbl.RenderAt(x_ + width_ - offset_x - text.length() * cs, y_ + offset_y);
            return;
        case FloatPosition::Center:
            lbl.RenderAt(x_ + (width_ - text.length() * cs) / 2,
                         y_ + (height_ - ch) / 2);
            return;
    }
}

}  // namespace media_engine
