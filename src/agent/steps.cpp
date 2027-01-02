#include "agent/steps.h"
#include "agent/accounts.h"
#include "agent/lessons.h"
#include "platform/file_hash.h"
#include "platform/files.h"
#include "platform/process.h"
#include "remote/keepers.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <ctime>
#include <format>
#include <fstream>
#include <ranges>
#include <tuple>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <cctype>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kListFile = ".nexteditor/steps.json";
constexpr size_t kLargestList = 100 * 1024, kMostSteps = 20, kMostFiles = 8, kLongestName = 40, kMostLessons = 60;
/// So many times the fault was mended before its lesson goes in.
constexpr int kLessonGoesIn = 2;
/// Milliseconds that the window waits for another one that writes the same file.
constexpr unsigned long kLongestTurn = 200;
constexpr auto kFoldersStay = std::chrono::seconds(5);
constexpr std::pair<StepState, const char*> kStates[] = {{StepState::None, ""}, {StepState::Checking, "checking"}, {StepState::Waits, "waits"}, {StepState::Again, "again"}, {StepState::Larger, "larger"}, {StepState::Person, "person"}, {StepState::Open, "open"}};

const char* NameOf(StepState state) { return std::ranges::find(kStates, state, &std::pair<StepState, const char*>::first)->second; }
StepState StateOf(const std::string& name) {
    const auto found = std::ranges::find_if(kStates, [&](const auto& each) { return name == each.second; });
    return found == std::end(kStates) ? StepState::None : found->first;
}

std::string HexOf(const std::array<unsigned char, 32>& hash) {
    std::string text;
    for (const unsigned char byte : hash) text += "0123456789abcdef"[byte >> 4], text += "0123456789abcdef"[byte & 15];
    return text;
}

/// Small letters, / for \ and one / for several, so that a path and a command can be compared.
std::string Plain(std::string_view text) {
#ifdef _WIN32
    std::wstring wide(text.size(), L'\0');
    if (!text.empty()) wide.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()))));
    if (!wide.empty()) LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, wide.c_str(), static_cast<int>(wide.size()), wide.data(), static_cast<int>(wide.size()), nullptr, nullptr, 0);
    std::string small(wide.size() * 3, '\0');
    if (!wide.empty()) small.resize(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), small.data(), static_cast<int>(small.size()), nullptr, nullptr)));
#else
    std::string small(text);
    for (char& c : small) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
#endif
    std::string plain;
    for (const char letter : small) {
        const char each = letter == '\\' ? '/' : letter;
        if (each != '/' || !plain.ends_with('/')) plain += each;
    }
    return plain;
}

/// A letter that goes on with the name of a folder.
bool IsOfName(char letter) { return std::isalnum(static_cast<unsigned char>(letter)) || letter == '_' || letter == '-' || static_cast<unsigned char>(letter) >= 0x80; }

bool IsName(const std::string& name) {
    return !name.empty() && name.size() <= kLongestName && std::ranges::all_of(name, [](char letter) { return (letter >= 'a' && letter <= 'z') || (letter >= '0' && letter <= '9') || letter == '-'; });
}

/// A path that stays in the project: no drive, no start at the root, no way up.
bool StaysInside(const std::string& path) {
    if (path.empty() || path.contains(':') || path.contains('\0') || path.starts_with('/') || path.starts_with('\\')) return false;
    return std::ranges::none_of(PathFrom(path), [](const fs::path& part) { return part == ".."; });
}

std::vector<std::string> PartsOf(std::string_view path) {
    std::vector<std::string> parts;
    for (const auto part : std::views::split(path, '/'))
        if (!part.empty()) parts.emplace_back(part.begin(), part.end());
    return parts;
}

/// The texts of a list. False when it is something else.
bool TextsOf(const Json& json, std::vector<std::string>& texts) {
    if (json.is_null()) return true;
    if (!json.is_array()) return false;
    bool isGood = true;
    for (const Json& each : json)
        if (each.is_string() && !each.get_ref<const std::string&>().empty()) texts.push_back(each.get<std::string>());
        else isGood = false;
    return isGood;
}

/// Every text of what a tool was given, one for each line.
void AddTexts(const Json& json, std::string& all) {
    if (json.is_string()) all += json.get_ref<const std::string&>() + "\n";
    else if (json.is_structured())
        for (const Json& each : json) AddTexts(each, all);
}

/// The {name} of an argument that is no file of the step. Empty when all are known.
std::string UnknownName(const Step& step, const std::string& argument) {
    for (size_t at = 0; (at = argument.find('{', at)) != std::string::npos; ++at) {
        const size_t end = argument.find('}', at);
        if (end == std::string::npos) return argument;
        const std::string name = argument.substr(at + 1, end - at - 1);
        if (name != "work" && !std::ranges::contains(step.files, name, &StepFile::name)) return name;
    }
    return "";
}

fs::file_time_type TimeOf(const fs::path& file) {
    std::error_code problem;
    const fs::file_time_type time = fs::last_write_time(file, problem);
    return problem ? fs::file_time_type{} : time;
}

