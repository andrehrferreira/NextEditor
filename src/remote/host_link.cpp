#include "remote/host_link.h"
#include "app/app.h"
#include "nexthost/places.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "remote/channel.h"
#include "remote/host_copy.h"
#include "settings/settings.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <imgui.h>
#include <mutex>
#include <thread>
#include <windows.h>

namespace next {
namespace {

namespace fs = std::filesystem;
using State = HostLink::State;

/// Seconds between two looks at the conversations, and between two reports when no state changed.
constexpr double kLookEvery = 0.1, kReportEvery = 1;
/// Seconds that the host has for a short answer, and for the goodbye of a window that closes.
constexpr double kPatience = 5, kGoodbye = 0.5;
/// Seconds that a new host has to answer, when there is one of before to go back to, and when there is none.
constexpr double kStart = 5, kOnlyStart = 20;
/// A host that does not answer this many times in a row hangs.
constexpr int kMostSilent = 3;
constexpr size_t kMostFalls = 3;
constexpr int64_t kFallsCount = 300; // seconds
constexpr const char* kFellOften = "The host fell 3 times in 5 minutes";
constexpr size_t kKeptBroken = 10;
constexpr DWORD kLookAgain = 5000, kTryAgain = 100, kTurn = 1000; // milliseconds

int64_t Seconds() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
std::string Line(const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); }

/// A file of JSON, an empty object when there is none or it cannot be read.
Json ReadJson(const fs::path& file) {
    Json json = Json::parse(ReadFile(file), nullptr, false);
    return json.is_object() ? json : Json::object();
}

bool IsHostProgram(unsigned long process) { return _wcsicmp(ProgramOf(process).filename().c_str(), PathFrom(nexthost::kProgram).c_str()) == 0; }

/// What the windows know of the builds and the falls. Only who has the turn of the file changes it.
struct Life {
    std::vector<int64_t> falls;
    /// Builds that did not start.
    std::vector<std::string> broken;
    /// Why nobody starts it, empty while somebody does.
    std::string stopped;
    /// The newest build that there was then. Another one is a reason to try again.
    std::string stoppedBuild;

    static Life Read(const fs::path& file) {
        const Json json = ReadJson(file);
        try {
            return {json.value("falls", std::vector<int64_t>()), json.value("broken", std::vector<std::string>()), json.value("stopped", ""), json.value("stoppedBuild", "")};
        } catch (const Json::exception&) {
            return {};
        }
    }
    void Write(const fs::path& file) const { WriteWhole(file, Line({{"falls", falls}, {"broken", broken}, {"stopped", stopped}, {"stoppedBuild", stoppedBuild}}) + "\n"); }
    bool IsBroken(const std::string& build) const { return std::ranges::contains(broken, build); }
};

} // namespace

/// What the thread of the link and the one of the window share. The thread goes on alone while the window closes.
struct HostLink::Shared {
    // Fixed when the thread begins.
    fs::path folder;
    std::string pipe;
    std::vector<std::string> arguments;
    Json hello;
    HANDLE wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    std::function<void()> wakes;

    std::mutex mutex;
    State state = State::Off;
    std::string problem;
    unsigned long process = 0;
    bool isWanted = false;
    bool startsAgain = false;
    bool isClosing = false;
    Json report;
    bool hasReport = false;
    std::vector<std::function<void()>> replies;

    // ─── Of the thread of the link ───────────────────────────────────────
    HANDLE host = nullptr;
    int silent = 0;
    /// The host is of a build before the one of this window.
    bool isOlder = false;

    ~Shared() {
        if (host) CloseHandle(host);
        CloseHandle(wake);
    }

    fs::path LifeFile() const { return folder / nexthost::kLife; }
    /// The host that comes with this editor.
    static fs::path OwnHost() { return OwnProgram().parent_path() / nexthost::kProgram; }
    fs::path ProgramOfBuild(const std::string& build) const { return folder / build / nexthost::kProgram; }

    void Say(State now, const std::string& why = {}) {
        {
            const std::scoped_lock lock(mutex);
            const bool isSame = state == now && problem == why;
            state = now, problem = why;
            if (now != State::On) process = 0;
            if (isSame) return;
        }
        if (wakes) wakes();
    }

    Json Request(const char* method, Json parameters) const { return {{"method", method}, {"client", "Window"}, {"from", {{"folder", hello["folder"]}}}, {"parameters", std::move(parameters)}}; }

