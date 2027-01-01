#pragma once

#include <string>
#include <unordered_map>
#include "prosophor_core/public/config.h"
#include "media_engine/media_engine.h"

namespace prosophor {

class ProviderEntryCard {
public:
    ProviderEntryCard(LlmProviderEntryConfig& entry,
                      const std::string& provider_name,
                      size_t entry_idx,
                      float width,
                      float sm);

    void Render();

private:
    std::string Id(const char* suf) const;
    void RenderField(const char* label,
                     float entry_fy, float entry_cx, float widget_w, float entry_lh,
                     std::function<void(float)> widget_fn,
                     float& next_fy);

    LlmProviderEntryConfig& entry_;
    std::string provider_name_;   // anthropic / openai / ollama ...（决定拉取可用模型的协议）
    size_t entry_idx_;
    float width_;
    float sm_;

    static std::unordered_map<size_t, bool> s_models_open;
};

} // namespace prosophor
