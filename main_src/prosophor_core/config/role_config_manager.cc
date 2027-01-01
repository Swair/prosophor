// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "config/role_config_manager.h"
#include "config/config.h"
#include "managers/agent_session_manager.h"
#include "common/file_utils.h"
#include "common/log_wrapper.h"

namespace prosophor {

bool RoleConfigManager::SaveModel(const std::string& role_id,
                                  const std::string& provider,
                                  const std::string& model) {
    auto rp = ProsophorConfig::BaseDir() / "roles" / (role_id + ".json");
    if (!DirExists(rp.parent_path().string())) {
        LOG_ERROR("RoleConfigManager: roles dir not found: {}", rp.parent_path().string());
        return false;
    }

    // Read as raw string and parse as ordered_json to preserve key order
    auto content = ReadFile(rp.string());
    if (!content) {
        LOG_ERROR("RoleConfigManager: cannot open {} for save", rp.string());
        return false;
    }

    nlohmann::ordered_json rj;
    try {
        rj = nlohmann::ordered_json::parse(*content);
    } catch (const std::exception& e) {
        LOG_ERROR("RoleConfigManager: failed to parse {}: {}", rp.string(), e.what());
        return false;
    }

    bool changed = false;

    if (rj["llm"]["protocal"] != provider) {
        rj["llm"]["protocal"] = provider;
        changed = true;
    }
    if (rj["llm"]["model"] != model) {
        rj["llm"]["model"] = model;
        changed = true;
    }

    if (changed) {
        WriteOrderedJson(rp.string(), rj, 2);
    }
    return changed;
}

void RoleConfigManager::HotSwitch(const std::string& role_id,
                                  const std::string& provider,
                                  const std::string& model) {
    auto sessions = AgentSessionManager::GetInstance().GetSessionsByRole(role_id);
    for (auto* session : sessions) {
        if (session) {
            session->ApplyProviderOverride(provider, model);
        }
    }
    LOG_DEBUG("RoleConfigManager: hot-switched {} sessions for role {}", sessions.size(), role_id);
}

bool RoleConfigManager::SaveTtsVoice(const std::string& role_id,
                                     const std::string& voice,
                                     const std::string& backend_id) {
    auto rp = ProsophorConfig::BaseDir() / "roles" / (role_id + ".json");
    if (!DirExists(rp.parent_path().string())) {
        LOG_ERROR("RoleConfigManager: roles dir not found: {}", rp.parent_path().string());
        return false;
    }

    auto content = ReadFile(rp.string());
    if (!content) {
        LOG_ERROR("RoleConfigManager: cannot open {} for save", rp.string());
        return false;
    }

    nlohmann::ordered_json rj;
    try {
        rj = nlohmann::ordered_json::parse(*content);
    } catch (const std::exception& e) {
        LOG_ERROR("RoleConfigManager: failed to parse {}: {}", rp.string(), e.what());
        return false;
    }

    bool changed = false;

    if (!rj.contains("tts") || !rj["tts"].is_object()) {
        rj["tts"] = nlohmann::ordered_json::object();
        changed = true;
    }

    if (rj["tts"].value("voice", "") != voice) {
        rj["tts"]["voice"] = voice;
        changed = true;
    }
    if (rj["tts"].value("backend_id", "") != backend_id) {
        rj["tts"]["backend_id"] = backend_id;
        changed = true;
    }
    // 旧键名清理：provider/backend 已被 backend_id 取代，避免两处并存
    for (const char* legacy_key : {"provider", "backend"}) {
        if (rj["tts"].contains(legacy_key)) {
            rj["tts"].erase(legacy_key);
            changed = true;
        }
    }

    if (changed) {
        WriteOrderedJson(rp.string(), rj, 2);
    }
    return changed;
}

void RoleConfigManager::HotSwitchTtsVoice(const std::string& role_id,
                                          const std::string& voice,
                                          const std::string& backend_id) {
    auto& mgr = AgentSessionManager::GetInstance();
    auto sessions = mgr.GetSessionsByRole(role_id);
    for (auto* session : sessions) {
        if (!session) continue;
        auto* role = session->GetRole();
        if (!role) continue;
        if (!voice.empty()) role->tts_voice = voice;
        if (!backend_id.empty()) role->tts_backend_id = backend_id;
    }
    // 会话级 override 后 session role_ 是副本：同步 roles_ 表，UI/精灵读到的才是新值
    mgr.UpdateRoleTtsConfig(role_id, backend_id, voice);
    LOG_DEBUG("RoleConfigManager: hot-switched TTS for {} sessions for role {}",
              sessions.size(), role_id);
}

bool RoleConfigManager::SaveTtsStyle(const std::string& role_id,
                                     const std::string& style) {
    auto rp = ProsophorConfig::BaseDir() / "roles" / (role_id + ".json");
    if (!DirExists(rp.parent_path().string())) {
        LOG_ERROR("RoleConfigManager: roles dir not found: {}", rp.parent_path().string());
        return false;
    }
    auto content = ReadFile(rp.string());
    if (!content) {
        LOG_ERROR("RoleConfigManager: cannot open {} for save", rp.string());
        return false;
    }
    nlohmann::ordered_json rj;
    try {
        rj = nlohmann::ordered_json::parse(*content);
    } catch (const std::exception& e) {
        LOG_ERROR("RoleConfigManager: failed to parse {}: {}", rp.string(), e.what());
        return false;
    }

    bool changed = false;
    const bool has_tts = rj.contains("tts") && rj["tts"].is_object();
    if (style.empty()) {
        // 空 = 正常朗读：不留空键
        if (has_tts && rj["tts"].contains("style")) {
            rj["tts"].erase("style");
            changed = true;
        }
    } else {
        if (!has_tts) {
            rj["tts"] = nlohmann::ordered_json::object();
            changed = true;
        }
        if (rj["tts"].value("style", "") != style) {
            rj["tts"]["style"] = style;
            changed = true;
        }
    }
    if (changed) {
        WriteOrderedJson(rp.string(), rj, 2);
    }
    return changed;
}

void RoleConfigManager::HotSwitchTtsStyle(const std::string& role_id,
                                          const std::string& style) {
    auto& mgr = AgentSessionManager::GetInstance();
    auto sessions = mgr.GetSessionsByRole(role_id);
    for (auto* session : sessions) {
        if (!session) continue;
        auto* role = session->GetRole();
        if (!role) continue;
        role->tts_style = style;
    }
    mgr.UpdateRoleTtsStyle(role_id, style);
    LOG_DEBUG("RoleConfigManager: hot-switched TTS style for {} sessions for role {}",
              sessions.size(), role_id);
}

bool RoleConfigManager::SaveField(const std::string& role_id,
                                  const std::string& field_path,
                                  const std::string& value) {
    auto rp = ProsophorConfig::BaseDir() / "roles" / (role_id + ".json");
    if (!DirExists(rp.parent_path().string())) return false;
    auto content = ReadFile(rp.string());
    if (!content) return false;
    nlohmann::ordered_json rj;
    try { rj = nlohmann::ordered_json::parse(*content); }
    catch (...) { return false; }

    // Navigate dot-separated path ("llm.protocal")
    auto* j = &rj;
    size_t dot = 0, start = 0;
    while ((dot = field_path.find('.', start)) != std::string::npos) {
        std::string key = field_path.substr(start, dot - start);
        if (!j->contains(key) || !(*j)[key].is_object()) (*j)[key] = nlohmann::ordered_json::object();
        j = &(*j)[key];
        start = dot + 1;
    }
    std::string leaf = field_path.substr(start);
    if ((*j)[leaf] != value) {
        (*j)[leaf] = value;
        WriteOrderedJson(rp.string(), rj, 2);
        return true;
    }
    return false;
}

bool RoleConfigManager::SaveFieldBool(const std::string& role_id,
                                      const std::string& field_path,
                                      bool value) {
    auto rp = ProsophorConfig::BaseDir() / "roles" / (role_id + ".json");
    if (!DirExists(rp.parent_path().string())) return false;
    auto content = ReadFile(rp.string());
    if (!content) return false;
    nlohmann::ordered_json rj;
    try { rj = nlohmann::ordered_json::parse(*content); }
    catch (...) { return false; }

    auto* j = &rj;
    size_t dot = 0, start = 0;
    while ((dot = field_path.find('.', start)) != std::string::npos) {
        std::string key = field_path.substr(start, dot - start);
        if (!j->contains(key) || !(*j)[key].is_object()) (*j)[key] = nlohmann::ordered_json::object();
        j = &(*j)[key];
        start = dot + 1;
    }
    std::string leaf = field_path.substr(start);
    bool cur = (*j).value(leaf, false);
    if (cur != value) {
        (*j)[leaf] = value;
        WriteOrderedJson(rp.string(), rj, 2);
        return true;
    }
    return false;
}

bool RoleConfigManager::SaveFieldInt(const std::string& role_id,
                                     const std::string& field_path,
                                     int value) {
    auto rp = ProsophorConfig::BaseDir() / "roles" / (role_id + ".json");
    if (!DirExists(rp.parent_path().string())) return false;
    auto content = ReadFile(rp.string());
    if (!content) return false;
    nlohmann::ordered_json rj;
    try { rj = nlohmann::ordered_json::parse(*content); }
    catch (...) { return false; }

    auto* j = &rj;
    size_t dot = 0, start = 0;
    while ((dot = field_path.find('.', start)) != std::string::npos) {
        std::string key = field_path.substr(start, dot - start);
        if (!j->contains(key) || !(*j)[key].is_object()) (*j)[key] = nlohmann::ordered_json::object();
        j = &(*j)[key];
        start = dot + 1;
    }
    std::string leaf = field_path.substr(start);
    int cur = (*j).value(leaf, 0);
    if (cur != value) {
        (*j)[leaf] = value;
        WriteOrderedJson(rp.string(), rj, 2);
        return true;
    }
    return false;
}

void RoleConfigManager::HotReload(const std::string& role_id) {
    auto& mgr = AgentSessionManager::GetInstance();
    auto sessions = mgr.GetSessionsByRole(role_id);
    for (auto* session : sessions) {
        if (!session) continue;
        auto* role = session->GetRole();
        if (!role) continue;
        // Reload role JSON from disk
        auto rp = ProsophorConfig::BaseDir() / "roles" / (role_id + ".json");
        auto content = ReadFile(rp.string());
        if (!content) continue;
        try {
            nlohmann::json rj = nlohmann::json::parse(*content);
            role->description = rj.value("description", role->description);
            role->soul = rj.value("soul", role->soul);
            role->name = rj.value("role_name", role->name);
            if (rj.contains("tts") && rj["tts"].is_object()) {
                role->tts_voice = rj["tts"].value("voice", role->tts_voice);
                role->tts_backend_id = rj["tts"].value(
                    "backend_id",
                    rj["tts"].value("provider",
                                    rj["tts"].value("backend", role->tts_backend_id)));
                role->tts_style = rj["tts"].value("style", role->tts_style);
                mgr.UpdateRoleTtsConfig(role_id, role->tts_backend_id, role->tts_voice);
                mgr.UpdateRoleTtsStyle(role_id, role->tts_style);
            }
            if (rj.contains("llm") && rj["llm"].is_object()) {
                role->auto_confirm_tools = rj["llm"].value("auto_confirm_tools", role->auto_confirm_tools);
                role->enable_tools = rj["llm"].value("enable_tools", role->enable_tools);
                session->SetUseTools(role->enable_tools);
                role->thinking = rj["llm"].value("thinking", role->thinking);
                role->thinking_budget_tokens = rj["llm"].value("thinking_budget_tokens", role->thinking_budget_tokens);
                role->reasoning_effort = rj["llm"].value("reasoning_effort", role->reasoning_effort);
                role->enable_streaming = rj["llm"].value("enable_streaming", role->enable_streaming);
                role->max_iterations = rj["llm"].value("max_iterations", role->max_iterations);
            }
        } catch (...) {}
    }
    // Rebuild system prompt so updated soul/description/role_system_prompt take effect
    mgr.RebuildSystemPromptForRole(role_id);
    LOG_DEBUG("RoleConfigManager: hot-reloaded {} sessions for role {}", sessions.size(), role_id);
}

} // namespace prosophor
