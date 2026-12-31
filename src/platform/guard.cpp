#include "platform/guard.h"
#include "platform/agent_ceiling.h"
#include "platform/crash_report.h"
#include "platform/json_text.h"
#include "platform/programs.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <format>
#include <fstream>
#include <mutex>
#include <new>
#include <set>
#include <thread>
#include <utility>
#include <windows.h>

#include <psapi.h>

namespace next {
namespace {

constexpr double kGigabyte = 1 << 30;
constexpr double kLook = 1;                          // seconds between two looks
constexpr double kTryEvery = 60, kTryAgainAfter = 2; // seconds between two small programs, while all is well and when it is not
constexpr double kStrange = 0.5;                     // seconds too late, or one that a small program takes: worth another look soon
constexpr double kLongestTry = 20;                   // seconds
constexpr double kSlept = 1;                         // seconds that the computer slept, after which a late look says nothing
constexpr double kToldFor = 600;                     // seconds in which the agents of a conversation are told, and not only itself
constexpr DWORD kLongestEnd = 1000;                  // milliseconds
constexpr const char* kOwnServer = "nexteditor_mcp.py";

/// Seconds since Windows started, without those in which the computer slept.
double Now() {
    ULONGLONG ticks = 0;
    QueryUnbiasedInterruptTime(&ticks);
    return static_cast<double>(ticks) / 1e7;
}
double Asleep() { return static_cast<double>(GetTickCount64()) / 1e3 - Now(); }

/// An open process, whose id no other one can get.
class Opened {
public:
    Opened(unsigned long id, DWORD rights) : m_process(OpenProcess(rights | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, id)), m_problem(m_process ? 0 : GetLastError()) {}
    ~Opened() {
        if (m_process) CloseHandle(m_process);
    }
    Opened(const Opened&) = delete;
    Opened& operator=(const Opened&) = delete;

    HANDLE Get() const { return m_process; }
    DWORD Problem() const { return m_problem; }
    /// There is no such program, or it ended and somebody still asks about it.
    bool IsGone() const { return m_process ? WaitForSingleObject(m_process, 0) == WAIT_OBJECT_0 : m_problem == ERROR_INVALID_PARAMETER; }
    bool IsIn(HANDLE job) const {
        BOOL is = FALSE;
        return IsProcessInJob(m_process, job, &is) && is;
    }
    unsigned long long Born() const {
        FILETIME born{}, ended{}, kernel{}, user{};
        GetProcessTimes(m_process, &born, &ended, &kernel, &user);
        return static_cast<unsigned long long>(born.dwHighDateTime) << 32 | born.dwLowDateTime;
    }
    std::string Name() const {
        std::wstring path(32768, L'\0');
        auto size = static_cast<DWORD>(path.size());
        if (!QueryFullProcessImageNameW(m_process, 0, path.data(), &size)) return "";
        path.resize(size);
        return Utf8(std::wstring_view(path).substr(path.rfind(L'\\') + 1));
    }

private:
    HANDLE m_process;
    DWORD m_problem;
};

std::vector<GuardProgram> ProgramsNow(void* agents) {
    const std::set<unsigned long> held = ProgramsIn(agents);
    std::vector<GuardProgram> programs;
    for (Program& each : ReadPrograms()) programs.push_back({each.id, each.parent, each.born, std::move(each.name), static_cast<double>(each.memory), each.worked, held.contains(each.id)});
    return programs;
}

class ComputerSenses : public GuardSenses {
public:
    GuardLook Look(void* agents, double late, bool withPrograms) override {
        GuardLook look{.now = Now(), .running = ProgramCountIn(agents)};
        PERFORMANCE_INFORMATION memory{};
        if (GetPerformanceInfo(&memory, sizeof memory)) {
            const auto page = static_cast<double>(memory.PageSize);
            look.memory = page * static_cast<double>(memory.PhysicalTotal), look.free = page * static_cast<double>(memory.PhysicalAvailable);
            look.promise = page * (static_cast<double>(memory.CommitLimit) - static_cast<double>(memory.CommitTotal));
        }
        const double asleep = Asleep();
        if (asleep - std::exchange(m_asleep, asleep) < kSlept) look.late = late;
        if (!look.running) return look;
        look.start = m_try->Seconds();
        // More often after anything strange, to know soon whether it is over.
        if (look.late > kStrange || look.start > kStrange) m_hurriesUntil = look.now + kTryEvery;
        m_try->Start(look.now < m_hurriesUntil ? kTryAgainAfter : kTryEvery);
        if (withPrograms) look.programs = ProgramsNow(agents);
        return look;
    }
    void Forget() override { m_try = std::make_shared<Try>(); }

private:
    /// A small program that a thread starts, so that the guard goes on looking while Windows does not answer.
    struct Try : std::enable_shared_from_this<Try> {
        std::mutex mutex;
        double last = 0, began = -1, ended = -1;

