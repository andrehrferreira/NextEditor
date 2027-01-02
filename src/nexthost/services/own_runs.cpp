#include "nexthost/services/own_runs.h"
#include "nexthost/services/file_kinds.h"
#include "nexthost/services/own_keeper.h"
#include "nexthost/services/project_files.h"
#include "platform/files.h"
#include "platform/move_files.h"
#include "platform/process.h"
#include "platform/secrets.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <format>
#include <stdexcept>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next::services::own {
namespace {

namespace fs = std::filesystem;

constexpr const char *kEntry = "own-script.json", *kRuns = "own", *kStarted = "started", *kWordsFile = "words.txt";
constexpr size_t kLargestPicture = 16 << 20, kLongestWords = 500, kMostFiles = 50;
constexpr uintmax_t kMostBytes = 1ull << 30;
/// A keeper that another host started shows itself within this.
constexpr std::chrono::seconds kComesUp{10};

struct Parts {
    /// For somebody of the team.
    bool isLent = false;
    long long number = 0;
    int run = 0;
    auto operator<=>(const Parts&) const = default;
};

/// "j12-1" as 12 and 1, and "t7-1" as 7 and 1 for the team. Nothing for another name.
std::optional<Parts> PartsOf(std::string_view name) {
    if (!name.starts_with('j') && !name.starts_with('t')) return {};
    Parts parts{.isLent = name.front() == 't'};
    const char* const end = name.data() + name.size();
    const auto job = std::from_chars(name.data() + 1, end, parts.number);
    if (job.ec != std::errc() || job.ptr == end || *job.ptr != '-') return {};
    const auto run = std::from_chars(job.ptr + 1, end, parts.run);
    return run.ec == std::errc() && run.ptr == end ? std::optional(parts) : std::nullopt;
}

std::string LentName(long long number) { return std::format("t{}-1", number); }

int NumberFor(const Entry& entry, long long count) { return static_cast<int>(entry.from + count % (static_cast<long long>(entry.to) - entry.from + 1)); }

/// What it said last, for a person to read.
std::string LastWords(const Json& ended) {
    std::string words = HideSecrets(ended.value("words", ""));
    while (!words.empty() && std::isspace(static_cast<unsigned char>(words.back()))) words.pop_back();
    if (words.empty()) return {};
    size_t from = words.size() > kLongestWords ? words.size() - kLongestWords : 0;
    while (from < words.size() && (static_cast<unsigned char>(words[from]) & 0xC0) == 0x80) ++from;
    return ". The last that it said: " + words.substr(from);
}

Outcome No(std::string reason) { return {.answer = Answer::Refused, .reason = std::move(reason)}; }

/// The files of these kinds in the folder of the script. A link is not followed, because it can show any file of the computer.
std::vector<fs::path> MadeIn(const fs::path& out, const std::vector<std::string>& gives) {
    std::vector<fs::path> files;
    uintmax_t bytes = 0;
    std::error_code problem;
    for (auto each = fs::recursive_directory_iterator(out, problem); !problem && each != fs::recursive_directory_iterator(); each.increment(problem)) {
#ifdef _WIN32
        const DWORD kind = GetFileAttributesW(each->path().c_str());
        if (kind == INVALID_FILE_ATTRIBUTES || kind & FILE_ATTRIBUTE_REPARSE_POINT) {
            each.disable_recursion_pending();
            continue;
        }
        const bool isDir = (kind & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
        std::error_code stEc;
        const fs::file_status st = fs::symlink_status(each->path(), stEc);
        if (stEc || st.type() == fs::file_type::symlink) {
            each.disable_recursion_pending();
            continue;
        }
        const bool isDir = st.type() == fs::file_type::directory;
#endif
        std::string end = PathText(each->path().extension());
        std::ranges::transform(end, end.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
        if (isDir || !std::ranges::contains(gives, end)) continue;
        bytes += fs::file_size(each->path(), problem);
        files.push_back(each->path());
    }
    if (problem) throw std::runtime_error("The folder of its files could not be read: " + problem.message());
    if (files.size() > kMostFiles) throw std::runtime_error(std::format("It made {} files, and at most {} are taken", files.size(), kMostFiles));
    if (bytes > kMostBytes) throw std::runtime_error("It made more than 1 GB");
    std::ranges::sort(files);
    return files;
}

} // namespace

bool Runs::Earlier::operator()(const std::string& one, const std::string& other) const { return PartsOf(one) < PartsOf(other); }

Runs::~Runs() {
    if (lend::TheDesk().maker == this) lend::TheDesk().maker = nullptr;
    for (auto& [name, run] : m_runs) {
        if (run.copy) run.copy->isStopped = true;
        if (run.keeper) {
#ifdef _WIN32
            CloseHandle(run.keeper);
#endif
        }
    }
}

std::string Runs::Open(const fs::path& store) {
    m_store = store;
    lend::TheDesk().maker = this;
    std::error_code problem;
    for (const auto& each : fs::directory_iterator(store / kRuns, problem))
        if (const std::string name = PathText(each.path().filename()); PartsOf(name)) m_runs.try_emplace(name);
    if (!fs::exists(store / kEntry, problem)) return {};
    try {
        m_entry = EntryFrom(Json::parse(next::ReadFile(store / kEntry)));
    } catch (const std::exception& wrong) {
        return std::format("The 3D script of the person is off, because {} cannot be read: {}", kEntry, wrong.what());
    }
    return {};
}

void Runs::Set(std::optional<Entry> entry) {
    std::error_code problem;
    if (!entry) fs::remove(m_store / kEntry, problem);
    const std::string wrong = entry ? WriteWhole(m_store / kEntry, ToJson(*entry).dump(1, ' ', false, Json::error_handler_t::replace)) : problem ? problem.message() : "";
    if (!wrong.empty()) throw std::runtime_error("It could not be written: " + wrong);
    m_entry = std::move(entry);
}

std::string Runs::WhyNot(const Work& work) const {
    if (!m_entry) return "Our 3D is not set up";
    if (std::ranges::any_of(work.from, [](const Work::Picture& picture) { return picture.bytes.size() > kLargestPicture; })) return "Our 3D takes pictures of at most 16 MB";
    return own::WhyNot(*m_entry, work.from.size());
}

void Runs::Prepare(const std::string& name, const Work& work, int number, double minutes) {
    const fs::path folder = Folder(name);
    if (!DeleteOnDisk(folder)) throw std::runtime_error("The folder of an earlier run is in use");
    fs::create_directories(folder / kOutFolder);
    const auto write = [&](const fs::path& file, const std::string& bytes) {
        if (const std::string wrong = WriteWhole(file, bytes); !wrong.empty()) throw std::runtime_error("What it starts from could not be written: " + wrong);
        return file;
    };
    Given given{.number = number, .out = folder / kOutFolder};
    constexpr const char* kSides[] = {"front", "left", "back", "right"};
    for (size_t i = 0; i < work.from.size(); ++i) given.pictures.push_back(write(folder / (kSides[i] + std::string(work.from[i].type == "image/jpeg" ? ".jpg" : "." + work.from[i].type.substr(6))), work.from[i].bytes));
    if (work.from.empty()) given.words = write(folder / kWordsFile, work.prompt);
    write(folder / kRun, Json{{"program", PathText(m_entry->program)}, {"folder", PathText(m_entry->folder)}, {"arguments", ArgumentsOf(*m_entry, given)}, {"gives", m_entry->gives}, {"minutes", minutes}}.dump(1, ' ', false, Json::error_handler_t::replace));
    m_runs.insert_or_assign(name, Run{});
}

Outcome Runs::Begin(const Job& job) {
    try {
        // Read again and not kept from before, because the host may be another one since.
        Work work;
        for (const std::string& from : job.from) work.from.push_back(ReadPicture(job.project, from));
        if (const std::string why = WhyNot(work); !why.empty()) return No(why);
        CheckThere(*m_entry);
        const std::string name = std::format("{}-{}", job.id, job.made + 1);
        work.prompt = job.work->prompt;
        // Another one for each job, so that the same pictures asked for again give another model.
        Prepare(name, work, NumberFor(*m_entry, PartsOf(name)->number + job.made), m_entry->minutes);
        return {.answer = Answer::Working, .handle = name, .progress = "Waits for the card"};
    } catch (const std::exception& wrong) {
        return No(wrong.what());
    }
}

bool Runs::HasEnded(const std::string& name) const {
    std::error_code problem;
    return fs::exists(Folder(name) / kEnded, problem);
}

bool Runs::IsRunning(const std::string& name, const Run& run) const {
#ifdef _WIN32
    if (run.keeper ? WaitForSingleObject(run.keeper, 0) == WAIT_TIMEOUT : IsKept(Folder(name))) return true;
#else
    if (IsKept(Folder(name))) return true;
#endif
    std::error_code problem;
    const auto started = fs::last_write_time(Folder(name) / kStarted, problem);
    return !run.keeper && !problem && !HasEnded(name) && fs::file_time_type::clock::now() - started < kComesUp;
}

Outcome Runs::Start(const std::string& name, Run& run) {
    run.keeper = OpenApart(OwnProgram(), {"--run", PathText(Folder(name))}, OwnProgram().parent_path());
    if (!run.keeper) return No("What keeps it did not start");
    // Only now: a host that ends before this line starts another keeper, and of two only one gets the folder.
    WriteWhole(Folder(name) / kStarted, "");
    return {.answer = Answer::Working, .progress = "On the card"};
}

Outcome Runs::Look(const Job& job) {
    const auto found = m_runs.find(job.handle);
    if (found == m_runs.end()) return No("The folder of this run is gone");
    const auto& [name, run] = *found;
    std::error_code problem;
    if (found->second.copy) return TakeEnded(job, found->second);
    const auto started = fs::last_write_time(Folder(name) / kStarted, problem);
    const bool isStarted = !problem;
    if (IsRunning(name, run)) {
        const auto spent = isStarted ? std::chrono::duration_cast<std::chrono::minutes>(fs::file_time_type::clock::now() - started).count() : 0;
        const Json about = Json::parse(next::ReadFile(Folder(name) / kRun), nullptr, false);
        return {.answer = Answer::Working, .progress = std::format("On the card for {} of at most {} minutes", spent, about.is_object() ? about.value("minutes", 0.0) : 0.0)};
    }
    if (HasEnded(name)) return TakeEnded(job, found->second);
    if (isStarted) return No("It was cut off, such as by the end of Windows, and is not begun again by itself");
    const auto before = std::ranges::count_if(m_runs, [&](const auto& other) { return other.first != name && (IsRunning(other.first, other.second) || (Earlier()(other.first, name) && !other.second.isStopped && !HasEnded(other.first))); });
    if (before) return {.answer = Answer::Working, .progress = std::format("Waits for the card, {} before it", before)};
    return Start(name, found->second);
}

Outcome Runs::TakeEnded(const Job& job, Run& run) {
    const fs::path folder = Folder(job.handle);
    const Json ended = Json::parse(next::ReadFile(folder / kEnded), nullptr, false), about = Json::parse(next::ReadFile(folder / kRun), nullptr, false);
    if (!ended.is_object() || !about.is_object()) return No("How it ended cannot be read");
    if (ended.contains("problem")) return No(ended.value("problem", ""));
    if (ended.value("isByTime", false)) return No(std::format("It was ended after {} minutes, with all that it had started{}", about.value("minutes", 0.0), LastWords(ended)));
    if (const long long code = ended.value("code", 1LL)) return No(std::format("It ended with code {}{}", code, LastWords(ended)));
    if (!run.copy) run.copy = Bring(job, job.handle, folder, [folder, gives = about.value("gives", std::vector<std::string>())] { return MadeIn(folder / kOutFolder, gives); });
    Outcome outcome = OutcomeOf(*run.copy);
    if (outcome.answer == Answer::Done && outcome.results.empty()) {
        std::string ends;
        for (const std::string& end : about.value("gives", std::vector<std::string>())) ends += (ends.empty() ? "" : " or ") + end;
        outcome.answer = Answer::Refused, outcome.reason = std::format("It ended well, but there is no {} in the folder {{out}}{}", ends, LastWords(ended));
    }
    return outcome;
}

void Runs::Tidy(const std::vector<std::unique_ptr<Job>>& jobs) {
    std::erase_if(m_runs, [&](auto& each) {
        auto& [name, run] = each;
        if (const Parts parts = *PartsOf(name); parts.isLent && (!m_lent || m_lent->contains(parts.number))) return false;
        if (std::ranges::any_of(jobs, [&](const auto& job) { return job->state == Job::State::Working && job->service == kService && job->step == Job::Step::Look && job->handle == name; })) return false;
        run.isStopped = true;
        if (run.copy && !run.copy->isDone) return run.copy->isStopped = true, false;
        std::error_code problem;
        if (IsRunning(name, run)) {
            if (!fs::exists(Folder(name) / kStop, problem)) WriteWhole(Folder(name) / kStop, "");
            return false;
        }
        if (!DeleteOnDisk(Folder(name))) return false;
        if (run.keeper) {
#ifdef _WIN32
            CloseHandle(run.keeper);
#endif
        }
        return true;
    });
}

// ─── For somebody of the team ───────────────────────────────────────────────

std::optional<lend::Able> Runs::AbleNow() const {
    if (!m_entry) return {};
    lend::Able able;
    able.most = m_entry->minutes;
    for (size_t pictures = 0; pictures <= kMostPictures; ++pictures)
        if (own::WhyNot(*m_entry, pictures).empty()) able.takes.push_back(pictures);
    return able;
}

size_t Runs::Ahead() const {
    return static_cast<size_t>(std::ranges::count_if(m_runs, [&](const auto& each) { return IsRunning(each.first, each.second) || (!PartsOf(each.first)->isLent && !each.second.isStopped && !HasEnded(each.first)); }));
}

std::string Runs::MakeLent(long long number, const std::vector<fs::path>& pictures, const std::string& words, double most) {
    const std::string name = LentName(number);
    try {
        Work work{.prompt = words};
        for (const fs::path& file : pictures) {
            std::string bytes = next::ReadFile(file);
            const std::string format = FormatOf(bytes);
            if (!Makes(Kind::Image, format)) return "One of the pictures is not in PNG, JPEG or WebP";
            work.from.push_back({"image/" + format, std::move(bytes)});
        }
        if (std::string why = WhyNot(work); !why.empty()) return why;
        CheckThere(*m_entry);
        Prepare(name, work, NumberFor(*m_entry, number), std::min(m_entry->minutes, most));
        if (Start(name, m_runs.at(name)).answer == Answer::Working) return {};
    } catch (const std::exception&) {
        // What went wrong can name a path of this PC, and this goes to another one.
    }
    return "The script of that PC did not start";
}

lend::LentRun Runs::LookAtLent(long long number) const {
    using State = lend::LentRun::State;
    const std::string name = LentName(number);
    const auto found = m_runs.find(name);
    if (found == m_runs.end()) return {};
    const fs::path folder = Folder(name);
    std::error_code problem;
    const auto started = fs::last_write_time(folder / kStarted, problem);
    const bool isStarted = !problem;
    const auto until = [&](fs::file_time_type end) { return std::max(0.0, std::chrono::duration<double, std::ratio<60>>(end - started).count()); };
    if (IsRunning(name, found->second)) return {.state = State::Runs, .minutes = isStarted ? until(fs::file_time_type::clock::now()) : 0};
    const Json about = Json::parse(next::ReadFile(folder / kRun), nullptr, false);
    const double most = about.is_object() ? about.value("minutes", 0.0) : 0;
    const auto failed = [&](double minutes, const char* end, std::string why) { return lend::LentRun{.state = State::Failed, .minutes = minutes, .end = end, .why = std::move(why)}; };
    if (!HasEnded(name)) return isStarted ? failed(most, "cut-off", "It was cut off, such as by the end of Windows on that PC") : lend::LentRun{};
    const auto ended = fs::last_write_time(folder / kEnded, problem);
    const double minutes = isStarted && !problem ? std::min(most, until(ended)) : most;
    const Json how = Json::parse(next::ReadFile(folder / kEnded), nullptr, false);
    if (!how.is_object() || !about.is_object()) return failed(minutes, "failed", "How it ended cannot be read");
    if (how.contains("problem")) return failed(minutes, "failed", "The script of that PC did not start");
    if (how.value("isStopped", false)) return failed(minutes, "stopped", "It was ended on that PC");
    if (how.value("isByTime", false)) return failed(minutes, "by-time", std::format("It was ended after {} minutes, the most that one run can take", most));
    if (const long long code = how.value("code", 1LL)) return failed(minutes, "failed", std::format("It ended with code {}", code));
    lend::LentRun run{.state = State::Made, .minutes = minutes, .end = "made"};
    try {
        for (const fs::path& file : MadeIn(folder / kOutFolder, about.value("gives", std::vector<std::string>()))) {
            std::string end = PathText(file.extension());
            std::ranges::transform(end, end.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
            run.files.push_back({file, std::move(end), fs::file_size(file)});
        }
    } catch (const fs::filesystem_error&) {
        return failed(minutes, "failed", "Its files could not be read"); // the text of this one has the path
    } catch (const std::exception& wrong) {
        return failed(minutes, "failed", wrong.what());
    }
    return run.files.empty() ? failed(minutes, "failed", "It ended well, but it made no file of the kinds that it gives") : run;
}

} // namespace next::services::own
