#include "platform/recorder.h"
#include "platform/crash_report.h"
#include "platform/process.h"
#include "platform/programs.h"
#include "platform/secrets.h"
#include "platform/windows_log.h"
#include <algorithm>
#include <cstdlib>
#include <format>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <utility>
#include <windows.h>

namespace next {
namespace {

constexpr std::size_t kSize = 2 << 20, kLongestLine = 1000, kLongestCommand = 300;
constexpr int kShownBusy = 4, kShownLarge = 2;
constexpr double kLate = 2, kSlowDisk = 1, kLongestProbe = 20; // seconds
constexpr double kNearly = 0.9;                                // of the time between two tries, because the lines do not come at the same moment
constexpr DWORD kLongestClose = 2000;                          // milliseconds
constexpr ULONG_PTR kOfJob = 1, kOfWindow = 2;
constexpr const wchar_t *kAgent = L"claude.exe", *kConsole = L"conhost.exe"; // Windows starts the second one beside each program of a console

/// Seconds since Windows started, without those in which the computer slept.
double Now() {
    ULONGLONG ticks = 0;
    QueryUnbiasedInterruptTime(&ticks);
    return static_cast<double>(ticks) / 1e7;
}

double SecondsOf(const FILETIME& time) { return static_cast<double>((static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime) / 1e7; }
double Asleep() { return static_cast<double>(GetTickCount64()) / 1e3 - Now(); }

/// What the agent asked for. Claude Code puts it in the middle of a long line that prepares its shell.
std::string WordsOf(const std::string& line) {
    constexpr std::string_view kStart = " eval '", kQuote = R"('\"'\"')";
    const std::size_t start = line.find(kStart);
    if (start == std::string::npos) return line.contains("$__claude_line") ? "(a long command, which its line does not have)" : line;
    std::string words = line.substr(start + kStart.size());
    for (std::size_t at = 0; (at = words.find(kQuote, at)) != std::string::npos; ++at) words.replace(at, kQuote.size(), "'");
    if (const std::size_t end = words.find("' && {"); end != std::string::npos) words.resize(end);
    for (const std::string_view more : {" < /dev/null", "'"})
        if (words.ends_with(more)) words.resize(words.size() - more.size());
    return words;
}

std::string Cut(std::string text, std::size_t size) {
    if (text.size() <= size) return text;
    while (size && (static_cast<unsigned char>(text[size]) & 0xC0) == 0x80) --size; // not in the middle of a letter
    return text.substr(0, size) + "...";
}

/// The file whose newest lines take the place of the oldest.
class Ring {
public:
    ~Ring() { End(false); }

    bool Open(const std::filesystem::path& file) {
        m_path = file;
        // Without the right to delete it: a program that reads files in the usual way could not open it then.
        m_file = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_FLAG_WRITE_THROUGH, nullptr);
        const std::string empty(kSize, '\n'); // all of its place on the disk is taken now, and not when the disk may be full
        return m_file != INVALID_HANDLE_VALUE && Put(empty);
    }

    void Add(std::string_view kind, std::string_view text) {
        // The secrets go before the end of the text, because a half of one is not known as one.
        const std::string line = std::format("{}  {:<6}  {}\n", TimeText(), kind, Cut(HideSecrets(OneLine(std::string(text))), kLongestLine));
        if (m_at + line.size() > kSize) m_at = 0;
        const double before = Now();
        if (Put(line)) m_at += line.size(), ++lines;
        slowest = std::max(slowest, last = Now() - before);
    }

    void End(bool isDeleted) {
        if (m_file == INVALID_HANDLE_VALUE) return;
        if (isDeleted) Add(kCloseLine, kClosedWell); // for the case that somebody reads it now, and Windows cannot delete it
        CloseHandle(std::exchange(m_file, INVALID_HANDLE_VALUE));
        if (isDeleted) DeleteFileW(m_path.c_str());
    }

    int lines = 0;
    /// Seconds until a line was on the disk.
    double last = 0, slowest = 0;

private:
    bool Put(const std::string& text) const {
        OVERLAPPED place{};
        place.Offset = static_cast<DWORD>(m_at);
        DWORD written = 0;
        return WriteFile(m_file, text.data(), static_cast<DWORD>(text.size()), &written, &place) && written == text.size();
    }

    std::filesystem::path m_path;
    HANDLE m_file = INVALID_HANDLE_VALUE;
    std::size_t m_at = 0;
};

/// The programs that the agents of this window start by themselves: their commands, and Claude Code itself.
class Commands {
public:
    explicit Commands(Ring& ring) : m_ring(ring) {}
    ~Commands() {
        for (const auto& [id, each] : m_open) CloseHandle(each.process);
    }

