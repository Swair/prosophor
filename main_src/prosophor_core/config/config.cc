// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "config/config.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <regex>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

#include "common/constants.h"
#include "common/log_wrapper.h"
#include "common/file_utils.h"
#include "managers/agent_role_loader.h"
#include "platform/platform.h"

namespace prosophor {

std::string ProsophorConfig::config_path_override_;
ProsophorConfig* ProsophorConfig::instance_ = nullptr;

ProsophorConfig& ProsophorConfig::GetInstance() {
    static ProsophorConfig instance;
    static bool initialized = false;

    if (!initialized) {
        std::string config_path = DefaultConfigPath();
        CreateDefaultConfig(config_path);

        try {
            instance = LoadFromFile(config_path);
        } catch (const std::exception& e) {
            LOG_WARN("Failed to load config, using defaults: {}", e.what());
        }
        initialized = true;
    }

    return instance;
}

const ModelConfig& ProsophorConfig::GetModelConfig() const {
    // Load default role to get its provider and agent config
    std::string primary_role = default_role.empty() ? "default" : default_role[0];
    std::string role_path = "config/.prosophor/roles/" + primary_role + ".json";
    if (FileExists(role_path)) {
        auto& loader = AgentRoleLoader::GetInstance();
        try {
            AgentRole role = loader.LoadRole(role_path);
            // Find the agent config from the role's provider
            auto prov_it = llm_providers.find(role.provider_prot);
            if (prov_it != llm_providers.end()) {
                auto& agent_map = prov_it->second.model_configs;
                // Try 1: role.model as key (agent name)
                auto agent_it = agent_map.find(role.model);
                if (agent_it == agent_map.end()) {
                    // Try 2: provider_name/model_name key
                    std::string full_key = role.provider_prot + "/" + role.model;
                    agent_it = agent_map.find(full_key);
                }
                if (agent_it != agent_map.end()) {
                    return agent_it->second;
                }
                // Fall back to provider's default model
                return prov_it->second.GetDefaultModel();
            }
        } catch (const std::exception& e) {
            LOG_WARN("Failed to load default role '{}', using fallback: {}", primary_role, e.what());
        }
    }

    // Fallback: use first provider's default model
    if (!llm_providers.empty()) {
        return llm_providers.begin()->second.GetDefaultModel();
    }

    static ModelConfig fallback_model;
    return fallback_model;
}

const LlmProviderConfig& ProsophorConfig::GetProvider(const std::string& name) const {
    auto it = llm_providers.find(name);
    if (it != llm_providers.end()) {
        return it->second;
    }
    static LlmProviderConfig default_provider;
    return default_provider;
}

const ModelConfig& LlmProviderConfig::GetDefaultModel() const {
    if (model_configs.empty()) {
        static ModelConfig default_model;
        return default_model;
    }
    // Array format: use first model; object format: try "default" key first, then first entry
    auto it = model_configs.find("default");
    if (it != model_configs.end()) {
        return it->second;
    }
    return model_configs.begin()->second;
}

bool LlmProviderConfig::FindEntryForModel(const std::string& provider_name,
                                        const std::string& model,
                                        std::string& out_base_url,
                                        std::string& out_api_key,
                                        int& out_timeout) const {
    for (const auto& entry : entries) {
        auto it = entry.models.find(model);
        if (it == entry.models.end()) {
            // Also try searching by model name in agent.config.model
            for (const auto& [k, v] : entry.models) {
                if (v.model == model) {
                    it = entry.models.find(k);
                    break;
                }
            }
        }
        if (it != entry.models.end()) {
            out_base_url = entry.base_url;
            out_api_key = entry.api_key;
            out_timeout = entry.timeout;
            return true;
        }
    }
    // Fallback: search by full key provider_name/model
    std::string full_key = provider_name + "/" + model;
    auto model_it = model_configs.find(full_key);
    if (model_it != model_configs.end()) {
        // Find matching entry
        for (const auto& entry : entries) {
            for (const auto& [k, v] : entry.models) {
                if (v.model == model || k == model) {
                    out_base_url = entry.base_url;
                    out_api_key = entry.api_key;
                    out_timeout = entry.timeout;
                    return true;
                }
            }
        }
    }
    return false;
}

// Substitutes environment variables in the form ${VAR_NAME}
static std::string SubstituteEnvVars(const std::string& input) {
    static const std::regex env_re(R"(\$\{([^}]+)\})");
    std::string result;
    auto begin = std::sregex_iterator(input.begin(), input.end(), env_re);
    auto end = std::sregex_iterator();

    size_t last_pos = 0;
    for (auto it = begin; it != end; ++it) {
        auto& match = *it;
        result.append(input, last_pos, match.position() - last_pos);
        std::string var_name = match[1].str();
        const char* env_val = std::getenv(var_name.c_str());
        if (env_val) {
            result.append(env_val);
        }
        last_pos = match.position() + match.length();
    }
    result.append(input, last_pos, std::string::npos);
    return result;
}

// Strips comments and trailing commas from JSON5
static std::string StripJson5(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    size_t i = 0;
    const size_t len = input.size();

    while (i < len) {
        if (input[i] == '"') {
            out += '"';
            ++i;
            while (i < len && input[i] != '"') {
                if (input[i] == '\\' && i + 1 < len) {
                    out += input[i];
                    out += input[i + 1];
                    i += 2;
                } else {
                    out += input[i];
                    ++i;
                }
            }
            if (i < len) {
                out += '"';
                ++i;
            }
            continue;
        }

        if (i + 1 < len && input[i] == '/' && input[i + 1] == '/') {
            i += 2;
            while (i < len && input[i] != '\n') ++i;
            continue;
        }

        if (i + 1 < len && input[i] == '/' && input[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(input[i] == '*' && input[i + 1] == '/')) ++i;
            if (i + 1 < len) i += 2;
            continue;
        }

        out += input[i];
        ++i;
    }

    std::string result;
    result.reserve(out.size());
    for (size_t j = 0; j < out.size(); ++j) {
        if (out[j] == ',') {
            size_t k = j + 1;
            while (k < out.size() && (out[k] == ' ' || out[k] == '\t' ||
                                      out[k] == '\n' || out[k] == '\r')) {
                ++k;
            }
            if (k < out.size() && (out[k] == '}' || out[k] == ']')) {
                continue;
            }
        }
        result += out[j];
    }

    return result;
}

// Expands environment variables in JSON
static void ExpandEnvInJson(nlohmann::json& j) {
    if (j.is_string()) {
        auto& s = j.get_ref<std::string&>();
        if (s.find("${") != std::string::npos) {
            s = SubstituteEnvVars(s);
        }
    } else if (j.is_object()) {
        for (auto& [key, value] : j.items()) {
            ExpandEnvInJson(value);
        }
    } else if (j.is_array()) {
        for (auto& element : j) {
            ExpandEnvInJson(element);
        }
    }
}

ModelConfig ModelConfig::FromJson(const nlohmann::json& json) {
    ModelConfig config;
    config.name = json.value("name", "default");
    config.model = json.value("model", "claude-sonnet-4-6");
    config.temperature = json.value("temperature", kDefaultTemperature);
    config.max_tokens = json.value("max_tokens", json.value("maxTokens", kDefaultMaxTokens));
    config.context_window = json.value("context_window", json.value("contextWindow", kDefaultContextWindow));
    config.thinking = json.value("thinking", false);
    config.thinking_budget_tokens = json.value("thinking_budget_tokens", json.value("thinkingBudgetTokens", 4096));
    config.reasoning_effort = json.value("reasoning_effort", json.value("reasoningEffort", "medium"));
    config.use_tools = json.value("use_tools", json.value("useTools", true));
    config.enable_streaming = json.value("enable_streaming", json.value("enableStreaming", true));
    if (json.contains("input") && json["input"].is_array()) {
        std::vector<std::string> inputs;
        for (const auto& item : json["input"]) {
            if (item.is_string()) inputs.push_back(item.get<std::string>());
        }
        if (!inputs.empty()) config.input = std::move(inputs);
    }
    config.auto_compact = json.value("auto_compact", json.value("autoCompact", true));
    config.compact_max_messages = json.value("compact_max_messages", json.value("compactMaxMessages", kDefaultCompactMaxMessages));
    config.compact_keep_recent = json.value("compact_keep_recent", json.value("compactKeepRecent", kDefaultCompactKeepRecent));
    config.compact_max_tokens = json.value("compact_max_tokens", json.value("compactMaxTokens", kDefaultCompactMaxTokens));
    return config;
}

ModelCost ModelCost::FromJson(const nlohmann::json& json) {
    ModelCost c;
    c.input = json.value("input", 0.0);
    c.output = json.value("output", 0.0);
    c.cache_read = json.value("cacheRead", json.value("cache_read", 0.0));
    c.cache_write = json.value("cacheWrite", json.value("cache_write", 0.0));
    return c;
}

ModelDefinition ModelDefinition::FromJson(const nlohmann::json& json) {
    ModelDefinition m;
    m.id = json.value("id", "");
    m.name = json.value("name", "");
    m.reasoning = json.value("reasoning", false);
    m.input = json.value("input", std::vector<std::string>{"text"});
    if (json.contains("cost") && json["cost"].is_object()) {
        m.cost = ModelCost::FromJson(json["cost"]);
    }
    m.context_window = json.value("contextWindow", json.value("context_window", 0));
    m.max_tokens = json.value("maxTokens", json.value("max_tokens", 0));
    return m;
}

LlmProviderConfig LlmProviderConfig::FromJson(const nlohmann::json& json) {
    LlmProviderConfig config;
    config.enabled = json.value("enabled", true);
    config.api_key = json.value("api_key", json.value("apiKey", ""));
    config.base_url = json.value("base_url", json.value("baseUrl", ""));
    config.timeout = json.value("timeout", kDefaultProviderTimeoutSec);
    config.aidgen_cfg = AidGenModelConfig::FromJson(json);

    // Parse models — supports array (preferred) and object (legacy) formats
    const auto& models_json_key = json.contains("models") ? "models" : "model";
    if (json.contains(models_json_key)) {
        const auto& aj = json[models_json_key];
        if (aj.is_array()) {
            for (const auto& item : aj) {
                ModelConfig agent = ModelConfig::FromJson(item);
                if (!agent.model.empty()) {
                    config.model_configs[agent.model] = agent;
                }
            }
        } else if (aj.is_object()) {
            for (const auto& [key, value] : aj.items()) {
                ModelConfig agent = ModelConfig::FromJson(value);
                agent.name = key;
                if (json.contains("tools_use")) {
                    agent.use_tools = json.value("tools_use", true);
                }
                config.model_configs[key] = agent;
            }
        }
    }

    if (json.contains("models") && json["models"].is_array()) {
        for (const auto& m : json["models"]) {
            config.models.push_back(ModelDefinition::FromJson(m));
        }
    }
    return config;
}

AidGenModelConfig AidGenModelConfig::FromJson(const nlohmann::json& json) {
    AidGenModelConfig config;
    // 兼容旧的散列键：aidgen_config / aidgen_vl_config / aidgen_vit_backend
    config.config_file = Platform::NormalizePath(ExpandHome(
        json.value("config_file", json.value("aidgen_config", ""))));
    config.vl_config_file = Platform::NormalizePath(ExpandHome(
        json.value("vl_config_file", json.value("aidgen_vl_config", ""))));
    config.backend = json.value("backend", json.value("aidgen_backend", "auto"));
    config.vit_backend = json.value("vit_backend",
                                    json.value("aidgen_vit_backend", "auto"));
    config.auto_start = json.value("auto_start", true);

    // 提示词标记：模型定制时在此覆盖，缺省为 ChatML + Qwen-VL 视觉界标
    if (json.contains("chat_markers") && json["chat_markers"].is_object()) {
        const auto& markers = json["chat_markers"];
        config.im_start     = markers.value("im_start",     config.im_start);
        config.im_end       = markers.value("im_end",       config.im_end);
        config.vision_start = markers.value("vision_start", config.vision_start);
        config.vision_end   = markers.value("vision_end",   config.vision_end);
    }
    return config;
}

nlohmann::ordered_json AidGenModelConfig::ToJson() const {
    nlohmann::ordered_json j;
    j["config_file"] = config_file;
    j["backend"] = backend;
    j["auto_start"] = auto_start;
    j["vl_config_file"] = vl_config_file;
    j["vit_backend"] = vit_backend;
    j["chat_markers"] = {
        {"im_start", im_start}, {"im_end", im_end},
        {"vision_start", vision_start}, {"vision_end", vision_end},
    };
    return j;
}

LlamacppModelConfig LlamacppModelConfig::FromJson(const nlohmann::json& json) {
    LlamacppModelConfig config;
    config.model_path = Platform::NormalizePath(ExpandHome(json.value("model_path", "")));
    config.mmproj_path = Platform::NormalizePath(ExpandHome(json.value("mmproj_path", "")));
    config.port = json.value("port", 8080);
    // Backward compat: gpu_enable=true → -1, gpu_enable=false → 0; else use n_gpu_layers directly
    if (json.contains("gpu_enable")) {
        config.n_gpu_layers = json.value("gpu_enable", true) ? -1 : 0;
    } else {
        config.n_gpu_layers = json.value("n_gpu_layers", -1);
    }
    config.threads      = json.value("threads", json.value("n_threads", json.value("nThreads", 0)));
    config.auto_start = json.value("auto_start", json.value("autoStart", true));
    config.start_timeout_ms = json.value("start_timeout_ms", json.value("startTimeoutMs", 60000));
    config.server_path = json.value("server_path", json.value("serverPath", ""));
	    // Inference parameters
    config.context_window  = json.value("context_window", json.value("n_ctx", 32768));
    config.max_tokens = json.value("max_tokens", json.value("max_new_tokens", 2048));
    config.temperature   = json.value("temperature",    0.7f);
    config.top_p         = json.value("top_p",          0.95f);
    config.thinking_start = json.value("thinking_start",  "<|channel>");
    config.thinking_end   = json.value("thinking_end",    "<channel|");
    config.tool_call_start = json.value("tool_call_start", "<|tool_call>");
    config.tool_call_end   = json.value("tool_call_end",   "<tool_call|>");
    config.end_of_turn   = json.value("end_of_turn",   "<end_of_turn>");
    config.start_of_turn = json.value("start_of_turn", "<start_of_turn>");
    config.type_k = json.value("type_k", "q4_0");
    config.type_v = json.value("type_v", "q4_0");
    config.n_batch         = json.value("n_batch", 1024);
    config.n_ubatch        = json.value("n_ubatch", 512);
    config.n_threads_batch = json.value("n_threads_batch", 0);
    config.offload_kqv     = json.value("offload_kqv", true);
    config.flash_attn      = json.value("flash_attn", true);
    config.cpu_moe         = json.value("cpu_moe", false);
    config.no_mmap         = json.value("no_mmap", false);
    config.min_p           = json.value("min_p", 0.05f);
    config.seed            = json.value("seed", -1);
    return config;
}

nlohmann::ordered_json LlamacppModelConfig::ToJson() const {
    nlohmann::ordered_json j;
    j["model_path"] = model_path;
    j["mmproj_path"] = mmproj_path;
    j["n_gpu_layers"] = n_gpu_layers;
    j["threads"] = threads;
    j["auto_start"] = auto_start;
    j["context_window"] = context_window;
    j["max_tokens"] = max_tokens;
    j["temperature"] = temperature;
    j["top_p"] = top_p;
    j["type_k"] = type_k;
    j["type_v"] = type_v;
    j["n_batch"] = n_batch;
    j["n_ubatch"] = n_ubatch;
    j["offload_kqv"] = offload_kqv;
    j["flash_attn"] = flash_attn;
    j["cpu_moe"] = cpu_moe;
    j["no_mmap"] = no_mmap;
    j["min_p"] = min_p;
    j["seed"] = seed;
    j["thinking_start"] = thinking_start;
    j["thinking_end"] = thinking_end;
    j["end_of_turn"] = end_of_turn;
    j["start_of_turn"] = start_of_turn;
    j["tool_call_start"] = tool_call_start;
    j["tool_call_end"] = tool_call_end;
    return j;
}

CameraConfig CameraConfig::FromJson(const nlohmann::json& json) {
    CameraConfig config;
    config.device      = json.value("device", config.device);
    config.output_dir  = ExpandHome(json.value("output_dir", config.output_dir));
    config.interval_ms = json.value("interval_ms", config.interval_ms);
    config.perception_interval_ms =
        json.value("perception_interval_ms", config.perception_interval_ms);
    config.idle_interval_ms = json.value("idle_interval_ms", config.idle_interval_ms);
    config.timeout_ms  = json.value("timeout_ms", config.timeout_ms);
    config.keep_frames = json.value("keep_frames", config.keep_frames);
    return config;
}

MealConfig MealConfig::FromJson(const nlohmann::json& json) {
    MealConfig config;
    config.announce = json.value("announce", config.announce);
    if (json.contains("windows") && json["windows"].is_array()) {
        config.windows.clear();   // 配置给出的窗口整体替换默认三餐
        for (const auto& w : json["windows"]) {
            if (!w.is_object()) continue;
            MealWindowConfig window;
            window.name  = w.value("name", std::string(""));
            window.start = w.value("start", std::string(""));
            window.end   = w.value("end", std::string(""));
            config.windows.push_back(std::move(window));
        }
    }
    return config;
}

namespace {

// 读取字符串数组：非法/空项跳过；字段缺失或全空时保留默认值。
void ReadStringList(const nlohmann::json& json, const char* key,
                    std::vector<std::string>& out) {
    if (!json.contains(key) || !json[key].is_array()) return;
    std::vector<std::string> values;
    for (const auto& item : json[key]) {
        if (!item.is_string()) continue;
        std::string value = item.get<std::string>();
        if (!value.empty()) values.push_back(std::move(value));
    }
    if (!values.empty()) out = std::move(values);
}

}  // namespace

NutribotConfig NutribotConfig::FromJson(const nlohmann::json& json) {
    NutribotConfig config;
    config.member_store_dir = json.value("member_store_dir", config.member_store_dir);
    config.nutrition_file   = json.value("nutrition_file", config.nutrition_file);
    ReadStringList(json, "wake_words", config.wake_words);
    config.wake_ack_text = json.value("wake_ack_text", config.wake_ack_text);
    config.awake_window_ms = json.value("awake_window_ms", config.awake_window_ms);
    ReadStringList(json, "thinking_fillers", config.thinking_fillers);
    ReadStringList(json, "vision_fillers", config.vision_fillers);
    return config;
}

RobotControlConfig RobotControlConfig::FromJson(const nlohmann::json& json) {
    RobotControlConfig config;
    config.enabled            = json.value("control_enabled", config.enabled);
    config.base_url           = json.value("base_url", config.base_url);
    config.default_speed      = json.value("default_speed", config.default_speed);
    config.move_pulse_ms      = json.value("move_pulse_ms", config.move_pulse_ms);
    config.command_timeout_ms = json.value("command_timeout_ms", config.command_timeout_ms);
    return config;
}

nlohmann::ordered_json CameraConfig::ToJson() const {
    nlohmann::ordered_json json;
    json["device"] = device;
    json["output_dir"] = output_dir;
    json["interval_ms"] = interval_ms;
    json["perception_interval_ms"] = perception_interval_ms;
    json["idle_interval_ms"] = idle_interval_ms;
    json["timeout_ms"] = timeout_ms;
    json["keep_frames"] = keep_frames;
    return json;
}

nlohmann::ordered_json MealConfig::ToJson() const {
    nlohmann::ordered_json json;
    json["announce"] = announce;
    nlohmann::ordered_json windows_json = nlohmann::ordered_json::array();
    for (const auto& window : windows) {
        nlohmann::ordered_json window_json;
        window_json["name"] = window.name;
        window_json["start"] = window.start;
        window_json["end"] = window.end;
        windows_json.push_back(std::move(window_json));
    }
    json["windows"] = std::move(windows_json);
    return json;
}

nlohmann::ordered_json NutribotConfig::ToJson() const {
    nlohmann::ordered_json json;
    json["member_store_dir"] = member_store_dir;
    json["nutrition_file"] = nutrition_file;
    json["wake_words"] = wake_words;
    json["wake_ack_text"] = wake_ack_text;
    json["awake_window_ms"] = awake_window_ms;
    json["thinking_fillers"] = thinking_fillers;
    json["vision_fillers"] = vision_fillers;
    return json;
}

nlohmann::ordered_json RobotControlConfig::ToJson() const {
    nlohmann::ordered_json json;
    // FromJson 读 "control_enabled"，往返保持一致
    json["control_enabled"] = enabled;
    json["base_url"] = base_url;
    json["default_speed"] = default_speed;
    json["move_pulse_ms"] = move_pulse_ms;
    json["command_timeout_ms"] = command_timeout_ms;
    return json;
}

WebConfig WebConfig::FromJson(const nlohmann::json& json) {
    WebConfig config;
    config.enabled        = json.value("enabled", false);
    config.host           = json.value("host", "127.0.0.1");
    config.port           = json.value("port", 8787);
    config.web_root       = json.value("web_root", "");
    config.role           = json.value("role", "default");
    config.data_dir       = json.value("data_dir", "");
    config.token_ttl_hours = json.value("token_ttl_hours", 168);
    return config;
}

QqBotConfig QqBotConfig::FromJson(const nlohmann::json& json) {
    QqBotConfig config;
    config.enabled       = json.value("enabled", false);
    config.app_id        = json.value("app_id", "");
    config.client_secret = json.value("client_secret", "");
    config.role          = json.value("role", "default");
    if (json.contains("allowed_groups") && json["allowed_groups"].is_array()) {
        config.allowed_groups = json["allowed_groups"].get<std::vector<std::string>>();
    }
    return config;
}

BrowserConfig BrowserConfig::FromJson(const nlohmann::json& json) {
    BrowserConfig config;
    config.enabled            = json.value("enabled", config.enabled);
    config.visible            = json.value("visible", config.visible);
    config.port               = json.value("port", config.port);
    config.executable         = ExpandHome(json.value("executable", config.executable));
    config.profile_dir        = ExpandHome(json.value("profile_dir", config.profile_dir));
    config.screenshot_dir     = ExpandHome(json.value("screenshot_dir", config.screenshot_dir));
    config.max_content_length = json.value("max_content_length", config.max_content_length);
    return config;
}

DesktopConfig DesktopConfig::FromJson(const nlohmann::json& json) {
    DesktopConfig config;
    config.enabled          = json.value("enabled", config.enabled);
    config.screenshot_dir   = ExpandHome(json.value("screenshot_dir", config.screenshot_dir));
    config.max_image_width  = json.value("max_image_width", config.max_image_width);
    config.max_image_height = json.value("max_image_height", config.max_image_height);
    config.exclude_self_window =
        json.value("exclude_self_window", config.exclude_self_window);
    config.uia_timeout_seconds =
        json.value("uia_timeout_seconds", config.uia_timeout_seconds);
    return config;
}

ActiveTriggerConfig ActiveTriggerConfig::FromJson(const nlohmann::json& json) {
    ActiveTriggerConfig config;
    config.role = json.value("role", "");
    return config;
}

ToolConfig ToolConfig::FromJson(const nlohmann::json& json) {
    ToolConfig config;
    config.enabled = json.value("enabled", true);
    config.allowed_paths = json.value("allowed_paths", std::vector<std::string>{});
    config.denied_paths = json.value("denied_paths", std::vector<std::string>{});
    config.allowed_cmds = json.value("allowed_cmds", std::vector<std::string>{});
    config.denied_cmds = json.value("denied_cmds", std::vector<std::string>{});
    config.timeout = json.value("timeout", kDefaultToolTimeoutSec);
    return config;
}

SkillEntryConfig SkillEntryConfig::FromJson(const nlohmann::json& json) {
    SkillEntryConfig config;
    config.enabled = json.value("enabled", true);
    return config;
}

SkillsLoadConfig SkillsLoadConfig::FromJson(const nlohmann::json& json) {
    SkillsLoadConfig config;
    config.extra_dirs = json.value("extraDirs", std::vector<std::string>{});
    return config;
}

SkillsConfig SkillsConfig::FromJson(const nlohmann::json& json) {
    SkillsConfig config;
    config.path = json.value("path", "");
    config.auto_approve = json.value("auto_approve", json.value("autoApprove", std::vector<std::string>{}));
    if (json.contains("configs") && json["configs"].is_object()) {
        config.configs = json["configs"];
    }
    if (json.contains("load") && json["load"].is_object()) {
        config.load = SkillsLoadConfig::FromJson(json["load"]);
    }
    if (!config.path.empty() && config.load.extra_dirs.empty()) {
        config.load.extra_dirs.push_back(config.path);
    }
    if (json.contains("entries") && json["entries"].is_object()) {
        for (const auto& [key, value] : json["entries"].items()) {
            config.entries[key] = SkillEntryConfig::FromJson(value);
        }
    }
    return config;
}

ProsophorConfig ProsophorConfig::FromJson(const nlohmann::json& json) {
    nlohmann::json expanded = json;
    ExpandEnvInJson(expanded);

    ProsophorConfig config;
    config.log_level = expanded.value("log_level", expanded.value("logLevel", "info"));
    // Windows 下兼容 MSYS 风格路径（/e/ai_ws/... → E:\ai_ws\...）；空/未配置 = 默认 ~/.prosophor/log
    {
        std::string log_dir_value = ExpandHome(expanded.value("log_dir", config.log_dir));
        if (!log_dir_value.empty() && log_dir_value[0] != '~') {
            log_dir_value = Platform::NormalizePath(log_dir_value);
        }
        config.log_dir = log_dir_value;
    }
    // default_role can be string (backwards compat) or array of strings
    if (expanded.contains("default_role") && expanded["default_role"].is_array()) {
        config.default_role = expanded["default_role"].get<std::vector<std::string>>();
    } else {
        std::string single = expanded.value("default_role", expanded.value("defaultRole", "default"));
        config.default_role = {single};
    }
    config.enable_summary = expanded.value("enable_summary", false);
    config.sprite_assets_dir = ExpandHome(expanded.value("sprite_assets_dir", "~/.prosophor/assets"));
    config.workspace_path = ExpandHome(expanded.value("workspace_path", ""));
    config.font_scale = expanded.value("font_scale", ProsophorConfig::kFontScaleLarge);
    config.ui_theme = expanded.value("ui_theme", "modern");

    if (expanded.contains("llm_providers") && expanded["llm_providers"].is_object()) {
        for (const auto& [key, value] : expanded["llm_providers"].items()) {
            if (value.is_array()) {
                // Array format: keep all entries, key models by provider_name/model_name
                LlmProviderConfig merged_config;
                bool first = true;
                for (const auto& entry : value) {
                    LlmProviderConfig entry_config = LlmProviderConfig::FromJson(entry);

                    if (first) {
                        merged_config = entry_config;
                        first = false;
                    }

                    // For llamacpp — extract LlamacppModelConfig from model entries.
                    // MUST be after `merged_config = entry_config` so it doesn't get overwritten.
                    if (key == "llamacpp" && entry.contains("models")) {
                        bool entry_auto_start = entry.value("auto_start", true);
                        for (const auto& m : entry["models"]) {
                            auto lcfg = LlamacppModelConfig::FromJson(m);
                            lcfg.auto_start = (config.llamacpp_models.empty())
                                              ? entry_auto_start
                                              : false;
                            if (!lcfg.model_path.empty()) {
                                config.llamacpp_models.push_back(lcfg);
                                merged_config.llamacpp_cfg = lcfg;
                            }
                        }
                    }

                    // Store entry for lookup by FindEntryForModel
                    LlmProviderEntryConfig e;
                    e.api_key = entry_config.api_key;
                    e.base_url = entry_config.base_url;
                    e.timeout = entry_config.timeout;
                    e.models = entry_config.model_configs;
                    merged_config.entries.push_back(std::move(e));
                    // Key models as provider_name/model_name
                    for (auto& [model_name, model_config] : entry_config.model_configs) {
                        std::string model_key = key + "/" + model_config.model;
                        merged_config.model_configs[model_key] = model_config;
                    }
                    // Merge models
                    for (auto& model : entry_config.models) {
                        merged_config.models.push_back(model);
                    }
                }
                config.llm_providers[key] = merged_config;
            } else {
                // Object format: use directly
                config.llm_providers[key] = LlmProviderConfig::FromJson(value);
            }
        }
    }
    if (expanded.contains("security") && expanded["security"].is_object()) {
        config.security = SecurityConfig::FromJson(expanded["security"]);
    }
    if (expanded.contains("tools") && expanded["tools"].is_object()) {
        config.tools = ToolConfig::FromJson(expanded["tools"]);
    }
    if (expanded.contains("skills") && expanded["skills"].is_object()) {
        config.skills = SkillsConfig::FromJson(expanded["skills"]);
    }
    // 语音：tts/asr 收拢在 voice 段下；兼容旧版顶层 tts/asr
    const bool has_voice = expanded.contains("voice") && expanded["voice"].is_object();
    if (has_voice) {
        config.voice = VoiceConfig::FromJson(expanded["voice"]);
    }
    if (has_voice && expanded["voice"].contains("tts") && expanded["voice"]["tts"].is_object()) {
        config.tts = TtsConfig::FromJson(expanded["voice"]["tts"]);
    } else if (expanded.contains("tts") && expanded["tts"].is_object()) {
        config.tts = TtsConfig::FromJson(expanded["tts"]);
    }
    if (has_voice && expanded["voice"].contains("asr") && expanded["voice"]["asr"].is_object()) {
        config.asr = AsrConfig::FromJson(expanded["voice"]["asr"]);
    } else if (expanded.contains("asr") && expanded["asr"].is_object()) {
        config.asr = AsrConfig::FromJson(expanded["asr"]);
    }
    // nutribot：camera/meal/robot 收拢在 nutribot 段下；兼容旧版顶层 camera/meal/robot
    const bool has_nutribot = expanded.contains("nutribot") && expanded["nutribot"].is_object();
    if (has_nutribot) {
        config.nutribot = NutribotConfig::FromJson(expanded["nutribot"]);
    }
    if (has_nutribot && expanded["nutribot"].contains("camera") &&
        expanded["nutribot"]["camera"].is_object()) {
        config.camera = CameraConfig::FromJson(expanded["nutribot"]["camera"]);
    } else if (expanded.contains("camera") && expanded["camera"].is_object()) {
        config.camera = CameraConfig::FromJson(expanded["camera"]);
    }
    if (has_nutribot && expanded["nutribot"].contains("meal") &&
        expanded["nutribot"]["meal"].is_object()) {
        config.meal = MealConfig::FromJson(expanded["nutribot"]["meal"]);
    } else if (expanded.contains("meal") && expanded["meal"].is_object()) {
        config.meal = MealConfig::FromJson(expanded["meal"]);
    }
    if (has_nutribot && expanded["nutribot"].contains("robot") &&
        expanded["nutribot"]["robot"].is_object()) {
        config.robot = RobotControlConfig::FromJson(expanded["nutribot"]["robot"]);
    } else if (expanded.contains("robot") && expanded["robot"].is_object()) {
        config.robot = RobotControlConfig::FromJson(expanded["robot"]);
    }
    if (expanded.contains("web") && expanded["web"].is_object()) {
        config.web = WebConfig::FromJson(expanded["web"]);
    }
    if (expanded.contains("qq") && expanded["qq"].is_object()) {
        config.qq = QqBotConfig::FromJson(expanded["qq"]);
    }
    // 工具开关优先读新结构 tools.{browser,desktop}；
    // 兼容旧版顶层 browser/desktop（旧文件加载后，保存会自动迁移到 tools）。
    if (expanded.contains("browser") && expanded["browser"].is_object()) {
        config.browser = BrowserConfig::FromJson(expanded["browser"]);
    }
    if (expanded.contains("desktop") && expanded["desktop"].is_object()) {
        config.desktop = DesktopConfig::FromJson(expanded["desktop"]);
    }
    if (expanded.contains("tools") && expanded["tools"].is_object()) {
        const auto& tools = expanded["tools"];
        if (tools.contains("browser") && tools["browser"].is_object()) {
            config.browser = BrowserConfig::FromJson(tools["browser"]);
        }
        if (tools.contains("desktop") && tools["desktop"].is_object()) {
            config.desktop = DesktopConfig::FromJson(tools["desktop"]);
        }
    }
    if (expanded.contains("active_trigger") && expanded["active_trigger"].is_object()) {
        config.active_trigger = ActiveTriggerConfig::FromJson(expanded["active_trigger"]);
    }
    return config;
}

ProsophorConfig ProsophorConfig::LoadFromFile(const std::string& filepath) {
    std::string expanded_path = ExpandHome(filepath);

    if (!FileExists(expanded_path)) {
        throw std::runtime_error("Config file not found: " + expanded_path);
    }

    std::ifstream file(expanded_path);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to open config file: " + expanded_path);
    }

