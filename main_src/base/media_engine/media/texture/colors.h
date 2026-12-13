#pragma once

#include <stdint.h>

namespace media_engine {

// ============================================================================
// 界面主题
// ============================================================================
enum class UiTheme {
    Classic,   // 原版暖米色 / 橙色强调
    Modern,    // 现代浅色玻璃 / 品牌蓝强调
};

namespace Theme {
/// 当前主题（初值由应用层在创建窗口前设置）
inline UiTheme current = UiTheme::Modern;

inline UiTheme Get() { return current; }
inline bool IsClassic() { return current == UiTheme::Classic; }

/// 切换主题：更新调色板并刷新所有窗口的 ImGui 样式（定义在 media_core.cc）
void Set(UiTheme theme);

// 与主题相关的圆角常量
inline float CardRadius() { return IsClassic() ? 6.0f : 10.0f; }
inline float PanelRadius() { return IsClassic() ? 6.0f : 12.0f; }
inline float MessageRadius() { return IsClassic() ? 6.0f : 10.0f; }
inline float NavRadius() { return IsClassic() ? 4.0f : 8.0f; }
}  // namespace Theme

// ============================================================================
// 颜色定义
// ============================================================================
struct Color {
    uint8_t r, g, b, a;

    constexpr Color() : r(0), g(0), b(0), a(255) {}
    constexpr Color(uint8_t _r, uint8_t _g, uint8_t _b, uint8_t _a = 255)
        : r(_r), g(_g), b(_b), a(_a) {}

    // ImGui 样式颜色槽索引 — 值匹配 ImGui 1.92.8
    enum Slot {
        Text = 0,
        TextDisabled = 1,
        WindowBg = 2,
        ChildBg = 3,
        PopupBg = 4,
        Border = 5,
        TitleBg = 8,
        TitleBgActive = 9,
        FrameBg = 10,
        FrameBgHovered = 11,
        FrameBgActive = 12,
        Header = 13,
        HeaderHovered = 14,
        HeaderActive = 15,
        Button = 18,
        ButtonHovered = 19,
        ButtonActive = 20,
        Tab = 22,
        TabHovered = 23,
        TabActive = 24,
        TabUnfocused = 25,
        TabUnfocusedActive = 26,
        CheckMark = 27,
    };
};

// 常用颜色枚举
namespace Colors {
    // ── 基础色 ──
    constexpr Color Transparent{0, 0, 0, 0};
    constexpr Color Black{0, 0, 0, 255};
    constexpr Color White{255, 255, 255, 255};
    constexpr Color Red{255, 0, 0, 255};
    constexpr Color Green{0, 255, 0, 255};
    constexpr Color Blue{0, 0, 255, 255};
    constexpr Color Yellow{255, 255, 0, 255};
    constexpr Color Cyan{0, 255, 255, 255};
    constexpr Color Magenta{255, 0, 255, 255};
    constexpr Color Gray{128, 128, 128, 255};

    // ── 灰色系（按亮度升序）──
    constexpr Color GrayBlack{10, 10, 10, 240};
    constexpr Color GrayNearBlack{35, 35, 35, 220};
    constexpr Color GrayDarkest{20, 20, 20, 200};
    constexpr Color Gray20{50, 50, 50, 255};
    constexpr Color Gray24{60, 60, 60, 255};
    constexpr Color DarkGray{64, 64, 64, 255};
    constexpr Color Gray31{80, 80, 80, 255};
    constexpr Color Gray35{90, 90, 90, 255};
    constexpr Color Gray40{100, 100, 100, 255};
    constexpr Color Gray47{120, 120, 120, 255};
    constexpr Color Gray51{130, 130, 130, 255};
    constexpr Color Gray55{140, 140, 140, 255};
    constexpr Color Gray63{160, 160, 160, 255};
    constexpr Color Gray70{180, 180, 180, 255};
    constexpr Color Gray78{200, 200, 200, 255};
    constexpr Color LightGray{192, 192, 192, 255};
    constexpr Color Silver{192, 192, 192, 255};
    constexpr Color Gray86{220, 220, 220, 255};
    constexpr Color Gray86a{220, 220, 215, 80};
    constexpr Color Gray86b{220, 220, 230, 200};
    constexpr Color Gray78a{200, 200, 200, 240};
    constexpr Color Gray70a{180, 180, 180, 230};
    constexpr Color Gray63a{160, 160, 160, 180};
    constexpr Color Gray55a{140, 140, 140, 130};
    constexpr Color Gray90{230, 230, 230, 255};
    constexpr Color Gray95{245, 245, 245, 235};
    constexpr Color Gray24a{60, 60, 60, 180};
    constexpr Color Gray24b{60, 60, 60, 200};