/// As much of the file as a list may have, and one byte more, so that a larger one is seen.
std::string StartOf(const fs::path& file) {
    std::ifstream stream(file, std::ios::binary);
    std::string text(kLargestList + 1, '\0');
    stream.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(std::max<std::streamsize>(stream.gcount(), 0)));
    return text;
}

tm LocalNow() {
    const time_t now = Now();
    tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    ::localtime_r(&now, &local);
#endif
    return local;
}

std::string Today() {
    const tm now = LocalNow();
    return std::format("{:04}-{:02}-{:02}", now.tm_year + 1900, now.tm_mon + 1, now.tm_mday);
}

Json JsonOf(const StepLesson& lesson) {
    return {{"step", lesson.step}, {"title", lesson.title}, {"line", lesson.line}, {"check", lesson.check}, {"fault", lesson.fault}, {"work", lesson.work}, {"count", lesson.count}, {"state", static_cast<int>(lesson.state)}, {"why", lesson.why}, {"when", lesson.when}};
}

StepLesson LessonFrom(const Json& json) {
    return {TextOf(json, "step"), TextOf(json, "title"), TextOf(json, "line"), TextOf(json, "check"), TextOf(json, "fault"), TextOf(json, "work"), static_cast<int>(NumberOf(json, "count")),
            static_cast<StepLesson::State>(std::clamp(static_cast<int>(NumberOf(json, "state")), 0, 3)), TextOf(json, "why"), static_cast<int64_t>(NumberOf(json, "when"))};
}

Json JsonOf(const StepRecord& record) {
    Json files = Json::array();
    for (const HandedFile& file : record.files) files.push_back({{"path", file.path}, {"hash", file.hash}, {"size", file.size}, {"written", file.written}});
    return {{"state", NameOf(record.state)}, {"tries", record.tries}, {"by", record.by}, {"files", std::move(files)}, {"faults", record.faults}, {"words", record.words}, {"question", record.question}, {"approval", record.isApproval}, {"worker", record.worker},
            {"helper", record.helper}, {"until", record.until}, {"when", record.when}, {"window", record.window}, {"born", record.born}, {"worked", record.worked}, {"asked", record.asked}, {"stuck", record.stuck}, {"stuckAt", record.stuckAt}, {"lesson", JsonOf(record.lesson)}};
}

StepRecord RecordFrom(const Json& json) {
    StepRecord record;
    record.state = StateOf(TextOf(json, "state"));
    record.tries = static_cast<int>(NumberOf(json, "tries"));
    record.by = TextOf(json, "by"), record.question = TextOf(json, "question"), record.isApproval = FlagOf(json, "approval"), record.words = TextOf(json, "words"), record.worker = TextOf(json, "worker"), record.helper = TextOf(json, "helper"), record.born = TextOf(json, "born");
    for (const Json& file : PartOf(json, "files")) {
        const Json& size = PartOf(file, "size");
        const Json& written = PartOf(file, "written"); // not by NumberOf: a time has more digits than a double keeps
        record.files.push_back({TextOf(file, "path"), TextOf(file, "hash"), size.is_number_integer() ? size.get<int64_t>() : 0, written.is_number_integer() ? written.get<int64_t>() : 0});
    }
    for (const Json& each : PartOf(json, "faults")) TextsOf(each, record.faults.emplace_back());
    record.until = static_cast<int64_t>(NumberOf(json, "until")), record.when = static_cast<int64_t>(NumberOf(json, "when"));
    record.window = static_cast<unsigned long>(NumberOf(json, "window"));
    record.worked = NumberOf(json, "worked"), record.asked = static_cast<int>(NumberOf(json, "asked")), record.stuck = TextOf(json, "stuck"), record.stuckAt = TextOf(json, "stuckAt");
    record.lesson = LessonFrom(PartOf(json, "lesson"));
    return record;
}

/// This window or another one that is still there.
bool IsThere(const StepRecord& record) { return (record.window == OwnId() && record.born == OwnBirth()) || IsAnotherWindow(record.window, record.born); }

/// Size and time as they are on the disk now. The size is -1 for a file that is gone.
std::pair<int64_t, int64_t> LookAt(const fs::path& file) {
    std::error_code problem;
    const uintmax_t size = fs::file_size(file, problem);
    if (problem) return {-1, 0};
    return {static_cast<int64_t>(size), static_cast<int64_t>(TimeOf(file).time_since_epoch().count())};
}

} // namespace

// ─── The list ───────────────────────────────────────────────────────────────

const Step* StepList::Find(std::string_view name) const {
    const auto found = std::ranges::find(steps, name, &Step::name);
    return found == steps.end() ? nullptr : &*found;
}

