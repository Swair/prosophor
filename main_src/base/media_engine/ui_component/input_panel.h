// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "ui_component/widget.h"

namespace media_engine {

class InputText;
class Button;
struct AttachmentInbox;

/// 输入面板 - 输入框 + 附件/粘贴 + 麦克风 + 发送按钮的复合组件
///
/// 内部构成：背景(自绘) + InputText + Button(附件/粘贴/麦克风/发送)，
/// 所有渲染在 RenderContent 中完成。附件只保存本地图片路径，
/// 由前端在提交时随消息带给 AgentEngine。
class InputPanel : public Widget {
public:
    /// 提交回调：text 可为空（纯图片消息）；image_paths 为本条的附件。
    using SubmitCallback =
        std::function<void(const std::string&, const std::vector<std::string>&)>;
    using MicToggleCallback = std::function<void(bool)>;

    InputPanel(float x, float y, float width, float height);
    ~InputPanel();

    void OnResize() override {}

    /// 渲染所有内容：背景 + 输入框 + 附件/粘贴/麦克风/发送按钮
    void Render(const RenderContext& ctx) override;
    void RenderContent();

    std::string GetText() const;
    void SetText(const std::string& text);
    void SetOnSubmit(SubmitCallback cb);         // 回车/点击发送
    void SetSendButtonColor(const Color& color);
    void SetInputRatio(float ratio);             // 输入框占内容区比例(0~1)，默认 0.76

    // ── 附件 ────────────────────────────────────────────
    /// 附件图片保存目录（粘贴剪贴板图片用）；前端启动时设置。
    void SetUploadDir(const std::string& dir) { upload_dir_ = dir; }
    /// 添加一张本地图片作为待发送附件（超过上限忽略）。
    void AddAttachment(const std::string& path);
    void ClearAttachments();
    const std::vector<std::string>& GetAttachments() const { return attachments_; }
    /// 读取剪贴板图片并按 upload_dir_ 落盘后加入附件。
    bool PasteClipboardImage();

    // -- 麦克风 --
    void SetOnMicToggle(MicToggleCallback cb) { on_mic_toggle_ = std::move(cb); }

    void SetVisible(bool visible) { Widget::SetVisible(visible); }

    // -- 外观 setter --
    void SetBackgroundColor(const Color& color) { Widget::SetBackgroundColor(color); bg_overridden_ = true; }
    void SetBorderColor(const Color& color)     { border_color_ = color; border_overridden_ = true; }
    void SetBorderWidth(float w)                { border_width_ = w; }
    void SetCornerRadius(float r)               { corner_radius_ = r; }

private:
    void RenderAttachments();
    void SubmitCurrentInput();
    void OpenAttachDialog();
    void DrainIncomingAttachments();
    /// 主题切换后刷新未被显式覆盖的颜色（背景/描边/按钮）
    void ApplyThemeToControls();

    std::unique_ptr<InputText> input_text_;
    std::unique_ptr<Button> send_button_;
    std::unique_ptr<Button> mic_button_;
    std::unique_ptr<Button> attach_button_;
    std::unique_ptr<Button> paste_button_;
    SubmitCallback on_submit_;
    MicToggleCallback on_mic_toggle_;
    bool mic_on_ = false;
    bool bg_overridden_ = false;
    bool border_overridden_ = false;
    bool send_color_overridden_ = false;
    Color border_color_{Colors::PaperBorder};
    float border_width_ = 1.0f;
    float padding_ = 10.0f;
    float corner_radius_ = 12.0f;
    float input_ratio_ = 0.72f;  // 4 个按钮后输入框比例
    std::vector<std::string> attachments_;
    size_t max_attachments_ = 4;
    std::string upload_dir_;
    std::shared_ptr<AttachmentInbox> inbox_;
};

}  // namespace media_engine
