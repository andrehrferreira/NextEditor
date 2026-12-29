#include "agent/agy_link.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include "platform/places.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <sstream>

namespace next {
namespace {

namespace fs = std::filesystem;

/// Without a folder it runs in the one of the person, never in the one that the editor was started from.
bool StartAgySubcommand(ChildProcess& process, const fs::path& program, std::vector<std::string> arguments, const fs::path& folder = {}) {
    if (program.empty()) return false;
    fs::path executable = program;
    if (program.extension() == ".py") {
        executable = FindPython();
        if (executable.empty()) return false;
        arguments.insert(arguments.begin(), PathText(program));
    }
    return process.Start(executable, arguments, folder.empty() ? HomeFolder() : folder, {}, [](void* started) { GetAgentCeiling().Hold(started); });
}

int64_t ParseIsoUtc(const std::string& text) {
    if (text.size() < 19) return 0;
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (std::sscanf(text.c_str(), "%4d-%2d-%2dT%2d:%2d:%2d", &year, &month, &day, &hour, &minute, &second) != 6) return 0;
    const std::chrono::sys_days date = std::chrono::year(year) / month / day;
    const int64_t epoch = date.time_since_epoch().count() * int64_t{86400} + hour * 3600 + minute * 60 + second;
    return std::max<int64_t>(epoch, 0);
}

} // namespace

fs::path AgyLink::Find() {
    std::error_code problem;
    if (const fs::path found = FindInPath("agy"); !found.empty()) return found;
    // Where its installer puts it on Windows, and on Linux.
    for (const fs::path& candidate : {PathFrom(Variable("LOCALAPPDATA")) / "agy/bin/agy.exe", HomeFolder() / (std::string(".local/bin/agy") + kProgramEnding)})
        if (candidate.is_absolute() && fs::is_regular_file(candidate, problem)) return candidate;
    return {};
}

std::vector<AgyUsageLimit> AgyLink::ParseUsage(const std::string& text) {
    std::vector<AgyUsageLimit> limits;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::vector<std::string> cols;
        size_t start = 0;
        while (true) {
            const size_t tab = line.find('\t', start);
            if (tab == std::string::npos) {
                cols.push_back(line.substr(start));
                break;
            }
            cols.push_back(line.substr(start, tab - start));
            start = tab + 1;
        }
        if (cols.size() < 3) continue;
        AgyUsageLimit entry;
        entry.group = cols[0];
        entry.window = cols[1].substr(0, cols[1].find(" Remaining")); // the editor shows what is used
        if (cols[2] == "disabled") {
            entry.disabled = true;
        } else {
            double remaining = 0;
            try {
                remaining = std::stod(cols[2]);
            } catch (...) {
                continue;
            }
            entry.used = std::clamp(1.0 - (remaining / 100.0), 0.0, 1.0);
        }
        if (cols.size() >= 4 && !cols[3].empty()) entry.returns = ParseIsoUtc(cols[3]);
        limits.push_back(std::move(entry));
    }
    return limits;
}

std::vector<AgyModelInfo> AgyLink::ParseModels(const std::string& text) {
    std::vector<AgyModelInfo> models;
    std::istringstream stream(text);
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (tab == std::string::npos || tab == 0) continue;
        const std::string id = line.substr(0, tab);
        const std::string name = line.substr(tab + 1);
        models.push_back({id, name.empty() ? id : name});
    }
    return models;
}

bool AgyLink::AskModels(ChildProcess& process, const fs::path& program) {
    return StartAgySubcommand(process, program, {"models"});
}

std::vector<AgyMcpServer> AgyLink::ParseServers(const std::string& text) {
    std::vector<AgyMcpServer> servers;
    std::istringstream stream(text);
    std::string line;
    bool pastHeader = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.find_first_not_of(" \t") == std::string::npos) continue;
        std::istringstream row(line);
        AgyMcpServer entry;
        if (!(row >> entry.name >> entry.type >> entry.status)) continue;
        if (!pastHeader && entry.name == "NAME" && entry.type == "TYPE") {
            pastHeader = true;
            continue;
        }
        std::getline(row, entry.command);
        if (const size_t first = entry.command.find_first_not_of(" \t"); first != std::string::npos) entry.command = entry.command.substr(first);
        else entry.command.clear();
        servers.push_back(std::move(entry));
    }
    return servers;
}

bool AgyLink::AskServers(ChildProcess& process, const fs::path& program) {
    return StartAgySubcommand(process, program, {"mcp", "list"});
}

bool AgyLink::SetServerEnabled(ChildProcess& process, const fs::path& program, const std::string& name, bool isOn) {
    if (name.empty()) return false;
    return StartAgySubcommand(process, program, {"mcp", isOn ? "enable" : "disable", name});
}

int64_t ParseLocalDateTime(const std::string& date, const std::string& time) {
    if (date.size() < 10 || time.size() < 5) return 0;
    std::tm tm{};
    int year = 0, month = 0, day = 0, hour = 0, minute = 0;
    if (std::sscanf(date.c_str(), "%4d-%2d-%2d", &year, &month, &day) != 3) return 0;
    if (std::sscanf(time.c_str(), "%2d:%2d", &hour, &minute) != 2) return 0;
    tm.tm_year = year - 1900;
    tm.tm_mon = month - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_isdst = -1;
    const std::time_t epoch = std::mktime(&tm);
    return epoch > 0 ? static_cast<int64_t>(epoch) : 0;
}

std::vector<AgyConversationInfo> AgyLink::ParseConversations(const std::string& text) {
    std::vector<AgyConversationInfo> list;
    std::istringstream stream(text);
    std::string line;
    bool pastHeader = false;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        std::istringstream row(line);
        std::string id, sizeVal, sizeUnit, date, time, status;
        if (!(row >> id)) continue;
        if (!pastHeader && id == "ID") {
            pastHeader = true;
            continue;
        }
        if (!pastHeader) continue;
        if (!(row >> sizeVal >> sizeUnit >> date >> time >> status)) continue;
        if (id.size() < 8) continue;
        std::string title;
        std::getline(row, title);
        if (const size_t first = title.find_first_not_of(" \t"); first != std::string::npos) title = title.substr(first);
        else title.clear();
        list.push_back({std::move(id), ParseLocalDateTime(date, time), std::move(title)});
    }
    return list;
}

bool AgyLink::AskConversations(ChildProcess& process, const fs::path& program, int limit) {
    return StartAgySubcommand(process, program, {"conversations", "list", "--limit", std::to_string(limit)});
}

bool AgyLink::AskAside(ChildProcess& process, const fs::path& program, const fs::path& folder, const std::string& question) {
    if (question.empty()) return false;
    return StartAgySubcommand(process, program, {"-p", "--output-format", "text", "/btw " + question}, folder);
}

bool AgyLink::AskTitle(ChildProcess& process, const fs::path& program, const fs::path& folder, const std::string& prompt) {
    if (prompt.empty()) return false;
    const std::string request = "Reply with ONLY a concise 3-6 word title (no quotes, no punctuation at the end) for this user request:\n" + prompt.substr(0, 600);
    return StartAgySubcommand(process, program, {"-p", "--output-format", "text", "--disable-slash-commands", "--no-server", request}, folder);
}

bool AgyLink::AskUsage(ChildProcess& process, const fs::path& program) {
    return StartAgySubcommand(process, program, {"usage"});
}

} // namespace next