StepList StepsFrom(const std::string& text) {
    StepList list;
    const auto wrong = [&](std::string problem) {
        if (list.problem.empty()) list.problem = std::move(problem);
    };
    if (text.size() > kLargestList) return wrong("The file is larger than 100 KB"), list;
    const Json json = Json::parse(text, nullptr, false);
    if (!json.is_object()) return wrong("It is not JSON with an object"), list;
    if (NumberOf(json, "version") != 1) wrong("version has to be 1");
    list.works = TextOf(json, "works");
    if (list.works.empty() && !PartOf(json, "works").is_null()) wrong("works has to be a pattern of folders, such as Creatures/*/*");
    if (!list.works.empty() && (!StaysInside(list.works) || list.works.contains('\\') || std::ranges::any_of(PartsOf(list.works), [](const std::string& part) { return part != "*" && (part.contains('*') || part.contains('?')); })))
        wrong("works has to be a folder of the project, with * only for one whole name");
    const Json& steps = PartOf(json, "steps");
    if (!steps.is_array() || steps.empty()) return wrong("steps has to be a list with at least one step"), list;
    if (steps.size() > kMostSteps) wrong(std::format("There can be {} steps", kMostSteps));
    for (const Json& given : steps) {
        Step step;
        step.name = TextOf(given, "name");
        const auto wrongHere = [&](const std::string& problem) { wrong("Step \"" + step.name + "\": " + problem); };
        if (!IsName(step.name)) wrongHere("the name has 1 to 40 of a-z, 0-9 and -");
        else if (list.Find(step.name)) wrongHere("the name is there twice");
        step.title = TextOf(given, "title").empty() ? step.name : TextOf(given, "title");
        step.directive = TextOf(given, "directive");
        if (!StaysInside(step.directive.substr(0, step.directive.find('#')))) wrongHere("directive has to be a file of the project");
        if (!TextsOf(PartOf(given, "after"), step.after)) wrongHere("after has to be a list of names");
        for (const std::string& before : step.after)
            if (!list.Find(before)) wrongHere("after names \"" + before + "\", which is no step above it"); // so that none waits for itself
        const Json& files = PartOf(given, "files");
        if (!files.is_array() || files.empty() || files.size() > kMostFiles) wrongHere(std::format("files has to have 1 to {}", kMostFiles));
        else
            for (const Json& each : files) {
                const StepFile file{TextOf(each, "name"), TextOf(each, "what")};
                if (!IsName(file.name) || file.name == "work" || std::ranges::contains(step.files, file.name, &StepFile::name)) wrongHere("each file has a name of its own, of a-z, 0-9 and -");
                step.files.push_back(file);
            }
        if (!TextsOf(PartOf(given, "references"), step.references) || !std::ranges::all_of(step.references, StaysInside)) wrongHere("references has to be a list of files of the project");
        const Json& checks = PartOf(given, "checks");
        if (!checks.is_null() && !checks.is_array()) wrongHere("checks has to be a list");
        else
            for (const Json& each : checks) {
                StepCheck check{TextOf(each, "title"), {}};
                if (!TextsOf(PartOf(each, "run"), check.run) || check.run.empty() || !StaysInside(check.run[0]) || !Plain(check.run[0]).ends_with(".py")) {
                    wrongHere("run of a check begins with a .py of the project");
                    continue;
                }
                for (const std::string& argument : check.run)
                    if (const std::string name = UnknownName(step, argument); !name.empty()) wrongHere("a check asks for {" + name + "}, which is no file of the step");
                if (check.title.empty()) check.title = check.run[0];
                step.checks.push_back(std::move(check));
            }
        const Json& opens = PartOf(given, "opens");
        if (!opens.is_null() && !opens.is_object()) wrongHere("opens has to have commands and tools");
        if (!TextsOf(PartOf(opens, "commands"), step.commands) || !TextsOf(PartOf(opens, "tools"), step.tools)) wrongHere("opens has lists of texts that are not empty");
        for (std::string& command : step.commands) command = Plain(command);
        const Json& person = PartOf(given, "person");
        if (!person.is_null() && !person.is_boolean()) wrongHere("person has to be true or false");
        step.asksPerson = !person.is_null() && person != Json(false);
        list.steps.push_back(std::move(step));
    }
    return list;
}

PartPlace PlaceUnder(std::string_view text, std::string_view heading) {
    const auto trimmed = [](std::string_view line) {
        while (!line.empty() && std::string_view(" \t\r\n").contains(line.back())) line.remove_suffix(1);
        while (!line.empty() && std::string_view(" \t\r\n").contains(line.front())) line.remove_prefix(1);
        return line;
    };
    const std::string_view wanted = trimmed(heading);
    PartPlace place;
    bool isCode = false;
    for (size_t at = 0; at < text.size();) {
        const size_t next = std::min(text.find('\n', at), text.size() - 1) + 1;
        const std::string_view line = trimmed(text.substr(at, next - at));
        if (line.starts_with("```") || line.starts_with("~~~")) isCode = !isCode;
        const size_t marks = isCode ? 0 : std::min(line.find_first_not_of('#'), line.size());
        if (marks && marks <= 6 && (marks == line.size() || line[marks] == ' ')) {
            if (place.level && marks <= place.level) return place.to = at, place;
            if (!place.level && trimmed(line.substr(marks)) == wanted) place.level = marks, place.from = next;
        }
        at = next;
    }
    return place.to = text.size(), place;
}