    void Run() {
        while (true) {
            bool wants = false, isGreeted = false;
            {
                const std::scoped_lock lock(mutex);
                if (isClosing) return;
                wants = isWanted;
            }
            if (!wants) {
                Drop();
                Say(State::Off);
                WaitForSingleObject(wake, INFINITE);
                continue;
            }
            DWORD rest = kLookAgain;
            if (!host) isGreeted = Connect(rest);
            if (!host) {
                WaitForSingleObject(wake, rest);
                continue;
            }
            if (isOlder) Replace();
            SendReport(isGreeted);
            const HANDLE both[] = {wake, host};
            if (WaitForMultipleObjects(2, both, FALSE, isOlder ? kLookAgain : INFINITE) == WAIT_OBJECT_0 + 1) Drop();
        }
    }

    void Drop() {
        if (host) CloseHandle(host);
        host = nullptr, isOlder = false;
    }

    /// The newest report. All of it goes again to a host that did not know this window.
    void SendReport(bool isGreeted) {
        Json now;
        {
            const std::scoped_lock lock(mutex);
            if (report.is_null() || !(std::exchange(hasReport, false) || isGreeted)) return;
            now = report;
        }
        AskPipe(pipe, Line(Request("report", std::move(now))), kPatience); // a host that ended is noticed by the wait after this
    }

    enum class Greeting { Nobody, Silent, Refused, Known };

    /// Says hello to the host that is there.
    Greeting Greet() {
        const PipeAnswer said = AskPipe(pipe, Line(Request("hello", hello)), kPatience);
        if (!said.process) return Greeting::Nobody;
        if (!IsHostProgram(said.process)) return Say(State::Stopped, "Another program has the place of the host"), Greeting::Refused;
        if (!said.line) return Greeting::Silent;
        const Json answer = Json::parse(*said.line, nullptr, false);
        if (!answer.is_object() || !answer.contains("result")) return Say(State::Stopped, answer.is_object() ? answer.value("error", "The host gave no reason") : "The host is not understood"), Greeting::Refused;
        host = OpenProcess(SYNCHRONIZE, FALSE, said.process);
        if (!host) return Greeting::Nobody;
        isOlder = answer["result"].value("isOlder", false);
        silent = 0;
        {
            const std::scoped_lock lock(mutex);
            state = State::On, problem.clear(), process = said.process;
        }
        if (wakes) wakes();
        return Greeting::Known;
    }

    /// Finds the host, or starts it when there is none. `rest` is when to try again.
    bool Connect(DWORD& rest) {
        Greeting greeting = Greet();
        if (greeting == Greeting::Known) return true;
        if (greeting == Greeting::Refused) return false;
        rest = kTryAgain;
        const FileTurn turn(LifeFile(), kTurn);
        if (!turn.IsMine()) return false; // another window is starting it
        greeting = Greet();
        if (greeting == Greeting::Known) return true;
        if (greeting == Greeting::Refused) return rest = kLookAgain, false;
        if (greeting == Greeting::Silent && ++silent < kMostSilent) return false;
        if (greeting == Greeting::Silent) EndSilent();
        rest = kLookAgain;
        return Start(rest);
    }

