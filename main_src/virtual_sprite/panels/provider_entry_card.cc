#include <algorithm>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

#include "common/i18n.h"
#include "network/curl_client.h"
#include "virtual_sprite/panels/provider_entry_card.h"
#include "virtual_sprite/panels/panel_helpers.h"
#include "virtual_sprite/panels/model_card.h"
#include "virtual_sprite/layout_config.h"

namespace prosophor {

namespace {

bool EndsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// 可用模型列表接口：按 provider 类型从 base_url 推出
//   openai:    .../chat/completions → .../models（Bearer）
//   anthropic: .../messages         → .../models（x-api-key + anthropic-version）
//   ollama:    .../api/chat         → .../api/tags
std::string ModelsEndpoint(const std::string& provider_name, std::string base_url) {
    while (!base_url.empty() && base_url.back() == '/') base_url.pop_back();
    if (provider_name == "ollama" || EndsWith(base_url, "/api/chat")) {
        if (EndsWith(base_url, "/api/chat")) {
            base_url.resize(base_url.size() - std::string("/api/chat").size());
        }
        return base_url + "/api/tags";
    }
    if (EndsWith(base_url, "/chat/completions")) {
        base_url.resize(base_url.size() - std::string("/chat/completions").size());
    } else if (EndsWith(base_url, "/messages")) {
        base_url.resize(base_url.size() - std::string("/messages").size());
    }
    if (!EndsWith(base_url, "/models")) base_url += "/models";
    return base_url;
}

std::vector<std::string> ParseModelIds(const std::string& body) {
    std::vector<std::string> ids;
    auto push = [&ids](const std::string& id) {
        if (!id.empty() && std::find(ids.begin(), ids.end(), id) == ids.end()) {
            ids.push_back(id);
        }
    };
    try {
        const auto j = nlohmann::json::parse(body);
        if (j.contains("data") && j["data"].is_array()) {   // OpenAI / Anthropic
            for (const auto& item : j["data"]) {
                if (item.is_object()) push(item.value("id", std::string("")));
                else if (item.is_string()) push(item.get<std::string>());
            }
        }
        if (j.contains("models") && j["models"].is_array()) {  // Ollama / 其它
            for (const auto& item : j["models"]) {
                if (item.is_object()) {
                    push(item.value("name", item.value("id", item.value("model", std::string("")))));
                } else if (item.is_string()) {
                    push(item.get<std::string>());
                }
            }
        }
    } catch (...) {}
    return ids;
}

struct ModelFetchState {
    bool loading = false;
    std::string error;
    std::vector<std::string> models;
};

/// 可用模型列表拉取：后台线程请求 + 结果缓存（key = provider|base_url）
class ModelFetchPool {
public:
    static ModelFetchPool& Instance() {
        static ModelFetchPool pool;
        return pool;
    }

    ~ModelFetchPool() {
        for (auto& t : threads_) {
            if (t.joinable()) t.join();   // 退出前等在飞请求结束（超时上限 ~10s）
        }
    }

    void Start(const std::string& key, const std::string& provider_name,
               const std::string& base_url, const std::string& api_key) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            auto& state = states_[key];
            if (state.loading) return;   // 已有在飞请求
            state = ModelFetchState{};
            state.loading = true;
        }
        const std::string url = ModelsEndpoint(provider_name, base_url);
        threads_.emplace_back([this, key, provider_name, url, api_key]() {
            HttpRequest req;
            req.url = url;
            req.timeout_seconds = 10;
            HeaderList headers;
            if (provider_name == "anthropic") {
                headers.append(("x-api-key: " + api_key).c_str());
                headers.append("anthropic-version: 2023-06-01");
            } else if (!api_key.empty() && provider_name != "ollama") {
                headers.append(("Authorization: Bearer " + api_key).c_str());
            }
            req.headers = headers.get();
            const HttpResponse resp = HttpClient::Instance().Get(req);

            ModelFetchState result;
            if (!resp.success()) {
                result.error = !resp.error_msg.empty()
                    ? resp.error_msg
                    : ("HTTP " + std::to_string(resp.status_code));
            } else {
                result.models = ParseModelIds(resp.body);
                if (result.models.empty()) result.error = "no models in response";
            }
            std::lock_guard<std::mutex> lock(mutex_);
            states_[key] = std::move(result);
        });
    }

