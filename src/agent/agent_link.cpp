#include "agent/agent_link.h"
#include "agent/acp_link.h"
#include "agent/codex_link.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

std::wstring ToWide(std::string_view text) {
#ifdef _WIN32
    if (text.empty()) return {};
    const int needed = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring wide(static_cast<size_t>(needed), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), needed);
    return wide;
#else
    return PathFrom(std::string(text)).wstring();
#endif
}

bool IsBatch(const fs::path& program) {
#ifdef _WIN32
    const std::wstring extension = program.extension().wstring();
    return _wcsicmp(extension.c_str(), L".cmd") == 0 || _wcsicmp(extension.c_str(), L".bat") == 0;
#else
    (void)program;
    return false;
#endif
}

std::string Trim(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
    return std::string(sv);
}

std::string Slugify(std::string_view name) {
    std::string out;
    for (unsigned char c : name) {
        if (std::isalnum(c)) out.push_back(static_cast<char>(std::tolower(c)));
        else if (!out.empty() && out.back() != '-') out.push_back('-');
    }
    while (!out.empty() && out.back() == '-') out.pop_back();
    return out.empty() ? "acp-custom" : out;
}

} // namespace

std::vector<std::string> SplitCommandLine(std::string_view text) {
    std::vector<std::string> tokens;
    std::string current;
    bool inQuote = false;
    char quoteChar = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (inQuote) {
            if (c == quoteChar) inQuote = false;
            else current.push_back(c);
        } else if (c == '"' || c == '\'') {
            inQuote = true;
            quoteChar = c;
        } else if (std::isspace(static_cast<unsigned char>(c))) {
            if (!current.empty()) tokens.push_back(std::move(current)), current.clear();
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty()) tokens.push_back(std::move(current));
    return tokens;
}

namespace {

fs::path ResolveCommandPath(const std::string& command) {
    if (command.empty()) return {};
    std::error_code ec;
    fs::path direct = PathFrom(command);
    if (direct.is_absolute()) return fs::is_regular_file(direct, ec) ? direct : fs::path();
    if (direct.has_parent_path() || direct.has_root_path()) return {}; // it would be a program of the current folder
    return FindCliOnSystem({command, command + ".exe", command + ".cmd"});
}

/// So that "Full access", "full_access" and "fullAccess" are the same.
std::string LettersOf(std::string_view text) {
    std::string letters;
    for (const unsigned char each : text)
        if (std::isalnum(each)) letters.push_back(static_cast<char>(std::tolower(each)));
    return letters;
}

bool HasOneOf(std::string_view letters, std::initializer_list<std::string_view> words) {
    return std::ranges::any_of(words, [&](std::string_view word) { return letters.contains(word); });
}

/// If one part of a sentence says that there is no question, and not only about files.
bool SaysNoQuestion(std::string_view part) {
    const std::string letters = LettersOf(part);
    if (!HasOneOf(letters, {"withoutask", "withoutprompt", "withoutconfirm", "withoutapproval", "withoutpermission", "neverask", "dontask", "doesntask", "doesnotask", "noapproval", "noconfirmation", "approvesall", "approveall", "fullyautonomous", "unattended"})) return false;
    return !HasOneOf(letters, {"edit", "file", "read"}) || HasOneOf(letters, {"everything", "anything", "command", "shell", "alltools", "allactions"});
}

} // namespace

bool NeverAsks(std::string_view id, std::string_view name, std::string_view description) {
    for (const std::string_view text : {id, name})
        if (HasOneOf(LettersOf(text), {"bypass", "yolo", "fullaccess", "danger", "unrestricted", "never", "dontask"})) return true;
    while (!description.empty()) { // "Changes files without asking, but asks before commands" says two things
        const size_t end = std::min({description.find_first_of(".;,:"), description.find(" but "), description.size()});
        if (SaysNoQuestion(description.substr(0, end))) return true;
        description.remove_prefix(std::min(end + 1, description.size()));
    }
    return false;
}