std::string PartUnder(const std::string& text, std::string_view heading) {
    const PartPlace place = PlaceUnder(text, heading);
    if (!place.level) return {};
    std::string part = text.substr(place.from, place.to - place.from);
    if (part.find_first_not_of(" \t\r\n") == std::string::npos) return {};
    return place.to == text.size() ? part + '\n' : part; // as it always was, because the person accepted its hash
}

// ─── Marks and days ─────────────────────────────────────────────────────────

std::string HashOfText(std::string_view text) {
    std::array<unsigned char, 32> hash{};
#ifdef _WIN32
    std::string given(text); // the function does not take what is const
    BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<unsigned char*>(given.data()), static_cast<ULONG>(given.size()), hash.data(), static_cast<ULONG>(hash.size()));
#else
    for (size_t lane = 0; lane < 4; ++lane) {
        uint64_t h = 14695981039346656037ull ^ (lane * 0x9e3779b97f4a7c15ull);
        for (unsigned char c : text) h = (h ^ c) * 1099511628211ull;
        for (size_t b = 0; b < 8; ++b) hash[lane * 8 + b] = static_cast<unsigned char>((h >> (b * 8)) & 0xFFu);
    }
#endif
    return HexOf(hash);
}

int64_t NextMidnight() {
    tm day = LocalNow();
    ++day.tm_mday, day.tm_hour = day.tm_min = day.tm_sec = 0, day.tm_isdst = -1;
    return static_cast<int64_t>(mktime(&day));
}

StepSources SourcesOf(const StepList& list, const fs::path& folder) {
    StepSources sources;
    for (const Step& step : list.steps) {
        for (const StepCheck& check : step.checks) sources.hashes[check.run[0]] = HashOfFile(folder / PathFrom(check.run[0]));
        for (const std::string& reference : step.references) sources.hashes[reference] = HashOfFile(folder / PathFrom(reference));
        const size_t mark = step.directive.find('#');
        std::string text = ReadFile(folder / PathFrom(step.directive.substr(0, mark)));
        if (mark != std::string::npos) text = PartUnder(text, step.directive.substr(mark + 1));
        if (!IsUtf8(text)) text.clear();
        sources.hashes[step.directive] = HashOfText(text);
        sources.directives[step.name] = std::move(text);
    }
    return sources;
}

std::string Steps::MarkOf(const std::string& text, const StepSources& sources) {
    if (text.empty()) return {};
    std::string all = HashOfText(text);
    for (const auto& [path, hash] : sources.hashes) all.append(path).append(":").append(hash).append(".");
    return HashOfText(all);
}

std::string Steps::Directive(const std::string& step) const {
    const auto found = m_acceptedSources.directives.find(step);
    return found == m_acceptedSources.directives.end() ? "" : found->second;
}

std::vector<std::string> Steps::Changed() const {
    std::vector<std::string> changed;
    if (m_acceptedMark.empty()) return changed;
    for (const auto& [path, hash] : m_sources.hashes)
        if (const auto old = m_acceptedSources.hashes.find(path); old == m_acceptedSources.hashes.end() || old->second != hash) changed.push_back(path);
    return changed;
}

// ─── Following the files ────────────────────────────────────────────────────

void Steps::Open(fs::path folder, fs::path store, fs::path file) {
    *this = Steps();
    m_folder = std::move(folder), m_store = std::move(store), m_file = std::move(file);
    if (!m_file.empty())
        if (const Json state = Json::parse(ReadFile(m_file), nullptr, false); state.is_object()) m_stateTime = TimeOf(m_file), ReadState(state);
    ReadList();
}

void Steps::Update(double now) {
    if (m_folder.empty()) return;
    TakeHashes();
    if (now < m_next) return;
    m_next = now + 1;
    ReadList();
    if (!HasList()) return;
    if (!m_file.empty())
        if (const auto time = TimeOf(m_file); time != m_stateTime)
            if (const Json state = Json::parse(ReadFile(m_file), nullptr, false); state.is_object()) m_stateTime = time, ReadState(state);
    if (!m_store.empty())
        if (const fs::path day = m_store / "steps/day.json"; TimeOf(day) != m_dayTime)
            if (const Json count = Json::parse(ReadFile(day), nullptr, false); count.is_object()) m_dayTime = TimeOf(day), m_day = TextOf(count, "day"), m_checks = static_cast<int>(NumberOf(count, "count"));
    ForgetGone();
}

