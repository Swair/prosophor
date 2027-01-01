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
    /// 发送按钮文案（前端按当前语言传入，如「发送」/ "Send"）
    void SetSendLabel(const std::string& label);
    /// 状态文本（如流式「N tok/s」），显示在按钮行左右两组之间居中；空 = 不显示
    void SetStatusText(const std::string& text) { status_text_ = text; }
    /// 多行输入框（主聊天窗用）：固定高度的多行输入，Shift+Enter 换行、Enter 发送
    void SetMultilineInput(float height = 36.0f);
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

    /// 输入行内选择器（模型 / 权限 / TTS 等），按首次设置顺序排列。
    /// 均为 DSH 风格弹层：chip 显示 chip_label（文字或图标），点击打开 popup，
    /// 由 on_popup 渲染内容（模型+推理等级、权限模式、TTS 提供商+voice 等多段列表）。
    /// chip_label 为空 = 隐藏；align_right = true 时放在右对齐组（紧邻发送按钮左侧）。
    void SetPopupSelector(const std::string& id,
                          std::string chip_label,
                          std::function<void()> on_popup,
                          float width = 150.0f,
                          bool align_right = false);
    /// 请求下一帧重开某选择器弹层：弹层内容高度变化后（如展开子列表）重新定位，
    /// 避免从旧锚点向下生长超出窗口底边。可在 on_popup 回调内调用。
    void RequestPopupReopen(const std::string& id);
    /// 输入行内直接动作的图标按钮（点一下即回调，无弹层；与选择器共用排列顺序）
    void SetActionButton(const std::string& id,
                         std::string chip_label,
                         std::function<void()> on_click,
                         float width = 30.0f);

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
    bool multiline_input_ = false;
    float multiline_input_h_ = 36.0f;  // 多行输入框高度（约两行）
    std::string send_label_ = "Send";
    std::string status_text_;
    std::vector<std::string> attachments_;
    size_t max_attachments_ = 4;
    std::string upload_dir_;
    std::shared_ptr<AttachmentInbox> inbox_;

    struct Selector {
        std::string id;
        std::string chip_label;
        std::function<void()> on_popup;
        std::function<void()> on_click;   // 动作按钮：无弹层，点击直接回调
        float width = 120.0f;
        bool align_right = false;
        bool reopen = false;   // 下次渲染前重开弹层（重算定位）
    };
    std::vector<Selector> selectors_;
    // 上帧实测按钮尺寸（按钮行左右分组布局用；emoji 按钮实际宽度差异很大，不能按固定值估）
    float attach_button_w_ = 30.0f;
    float paste_button_w_ = 30.0f;
    float mic_button_w_ = 30.0f;
    float send_button_w_ = 56.0f;
    float send_button_h_ = 20.0f;
};

}  // namespace media_engine
