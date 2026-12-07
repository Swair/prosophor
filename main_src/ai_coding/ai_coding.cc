// Copyright 2026 Prosophor Contributors
// SPDX-License-Identifier: Apache-2.0

#include "ai_coding.h"

#include <csignal>
#include <cctype>
#include <filesystem>
#include <iostream>
#include <sstream>
#include "banner.h"
#include "prosophor_core/public/agent_engine.h"
#include "common/constants.h"
#include "common/file_utils.h"
#include "common/log_wrapper.h"
#include "platform/platform.h"
#include "platform/input_handler.h"

namespace prosophor {

namespace {

AiCoding* g_tui_ptr = nullptr;

void SignalHandler(int /*sig*/) {
    if (g_tui_ptr) g_tui_ptr->Stop();
}

std::pair<std::string, std::vector<std::string>> ParseCommand(const std::string& line) {
    std::istringstream iss(line.substr(1));
    std::string cmd;
    iss >> cmd;
    std::vector<std::string> args;
    std::string arg;
    while (iss >> arg) args.push_back(arg);
    return {cmd, args};
}

/// 视觉 provider 支持的扩展名（与 providers/llm/image_utils 的 MIME 推断一致）。
bool HasImageExtension(const std::string& path) {
    std::string ext = std::filesystem::path(path).extension().string();
    for (auto& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" ||
           ext == ".gif";
}

std::string StripQuotes(const std::string& text) {
    if (text.size() >= 2 && ((text.front() == '"' && text.back() == '"') ||
                             (text.front() == '\'' && text.back() == '\''))) {
        return text.substr(1, text.size() - 2);
    }
    return text;
}

std::string ResolveImagePath(const std::string& raw) {
    return ExpandHome(StripQuotes(raw));
}

bool IsExistingImage(const std::string& raw) {
    const std::string path = ResolveImagePath(raw);
    std::error_code ec;
    return HasImageExtension(path) && std::filesystem::is_regular_file(path, ec);
}

/// 从输入行里挑出「存在的图片文件路径」并移除该 token（拖拽/粘贴路径即可附图）。
std::vector<std::string> ExtractImagePaths(std::string& text) {
    std::vector<std::string> paths;
    std::string remaining;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() &&
               std::isspace(static_cast<unsigned char>(text[i]))) {
            remaining += text[i];
            ++i;
        }
        if (i >= text.size()) break;

        std::string token;
        const bool quoted = text[i] == '"' || text[i] == '\'';
        if (quoted) {
            const char quote = text[i++];
            while (i < text.size() && text[i] != quote) token += text[i++];
            if (i < text.size()) ++i;
        } else {
            while (i < text.size() &&
                   !std::isspace(static_cast<unsigned char>(text[i]))) {
                token += text[i++];
            }
        }

        if (IsExistingImage(token)) {
            paths.push_back(ResolveImagePath(token));
        } else {
            remaining += quoted ? ("\"" + token + "\"") : token;
        }
    }

    // 去掉首尾空白
    const size_t begin = remaining.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) {
        text.clear();
    } else {
        const size_t end = remaining.find_last_not_of(" \t\r\n");
        text = remaining.substr(begin, end - begin + 1);
    }
    return paths;
}

void PrintAttachmentTray(const std::vector<std::string>& images) {
    if (images.empty()) return;
    std::cout << ColorCode::kCyan << "[附件 " << images.size() << " 张]"
              << ColorCode::kReset << std::endl;
    for (size_t i = 0; i < images.size(); ++i) {
        std::cout << "  " << (i + 1) << ". " << images[i] << std::endl;
    }
}

}  // namespace

AiCoding& AiCoding::GetInstance() {
    static AiCoding instance;
    return instance;
}

