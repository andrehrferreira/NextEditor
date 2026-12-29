#include "agent/tokens.h"
#include "agent/claude_link.h"
#include "platform/files.h"
#include <algorithm>
#include <format>
#include <fstream>
#include <ranges>

namespace next {
namespace {

constexpr auto kReadEvery = std::chrono::milliseconds(500);
constexpr auto kReadAfter = std::chrono::seconds(5);
/// Read of one file at once, more when a line is longer.
constexpr uintmax_t kPart = 512 * 1024;

} // namespace

void TokenCount::Take(const std::string& message, const Json& usage) {
    if (message.empty() || !usage.is_object()) return;
    const auto number = [&](const char* name) { return static_cast<int64_t>(NumberOf(usage, name)); };
    TokenUse& known = m_messages[message];
    const TokenUse before = known;
    known.input = std::max(known.input, number("input_tokens") + number("cache_creation_input_tokens"));
    known.output = std::max(known.output, number("output_tokens"));
    known.cache = std::max(known.cache, number("cache_read_input_tokens"));
    if (known.input + known.cache > 0) m_context = known.input + known.cache;
    m_total = {m_total.input + known.input - before.input, m_total.output + known.output - before.output, m_total.cache + known.cache - before.cache};
}

std::vector<std::pair<std::string, Json>> AgentFiles::Read(const std::filesystem::path& folder, const std::vector<Work>& agents) {
    std::vector<std::pair<std::string, Json>> messages;
    const Clock::time_point now = Clock::now();
    if (now < m_next || (agents.empty() && m_followed.empty())) return messages;
    m_next = now + kReadEvery;
    for (const Work& agent : agents) {
        Followed& followed = m_followed[agent.task];
        followed.tool = agent.tool, followed.until = now + kReadAfter;
    }
    std::erase_if(m_followed, [&](const auto& each) { return each.second.until < now; });
    for (auto& [task, followed] : m_followed) {
        const std::filesystem::path path = folder / "subagents" / PathFrom("agent-" + task + ".jsonl");
        std::error_code problem;
        const uintmax_t size = std::filesystem::file_size(path, problem);
        if (problem || size <= followed.from) continue;
        std::ifstream file(path, std::ios::binary);
        std::string text(static_cast<size_t>(std::min(size - followed.from, std::max(followed.part, kPart))), '\0');
        file.seekg(static_cast<std::streamoff>(followed.from));
        file.read(text.data(), static_cast<std::streamsize>(text.size()));
        text.resize(static_cast<size_t>(std::max<std::streamsize>(file.gcount(), 0)));
        const size_t end = text.rfind('\n');
        if (end == std::string::npos) { // one long line, such as a picture, or one that is still being written
            followed.part = std::max(followed.part, kPart) * 2;
            continue;
        }
        followed.from += end + 1, followed.part = 0;
        for (const auto line : std::string_view(text).substr(0, end) | std::views::split('\n')) {
            const std::string_view record(line.begin(), line.end());
            if (!record.contains("\"output_tokens\"")) continue; // the results of the tools are most of the file
            if (Json parsed = Json::parse(record, nullptr, false); parsed.is_object() && TextOf(parsed, "type") == "assistant") messages.emplace_back(followed.tool, PartOf(parsed, "message"));
        }
    }
    return messages;
}

std::string ShortCount(int64_t count) {
    if (count < 1000) return std::to_string(count);
    if (count < 999'500) return count < 9'950 ? std::format("{:.1f}k", static_cast<double>(count) / 1000) : std::format("{:.0f}k", static_cast<double>(count) / 1000);
    return std::format("{:.1f}M", static_cast<double>(count) / 1'000'000);
}

std::string WholeCount(int64_t count) {
    std::string text = std::to_string(count);
    for (size_t at = text.size(); at > 3; at -= 3) text.insert(at - 3, ",");
    return text;
}

} // namespace next