void Steps::ReadList() {
    const fs::path file = m_folder / kListFile;
    const auto time = TimeOf(file);
    std::vector<fs::file_time_type> times;
    for (const std::string& source : m_sourceFiles) times.push_back(TimeOf(m_folder / PathFrom(source)));
    if (time == m_listTime && times == m_sourceTimes) return;
    std::string text = time == fs::file_time_type{} ? "" : StartOf(file);
    if (text.empty() && time != fs::file_time_type{}) return; // somebody writes it now
    m_listTime = time;
    m_ofProject = std::move(text);
    const StepList list = StepsFrom(m_ofProject);
    m_sourceFiles.clear(), m_sourceTimes.clear();
    for (const Step& step : list.steps) {
        m_sourceFiles.push_back(step.directive.substr(0, step.directive.find('#')));
        for (const StepCheck& check : step.checks) m_sourceFiles.push_back(check.run[0]);
        m_sourceFiles.insert(m_sourceFiles.end(), step.references.begin(), step.references.end());
    }
    for (const std::string& source : m_sourceFiles) m_sourceTimes.push_back(TimeOf(m_folder / PathFrom(source))); // before they are read: what is written meanwhile has another time
    m_sources = SourcesOf(list, m_folder);
    m_mark = MarkOf(m_ofProject, m_sources);
    m_list = StepsFrom(Text());
    m_foldersAt = {};
}

void Steps::ReadState(const Json& state) {
    m_state = state;
    const Json& list = PartOf(state, "list");
    m_accepted = TextOf(list, "text"), m_acceptedMark = m_accepted.empty() ? "" : TextOf(list, "mark");
    m_acceptedSources = {};
    for (const auto& [name, kept] : {std::pair{"hashes", &m_acceptedSources.hashes}, std::pair{"directives", &m_acceptedSources.directives}})
        if (const Json& given = PartOf(list, name); given.is_object())
            for (const auto& [key, value] : given.items())
                if (value.is_string()) (*kept)[key] = value.get<std::string>();
    m_list = StepsFrom(Text());
    m_works.clear(), m_lessons.clear();
    for (const Json& lesson : PartOf(state, "lessons")) m_lessons.push_back(LessonFrom(lesson));
    if (const Json& works = PartOf(state, "works"); works.is_object())
        for (const auto& [work, steps] : works.items())
            if (steps.is_object())
                for (const auto& [step, record] : steps.items()) m_works[work][step] = RecordFrom(record);
    ForgetGone();
}

void Steps::ForgetGone() {
    for (auto& [work, steps] : m_works)
        for (auto& [step, record] : steps)
            if ((record.state == StepState::Checking || record.state == StepState::Waits) && !IsThere(record)) record.state = StepState::Again;
}

bool Steps::HasList() const { return !m_ofProject.empty() || !m_accepted.empty(); }

bool Steps::Accept(const std::string& mark) {
    const StepSources sources = SourcesOf(StepsFrom(m_ofProject), m_folder);
    if (mark != m_mark || MarkOf(m_ofProject, sources) != mark) return false;
    return ChangeFile([&](Json& state) { state["list"] = {{"mark", m_mark}, {"text", m_ofProject}, {"hashes", sources.hashes}, {"directives", sources.directives}}; });
}

// ─── The pieces of work ─────────────────────────────────────────────────────

const std::vector<std::string>& Steps::Folders() const {
    const auto now = std::chrono::steady_clock::now();
    if (m_foldersAt != std::chrono::steady_clock::time_point{} && now - m_foldersAt < kFoldersStay) return m_folders;
    m_foldersAt = now;
    m_folders = {""};
    for (const std::string& part : PartsOf(m_list.works)) {
        std::vector<std::string> inside;
        for (const std::string& parent : m_folders) {
            std::error_code problem;
            for (const fs::directory_entry& entry : fs::directory_iterator(m_folder / PathFrom(parent), fs::directory_options::skip_permission_denied, problem)) {
                std::error_code other;
                const std::string name = PathText(entry.path().filename());
                if (entry.is_directory(other) && (part == "*" ? !name.starts_with('.') : Plain(name) == Plain(part))) inside.push_back(parent.empty() ? name : std::format("{}/{}", parent, name));
            }
        }
        m_folders = std::move(inside);
    }
    return m_folders;
}

std::string Steps::WorkOf(std::string_view given) const {
    if (given.empty() || m_folder.empty()) return {};
    std::string text(given);
    if (text.size() > 2 && text[0] == '/' && std::isalpha(static_cast<unsigned char>(text[1])) && text[2] == '/') text = std::string(1, text[1]) + ":" + text.substr(2); // as Git Bash writes a drive
    const std::string root = Plain(PathText(m_folder.lexically_normal()) + "/");
    std::string path = Plain(PathText((m_folder / PathFrom(text)).lexically_normal()) + "/");
    if (!path.starts_with(root)) return {};
    path = path.substr(root.size());
    if (path.ends_with('/')) path.pop_back();
    if (PartsOf(m_list.works).empty()) return path.empty() || path == "." ? "." : "";
    const auto find = [&]() -> std::string {
        const auto found = std::ranges::find(Folders(), path, [](const std::string& folder) { return Plain(folder); });
        return found == m_folders.end() ? "" : *found;
    };
    if (std::string found = find(); !found.empty()) return found;
    std::error_code problem;
    if (PartsOf(path).size() != PartsOf(m_list.works).size() || !fs::is_directory(m_folder / PathFrom(path), problem)) return {};
    m_foldersAt = {}; // it is new
    return find();
}