    /// Ends a host that has the pipe and does not answer. The next look at what it left counts it as a fall.
    void EndSilent() {
        silent = 0;
        const unsigned long hung = ReadJson(folder / nexthost::kRunning).value("process", 0UL);
        if (!IsHostProgram(hung)) return;
        const HANDLE opened = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, hung);
        if (!opened) return;
        TerminateProcess(opened, EXIT_FAILURE);
        WaitForSingleObject(opened, kTurn);
        CloseHandle(opened);
    }

    /// The builds that can be started, the newest first.
    std::vector<std::string> Builds(const Life& life) const {
        std::vector<std::string> builds;
        std::error_code failed;
        for (const fs::directory_entry& entry : fs::directory_iterator(folder, failed))
            if (std::string build = PathText(entry.path().filename()); fs::exists(entry.path() / nexthost::kProgram, failed) && !life.IsBroken(build)) builds.push_back(std::move(build));
        std::ranges::sort(builds, std::greater());
        return builds;
    }

    /// Starts the newest build that works. Only with the turn.
    bool Start(DWORD& rest) {
        Life life = Life::Read(LifeFile());
        const bool isAsked = [&] {
            const std::scoped_lock lock(mutex);
            return std::exchange(startsAgain, false);
        }();
        if (isAsked) life = {};
        const fs::path running = folder / nexthost::kRunning;
        std::error_code failed;
        const auto countFall = [&] {
            life.falls.push_back(Seconds());
            fs::remove(running, failed);
            WriteLog("warning", "Host", "The host fell");
        };
        if (const unsigned long before = ReadJson(running).value("process", 0UL)) {
            if (IsHostProgram(before)) return Say(State::Looking), rest = kTryAgain, false; // it is about to end
            countFall();
        }
        std::erase_if(life.falls, [](int64_t time) { return time < Seconds() - kFallsCount; });
        CopyOfHost(folder.parent_path());
        std::vector<std::string> builds = Builds(life);
        const std::string newest = builds.empty() ? "" : builds.front();
        if (life.falls.size() >= kMostFalls && life.stopped.empty()) life.stopped = kFellOften, life.stoppedBuild = newest;
        if (!life.stopped.empty() && newest > life.stoppedBuild) life.stopped.clear(), life.falls.clear();
        if (!life.stopped.empty()) return life.Write(LifeFile()), Say(State::Stopped, life.stopped), false;
        Say(State::Looking);
        for (size_t i = 0; i < builds.size(); ++i) {
            const bool isLast = i + 1 == builds.size();
            Begun begun = Begun::Fell;
            while (begun == Begun::Fell && life.falls.size() < kMostFalls)
                if (begun = StartBuild(builds[i], isLast ? kOnlyStart : kStart); begun == Begun::Fell) countFall();
            if (begun == Begun::Known) {
                life.Write(LifeFile());
                Clean(builds, i);
                return true;
            }
            if (begun == Begun::Fell) {
                if (isLast) return life.stopped = kFellOften, life.stoppedBuild = newest, life.Write(LifeFile()), Say(State::Stopped, life.stopped), false;
                life.falls.clear(); // they are of this build, and not of the one before it
            }
            WriteLog("error", "Host", "The host of the build " + builds[i] + " did not start");
            life.broken.push_back(builds[i]);
            if (life.broken.size() > kKeptBroken) life.broken.erase(life.broken.begin());
        }
        life.stopped = builds.empty() ? "The host was not found beside the editor" : "The host does not start", life.stoppedBuild = newest;
        life.Write(LifeFile());
        Say(State::Stopped, life.stopped);
        return false;
    }

    /// How the start of a build ended. One that fell had its place already and ended before it answered, so the build works.
    enum class Begun { Known, Fell, Failed };

    Begun StartBuild(const std::string& build, double patience) {
        const HANDLE started = OpenApart(ProgramOfBuild(build), arguments, folder);
        if (!started) return Begun::Failed;
        bool hasEnded = false;
        Greeting greeting = Greeting::Nobody;
        for (const ULONGLONG giveUp = GetTickCount64() + static_cast<ULONGLONG>(patience * 1000); greeting != Greeting::Known && GetTickCount64() < giveUp;) {
            hasEnded = WaitForSingleObject(started, 20) != WAIT_TIMEOUT;
            greeting = Greet();
            if (hasEnded && greeting != Greeting::Known) break;
        }
        const bool hasFallen = hasEnded && ReadJson(folder / nexthost::kRunning).value("process", 0UL) == GetProcessId(started);
        if (greeting != Greeting::Known) TerminateProcess(started, EXIT_FAILURE);
        CloseHandle(started);
        return greeting == Greeting::Known ? Begun::Known : hasFallen ? Begun::Fell : Begun::Failed;
    }

    /// Leaves the build that runs, the one before it, and those that a keeper runs from.
    void Clean(const std::vector<std::string>& builds, size_t running) const {
        std::error_code failed;
        for (const fs::directory_entry& entry : fs::directory_iterator(folder, failed)) {
            const std::string name = PathText(entry.path().filename());
            const bool isKept = name == builds[running] || (running + 1 < builds.size() && name == builds[running + 1]);
            // The program goes first. Windows does not take one that runs, as a keeper of an older build does, and then its folder stays whole.
            if (!isKept && fs::remove(entry.path() / nexthost::kProgram, failed)) fs::remove_all(entry.path(), failed);
        }
    }

    /// Asks an older host to end. Whoever has the turn after that starts the newest build, which is in its folder by then.
    void Replace() {
        {
            const FileTurn turn(LifeFile(), kTurn);
            if (!turn.IsMine()) return;
            const std::string own = nexthost::BuildOf(OwnHost());
            CopyOfHost(folder.parent_path());
            const Life life = Life::Read(LifeFile());
            std::error_code failed;
            if (own.empty() || life.IsBroken(own) || !fs::exists(ProgramOfBuild(own), failed)) return void(isOlder = false); // it goes on with the one that works
        }
        const PipeAnswer said = AskPipe(pipe, Line(Request("replace", Json::object())), kPatience);
        if (said.line && said.line->starts_with("{\"result\"")) isOlder = false; // it ends when it can
    }
};

HostLink::HostLink() = default;
HostLink::~HostLink() = default;

