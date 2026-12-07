// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "command_registry.h"

#include <iostream>
#include <sstream>
#include <algorithm>
#include <cctype>
#include <iomanip>
#include <set>

#include "common/log_wrapper.h"
#include "core/agent_core.h"
#include "managers/token_tracker.h"
#include "agents/task_manager.h"
#include "managers/agent_session_manager.h"
#include "managers/plugin_manager.h"
#include "managers/skill_loader.h"
#include "agents/plan_mode.h"
#include "core/memory_manager.h"
#include "managers/permission_manager.h"
#include "config/config.h"
#include "config/effort_config.h"
#include "services/cron_scheduler.h"
#include "services/lsp_manager.h"
#include "common/constants.h"
#include "common/file_utils.h"
#include "common/string_utils.h"
#include "agent_engine.h"
#include "platform/platform.h"
#include "updater/update_checker.h"

namespace prosophor {

CommandRegistry& CommandRegistry::GetInstance() {
    static CommandRegistry instance;
    return instance;
}

namespace {
std::string JoinDefaultRoles(const std::vector<std::string>& roles) {
    if (roles.empty()) return std::string("default");
    std::string r;
    for (size_t i = 0; i < roles.size(); ++i) {
        if (i) r += ", ";
        r += roles[i];
    }
    return r;
}
} // anonymous namespace

void CommandRegistry::Initialize() {
    // /help
    {
        Command cmd;
        cmd.name = "help";
        cmd.description = "Show help information";
        cmd.usage = "/help [command]";
        cmd.aliases = {"h", "?"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdHelp(ctx, args);
        };
        cmd.completer = [this](const std::string& partial) {
            return CompleteCommand(partial);
        };
        RegisterCommand(cmd);
    }

    // /cost
    {
        Command cmd;
        cmd.name = "cost";
        cmd.description = "Show token usage and cost statistics";
        cmd.usage = "/cost [model]";
        cmd.aliases = {"usage", "tokens"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdCost(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /status
    {
        Command cmd;
        cmd.name = "status";
        cmd.description = "Show git repository status";
        cmd.usage = "/status [path]";
        cmd.aliases = {"git_status", "gs"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdStatus(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /diff
    {
        Command cmd;
        cmd.name = "diff";
        cmd.description = "Show git diff";
        cmd.usage = "/diff [--cached] [path]";
        cmd.aliases = {"git_diff", "gd"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdDiff(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /commit
    {
        Command cmd;
        cmd.name = "commit";
        cmd.description = "Create a git commit";
        cmd.usage = "/commit [-a] -m \"message\"";
        cmd.aliases = {"git_commit", "gc"};
        cmd.requires_args = true;
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdCommit(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /tasks
    {
        Command cmd;
        cmd.name = "tasks";
        cmd.description = "Manage tasks";
        cmd.usage = "/tasks [list|add|complete|delete]";
        cmd.aliases = {"task"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdTasks(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /config
    {
        Command cmd;
        cmd.name = "config";
        cmd.description = "Show or edit configuration";
        cmd.usage = "/config [key] [value]";
        cmd.aliases = {"cfg", "settings"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdConfig(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /clear
    {
        Command cmd;
        cmd.name = "clear";
        cmd.description = "Clear the screen";
        cmd.usage = "/clear";
        cmd.aliases = {"cls"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdClear(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /resume
    {
        Command cmd;
        cmd.name = "resume";
        cmd.description = "Resume last session";
        cmd.usage = "/resume [session_id]";
        cmd.aliases = {"restore"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdResume(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /sessions
    {
        Command cmd;
        cmd.name = "sessions";
        cmd.description = "List saved sessions";
        cmd.usage = "/sessions";
        cmd.aliases = {"session", "ls"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdSessions(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /compact
    {
        Command cmd;
        cmd.name = "compact";
        cmd.description = "Compact conversation context";
        cmd.usage = "/compact";
        cmd.aliases = {};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdCompact(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /context - Context visualization
    {
        Command cmd;
        cmd.name = "context";
        cmd.description = "Show context usage and token statistics";
        cmd.usage = "/context";
        cmd.aliases = {"ctx"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdContext(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /doctor - Diagnostic information
    {
        Command cmd;
        cmd.name = "doctor";
        cmd.description = "Show diagnostic information about the environment";
        cmd.usage = "/doctor";
        cmd.aliases = {};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdDoctor(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /effort - Effort level control
    {
        Command cmd;
        cmd.name = "effort";
        cmd.description = "Control model effort level and reasoning depth";
        cmd.usage = "/effort [low|medium|high|max|auto]";
        cmd.aliases = {};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdEffort(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            std::vector<std::string> levels = {"low", "medium", "high", "max", "auto"};
            std::vector<std::string> completions;
            for (const auto& level : levels) {
                if (level.find(partial) == 0) {
                    completions.push_back(level);
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /plan - Plan mode management
    {
        Command cmd;
        cmd.name = "plan";
        cmd.description = "Manage plan mode for reviewing changes before execution";
        cmd.usage = "/plan [enter|exit|add|approve|reject|list|clear]";
        cmd.aliases = {};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdPlan(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            std::vector<std::string> subcommands = {"enter", "exit", "add", "approve", "reject", "list", "clear"};
            std::vector<std::string> completions;
            for (const auto& subcmd : subcommands) {
                if (subcmd.find(partial) == 0) {
                    completions.push_back(subcmd);
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /auto-commit - Auto-generate commit message from diff
    {
        Command cmd;
        cmd.name = "auto-commit";
        cmd.description = "Automatically generate commit message and commit";
        cmd.usage = "/auto-commit [--review] [-a]";
        cmd.aliases = {"ac"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdAutoCommit(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            std::vector<std::string> opts = {"--review", "-a", "--all"};
            std::vector<std::string> completions;
            for (const auto& opt : opts) {
                if (opt.find(partial) == 0) {
                    completions.push_back(opt);
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /memory - Memory management
    {
        Command cmd;
        cmd.name = "memory";
        cmd.description = "Manage long-term memory and notes";
        cmd.usage = "/memory [list|add|search|delete]";
        cmd.aliases = {};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdMemory(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            std::vector<std::string> subcommands = {"list", "add", "search", "delete"};
            std::vector<std::string> completions;
            for (const auto& subcmd : subcommands) {
                if (subcmd.find(partial) == 0) {
                    completions.push_back(subcmd);
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /summary - Generate session summary
    {
        Command cmd;
        cmd.name = "summary";
        cmd.description = "Generate a summary of the current session";
        cmd.usage = "/summary [--brief|--detailed]";
        cmd.aliases = {"summarize"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdSummary(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            std::vector<std::string> opts = {"--brief", "--detailed"};
            std::vector<std::string> completions;
            for (const auto& opt : opts) {
                if (opt.find(partial) == 0) {
                    completions.push_back(opt);
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /model - Show/change current model
    {
        Command cmd;
        cmd.name = "role";
        cmd.description = "Show or change the default role";
        cmd.usage = "/role [role_id]";
        cmd.aliases = {"rl"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdRole(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            // Complete role names from config/.prosophor/roles/
            std::vector<std::string> completions;
            std::string roles_dir = "config/.prosophor/roles";
            if (DirExists(roles_dir)) {
                for (const auto& entry : std::filesystem::directory_iterator(roles_dir)) {
                    if (entry.is_regular_file() && entry.path().extension() == ".json") {
                        std::string role_id = entry.path().stem().string();
                        if (role_id.find(partial) == 0) {
                            completions.push_back(role_id);
                        }
                    }
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /roles - List all available roles
    {
        Command cmd;
        cmd.name = "roles";
        cmd.description = "List all available roles";
        cmd.usage = "/roles";
        cmd.aliases = {"rls"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdRoles(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /model - Show/change current provider and model
    {
        Command cmd;
        cmd.name = "model";
        cmd.description = "Show or change the current provider/model (overrides role config)";
        cmd.usage = "/model [provider_name] [model_name]";
        cmd.aliases = {"md"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdModel(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            std::vector<std::string> completions;
            const auto& config = ProsophorConfig::GetInstance();
            for (const auto& [name, _] : config.llm_providers) {
                if (name.find(partial) == 0) {
                    completions.push_back(name);
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /automation - 浏览器/桌面自动化开关（细节全自动，默认开箱即用）
    {
        Command cmd;
        cmd.name = "automation";
        cmd.description = "Show/toggle browser and desktop automation (zero-config by default)";
        cmd.usage = "/automation [browser on|off|show|hide] [desktop on|off]";
        cmd.aliases = {"auto", "automation_status"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdAutomation(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /permissions - Show and manage permission rules
    {
        Command cmd;
        cmd.name = "permissions";
        cmd.description = "Show or clear permission rules";
        cmd.usage = "/permissions [clear]";
        cmd.aliases = {"perms", "perm"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdPermissions(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            std::vector<std::string> subcommands = {"clear"};
            std::vector<std::string> completions;
            for (const auto& subcmd : subcommands) {
                if (subcmd.find(partial) == 0) {
                    completions.push_back(subcmd);
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /history - Show conversation history
    {
        Command cmd;
        cmd.name = "history";
        cmd.description = "Show conversation history";
        cmd.usage = "/history [count]";
        cmd.aliases = {"hist"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdHistory(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            std::vector<std::string> counts = {"10", "20", "50", "100"};
            std::vector<std::string> completions;
            for (const auto& count : counts) {
                if (count.find(partial) == 0) {
                    completions.push_back(count);
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /workspace - Set or show workspace
    {
        Command cmd;
        cmd.name = "workspace";
        cmd.description = "Set or show the current workspace path";
        cmd.usage = "/workspace [path]";
        cmd.aliases = {"ws"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdWorkspace(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /bye - Exit the application
    {
        Command cmd;
        cmd.name = "bye";
        cmd.description = "Exit the application";
        cmd.usage = "/bye";
        cmd.aliases = {};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdBye(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /setup - One-click setup for local model (in-process llama.cpp)
    {
        Command cmd;
        cmd.name = "setup";
        cmd.description = "Auto-detect hardware and configure local model";
        cmd.usage = "/setup [model_path]";
        cmd.aliases = {"init"};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdSetup(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // /skills - List and show available skills from ~/.prosophor/skills/
    {
        Command cmd;
        cmd.name = "skills";
        cmd.description = "List and show available skills";
        cmd.usage = "/skills [list|show <name>]";
        cmd.aliases = {};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdSkills(ctx, args);
        };
        cmd.completer = [](const std::string& partial) {
            std::vector<std::string> subcommands = {"list", "show"};
            std::vector<std::string> completions;
            for (const auto& subcmd : subcommands) {
                if (subcmd.find(partial) == 0) {
                    completions.push_back(subcmd);
                }
            }
            return completions;
        };
        RegisterCommand(cmd);
    }

    // /update - Check for updates
    {
        Command cmd;
        cmd.name = "update";
        cmd.description = "Check for application updates";
        cmd.usage = "/update";
        cmd.aliases = {};
        cmd.handler = [this](const CommandContext& ctx, const std::vector<std::string>& args) {
            return CmdUpdate(ctx, args);
        };
        RegisterCommand(cmd);
    }

    // ── Register dynamic skill commands ─────────────────────────
    RegisterSkillCommands();

    LOG_DEBUG("CommandRegistry initialized with {} commands", commands_.size());
}

void CommandRegistry::RegisterCommand(const Command& cmd) {
    commands_[cmd.name] = cmd;
    for (const auto& alias : cmd.aliases) {
        commands_[alias] = cmd;
    }
    LOG_DEBUG("Registered command: {}", cmd.name);
}

CommandResult CommandRegistry::ExecuteCommand(const std::string& name,
                                               const std::vector<std::string>& args,
                                               const CommandContext& ctx) {
    auto it = commands_.find(name);
    if (it == commands_.end()) {
        return CommandResult::Fail("Unknown command: " + name);
    }

    if (it->second.requires_args && args.empty()) {
        return CommandResult::Fail("Command requires arguments: " + it->second.usage);
    }

    try {
        return it->second.handler(ctx, args);
    } catch (const std::exception& e) {
        return CommandResult::Fail(std::string("Error: ") + e.what());
    }
}

bool CommandRegistry::HasCommand(const std::string& name) const {
    return commands_.find(name) != commands_.end();
}

const Command* CommandRegistry::GetCommand(const std::string& name) const {
    auto it = commands_.find(name);
    return (it != commands_.end()) ? &it->second : nullptr;
}

std::vector<std::string> CommandRegistry::GetCommandNames() const {
    std::vector<std::string> names;
    for (const auto& [name, cmd] : commands_) {
        // Only return primary names, not aliases
        if (cmd.name == name) {
            names.push_back(name);
        }
    }
    return names;
}

std::vector<std::pair<std::string, std::string>> CommandRegistry::GetCommandDescriptions() const {
    std::vector<std::pair<std::string, std::string>> result;
    std::unordered_map<std::string, bool> seen;

    for (const auto& [name, cmd] : commands_) {
        if (!seen[cmd.name]) {
            result.push_back({cmd.name, cmd.description});
            seen[cmd.name] = true;
        }
    }

    // Sort by name
    std::sort(result.begin(), result.end());
    return result;
}

std::vector<std::string> CommandRegistry::CompleteCommand(const std::string& partial) const {
    std::vector<std::string> completions;

    for (const auto& [name, cmd] : commands_) {
        // Only suggest primary names
        if (cmd.name != name) continue;

        if (name.find(partial) == 0) {
            completions.push_back(name);
        }
    }

    return completions;
}

std::vector<std::string> CommandRegistry::CompleteRole(const std::string& partial) const {
    std::vector<std::string> completions;
    std::string roles_dir = "config/.prosophor/roles";

    if (DirExists(roles_dir)) {
        for (const auto& entry : std::filesystem::directory_iterator(roles_dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                std::string role_id = entry.path().stem().string();
                if (role_id.find(partial) == 0) {
                    completions.push_back(role_id);
                }
            }
        }
    }

    return completions;
}

std::vector<std::string> CommandRegistry::CompleteArguments(const std::string& cmd_name,
                                                             const std::string& partial_arg) const {
    auto it = commands_.find(cmd_name);
    if (it == commands_.end() || !it->second.completer) {
        return {};
    }

    return it->second.completer(partial_arg);
}

/// Comprehensive tab completion for command input
std::vector<std::string> CommandRegistry::CompleteInput(const std::string& input,
                                                          size_t cursor_pos) const {
    if (input.empty()) {
        // At start, show all commands
        return GetCommandNames();
    }

    // Parse input to get tokens up to cursor position
    std::string input_before_cursor = input.substr(0, cursor_pos);
    std::vector<std::string> tokens = ParseCommandLine(input_before_cursor);

    if (tokens.empty()) {
        return GetCommandNames();
    }

    // Check if last token is empty (cursor after space)
    bool trailing_space = input_before_cursor.size() > 0 &&
                          (input_before_cursor.back() == ' ' || input_before_cursor.back() == '\t');

    // First token = command completion
    if (tokens.size() == 1 && !trailing_space) {
        return CompleteCommand(tokens[0]);
    }

    // After first token, check if it's a valid command
    std::string cmd_name = tokens[0];
    // Remove leading '/' or other prefix if present
    if (!cmd_name.empty() && (cmd_name[0] == '/' || cmd_name[0] == ':')) {
        cmd_name = cmd_name.substr(1);
    }

    auto it = commands_.find(cmd_name);
    if (it == commands_.end()) {
        return {};  // Unknown command, no argument completion
    }

    // Get last token for argument completion
    std::string last_token;
    if (!trailing_space && !tokens.empty()) {
        last_token = tokens.back();
    }

    // Use command-specific completer if available
    if (it->second.completer && !last_token.empty()) {
        return it->second.completer(last_token);
    }

    // Default: no completion for arguments without completer
    return {};
}

std::vector<std::string> CommandRegistry::ParseCommandLine(const std::string& line) {
    std::vector<std::string> args;
    std::string current;
    bool in_quotes = false;
    char quote_char = '"';

    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];

        if (c == '\\' && i + 1 < line.size()) {
            current += line[++i];
            continue;
        }

        if (c == '"' || c == '\'') {
            if (!in_quotes) {
                in_quotes = true;
                quote_char = c;
            } else if (c == quote_char) {
                in_quotes = false;
            } else {
                current += c;
            }
            continue;
        }

        if (std::isspace(static_cast<unsigned char>(c)) && !in_quotes) {
            if (!current.empty()) {
                args.push_back(current);
                current.clear();
            }
        } else {
            current += c;
        }
    }

    if (!current.empty()) {
        args.push_back(current);
    }

    return args;
}

std::string CommandRegistry::GetHelpText(const std::string& cmd_name) const {
    auto it = commands_.find(cmd_name);
    if (it == commands_.end()) {
        return "Unknown command: " + cmd_name;
    }

    const Command& cmd = it->second;
    std::ostringstream oss;

    oss << "/" << cmd.name << "\n";
    oss << "  " << cmd.description << "\n\n";
    oss << "Usage:\n";
    oss << "  " << cmd.usage << "\n";

    if (!cmd.aliases.empty()) {
        oss << "\nAliases: /" << cmd.aliases[0];
        for (size_t i = 1; i < cmd.aliases.size() && i < 3; ++i) {
            oss << ", /" << cmd.aliases[i];
        }
        oss << "\n";
    }

    return oss.str();
}

std::string CommandRegistry::GetAllCommandsHelp() const {
    std::ostringstream oss;
    oss << "Available commands:\n\n";

    auto descriptions = GetCommandDescriptions();
    for (const auto& [name, desc] : descriptions) {
        oss << "  /" << name;

        // Pad for alignment
        size_t padding = 20 - name.length();
        if (padding > 0) oss << std::string(padding, ' ');

        oss << desc << "\n";
    }

    oss << "\nUse /help <command> for more information.\n";
    return oss.str();
}

// ==================== Built-in Command Handlers ====================

CommandResult CommandRegistry::CmdHelp(const CommandContext&, const std::vector<std::string>& args) {
    if (args.empty()) {
        return CommandResult::Ok(GetAllCommandsHelp());
    }

    return CommandResult::Ok(GetHelpText(args[0]));
}

CommandResult CommandRegistry::CmdCost(const CommandContext&, const std::vector<std::string>& args) {
    auto& tracker = TokenTracker::GetInstance();

    std::ostringstream oss;
    oss << "=== Token Usage Statistics ===\n\n";

    if (args.empty()) {
        // Show total stats
        oss << tracker.FormatTotalCost();
        oss << "\n";
        oss << tracker.FormatModelUsage();
    } else {
        // Show stats for specific model
        std::string model = args[0];
        auto stats = tracker.GetModelStats(model);

        if (stats.total_tokens == 0) {
            return CommandResult::Ok("No token usage recorded for model: " + model);
        }

        oss << "Model: " << model << "\n";
        oss << "  Prompt tokens: " << stats.prompt_tokens << "\n";
        oss << "  Completion tokens: " << stats.completion_tokens << "\n";
        oss << "  Total tokens: " << stats.total_tokens << "\n";
        oss << "  Cost: $" << std::fixed << std::setprecision(4) << stats.cost_usd << "\n";
    }

    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdStatus(const CommandContext& ctx, const std::vector<std::string>& args) {
    std::string path = args.empty() ? ctx.workspace : args[0];

    std::string cmd = "cd \"" + path + "\" && git status 2>&1";
    std::ostringstream result;

    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        return CommandResult::Fail("Failed to execute git status");
    }

    char buffer[256];
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        result << buffer;
    }

    int status = pclose(pipe);
    if (status != 0) {
        return CommandResult::Fail("Not a git repository or git not available");
    }

    return CommandResult::Ok(result.str());
}

CommandResult CommandRegistry::CmdDiff(const CommandContext& ctx, const std::vector<std::string>& args) {
    std::string path = ctx.workspace;
    bool cached = false;

    for (const auto& arg : args) {
        if (arg == "--cached" || arg == "-c") {
            cached = true;
        } else if (!arg.empty() && arg[0] != '-') {
            path = arg;
        }
    }

    std::string cmd = "cd \"" + path + "\" && git diff ";
    if (cached) cmd += "--cached ";
    cmd += "2>&1";

    std::ostringstream result;
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        return CommandResult::Fail("Failed to execute git diff");
    }

    char buffer[4096];
    bool has_diff = false;
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        result << buffer;
        has_diff = true;
    }
    pclose(pipe);

    if (!has_diff) {
        return CommandResult::Ok(cached ? "No staged changes." : "No working directory changes.");
    }

    return CommandResult::Ok(result.str());
}

CommandResult CommandRegistry::CmdCommit(const CommandContext&, const std::vector<std::string>& args) {
    bool do_all = false;
    std::string message;

    for (size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "-a" || args[i] == "--all") {
            do_all = true;
        } else if ((args[i] == "-m" || args[i] == "--message") && i + 1 < args.size()) {
            message = args[++i];
            // Remove quotes if present
            if ((message.front() == '"' && message.back() == '"') ||
                (message.front() == '\'' && message.back() == '\'')) {
                message = message.substr(1, message.size() - 2);
            }
        }
    }

    if (message.empty()) {
        return CommandResult::Fail("Commit message is required (-m \"message\")");
    }

    std::string cmd = "git commit ";
    if (do_all) cmd += "-a ";
    cmd += "-m \"" + message + "\" 2>&1";

    std::ostringstream result;
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) {
        return CommandResult::Fail("Failed to execute git commit");
    }

    char buffer[256];
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        result << buffer;
    }
    int status = pclose(pipe);

    if (status != 0) {
        std::string output = result.str();
        if (output.find("nothing to commit") != std::string::npos) {
            return CommandResult::Ok("Nothing to commit, working tree clean.");
        }
        return CommandResult::Fail(output);
    }

    return CommandResult::Ok(result.str());
}

CommandResult CommandRegistry::CmdTasks(const CommandContext&, const std::vector<std::string>& args) {
    auto& task_mgr = TaskManager::GetInstance();
    std::ostringstream oss;

    if (args.empty() || args[0] == "list" || args[0] == "ls") {
        // List tasks
        auto tasks = task_mgr.GetAllTasks();

        if (tasks.empty()) {
            return CommandResult::Ok("No tasks found. Use /tasks add <subject> to create one.");
        }

        oss << "Tasks:\n\n";
        for (const auto& task : tasks) {
            std::string status_icon;
            switch (task.status) {
                case TaskStatus::Pending: status_icon = "[ ]"; break;
                case TaskStatus::InProgress: status_icon = "[~]"; break;
                case TaskStatus::Completed: status_icon = "[x]"; break;
                case TaskStatus::Cancelled: status_icon = "[-]"; break;
                case TaskStatus::Failed: status_icon = "[!]"; break;
            }

            oss << "  " << status_icon << " " << task.id << ": " << task.subject;
            if (!task.owner.empty()) oss << " (@" << task.owner << ")";
            oss << "\n";
        }

        oss << "\n" << task_mgr.GetTotalTaskCount() << " total tasks\n";
        oss << "  Pending: " << task_mgr.GetTaskCount(TaskStatus::Pending) << "\n";
        oss << "  In Progress: " << task_mgr.GetTaskCount(TaskStatus::InProgress) << "\n";
        oss << "  Completed: " << task_mgr.GetTaskCount(TaskStatus::Completed) << "\n";

        return CommandResult::Ok(oss.str());
    }

    if (args[0] == "add" || args[0] == "create") {
        if (args.size() < 2) {
            return CommandResult::Fail("Usage: /tasks add <subject>");
        }

        std::string subject = args[1];
        std::string description = (args.size() > 2) ? args[2] : "";
        std::string id = task_mgr.CreateTask(subject, description);

        return CommandResult::Ok("Created task: " + id + "\n  Subject: " + subject);
    }

    if (args[0] == "complete" || args[0] == "done") {
        if (args.size() < 2) {
            return CommandResult::Fail("Usage: /tasks complete <task_id>");
        }

        if (task_mgr.UpdateTaskStatus(args[1], TaskStatus::Completed)) {
            return CommandResult::Ok("Completed task: " + args[1]);
        }
        return CommandResult::Fail("Task not found: " + args[1]);
    }

    if (args[0] == "delete" || args[0] == "rm") {
        if (args.size() < 2) {
            return CommandResult::Fail("Usage: /tasks delete <task_id>");
        }

        if (task_mgr.DeleteTask(args[1])) {
            return CommandResult::Ok("Deleted task: " + args[1]);
        }
        return CommandResult::Fail("Task not found: " + args[1]);
    }

    if (args[0] == "start") {
        if (args.size() < 2) {
            return CommandResult::Fail("Usage: /tasks start <task_id>");
        }

        if (task_mgr.UpdateTaskStatus(args[1], TaskStatus::InProgress)) {
            return CommandResult::Ok("Started task: " + args[1]);
        }
        return CommandResult::Fail("Task not found: " + args[1]);
    }

    return CommandResult::Fail("Unknown tasks subcommand. Use: list, add, complete, start, delete");
}

CommandResult CommandRegistry::CmdConfig(const CommandContext&, const std::vector<std::string>& args) {
    auto& config = ProsophorConfig::GetInstance();

    if (args.empty()) {
        // Show current config
        std::ostringstream oss;
        oss << "Current configuration:\n";
        oss << "  Default role(s): " << JoinDefaultRoles(config.default_role) << "\n";
        oss << "  Log level: " << config.log_level << "\n";
        oss << "  Permission level: " << config.security.permission_level << "\n";
        return CommandResult::Ok(oss.str());
    }

    return CommandResult::Ok("Config editing not yet implemented. Please edit ~/.prosophor/config.json directly.");
}

CommandResult CommandRegistry::CmdClear(const CommandContext&, const std::vector<std::string>&) {
    // Send ANSI clear screen code
    return CommandResult::Ok("\033[2J\033[H");
}

CommandResult CommandRegistry::CmdResume(const CommandContext&, const std::vector<std::string>& args) {
    auto& session_mgr = AgentSessionManager::GetInstance();
    std::ostringstream oss;

    std::string session_id;
    if (!args.empty()) {
        session_id = args[0];
    } else {
        session_id = session_mgr.GetLastSessionId();
        if (session_id.empty()) {
            return CommandResult::Fail("No previous session found.");
        }
    }

    const auto* session = session_mgr.GetSession(session_id);
    if (session) {
        oss << "Resumed session: " << session->GetSessionId() << "\n";
        oss << "  Role: " << session->GetRole()->id << "\n";
        oss << "  Messages: " << session->GetMessages().size() << "\n";
        if (!session->GetTaskDescription().empty()) {
            oss << "  Task: " << session->GetTaskDescription() << "\n";
        }
        return CommandResult::Ok(oss.str());
    }

    return CommandResult::Fail("Failed to get session: " + session_id);
}

CommandResult CommandRegistry::CmdSessions(const CommandContext&, const std::vector<std::string>&) {
    auto& session_mgr = AgentSessionManager::GetInstance();
    auto sessions = session_mgr.ListSessions();
    std::ostringstream oss;

    if (sessions.empty()) {
        return CommandResult::Ok("No active sessions found.");
    }

    oss << "Active sessions:\n\n";
    for (size_t i = 0; i < sessions.size() && i < 20; ++i) {
        const auto* s = session_mgr.GetSession(sessions[i]);
        if (!s) continue;
        std::string marker = (i == 0) ? "* " : "  ";
        oss << marker << s->GetSessionId() << "\n";
        oss << "       Role: " << s->GetRole()->id << "\n";
        oss << "       Messages: " << s->GetMessages().size() << "\n";
        if (!s->GetTaskDescription().empty()) {
            oss << "       Task: " << s->GetTaskDescription() << "\n";
        }
        oss << "\n";
    }

    if (sessions.size() > 20) {
        oss << "... and " << (sessions.size() - 20) << " more sessions.\n";
    }

    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdCompact(const CommandContext&, const std::vector<std::string>&) {
    // This command would trigger context compaction
    // The actual implementation depends on AgentCore integration
    return CommandResult::Ok("Context compaction requested. Use this in a session to compact history.");
}

CommandResult CommandRegistry::CmdPlugins(const CommandContext&, const std::vector<std::string>& args) {
    auto& plugin_mgr = prosophor::PluginManager::GetInstance();
    std::ostringstream oss;

    if (args.empty() || args[0] == "list") {
        auto plugins = plugin_mgr.GetAllPlugins();
        if (plugins.empty()) {
            return CommandResult::Ok("No plugins installed.\n\nInstall plugins by placing them in: " + plugin_mgr.GetPluginsDir());
        }

        oss << "Installed plugins:\n\n";
        for (const auto& p : plugins) {
            std::string status = p.enabled ? "[x]" : "[ ]";
            oss << "  " << status << " " << p.name << " v" << p.version << "\n";
            if (!p.description.empty()) {
                oss << "      " << p.description << "\n";
            }
            oss << "      Commands: " << p.commands.size() << ", Agents: " << p.agents.size() << ", Skills: " << p.skills.size() << "\n";
        }
        return CommandResult::Ok(oss.str());
    }

    if (args[0] == "enable" && args.size() > 1) {
        if (plugin_mgr.EnablePlugin(args[1])) {
            return CommandResult::Ok("Enabled plugin: " + args[1]);
        }
        return CommandResult::Fail("Plugin not found: " + args[1]);
    }

    if (args[0] == "disable" && args.size() > 1) {
        if (plugin_mgr.DisablePlugin(args[1])) {
            return CommandResult::Ok("Disabled plugin: " + args[1]);
        }
        return CommandResult::Fail("Plugin not found: " + args[1]);
    }

    if (args[0] == "reload") {
        plugin_mgr.ReloadPlugins();
        return CommandResult::Ok("Plugins reloaded.");
    }

    return CommandResult::Fail("Unknown plugins subcommand. Use: list, enable, disable, reload");
}

CommandResult CommandRegistry::CmdSkills(const CommandContext&, const std::vector<std::string>& args) {
    auto& loader = SkillLoader::GetInstance();

    std::vector<std::filesystem::path> dirs = {
        ExpandHome("~/.prosophor/skills")
    };
    std::vector<SkillMetadata> all_skills;
    for (const auto& dir : dirs) {
        auto skills = loader.LoadSkillsFromDirectory(dir);
        all_skills.insert(all_skills.end(), skills.begin(), skills.end());
    }

    if (args.empty() || args[0] == "list") {
        if (all_skills.empty()) {
            return CommandResult::Ok("No skills available. Skills are loaded from ~/.prosophor/skills/");
        }

        std::ostringstream oss;
        oss << "Available skills (" << all_skills.size() << "):\n\n";
        for (const auto& s : all_skills) {
            oss << "  /" << s.name;
            if (!s.description.empty()) {
                oss << "  - " << s.description;
            }
            oss << "\n";
        }
        oss << "\nUse /skills show <name> to view skill content.";
        return CommandResult::Ok(oss.str());
    }

    if (args[0] == "show" && args.size() > 1) {
        for (const auto& s : all_skills) {
            if (s.id == args[1] || s.name == args[1]) {
                std::ostringstream oss;
                oss << "=== " << s.name << " ===\n";
                if (!s.description.empty()) {
                    oss << s.description << "\n\n";
                }
                oss << s.content;
                return CommandResult::Ok(oss.str());
            }
        }
        return CommandResult::Fail("Skill not found: " + args[1]);
    }

    return CommandResult::Fail("Unknown skills subcommand. Use: list, show <name>");
}

void CommandRegistry::RegisterSkillCommands() {
    auto& loader = SkillLoader::GetInstance();

    std::vector<std::filesystem::path> dirs = {
        ExpandHome("~/.prosophor/skills")
    };

    std::vector<SkillMetadata> all_skills;
    for (const auto& dir : dirs) {
        auto skills = loader.LoadSkillsFromDirectory(dir);
        all_skills.insert(all_skills.end(), skills.begin(), skills.end());
    }

    for (const auto& skill : all_skills) {
        if (commands_.count(skill.name)) continue;

        Command cmd;
        cmd.name = skill.name;
        cmd.description = skill.description.empty()
            ? ("Skill: " + skill.name)
            : skill.description;
        cmd.usage = "/" + skill.name;
        cmd.handler = [skill](const CommandContext& ctx, const std::vector<std::string>& args) {
            if (args.empty()) {
                std::ostringstream oss;
                oss << "=== " << skill.name << " ===\n\n";
                oss << skill.content;
                return CommandResult::Ok(oss.str());
            }
            // Has args: inject skill content + prompt into LLM
            std::string prompt;
            for (size_t i = 0; i < args.size(); ++i) {
                if (i > 0) prompt += " ";
                prompt += args[i];
            }
            auto* engine = static_cast<AgentEngine*>(ctx.user_data);
            if (engine) {
                std::string full_msg = skill.content + "\n\n" + prompt;
                engine->SendUserMessage(ctx.session_id, full_msg);
            }
            return CommandResult::Ok("");
        };
        RegisterCommand(cmd);
    }
}

CommandResult CommandRegistry::CmdSchedule(const CommandContext&, const std::vector<std::string>& args) {
    auto& cron = prosophor::CronScheduler::GetInstance();
    std::ostringstream oss;

    if (args.empty() || args[0] == "list" || args[0] == "ls") {
        auto tasks = cron.ListTasks();
        if (tasks.empty()) {
            oss << "No scheduled tasks.\n\n";
            oss << "Create one with: /schedule create \"*/5 * * * *\" \"check for updates\"\n";
        } else {
            oss << "Scheduled tasks:\n\n";
            for (const auto& task : tasks) {
                std::string status_icon;
                switch (task.status) {
                    case CronJobStatus::Active: status_icon = "[x]"; break;
                    case CronJobStatus::Paused: status_icon = "[ ]"; break;
                    case CronJobStatus::Completed: status_icon = "[-]"; break;
                    case CronJobStatus::Failed: status_icon = "[!]"; break;
                }
                oss << "  " << status_icon << " " << task.id << "\n";
                oss << "    Cron: " << task.cron_expression << "\n";
                oss << "    Prompt: " << task.prompt << "\n";
                oss << "    Recurring: " << (task.recurring ? "yes" : "no") << "\n";
                oss << "    Executions: " << task.execution_count;
                if (task.max_executions > 0) {
                    oss << "/" << task.max_executions;
                }
                oss << "\n";
                oss << "    Next run: " << task.next_execution_at << "\n";
                if (!task.last_result.empty()) {
                    oss << "    Last result: " << task.last_result.substr(0, 50);
                    if (task.last_result.size() > 50) oss << "...";
                    oss << "\n";
                }
                oss << "\n";
            }
        }
        return CommandResult::Ok(oss.str());
    }

    if (args[0] == "create" || args[0] == "new") {
        if (args.size() < 3) {
            return CommandResult::Fail("Usage: /schedule create \"<cron>\" \"<prompt>\" [--recurring] [--durable]");
        }

        std::string cron_expr = args[1];
        std::string prompt = args[2];
        bool recurring = true;
        bool durable = false;

        for (size_t i = 3; i < args.size(); ++i) {
            if (args[i] == "--one-shot" || args[i] == "--once") {
                recurring = false;
            } else if (args[i] == "--durable" || args[i] == "--persist") {
                durable = true;
            }
        }

        std::string task_id = cron.Schedule(cron_expr, prompt, recurring, durable);
        if (task_id.empty()) {
            return CommandResult::Fail("Failed to schedule task.");
        }

        oss << "Scheduled task: " << task_id << "\n";
        oss << "  Cron: " << cron_expr << "\n";
        oss << "  Prompt: " << prompt << "\n";
        oss << "  Recurring: " << (recurring ? "yes" : "no") << "\n";
        oss << "  Durable: " << (durable ? "yes" : "no") << "\n";
        return CommandResult::Ok(oss.str());
    }

    if (args[0] == "delete" || args[0] == "rm") {
        if (args.size() < 2) {
            return CommandResult::Fail("Usage: /schedule delete <task_id>");
        }

        if (cron.Delete(args[1])) {
            return CommandResult::Ok("Deleted task: " + args[1]);
        }
        return CommandResult::Fail("Task not found: " + args[1]);
    }

    if (args[0] == "run" || args[0] == "execute") {
        if (args.size() < 2) {
            return CommandResult::Fail("Usage: /schedule run <task_id>");
        }

        std::string result = cron.RunNow(args[1]);
        if (result.empty()) {
            return CommandResult::Fail("Task not found or execution failed.");
        }
        return CommandResult::Ok("Task execution result:\n" + result);
    }

    if (args[0] == "pause") {
        if (args.size() < 2) {
            return CommandResult::Fail("Usage: /schedule pause <task_id>");
        }

        if (cron.Pause(args[1])) {
            return CommandResult::Ok("Paused task: " + args[1]);
        }
        return CommandResult::Fail("Task not found: " + args[1]);
    }

    if (args[0] == "resume") {
        if (args.size() < 2) {
            return CommandResult::Fail("Usage: /schedule resume <task_id>");
        }

        if (cron.Resume(args[1])) {
            return CommandResult::Ok("Resumed task: " + args[1]);
        }
        return CommandResult::Fail("Task not found: " + args[1]);
    }

    return CommandResult::Fail("Unknown schedule subcommand. Use: list, create, delete, run, pause, resume");
}

CommandResult CommandRegistry::CmdContext(const CommandContext&, const std::vector<std::string>&) {
    auto& tracker = TokenTracker::GetInstance();

    std::ostringstream oss;
    oss << "=== Context Usage ===\n\n";

    // Token usage
    oss << "Token Statistics:\n";
    oss << tracker.FormatTotalCost();
    oss << "\n";

    // Model-specific usage
    oss << tracker.FormatModelUsage();
    oss << "\n";

    // Cache usage
    auto extended = tracker.GetExtendedTotalStats();
    oss << "Cache Usage:\n";
    oss << "  Cache read tokens: " << extended.cache_read_input_tokens << "\n";
    oss << "  Cache creation tokens: " << extended.cache_creation_input_tokens << "\n";
    oss << "\n";

    // Code changes
    oss << "Code Changes:\n";
    oss << "  Lines added: " << extended.lines_added << "\n";
    oss << "  Lines removed: " << extended.lines_removed << "\n";
    oss << "\n";

    // Web searches
    oss << "Web Searches: " << extended.web_search_requests << " requests\n\n";

    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdDoctor(const CommandContext& ctx, const std::vector<std::string>&) {
    auto& tracker = TokenTracker::GetInstance();
    auto& perm_mgr = PermissionManager::GetInstance();
    auto& lsp_manager = prosophor::LspManager::GetInstance();

    std::ostringstream oss;
    oss << "=== Prosophor Diagnostic Information ===\n\n";

    // Version and environment
    oss << "Environment:\n";
    oss << "  Prosophor Version: " << PROSOPHOR_VERSION << "\n";
    oss << "  Workspace: " << ctx.workspace << "\n";
#ifdef NDEBUG
    oss << "  Build: Release\n";
#else
    oss << "  Build: Debug\n";
#endif
    oss << "\n";

    // Git status
    oss << "Git Status:\n";
    std::string cmd = "cd \"" + ctx.workspace + "\" && git rev-parse --git-dir 2>&1";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (pipe) {
        char buffer[256];
        std::string git_dir;
        while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
            git_dir += buffer;
        }
        pclose(pipe);

        if (!git_dir.empty() && git_dir.find("fatal:") == std::string::npos) {
            oss << "  ✓ Git repository detected\n";

            // Get current branch
            cmd = "cd \"" + ctx.workspace + "\" && git branch --show-current 2>&1";
            pipe = popen(cmd.c_str(), "r");
            if (pipe) {
                char buf[256];
                if (fgets(buf, sizeof(buf), pipe) != nullptr) {
                    oss << "  Branch: " << buf << "\n";
                }
                pclose(pipe);
            }

            // Get recent commit
            cmd = "cd \"" + ctx.workspace + "\" && git log -1 --oneline 2>&1";
            pipe = popen(cmd.c_str(), "r");
            if (pipe) {
                char buf[256];
                if (fgets(buf, sizeof(buf), pipe) != nullptr) {
                    oss << "  HEAD: " << buf;
                }
                pclose(pipe);
            }
        } else {
            oss << "  ⚠ Not a git repository\n";
        }
    }
    oss << "\n";

    // Permission status
    oss << "Permission System:\n";
    oss << "  Mode: " << perm_mgr.GetMode() << "\n";
    auto allow_rules = perm_mgr.GetAllowRules();
    auto deny_rules = perm_mgr.GetDenyRules();
    auto ask_rules = perm_mgr.GetAskRules();
    oss << "  Allow rules: " << allow_rules.size() << "\n";
    oss << "  Deny rules: " << deny_rules.size() << "\n";
    oss << "  Ask rules: " << ask_rules.size() << "\n";
    oss << "\n";

    // LSP status
    oss << "LSP Integration:\n";
    auto servers = lsp_manager.GetRegisteredServers();
    if (servers.empty()) {
        oss << "  ⚠ No LSP servers registered\n";
    } else {
        oss << "  ✓ LSP servers registered: " << servers.size() << "\n";
        for (const auto& s : servers) {
            oss << "    - " << s << "\n";
        }
    }
    oss << "\n";

    // Token usage summary
    oss << "Token Usage Summary:\n";
    auto stats = tracker.GetTotalStats();
    oss << "  Total tokens: " << stats.total_tokens << "\n";
    oss << "  Total cost: $" << std::fixed << std::setprecision(4) << stats.cost_usd << "\n";
    oss << "\n";

    // Configuration
    oss << "Configuration:\n";
    auto& config = ProsophorConfig::GetInstance();
    oss << "  Default role(s): " << JoinDefaultRoles(config.default_role) << "\n";
    oss << "  Log level: " << config.log_level << "\n";

    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdEffort(const CommandContext&, const std::vector<std::string>& args) {
    if (args.empty()) {
        // Show current effort level
        auto current = EffortConfig::GetCurrent();
        std::ostringstream oss;
        oss << "Current effort level: " << EffortConfig::ToString(current) << "\n";
        oss << "\n" << EffortConfig::Description(current) << "\n";
        oss << "\nValid levels:\n";
        for (const auto& level : EffortConfig::GetValidLevels()) {
            oss << "  " << level << " - " << EffortConfig::Description(EffortConfig::ParseLevel(level)) << "\n";
        }
        return CommandResult::Ok(oss.str());
    }

    // Set new effort level
    std::string level_str = args[0];
    if (!EffortConfig::IsValidLevel(level_str)) {
        return CommandResult::Fail("Invalid effort level: " + level_str +
                                   ". Valid levels: low, medium, high, max, auto");
    }

    EffortConfig::SetFromString(level_str);

    std::ostringstream oss;
    oss << "Effort level set to: " << level_str << "\n";
    oss << "\n" << EffortConfig::Description(EffortConfig::ParseLevel(level_str)) << "\n";

    // Note about model compatibility
    if (level_str == "max") {
        oss << "\nNote: 'max' effort requires Claude Opus 4.6 for best results.\n";
    }

    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdPlan(const CommandContext&, const std::vector<std::string>& args) {
    auto& plan_manager = prosophor::PlanModeManager::GetInstance();
    std::ostringstream oss;

    if (args.empty()) {
        // Show current plan status
        if (!plan_manager.IsInPlanMode()) {
            oss << "Not in plan mode.\n";
            oss << "\nUse /plan enter to start a new plan.\n";
        } else {
            auto* plan = plan_manager.GetCurrentPlan();
            if (!plan) {
                oss << "In plan mode but no active plan.\n";
            } else {
                oss << plan_manager.GetPlanAsMarkdown();
            }
        }
        return CommandResult::Ok(oss.str());
    }

    const std::string& subcommand = args[0];

    if (subcommand == "enter") {
        plan_manager.EnterPlanMode();
        plan_manager.CreatePlan("New Plan", "Planning mode activated");
        return CommandResult::Ok("Entered plan mode. Use /plan add <description> to add steps.\n"
                                 "Use /plan approve when ready to execute.");
    }

    if (subcommand == "exit") {
        plan_manager.ExitPlanMode();
        return CommandResult::Ok("Exited plan mode.");
    }

    if (subcommand == "add" && args.size() >= 2) {
        if (!plan_manager.IsInPlanMode()) {
            return CommandResult::Fail("Not in plan mode. Use /plan enter first.");
        }
        std::string description = args[1];
        for (size_t i = 2; i < args.size(); i++) {
            description += " " + args[i];
        }
        plan_manager.AddStep(description);
        return CommandResult::Ok("Added step: " + description);
    }

    if (subcommand == "approve") {
        if (!plan_manager.IsInPlanMode()) {
            return CommandResult::Fail("Not in plan mode.");
        }
        plan_manager.ApprovePlan();
        return CommandResult::Ok("Plan approved. Ready to execute.");
    }

    if (subcommand == "reject") {
        if (!plan_manager.IsInPlanMode()) {
            return CommandResult::Fail("Not in plan mode.");
        }
        plan_manager.RejectPlan();
        return CommandResult::Ok("Plan rejected.");
    }

    if (subcommand == "list") {
        if (!plan_manager.IsInPlanMode()) {
            return CommandResult::Fail("Not in plan mode.");
        }
        oss << plan_manager.GetPlanAsMarkdown();
        return CommandResult::Ok(oss.str());
    }

    if (subcommand == "clear") {
        plan_manager.ClearPlan();
        return CommandResult::Ok("Plan cleared.");
    }

    return CommandResult::Fail("Unknown plan subcommand. Use: enter, exit, add, approve, reject, list, clear");
}

CommandResult CommandRegistry::CmdAutoCommit(const CommandContext&, const std::vector<std::string>& args) {
    std::ostringstream oss;
    bool do_review = false;
    bool do_all = false;

    // Parse arguments
    for (const auto& arg : args) {
        if (arg == "--review") {
            do_review = true;
        } else if (arg == "-a" || arg == "--all") {
            do_all = true;
        }
    }

    // Step 1: Get git diff
    std::string diff_cmd = "git diff --cached";
    if (do_all) {
        diff_cmd = "git diff HEAD";
    }
    diff_cmd += " 2>&1";

    FILE* pipe = popen(diff_cmd.c_str(), "r");
    if (!pipe) {
        return CommandResult::Fail("Failed to execute git diff");
    }

    std::string diff_output;
    char buffer[4096];
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        diff_output += buffer;
    }
    pclose(pipe);

    if (diff_output.empty() || diff_output.find("diff --git") == std::string::npos) {
        // Check if there are any changes at all
        std::string status_cmd = "git status --porcelain 2>&1";
        pipe = popen(status_cmd.c_str(), "r");
        std::string status_output;
        while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
            status_output += buffer;
        }
        pclose(pipe);

        if (status_output.empty()) {
            return CommandResult::Ok("Nothing to commit, working tree clean.");
        }
    }

    // Step 2: Analyze diff and generate commit message
    oss << "=== Changes Summary ===\n\n";

    // Parse diff to get changed files
    std::set<std::string> changed_files;
    std::vector<std::string> added_lines;
    std::vector<std::string> removed_lines;

    std::istringstream diff_stream(diff_output);
    std::string line;
    while (std::getline(diff_stream, line)) {
        if (line.find("diff --git") == 0) {
            // Extract file path from b/ side
            size_t b_pos = line.find(" b/");
            if (b_pos != std::string::npos) {
                std::string file = line.substr(b_pos + 3);
                changed_files.insert(file);
            }
        } else if (line.find("+++") == 0) {
            oss << "Modified: " << line.substr(4) << "\n";
        } else if (line[0] == '+' && line.size() > 1 && line[1] != '+') {
            added_lines.push_back(line);
        } else if (line[0] == '-' && line.size() > 1 && line[1] != '-') {
            removed_lines.push_back(line);
        }
    }

    oss << "\nStatistics:\n";
    oss << "  Files changed: " << changed_files.size() << "\n";
    oss << "  Lines added: " << added_lines.size() << "\n";
    oss << "  Lines removed: " << removed_lines.size() << "\n";

    // Generate commit message based on changes
    std::string commit_message;

    // Determine commit message based on file types
    bool has_cpp = false, has_header = false, has_md = false, has_test = false;
    for (const auto& file : changed_files) {
        if (file.find(".cc") != std::string::npos || file.find(".cpp") != std::string::npos) {
            has_cpp = true;
        }
        if (file.find(".h") != std::string::npos) {
            has_header = true;
        }
        if (file.find(".md") != std::string::npos) {
            has_md = true;
        }
        if (file.find("test") != std::string::npos || file.find(".test.") != std::string::npos) {
            has_test = true;
        }
    }

    // Generate subject line
    if (has_test) {
        commit_message = "Add tests";
    } else if (has_md) {
        commit_message = "Update documentation";
    } else if (has_header && has_cpp) {
        commit_message = "Update implementation and headers";
    } else if (has_cpp) {
        commit_message = "Update implementation";
    } else {
        commit_message = "Update codebase";
    }

    // Add file list to commit message
    if (changed_files.size() <= 5) {
        for (const auto& file : changed_files) {
            commit_message += " - " + file;
        }
    } else {
        commit_message += " (" + std::to_string(changed_files.size()) + " files)";
    }

    oss << "\n=== Suggested Commit MessageSchema ===\n";
    oss << commit_message << "\n";

    if (do_review) {
        oss << "\nReview mode. Please confirm the changes above.\n";
        oss << "Run '/auto-commit -a' to commit with this message, or '/commit -m \"" << commit_message << "\"' to commit manually.\n";
        return CommandResult::Ok(oss.str());
    }

    // Step 3: Execute commit
    oss << "\n=== Committing ===\n";

    std::string commit_cmd = "git commit ";
    if (do_all) commit_cmd += "-a ";
    commit_cmd += "-m \"" + commit_message + "\" 2>&1";

    pipe = popen(commit_cmd.c_str(), "r");
    std::string commit_output;
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        commit_output += buffer;
    }
    int status = pclose(pipe);

    if (status != 0) {
        if (commit_output.find("nothing to commit") != std::string::npos) {
            return CommandResult::Ok("Nothing to commit, working tree clean.");
        }
        return CommandResult::Fail("Commit failed: " + commit_output);
    }

    oss << commit_output << "\n";
    oss << "\nSuccessfully committed with message:\n  " << commit_message << "\n";

    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdMemory(const CommandContext& ctx, const std::vector<std::string>& args) {
    std::ostringstream oss;

    // Get memory manager - use workspace from context
    std::filesystem::path workspace;
    if (ctx.workspace.empty()) {
        workspace = std::filesystem::current_path();
    } else {
        workspace = ctx.workspace;
    }
    prosophor::MemoryManager mem_mgr(workspace);

    if (args.empty() || args[0] == "list") {
        // List memory entries
        oss << "=== Long-term Memory ===\n\n";

        // List daily memory files
        std::filesystem::path memory_dir = mem_mgr.GetBaseDir() / "memory";
        if (!DirExists(memory_dir.string())) {
            return CommandResult::Ok("No memory entries found. Use /memory add <note> to create one.");
        }

        std::vector<std::filesystem::directory_entry> entries;
        for (const auto& entry : std::filesystem::directory_iterator(memory_dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                entries.push_back(entry);
            }
        }

        // Sort by date (newest first)
        std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) {
            return a.path().filename() > b.path().filename();
        });

        if (entries.empty()) {
            return CommandResult::Ok("No memory entries found.");
        }

        oss << "Memory entries (" << entries.size() << "):\n\n";
        for (size_t i = 0; i < std::min(entries.size(), size_t(10)); ++i) {
            const auto& entry = entries[i];
            std::string filename = entry.path().filename().string();
            oss << "  " << (i + 1) << ". " << filename.substr(0, filename.size() - 3) << "\n";
        }

        if (entries.size() > 10) {
            oss << "\n  ... and " << (entries.size() - 10) << " more entries.\n";
        }

        return CommandResult::Ok(oss.str());
    }

    if (args[0] == "add" && args.size() >= 2) {
        // Add memory entry
        std::string content;
        for (size_t i = 1; i < args.size(); ++i) {
            if (i > 1) content += " ";
            content += args[i];
        }

        mem_mgr.SaveDailyMemory(content);
        return CommandResult::Ok("Memory entry saved.");
    }

    if (args[0] == "search" && args.size() >= 2) {
        // Search memory
        std::string query;
        for (size_t i = 1; i < args.size(); ++i) {
            if (i > 1) query += " ";
            query += args[i];
        }

        auto results = mem_mgr.SearchMemory(query);
        if (results.empty()) {
            return CommandResult::Ok("No memory entries found matching: " + query);
        }

        oss << "Search results for '" << query << "' (" << results.size() << "):\n\n";
        for (size_t i = 0; i < std::min(results.size(), size_t(5)); ++i) {
            oss << (i + 1) << ". " << results[i] << "\n\n";
        }

        return CommandResult::Ok(oss.str());
    }

    if (args[0] == "delete" && args.size() >= 2) {
        // Delete memory entry (by date)
        std::string date = args[1];
        std::filesystem::path memory_file = mem_mgr.GetBaseDir() / "memory" / (date + ".md");

        if (FileExists(memory_file.string())) {
            std::filesystem::remove(memory_file);
            return CommandResult::Ok("Memory entry deleted: " + date);
        }
        return CommandResult::Fail("Memory entry not found: " + date);
    }

    return CommandResult::Fail("Unknown memory subcommand. Use: list, add, search, delete");
}

CommandResult CommandRegistry::CmdSummary(const CommandContext& ctx, const std::vector<std::string>& args) {
    (void)ctx;  // Mark as intentionally unused
    std::ostringstream oss;
    bool brief = false;
    bool detailed = false;

    // Parse arguments
    for (const auto& arg : args) {
        if (arg == "--brief") {
            brief = true;
        } else if (arg == "--detailed") {
            detailed = true;
        }
    }

    auto& session_mgr = AgentSessionManager::GetInstance();
    std::string session_id = session_mgr.GetLastSessionId();

    if (session_id.empty()) {
        return CommandResult::Ok("No active session found.");
    }

    // Get session from memory
    const auto* session = session_mgr.GetSession(session_id);
    if (!session) {
        return CommandResult::Fail("Failed to get session: " + session_id);
    }

    oss << "=== Session Summary ===\n\n";
    oss << "Session ID: " << session->GetSessionId() << "\n";
    oss << "Role: " << session->GetRole()->id << "\n";
    oss << "Task: " << session->GetTaskDescription() << "\n";

    if (!session->GetWorkingDirectory().empty()) {
        oss << "Working Directory: " << session->GetWorkingDirectory() << "\n";
    }

    // Count statistics
    int user_messages = 0, assistant_messages = 0, tool_calls = 0;

    for (const auto& msg : session->GetMessages()) {
        if (msg.role == "user") {
            user_messages++;
        } else if (msg.role == "assistant") {
            assistant_messages++;
            for (const auto& content : msg.content) {
                if (content.type == "tool_use") {
                    tool_calls++;
                }
            }
        }
    }

    oss << "\nStatistics:\n";
    oss << "  User messages: " << user_messages << "\n";
    oss << "  Assistant messages: " << assistant_messages << "\n";
    oss << "  Tool calls: " << tool_calls << "\n";

    // Token usage - use global stats
    auto& tracker = TokenTracker::GetInstance();
    auto total_stats = tracker.GetExtendedTotalStats();

    oss << "\nToken Usage:\n";
    oss << "  Input tokens: " << total_stats.prompt_tokens << "\n";
    oss << "  Output tokens: " << total_stats.completion_tokens << "\n";
    oss << "  Total tokens: " << total_stats.total_tokens << "\n";
    oss << "  Cost: $" << std::fixed << std::setprecision(4) << tracker.GetTotalEstimatedCost() << "\n";

    if (detailed && !session->GetMessages().empty()) {
        oss << "\n=== Recent Messages ===\n\n";
        int start = std::max(0, static_cast<int>(session->GetMessages().size()) - 10);
        for (size_t i = start; i < session->GetMessages().size(); ++i) {
            const auto& msg = session->GetMessages()[i];
            oss << "[" << msg.role << "]: ";
            if (!msg.content.empty() && msg.content[0].type == "text") {
                std::string text = msg.content[0].text;
                if (text.size() > 100) {
                    text = text.substr(0, 97) + "...";
                }
                oss << text << "\n";
            } else {
                oss << "(no text content)\n";
            }
        }
    }

    if (brief) {
        oss << "\n[Brief mode: use --detailed for more info]\n";
    }

    return CommandResult::Ok(oss.str());
}

// ==================== Additional Command Handlers ====================

CommandResult CommandRegistry::CmdRoles(const CommandContext&, const std::vector<std::string>&) {
    std::ostringstream oss;
    oss << "Available roles:\n";
    std::string roles_dir = "config/.prosophor/roles";
    if (DirExists(roles_dir)) {
        for (const auto& entry : std::filesystem::directory_iterator(roles_dir)) {
            if (entry.is_regular_file() && entry.path().extension() == ".json") {
                std::string role_id = entry.path().stem().string();
                oss << "  " << role_id << "\n";
            }
        }
    } else {
        oss << "  (roles directory not found: " << roles_dir << ")\n";
    }
    oss << "\nUsage: /role <role_id>  e.g., /role coder\n";
    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdRole(const CommandContext& ctx, const std::vector<std::string>& args) {
    auto& config = ProsophorConfig::GetInstance();

    if (args.empty()) {
        // Show current role
        std::ostringstream oss;
        oss << "Current role configuration:\n";
        oss << "  Default role(s): " << JoinDefaultRoles(config.default_role) << "\n";

        // Show actual runtime config from AgentSession
        if (ctx.agent_session && ctx.agent_session->GetRole()) {
            oss << "\n  Current session role: " << ctx.agent_session->GetRole()->id << "\n";
            oss << "    Provider: " << ctx.agent_session->GetRole()->provider_prot << "\n";
            oss << "    Model: " << ctx.agent_session->GetRole()->model << "\n";
            oss << "    Temperature: " << ctx.agent_session->GetRole()->temperature << "\n";
            oss << "    Max tokens: " << ctx.agent_session->GetRole()->max_tokens << "\n";
        }

        // List available roles
        oss << "\nAvailable roles:\n";
        std::string roles_dir = "config/.prosophor/roles";
        if (DirExists(roles_dir)) {
            for (const auto& entry : std::filesystem::directory_iterator(roles_dir)) {
                if (entry.is_regular_file() && entry.path().extension() == ".json") {
                    std::string role_id = entry.path().stem().string();
                    bool is_default = std::find(config.default_role.begin(), config.default_role.end(), role_id) != config.default_role.end();
                    std::string marker = is_default ? " > " : "   ";
                    oss << marker << role_id << "\n";
                }
            }
        }
        oss << "\nUsage: /role <role_id>  e.g., /role coder\n";

        return CommandResult::Ok(oss.str());
    }

    // Change default role
    std::string new_role_id = args[0];

    // Validate role exists
    std::string role_path = "config/.prosophor/roles/" + new_role_id + ".json";
    if (!FileExists(role_path)) {
        return CommandResult::Fail("Unknown role: " + new_role_id);
    }

    // Update default_role in config (replace first entry, or create new)
    auto& mutable_config = ProsophorConfig::GetInstance();
    if (mutable_config.default_role.empty()) {
        mutable_config.default_role.push_back(new_role_id);
    } else {
        mutable_config.default_role[0] = new_role_id;
    }

    // Save config to file
    mutable_config.SaveToFile();

    std::ostringstream oss;
    oss << "Switched to role: " << new_role_id << "\n";
    oss << "Configuration saved.\n";
    oss << "Note: Role changes apply to new sessions. Current session uses its original role configuration.";
    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdAutomation(const CommandContext&,
                                             const std::vector<std::string>& args) {
    auto& config = ProsophorConfig::GetInstance();
    const auto status_text = [&config]() {
        std::ostringstream oss;
        oss << "Automation（默认零配置，普通用户无需改 JSON）:\n"
            << "  browser: " << (config.browser.enabled ? "on" : "off")
            << "，窗口=" << (config.browser.visible ? "显示" : "隐藏")
            << "，端口=" << config.browser.port
            << "（自动探测/复用），Chrome/Edge="
            << (config.browser.executable.empty() ? "自动" : config.browser.executable)
            << "\n"
            << "  desktop: " << (config.desktop.enabled ? "on" : "off")
            << "（Windows），截图≤" << config.desktop.max_image_width << "x"
            << config.desktop.max_image_height
            << "，排除自身窗口=" << (config.desktop.exclude_self_window ? "on" : "off")
            << "，UIA 超时=" << config.desktop.uia_timeout_seconds << "s\n";
        return oss.str();
    };

    if (args.empty() || ToLower(args[0]) == "status") {
        return CommandResult::Ok(
            status_text() +
            "\n用法: /automation browser on|off   启用/停用浏览器工具\n"
            "      /automation browser show|hide 浏览器窗口\n"
            "      /automation desktop on|off    桌面工具（截图/鼠标/键盘）");
    }
    if (args.size() < 2) {
        return CommandResult::Fail(
            "用法: /automation browser on|off|show|hide | desktop on|off");
    }

    const std::string target = ToLower(args[0]);
    const std::string value = ToLower(args[1]);
    auto parse_on_off = [&value](bool& flag) {
        if (value == "on" || value == "true" || value == "1" ||
            value == "enable") {
            flag = true;
            return true;
        }
        if (value == "off" || value == "false" || value == "0" ||
            value == "disable") {
            flag = false;
            return true;
        }
        return false;
    };

    bool changed = false;
    if (target == "browser" || target == "浏览器") {
        if (value == "show" || value == "hide") {
            config.browser.visible = (value == "show");
            changed = true;
        } else if (parse_on_off(config.browser.enabled)) {
            changed = true;
        }
    } else if (target == "desktop" || target == "桌面") {
        changed = parse_on_off(config.desktop.enabled);
    }
    if (!changed) {
        return CommandResult::Fail(
            "无效参数。用法: /automation browser on|off|show|hide | desktop on|off");
    }

    config.SaveToFile();
    return CommandResult::Ok(
        status_text() +
        "\n已保存。enabled 变更需重启应用后工具列表才生效；窗口开关下次 browser_open 生效。");
}

CommandResult CommandRegistry::CmdModel(const CommandContext& ctx, const std::vector<std::string>& args) {
    if (args.empty()) {
        // Show current provider/model configuration
        std::ostringstream oss;
        oss << "Current provider/model configuration:\n";

        if (ctx.agent_session) {
            // Show session-level config
            bool overridden = ctx.agent_session->HasProviderOverride();
            if (overridden) {
                oss << "  Session provider: " << ctx.agent_session->GetRole()->provider_prot
                    << " (switched)" << "\n";
                oss << "  Session model: " << ctx.agent_session->GetRole()->model
                    << " (switched)" << "\n";
            } else if (ctx.agent_session->GetRole()) {
                oss << "  Session provider: " << ctx.agent_session->GetRole()->provider_prot
                    << " (from role)" << "\n";
                oss << "  Session model: " << ctx.agent_session->GetRole()->model
                    << " (from role)" << "\n";
            }

            oss << "\n  Current session: " << ctx.agent_session->GetSessionId() << "\n";
            oss << "  Role: " << ctx.agent_session->GetRole()->id << "\n";
        }

        // Build indexed list of all provider/model combinations
        oss << "\nAvailable models:\n";
        const auto& config = ProsophorConfig::GetInstance();
        size_t global_idx = 0;
        std::set<std::pair<std::string, std::string>> seen;
        for (const auto& [prov_name, prov_config] : config.llm_providers) {
            for (const auto& [model_name, model_config] : prov_config.model_configs) {
                auto key = std::make_pair(prov_name, model_config.model);
                if (!seen.insert(key).second) continue;
                oss << "  [" << global_idx << "] " << std::left << std::setw(14) << prov_name
                    << model_config.model << "\n";
                ++global_idx;
            }
        }
        oss << "\nUsage:\n";
        oss << "  /model <idx>                    - Switch to model by index\n";
        oss << "  /model <provider>               - Switch provider (keeps current model)\n";
        oss << "  /model <provider> <model>       - Switch provider and model\n";

        return CommandResult::Ok(oss.str());
    }

    // Check if first arg is a numeric index into the model list
    bool is_index = !args[0].empty() && std::all_of(args[0].begin(), args[0].end(), ::isdigit);
    if (is_index) {
        size_t idx = std::stoul(args[0]);
        // Rebuild the deduped index (same logic as listing)
        std::vector<std::pair<std::string, std::string>> deduped;
        {
            std::set<std::pair<std::string, std::string>> seen_dedup;
            const auto& config = ProsophorConfig::GetInstance();
            for (const auto& [prov_name, prov_config] : config.llm_providers) {
                for (const auto& [model_name, model_config] : prov_config.model_configs) {
                    auto key = std::make_pair(prov_name, model_config.model);
                    if (seen_dedup.insert(key).second) {
                        deduped.emplace_back(prov_name, model_config.model);
                    }
                }
            }
        }
        if (idx >= deduped.size()) {
            return CommandResult::Fail("Invalid model index: " + args[0] + ". Use /model to list available models.");
        }
        auto& found = deduped[idx];
        if (ctx.agent_session) {
            ctx.agent_session->ApplyProviderOverride(found.first, found.second);
            std::ostringstream oss;
            oss << "Switched to [" << idx << "] " << found.first << " / " << found.second << "\n";
            oss << "Note: This override applies to the current session only.\n";
            oss << "New sessions will use the role's default provider configuration.";
            return CommandResult::Ok(oss.str());
        }
        return CommandResult::Fail("No active session to switch provider for");
    }

    // Change provider/model
    std::string new_provider = args[0];
    std::string new_model = args.size() > 1 ? args[1] : "";

    // Validate provider exists in config (not in router, which silently falls back to default)
    const auto& cfg = ProsophorConfig::GetInstance();
    if (cfg.llm_providers.find(new_provider) == cfg.llm_providers.end()) {
        return CommandResult::Fail("Unknown provider: " + new_provider
            + ". Available providers: " + [&](){ std::string s; for (auto& [n,_] : cfg.llm_providers) { if (!s.empty()) s+=", "; s+=n; } return s; }());
    }

    // Apply override to current session
    if (ctx.agent_session) {
        ctx.agent_session->ApplyProviderOverride(new_provider, new_model);

        std::ostringstream oss;
        oss << "Switched provider to: " << new_provider << "\n";
        if (!new_model.empty()) {
            oss << "Model: " << new_model << "\n";
        }
        oss << "Note: This override applies to the current session only.\n";
        oss << "New sessions will use the role's default provider configuration.";
        return CommandResult::Ok(oss.str());
    }

    return CommandResult::Fail("No active session to switch provider for");
}

CommandResult CommandRegistry::CmdPermissions(const CommandContext&, const std::vector<std::string>& args) {
    auto& perm_mgr = PermissionManager::GetInstance();

    if (args.empty() || args[0] == "list") {
        // Show current permission rules
        std::ostringstream oss;
        oss << "=== Permission Rules ===\n\n";
        oss << "Current mode: " << perm_mgr.GetMode() << "\n\n";

        auto allow_rules = perm_mgr.GetAllowRules();
        auto deny_rules = perm_mgr.GetDenyRules();
        auto ask_rules = perm_mgr.GetAskRules();

        if (allow_rules.empty() && deny_rules.empty() && ask_rules.empty()) {
            oss << "No custom permission rules configured.\n";
            oss << "Default behavior: Ask for confirmation on potentially dangerous operations.\n";
        } else {
            if (!allow_rules.empty()) {
                oss << "Always Allow (" << allow_rules.size() << " rules):\n";
                for (const auto& rule : allow_rules) {
                    oss << "  - " << rule.tool_name;
                    if (!rule.command_pattern.empty()) oss << " (cmd: " << rule.command_pattern << ")";
                    if (!rule.path_pattern.empty()) oss << " (path: " << rule.path_pattern << ")";
                    oss << "\n";
                }
                oss << "\n";
            }

            if (!deny_rules.empty()) {
                oss << "Always Deny (" << deny_rules.size() << " rules):\n";
                for (const auto& rule : deny_rules) {
                    oss << "  - " << rule.tool_name;
                    if (!rule.command_pattern.empty()) oss << " (cmd: " << rule.command_pattern << ")";
                    if (!rule.path_pattern.empty()) oss << " (path: " << rule.path_pattern << ")";
                    oss << "\n";
                }
                oss << "\n";
            }

            if (!ask_rules.empty()) {
                oss << "Always Ask (" << ask_rules.size() << " rules):\n";
                for (const auto& rule : ask_rules) {
                    oss << "  - " << rule.tool_name;
                    if (!rule.command_pattern.empty()) oss << " (cmd: " << rule.command_pattern << ")";
                    if (!rule.path_pattern.empty()) oss << " (path: " << rule.path_pattern << ")";
                    oss << "\n";
                }
                oss << "\n";
            }
        }

        oss << "\nUse /permissions clear to reset all rules.\n";
        return CommandResult::Ok(oss.str());
    }

    if (args[0] == "clear") {
        perm_mgr.ClearRules();
        return CommandResult::Ok("All permission rules have been cleared.\n");
    }

    return CommandResult::Fail("Unknown permissions subcommand. Use: list, clear");
}

CommandResult CommandRegistry::CmdHistory(const CommandContext&, const std::vector<std::string>& args) {
    auto& session_mgr = AgentSessionManager::GetInstance();

    int count = 10;  // Default to last 10 messages
    if (!args.empty()) {
        try {
            count = std::stoi(args[0]);
            if (count < 1) count = 10;
            if (count > 100) count = 100;
        } catch (...) {
            return CommandResult::Fail("Invalid count value. Use a number between 1 and 100.");
        }
    }

    std::ostringstream oss;
    oss << "=== Recent Commands History ===\n\n";

    // For now, show a simple message since we don't have persistent command history
    oss << "Command history is maintained by your shell.\n";
    oss << "Use shell history commands:\n";
    oss << "  - Up/Down arrows to navigate\n";
    oss << "  - Ctrl+R to search history\n";
    oss << "  - 'history' command (on POSIX shells)\n\n";

    oss << "Recent sessions:\n";
    auto sessions = session_mgr.ListSessions();
    int display_count = std::min(static_cast<int>(sessions.size()), count);
    for (int i = 0; i < display_count; ++i) {
        const auto* session = session_mgr.GetSession(sessions[i]);
        if (!session) continue;
        oss << "  " << (i + 1) << ". " << session->GetSessionId();
        oss << " (role: " << session->GetRole()->id << ")";
        if (!session->GetTaskDescription().empty()) {
            oss << " - " << session->GetTaskDescription();
        }
        oss << " (" << session->GetMessages().size() << " messages)\n";
    }

    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdBye([[maybe_unused]] const CommandContext& ctx, [[maybe_unused]] const std::vector<std::string>& args) {
    // The actual exit is handled by AgentCommander::HandleCommand
    // This command just provides a friendly message
    return CommandResult::Ok("Goodbye!");
}

// /server removed — local model now runs in-process via LocalModelProvider

CommandResult CommandRegistry::CmdSetup(const CommandContext&, const std::vector<std::string>&) {
    std::ostringstream oss;
    oss << "=== Local Model Setup (in-process llama.cpp) ===\n\n";

    // 1. Scan for .gguf model files
    std::vector<std::string> found_models;
    std::vector<std::string> scan_dirs = {
        ".",
        std::string(std::getenv("HOME") ? std::getenv("HOME") : "") + "/.prosophor/models",
        "../llamacpp_model",
        "../models"
    };

    for (const auto& dir : scan_dirs) {
        if (dir.empty()) continue;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
            if (entry.path().extension() == ".gguf") {
                found_models.push_back(entry.path().string());
            }
        }
    }

    // Also search recursively in common locations
    for (const auto& dir : {".", "../llamacpp_model"}) {
        std::error_code ec;
        if (!DirExists(dir)) continue;
        for (auto it = std::filesystem::recursive_directory_iterator(dir, ec);
             it != std::filesystem::recursive_directory_iterator(); ++it) {
            if (it->path().extension() == ".gguf") {
                found_models.push_back(it->path().string());
            }
        }
    }

    // Deduplicate
    std::sort(found_models.begin(), found_models.end());
    found_models.erase(std::unique(found_models.begin(), found_models.end()), found_models.end());

    if (found_models.empty()) {
        oss << "[!] No .gguf model files found.\n";
        oss << "    Download a model:\n";
        oss << "      wget https://huggingface.co/bartowski/<model>-GGUF/resolve/main/<model>.gguf\n";
        oss << "    Or copy to ~/.prosophor/models/\n\n";
        oss << "After placing a model, re-run /setup\n";
        return CommandResult::Fail(oss.str());
    }

    oss << "[+] Found " << found_models.size() << " model(s):\n";
    for (size_t i = 0; i < found_models.size(); ++i) {
        auto model_size = std::filesystem::file_size(found_models[i]) / (1024LL * 1024LL * 1024LL);
        oss << "    " << (i + 1) << ". " << found_models[i]
            << " (" << model_size << " GB)\n";
    }
    oss << "\n";

    // 2. Auto-select largest model
    std::string selected_model = found_models[0];
    uintmax_t max_size = std::filesystem::file_size(found_models[0]);
    for (const auto& m : found_models) {
        uintmax_t sz = std::filesystem::file_size(m);
        if (sz > max_size) {
            max_size = sz;
            selected_model = m;
        }
    }
    oss << "[+] Selected model: " << selected_model << "\n\n";

    // 3. Hardware detection (CPU-only for now)
    bool gpu_enable = false;
    int threads = static_cast<int>(std::thread::hardware_concurrency());
    if (threads == 0) threads = 4;
    oss << "[+] Hardware detection:\n";
    oss << "    GPU offload: " << (gpu_enable ? "yes" : "no") << "\n";
    oss << "    Threads: " << threads << "\n\n";

    // 4. Write config
    LlamacppModelConfig lm;
    lm.model_path = selected_model;
    lm.n_gpu_layers = gpu_enable ? -1 : 0;
    lm.threads = threads;
    lm.auto_start = true;

    std::string config_path = ProsophorConfig::DefaultConfigPath();
    auto json = prosophor::ReadJson(config_path).value_or(nlohmann::json::object());
    json["llamacpp_models"] = nlohmann::json::array({lm.ToJson()});
    prosophor::WriteJson(config_path, json, 2);

    oss << "[+] Configuration saved to " << config_path << "\n";
    oss << "    Model will load in-process on next restart.\n";
    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdWorkspace(const CommandContext& ctx, const std::vector<std::string>& args) {
    if (args.empty()) {
        std::ostringstream oss;
        oss << "Current workspace: " << ctx.workspace << "\n";
        oss << "Usage: /workspace <path> to change workspace";
        return CommandResult::Ok(oss.str());
    }

    std::string new_path = args[0];
    if (!new_path.empty() && new_path[0] == '~') {
        new_path = ExpandHome(new_path);
    }

    new_path = std::filesystem::absolute(new_path).string();

    if (!DirExists(new_path)) {
        return CommandResult::Fail("Path does not exist: " + new_path);
    }

    auto* engine = static_cast<AgentEngine*>(ctx.user_data);
    if (!engine) {
        return CommandResult::Fail("No active engine instance");
    }

    engine->ChangeWorkspace(new_path);

    std::ostringstream oss;
    oss << "Workspace changed to: " << new_path;
    return CommandResult::Ok(oss.str());
}

CommandResult CommandRegistry::CmdUpdate(const CommandContext&, const std::vector<std::string>&) {
    auto& updater = UpdateChecker::Instance();
    if (!updater.IsCheckDone()) {
        return CommandResult::Ok("Update check in progress...");
    }

    switch (updater.GetResult()) {
        case CheckResult::kNoUpdate:
            return CommandResult::Ok("Already up to date (v" PROSOPHOR_VERSION ").");
        case CheckResult::kUpdateReady: {
            auto release = updater.GetLatestRelease();
            std::ostringstream oss;
            oss << "Update available: " << release.tag_name << "\n";
            oss << "Current version: v" PROSOPHOR_VERSION << "\n";
            if (!release.release_notes.empty()) {
                std::string notes = release.release_notes;
                if (notes.length() > 500) notes = notes.substr(0, 497) + "...";
                oss << "\nRelease notes:\n" << notes << "\n";
            }
            oss << "\nDownload: " << release.download_url;
            return CommandResult::Ok(oss.str());
        }
        case CheckResult::kNoNetwork:
            return CommandResult::Fail("No network connection. Please check your network and try again.");
        case CheckResult::kCheckFailed:
            return CommandResult::Fail("Update check failed. Please try again later.");
    }
    return CommandResult::Ok("Update check completed.");
}

}  // namespace prosophor