std::vector<std::string> Steps::WorksIn(std::string_view text) const {
    if (PartsOf(m_list.works).empty()) return {"."};
    std::vector<std::string> works;
    const std::string all = Plain(text);
    for (const std::string& folder : Folders()) {
        const std::string name = Plain(folder);
        for (size_t at = 0; (at = all.find(name, at)) != std::string::npos; ++at)
            if ((!at || !IsOfName(all[at - 1])) && (at + name.size() == all.size() || !IsOfName(all[at + name.size()]))) {
                works.push_back(folder);
                break;
            }
    }
    return works;
}

// ─── How far each one is ────────────────────────────────────────────────────

const StepRecord* Steps::Find(const std::string& work, const std::string& step) const {
    const auto steps = m_works.find(work);
    if (steps == m_works.end()) return nullptr;
    const auto record = steps->second.find(step);
    return record == steps->second.end() ? nullptr : &record->second;
}

bool Steps::IsOpen(const std::string& work, const std::string& step) {
    const Step* asked = m_list.Find(step);
    const StepRecord* record = Find(work, step);
    if (!asked || !m_list.problem.empty() || !record || record->state != StepState::Open || record->files.empty()) return false;
    for (const HandedFile& file : record->files)
        if (LookAt(m_folder / PathFrom(file.path)) != std::pair(file.size, file.written)) {
            if (!m_hashing.IsWorking())
                m_hashing.Start([work, step, files = record->files, folder = m_folder] {
                    Hashed hashed{work, step, files};
                    for (HandedFile& each : hashed.files) {
                        const fs::path path = folder / PathFrom(each.path);
                        std::tie(each.size, each.written) = LookAt(path); // before the hash: what is written meanwhile has another time
                        each.hash = HashOfFile(path);
                    }
                    return hashed;
                });
            return false;
        }
    return std::ranges::all_of(asked->after, [&](const std::string& before) { return IsOpen(work, before); });
}

void Steps::TakeHashes() {
    const std::optional<Hashed> hashed = m_hashing.Take();
    if (!hashed) return;
    Change(hashed->work, hashed->step, [&](StepRecord& record) {
        if (record.state != StepState::Open || record.files.size() != hashed->files.size()) return; // it was handed in again meanwhile
        for (size_t i = 0; i < record.files.size(); ++i) {
            if (record.files[i].path != hashed->files[i].path) return;
            if (record.files[i].hash == hashed->files[i].hash) continue;
            record.state = StepState::None, record.tries = 0, record.by.clear();
            record.faults = {{hashed->files[i].path + " changed after it was accepted"}};
            return;
        }
        record.files = hashed->files;
    });
}

std::string Steps::WhyShut(const std::string& work, const Step& step) {
    if (!m_list.problem.empty()) return std::format("{} is wrong, so everything that it names stays shut: {}. The person has to mend it.", kListFile, m_list.problem);
    if (IsOpen(work, step.name)) return {};
    const StepRecord* record = Find(work, step.name);
    if (record && record->state == StepState::Open)
        for (const std::string& before : step.after)
            if (const Step* first = m_list.Find(before))
                if (std::string why = WhyShut(work, *first); !why.empty()) return why;
    const auto wordsOf = [&]() -> std::string {
        if (!record) return "nobody handed it in";
        switch (record->state) {
        case StepState::Checking: return "it is being checked";
        case StepState::Waits: return "its check waits until " + ClockText(record->until ? record->until : NextMidnight()) + " and goes on by itself";
        case StepState::Again: return "it was not accepted, or its check did not end";
        case StepState::Larger: return "a larger model does it now";
        case StepState::Person: return "it waits for the person";
        case StepState::Open: return "one of its files was written again and is looked at now. Try again in a moment";
        case StepState::None: break;
        }
        return record->faults.empty() || record->faults.back().empty() ? "nobody handed it in" : record->faults.back().front();
    };
    const bool isTurn = !record || record->state == StepState::None || record->state == StepState::Again;
    return std::format("{} of {} is not accepted yet ({}).{} Do not try another way to run this.", step.name, work, wordsOf(), isTurn ? " Hand it in with hand_in." : "");
}

std::string Steps::WhatShuts(const std::string& tool, const Json& input, const std::string& folder) {
    if (!HasList()) return {};
    const std::string command = TextOf(input, "command");
    const bool isCommand = tool == "Bash" || tool == "PowerShell" || (tool.empty() && !command.empty());
    std::string text = command;
    if (!isCommand) text.clear(), AddTexts(input, text);
    const std::string plain = Plain(text);
    for (const Step& step : m_list.steps) {
        const bool isMeant = isCommand ? std::ranges::any_of(step.commands, [&](const std::string& part) { return plain.contains(part); }) : std::ranges::contains(step.tools, tool);
        if (!isMeant) continue;
        std::vector<std::string> works = WorksIn(text);
        if (works.empty()) works = WorksIn(folder);
        if (works.empty()) return std::format("This needs the step {}, and it does not say for which piece of work. Write the folder of the work in it, one of {}.", step.name, m_list.works);
        for (const std::string& work : works)
            if (std::string why = WhyShut(work, step); !why.empty()) return why;
    }
    return {};
}