std::vector<ProviderSpec> KnownProviders() {
    return {
        {"claude", "Claude Code", AgentProtocol::Claude, {}, {}, "CLAUDE_CONFIG_DIR", {"auth", "login"}, {"auth", "logout"}, {}, false, false},
        {"antigravity", "Antigravity", AgentProtocol::Acp, {}, {"acp", "--stdio"}, "", {"login"}, {"logout"}, {}, false, false},
        {"opencode", "OpenCode", AgentProtocol::Acp, {}, {"acp"}, "OPENCODE_CONFIG_DIR", {"auth", "login"}, {"auth", "logout"}, {}, false, true},
        {"gemini", "Gemini", AgentProtocol::Acp, {}, {"--acp"}, "GEMINI_CLI_HOME", {}, {}, {}, false, false},
        {"kimi", "Kimi", AgentProtocol::Acp, {}, {"acp"}, "KIMI_CODE_HOME", {"login"}, {}, {"provider", "list"}, false, true},
        {"codex", "Codex", AgentProtocol::Codex, {}, {"app-server"}, "CODEX_HOME", {"login"}, {"logout"}, {"login", "status"}, false, true},
        GrokProvider(),
    };
}

ProviderSpec GrokProvider() { // its own settings can say that it never asks, and the mode given here wins over them
    return {"grok", "Grok", AgentProtocol::Acp, {}, {"--permission-mode", "default", "agent", "--no-leader", "stdio"}, "GROK_HOME", {"login", "--oauth"}, {"logout"}, {"models"}, false, true};
}

std::string AnswerToUnknown(const Json& request) {
    return OneLine({{"jsonrpc", "2.0"}, {"id", PartOf(request, "id")}, {"error", {{"code", -32601}, {"message", "Method not found: " + TextOf(request, "method")}}}});
}

void AgentLink::AskControl(const Json&, const Reply& reply) {
    if (reply) reply(Json::object(), "not supported by this provider");
}

std::string ClaudeLinkAdapter::Start(const LinkStart& start, SessionCallback, ModelsCallback) {
    return m_link.Start(start);
}

void ClaudeLinkAdapter::SendPrompt(const Json& content, const std::string& uuid) {
    Json msg = {{"type", "user"}, {"message", {{"role", "user"}, {"content", content}}}};
    if (!uuid.empty()) msg["uuid"] = uuid;
    m_link.Send(msg);
}

std::wstring VariablesOfAgent(const fs::path& program, const std::string& homeVariable, const fs::path& home, const std::pair<std::string, std::string>& settings) {
    std::vector<std::wstring> without, more;
    const auto set = [&](const std::wstring& name, const std::wstring& value) { without.push_back(name), more.push_back(name + L"=" + value); };
    if (!homeVariable.empty() && !home.empty()) set(ToWide(homeVariable), fs::path(home).make_preferred().wstring());
    if (homeVariable == "GROK_HOME") without.push_back(L"XAI_API_KEY"); // it is paid apart from the plan
    if (!settings.first.empty()) set(ToWide(settings.first), ToWide(settings.second));
    if (IsBatch(program)) set(L"NoDefaultCurrentDirectoryInExePath", L"1"); // cmd looks for `node` in the current folder first
    return more.empty() && without.empty() ? std::wstring() : VariablesWith(without, more);
}

Json BridgeArguments(const LinkStart& start, const GivenServer& server) {
    const std::string program = PathText(start.server.parent_path() / "nexteditor_given.py");
    return Json::array({"-B", "-X", "utf8", program, "--name", server.name, "--scope", server.scope, "--config", server.config, "--folder", PathText(start.folder), "--mark", server.mark});
}

bool PrepareProgramLaunch(fs::path& program, std::vector<std::string>& arguments) {
    if (program.empty()) return false;
    std::string ext = program.extension().string();
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (ext == ".py") {
        arguments.insert(arguments.begin(), {"-X", "utf8", PathText(program)});
        program = FindPython();
        return !program.empty();
    }
    if (IsBatch(program)) {
#ifdef _WIN32
        arguments.insert(arguments.begin(), {"/c", PathText(program)});
        wchar_t comspec[MAX_PATH] = {};
        if (GetEnvironmentVariableW(L"COMSPEC", comspec, MAX_PATH)) program = fs::path(comspec);
        else program = L"C:\\Windows\\System32\\cmd.exe";
        return true;
#else
        return false;
#endif
    }
    return true;
}