void AiCoding::RegisterCallbacks() {
    auto& engine = AgentEngine::GetInstance();

    engine.SetOutputCallback(
        [this](const std::string& session_id, const std::string& /*role_id*/,
               AgentRuntimeState state, const std::string& state_msg,
               const std::optional<MessageSchema>& reply, const std::string& delta) {
            // 主动触发会话在后台运行，不把它的流式帧混进用户终端
            if (session_id != session_id_) return;
            switch (state) {
                case AgentRuntimeState::BEGINNING:
                    break;
                case AgentRuntimeState::STREAM_THINKING_START:
                    std::cout << ColorCode::kCyan << "\n<thinking> " << ColorCode::kReset << std::flush;
                    break;
                case AgentRuntimeState::STREAM_THINKING:
                    // 流式帧增量在 delta 参数(思考增量)
                    std::cout << ColorCode::kGray << delta << ColorCode::kReset << std::flush;
                    break;
                case AgentRuntimeState::STREAM_THINKING_END:
                    std::cout << ColorCode::kCyan << " </thinking>\n" << ColorCode::kReset << std::flush;
                    break;
                case AgentRuntimeState::STREAM_CONTENT_START:
                    std::cout << ColorCode::kGreen << "● " << ColorCode::kReset << std::flush;
                    break;
                case AgentRuntimeState::STREAM_CONTENT_TYPING:
                    // 流式帧增量在 delta 参数(正文增量)
                    std::cout << delta << std::flush;
                    break;
                case AgentRuntimeState::STREAM_CONTENT_END:
                    std::cout << ColorCode::kGray << "\n●" << ColorCode::kReset << std::flush;
                    break;
                case AgentRuntimeState::STREAM_TOOL_START:
                    std::cout << ColorCode::kGreen << "." << ColorCode::kReset << std::flush;
                    break;
                case AgentRuntimeState::STREAM_TOOL:
                    std::cout << ColorCode::kGray << "." << ColorCode::kReset << std::flush;
                    break;
                case AgentRuntimeState::STREAM_TOOL_END:
                    std::cout << ColorCode::kRed << "." << ColorCode::kReset << std::flush;
                    break;
                case AgentRuntimeState::EXECUTING_TOOL:
                    std::cout << ColorCode::kCyan << "<executing tool> " << ColorCode::kReset << ColorCode::kGray << state_msg << ColorCode::kReset << std::endl;
                    break;
                case AgentRuntimeState::STREAM_MODE_COMPLETE:
                    std::cout << ColorCode::kGray << "\n●●> " << ColorCode::kReset << std::flush;
                    break;
                case AgentRuntimeState::COMPLETE:
                    if (reply) std::cout << ColorCode::kGreen << "● " << ColorCode::kReset << reply->text() << std::endl;
                    break;
                case AgentRuntimeState::STATE_ERROR:
                    std::cout << ColorCode::kRed << "● " << state_msg.c_str() << ColorCode::kReset << std::endl;
                    break;
                default:
                    break;
            }
        });

    engine.SetProactiveMessageCallback(
        [](const std::string& source, const std::string& role_id,
           const std::string& /*session_id*/, const std::string& text) {
            std::cout << "\n" << ColorCode::kCyan << "[主动] " << ColorCode::kReset
                      << "(" << source << " / " << role_id << ") " << text << std::endl;
        });

    engine.SetPermissionCallback(
        [](const std::string& tool_name, const nlohmann::json& input,
           const std::string& reason) -> bool {
            std::string command_desc;
            if (tool_name == "bash" && input.contains("command")) {
                command_desc = input["command"].get<std::string>();
                if (command_desc.length() > 60) {
                    command_desc = command_desc.substr(0, 57) + "...";
                }
            }
            std::cout << "\n[Permission Required] Tool: " << tool_name;
            if (!command_desc.empty()) std::cout << "  Command: " << command_desc;
            std::cout << "  Reason: " << reason;
            std::cout << "\n  Allow this action? [Y/N]: " << std::flush;
            std::string response = Platform::ReadConsoleLine();
            return response == "y" || response == "Y";
        });
}

void AiCoding::HandleImageCommand(const std::vector<std::string>& args) {
    auto& engine = AgentEngine::GetInstance();
    const std::string sub = args.empty() ? "list" : args[0];

    if (sub == "list") {
        if (pending_images_.empty()) {
            std::cout << "暂无待发图片。用法: /image add <路径>" << std::endl;
        } else {
            PrintAttachmentTray(pending_images_);
        }
        return;
    }
    if (sub == "clear") {
        pending_images_.clear();
        std::cout << "已清空待发图片。" << std::endl;
        return;
    }
    if (sub == "remove") {
        if (args.size() < 2) {
            std::cout << "用法: /image remove <序号>" << std::endl;
            return;
        }
        try {
            const int index = std::stoi(args[1]);
            if (index < 1 || index > static_cast<int>(pending_images_.size())) {
                std::cout << "序号超出范围。" << std::endl;
                return;
            }
            pending_images_.erase(pending_images_.begin() + (index - 1));
            PrintAttachmentTray(pending_images_);
        } catch (const std::exception&) {
            std::cout << "序号必须是整数。" << std::endl;
        }
        return;
    }
    if (sub == "add") {
        std::string raw;
        for (size_t i = 1; i < args.size(); ++i) {
            if (!raw.empty()) raw += " ";
            raw += args[i];
        }
        if (raw.empty()) {
            std::cout << "用法: /image add <图片路径>（支持 png/jpg/jpeg/webp/gif）"
                      << std::endl;
            return;
        }
        if (!IsExistingImage(raw)) {
            std::cout << ColorCode::kRed
                      << "不是存在的图片文件（png/jpg/jpeg/webp/gif）: " << raw
                      << ColorCode::kReset << std::endl;
            return;
        }
        pending_images_.push_back(ResolveImagePath(raw));
        PrintAttachmentTray(pending_images_);

        std::string reason;
        if (!engine.SessionSupportsImageInput(session_id_, &reason)) {
            std::cout << ColorCode::kYellow << "[提示] " << reason
                      << "；发送时将只发送文字。" << ColorCode::kReset << std::endl;
        }
        return;
    }

    std::cout << "用法: /image add|list|remove|clear" << std::endl;
}