void HostLink::Open(const fs::path& folder, const std::string& project, Places places) {
    // The programs that this window starts ask the same host, or none.
    const std::string id = HostIdOf(places.store);
    SetEnvironmentVariableW(L"NEXTHOST", PathFrom(id.empty() ? "none" : id).c_str());
    if (places.store.empty()) return;
    m_shared = std::make_shared<Shared>();
    m_shared->folder = fs::absolute(places.store) / nexthost::kFolder;
    m_shared->pipe = HostPipe(id);
    m_shared->hello = {{"build", nexthost::BuildOf(Shared::OwnHost())}, {"protocol", nexthost::kProtocol}, {"folder", PathText(folder)}, {"project", project}};
    m_shared->wakes = std::move(places.wakes);
    std::vector<std::string>& arguments = m_shared->arguments;
    arguments = {"--store", PathText(fs::absolute(places.store)), "--editor", PathText(OwnProgram())};
    for (const std::string& value : places.forced) arguments.insert(arguments.end(), {"--set", value});
    if (places.isHidden) arguments.insert(arguments.end(), {"--hidden", "--owner", std::to_string(OwnId())});
    arguments.insert(arguments.end(), places.options.begin(), places.options.end());
    std::thread([shared = m_shared] { shared->Run(); }).detach();
}

void HostLink::Follow() {
    if (!m_shared) return;
    std::vector<std::function<void()>> replies;
    {
        const std::scoped_lock lock(m_shared->mutex);
        replies.swap(m_shared->replies);
        if (const bool wants = GetSettings().On("host.enabled"); std::exchange(m_shared->isWanted, wants) != wants) SetEvent(m_shared->wake);
    }
    for (const std::function<void()>& reply : replies) reply();
}

void HostLink::Update(App& app) {
    if (!m_shared) return;
    Follow();
    const double now = ImGui::GetTime();
    if (now < m_nextLook || !GetSettings().On("host.enabled")) return;
    m_nextLook = now + kLookEvery;
    std::string states = app.host.IsInUse() ? "in front" : "";
    for (const Json& each : app.chat.Describe()) states += each["session"].get<std::string>() + each["state"].get<std::string>() + (each.contains("active") ? "+" : "-");
    for (const auto& tab : app.chat.Tabs()) states += tab->Questions().empty() ? "" : tab->Questions().front().id;
    if (states == m_states && now < m_nextReport) return;
    m_states = std::move(states), m_nextReport = now + kReportEvery;
    Json report = ReportOf(app);
    const std::scoped_lock lock(m_shared->mutex);
    if (report == m_shared->report) return;
    m_shared->report = std::move(report), m_shared->hasReport = true;
    SetEvent(m_shared->wake);
}

void HostLink::Close() {
    if (!m_shared) return;
    bool isOn = false;
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->isClosing = true, m_shared->isWanted = false;
        isOn = m_shared->process != 0;
    }
    SetEvent(m_shared->wake);
    if (isOn) AskPipe(m_shared->pipe, Line(m_shared->Request("bye", {{"why", leaves}})), kGoodbye);
}

HostLink::State HostLink::Now() const {
    if (!m_shared) return State::Off;
    const std::scoped_lock lock(m_shared->mutex);
    return m_shared->state;
}

std::string HostLink::Problem() const {
    if (!m_shared) return {};
    const std::scoped_lock lock(m_shared->mutex);
    return m_shared->problem;
}

unsigned long HostLink::Process() const {
    if (!m_shared) return 0;
    const std::scoped_lock lock(m_shared->mutex);
    return m_shared->process;
}

void HostLink::StartAgain() {
    if (!m_shared) return;
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->startsAgain = true;
    }
    SetEvent(m_shared->wake);
}

void HostLink::Ask(std::string method, Json parameters, std::function<void(Json answer, std::string problem)> reply) {
    if (Now() != State::On) return reply(nullptr, "The host is not running");
    std::thread([shared = m_shared, method = std::move(method), parameters = std::move(parameters), reply = std::move(reply)] {
        const PipeAnswer said = AskPipe(shared->pipe, Line(shared->Request(method.c_str(), parameters)), 0);
        const Json answer = said.line ? Json::parse(*said.line, nullptr, false) : Json();
        Json result;
        std::string problem;
        if (!answer.is_object()) problem = "The host ended before it answered";
        else if (!answer.contains("result")) problem = answer.value("error", "The host gave no reason");
        else result = answer["result"];
        {
            const std::scoped_lock lock(shared->mutex);
            shared->replies.emplace_back([reply, result = std::move(result), problem = std::move(problem)] { reply(result, problem); });
        }
        if (shared->wakes) shared->wakes();
    }).detach();
}

void HostLink::ShowBar() {
    AllowSetForegroundWindow(ASFW_ANY); // the bar may not run yet, so its process is not known
    Ask("show_bar", Json::object(), [](const Json&, const std::string& problem) {
        if (!problem.empty()) WriteLog("warning", "Host", "The bar of the assistant was not shown: " + problem);
    });
}

} // namespace next