    void Start(DWORD id) {
        const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, id);
        if (!process) return; // it ended already
        const DWORD parent = ParentOf(process);
        const auto by = m_open.find(parent);
        const bool isAgent = parent == GetCurrentProcessId() || IsNamed(process, kAgent);
        if (IsNamed(process, kConsole)) return void(CloseHandle(process));
        if (!isAgent && (by == m_open.end() || !by->second.isAgent)) return void(CloseHandle(process)); // a program of a command
        Forget(id);
        m_open[id] = {process, Now(), isAgent};
        // What was asked of an agent is on its line, and is never written down.
        m_ring.Add("starts", isAgent ? std::format("{} {}", id, kAgentLine) : std::format("{} of {}: {}", id, parent, Cut(HideSecrets(WordsOf(CommandOf(process))), kLongestCommand)));
    }

    void End(DWORD id) {
        const auto found = m_open.find(id);
        if (found == m_open.end()) return;
        DWORD code = 0;
        GetExitCodeProcess(found->second.process, &code);
        m_ring.Add("ends", std::format("{} code {} after {:.1f} s", id, static_cast<int>(code), Now() - found->second.since));
        Forget(id);
    }

    /// Windows does not promise to tell of every end.
    void Look() {
        std::vector<DWORD> ended;
        for (const auto& [id, each] : m_open)
            if (WaitForSingleObject(each.process, 0) == WAIT_OBJECT_0) ended.push_back(id);
        for (const DWORD id : ended) End(id);
    }

    std::size_t Count() const {
        return static_cast<std::size_t>(std::ranges::count_if(m_open, [](const auto& each) { return !each.second.isAgent; }));
    }

private:
    struct Open {
        HANDLE process = nullptr;
        double since = 0;
        bool isAgent = false;
    };

    static bool IsNamed(HANDLE process, const wchar_t* name) {
        wchar_t path[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        return QueryFullProcessImageNameW(process, 0, path, &size) && _wcsicmp(std::filesystem::path(path).filename().c_str(), name) == 0;
    }
    void Forget(DWORD id) {
        const auto found = m_open.find(id);
        if (found == m_open.end()) return;
        CloseHandle(found->second.process);
        m_open.erase(found);
    }

    Ring& m_ring;
    std::map<DWORD, Open> m_open;
};

/// The line about the computer.
class Computer {
public:
    /// Programs of the agents that ran when it was described last.
    int running = 0;