    bool Snapshot(const std::string& key, ModelFetchState& out) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = states_.find(key);
        if (it == states_.end()) return false;
        out = it->second;
        return true;
    }

private:
    std::mutex mutex_;
    std::unordered_map<std::string, ModelFetchState> states_;
    std::vector<std::thread> threads_;   // 仅 UI 线程 emplace；析构时 join
};

}  // namespace

std::unordered_map<size_t, bool> ProviderEntryCard::s_models_open;

ProviderEntryCard::ProviderEntryCard(LlmProviderEntryConfig& entry,
                                     const std::string& provider_name,
                                     size_t entry_idx,
                                     float width,
                                     float sm)
    : entry_(entry)
    , provider_name_(provider_name)
    , entry_idx_(entry_idx)
    , width_(width)
    , sm_(sm) {}

std::string ProviderEntryCard::Id(const char* suf) const {
    return "##pv_" + std::to_string(entry_idx_) + "_" + suf;
}

void ProviderEntryCard::RenderField(const char* label,
                                    float entry_fy, float entry_cx,
                                    float widget_w, float entry_lh,
                                    std::function<void(float)> widget_fn,
                                    float& next_fy)
{
    media_engine::Layout::SetCursorScreenPos(entry_cx + 8.0f, entry_fy);
    media_engine::Text::Colored(media_engine::Colors::Gray55, label);
    media_engine::Layout::SetCursorScreenPos(entry_cx + 120.0f, entry_fy);
    auto _fw = media_engine::ScopedItemWidth(widget_w);
    if (widget_fn) widget_fn(widget_w);
    next_fy = entry_fy + entry_lh;
}