void AiCoding::SendTextWithAttachments(const std::string& text) {
    auto& engine = AgentEngine::GetInstance();

    if (!pending_images_.empty()) {
        std::string reason;
        if (!engine.SessionSupportsImageInput(session_id_, &reason)) {
            // 用户已定：剥离图片照发文字，并明确提示（附件留在托盘里）
            std::cout << ColorCode::kYellow << "[附件未发送] " << reason
                      << "；本次只发送文字。" << ColorCode::kReset << std::endl;
            if (!text.empty()) engine.SendUserMessage(session_id_, text);
            return;
        }
    }

    std::cout << "> " << text;
    if (!pending_images_.empty()) {
        std::cout << ColorCode::kCyan << " [图片 " << pending_images_.size()
                  << " 张]" << ColorCode::kReset;
    }
    std::cout << std::endl;

    if (pending_images_.empty()) {
        engine.SendUserMessage(session_id_, text);
    } else {
        engine.SendUserMessage(session_id_, text, pending_images_);
        pending_images_.clear();
    }
}

void AiCoding::HandleInputEvent(const InputEvent& event) {
    if (event.IsInterrupt()) {
        interrupted_ = true;
        AgentEngine::GetInstance().StopSession(session_id_);
        return;
    }

    auto& engine = AgentEngine::GetInstance();

    if (event.IsCommand()) {
        const auto& cmd = event.GetCommand().command;
        if (cmd == "exit" || cmd == "quit" || cmd == "bye") {
            interrupted_ = true;
            return;
        }
        if (cmd == "image" || cmd == "img") {
            HandleImageCommand(event.GetCommand().args);
            return;
        }
        engine.SendUserMessage(session_id_, event.GetCommandText());
    } else if (event.IsText()) {
        std::string text = event.GetText();
        // 粘贴/拖入终端得到的是路径文本：存在的图片文件自动转为附件
        std::vector<std::string> paths = ExtractImagePaths(text);
        pending_images_.insert(pending_images_.end(), paths.begin(), paths.end());
        if (text.empty() && pending_images_.empty()) return;
        SendTextWithAttachments(text);
    }
}

int AiCoding::Run() {
    g_tui_ptr = this;
    std::signal(SIGINT, SignalHandler);

    PrintBanner(PROSOPHOR_VERSION);
    RegisterCallbacks();

    auto& cfg = AgentEngine::GetInstance().GetConfig();
    std::string tui_role = cfg.default_role.empty() ? "default" : cfg.default_role[0];
    session_id_ = AgentEngine::GetInstance().CreateSession(tui_role, "TUI session");

    InputHandler input_handler;

    const auto print_prompt = [this]() {
        std::cout << "> ";
        if (!pending_images_.empty()) {
            std::cout << "[附件 " << pending_images_.size() << "] ";
        }
        std::cout << std::flush;
    };

    LOG_INFO("AiCoding: starting input loop");
    print_prompt();
    while (!interrupted_) {
        std::string line = input_handler.ReadLine("");
        if (line.empty() && pending_images_.empty()) {
            print_prompt();
            continue;
        }

        if (line[0] == '/') {
            auto [cmd, args] = ParseCommand(line);
            HandleInputEvent(InputEvent{
                InputSource::Terminal,
                InputEvent::Type::Command,
                CommandInputEvent{cmd, args}
            });
        } else {
            HandleInputEvent(InputEvent{
                InputSource::Terminal,
                InputEvent::Type::Text,
                TextInputEvent{line}
            });
        }
        print_prompt();
    }
    LOG_INFO("AiCoding: input loop ended");

    input_handler.DisableRawMode();
    return 0;
}

void AiCoding::Stop() {
    interrupted_ = true;
}

}  // namespace prosophor
