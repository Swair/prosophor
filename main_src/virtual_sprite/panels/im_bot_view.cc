#include "virtual_sprite/chat_window.h"
#include "virtual_sprite/panels/panel_helpers.h"
#include "virtual_sprite/components/item_list.h"
#include "virtual_sprite/layout_config.h"
#include "prosophor_core/public/config.h"
#include "prosophor_core/public/im_bot.h"
#include "media_engine/media_engine.h"
#include "common/file_utils.h"
#include "common/i18n.h"
#include "common/log_wrapper.h"
#include "common/time_wrapper.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace prosophor {

namespace {

struct TranscriptEntry {
    std::string ts;
    std::string content;
    bool is_user = false;
};

std::vector<ImBotConfig> s_bots;          // 编辑草稿
std::vector<std::string> s_orig_ids;      // 扫描时的文件 id（改名/删除用）
std::vector<std::string> s_group_texts;   // 群白名单编辑文本
std::vector<std::string> s_role_ids;
bool s_scan = true;
int s_sel = 0;
bool s_params_expanded = false;  // 默认折叠；箭头手动展开，Save 后自动折叠
std::string s_pending_sel;

std::vector<TranscriptEntry> s_transcript;
std::string s_transcript_bot;
SteadyClock::TimePoint s_transcript_refresh = SteadyClock::Now();

std::string JoinGroupList(const std::vector<std::string>& groups) {
    std::string text;
    for (size_t i = 0; i < groups.size(); ++i) {
        if (i > 0) text += ",";
        text += groups[i];
    }
    return text;
}

std::vector<std::string> SplitGroupList(const std::string& text) {
    std::vector<std::string> groups;
    std::string current;
    for (char c : text) {
        if (c == ',' || c == ';' || c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!current.empty()) {
                groups.push_back(current);
                current.clear();
            }
        } else {
            current += c;
        }
    }
    if (!current.empty()) groups.push_back(current);
    return groups;
}

/// bot id 与 SanitizeIdentity 对齐：[a-z0-9_-]，大写自动转小写。
std::string SanitizeBotId(std::string id) {
    std::string out;
    for (unsigned char c : id) {
        if (c >= 'A' && c <= 'Z') {
            out += static_cast<char>(c - 'A' + 'a');
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                   c == '_' || c == '-') {
            out += static_cast<char>(c);
        } else if (c == ' ' || c == '.') {
            out += '-';
        }
    }
    if (out.empty()) out = "qq-bot";
    return out;
}

std::string TruncateUtf8(const std::string& s, size_t max_bytes) {
    if (s.size() <= max_bytes) return s;
    size_t cut = max_bytes;
    while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80) --cut;
    return s.substr(0, cut) + "…";
}

/// 聊天记录单行化（避免多行文本破卡片布局）。
std::string OneLine(std::string s, size_t max_bytes) {
    for (char& c : s) {
        if (c == '\n' || c == '\r' || c == '\t') c = ' ';
    }
    return TruncateUtf8(s, max_bytes);
}

void ScanBotRoles() {
    s_role_ids.clear();
    std::string roles_dir = (ProsophorConfig::BaseDir() / "roles").string();
    std::error_code ec;
    if (std::filesystem::is_directory(roles_dir, ec)) {
        for (const auto& entry : std::filesystem::directory_iterator(roles_dir, ec)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                s_role_ids.push_back(entry.path().stem().string());
            }
        }
    }
    std::sort(s_role_ids.begin(), s_role_ids.end());
    if (s_role_ids.empty()) s_role_ids.push_back("default");
}

void ScanBots() {
    s_bots = LoadImBots();
    s_orig_ids.clear();
    s_group_texts.clear();
    for (const auto& bot : s_bots) {
        s_orig_ids.push_back(bot.id);
        s_group_texts.push_back(JoinGroupList(bot.allowed_groups));
    }
    if (!s_bots.empty() && s_sel >= static_cast<int>(s_bots.size())) {
        s_sel = static_cast<int>(s_bots.size()) - 1;
    }

    ScanBotRoles();
    // bot 引用的角色即使文件缺失也保留在下拉里，避免保存时被静默改掉
    for (const auto& bot : s_bots) {
        if (!bot.role.empty() &&
            std::find(s_role_ids.begin(), s_role_ids.end(), bot.role) == s_role_ids.end()) {
            s_role_ids.push_back(bot.role);
        }
    }

    if (!s_pending_sel.empty()) {
        auto it = std::find(s_orig_ids.begin(), s_orig_ids.end(), s_pending_sel);
        if (it != s_orig_ids.end()) s_sel = static_cast<int>(it - s_orig_ids.begin());
        s_pending_sel.clear();
    }

    s_transcript_bot.clear();  // 强制下帧重读记录
    s_scan = false;
}