        double Seconds() {
            const std::scoped_lock lock(mutex);
            return std::max(last, began >= 0 ? Now() - began : 0);
        }
        void Start(double every) {
            const std::scoped_lock lock(mutex);
            if (began >= 0 || (ended >= 0 && Now() - ended < every)) return;
            began = Now();
            std::thread([self = shared_from_this()] {
                wchar_t folder[MAX_PATH] = {};
                GetSystemDirectoryW(folder, MAX_PATH);
                // Below 0 when this computer does not let it start, which says nothing about how fast it is.
                const double seconds = SecondsToRun(std::filesystem::path(folder) / "cmd.exe", {"/d", "/c", "exit"}, kLongestTry);
                const std::scoped_lock again(self->mutex);
                self->last = std::max(0.0, seconds), self->began = -1, self->ended = Now();
            }).detach();
        }
    };

    std::shared_ptr<Try> m_try = std::make_shared<Try>();
    double m_asleep = Asleep(), m_hurriesUntil = 0;
};

class FileSenses : public GuardSenses {
public:
    explicit FileSenses(std::filesystem::path file) : m_file(std::move(file)) { Read(); }

    GuardLook Look(void* agents, double, bool withPrograms) override {
        Read();
        GuardLook look{.now = Now() * Pace(), .memory = Number("memory", 64) * kGigabyte, .free = Number("free", 32) * kGigabyte, .promise = Number("promise", 32) * kGigabyte, .late = Number("late", 0), .start = Number("start", 0), .running = ProgramCountIn(agents)};
        if (!withPrograms) return look;
        look.programs = ProgramsNow(agents);
        // The real ones, with the numbers that the check gives to some of them.
        for (GuardProgram& each : look.programs) each.memory = each.worked = 0;
        if (!m_said.contains("programs")) return look;
        for (const Json& said : m_said["programs"]) {
            const auto found = std::ranges::find(look.programs, said.value("id", 0UL), &GuardProgram::id);
            if (found == look.programs.end()) continue;
            found->memory = said.value("memory", 0.0) * kGigabyte, found->worked = said.value("worked", 0.0);
            // What the rules are told wrongly, so that a check sees who still says no.
            found->isOfAgents = said.value("ofAgents", found->isOfAgents), found->parent = said.value("parent", found->parent);
        }
        return look;
    }
    double Pace() const override { return Number("pace", 1); }

private:
    double Number(const char* name, double standard) const { return m_said.value(name, standard); }
    void Read() {
        std::ifstream file(m_file);
        if (Json said = Json::parse(file, nullptr, false); said.is_object()) m_said = std::move(said); // the check may be writing it now
    }

    std::filesystem::path m_file;
    Json m_said = Json::object();
};

/// What all the windows see. Windows fills it with zeros for the first one.
struct Board {
    struct Entry {
        /// Who started the Claude Code of the program, a window or a keeper, and that Claude Code. 0 when nobody knows them any more.
        DWORD parent, agent;
        double at;
        bool stays;
        /// The conversation itself knows it. This is here and not in its window, because the next one after a restart must not say it again.
        bool isTold;
        std::array<char, 700> text, word;
    };
    std::atomic<DWORD> isSlow, count, closed;
    std::array<Entry, 32> entries;
};
static_assert(std::atomic<DWORD>::is_always_lock_free);

template <std::size_t kSize>
void Put(std::array<char, kSize>& place, std::string_view text) {
    std::size_t size = std::min(text.size(), kSize - 1);
    while (size && size < text.size() && (static_cast<unsigned char>(text[size]) & 0xC0) == 0x80) --size; // not in the middle of a letter
    *std::ranges::copy(text.substr(0, size), place.data()).out = '\0';
}

std::string Sentence(std::string text) {
    if (!text.empty()) text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
    return text + ".";
}

} // namespace

std::unique_ptr<GuardSenses> SensesOfComputer() { return std::make_unique<ComputerSenses>(); }
std::unique_ptr<GuardSenses> SensesFromFile(const std::filesystem::path& file) { return std::make_unique<FileSenses>(file); }

std::string EndProgramOf(void* agents, const GuardProgram& program) {
    const Opened opened(program.id, PROCESS_TERMINATE);
    if (opened.IsGone()) return "it is gone";
    if (!opened.Get()) return std::format("Windows does not let the editor end it (error {})", opened.Problem());
    if (opened.Born() != program.born) return "another program has its number now";
    if (!agents || !opened.IsIn(agents)) return "it is not of the agents";
    const std::string name = opened.Name();
    if (name.empty() || program.id == GetCurrentProcessId() || IsNeverEnded(name)) return "it is Claude Code or the editor";
    if (CommandOf(opened.Get()).contains(kOwnServer)) return "it is the server of the editor";
    // Who has a parent outside of the job was put into it by an editor. One that cannot be read may be that too.
    const unsigned long by = ParentOf(opened.Get());
    const Opened parent(by, 0);
    if (!by || (!parent.IsGone() && !parent.Get())) return "Windows does not say who started it";
    if (!parent.IsGone() && parent.Born() <= program.born && !parent.IsIn(agents)) return "it is the Claude Code of a conversation";
    if (!TerminateProcess(opened.Get(), kEndedByGuard)) return std::format("Windows did not end it (error {})", GetLastError());
    WaitForSingleObject(opened.Get(), kLongestEnd); // its memory comes back when it is gone
    return "";
}

struct Guard::State {
    std::unique_ptr<GuardSenses> senses;
    std::function<void(std::string_view)> write;
    HANDLE turn = nullptr, memory = nullptr;
    Board* board = nullptr;