void ProviderEntryCard::Render() {
    const auto entry_bg = media_engine::Colors::SurfaceCard;   // 每帧取色，跟随主题
    BorderedContainer _entry(
        ("##pv_entry_" + std::to_string(entry_idx_)).c_str(),
        width_, &entry_bg);

    float cw = media_engine::Layout::GetContentRegionAvailWidth();
    float widget_w = (cw - 120.0f) * 2.0f / 3.0f;

    float entryFY;
    media_engine::Layout::GetCursorScreenPos(nullptr, &entryFY);
    float entryCX;
    media_engine::Layout::GetCursorScreenPos(&entryCX, nullptr);
    auto Lc = LayoutConfig{};
    float entryLH = Lc.panel_widget_spacing * sm_;

    char buf[1024];
    RenderField("api_key", entryFY, entryCX, widget_w, entryLH,
        [&](float) {
            std::strncpy(buf, entry_.api_key.c_str(), sizeof(buf) - 1);
            buf[sizeof(buf) - 1] = 0;
            if (media_engine::ImGuiWidget::InputText(Id("ak").c_str(), buf, sizeof(buf)))
                entry_.api_key = buf;
        }, entryFY);
    RenderField("base_url", entryFY, entryCX, widget_w, entryLH,
        [&](float) {
            std::strncpy(buf, entry_.base_url.c_str(), sizeof(buf) - 1);
            buf[sizeof(buf) - 1] = 0;
            if (media_engine::ImGuiWidget::InputText(Id("url").c_str(), buf, sizeof(buf)))
                entry_.base_url = buf;
        }, entryFY);
    RenderField("timeout", entryFY, entryCX, widget_w, entryLH,
        [&](float) {
            media_engine::ImGuiWidget::InputInt(Id("to").c_str(), &entry_.timeout);
        }, entryFY);
    RenderField("thinking", entryFY, entryCX, widget_w, entryLH,
        [&](float) {
            media_engine::ImGuiWidget::Checkbox(Id("thk").c_str(), &entry_.thinking);
        }, entryFY);

    media_engine::Layout::Dummy(0, 4.0f * sm_);

    // ── Models section ──
    float mCW = cw - 8.0f;
    if (s_models_open.find(entry_idx_) == s_models_open.end())
        s_models_open[entry_idx_] = true;
    bool& m_open = s_models_open[entry_idx_];

    float sy;
    media_engine::Layout::GetCursorScreenPos(nullptr, &sy);
    float ty = sy + 2.0f * sm_;
    media_engine::Layout::SetCursorScreenPos(entryCX + 8.0f, ty);
    std::string arrow_str = m_open ? " -" : " +";
    media_engine::Text::Colored(media_engine::Colors::OrangeDeep,
        ("models" + arrow_str).c_str());

    media_engine::Layout::SetCursorScreenPos(entryCX + 8.0f, sy);
    if (media_engine::ImGuiWidget::InvisibleButton(
            ("##mdl_click_" + std::to_string(entry_idx_)).c_str(),
            cw - 8.0f, 20.0f * sm_))
        m_open = !m_open;

    if (m_open) {
        float model_x0 = entryCX + 8.0f;
        for (auto& [mk, mv] : entry_.models) {
            float cy;
            media_engine::Layout::GetCursorScreenPos(nullptr, &cy);
            media_engine::Layout::SetCursorScreenPos(model_x0, cy);
            ModelCard card(mv, entry_idx_, mk, mCW, sm_);
            card.Render();
        }

        auto& L = I18n::Instance();
        const bool can_fetch = !entry_.base_url.empty() && entry_.base_url != "local";
        const std::string fetch_key = provider_name_ + "|" + entry_.base_url;

        float btn_y;
        media_engine::Layout::GetCursorScreenPos(nullptr, &btn_y);
        const float add_x = entryCX + cw - 140.0f - 8.0f;
        if (can_fetch) {
            media_engine::Layout::SetCursorScreenPos(add_x - 140.0f - 8.0f, btn_y);
            if (media_engine::ImGuiWidget::Button(
                    (L.Get("providers_fetch_models") + "##" + std::to_string(entry_idx_)).c_str(),
                    140.0f, 0)) {
                ModelFetchPool::Instance().Start(fetch_key, provider_name_,
                                                 entry_.base_url, entry_.api_key);
            }
        }
        media_engine::Layout::SetCursorScreenPos(add_x, btn_y);
        if (media_engine::ImGuiWidget::Button(
                ("+ Add Model##" + std::to_string(entry_idx_)).c_str(), 140.0f, 0)) {
            int n = (int)entry_.models.size() + 1;
            std::string new_key = "new-model-" + std::to_string(n);
            while (entry_.models.count(new_key)) { ++n; new_key = "new-model-" + std::to_string(n); }
            ModelConfig mc;
            mc.name = new_key;
            mc.model = new_key;
            mc.input = {"text"};  // 视觉能力需用户显式勾选后才写入 input
            entry_.models[new_key] = mc;
        }

        // 拉取结果：加载中 / 失败提示 / 可用模型列表（点击一项加入 models）
        ModelFetchState fetch_state;
        if (can_fetch && ModelFetchPool::Instance().Snapshot(fetch_key, fetch_state)) {
            float state_y;
            media_engine::Layout::GetCursorScreenPos(nullptr, &state_y);
            media_engine::Layout::SetCursorScreenPos(entryCX + 8.0f, state_y);
            if (fetch_state.loading) {
                media_engine::Text::Colored(media_engine::Colors::Gray55,
                                            L.Get("providers_fetching_models").c_str());
            } else if (!fetch_state.error.empty()) {
                media_engine::Text::Colored(media_engine::Colors::DangerInk,
                    (L.Get("providers_fetch_failed") + " " + fetch_state.error).c_str());
            } else {
                media_engine::Text::Colored(media_engine::Colors::OrangeDeep,
                                            L.Get("providers_available_models").c_str());
                if (auto _list = media_engine::ScopedChild(
                        ("##pv_avail_" + std::to_string(entry_idx_)).c_str(),
                        cw - 16.0f, 140.0f * sm_, 0,
                        media_engine::ImGuiWindowFlags_AlwaysVerticalScrollbar)) {
                    for (const auto& model_id : fetch_state.models) {
                        bool exists = false;
                        for (const auto& [mk, mv] : entry_.models) {
                            if (mk == model_id || mv.model == model_id) { exists = true; break; }
                        }
                        std::string label = model_id + (exists ? "  ✓" : "");
                        if (media_engine::ImGuiWidget::Selectable(label.c_str()) && !exists) {
                            ModelConfig mc;
                            mc.name = model_id;
                            mc.model = model_id;
                            mc.input = {"text"};
                            entry_.models[model_id] = mc;
                        }
                    }
                }
            }
        }
    }
}

} // namespace prosophor