    std::string content((std::istreambuf_iterator<char>(file)),
                        std::istreambuf_iterator<char>());
    file.close();

    std::string clean = StripJson5(content);
    nlohmann::json json = nlohmann::json::parse(clean);

    return FromJson(json);
}

std::string ProsophorConfig::DefaultConfigPath() {
    if (!config_path_override_.empty()) {
        return config_path_override_;
    }
    // Support environment variable override: export PROSOPHOR_CONFIG="/path/to/config.json"
    const char* env_path = std::getenv("PROSOPHOR_CONFIG");
    if (env_path != nullptr && env_path[0] != '\0') {
        return env_path;
    }
    const auto user_config = ExpandHome("~/.prosophor/settings.json");
    if (FileExists(user_config)) {
        return user_config;
    }

    std::string exe_path = Platform::GetSelfExePath();
    if (!exe_path.empty()) {
        auto local_config = std::filesystem::path(exe_path).parent_path() / ".prosophor" / "settings.json";
        if (FileExists(local_config.string())) {
            return local_config.string();
        }
    }
    return user_config;
}

std::filesystem::path ProsophorConfig::InstallConfigDir() {
    std::string exe_path = Platform::GetSelfExePath();
    if (!exe_path.empty()) {
        auto local_dir = std::filesystem::path(exe_path).parent_path() / ".prosophor";
        if (DirExists(local_dir.string())) {
            return local_dir;
        }
    }
    return {};
}

