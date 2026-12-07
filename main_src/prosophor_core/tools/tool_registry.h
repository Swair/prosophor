// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>
#include "common/log_wrapper.h"

#include "config/config.h"
#include "managers/permission_manager.h"
#include "tools/command_tools/background_run_tool.h"

namespace prosophor {


// struct SkillSchema {
//     std:string type;
//     std::string properties_skill_type;
//     std::string properties_skill_description;
//     std::string properties_args_type;
//     std::string properties_args_description;


// }


/// Tool schema definition for LLM function calling
struct ToolsSchema {
    std::string name;
    std::string description;
    nlohmann::json input_schema;
};

/// Registry for managing and executing tools
class ToolRegistry {
 public:
    static ToolRegistry& GetInstance();

    explicit ToolRegistry();

    /// 是否保留通用内建工具（bash/file/web…）。false 时清空，需在注册产品
    /// 自己的工具之前调用（NutriBot 在 InitEngineSession 开头调用）。
    void SetUseDefaultTools(bool enabled);

    /// Register built-in tools
    void RegisterBuiltinTools();

    /// 清空已注册工具
    void ClearTools();

    /// Register a tool with its executor function
    void RegisterTool(const std::string& name, const std::string& description,
                      nlohmann::json parameters,
                      std::function<std::string(const nlohmann::json&)> executor);

    /// Execute a tool by name
    std::string ExecuteTool(const std::string& tool_name,
                            const nlohmann::json& parameters);

    /// Get tool schemas for LLM function calling
    std::vector<ToolsSchema> GetToolSchemas() const;

    /// Check if tool is available
    bool HasTool(const std::string& tool_name) const;

    // ── 工具结果图片通道（截图类工具 → 模型视觉输入）──────────────────
    /// 工具执行器在本次调用中调用：把图片挂到当前线程的工具结果。
    /// AgentCore 在工具批次结束后取走，并仅对声明了图像输入的模型注入 image 块。
    static void AttachImageToToolResult(const std::string& path);
    /// 取走并清空当前线程挂载的图片（AgentCore 使用）。
    static std::vector<std::string> TakePendingToolImages();

    /// Set workspace root path
    void SetWorkspace(const std::string& path);

    /// Get permission manager reference
    void SetPermissionConfirmCallback(PermissionManager::ConfirmCallback cb);

 private:
    // ========== File Tools (tools/file_tools/) ==========
    std::string ReadFileTool(const nlohmann::json& params);
    std::string WriteFileTool(const nlohmann::json& params);
    std::string EditFileTool(const nlohmann::json& params);

    // ========== Command Tools ==========
    std::string BashTool(const nlohmann::json& params);
    std::string BackgroundRunTool(const nlohmann::json& params);

    // ========== Web Tools ==========
    std::string WebSearchTool(const nlohmann::json& params);
    std::string WebFetchTool(const nlohmann::json& params);

    // ========== Memory Tools ==========
    std::string MemorySearchTool(const nlohmann::json& params);
    std::string MemoryGetTool(const nlohmann::json& params);

    // ========== Patch Tool ==========
    std::string ApplyPatchTool(const nlohmann::json& params);

    // ========== Token Tools ==========
    std::string TokenCountTool(const nlohmann::json& params);
    std::string TokenUsageTool(const nlohmann::json& params);

    // ========== File Manager Tools ==========
    std::string FileAnalyzeTool(const nlohmann::json& params);
    std::string FileOrganizeTool(const nlohmann::json& params);
    std::string OpenFileTool(const nlohmann::json& params);

    // ========== Git Tools ==========
    std::string GitStatusTool(const nlohmann::json& params);
    std::string GitDiffTool(const nlohmann::json& params);
    std::string GitLogTool(const nlohmann::json& params);
    std::string GitCommitTool(const nlohmann::json& params);
    std::string GitAddTool(const nlohmann::json& params);
    std::string GitBranchTool(const nlohmann::json& params);

    std::unordered_map<std::string,
                       std::function<std::string(const nlohmann::json&)>>
        tools_;
    std::vector<ToolsSchema> tool_schemas_;
    std::string workspace_path_;

    // 构造时是否注册通用内建工具（首次 GetInstance() 参数）
    bool use_default_tools_ = true;
};

}  // namespace prosophor
