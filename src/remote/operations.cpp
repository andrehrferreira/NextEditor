#include "remote/operations.h"
#include "app/app.h"
#include <algorithm>
#include <cctype>
#include <format>

namespace next {

const std::vector<RemoteOperation>& RemoteOperations() {
    static const std::vector<RemoteOperation> operations = [] {
        std::vector<RemoteOperation> all;
        for (std::vector<RemoteOperation>& group : std::vector{EditorOperations(), DocumentOperations(), SettingOperations(), WindowOperations(), MessageOperations(), HostOperations(), PushOperations(), ReportOperations(), BoardOperations()}) std::ranges::move(group, std::back_inserter(all));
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