// ─── Changes ────────────────────────────────────────────────────────────────

bool Steps::ChangeFile(const std::function<void(Json&)>& change) {
    if (m_file.empty()) {
        Json state = m_state;
        change(state);
        ReadState(state);
        return true;
    }
    const FileTurn turn(m_file, kLongestTurn);
    if (!turn.IsMine()) return false; // what another window writes now would be lost, or this
    Json state = Json::parse(ReadFile(m_file), nullptr, false);
    if (!state.is_object()) state = m_state;
    const Json before = state;
    change(state);
    state["version"] = 1;
    if (state != before && !WriteWhole(m_file, JsonText(state)).empty()) return false;
    m_stateTime = TimeOf(m_file);
    ReadState(state);
    return true;
}

bool Steps::Change(const std::string& work, const std::string& step, const std::function<void(StepRecord&)>& change) {
    return ChangeFile([&](Json& state) {
        StepRecord record = RecordFrom(PartOf(PartOf(PartOf(state, "works"), work.c_str()), step.c_str()));
        change(record);
        record.when = Now();
        state["works"][work][step] = JsonOf(record);
    });
}

bool Steps::TakeCheck(int most) {
    const std::string today = Today();
    if (m_store.empty()) {
        if (m_day != today) m_day = today, m_checks = 0;
        if (m_checks >= most) return false;
        ++m_checks;
        return true;
    }
    const fs::path file = m_store / "steps/day.json";
    const FileTurn turn(file, kLongestTurn);
    if (!turn.IsMine()) return false;
    const std::string text = ReadFile(file);
    const Json day = Json::parse(text, nullptr, false);
    std::error_code problem;
    if (text.empty() && fs::exists(file, problem)) return false; // it could not be read
    // One that is broken counts as full, so that it is right again tomorrow.
    int count = day.is_object() ? (TextOf(day, "day") == today ? static_cast<int>(NumberOf(day, "count", most)) : 0) : text.empty() ? 0 : most;
    const bool isLeft = count < most;
    if (isLeft) ++count;
    const Json written = {{"day", today}, {"count", count}};
    if (!WriteWhole(file, JsonText(written)).empty()) return false;
    m_day = today, m_checks = count, m_dayTime = TimeOf(file);
    return isLeft;
}

void Steps::GiveCheckBack() {
    const std::string today = Today();
    if (m_store.empty()) {
        if (m_day == today && m_checks > 0) --m_checks;
        return;
    }
    const fs::path file = m_store / "steps/day.json";
    const FileTurn turn(file, kLongestTurn);
    if (!turn.IsMine()) return;
    const Json day = Json::parse(ReadFile(file), nullptr, false);
    const int count = static_cast<int>(NumberOf(day, "count")) - 1;
    const Json written = {{"day", today}, {"count", count}};
    if (TextOf(day, "day") != today || count < 0 || !WriteWhole(file, JsonText(written)).empty()) return;
    m_day = today, m_checks = count, m_dayTime = TimeOf(file);
}

int Steps::ChecksToday() const { return m_day == Today() ? m_checks : 0; }

// ─── Lessons ────────────────────────────────────────────────────────────────

bool Steps::Learn() {
    if (MustAsk() || !m_list.problem.empty()) return false;
    for (const auto& [work, records] : m_works)
        for (const auto& [step, record] : records)
            if (record.state == StepState::Open && !record.lesson.title.empty())
                return ChangeFile([work = std::string(work), step = std::string(step)](Json& state) {
                    Json& record = state["works"][work][step];
                    StepLesson lesson = LessonFrom(PartOf(record, "lesson"));
                    record.erase("lesson");
                    if (lesson.title.empty()) return; // another window counted it
                    lesson.step = step, lesson.work = work, lesson.count = 1, lesson.when = Now();
                    Json& all = state["lessons"];
                    if (!all.is_array()) all = Json::array();
                    for (Json& each : all) {
                        StepLesson known = LessonFrom(each);
                        if (known.step != step || Plain(known.title) != Plain(lesson.title)) continue;
                        ++known.count, known.work = work;
                        if (known.state == StepLesson::State::Counted) known.line = lesson.line, known.check = lesson.check, known.fault = lesson.fault;
                        each = JsonOf(known);
                        return;
                    }
                    if (all.size() >= kMostLessons)
                        if (const auto old = std::ranges::find_if(all, [](const Json& each) { return LessonFrom(each).state == StepLesson::State::Counted; }); old != all.end()) all.erase(old);
                    if (all.size() < kMostLessons) all.push_back(JsonOf(lesson));
                });
    for (const auto& [work, records] : m_works)
        if (std::ranges::any_of(records, [](const auto& each) { return each.second.state == StepState::Checking; })) return false; // it reads the directive now
    const auto isDone = [&](const std::string& work) {
        return std::ranges::all_of(m_list.steps, [&](const Step& step) {
            const StepRecord* record = Find(work, step.name);
            return record && record->state == StepState::Open;
        });
    };
    const std::vector<StepLesson> lessons = m_lessons; // the list is read again with each change
    for (const StepLesson& lesson : lessons)
        if (lesson.state == StepLesson::State::Counted && lesson.count >= kLessonGoesIn && isDone(lesson.work))
            if (ChangeDirective(lesson.step, lesson.title, true)) return true;
    return false;
}