std::filesystem::path ProsophorConfig::BaseDir() {
    // Support environment variable override
    const char* env_path = std::getenv("PROSOPHOR_CONFIG");
    if (env_path != nullptr && env_path[0] != '\0') {
        return std::filesystem::path(env_path).parent_path();
    }
    // Use user home directory (always writable)
    return ExpandHome("~/.prosophor");
}

// Creates a default config file with documentation comments
void ProsophorConfig::CreateDefaultConfig(const std::string& filepath) {
    std::string expanded_path = ExpandHome(filepath);

    // Create directory if it doesn't exist
    std::filesystem::path parent_dir = std::filesystem::path(expanded_path).parent_path();
    std::filesystem::create_directories(parent_dir);

    // Don't overwrite existing config
    if (FileExists(expanded_path)) {
        return;
    }

    // Check if there's a demo config at config/.prosophor/settings.json
    std::string demo_config_path = "config/.prosophor/settings.json";
    if (FileExists(demo_config_path)) {
        // Copy demo config to ~/.prosophor/settings.json
        try {
            std::filesystem::copy_file(demo_config_path, expanded_path,
                                        std::filesystem::copy_options::overwrite_existing);
            LOG_DEBUG("Created config from demo: {}", demo_config_path);
            return;
        } catch (const std::exception& e) {
            LOG_WARN("Failed to copy demo config: {}", e.what());
            // Fall through to create default config
        }
    }

    std::ofstream file(expanded_path);
    if (!file.is_open()) {
        throw std::runtime_error("Failed to create config file: " + expanded_path);
    }

    // Write config template with comments
    file << R"(// Prosophor Configuration File
// Path: ~/.prosophor/settings.json
//
// Structure:
//   llm_providers.<provider_name>.models.<model_name> = { model, temperature, ... }
//   Roles are defined in config/.prosophor/roles/*.json
//
// Example:
//   llm_providers.anthropic.models.default.model = "qwen3.5-plus"
//   llm_providers.deepseek.models.pro.model = "deepseek-v4-pro"

{
  "default_role": ["default"],        // Default roles (SDL: one sprite per role, TUI: first only)
  "log_level": "info",

  // Provider configuration (array format supports multiple instances)
  "llm_providers": {
    "anthropic": [
      {
        "api_key": "${ANTHROPIC_API_KEY}",
        "base_url": "https://api.anthropic.com",
        "timeout": 60,

        // Multiple model configurations
        "models": {
          "default": {
            "model": "claude-sonnet-4-6",
            "temperature": 0.7,
            "max_tokens": 8192,
            "context_window": 128000,
            // input 声明模型可接收的模态；含 "image" 才会把工具截图/视觉分析注入上下文
            "input": ["text", "image"],
            "use_tools": true,
            "thinking": false,
            "thinking_budget_tokens": 4096,
            "enable_streaming": true
          }
        }
      }
    ],

    // DeepSeek (OpenAI-compatible protocol)
    "deepseek": [
      {
        "api_key": "${DEEPSEEK_API_KEY}",
        "base_url": "https://api.deepseek.com/chat/completions",
        "timeout": 60,
        "models": {
          "default": {
            "model": "deepseek-chat",
            "temperature": 0.7,
            "max_tokens": 8192,
            "context_window": 128000,
            "use_tools": true
          }
        }
      }
    ]
  },

  "security": {
    "permission_level": "auto",
    "allow_local_execute": true
  },

  "tools": {
    "enabled": true,
    "timeout": 60
  },

  "skills": {
    "path": "./skills",
    "auto_approve": ["read_file", "grep"]
  },

  // Web server (multi-user browser frontend, prosophor_web executable)
  "web": {
    "enabled": false,
    "host": "127.0.0.1",
    "port": 8787,
    "web_root": "",
    "role": "default",
    "data_dir": "",
    "token_ttl_hours": 168
  },

  // Tools: browser/desktop automation.
  // 全部为默认值时整段可省略（零配置）；只有改过的字段才需要写。
  "tools": {
    // Built-in browser automation (CDP; launches Chrome/Edge on demand)
    "browser": {
      "enabled": true,
      "visible": true,
      "port": 9222,
      "executable": "",
      "profile_dir": "",
      "screenshot_dir": "",
      "max_content_length": 12000
    },
    // Desktop automation (screen capture + mouse/keyboard; Windows only)
    "desktop": {
      "enabled": true,
      "screenshot_dir": "",
      "max_image_width": 1920,
      "max_image_height": 1080,
      "exclude_self_window": true,
      "uia_timeout_seconds": 5
    }
  },

  // Active triggers (plugins under active/; role empty = default_role[0])
  "active_trigger": {
    "role": ""
  }
}
)";

    file.close();
}