    // ── 现代主题语义色（石板蓝灰 + 亮蓝强调） ──
    // 运行时可变：Theme::Set 会按主题重写这些值。
    inline Color Ink{30, 41, 59, 255};           // 主文字 #1E293B
    inline Color InkSoft{71, 85, 105, 255};      // 次级文字 #475569
    inline Color InkFaint{100, 116, 139, 255};   // 弱文字 #64748B
    inline Color InkMuted{148, 163, 184, 255};   // 占位/禁用 #94A3B8
    inline Color Accent{47, 107, 240, 255};      // 品牌蓝 #2F6BF0
    inline Color AccentHover{61, 125, 246, 255};
    inline Color AccentActive{35, 86, 206, 255};
    inline Color AccentDeep{30, 64, 175, 255};   // 标题/图标 #1E40AF
    inline Color AccentSoft{233, 241, 255, 255}; // 选中底 #E9F1FF
    inline Color AccentMuted{203, 222, 255, 255};
    inline Color AccentFaint{244, 248, 255, 255};
    inline Color Paper{250, 251, 254, 255};       // 面板底 #FAFBFE
    inline Color PaperMuted{242, 246, 252, 255};  // 次表面 #F2F6FC
    inline Color PaperHover{237, 242, 250, 255};
    inline Color PaperActive{229, 237, 249, 255};
    inline Color PaperBorder{226, 232, 242, 255}; // 描边 #E2E8F2
    inline Color UserBubble{233, 241, 255, 255};
    inline Color AssistantBubble{244, 247, 252, 255};
    inline Color ThinkingBubble{238, 242, 248, 255};
    inline Color SuccessInk{21, 128, 61, 255};
    inline Color InfoInk{37, 99, 235, 255};
    inline Color DangerInk{190, 45, 45, 255};
    inline Color WarningInk{180, 83, 9, 255};
    inline Color GlassPanel{250, 252, 255, 238};  // 浮动玻璃面板
    inline Color GlassBorder{226, 232, 242, 180};
    // 结构表面（随主题）：卡片 / 输入域 / 原生标题栏
    inline Color SurfaceCard{255, 255, 255, 255};
    inline Color SurfaceField{255, 255, 255, 255};
    inline Color CaptionBg{244, 247, 253, 255};
    inline Color CaptionText{30, 41, 59, 255};

    // ── 暖白/奶油色系（历史名保留，值随主题切换） ──
    inline Color Cream{250, 251, 254, 240};
    inline Color Cream70{250, 251, 254, 178};
    inline Color CreamTranslucent{250, 251, 254, 128};
    inline Color CreamOpaque90{250, 251, 254, 232};
    inline Color CreamLight{243, 246, 251, 255};
    inline Color CreamBorder{226, 232, 242, 255};
    inline Color CreamDark{203, 213, 225, 230};
    inline Color Beige{246, 248, 252, 255};
    inline Color Tan{196, 214, 244, 255};
    inline Color TanDark{120, 150, 200, 255};
    inline Color Taupe{165, 178, 198, 255};
    inline Color TaupeDark{125, 140, 165, 255};
    inline Color Peach{232, 240, 255, 255};

    // ── 红色系 ──
    constexpr Color DarkRed{139, 0, 0, 255};
    constexpr Color LightRed{255, 100, 100, 255};
    constexpr Color Crimson{220, 20, 60, 255};
    constexpr Color RedMid{220, 60, 60, 255};
    constexpr Color RedDark{200, 50, 50, 255};

    // ── 绿色系 ──
    constexpr Color DarkGreen{0, 100, 0, 255};
    constexpr Color LightGreen{144, 238, 144, 255};
    constexpr Color Lime{0, 255, 0, 255};
    constexpr Color Olive{128, 128, 0, 255};
    constexpr Color GreenMid{60, 160, 60, 255};
    constexpr Color GreenAssist{80, 160, 80, 255};
    constexpr Color GreenBright{100, 255, 100, 255};
    constexpr Color GreenLeafDark{50, 150, 50, 255};
    constexpr Color GreenLeafLight{70, 170, 70, 255};