    std::mutex mutex;
    std::condition_variable wakes;
    GuardLimits limits;
    bool ends = false;
    std::thread thread;

    // Of the thread.
    GuardRules rules;
    bool leads = false;

    // Of the window.
    DWORD seen = 0;
    std::set<std::pair<DWORD, std::string>> told;

    ~State() {
        if (board) UnmapViewOfFile(board);
        for (const HANDLE each : {turn, memory})
            if (each) CloseHandle(each);
    }
    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;

    void Run();
    void Look(const GuardLimits& now, double late);
    void Do(const GuardStep& step, const GuardLook& look);
    void Slow(bool isSlow, const std::string& why);
    void End(const GuardStep& step, const GuardLook& look);
    void Post(bool stays, const std::string& text, const GuardProgram& agent = {}, const std::string& word = {});
    /// Notices from this one on that are still there.
    DWORD First(DWORD from) const {
        const DWORD count = board->count, most = static_cast<DWORD>(board->entries.size());
        return std::max<DWORD>(from, count > most ? count - most : 0);
    }
    Board::Entry& At(DWORD number) const { return board->entries[number % board->entries.size()]; }
};

void Guard::State::Run() {
    for (;;) {
        const double before = Now(), rest = kLook / std::max(1.0, senses->Pace());
        GuardLimits now;
        {
            std::unique_lock lock(mutex);
            if (wakes.wait_for(lock, std::chrono::duration<double>(rest), [this] { return ends; })) break;
            now = limits;
        }
        const double late = Now() - before - rest;
        if (!leads && now.isOn) {
            const DWORD answer = WaitForSingleObject(turn, 0);
            leads = answer == WAIT_OBJECT_0 || answer == WAIT_ABANDONED;
            if (leads) rules = GuardRules(board->isSlow != 0);
        }
        try {
            if (leads) Look(now, late);
        } catch (const std::bad_alloc&) {
            WriteLog("warning", "Guard", "There was no memory to look at the computer, and it tries again");
        }
        GetAgentCeiling().Slow(board->isSlow != 0, false);
        if (leads && !now.isOn) ReleaseMutex(turn), leads = false;
    }
    if (leads) ReleaseMutex(turn); // and another window goes on, with what is slow now
}

void Guard::State::Look(const GuardLimits& now, double late) {
    const GuardLook look = senses->Look(GetAgentCeiling().All(), late, rules.NeedsPrograms());
    Do(rules.Look(look, now), look);
}

void Guard::State::Do(const GuardStep& step, const GuardLook& look) {
    using enum GuardStep::Kind;
    if (step.kind == SlowDown) Slow(true, step.reason);
    if (step.kind == GiveBack) Slow(false, "");
    if (step.kind == End) this->End(step, look);
    if (step.kind != Leave) return;
    const std::string text = step.program.id ? std::format("The agents are not the cause: {} (process {}) runs outside of them, and {}. {} Nothing was ended, and the agents work slower.", step.program.name, step.program.id, step.deed, Sentence(step.reason))
                                             : std::format("{} No program of the agents stands out, so nothing was ended. They work slower.", Sentence(step.reason));
    write(text);
    Post(true, text);
}

void Guard::State::Slow(bool isSlow, const std::string& why) {
    board->isSlow = isSlow;
    GetAgentCeiling().Slow(isSlow, true);
    senses->Forget();
    const std::string text = isSlow ? "The programs of the agents work slower now: " + why : "The programs of the agents have their speed back";
    write(text);
    Post(false, text);
}

void Guard::State::End(const GuardStep& step, const GuardLook& look) {
    const std::string name = std::format("{} (process {})", step.program.name, step.program.id);
    if (const std::string problem = EndProgramOf(GetAgentCeiling().All(), step.program); !problem.empty()) {
        rules.Refuse(step.program);
        const std::string text = std::format("{} was not ended: {}", name, problem);
        write(text);
        return WriteLog("info", "Guard", text);
    }
    senses->Forget();
    write(std::format("{} was ended: {}, and {}", name, step.deed, step.reason));
    Post(true, std::format("{} was ended, which an agent had started: {}. {}", name, step.deed, Sentence(step.reason)), AgentOf(look.programs, step.program),
         std::format("NextEditor ended {}, which a command of this conversation or of one of its agents had started, to keep the computer of the person working: {}. {} When a command of yours failed with it, this is the reason, and not a "
                     "mistake in the code. Do not start it again as it was. Give it less to do at the same time, such as fewer jobs or a part of the tests, or ask the person.",
                     name, step.deed, Sentence(step.reason)));
}

void Guard::State::Post(bool stays, const std::string& text, const GuardProgram& agent, const std::string& word) {
    const DWORD number = board->count;
    Board::Entry& entry = board->entries[number % board->entries.size()];
    entry.parent = agent.parent, entry.agent = agent.id, entry.at = Now(), entry.stays = stays, entry.isTold = false;
    Put(entry.text, text), Put(entry.word, word);
    board->count = number + 1; // the others read it only now
}

Guard::Guard() = default;
Guard::~Guard() { Close(); }

void Guard::Open(const std::string& name, const GuardLimits& limits, std::unique_ptr<GuardSenses> senses, std::function<void(std::string_view)> write) {
    auto state = std::make_unique<State>();
    // The number changes with the form of the board, so that windows of two builds never read what they do not know.
    const std::wstring shared = L"Local\\NextEditor-guard2-" + std::wstring(name.begin(), name.end());
    state->memory = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(Board), shared.c_str());
    state->board = state->memory ? static_cast<Board*>(MapViewOfFile(state->memory, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Board))) : nullptr;
    state->turn = CreateMutexW(nullptr, FALSE, (shared + L"-turn").c_str());
    if (!state->board || !state->turn) return WriteLog("error", "Guard", std::format("Nothing watches the programs of the agents (error {})", GetLastError()));
    state->senses = std::move(senses), state->write = std::move(write), state->limits = limits;
    state->seen = state->board->count;
    m_state = std::move(state);
    m_state->thread = std::thread([state = m_state.get()] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); // it matters most when the computer is full
        state->Run();
    });
}