    std::string Describe(HANDLE agents, HANDLE own) {
        FILETIME idle, kernel, user;
        GetSystemTimes(&idle, &kernel, &user);
        const double all = SecondsOf(kernel) + SecondsOf(user), rested = SecondsOf(idle); // the time of the kernel has the idle one in it
        const double passed = all - std::exchange(m_all, all), restedNow = rested - std::exchange(m_rested, rested);
        const auto percent = [&](double worked) { return passed > 0 ? worked / passed * 100 : 0; };

        std::set<unsigned long> held = ProgramsIn(agents);
        if (held.empty()) held = ProgramsIn(own); // Windows refused the job of all the windows
        std::vector<Program> programs = ReadPrograms();
        std::map<unsigned long, double> before = std::exchange(m_worked, {});
        double ofAgents = 0, memoryOfAgents = 0;
        running = 0;
        for (Program& each : programs) {
            const double worked = m_worked[each.id] = each.worked;
            const auto known = before.find(each.id);
            each.worked = known != before.end() && known->second <= worked ? worked - known->second : 0; // since the line before
            if (held.contains(each.id)) ofAgents += each.worked, memoryOfAgents += static_cast<double>(each.memory), ++running;
        }
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof memory;
        GlobalMemoryStatusEx(&memory);
        const double promised = 100 - static_cast<double>(memory.ullAvailPageFile) / static_cast<double>(memory.ullTotalPageFile) * 100;
        std::string text = std::format("cpu {:.0f}%, memory {}% of {:.0f} GB, promised {:.0f}%, {} programs", percent(passed - restedNow), memory.dwMemoryLoad, static_cast<double>(memory.ullTotalPhys) / kGigabyte, promised, programs.size());
        if (running) text += std::format("; agents cpu {:.0f}%, {:.1f} GB, {} programs", percent(ofAgents), memoryOfAgents / kGigabyte, running);
        text += "; most:";
        const auto show = [&](const Program& each) { text += std::format(" {} {} {:.0f}% {:.1f} GB{}{}{},", each.name, each.id, percent(each.worked), static_cast<double>(each.memory) / kGigabyte, each.state.empty() ? "" : " (", each.state, each.state.empty() ? "" : ")"); };
        const auto busy = std::ranges::next(programs.begin(), kShownBusy, programs.end());
        std::ranges::partial_sort(programs, busy, std::greater{}, &Program::worked);
        std::for_each(programs.begin(), busy, show);
        const auto large = std::ranges::next(busy, kShownLarge, programs.end());
        std::ranges::partial_sort(busy, large, programs.end(), std::greater{}, &Program::memory);
        std::for_each(busy, large, show);
        text.pop_back();
        return text;
    }

private:
    static constexpr double kGigabyte = 1 << 30;
    double m_all = 0, m_rested = 0;
    std::map<unsigned long, double> m_worked;
};

/// The Bash that comes with Git, empty when there is none.
std::filesystem::path FindBash() {
    std::error_code problem;
    const std::filesystem::path git = FindGit();
    for (std::filesystem::path folder = git.parent_path(); folder.has_relative_path(); folder = folder.parent_path())
        if (const std::filesystem::path bash = folder / "bin/bash.exe"; std::filesystem::exists(bash, problem)) return bash;
    return {};
}

/// One window tries for all of them. The time of the last try is that of a file, which only one can have open.
bool TakeTry(const std::filesystem::path& folder, double seconds) {
    const HANDLE file = CreateFileW((folder / "last_try").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const bool isThere = GetLastError() == ERROR_ALREADY_EXISTS;
    FILETIME last{}, now{};
    GetFileTime(file, nullptr, nullptr, &last), GetSystemTimeAsFileTime(&now);
    const double passed = SecondsOf(now) - SecondsOf(last);
    const bool isMine = !isThere || passed < 0 || passed >= seconds * kNearly;
    if (isMine) SetFileTime(file, nullptr, nullptr, &now);
    CloseHandle(file);
    return isMine;
}

/// How long a small program takes to start and end. It is ended after the longest time, which is what a computer that hangs does to
/// it. It runs outside of the fence of the agents, so a slow answer is not made by their limits.
std::string TryProgram(const char* name, const std::filesystem::path& program, const std::vector<std::string>& arguments) {
    if (program.empty()) return std::format("{} is not here", name);
    const double seconds = SecondsToRun(program, arguments, kLongestProbe);
    if (seconds < 0) return std::format("{} did not start", name);
    return seconds >= kLongestProbe ? std::format("{} DID NOT ANSWER in {:g} s", name, kLongestProbe) : std::format("{} answers in {:.2f} s", name, seconds);
}

} // namespace

struct Recorder::State {
    std::filesystem::path file;
    Pace pace;
    HANDLE agents = nullptr, own = nullptr;
    /// Where the job tells of its programs, and the window of its lines.
    HANDLE port = nullptr;
    HANDLE done = nullptr;

    std::mutex mutex;
    std::vector<std::pair<std::string, std::string>> lines;
    std::optional<bool> keepsFile; // set when it has to end
    bool isTrying = false;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    ~State() { CloseHandle(port), CloseHandle(done); }