    // ── 蓝色系（按现代品牌蓝重调） ──
    constexpr Color DarkBlue{0, 0, 139, 255};
    constexpr Color LightBlue{173, 216, 230, 255};
    constexpr Color Navy{0, 0, 128, 255};
    constexpr Color Teal{0, 128, 128, 255};
    constexpr Color NavyDark{20, 20, 40, 255};
    inline Color BlueMid{76, 130, 247, 230};
    inline Color BlueSoft{91, 140, 255, 255};
    constexpr Color BlueRoyal{65, 105, 225, 255};
    inline Color BlueSlate{47, 107, 240, 90};
    inline Color BlueLight{220, 233, 255, 255};
    inline Color BlueLightSoft{237, 244, 255, 210};
    inline Color BlueMedium{61, 111, 232, 255};
    constexpr Color BlueGray{100, 116, 139, 255};
    constexpr Color BlueGrayDark{71, 85, 105, 255};

    // ── 黄色/橙色系（历史名保留，值随主题切换） ──
    inline Color Orange{47, 107, 240, 255};       // 现代=品牌蓝，经典=橙
    inline Color OrangeLight{242, 246, 252, 255};
    inline Color OrangeLightest{233, 241, 255, 255};
    inline Color OrangePale{246, 249, 255, 255};
    inline Color OrangeWarm{76, 130, 247, 255};
    inline Color OrangeDeep{30, 64, 175, 255};
    constexpr Color Gold{255, 215, 0, 255};
    constexpr Color GoldDark{200, 180, 100, 255};
    constexpr Color GoldLight{255, 235, 185, 200};
    constexpr Color BeigeWarm{245, 245, 220, 255};

    // ── 紫色系 ──
    constexpr Color Purple{128, 0, 128, 255};
    constexpr Color Violet{238, 130, 238, 255};
    constexpr Color Indigo{75, 0, 130, 255};
    constexpr Color GrayLavender{180, 180, 200, 255};

    // ── 棕色系 ──
    constexpr Color Brown{165, 42, 42, 255};
    constexpr Color BrownDark{139, 90, 43, 255};
    constexpr Color BrownHair{60, 40, 20, 255};
    constexpr Color TerraCotta{180, 130, 80, 255};
    constexpr Color TerraCottaDark{150, 110, 60, 255};

    // ── 特殊效果色 ──
    constexpr Color Overlay{0, 0, 0, 180};
    constexpr Color OverlayDark{40, 40, 40, 180};
    constexpr Color WhiteTranslucent{255, 255, 255, 220};
    constexpr Color White70{255, 255, 255, 178};
    constexpr Color White80{255, 255, 255, 204};
    inline Color MilkyWhite{250, 251, 253, 242};          // 近白（微透，玻璃感）

    // ── 科技色系 ──
    constexpr Color CyanLight{100, 200, 255, 255};
    constexpr Color PinkBlush{255, 180, 180, 100};
    constexpr Color Pink{255, 180, 180, 255};

    // ── 聊天消息背景色 ──
    inline Color BluePale{233, 241, 255, 235};   // 用户气泡
    inline Color GreenPale{244, 247, 252, 255};  // 助手气泡
    inline Color Gray20a{238, 242, 248, 255};    // 思考气泡

    // ── 日志色 ──
    constexpr Color Amber{255, 200, 0, 255};
    constexpr Color RedBright{255, 50, 50, 255};
    constexpr Color GreenSuccess{50, 255, 100, 255};
}

// ============================================================================
// 颜色工具函数
// ============================================================================

// 将 32 位颜色 (ARGB) 转换为 Color
inline Color ColorFromUInt32(unsigned int color) {
    uint8_t a = (color >> 24) & 0xFF;
    uint8_t b = (color >> 16) & 0xFF;
    uint8_t g = (color >> 8) & 0xFF;
    uint8_t r = (color >> 0) & 0xFF;
    return Color(r, g, b, a);
}

// 将 Color 转换为 32 位 RGBA 值（IM_COL32 格式，用于 ImGui draw list）
inline constexpr unsigned int ColorToRGBA(const Color& color) {
    // IM_COL32 format: 0xAABBGGRR (as used by ImGui draw list)
    return (static_cast<unsigned int>(color.a) << 24) |
           (static_cast<unsigned int>(color.b) << 16) |
           (static_cast<unsigned int>(color.g) << 8) |
           (static_cast<unsigned int>(color.r));
}
} // namespace media_engine
