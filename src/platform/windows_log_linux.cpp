#include "platform/windows_log.h"
#include "platform/json_text.h"
#include "platform/places.h"
#include "platform/process.h"
#include "platform/programs.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <format>

/// The log of Linux that systemd keeps, read with journalctl. It has the boots of before too.
namespace next {
namespace {

constexpr int kMost = 300;

std::string TextOf(const std::tm& time, long long milliseconds) {
    return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}.{:03}", time.tm_year + 1900, time.tm_mon + 1, time.tm_mday, time.tm_hour, time.tm_min, time.tm_sec, milliseconds);
}

bool Parse(const std::string& text, std::tm& time, int& milliseconds) {
    time = {};
    if (std::sscanf(text.c_str(), "%4d-%2d-%2d %2d:%2d:%2d.%3d", &time.tm_year, &time.tm_mon, &time.tm_mday, &time.tm_hour, &time.tm_min, &time.tm_sec, &milliseconds) != 7) return false;
    time.tm_year -= 1900, --time.tm_mon;
    return true;
}

/// A field of an entry. journalctl writes one that is not UTF-8 as the numbers of its bytes.
std::string FieldOf(const Json& entry, const char* name) {
    const auto found = entry.find(name);
    if (found == entry.end()) return "";
    if (found->is_string()) return found->get<std::string>();
    std::string text;
    if (found->is_array())
        for (const Json& byte : *found)
            if (byte.is_number_unsigned()) text += static_cast<char>(byte.get<unsigned>());
    return text;
}

WindowsEvent EventOf(const Json& entry) {
    const long long microseconds = std::strtoll(FieldOf(entry, "__REALTIME_TIMESTAMP").c_str(), nullptr, 10);
    const std::time_t seconds = static_cast<std::time_t>(microseconds / 1'000'000);
    std::tm local{};
    localtime_r(&seconds, &local);
    WindowsEvent event;
    event.time = TextOf(local, microseconds / 1000 % 1000);
    for (const char* name : {"SYSLOG_IDENTIFIER", "_COMM", "_SYSTEMD_UNIT"})
        if (event.source.empty()) event.source = FieldOf(entry, name);
    event.text = OneLine(FieldOf(entry, "MESSAGE"));
    return event;
}

} // namespace

std::string TimeText() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(std::chrono::floor<std::chrono::seconds>(now));
    std::tm local{};
    localtime_r(&seconds, &local);
    return TextOf(local, std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
}

std::string TimeBefore(const std::string& time, int seconds) {
    std::tm parts;
    int milliseconds = 0;
    if (!Parse(time, parts, milliseconds)) return "";
    // As a clock without time zones, so that the change of summer time does not move it.
    const std::time_t before = timegm(&parts) - seconds;
    gmtime_r(&before, &parts);
    return TextOf(parts, milliseconds);
}

std::vector<WindowsEvent> ReadWindowsLog(const std::string& from) {
    std::vector<WindowsEvent> events;
    std::tm parts;
    int milliseconds = 0;
    const std::filesystem::path journal = FindInPath("journalctl");
    if (journal.empty() || !Parse(from, parts, milliseconds)) return events;
    parts.tm_isdst = -1;
    const ProgramResult read = RunProgram(journal, {"--quiet", "--no-pager", "--priority=err", "--output=json", std::format("--since=@{}.{:03}", mktime(&parts), milliseconds), std::format("--lines={}", kMost)}, {});
    for (size_t at = 0; at < read.output.size();) {
        const size_t end = std::min(read.output.find('\n', at), read.output.size());
        const Json entry = Json::parse(read.output.substr(at, end - at), nullptr, false);
        if (entry.is_object()) events.push_back(EventOf(entry));
        at = end + 1;
    }
    std::ranges::stable_sort(events, {}, &WindowsEvent::time);
    return events;
}

} // namespace next