std::string NewBotId() {
    for (int i = 0; i < 1000; ++i) {
        std::string candidate = (i == 0) ? "qq-bot" : "qq-bot-" + std::to_string(i);
        if (std::filesystem::exists(ImBotsDir() / (candidate + ".json"))) continue;
        if (std::find(s_orig_ids.begin(), s_orig_ids.end(), candidate) != s_orig_ids.end())
            continue;
        return candidate;
    }
    return "qq-bot-" + std::to_string(
        static_cast<long long>(SteadyClock::Now().time_since_epoch().count()));
}

/// 读取 bot 单会话的聊天记录（sessions/{role}/im_bot_<id>/*.jsonl）。
/// 兼容旧单 bot 数据：只有一个 bot 时并入 sessions/{role}/qq_group_* 记录。
std::vector<TranscriptEntry> LoadTranscript(const std::string& bot_id,
                                            bool include_legacy) {
    std::vector<TranscriptEntry> entries;
    const auto sessions_dir = ProsophorConfig::BaseDir() / "sessions";
    std::error_code ec;
    if (!std::filesystem::is_directory(sessions_dir, ec)) return entries;

    const std::string bot_owner = "im_bot_" + bot_id;
    for (const auto& role_entry : std::filesystem::directory_iterator(sessions_dir, ec)) {
        if (!role_entry.is_directory()) continue;
        for (const auto& owner_entry :
             std::filesystem::directory_iterator(role_entry.path(), ec)) {
            if (!owner_entry.is_directory()) continue;
            const std::string owner = owner_entry.path().filename().string();
            const bool matches =
                owner == bot_owner ||
                (include_legacy && owner.rfind("qq_group_", 0) == 0);
            if (!matches) continue;

            auto files = ListDir(owner_entry.path().string(), ".jsonl");
            std::sort(files.begin(), files.end());
            for (const auto& file : files) {
                auto content = ReadFile(owner_entry.path().string() + "/" + file);
                if (!content) continue;
                size_t pos = 0;
                while (pos < content->size()) {
                    size_t eol = content->find('\n', pos);
                    if (eol == std::string::npos) eol = content->size();
                    const std::string line = content->substr(pos, eol - pos);
                    pos = eol + 1;
                    if (line.empty()) continue;
                    auto json = nlohmann::json::parse(line, nullptr, false);
                    if (json.is_discarded() || !json.is_object()) continue;
                    const std::string role = json.value("role", "");
                    if (role != "user" && role != "assistant") continue;  // 跳过 tool 行
                    std::string text = json.value("content", "");
                    if (text.empty()) continue;
                    TranscriptEntry entry;
                    entry.ts = json.value("ts", "");
                    entry.content = std::move(text);
                    entry.is_user = (role == "user");
                    entries.push_back(std::move(entry));
                }
            }
        }
    }

    std::sort(entries.begin(), entries.end(),
              [](const TranscriptEntry& a, const TranscriptEntry& b) {
                  return a.ts > b.ts;  // 最新在前
              });
    if (entries.size() > 200) entries.resize(200);
    return entries;
}

}  // namespace

