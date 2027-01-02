#include "nexthost/lend/uses.h"
#include "nexthost/week.h"
#include "platform/files.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <ranges>
#include <set>
#include <utility>

namespace next::lend {
namespace {

namespace fs = std::filesystem;

constexpr const char *kFile = "lend.json", *kLines = "uses";
constexpr double kMostDay = 24 * 60, kMostWeek = 7 * kMostDay;
constexpr int kMonthsKept = 12;

int MonthNumber(int64_t time) {
    const std::tm local = LocalOf(time);
    return local.tm_year * 12 + local.tm_mon;
}

fs::path MonthFile(const fs::path& folder, int month) { return folder / kLines / std::format("{:04}-{:02}.lines", 1900 + month / 12, month % 12 + 1); }

double Number(const Json& json, const char* name, double most) {
    const auto found = json.find(name);
    return found != json.end() && found->is_number() ? std::clamp(found->get<double>(), 0.0, most) : 0;
}

/// The limit of a file, where a person may have changed it.
Minutes LimitFrom(const Json& json, const std::string& kind) {
    if (!IsOfService(kind)) return {Number(json, "day", kMostDay), Number(json, "week", kMostWeek)};
    return {std::floor(Number(json, "day", kMostOfService)), std::floor(Number(json, "week", kMostOfService))};
}

/// Tenths, so that the page and the sentences have the same number.
double Rounded(double minutes) { return std::round(minutes * 10) / 10; }

Json ToJson(const Uses::Open& open) {
    Json json = {{"id", open.id}, {"person", open.person}, {"name", open.name}, {"pc", open.pc}, {"kind", open.kind}, {"most", open.most}, {"asked", open.asked}, {"began", open.began}, {"more", open.more}};
    if (open.spent) json["spent"] = *open.spent;
    return json;
}

/// Throws when a member is missing.
Uses::Open OpenFrom(const Json& json) {
    return {.id = json.at("id"), .person = json.at("person"), .name = json.at("name"), .pc = json.at("pc"), .kind = json.at("kind"), .most = json.at("most"), .asked = json.at("asked"), .began = json.at("began"), .spent = json.contains("spent") ? std::optional(json["spent"].get<double>()) : std::nullopt, .more = json.at("more")};
}

/// The lines of a file, the oldest first. One that a fall cut in the middle is left out.
std::vector<Uses::Line> LinesOf(const fs::path& file) {
    std::vector<Uses::Line> lines;
    for (const auto part : std::views::split(ReadFile(file), '\n')) {
        const Json json = Json::parse(std::string_view(part), nullptr, false);
        if (!json.is_object()) continue;
        try {
            lines.push_back({.time = json.at("time"), .id = json.at("id"), .person = json.at("person"), .name = json.at("name"), .pc = json.at("pc"), .kind = json.at("kind"), .minutes = json.at("minutes"), .end = json.at("end"), .more = json.value("more", Json::object())});
        } catch (const Json::exception&) {
            continue; // of a later build, or not ours
        }
    }
    return lines;
}

std::string Append(const fs::path& file, const std::string& line) {
    std::error_code problem;
    fs::create_directories(file.parent_path(), problem);
    std::fstream there(file, std::ios::binary | std::ios::in | std::ios::out | std::ios::app);
    if (!there) return "The history of what was lent could not be opened";
    char last = '\n';
    if (there.seekg(-1, std::ios::end)) there.get(last);
    there.clear();
    // What a fall cut in the middle does not take this line with it.
    there << (last == '\n' ? "" : "\n") << line << '\n' << std::flush;
    return there ? "" : "The history of what was lent could not be written";
}

} // namespace

Json ToJson(const Uses::Line& line) {
    Json json = {{"time", line.time}, {"id", line.id}, {"person", line.person}, {"name", line.name}, {"pc", line.pc}, {"kind", line.kind}, {"minutes", line.minutes}, {"end", line.end}};
    if (line.more.is_object() && !line.more.empty()) json["more"] = line.more;
    return json;
}

fs::path Uses::MonthOf(int64_t time) const { return MonthFile(m_folder, MonthNumber(time)); }

std::string Uses::Read(const fs::path& folder, int64_t now) {
    *this = {};
    m_folder = folder;
    Tidy(now);
    for (const int month : {MonthNumber(now) - 1, MonthNumber(now)}) std::ranges::move(LinesOf(MonthFile(folder, month)), std::back_inserter(m_lines));
    std::error_code problem;
    if (!fs::exists(folder / kFile, problem)) return {};
    try {
        const Json kept = Json::parse(ReadFile(folder / kFile));
        Uses read;
        read.m_isOnlyAway = kept.at("onlyAway");
        for (const auto& [person, kinds] : kept.at("rights").items())
            for (const auto& [kind, limit] : kinds.items()) read.m_rights[person][kind] = LimitFrom(limit, kind);
        for (const Json& each : kept.at("open")) read.m_open.push_back(OpenFrom(each));
        // The host fell between the line and the end of the request.
        std::erase_if(read.m_open, [&](const Open& open) { return std::ranges::contains(m_lines, open.id, &Line::id); });
        m_isOnlyAway = read.m_isOnlyAway, m_rights = std::move(read.m_rights), m_open = std::move(read.m_open);
    } catch (const std::exception& wrong) {
        return std::format("Nothing is lent, because {} cannot be read: {}", kFile, wrong.what());
    }
    return {};
}

void Uses::Tidy(int64_t now) const {
    std::error_code problem;
    const std::string oldest = PathText(MonthFile(m_folder, MonthNumber(now) - kMonthsKept).filename());
    std::vector<fs::path> old;
    for (const auto& each : fs::directory_iterator(m_folder / kLines, problem))
        if (const std::string name = PathText(each.path().filename()); name.size() == oldest.size() && name.ends_with(".lines") && name < oldest) old.push_back(each.path());
    for (const fs::path& file : old) fs::remove(file, problem);
}

std::string Uses::Write() const {
    Json rights = Json::object(), open = Json::array();
    for (const auto& [person, kinds] : m_rights)
        for (const auto& [kind, limit] : kinds) rights[person][kind] = {{"day", limit.day}, {"week", limit.week}};
    for (const Open& each : m_open) open.push_back(ToJson(each));
    const std::string wrong = WriteWhole(m_folder / kFile, Json{{"onlyAway", m_isOnlyAway}, {"rights", rights}, {"open", open}}.dump(1, ' ', false, Json::error_handler_t::replace));
    return wrong.empty() ? "" : "What is lent could not be written: " + wrong;
}

// ─── The rights ─────────────────────────────────────────────────────────────

Minutes Uses::LimitOf(const std::string& person, const std::string& kind) const {
    const auto found = m_rights.find(person);
    if (found == m_rights.end()) return {};
    const auto limit = found->second.find(kind);
    return limit == found->second.end() ? Minutes{} : limit->second;
}

std::string Uses::SetLimit(const std::string& person, const std::string& kind, Minutes limit, double most) {
    const bool isTaken = limit.day == 0 && limit.week == 0;
    if (!isTaken && IsOfService(kind)) {
        const auto isNumber = [](double number) { return number >= 0 && number <= kMostOfService && std::floor(number) == number; };
        if (!isNumber(limit.day) || !isNumber(limit.week)) return std::format("A day and a week have a whole number, of at most {:.0f}", kMostOfService);
        if (limit.week < limit.day) return "A week has at least as much as a day";
        if (limit.day < most) return std::format("A day needs at least {:.0f}", most);
    } else if (!isTaken) {
        if (!(limit.day >= 0 && limit.day <= kMostDay && limit.week <= kMostWeek)) return std::format("A day has at most {} minutes and a week {}", kMostDay, kMostWeek);
        if (!(limit.week >= limit.day)) return "The minutes of a week are at least those of a day";
        if (limit.day < most) return std::format("One run can take {} minutes, so a day needs at least that many", most);
    }
    const auto before = m_rights;
    if (!isTaken) m_rights[person][kind] = limit;
    else if (const auto found = m_rights.find(person); found != m_rights.end() && found->second.erase(kind) && found->second.empty()) m_rights.erase(found);
    std::string wrong = Write();
    if (!wrong.empty()) m_rights = before;
    return wrong;
}

std::string Uses::Forget(const std::string& person) { return m_rights.erase(person) ? Write() : ""; }

std::vector<std::string> Uses::People() const {
    std::vector<std::string> people;
    for (const auto& [person, kinds] : m_rights) people.push_back(person);
    return people;
}

std::string Uses::SetOnlyAway(bool isOnlyAway) {
    const bool before = std::exchange(m_isOnlyAway, isOnlyAway);
    std::string wrong = Write();
    if (!wrong.empty()) m_isOnlyAway = before;
    return wrong;
}

// ─── What is used ───────────────────────────────────────────────────────────

Minutes Uses::Used(const std::string& person, const std::string& kind, int64_t now) const {
    const int64_t day = MidnightBefore(now, 0), week = WeekOf(now);
    Minutes used;
    const auto count = [&](const Line& line) {
        if (line.person != person || line.kind != kind) return;
        if (line.time >= day) used.day += line.minutes;
        if (line.time >= week) used.week += line.minutes;
    };
    std::ranges::for_each(m_lines, count);
    for (const Open& open : m_open)
        if (open.spent) count(LineOf(open, *open.spent, ""));
        else if (open.person == person && open.kind == kind) used.day += open.most, used.week += open.most;
    return {Rounded(used.day), Rounded(used.week)};
}

std::string Uses::WhyNot(const std::string& person, const std::string& kind, double most, int64_t now) const {
    const Minutes limit = LimitOf(person, kind), used = Used(person, kind, now);
    if (limit.day <= 0) return "It is not lent to you";
    if (std::ranges::count_if(m_open, [&](const Open& open) { return open.person == person && GroupOf(open.kind) == GroupOf(kind) && !open.spent; }) >= static_cast<std::ptrdiff_t>(kMostOpen)) return std::format("{} of your requests are there already", kMostOpen);
    const auto left = [&](double of, double spent, const char* when) {
        if (IsOfService(kind)) return std::format("This can take {:.0f}, and {:.0f} of {:.0f} are left {}", most, std::max(0.0, of - spent), of, when);
        return std::format("One run can take {} minutes, and {} of {} are left {}", most, std::max(0.0, Rounded(of - spent)), of, when);
    };
    if (used.week + most > limit.week) return left(limit.week, used.week, "until Monday");
    if (used.day + most > limit.day) return left(limit.day, used.day, "today");
    return {};
}

// ─── The requests ───────────────────────────────────────────────────────────

const Uses::Open* Uses::Find(std::string_view id) const {
    const auto found = std::ranges::find(m_open, id, &Open::id);
    return found == m_open.end() ? nullptr : &*found;
}

std::string Uses::Take(Open open) {
    m_open.push_back(std::move(open));
    std::string wrong = Write();
    if (!wrong.empty()) m_open.pop_back();
    return wrong;
}

bool Uses::HasLine(std::string_view id) const { return std::ranges::contains(m_lines, id, &Line::id); }

std::string Uses::WhyNotOnCard(const std::string& id, int64_t now) const {
    const Open* open = Find(id);
    if (!open) return "It is not there any more";
    const Minutes limit = LimitOf(open->person, open->kind), used = Used(open->person, open->kind, now);
    if (limit.day <= 0) return "It is not lent to you any more";
    if (used.day > limit.day || used.week > limit.week) return "The limit is a smaller one now";
    return {};
}

std::string Uses::Begin(const std::string& id, int64_t now) {
    if (std::string why = WhyNotOnCard(id, now); !why.empty()) return why;
    const auto open = std::ranges::find(m_open, id, &Open::id);
    open->began = now;
    std::string wrong = Write();
    if (!wrong.empty()) open->began = 0;
    return wrong;
}

std::string Uses::Keep(const std::string& id, Json more) {
    const auto open = std::ranges::find(m_open, id, &Open::id);
    if (open == m_open.end()) return "It is not there any more";
    open->more = std::move(more);
    return Write();
}

Uses::Line Uses::LineOf(const Open& open, double minutes, const std::string& end) {
    return {.time = open.began ? open.began : open.asked, .id = open.id, .person = open.person, .name = open.name, .pc = open.pc, .kind = open.kind, .minutes = open.began ? Rounded(minutes) : 0, .end = end, .more = open.more.is_object() ? open.more.value("line", Json::object()) : Json::object()};
}

std::string Uses::End(const std::string& id, double minutes, Json more) {
    const auto open = std::ranges::find(m_open, id, &Open::id);
    if (open == m_open.end()) return "It is not there any more";
    open->spent = minutes, open->more = std::move(more);
    return Write();
}

std::string Uses::Close(const std::string& id, double minutes, const std::string& end) {
    const auto open = std::ranges::find(m_open, id, &Open::id);
    if (open == m_open.end()) return {};
    Line line = LineOf(*open, open->spent.value_or(minutes), end);
    if (std::string wrong = Append(MonthOf(line.time), ToJson(line).dump(-1, ' ', false, Json::error_handler_t::replace)); !wrong.empty()) return wrong;
    Tidy(line.time);
    m_lines.push_back(std::move(line));
    m_open.erase(open);
    return Write();
}

std::vector<Uses::Line> Uses::Newest(size_t most, const std::string& person, Lent group) const {
    std::error_code problem;
    std::set<fs::path, std::greater<>> months;
    for (const auto& each : fs::directory_iterator(m_folder / kLines, problem))
        if (each.path().extension() == ".lines") months.insert(each.path());
    std::vector<Line> newest;
    for (const fs::path& month : months) {
        std::vector<Line> lines = LinesOf(month);
        std::ranges::stable_sort(lines, {}, &Line::time);
        for (Line& line : lines | std::views::reverse) {
            if (newest.size() == most) return newest;
            if (GroupOf(line.kind) == group && (person.empty() || line.person == person)) newest.push_back(std::move(line));
        }
    }
    return newest;
}

std::vector<Uses::Sum> Uses::Sums(int64_t now, Lent group) const {
    const int64_t day = MidnightBefore(now, 0), week = WeekOf(now);
    std::map<std::pair<std::string, std::string>, Sum> sums;
    const auto count = [&](const Line& line) {
        if (GroupOf(line.kind) != group) return;
        Sum& sum = sums[{line.person, line.kind}];
        sum.person = line.person, sum.kind = line.kind, sum.name = line.name; // the name of the last one
        if (line.time >= day) sum.day += line.minutes;
        if (line.time >= week) sum.week += line.minutes;
        if (MonthNumber(line.time) == MonthNumber(now)) sum.month += line.minutes;
    };
    std::ranges::for_each(m_lines, count);
    for (const Open& open : m_open)
        if (open.spent) count(LineOf(open, *open.spent, ""));
    std::vector<Sum> all;
    for (Sum& sum : sums | std::views::values) all.push_back({std::move(sum.person), std::move(sum.name), std::move(sum.kind), Rounded(sum.day), Rounded(sum.week), Rounded(sum.month)});
    return all;
}

} // namespace next::lend
