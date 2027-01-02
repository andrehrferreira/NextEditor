#include "remote/operations.h"
#include "agent/conversation.h"
#include "app/app.h"
#include <algorithm>
#include <cctype>
#include <format>

namespace next {
namespace {

bool IsAsking(const std::vector<ChatEntry>& entries, std::string_view name, const nlohmann::json& parameters) {
    return std::ranges::any_of(entries, [&](const ChatEntry& entry) {
        if (entry.kind != ChatEntry::Kind::Tool) return false;
        const ToolUse& tool = entry.tool;
        const bool isAtWork = tool.state != ToolUse::State::Done && tool.state != ToolUse::State::Failed && tool.state != ToolUse::State::Refused;
        // Compared as values: the order of the names is not the same on each way.
        return (isAtWork && tool.name == name && nlohmann::json(tool.input) == parameters) || IsAsking(tool.steps, name, parameters);
    });
}

} // namespace

const std::vector<RemoteOperation>& RemoteOperations() {
    static const std::vector<RemoteOperation> operations = [] {
        std::vector<RemoteOperation> all;
        for (std::vector<RemoteOperation>& group : std::vector{EditorOperations(), DocumentOperations(), SettingOperations(), WindowOperations(), MessageOperations(), HostOperations(), PhoneOperations(), BotOperations(), PushOperations(), ReportOperations(), BoardOperations(), StepsOperations(), WorkOperations(), AgentOperations(), ServerOperations()}) std::ranges::move(group, std::back_inserter(all));
        return all;
    }();
    return operations;
}

Json DescribeOperations() {
    Json list = Json::array();
    for (const RemoteOperation& operation : RemoteOperations()) {
        if (operation.isInternal) continue;
        list.push_back(DescribeOperation(operation.name, operation.help, operation.parameters, operation.required, operation.effect == RemoteEffect::Reads));
    }
    return list;
}

// ─── Shared by the groups ───────────────────────────────────────────────────

Conversation* AskerOf(App& app, std::string_view tool, const Json& parameters) {
    const nlohmann::json asked = parameters;
    for (const auto& tab : app.chat.Tabs())
        if (IsAsking(tab->Lines().Entries(), tool, asked)) return tab.get();
    return nullptr;
}

Json MessagesSince(const App& app, long long number, LogLevel lowest, size_t limit) {
    constexpr const char* kLevels[] = {"", "WARNING ", "ERROR "};
    std::vector<std::string> lines;
    for (auto line = app.log.rbegin(); line != app.log.rend() && line->number >= number && lines.size() < limit; ++line) {
        if (line->level < lowest) continue;
        const std::string place = line->file.empty() ? "" : std::format(" ({}:{})", line->file, line->line);
        lines.push_back(std::format("{} {}{}: {}{}", line->time, kLevels[static_cast<int>(line->level)], line->source, line->text, place));
    }
    std::ranges::reverse(lines);
    return lines;
}

std::string Plain(std::string_view name) {
    std::string plain;
    for (const char letter : name)
        if (std::isalnum(static_cast<unsigned char>(letter))) plain += static_cast<char>(std::tolower(static_cast<unsigned char>(letter)));
    return plain;
}

} // namespace next