bool Steps::TakeBack(const std::string& step, const std::string& title) { return ChangeDirective(step, title, false); }

bool Steps::ChangeDirective(const std::string& step, const std::string& title, bool isIn) {
    const Step* found = m_list.Find(step);
    const std::string named = found ? found->directive : "";
    const size_t mark = named.find('#');
    const std::string path = named.substr(0, mark), heading = mark == std::string::npos ? "" : named.substr(mark + 1);
    const fs::path file = m_folder / PathFrom(path);
    std::string before, after;
    bool isChanged = false;
    const bool isKept = ChangeFile([&](Json& state) {
        Json& all = state["lessons"];
        const auto entry = std::ranges::find_if(all, [&](const Json& each) { return TextOf(each, "step") == step && TextOf(each, "title") == title; });
        if (entry == all.end()) return;
        StepLesson lesson = LessonFrom(*entry);
        if (lesson.state != (isIn ? StepLesson::State::Counted : StepLesson::State::In)) return;
        const auto end = [&](StepLesson::State now, const std::string& why) {
            if (lesson.state == now && lesson.why == why) return;
            lesson.state = now, lesson.why = why, lesson.when = Now(), isChanged = true;
            *entry = JsonOf(lesson);
        };
        const StepSources sources = SourcesOf(m_list, m_folder);
        const bool isAccepted = MarkOf(m_accepted, sources) == m_acceptedMark && TextOf(PartOf(state, "list"), "mark") == m_acceptedMark;
        if (isIn && !isAccepted) return; // the person looks at another text first
        std::error_code problem;
        const fs::path inside = fs::weakly_canonical(file, problem).lexically_relative(fs::weakly_canonical(m_folder, problem)); // a link can lead out of the project
        if (path.empty() || inside.empty() || *inside.begin() == ".." || !(Plain(path).ends_with(".md") || Plain(path).ends_with(".txt"))) return end(isIn ? StepLesson::State::Out : StepLesson::State::Back, "The directive is no text file of this project.");
        const std::string old = ReadFile(file);
        const std::string part = heading.empty() ? old : PartUnder(old, heading);
        if (isIn) {
            if (const std::string why = WhyNoLesson(lesson.line, part); !why.empty()) return end(StepLesson::State::Out, why);
            if (LessonLines(part) >= kMostLessonLines) return end(StepLesson::State::Counted, std::format("It waits: the directive has {} lessons already. Take one back to make room.", kMostLessonLines));
            if (part.size() + lesson.line.size() + 200 > kLongestDirective) return end(StepLesson::State::Counted, "It waits: the directive is too long for one more line.");
        }
        std::string text = isIn ? WithLesson(old, heading, lesson.line) : WithoutLesson(old, heading, lesson.line);
        if (text == old) return end(isIn ? StepLesson::State::Out : StepLesson::State::Back, isIn ? "The directive has no place for it." : "The line was not there any more as it was written.");
        if (!WriteWhole(file, text).empty()) return;
        before = old, after = std::move(text);
        end(isIn ? StepLesson::State::In : StepLesson::State::Back, "");
        const StepSources now = SourcesOf(m_list, m_folder);
        const bool isOnlyThis = ReadFile(file) == after && std::ranges::all_of(now.hashes, [&](const auto& each) { return each.first.substr(0, each.first.find('#')) == path || sources.hashes.at(each.first) == each.second; });
        if (isAccepted && isOnlyThis) state["list"]["mark"] = MarkOf(m_accepted, now), state["list"]["hashes"] = now.hashes, state["list"]["directives"] = now.directives;
    });
    if (!isKept && !after.empty() && ReadFile(file) == after) WriteWhole(file, before); // the state would not know of it
    if (isKept && !after.empty()) ReadList(); // or the list counts as another one for a second
    return isKept && isChanged;
}

std::string Steps::Project() const { return HashOfText(Plain(PathText(m_folder))).substr(0, 12); }

void Steps::Write(const StepNumbers& numbers) const {
    if (m_store.empty()) return;
    const fs::path file = NumbersFile();
    const FileTurn turn(file, kLongestTurn);
    if (!turn.IsMine()) return;
    const Json line = {{"day", Today()}, {"project", Project()}, {"step", numbers.step}, {"worker", numbers.worker}, {"supervisor", numbers.supervisor},
                       {"try", numbers.tries}, {"round", numbers.round}, {"verdict", numbers.verdict}, {"cause", numbers.cause}, {"free", numbers.isFreeGood}, {"in", numbers.in}, {"out", numbers.out},
                       {"cost", numbers.cost}, {"seconds", numbers.seconds}, {"directive", numbers.directive}, {"lesson", numbers.hasLesson}};
    std::ofstream(file, std::ios::binary | std::ios::app) << OneLine(line) + "\n";
}

} // namespace next