    void Run(const std::function<void()>& tries);
    void Add(std::string_view kind, std::string_view text);
};

void Recorder::State::Add(std::string_view kind, std::string_view text) {
    {
        const std::scoped_lock lock(mutex);
        lines.emplace_back(kind, text);
    }
    PostQueuedCompletionStatus(port, 0, kOfWindow, nullptr);
}

/// Tries the programs on a thread of its own, one try at a time.
void Recorder::Try(const std::shared_ptr<State>& state) {
    {
        const std::scoped_lock lock(state->mutex);
        if (std::exchange(state->isTrying, true)) return;
    }
    std::thread([state] {
        if (TakeTry(state->file.parent_path(), state->pace.probe)) {
            wchar_t folder[MAX_PATH] = {};
            GetSystemDirectoryW(folder, MAX_PATH);
            state->Add("probe", TryProgram("Windows", std::filesystem::path(folder) / "cmd.exe", {"/d", "/c", "exit"}));
            // A program inside of Bash makes it copy itself.
            state->Add("probe", TryProgram("Git Bash", FindBash(), {"--norc", "--noprofile", "-c", "/usr/bin/true; exit 0"}));
        }
        const std::scoped_lock lock(state->mutex);
        state->isTrying = false;
    }).detach();
}

void Recorder::Run(const std::shared_ptr<State>& state) { state->Run([&state] { Try(state); }); }

void Recorder::State::Run(const std::function<void()>& tries) {
    Ring ring;
    if (!ring.Open(file)) return WriteLog("warning", "Recorder", std::format("The file for the case of a crash could not be made (error {})", GetLastError()));
    Commands commands(ring);
    Computer computer;
    computer.Describe(agents, own); // the first one has nothing to compare with
    double next = Now(), asleep = Asleep(), nextTry = 0; // 0 while no agent works
    for (;;) {
        std::vector<std::pair<std::string, std::string>> given;
        std::optional<bool> ends;
        {
            const std::scoped_lock lock(mutex);
            given.swap(lines), ends = keepsFile;
        }
        for (const auto& [kind, text] : given) ring.Add(kind, text);
        if (ends) {
            FILETIME born, ended, kernel, user;
            GetThreadTimes(GetCurrentThread(), &born, &ended, &kernel, &user);
            WriteLog("info", "Recorder", std::format("{} lines, {:.0f} ms of processor, the slowest one took {:.0f} ms to the disk", ring.lines, (SecondsOf(kernel) + SecondsOf(user)) * 1000, ring.slowest * 1000));
            return ring.End(!*ends);
        }
        if (const double now = Now(); now >= next) {
            if (const double slept = Asleep() - asleep; slept > kLate) ring.Add("sleep", std::format("the computer slept {:.0f} s", slept)), asleep += slept;
            if (now - next > kLate) ring.Add("late", std::format("this line comes {:.1f} s too late", now - next));
            if (ring.last > kSlowDisk) ring.Add("disk", std::format("the line before took {:.1f} s to the disk", ring.last));
            commands.Look();
            ring.Add("pc", computer.Describe(agents, own) + (commands.Count() ? std::format("; {} commands of this window", commands.Count()) : ""));
            next = now + pace.line;
            if (!computer.running) nextTry = 0;
            else if (!nextTry) nextTry = now + pace.probe;
            else if (now >= nextTry) tries(), nextTry = now + pace.probe;
        }
        DWORD message = 0;
        ULONG_PTR from = 0;
        OVERLAPPED* id = nullptr;
        const bool isTold = GetQueuedCompletionStatus(port, &message, &from, &id, static_cast<DWORD>(std::max(0.0, next - Now()) * 1000) + 1);
        if (!isTold || from != kOfJob) continue;
        const auto process = static_cast<DWORD>(reinterpret_cast<ULONG_PTR>(id));
        if (message == JOB_OBJECT_MSG_NEW_PROCESS) commands.Start(process);
        if (message == JOB_OBJECT_MSG_EXIT_PROCESS || message == JOB_OBJECT_MSG_ABNORMAL_EXIT_PROCESS) commands.End(process);
    }
}

Recorder::Recorder() = default;
Recorder::~Recorder() { Close(false); }

void Recorder::Open(const std::filesystem::path& reports, const std::string& window, const Pace& pace, void* agents, void* own) {
    m_state = std::make_shared<State>();
    std::string time = TimeText().substr(0, 19);
    std::ranges::replace(time, ' ', '_'), std::ranges::replace(time, ':', '-');
    m_state->file = RecorderFolder(reports) / std::format("window_{}_{}.txt", time, GetCurrentProcessId());
    std::error_code problem;
    std::filesystem::create_directories(m_state->file.parent_path(), problem);
    m_state->pace = pace, m_state->agents = agents, m_state->own = own;
    m_state->port = CreateIoCompletionPort(INVALID_HANDLE_VALUE, nullptr, 0, 1);
    m_state->done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    JOBOBJECT_ASSOCIATE_COMPLETION_PORT place{reinterpret_cast<void*>(kOfJob), m_state->port};
    if (own && !SetInformationJobObject(own, JobObjectAssociateCompletionPortInformation, &place, sizeof place)) WriteLog("warning", "Recorder", std::format("Windows does not tell of the commands of the agents (error {})", GetLastError()));
    Write("opens", window);
    std::thread([state = m_state] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); // it matters most when the computer is full
        Run(state);
        SetEvent(state->done);
    }).detach();
}