bool ModelConfig::SupportsImageInput() const {
    return std::find(input.begin(), input.end(), "image") != input.end();
}

void ModelConfig::SetImageInputEnabled(bool enabled) {
    if (enabled) {
        if (std::find(input.begin(), input.end(), "text") == input.end()) {
            input.insert(input.begin(), "text");
        }
        if (std::find(input.begin(), input.end(), "image") == input.end()) {
            input.push_back("image");
        }
        return;
    }
    input.erase(std::remove(input.begin(), input.end(), "image"), input.end());
    if (input.empty()) input.push_back("text");
}

int ModelConfig::DynamicMaxIterations() const {
    if (context_window <= kContextWindow32K) return kMinMaxIterations;
    if (context_window >= kContextWindow200K) return kMaxMaxIterations;

    double ratio = static_cast<double>(context_window - kContextWindow32K) /
                   (kContextWindow200K - kContextWindow32K);
    return kMinMaxIterations +
           static_cast<int>(ratio * (kMaxMaxIterations - kMinMaxIterations));
}

bool ProsophorConfig::ModelSupportsImageInput(const std::string& provider_name,
                                              const std::string& model) const {
    if (provider_name.empty() || model.empty()) return false;

    auto contains_image = [](const std::vector<std::string>& inputs) {
        return std::find(inputs.begin(), inputs.end(), "image") != inputs.end();
    };

    auto provider_it = llm_providers.find(provider_name);
    if (provider_it == llm_providers.end()) return false;
    const auto& provider = provider_it->second;

    // 合并后的 model_configs 键是 "provider/model"；兼容裸 model 键
    auto lookup_model_config = [&](const std::string& key) -> int {
        auto it = provider.model_configs.find(key);
        if (it == provider.model_configs.end()) return -1;
        return contains_image(it->second.input) ? 1 : 0;
    };
    const int merged = lookup_model_config(provider_name + "/" + model);
    if (merged >= 0) return merged == 1;
    const int plain = lookup_model_config(model);
    if (plain >= 0) return plain == 1;

    // 数组格式解析时按数组项保留的原始模型配置
    for (const auto& entry : provider.entries) {
        auto it = entry.models.find(model);
        if (it != entry.models.end()) return contains_image(it->second.input);
    }

    // provider 元数据（models 数组的 id/name/input 声明）
    for (const auto& definition : provider.models) {
        if (definition.id == model || definition.name == model) {
            return contains_image(definition.input);
        }
    }
    return false;
}