fs::path FindCliOnSystem(const std::vector<std::string>& names, const std::vector<fs::path>& extraPaths) {
    std::error_code ec;
    for (const std::string& name : names) {
        if (name.empty()) continue;
        if (fs::path found = FindProgram(ToWide(name).c_str()); fs::is_regular_file(found, ec)) return found;
    }
    for (const fs::path& candidate : extraPaths) {
        if (!candidate.empty() && fs::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

std::vector<ProviderSpec> ParseCustomAcpAgents(std::string_view settingText) {
    std::vector<ProviderSpec> result;
    const std::string trimmed = Trim(settingText);
    if (trimmed.empty()) return result;

    if (trimmed.front() == '[') {
        const Json parsed = Json::parse(trimmed, nullptr, false);
        if (parsed.is_array()) {
            for (const Json& item : parsed) {
                if (!item.is_object()) continue;
                const std::string name = TextOf(item, "name");
                const std::string command = TextOf(item, "command");
                if (name.empty() || command.empty()) continue;
                ProviderSpec spec;
                spec.id = TextOf(item, "id");
                if (spec.id.empty()) spec.id = "acp:" + Slugify(name);
                spec.name = name;
                spec.protocol = AgentProtocol::Acp;
                spec.program = ResolveCommandPath(command);
                if (const Json& args = PartOf(item, "args"); args.is_array()) {
                    for (const Json& arg : args)
                        if (arg.is_string()) spec.args.push_back(arg.get<std::string>());
                }
                spec.envHomeVar = TextOf(item, "envHomeVar");
                if (const Json& login = PartOf(item, "loginArgs"); login.is_array()) {
                    for (const Json& arg : login)
                        if (arg.is_string()) spec.loginArgs.push_back(arg.get<std::string>());
                }
                spec.isCustom = true;
                result.push_back(std::move(spec));
            }
            return result;
        }
    }

    // Simple text syntax: one entry per line or ';', formatted as `Name=command arg1 arg2`.
    std::string normalized = trimmed;
    std::ranges::replace(normalized, ';', '\n');
    std::istringstream stream(normalized);
    std::string line;
    while (std::getline(stream, line)) {
        const std::string entry = Trim(line);
        if (entry.empty()) continue;
        const size_t eq = entry.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        const std::string name = Trim(std::string_view(entry).substr(0, eq));
        const std::vector<std::string> tokens = SplitCommandLine(std::string_view(entry).substr(eq + 1));
        if (name.empty() || tokens.empty()) continue;
        ProviderSpec spec;
        spec.id = "acp:" + Slugify(name);
        spec.name = name;
        spec.protocol = AgentProtocol::Acp;
        spec.program = ResolveCommandPath(tokens[0]);
        spec.args.assign(tokens.begin() + 1, tokens.end());
        spec.isCustom = true;
        result.push_back(std::move(spec));
    }
    return result;
}

std::unique_ptr<AgentLink> MakeAgentLink(AgentProtocol protocol) {
    switch (protocol) {
    case AgentProtocol::Claude: return std::make_unique<ClaudeLinkAdapter>();
    case AgentProtocol::Acp: return std::make_unique<AcpLink>();
    case AgentProtocol::Codex: return std::make_unique<CodexLink>();
    }
    return std::make_unique<ClaudeLinkAdapter>();
}

bool OpenProviderLogin(ChildProcess& process, const ProviderSpec& spec, const fs::path& accountFolder, bool isLogin) {
    if (spec.program.empty()) return false;
    if (spec.id == "kimi" && !isLogin) return false; // it has no command for that
    fs::path program = spec.program;
    std::vector<std::string> args = isLogin ? spec.loginArgs : spec.logoutArgs;
    if (args.empty() && isLogin) args = {"login"};
    if (args.empty() && !isLogin) args = {"logout"};
#ifdef _WIN32
    if (spec.id == "antigravity" && !accountFolder.empty()) {
        args.emplace_back("--gemini-dir");
        args.push_back(PathText(accountFolder));
        args.emplace_back("--app-data-dir");
        args.push_back(PathText(accountFolder / "antigravity-cli"));
    }
    const bool isCheck = !spec.isCustom && spec.program.extension() == ".py"; // which has nobody to read a window
    const std::wstring env = VariablesOfAgent(spec.program, spec.id == "antigravity" ? "" : spec.envHomeVar, accountFolder);
#else
    if (spec.id == "antigravity" && !accountFolder.empty()) {
        std::error_code ec;
        fs::create_directories(accountFolder, ec);
        args = {isLogin ? "login" : "logout"};
    }
    const bool isCheck = !spec.isCustom && spec.program.extension() == ".py"; // which has nobody to read a window
    const std::wstring env = VariablesOfAgent(spec.program, spec.id == "antigravity" ? "HOME" : spec.envHomeVar, accountFolder);
#endif
    if (!PrepareProgramLaunch(program, args)) return false;
    if (isCheck) return process.Start(program, args, HomeOfUser(), env);
    return process.StartInTerminal(program, args, env, HomeOfUser());
}

} // namespace next