void ChatWindow::RenderImBotView(int cont_x, int cont_y, int cont_w, int cont_h) {
    auto Lc = LayoutConfig{};
    auto& L = I18n::Instance();
    PanelContainer pf(cont_x, cont_y, cont_w, cont_h, L.Get("view_im_bots").c_str());

    float s = Spacing();
    if (s_scan) ScanBots();
    if (!s_bots.empty() && s_sel >= static_cast<int>(s_bots.size())) s_sel = 0;

    float btn_h = 30.0f;
    float gap = 12.0f;
    float left_w = Lc.panel_left_list_w;
    auto sv = SplitPanel(pf.a, left_w, btn_h, gap);

    // ── Left: bot list ──
    {
        media_engine::Layout::SetCursorScreenPos(sv.left_x, sv.left_y);
        auto _l = media_engine::ScopedChild("imb_list", sv.left_w, sv.inner_h, 0,
            media_engine::ImGuiWindowFlags_AlwaysVerticalScrollbar);

        if (s_bots.empty()) {
            media_engine::Text::Colored(media_engine::Colors::Gray55,
                                        L.Get("panel_no_data").c_str());
        } else {
            ItemList list(sv.left_x, sv.left_y, sv.left_w, s);
            for (size_t i = 0; i < s_bots.size(); ++i) {
                std::string label = s_bots[i].name.empty() ? s_bots[i].id : s_bots[i].name;
                if (ImBotManager::GetInstance().IsRunning(s_orig_ids[i])) {
                    label += "  \xe2\x97\x8f";  // ●
                }
                const std::string id = "imb_" + s_orig_ids[i] + "_" + std::to_string(i);
                if (list.Item(id.c_str(), label.c_str(),
                              static_cast<int>(i) == s_sel)) {
                    s_sel = static_cast<int>(i);
                }
            }
        }
    }

    sv.DrawDivider();

    // ── Right: params + chat history ──
    {
        media_engine::Layout::SetCursorScreenPos(sv.right_x, sv.right_y);
        auto _r = media_engine::ScopedChild("imb_cfg", sv.right_w, sv.inner_h, 0,
            media_engine::ImGuiWindowFlags_AlwaysVerticalScrollbar);

        if (s_bots.empty()) {
            media_engine::Text::Colored(media_engine::Colors::Gray55,
                                        L.Get("panel_no_data").c_str());
        } else {
            ImBotConfig& bot = s_bots[s_sel];
            const std::string orig_id = s_orig_ids[s_sel];

            if (s_transcript_bot != orig_id ||
                SteadyClock::ElapsedMillis(s_transcript_refresh) > 2000) {
                s_transcript = LoadTranscript(orig_id, s_bots.size() == 1);
                s_transcript_bot = orig_id;
                s_transcript_refresh = SteadyClock::Now();
            }

            float cx = sv.right_x;
            float cw = sv.right_w - Lc.section_card_right_margin +
                       Lc.split_right_child_wextra;
            float cX = 0.0f;
            float cY = 0.0f;
            media_engine::Layout::GetCursorScreenPos(&cX, &cY);
            cY += 6.0f * s;
            float next_card_y = cY;

            // ── Bot parameters（可折叠；Save 后自动折叠）──
            {
                const std::string title = bot.name.empty() ? bot.id : bot.name;
                const std::string header = title + " · " + L.Get("im_bot_params");
                const float header_h = 24.0f * s;

                media_engine::Layout::SetCursorScreenPos(cx, next_card_y);
                if (media_engine::ImGuiWidget::InvisibleButton("imb_params_toggle",
                                                               cw, header_h)) {
                    s_params_expanded = !s_params_expanded;
                }
                const bool header_hovered = media_engine::ImGuiWidget::IsItemHovered();
                if (header_hovered) {
                    media_engine::DrawList::RoundRect(cx, next_card_y, cw, header_h, 4.0f,
                        media_engine::Colors::OrangeLightest);
                }
                const float text_oy = (header_h - Lc.sb_text_h) * 0.5f;
                const auto arrow_color = header_hovered
                                             ? media_engine::Colors::OrangeDeep
                                             : media_engine::Colors::Orange;
                const char* arrow = s_params_expanded ? "\xe2\x96\xbe"   // ▾
                                                      : "\xe2\x96\xb8";  // ▸
                media_engine::DrawList::Text(cx + Lc.label_row_pad,
                                             next_card_y + text_oy,
                                             arrow_color, arrow);
                media_engine::DrawList::Text(cx + Lc.label_row_pad + 20.0f * s,
                                             next_card_y + text_oy,
                                             header_hovered
                                                 ? media_engine::Colors::OrangeDeep
                                                 : media_engine::Colors::Gray55,
                                             header.c_str());

                next_card_y += header_h + 4.0f * s;

                if (s_params_expanded) {
                Card card(cx, next_card_y, cw, nullptr, s);

                card.Field("id", [&]() {
                    char buf[64];
                    std::strncpy(buf, bot.id.c_str(), sizeof(buf) - 1);
                    buf[sizeof(buf) - 1] = '\0';
                    float input_w = std::max(120.0f, ((cx + cw) - card.WidgetX()) * 0.5f);
                    auto _w = media_engine::ScopedItemWidth(input_w);
                    if (media_engine::ImGuiWidget::InputText("##imb_id", buf, sizeof(buf))) {
                        bot.id = SanitizeBotId(buf);
                    }
                });

                card.Field(L.Get("im_bot_name").c_str(), [&]() {
                    char buf[128];
                    std::strncpy(buf, bot.name.c_str(), sizeof(buf) - 1);
                    buf[sizeof(buf) - 1] = '\0';
                    float input_w = std::max(120.0f, ((cx + cw) - card.WidgetX()) * 0.5f);
                    auto _w = media_engine::ScopedItemWidth(input_w);
                    if (media_engine::ImGuiWidget::InputText("##imb_name", buf, sizeof(buf))) {
                        bot.name = buf;
                    }
                });

                card.Field(L.Get("im_bot_type").c_str(), [&]() {
                    const char* type_values[] = {"qq", "feishu"};
                    const char* type_labels[] = {
                        L.Get("im_bot_type_qq").c_str(),
                        L.Get("im_bot_type_feishu").c_str()
                    };
                    int type_idx = (bot.type == "feishu") ? 1 : 0;
                    float input_w = std::max(120.0f, ((cx + cw) - card.WidgetX()) * 0.5f);
                    auto _w = media_engine::ScopedItemWidth(input_w);
                    if (media_engine::ImGuiWidget::Combo("##imb_type", &type_idx,
                                                         type_labels, 2)) {
                        bot.type = type_values[type_idx];
                    }
                });

                card.Field(L.Get("im_bot_enabled").c_str(), [&]() {
                    media_engine::ImGuiWidget::Checkbox("##imb_enabled", &bot.enabled);
                });

                card.Field(L.Get("im_bot_app_id").c_str(), [&]() {
                    char buf[128];
                    std::strncpy(buf, bot.app_id.c_str(), sizeof(buf) - 1);
                    buf[sizeof(buf) - 1] = '\0';
                    float input_w = std::max(120.0f, ((cx + cw) - card.WidgetX()) * 0.5f);
                    auto _w = media_engine::ScopedItemWidth(input_w);
                    if (media_engine::ImGuiWidget::InputText("##imb_appid", buf, sizeof(buf))) {
                        bot.app_id = buf;
                    }
                });

                card.Field(L.Get("im_bot_secret").c_str(), [&]() {
                    char buf[256];
                    std::strncpy(buf, bot.client_secret.c_str(), sizeof(buf) - 1);
                    buf[sizeof(buf) - 1] = '\0';
                    float input_w = std::max(120.0f, ((cx + cw) - card.WidgetX()) * 0.5f);
                    auto _w = media_engine::ScopedItemWidth(input_w);
                    if (media_engine::ImGuiWidget::InputText("##imb_secret", buf, sizeof(buf))) {
                        bot.client_secret = buf;
                    }
                });

                card.Field(L.Get("im_bot_role").c_str(), [&]() {
                    std::vector<const char*> items;
                    items.reserve(s_role_ids.size());
                    int idx = 0;
                    for (size_t i = 0; i < s_role_ids.size(); ++i) {
                        items.push_back(s_role_ids[i].c_str());
                        if (s_role_ids[i] == bot.role) idx = static_cast<int>(i);
                    }
                    float input_w = std::max(120.0f, ((cx + cw) - card.WidgetX()) * 0.5f);
                    auto _w = media_engine::ScopedItemWidth(input_w);
                    if (media_engine::ImGuiWidget::Combo("##imb_role", &idx, items.data(),
                                                         static_cast<int>(items.size()))) {
                        bot.role = s_role_ids[static_cast<size_t>(idx)];
                    }
                });

                card.Field(L.Get("im_bot_groups").c_str(), [&]() {
                    char buf[1024];
                    std::strncpy(buf, s_group_texts[s_sel].c_str(), sizeof(buf) - 1);
                    buf[sizeof(buf) - 1] = '\0';
                    float input_w = std::max(120.0f, ((cx + cw) - card.WidgetX()) - 24.0f);
                    auto _w = media_engine::ScopedItemWidth(input_w);
                    if (media_engine::ImGuiWidget::InputText("##imb_groups", buf, sizeof(buf))) {
                        s_group_texts[s_sel] = buf;
                    }
                });

                card.Field(L.Get("im_bot_status").c_str(), [&]() {
                    const bool running = ImBotManager::GetInstance().IsRunning(orig_id);
                    media_engine::Text::Colored(
                        running ? media_engine::Colors::GreenMid
                                : media_engine::Colors::Gray55,
                        L.Get(running ? "im_bot_running" : "im_bot_stopped").c_str());
                });

                next_card_y = card.BottomY() + 10.0f * s;
                }
            }

            // ── Chat history ──
            {
                Card hist(cx, next_card_y, cw, L.Get("im_bot_history").c_str(), s);
                if (s_transcript.empty()) {
                    media_engine::Layout::SetCursorScreenPos(hist.ContentX() + Lc.label_row_pad, hist.Y());
                    media_engine::Text::Colored(media_engine::Colors::Gray55,
                        L.Get("im_bot_history_empty").c_str());
                    hist.Advance(24.0f * s);
                } else {
                    for (const auto& entry : s_transcript) {
                        std::string head = entry.ts;
                        head += "  [";
                        head += L.Get(entry.is_user ? "im_user" : "im_assistant");
                        head += "]";
                        media_engine::Layout::SetCursorScreenPos(hist.ContentX() + Lc.label_row_pad, hist.Y());
                        media_engine::Text::Colored(media_engine::Colors::Gray55,
                                                    head.c_str());
                        hist.Advance(18.0f * s);

                        media_engine::Layout::SetCursorScreenPos(hist.ContentX() + Lc.label_row_pad, hist.Y());
                        media_engine::Text::Colored(
                            entry.is_user ? media_engine::Colors::Gray40
                                          : media_engine::Colors::OrangeDeep,
                            OneLine(entry.content, 160).c_str());
                        hist.Advance(22.0f * s);
                        hist.Advance(4.0f * s);
                    }
                }
            }
        }
    }

    // ── Bottom action bar ──
    float by = pf.a.y + pf.a.h - btn_h - 4.0f;
    float btn_w = Lc.panel_save_btn_w;
    float btn_d = Lc.panel_btn_gap;

    media_engine::Layout::SetCursorScreenPos(pf.a.x, by);
    if (media_engine::ImGuiWidget::Button(L.Get("btn_new_im_bot").c_str(),
                                          Lc.panel_left_list_w, 0)) {
        ImBotConfig bot;
        bot.id = NewBotId();
        bot.name = "QQ Bot";
        bot.type = "qq";
        bot.enabled = false;
        bot.role = "default";
        if (SaveImBot(bot)) {
            s_pending_sel = bot.id;
            s_params_expanded = true;  // 新建后展开，方便直接填参数
            s_scan = true;
        }
    }

    float bx = pf.a.x + pf.a.w - (btn_w * 3 + btn_d * 2) - Lc.panel_btn_right_gap;
    media_engine::Layout::SetCursorScreenPos(bx, by);
    if (media_engine::ImGuiWidget::Button(L.Get("btn_save").c_str(), btn_w, 0)) {
        for (size_t i = 0; i < s_bots.size(); ++i) {
            ImBotConfig& bot = s_bots[i];
            bot.id = SanitizeBotId(bot.id);
            if (bot.type.empty()) bot.type = "qq";
            bot.allowed_groups = SplitGroupList(s_group_texts[i]);
            if (bot.id != s_orig_ids[i]) {
                DeleteImBot(s_orig_ids[i]);
            }
            if (!SaveImBot(bot)) {
                LOG_WARN("ImBot view: failed to save bot '{}'", bot.id);
            }
        }
        ImBotManager::GetInstance().ReloadAll();
        s_params_expanded = false;  // 保存后自动折叠参数区
        s_scan = true;
    }
    media_engine::Layout::SameLine();
    media_engine::Layout::Dummy(btn_d, 0);
    media_engine::Layout::SameLine();
    if (!s_bots.empty() &&
        media_engine::ImGuiWidget::Button(L.Get("btn_delete").c_str(), btn_w, 0)) {
        DeleteImBot(s_orig_ids[s_sel]);
        ImBotManager::GetInstance().ReloadAll();
        s_sel = 0;
        s_scan = true;
    }
    media_engine::Layout::SameLine();
    media_engine::Layout::Dummy(btn_d, 0);
    media_engine::Layout::SameLine();
    if (media_engine::ImGuiWidget::Button(L.Get("nav_refresh").c_str(), btn_w, 0)) {
        s_scan = true;
    }
}

}  // namespace prosophor