// ==================== ProsophorConfig JSON Serialization ====================

nlohmann::ordered_json ProsophorConfig::ToJson() const {
    nlohmann::ordered_json json;

    json["default_role"] = default_role;
    json["log_level"] = log_level;
    json["log_dir"] = log_dir;
    json["enable_summary"] = enable_summary;
    json["sprite_assets_dir"] = sprite_assets_dir;
    json["workspace_path"] = workspace_path;
    json["font_scale"] = font_scale;
    json["ui_theme"] = ui_theme;

    // Serialize llm_providers in fixed order: anthropic, ollama, openai, llamacpp
    static const char* kProviderOrder[] = {"anthropic", "ollama", "openai", "llamacpp"};
    nlohmann::ordered_json llm_providers_json;
    for (const char* name : kProviderOrder) {
        auto it = llm_providers.find(name);
        if (it == llm_providers.end()) continue;
        const auto& config = it->second;
        nlohmann::ordered_json entries_json = nlohmann::ordered_json::array();

        if (!config.entries.empty()) {
            for (size_t ei = 0; ei < config.entries.size(); ++ei) {
                const auto& entry = config.entries[ei];
                nlohmann::ordered_json models_json = nlohmann::ordered_json::array();
                for (const auto& [model_name, model_config] : entry.models) {
                    nlohmann::ordered_json model_json;
                    bool is_llamacpp = (strcmp(name, "llamacpp") == 0 && ei == 0 && !llamacpp_models.empty());
                    if (is_llamacpp) {
                        // Build from llamacpp_models in correct field order
                        const auto& lc = llamacpp_models[0];
                        model_json["model"] = model_config.model;
                        model_json["model_path"] = lc.model_path;
                        model_json["mmproj_path"] = lc.mmproj_path;
                        model_json["n_gpu_layers"] = lc.n_gpu_layers;
                        model_json["threads"] = lc.threads;
                        model_json["context_window"] = lc.context_window;
                        model_json["max_tokens"] = lc.max_tokens;
                        model_json["temperature"] = lc.temperature;
                        model_json["top_p"] = lc.top_p;
                        model_json["type_k"] = lc.type_k;
                        model_json["type_v"] = lc.type_v;
                        model_json["n_batch"] = lc.n_batch;
                        model_json["n_ubatch"] = lc.n_ubatch;
                        model_json["offload_kqv"] = lc.offload_kqv;
                        model_json["flash_attn"] = lc.flash_attn;
                        model_json["cpu_moe"] = lc.cpu_moe;
                        model_json["no_mmap"] = lc.no_mmap;
                        model_json["min_p"] = lc.min_p;
                        model_json["seed"] = lc.seed;
                        model_json["thinking_start"] = lc.thinking_start;
                        model_json["thinking_end"] = lc.thinking_end;
                        model_json["end_of_turn"] = lc.end_of_turn;
                        model_json["start_of_turn"] = lc.start_of_turn;
                        model_json["tool_call_start"] = lc.tool_call_start;
                        model_json["tool_call_end"] = lc.tool_call_end;
                    } else {
                        model_json["model"] = model_config.model;
                        model_json["temperature"] = model_config.temperature;
                        model_json["max_tokens"] = model_config.max_tokens;
                        model_json["context_window"] = model_config.context_window;
                    }
                    // 视觉能力声明必须回写，否则设置面板 Save 会丢掉 input
                    if (!model_config.input.empty()) {
                        model_json["input"] = model_config.input;
                    }
                    if (model_config.thinking) {
                        model_json["thinking"] = true;
                        model_json["thinking_budget_tokens"] = model_config.thinking_budget_tokens;
                        if (model_config.reasoning_effort != "medium") {
                            model_json["reasoning_effort"] = model_config.reasoning_effort;
                        }
                    }
                    models_json.push_back(model_json);
                }

                nlohmann::ordered_json entry_json;
                entry_json["api_key"] = entry.api_key;
                entry_json["base_url"] = entry.base_url;
                entry_json["timeout"] = entry.timeout;
                if (strcmp(name, "llamacpp") == 0 && !llamacpp_models.empty()) {
                    entry_json["auto_start"] = llamacpp_models[0].auto_start;
                }
                entry_json["models"] = models_json;
                entries_json.push_back(entry_json);
            }
        } else {
            // Fallback for entries that were never parsed (shouldn't happen)
            nlohmann::ordered_json models_json = nlohmann::ordered_json::array();
            for (const auto& [model_name, model_config] : config.model_configs) {
                nlohmann::ordered_json model_json;
                model_json["model"] = model_config.model;
                model_json["temperature"] = model_config.temperature;
                model_json["max_tokens"] = model_config.max_tokens;
                model_json["context_window"] = model_config.context_window;
                if (!model_config.input.empty()) {
                    model_json["input"] = model_config.input;
                }
                if (model_config.thinking) {
                    model_json["thinking"] = true;
                    model_json["thinking_budget_tokens"] = model_config.thinking_budget_tokens;
                }
                models_json.push_back(model_json);
            }
            nlohmann::ordered_json entry_json;
            entry_json["api_key"] = config.api_key;
            entry_json["base_url"] = config.base_url;
            entry_json["timeout"] = config.timeout;
            entry_json["models"] = models_json;
            entries_json.push_back(entry_json);
        }
        llm_providers_json[name] = entries_json;
    }
    json["llm_providers"] = llm_providers_json;

    // 语音：tts/asr 收拢在 voice 段下（voice 是语音总配置）
    nlohmann::ordered_json voice_json = voice.ToJson();
    voice_json["tts"] = tts.ToJson();
    voice_json["asr"] = asr.ToJson();
    json["voice"] = voice_json;

    // nutribot：camera/meal/robot 收拢在 nutribot 段下
    nlohmann::ordered_json nutribot_json = nutribot.ToJson();
    nutribot_json["camera"] = camera.ToJson();
    nutribot_json["meal"] = meal.ToJson();
    nutribot_json["robot"] = robot.ToJson();
    json["nutribot"] = nutribot_json;

    // Serialize security
    nlohmann::ordered_json security_json;
    security_json["allow_local_execute"] = security.allow_local_execute;
    security_json["permission_level"] = security.permission_level;
    json["security"] = security_json;

    // Serialize web (must round-trip, otherwise SaveToFile drops the section)
    nlohmann::ordered_json web_json;
    web_json["enabled"] = web.enabled;
    web_json["host"] = web.host;
    web_json["port"] = web.port;
    web_json["web_root"] = web.web_root;
    web_json["role"] = web.role;
    web_json["data_dir"] = web.data_dir;
    web_json["token_ttl_hours"] = web.token_ttl_hours;
    json["web"] = web_json;

    // 旧 "qq" 段不再回写：QQ 机器人配置已迁移到 ~/.prosophor/im_bots/*.json
    // （config.qq 仅保留 FromJson 用于一次性迁移）。

    // Serialize browser/desktop：默认零配置 —— 全部为默认值时整段不写；
    // 只有用户改过的字段才落盘（enabled/visible 主开关随段出现），
    // 避免普通用户的 settings.json 出现看不懂的默认块。
    const bool browser_custom =
        browser.enabled != true || browser.visible != true ||
        browser.port != 9222 || !browser.executable.empty() ||
        !browser.profile_dir.empty() || !browser.screenshot_dir.empty() ||
        browser.max_content_length != 12000;
    nlohmann::ordered_json browser_json;
    if (browser_custom) {
        browser_json["enabled"] = browser.enabled;
        browser_json["visible"] = browser.visible;
        if (browser.port != 9222) browser_json["port"] = browser.port;
        if (!browser.executable.empty())
            browser_json["executable"] = browser.executable;
        if (!browser.profile_dir.empty())
            browser_json["profile_dir"] = browser.profile_dir;
        if (!browser.screenshot_dir.empty())
            browser_json["screenshot_dir"] = browser.screenshot_dir;
        if (browser.max_content_length != 12000)
            browser_json["max_content_length"] = browser.max_content_length;
    }

    const bool desktop_custom =
        desktop.enabled != true || !desktop.screenshot_dir.empty() ||
        desktop.max_image_width != 1920 || desktop.max_image_height != 1080 ||
        desktop.exclude_self_window != true || desktop.uia_timeout_seconds != 5;
    nlohmann::ordered_json desktop_json;
    if (desktop_custom) {
        desktop_json["enabled"] = desktop.enabled;
        if (!desktop.screenshot_dir.empty())
            desktop_json["screenshot_dir"] = desktop.screenshot_dir;
        if (desktop.max_image_width != 1920)
            desktop_json["max_image_width"] = desktop.max_image_width;
        if (desktop.max_image_height != 1080)
            desktop_json["max_image_height"] = desktop.max_image_height;
        if (!desktop.exclude_self_window)
            desktop_json["exclude_self_window"] = false;
        if (desktop.uia_timeout_seconds != 5)
            desktop_json["uia_timeout_seconds"] = desktop.uia_timeout_seconds;
    }

    // 工具开关统一收在 tools 段；两项全默认时整段不写。
    nlohmann::ordered_json tools_json;
    if (browser_custom) tools_json["browser"] = browser_json;
    if (desktop_custom) tools_json["desktop"] = desktop_json;
    if (!tools_json.empty()) json["tools"] = tools_json;

    // Serialize active_trigger (role only; owner is a reserved constant)
    nlohmann::ordered_json active_trigger_json;
    active_trigger_json["role"] = active_trigger.role;
    json["active_trigger"] = active_trigger_json;

    // 工具权限（allow/deny）走 security/permission，不在 tools 段写回。

    return json;
}

void ProsophorConfig::SaveToFile(const std::string& filepath) const {
    prosophor::WriteOrderedJson(filepath, ToJson(), 2);
    LOG_DEBUG("Configuration saved to {}", filepath);
}

}  // namespace prosophor