void Recorder::Write(std::string_view kind, std::string_view text) {
    if (m_state) m_state->Add(kind, text);
}

void Recorder::Close(bool keepsFile) {
    if (!m_state) return;
    {
        const std::scoped_lock lock(m_state->mutex);
        if (keepsFile) m_state->lines.emplace_back(kCloseLine, "Windows ends");
        m_state->keepsFile = keepsFile;
    }
    PostQueuedCompletionStatus(m_state->port, 0, kOfWindow, nullptr);
    WaitForSingleObject(m_state->done, kLongestClose); // no longer, because the disk may be what stands still
    m_state.reset();
}

std::filesystem::path RecorderFolder(const std::filesystem::path& reports) { return reports / "recorder"; }

std::vector<std::string> ReadRecorder(const std::filesystem::path& file) {
    // A new line can leave the end of the old one that was there, and only a whole one begins with a time.
    const auto hasTime = [](std::string_view line) {
        constexpr std::string_view kShape = "0000-00-00 00:00:00.000";
        return line.size() > kKindAt && std::ranges::equal(kShape, line.substr(0, kTimeSize), [](char shape, char letter) { return shape == '0' ? letter >= '0' && letter <= '9' : letter == shape; });
    };
    // The window may still write it.
    const HANDLE opened = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (opened == INVALID_HANDLE_VALUE) return {};
    std::string text(kSize, '\0');
    DWORD read = 0;
    ReadFile(opened, text.data(), static_cast<DWORD>(text.size()), &read, nullptr);
    CloseHandle(opened);
    text.resize(read);
    std::vector<std::string> lines;
    for (std::size_t at = 0, end = 0; at < text.size(); at = end + 1) {
        end = std::min(text.find('\n', at), text.size());
        if (const std::string_view line = std::string_view(text).substr(at, end - at); hasTime(line)) lines.emplace_back(line);
    }
    std::ranges::stable_sort(lines, {}, [](const std::string& line) { return std::string_view(line).substr(0, kTimeSize); });
    return lines;
}

std::map<unsigned long, std::string> CommandsOpen(const std::vector<std::string>& lines) {
    std::map<unsigned long, std::string> open;
    for (const std::string& line : lines) {
        const std::string_view rest = std::string_view(line).substr(kKindAt);
        constexpr std::string_view kStarts = "starts  ", kEnds = "ends    ";
        if (rest.starts_with(kStarts)) open[std::strtoul(line.c_str() + kKindAt + kStarts.size(), nullptr, 10)] = line;
        if (rest.starts_with(kEnds)) open.erase(std::strtoul(line.c_str() + kKindAt + kEnds.size(), nullptr, 10));
    }
    return open;
}

} // namespace next
