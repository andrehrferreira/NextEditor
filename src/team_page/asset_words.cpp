#include "team_page/asset_words.h"
#include "app/app.h"
#include <algorithm>
#include <ctime>
#include <format>

namespace next {
namespace {

std::string TimeText(int64_t time, const char* form) {
    const std::time_t then = time;
    std::tm day{};
#ifdef _WIN32
    localtime_s(&day, &then);
#else
    ::localtime_r(&then, &day);
#endif
    char text[32] = {};
    std::strftime(text, sizeof text, form, &day);
    return text;
}

} // namespace

std::string SizeText(int64_t size) {
    constexpr const char* kUnits[] = {"B", "KB", "MB", "GB", "TB"};
    double shown = static_cast<double>(size);
    size_t unit = 0;
    while (shown >= 1000 && unit + 1 < std::size(kUnits)) shown /= 1024, ++unit;
    return unit == 0 || shown >= 100 ? std::format("{:.0f} {}", shown, kUnits[unit]) : std::format("{:.1f} {}", shown, kUnits[unit]);
}

std::string WholeTime(int64_t time) { return TimeText(time, "%Y-%m-%d %H:%M"); }

std::string ShortTime(int64_t time) {
    constexpr int64_t kLongAgo = 300 * 86400LL;
    const std::time_t now = std::time(nullptr);
    std::tm before{};
#ifdef _WIN32
    localtime_s(&before, &now);
#else
    ::localtime_r(&now, &before);
#endif
    --before.tm_mday, before.tm_hour = 12, before.tm_isdst = -1; // noon, so that a change of the clock moves no day
    const auto isOn = [&](int64_t day) { return TimeText(time, "%Y-%m-%d") == TimeText(day, "%Y-%m-%d"); };
    if (isOn(now)) return TimeText(time, "today %H:%M");
    if (isOn(std::mktime(&before))) return "yesterday";
    return TimeText(time, now - time > kLongAgo ? "%#d %b %Y" : "%#d %b");
}

std::string CountText(int64_t count, const char* one, const char* more) { return std::format("{} {}", count, count == 1 ? one : more); }
std::string NameOf(const std::string& path) { return path.substr(path.rfind('/') + 1); } // npos + 1 is 0

std::string ShortName(const App& app, const std::string& name) {
    const auto first = [](const std::string& whole) { return whole.substr(0, whole.find(' ')); };
    for (const Json& person : app.team.Board().value("people", Json::array()))
        if (const std::string other = person.value("name", ""); other != name && first(other) == first(name)) return name;
    return first(name);
}

std::string WhoseOf(const App& app, const AssetLine& line, const AssetVersion& version) {
    const Json people = app.team.Board().value("people", Json::array());
    const bool isOwn = std::ranges::any_of(people, [&](const Json& person) { return person.value("isMe", false) && person.value("name", "") == version.by; });
    const bool hasTwo = std::ranges::count(line.versions, version.by, &AssetVersion::by) > 1;
    return (isOwn || hasTwo) && !version.pc.empty() ? version.pc : ShortName(app, version.by);
}

std::string DetailOf(const App& app, const AssetLine& line) {
    if (!line.refused.empty()) return line.refused;
    if (line.pcs == 0 && !line.onlyPc.empty()) return "Only on " + line.onlyPc + (line.since ? ", off since " + ShortTime(line.since) : ", off");
    std::vector<const AssetVersion*> news;
    for (const AssetVersion& version : line.versions)
        if (version.id != line.here || line.versions.size() == 1) news.push_back(&version); // one's own is no news
    std::string text;
    const auto add = [&](const std::string& part) { text += (text.empty() ? "" : ", ") + part; };
    for (const AssetVersion* version : news) add(ShortName(app, version->by));
    if (!line.from.empty()) return add("was " + (NameOf(line.from) == NameOf(line.path) ? line.from : NameOf(line.from))), text;
    if (news.size() == 1) {
        if (!news[0]->id.empty()) add(SizeText(news[0]->size));
        add(ShortTime(news[0]->time));
        if (!news[0]->id.empty() && line.pcs > 0) add(CountText(line.pcs, "PC", "PCs"));
    }
    return text;
}

std::string GetText(const AssetLine& line) {
    if (line.now == "open") return "Waits: open in " + (line.why.empty() ? "a program" : line.why);
    if (line.now == "puts") return "Goes to its place";
    if (line.now == "comes") return SizeText(line.have) + " of " + SizeText(line.of);
    if (line.why == "nobody-has-it") return "Waits for a PC that has it";
    if (line.why == "nobody-gives") return "Waits: nobody gives it now";
    if (line.why == "stopped") return "Waits: the other PC stopped";
    if (line.why == "in-use") return "Waits: in use on the other PC";
    return line.why.empty() ? "Waits for its turn" : "Waits: " + line.why;
}

std::string HintOf(const AssetLine& line) {
    std::string text = line.path;
    if (!line.now.empty()) text += "\n" + GetText(line);
    if (!line.refused.empty()) text += "\n" + line.refused;
    if (!line.from.empty()) text += "\nIt is " + line.from + " here";
    for (const AssetVersion& version : line.versions)
        text += "\n" + version.by + " on " + version.pc + (version.id.empty() ? " deleted it" : ", " + SizeText(version.size)) + ", " + WholeTime(version.time) + (!version.id.empty() && version.id == line.here ? ", the one that is here" : "");
    if (line.pcs > 0) text += "\n" + CountText(line.pcs, "connected PC has it", "connected PCs have it");
    else if (!line.onlyPc.empty()) text += "\nOnly on " + line.onlyPc + (line.since ? ", off since " + WholeTime(line.since) : ", which is off");
    return text;
}

} // namespace next
