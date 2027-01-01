// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "virtual_sprite/chat_window.h"
#include "virtual_sprite/panels/panel_helpers.h"
#include "virtual_sprite/sprite.h"
#include "virtual_sprite/sprite_manager.h"
#include "virtual_sprite/layout_config.h"
#include "prosophor_core/public/agent_engine.h"
#include "prosophor_core/public/config.h"
#include "prosophor_core/public/role_config.h"
#include "prosophor_core/public/security.h"
#include "providers/tts/lvdou_tts_provider.h"
#include "virtual_sprite/components/chat_panel.h"
#include "media_engine/ui_component/input_panel.h"
#include "media_engine/media_engine.h"
#include "common/i18n.h"

#include <algorithm>
#include <random>
#include <unordered_map>
#include <utility>

namespace prosophor {

namespace {

/// TTS 后端可选的音色（值, 展示标签）：edge-tts 用配置的 voice_list；
/// lvdou 用内置变声预设（值为预设 id，展示名按当前语言翻译）
std::vector<std::pair<std::string, std::string>> TtsVoiceOptions(
    const ProsophorConfig& config, const std::string& backend, const I18n& L) {
    std::vector<std::pair<std::string, std::string>> options;
    const auto prov_it = config.tts.tts_providers.find(backend);
    if (prov_it == config.tts.tts_providers.end()) return options;
    if (!prov_it->second.voice_list.empty()) {
        for (const auto& voice : prov_it->second.voice_list) options.emplace_back(voice, voice);
    } else if (backend == "lvdou") {
        for (const auto& id : LvdouPresetIds()) {
            options.emplace_back(id, L.Get("lvdou_preset_" + id));
        }
    }
    return options;
}

// 输入行选择器：模型+推理等级（文字 chip 弹层）/ 权限模式、TTS（图标弹层）
void UpdateInputSelectors(media_engine::InputPanel& panel,
                          const RenderSnapshot& snap,
                          const std::string& session_id) {
    auto& config = ProsophorConfig::GetInstance();
    auto& L = I18n::Instance();
    const std::string role_id = snap.role_id;

    // ── 模型 + 推理等级（DSH 风格弹层）：chip 显示 "model · medium"，
    //    点击弹层列出模型列表与推理等级；选哪个配置哪个（模型写 role + 热切换，等级写 role + 热重载）──
    static const char* kEffortValues[] = {"low", "medium", "high"};
    static const char* kEffortLabelKeys[] = {"effort_low", "effort_medium", "effort_high"};
    const std::string cur_effort_raw =
        role_id.empty() ? std::string()
                        : AgentEngine::GetInstance().GetRoleReasoningEffort(role_id);
    int effort_idx = 1;   // 缺省 medium
    for (int i = 0; i < 3; ++i) {
        if (cur_effort_raw == kEffortValues[i]) { effort_idx = i; break; }
    }
    const std::vector<std::string> effort_labels = {
        L.Get(kEffortLabelKeys[0]), L.Get(kEffortLabelKeys[1]), L.Get(kEffortLabelKeys[2])};

    std::vector<std::pair<std::string, std::string>> model_pairs;
    std::vector<std::string> model_labels;
    for (const auto& [prov_name, prov] : config.llm_providers) {
        for (const auto& [model_key, model_config] : prov.model_configs) {
            const auto pair = std::make_pair(prov_name, model_config.model);
            if (std::find(model_pairs.begin(), model_pairs.end(), pair) != model_pairs.end())
                continue;
            model_pairs.push_back(pair);
            model_labels.push_back("[" + prov_name + "] " + model_config.model);
        }
    }
    int model_sel = 0;
    for (size_t i = 0; i < model_pairs.size(); ++i) {
        if (model_pairs[i].first == snap.provider && model_pairs[i].second == snap.model) {
            model_sel = static_cast<int>(i);
            break;
        }
    }
    const std::string model_chip =
        (snap.model.empty() ? L.Get("select_model") : snap.model) + " · " +
        effort_labels[effort_idx] + " ▾";
    // chip 宽度按实际文字测量（模型名较长时向左扩展，避免显示不全）
    float model_chip_w = 120.0f;
    {
        float text_w = 0.0f;
        media_engine::ImGuiWidget::GetTextSize(model_chip.c_str(), &text_w, nullptr);
        model_chip_w = std::max(120.0f, text_w + 30.0f);
    }
    // 图标 chip 宽度：emoji 字形较宽（方形 ~1.25em），按实测宽度 + FramePadding 余量
    auto icon_chip_w = [](const char* icon) {
        float text_w = 0.0f;
        media_engine::ImGuiWidget::GetTextSize(icon, &text_w, nullptr);
        return std::max(30.0f, text_w + 24.0f);
    };
    auto apply_model = [role_id, session_id, model_pairs](int idx) {
        if (idx < 0 || idx >= static_cast<int>(model_pairs.size())) return;
        const std::string& provider = model_pairs[idx].first;
        const std::string& model = model_pairs[idx].second;
        if (!role_id.empty()) {
            RoleConfigManager::SaveModel(role_id, provider, model);
            RoleConfigManager::HotSwitch(role_id, provider, model);
        } else {
            AgentEngine::GetInstance().SwitchSessionModel(session_id, provider, model);
        }
    };
    auto apply_effort = [role_id](int idx) {
        if (role_id.empty() || idx < 0 || idx >= 3) return;
        RoleConfigManager::SaveField(role_id, "llm.reasoning_effort", kEffortValues[idx]);
        RoleConfigManager::HotReload(role_id);
    };
    const std::string effort_title = L.Get("reasoning_effort");
    panel.SetPopupSelector("model", model_chip,
        [model_labels, model_sel, effort_labels, effort_idx, effort_title,
         apply_model, apply_effort]() {
            for (int i = 0; i < static_cast<int>(model_labels.size()); ++i) {
                if (media_engine::ImGuiWidget::Selectable(model_labels[i].c_str(),
                                                          i == model_sel)) {
                    apply_model(i);
                    media_engine::Popup::CloseCurrentPopup();
                }
            }
            media_engine::ImGuiWidget::Separator();
            media_engine::Text::Colored(media_engine::Colors::Gray55, effort_title.c_str());
            for (int i = 0; i < 3; ++i) {
                if (media_engine::ImGuiWidget::Selectable(effort_labels[i].c_str(),
                                                          i == effort_idx)) {
                    apply_effort(i);
                    media_engine::Popup::CloseCurrentPopup();
                }
            }
        }, model_chip_w, /*align_right=*/true);

    // ── 权限模式（图标弹层）：常态只显示当前模式的图标，点开列出三种模式 ──
    static const char* kPermKeys[] = {"auto", "bypass", "ask"};
    static const char* kPermIcons[] = {
        "\xF0\x9F\x9B\xA1",   // 🛡 自动（不带 VS16：变体选择符会撑宽测量宽度）
        "\xF0\x9F\x94\x93",   // 🔓 完全访问
        "\xF0\x9F\x94\x92"};  // 🔒 请求审批
    const std::vector<std::string> perm_labels = {
        L.Get("perm_auto"), L.Get("perm_full"), L.Get("perm_ask")};
    int perm_sel = 0;
    for (int i = 0; i < 3; ++i) {
        if (config.security.permission_level == kPermKeys[i]) { perm_sel = i; break; }
    }
    panel.SetPopupSelector("permission", kPermIcons[perm_sel],
        [perm_labels, perm_sel]() {
            for (int i = 0; i < static_cast<int>(perm_labels.size()); ++i) {
                if (media_engine::ImGuiWidget::Selectable(perm_labels[i].c_str(),
                                                          i == perm_sel)) {
                    auto& cfg = ProsophorConfig::GetInstance();
                    cfg.security.permission_level = kPermKeys[i];
                    PermissionManager::GetInstance().SetMode(kPermKeys[i]);
                    cfg.SaveToFile();
                    media_engine::Popup::CloseCurrentPopup();
                }
            }
        }, icon_chip_w(kPermIcons[perm_sel]));

    // ── TTS（图标弹层）：点开列出提供商 + 当前提供商的音色（edge-tts voice_list /
    //    lvdou 变声预设）；写回 role 并热切换该角色所有会话 ──
    if (!role_id.empty()) {
        const std::vector<std::string> tts_backends =
            OrderedTtsProviders(config.tts.tts_providers);
        std::vector<std::vector<std::pair<std::string, std::string>>> backend_voices;
        for (const auto& backend : tts_backends) {
            backend_voices.push_back(TtsVoiceOptions(config, backend, L));
        }
        const auto role_tts = AgentEngine::GetInstance().GetRoleTtsConfig(role_id);
        const std::string cur_backend = role_tts && !role_tts->backend_id.empty()
            ? role_tts->backend_id : config.tts.default_backend_id;
        const std::string cur_voice = role_tts ? role_tts->voice : std::string();
        std::vector<std::string> voice_values;
        std::vector<std::string> voice_labels;
        for (size_t i = 0; i < tts_backends.size(); ++i) {
            if (tts_backends[i] != cur_backend) continue;
            for (const auto& [value, label] : backend_voices[i]) {
                voice_values.push_back(value);
                voice_labels.push_back(label);
            }
        }
        // 当前 voice 不属于该 provider 的可选值（如切换 provider 后的遗留值）→ 退回 provider 默认音色
        std::string effective_voice = cur_voice;
        if (std::find(voice_values.begin(), voice_values.end(), effective_voice) ==
            voice_values.end()) {
            const auto prov_it = config.tts.tts_providers.find(cur_backend);
            if (prov_it != config.tts.tts_providers.end()) {
                effective_voice = prov_it->second.default_voice.empty()
                    ? prov_it->second.preset : prov_it->second.default_voice;
            }
        }
        // 切换 provider 时给目标 provider 选一个合法音色：当前值不在其列表则用其默认/首个音色
        auto voice_for_backend = [tts_backends, backend_voices,
                                  cur_voice, &config](int idx) -> std::string {
            const auto& options = backend_voices[idx];
            if (options.empty()) return cur_voice;
            for (const auto& [value, label] : options) {
                if (value == cur_voice) return cur_voice;
            }
            const auto prov_it = config.tts.tts_providers.find(tts_backends[idx]);
            if (prov_it != config.tts.tts_providers.end()) {
                const std::string& pref = prov_it->second.default_voice.empty()
                    ? prov_it->second.preset : prov_it->second.default_voice;
                for (const auto& [value, label] : options) {
                    if (value == pref && !pref.empty()) return pref;
                }
            }
            return options.front().first;
        };
        auto apply_tts = [role_id](const std::string& backend, const std::string& voice) {
            RoleConfigManager::SaveTtsVoice(role_id, voice, backend);
            RoleConfigManager::HotSwitchTtsVoice(role_id, voice, backend);
        };
        const std::string provider_title = L.Get("tts_provider_label");
        const std::string voice_title = L.Get("tts_voice_label");
        const std::string none_label = L.Get("tts_voice_none");
        panel.SetPopupSelector("tts", "\xF0\x9F\x94\x8A",  // 🔊
            [tts_backends, backend_voices, cur_backend, effective_voice,
             voice_values, voice_labels, voice_for_backend, apply_tts,
             provider_title, voice_title, none_label, &panel]() {
                media_engine::Text::Colored(media_engine::Colors::Gray55,
                    provider_title.c_str());
                for (size_t i = 0; i < tts_backends.size(); ++i) {
                    const std::string& backend = tts_backends[i];
                    const bool has_voices = !backend_voices[i].empty();
                    const std::string row = has_voices ? backend + " ›" : backend;  // › = 点开音色列表
                    if (media_engine::ImGuiWidget::Selectable(row.c_str(),
                                                              backend == cur_backend,
                                                              0.0f,
                                                              /*keep_popup_open=*/has_voices)) {
                        if (backend == cur_backend) continue;
                        apply_tts(backend, voice_for_backend(static_cast<int>(i)));
                        media_engine::Popup::CloseCurrentPopup();
                        if (has_voices) {
                            // 内容多出音色列表：下一帧重开弹层按新高度重新定位
                            panel.RequestPopupReopen("tts");
                        }
                    }
                }
                if (!voice_values.empty()) {
                    media_engine::ImGuiWidget::Separator();
                    media_engine::Text::Colored(media_engine::Colors::Gray55,
                        voice_title.c_str());
                    if (auto _list = media_engine::ScopedChild(
                            "##tts_voice_scroll", 240.0f, 200.0f, 0,
                            media_engine::ImGuiWindowFlags_AlwaysVerticalScrollbar)) {
                        for (size_t i = 0; i < voice_values.size(); ++i) {
                            if (media_engine::ImGuiWidget::Selectable(
                                    voice_labels[i].c_str(),
                                    voice_values[i] == effective_voice)) {
                                apply_tts(cur_backend, voice_values[i]);
                                media_engine::Popup::CloseCurrentPopup();
                            }
                        }
                        if (media_engine::ImGuiWidget::Selectable(
                                none_label.c_str(), effective_voice == "none")) {
                            apply_tts(cur_backend, "none");
                            media_engine::Popup::CloseCurrentPopup();
                        }
                    }
                }
            }, icon_chip_w("\xF0\x9F\x94\x8A"));

        // ── 随机 lvdou 音色（🎲 动作按钮，紧随 TTS 图标）：随机挑一个变声预设写回 role ──
        {
            std::vector<std::string> lvdou_presets;
            for (const auto& id : LvdouPresetIds()) {
                if (id != "random") lvdou_presets.push_back(id);   // 随机按钮自己就是随机，不再套 random
            }
            panel.SetActionButton("tts_random", "\xF0\x9F\x8E\xB2",  // 🎲
                [role_id, lvdou_presets]() {
                    if (lvdou_presets.empty()) return;
                    static std::mt19937 rng(std::random_device{}());
                    const std::string& voice = lvdou_presets[rng() % lvdou_presets.size()];
                    RoleConfigManager::SaveTtsVoice(role_id, voice, "lvdou");
                    RoleConfigManager::HotSwitchTtsVoice(role_id, voice, "lvdou");
                }, icon_chip_w("\xF0\x9F\x8E\xB2"));
        }

        // ── TTS 风格（图标弹层，仅 lvdou 后端生效）：正常朗读 / 唱歌 / 说唱 ──
        static const char* kTtsStyles[] = {"", "sing", "rap"};
        static const char* kTtsStyleIcons[] = {
            "\xF0\x9F\x8E\xB5",   // 🎵 正常朗读
            "\xF0\x9F\x8E\xB6",   // 🎶 唱歌
            "\xF0\x9F\x8E\x99"};  // 🎙 说唱
        const std::string cur_style = role_tts ? role_tts->style : std::string();
        int style_sel = 0;
        for (int i = 0; i < 3; ++i) {
            if (cur_style == kTtsStyles[i]) { style_sel = i; break; }
        }
        const std::vector<std::string> style_labels = {
            L.Get("tts_style_normal"), L.Get("tts_style_sing"), L.Get("tts_style_rap")};
        panel.SetPopupSelector("tts_style", kTtsStyleIcons[style_sel],
            [style_labels, style_sel, role_id]() {
                for (int i = 0; i < 3; ++i) {
                    if (media_engine::ImGuiWidget::Selectable(style_labels[i].c_str(),
                                                              i == style_sel)) {
                        RoleConfigManager::SaveTtsStyle(role_id, kTtsStyles[i]);
                        RoleConfigManager::HotSwitchTtsStyle(role_id, kTtsStyles[i]);
                        media_engine::Popup::CloseCurrentPopup();
                    }
                }
            }, icon_chip_w(kTtsStyleIcons[style_sel]));
    }
}

}  // namespace

void ChatWindow::RenderChatView(int cont_x, int cont_y, int cont_w, int cont_h) {
    auto& L = I18n::Instance();
    auto Lc = LayoutConfig{};

    // 右侧角色面板 (展开或折叠手柄)
    if (right_panel_open_) {
        int rp_w = static_cast<int>(static_cast<float>(cont_x + cont_w) * Lc.right_panel_ratio);
        RenderRightPanel(cont_x + cont_w - rp_w, rp_w, cont_y, cont_h);
        cont_w -= rp_w;
    } else {
        float hx = static_cast<float>(cont_x + cont_w) - 10.0f;
        float hy = static_cast<float>(cont_y + cont_h / 2) - 16.0f;
        media_engine::DrawList::RoundRect(hx, hy, 10.0f, 32.0f, Lc.rounding_small,
            media_engine::Colors::CreamBorder);
        if (media_engine::ImGuiWidget::IconButton("right_panel_restore", "\xe2\x97\x80",  // ◀
                hx, hy, 10.0f,
                media_engine::Colors::CreamBorder,
                media_engine::Colors::Gray55, 3.0f)) {
            right_panel_open_ = true;
        }
    }

    // PanelContainer 统一容器 (白色圆角卡 + 标题 + FrameBorder)
    PanelContainer f(cont_x, cont_y, cont_w, cont_h, L.Get("view_chat").c_str());

    // 消息 + 输入区域 (在 f.a 内定位；输入框贴底，仅留 8px)
    float inner_x = f.a.x + 4.0f;
    float inner_y = f.a.y;
    float inner_w = f.a.w - 4.0f;
    float inner_h = f.a.h - 8.0f;
    float input_h = Lc.input_area_height;
    float msg_h = inner_h - input_h - 4.0f;

    d_->chat_panel->SetPixelRect(inner_x, inner_y, inner_w, msg_h);
    d_->input_panel->SetPixelRect(inner_x, inner_y + msg_h + 4.0f, inner_w - 6.0f, input_h);

    RenderChatContent();
}

void ChatWindow::UpdateLayout(int main_w, int main_h) {
    if (main_w == prev_layout_w_ && main_h == prev_layout_h_) return;
    prev_layout_w_ = main_w;
    prev_layout_h_ = main_h;

    auto Lc = LayoutConfig{};
    float input_pct_h = Lc.input_area_height / static_cast<float>(main_h) * 100.0f;
    float content_pct_h = 100.0f - input_pct_h;

    d_->chat_panel->SetRoot(main_w, main_h);
    d_->chat_panel->SetPosition(0, 0, 100, content_pct_h);
    d_->input_panel->SetRoot(main_w, main_h);
    d_->input_panel->SetPosition(0, 100 - input_pct_h, 100, input_pct_h);
}

void ChatWindow::RenderChatContent() {
    auto& engine = AgentEngine::GetInstance();
    std::string sid = SpriteManager::GetInstance().GetFocusedSession();
    auto snap = sid.empty() ? engine.GetFocusedSessionSnapshot()
                            : engine.GetSessionSnapshot(sid);
    const RenderSnapshot snapshot = snap.value_or(RenderSnapshot{});
    d_->chat_panel->SetSnapshot(snapshot);

    std::string sprite_name = SpriteManager::GetInstance().GetFocusedSpriteName();
    if (!sprite_name.empty()) d_->chat_panel->SetAssistantRoleName(sprite_name);

    // 输入行选择器：模型+推理等级 / 权限模式 / TTS（随当前会话快照刷新；选中当帧回调）
    UpdateInputSelectors(*d_->input_panel, snapshot, snapshot.session_id);

    // 发送按钮文案跟随当前语言（底部 En/Ch 切换后即时生效）
    d_->input_panel->SetSendLabel(I18n::Instance().Get("btn_send"));

    // 流式 tok/s：显示在按钮行左右两组之间居中
    std::string status;
    if (snapshot.streaming_token_speed > 0.0f) {
        status = std::to_string(static_cast<int>(snapshot.streaming_token_speed + 0.5f)) +
                 " tok/s";
    }
    d_->input_panel->SetStatusText(status);

    d_->chat_panel->Render(media_engine::RenderContext{});
    d_->input_panel->Render(media_engine::RenderContext{});
}

void ChatWindow::RenderRightPanel(int panel_x, int panel_w, int panel_y, int panel_h) {
    auto& L = I18n::Instance();
    float sm = Spacing();
    float x = static_cast<float>(panel_x);
    float y = static_cast<float>(panel_y);
    float h = static_cast<float>(panel_h);

    float tog_x = x - 14.0f;
    float tog_y = y + h / 2.0f - 20.0f;
    if (media_engine::ImGuiWidget::IconButton("right_panel_toggle", "\xe2\x96\xb6",  // ▶
            tog_x, tog_y, 14.0f,
            media_engine::Colors::CreamBorder,
            media_engine::Colors::Gray55, 2.0f)) {
        right_panel_open_ = false;
    }

    media_engine::DrawList::RoundRect(x, y, static_cast<float>(panel_w), h, 0,
        media_engine::Colors::CreamLight);
    media_engine::DrawList::RoundRect(x, y + 3.0f, 2.0f, h - 3.0f, 0,
        media_engine::Colors::OrangeWarm);
    media_engine::DrawList::RoundRect(x + 1, y + 3.0f, 1.0f, h - 3.0f, 0,
        media_engine::Colors::CreamBorder);

    float cx = x + static_cast<float>(panel_w) - 14.0f;
    media_engine::DrawList::CircleFilled(cx, y + 12.0f, 5.0f, media_engine::Colors::OrangeLight);
    media_engine::DrawList::CircleFilled(cx, y + 12.0f, 3.0f, media_engine::Colors::OrangeWarm);

    media_engine::Layout::SetCursorScreenPos(x + 8.0f, y + 8.0f);
    auto _panel = media_engine::ScopedChild(
        "role_panel", static_cast<float>(panel_w) - 7.0f, h - 30.0f);

    {
        media_engine::DrawList::RoundRect(x + 8.0f, 22.0f, 3.0f, 12.0f, 1.5f,
            media_engine::Colors::Orange);
        media_engine::Layout::Dummy(8, 0);
        media_engine::Layout::SameLine();
        media_engine::Text::Colored(media_engine::Colors::OrangeWarm,
            L.Get("role_panel_header").c_str());
    }
    media_engine::DrawList::RoundRect(x + 12.0f, 40.0f,
        static_cast<float>(panel_w) - 24.0f, 1.0f, 0, media_engine::Colors::CreamBorder);
    media_engine::Layout::Dummy(0, 4.0f * sm);

    auto& sprites = SpriteManager::GetInstance().GetAll();
    std::string focused_sid = SpriteManager::GetInstance().GetFocusedSession();
    float card_w = static_cast<float>(panel_w) - 20.0f;

    auto _spacing = media_engine::ScopedStyleVar::ItemSpacing(4.0f, 2.0f);

    for (auto& s : sprites) {
        bool focused = (s->GetSessionId() == focused_sid);
        float cx2, cy;
        media_engine::Layout::GetCursorScreenPos(&cx2, &cy);

        if (media_engine::ImGuiWidget::InvisibleButton(
                ("card_" + s->GetSessionId()).c_str(), card_w, 64.0f))
            SpriteManager::GetInstance().SetFocusedSession(s->GetSessionId());

        bool hov = media_engine::ImGuiWidget::IsItemHovered();
        FocusCard(cx2, cy, card_w, 64.0f, focused, hov);

        float thumb_x = cx2 + 8.0f;
        float thumb_y = cy + 8.0f;
        std::string tex_path = s->GetSpritesheetPath();
        if (!tex_path.empty()) {
            auto it = d_->thumbnails.find(tex_path);
            if (it == d_->thumbnails.end()) {
                auto tex = std::make_unique<media_engine::Texture>(
                    *d_->window, tex_path);
                if (tex->GetOriginWidth() > 0 && tex->GetOriginHeight() > 0)
                    it = d_->thumbnails.emplace(tex_path, std::move(tex)).first;
            }
            if (it != d_->thumbnails.end() && it->second)
                it->second->DrawImGui(thumb_x, thumb_y, 48.0f, 48.0f,
                    0.0f, 0.0f, 1.0f / 8.0f, 1.0f / 9.0f);
        }

        media_engine::DrawList::Text(cx2 + 64.0f, cy + 24.0f,
            focused ? media_engine::Colors::AccentDeep
                    : hov ? media_engine::Colors::Accent
                    : media_engine::Colors::Ink,
            s->GetName().c_str());

        media_engine::Layout::Dummy(0, 0);
    }
}

} // namespace prosophor