void Guard::Update(const GuardLimits& limits) {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    m_state->limits = limits;
}

void Guard::Close() {
    if (!m_state) return;
    {
        const std::scoped_lock lock(m_state->mutex);
        m_state->ends = true;
    }
    m_state->wakes.notify_all();
    m_state->thread.join();
    m_state.reset();
}

std::vector<GuardNotice> Guard::TakeNew() {
    std::vector<GuardNotice> notices;
    if (!m_state) return notices;
    DWORD& seen = m_state->seen;
    for (seen = m_state->First(seen); seen < m_state->board->count; ++seen) notices.push_back({m_state->At(seen).text.data(), m_state->At(seen).stays});
    return notices;
}

std::vector<GuardNotice> Guard::Unread() const {
    std::vector<GuardNotice> notices;
    if (!m_state) return notices;
    for (DWORD each = m_state->First(m_state->board->closed); each < m_state->board->count; ++each)
        if (m_state->At(each).stays) notices.push_back({m_state->At(each).text.data(), true});
    return notices;
}

void Guard::CloseNotices() {
    if (m_state) m_state->board->closed = m_state->board->count.load();
}

std::string Guard::TakeWord(unsigned long agent, const std::string& who) {
    std::string words;
    if (!m_state || !agent) return words;
    // The one that started it stays the same when a window takes it from its keeper, and another program with its number has another one.
    const Opened program(agent, 0);
    const unsigned long parent = program.Get() ? ParentOf(program.Get()) : 0;
    if (!parent) return words;
    for (DWORD each = m_state->First(0); each < m_state->board->count; ++each) {
        Board::Entry& entry = m_state->At(each);
        if (entry.agent != agent || entry.parent != parent || (!who.empty() && Now() - entry.at > kToldFor)) continue;
        if (who.empty() ? !std::exchange(entry.isTold, true) : m_state->told.emplace(each, who).second) words += (words.empty() ? "" : "\n") + std::string(entry.word.data());
    }
    return words;
}

Guard& GetGuard() {
    static Guard guard;
    return guard;
}

} // namespace next
