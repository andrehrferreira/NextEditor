#include "nexthost/keep/keeper.h"
#include "nexthost/keep/kept_lines.h"
#include "nexthost/keep/kept_output.h"
#include "nexthost/roles.h"
#include "platform/agent_ceiling.h"
#include "platform/crash_report.h"
#include "platform/json_text.h"
#include "platform/process.h"
#include "remote/kept_pipe.h"
#include "terminal/pseudo_console.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <format>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <system_error>
#include <thread>
#include <utility>
#include <windows.h>

namespace next::keep {
namespace {

constexpr int kWrongUse = 2, kIsTaken = 3;
constexpr double kStartsIn = 30; // seconds that the first window has to say which program it wants
constexpr double kLooksAgain = 3600;
constexpr size_t kMostAtOnce = 1 << 16;
constexpr int kKeptLogs = 40;
constexpr std::chrono::days kKeptMarks{90};
constexpr size_t kLastWords = 1 << 20; // bytes that are still read when the program ended: what its pipe can hold
constexpr const char* kNoWindow = "refused Only a window of the editor may talk to the keeper of a program\n";
constexpr const char* kNoSuchMessage = "There is no such message";
constexpr const char* kNotAttached = "refused The program is with another window now\n";

std::filesystem::path PathFrom(const Json& text) {
    const auto& name = text.get_ref<const std::string&>();
    return std::u8string(name.begin(), name.end());
}

/// If a file is somewhere in this folder, also by a link.
bool IsIn(const std::filesystem::path& folder, const std::filesystem::path& file) {
    std::error_code problem;
    for (std::filesystem::path at = std::filesystem::weakly_canonical(file, problem); at.has_relative_path();) {
        at = at.parent_path();
        if (std::filesystem::equivalent(at, folder, problem)) return true;
    }
    return false;
}

/// Why this program is not one to keep, empty when it is. A project that somebody else wrote can have a program with the name of a
/// known one. The folder of the person holds what they installed, so it is not taken for a project.
std::string RefusalOf(const std::filesystem::path& program, const std::filesystem::path& folder) {
    if (!program.is_absolute()) return "The program has to be named with its whole path";
    if (!folder.is_absolute()) return "The folder has to be named with its whole path";
    const wchar_t* person = _wgetenv(L"USERPROFILE");
    if (IsIn(folder, program) && !(person && IsIn(folder, std::filesystem::path(person) / "any"))) return "A program in the folder of the project is not started";
    return "";
}

/// One line that says what is wrong.
std::string Reason(unsigned long problem) {
    std::string text = std::system_category().message(static_cast<int>(problem));
    std::ranges::replace_if(text, [](char letter) { return letter == '\r' || letter == '\n'; }, ' ');
    return text;
}

uint64_t NumberIn(std::string_view text) {
    uint64_t number = 0;
    const auto [end, problem] = std::from_chars(text.data(), text.data() + text.size(), number);
    if (problem != std::errc() || end != text.data() + text.size()) throw std::runtime_error("A number is missing");
    return number;
}

/// A window at the other end of the pipe.
struct Caller {
    explicit Caller(void* place) : pipe(place) {}

    KeptPipe pipe;
    /// Messages for it, each with its end of line, which go before the lines of the program.
    std::deque<std::string> says;
    /// The next line that it gets while it is attached, or the next byte of a terminal.
    uint64_t next = 0;
    bool knowsEnd = false;
    /// The end is in its pipe, where it stays also when the keeper is gone.
    bool isToldEnd = false;
    bool isGone = false;
};

class Keeper {
public:
    explicit Keeper(const KeeperOptions& options) : m_options(options), m_roles(options.editor, options.owner != 0), m_lines(options.store / "host/keep" / (options.id + ".lines")) {
        if (options.owner) m_roles.Trust(options.owner, HostRole::Window);
    }

    /// Runs until the program is not needed any more. Windows ends the program with this process.
    int Run() {
        void* const first = KeptPipe::Place(m_options.id, true);
        if (!first) return kIsTaken;
        std::thread([this, first] { TakeWindows(first); }).detach();
        if (m_options.owner) std::thread([this] { WaitForOwner(); }).detach();
        std::unique_lock lock(m_mutex);
        for (double left = SecondsLeft(); !m_isOver && left > 0; left = SecondsLeft()) m_changed.wait_for(lock, std::chrono::duration<double>(std::min(left, kLooksAgain)));
        if (!m_isOver && m_id) std::ofstream(MarkOfAlone(m_options.store, m_options.id)); // so the next window does not go on by itself
        return EXIT_SUCCESS;
    }

private:
    using Clock = std::chrono::steady_clock;

    /// Until this process ends, if nothing comes. When it is time, the program gets no more input. Under the lock.
    double SecondsLeft() {
        if (m_attached) return kLooksAgain;
        const double alone = std::chrono::duration<double>(Clock::now() - m_aloneSince).count();
        if (!m_id) return kStartsIn - alone;
        if (alone < m_options.idle) return m_options.idle - alone;
        if (m_ended) return 0;
        // A shell has no answer to end after, so a terminal stays as it is until the end.
        if (!m_terminal && !std::exchange(m_closesInput, true)) {
            WriteLog("info", "Keeper", "No window came back, so the program gets no more input and ends after its answer");
            m_changed.notify_all();
        }
        return 2 * m_options.idle - alone;
    }

    void WaitForOwner() {
        if (const HANDLE owner = OpenProcess(SYNCHRONIZE, FALSE, m_options.owner)) WaitForSingleObject(owner, INFINITE), CloseHandle(owner);
        const std::scoped_lock lock(m_mutex);
        m_isOver = true;
        m_changed.notify_all();
    }

    // ─── Windows ────────────────────────────────────────────────────────────

    void TakeWindows(void* place) {
        for (; place; place = KeptPipe::Place(m_options.id, false)) {
            const auto caller = std::make_shared<Caller>(place);
            if (caller->pipe.WaitForWindow()) std::thread([this, caller] { Serve(caller); }).detach();
        }
        WriteLog("error", "Keeper", "Windows gives no more places in the pipe, so no other window can come");
    }

    void Serve(const std::shared_ptr<Caller>& caller) {
        const unsigned long process = caller->pipe.Window();
        if (m_roles.RoleOf(process) != HostRole::Window) {
            WriteLog("warning", "Keeper", std::format("The process {} is not a window of the editor and was refused", process));
            caller->pipe.Write(kNoWindow);
            while (caller->pipe.ReadLine()) {} // until it has read that and leaves
            return;
        }
        std::thread([this, caller] { Tell(*caller); }).detach();
        while (const std::optional<std::string> line = caller->pipe.ReadLine()) {
            const std::scoped_lock lock(m_mutex);
            std::string_view message = *line;
            const std::string_view word = TakeWord(message);
            try {
                Take(*caller, word, message);
            } catch (const std::exception& problem) {
                caller->says.push_back(std::format("refused {}\n", problem.what()));
            }
            m_changed.notify_all();
        }
        const std::scoped_lock lock(m_mutex);
        caller->isGone = true;
        if (m_attached == caller.get()) m_attached = nullptr, m_aloneSince = Clock::now();
        if (!m_id) m_isOver = true; // the window left without a program, and no other one knows this keeper
        m_changed.notify_all();
    }

    /// What a window asks for. Under the lock.
    void Take(Caller& caller, std::string_view word, std::string_view message) {
        if (word == "start") {
            if (m_id) throw std::runtime_error("This keeper has a program already");
            if (const std::string problem = Start(Json::parse(message)); !problem.empty()) return caller.says.push_back("failed " + problem + "\n");
            return Attach(caller, 0);
        }
        if (word == "attach") {
            if (!m_id) throw std::runtime_error("This keeper has no program yet");
            return Attach(caller, NumberIn(message));
        }
        // What was on its way when another window came is not for the program: only one speaks to it.
        if (m_attached != &caller) return caller.says.emplace_back(kNotAttached), void();
        if (word == "end") {
            m_isOver = true;
        } else if (m_terminal) {
            TakeForTerminal(word, message);
        } else if (word == "send") {
            if (!m_closesInput) m_input.append(message).push_back('\n');
        } else if (word == "last") {
            if (!std::exchange(m_closesInput, true)) m_input.append(message);
        } else if (word == "have") {
            m_lines.Forget(std::min(NumberIn(message), caller.next - 1));
            LookIfDone();
        } else {
            throw std::runtime_error(kNoSuchMessage);
        }
    }

    void TakeForTerminal(std::string_view word, std::string_view message) {
        if (word == "type") {
            if (!m_terminal->Write(FromOneLine(message))) throw std::runtime_error("The program does not read, and no more can wait for it");
        } else if (word == "size") {
            const uint64_t columns = NumberIn(TakeWord(message));
            Resize(columns, NumberIn(message));
        } else {
            throw std::runtime_error(kNoSuchMessage);
        }
    }

    /// Gives this window the lines after this one, and what comes. The window that had them gets nothing more.
    void Attach(Caller& caller, uint64_t after) {
        if (!m_terminal && after > m_lines.Last()) throw std::runtime_error(std::format("The program has said {} lines, and not {}", m_lines.Last(), after));
        if (m_attached && m_attached != &caller) m_attached->says.emplace_back("taken\n");
        m_attached = &caller;
        caller.next = std::max(after + 1, m_lines.First());
        caller.knowsEnd = caller.isToldEnd = false;
        Json answer = {{"process", m_id}, {"first", caller.next}, {"last", m_lines.Last()}, {"takesInput", !m_closesInput}};
        if (m_terminal) {
            // The screen of a window that comes back is empty, so it gets all that is here.
            const KeptOutput::Beginning beginning = m_output.Begin();
            answer["first"] = caller.next = beginning.first, answer["last"] = m_output.Last();
            answer["modes"] = beginning.modes, answer["columns"] = m_columns, answer["rows"] = m_rows;
        }
        caller.says.push_back("attached " + answer.dump() + "\n");
    }

    /// Nobody needs the keeper of a program that ended when its window knows that and has every line. Under the lock.
    void LookIfDone() {
        if (m_attached && m_attached->isToldEnd && m_lines.First() > m_lines.Last()) m_isOver = true, m_changed.notify_all();
    }

    /// The next text for a window: the answers, then the lines, and how the program ended after the last one of them. Under the lock.
    std::string NextFor(Caller& caller) {
        std::string text;
        if (!caller.says.empty()) {
            text = std::move(caller.says.front());
            caller.says.pop_front();
        } else if (m_attached == &caller) {
            if (caller.next <= m_output.Last()) {
                const std::string_view bytes = m_output.Read(caller.next, kMostAtOnce);
                caller.next += bytes.size();
                m_changed.notify_all(); // the program may wait for that
                return "bytes " + InOneLine(bytes) + "\n";
            }
            for (; caller.next <= m_lines.Last() && text.size() < kMostAtOnce; ++caller.next) text.append(std::format("line {} ", caller.next)).append(m_lines.Read(caller.next)).push_back('\n');
            if (text.empty() && m_ended && !std::exchange(caller.knowsEnd, true)) text = std::format("ended {}\n", *m_ended);
        }
        return text;
    }

    void Tell(Caller& caller) {
        std::unique_lock lock(m_mutex);
        while (true) {
            std::string text;
            m_changed.wait(lock, [&] { return caller.isGone || !(text = NextFor(caller)).empty(); });
            if (caller.isGone) return;
            lock.unlock();
            const bool isWritten = caller.pipe.Write(text);
            lock.lock();
            if (!isWritten) return;
            caller.isToldEnd = caller.knowsEnd;
            LookIfDone();
        }
    }

    // ─── The program ────────────────────────────────────────────────────────

    /// Returns why it did not start. Its variables may have secrets: they came through the pipe, and are written nowhere.
    std::string Start(const Json& start) {
        std::wstring variables;
        for (const Json& each : start.at("variables")) variables.append(PathFrom(each).native()).push_back(L'\0');
        // All of it is read before there is a program, because a mistake in it must not leave one behind that waits for ever.
        std::string windows;
        AgentLimits limits;
        if (const auto ceiling = start.find("ceiling"); ceiling != start.end()) {
            windows = ceiling->at("name").get<std::string>();
            limits = {ceiling->at("processor").get<double>(), ceiling->at("memory").get<double>(), ceiling->at("programs").get<double>(), ceiling->value("away", 0.0)}; // an editor of before does not say the last one
        }
        // The Command Prompt takes the / of its own path for switches, and ends.
        const std::filesystem::path program = PathFrom(start.at("program")).make_preferred(), folder = PathFrom(start.at("folder")).make_preferred();
        const auto arguments = start.at("arguments").get<std::vector<std::string>>();
        if (const std::string refusal = RefusalOf(program, folder); !refusal.empty()) {
            WriteLog("warning", "Keeper", refusal);
            return refusal;
        }
        if (const auto terminal = start.find("terminal"); terminal != start.end()) return StartTerminal(*terminal, program, arguments, folder, variables);
        const WaitingProgram made = CreateWaiting(program, arguments, folder, variables);
        if (!made.process) {
            for (const HANDLE each : {made.input, made.output})
                if (each) CloseHandle(each);
            return Reason(made.problem);
        }
        // The job of this process ends the program and its children with it, and the one of all the windows has their ceiling.
        if (!windows.empty()) GetAgentCeiling().Open(windows, limits);
        GetAgentCeiling().Hold(made.process); // without a ceiling only the job of this process
        m_process = made.process, m_id = made.id;
        ResumeThread(made.thread);
        CloseHandle(made.thread);
        std::thread([this, output = made.output] { ReadProgram(output); }).detach();
        std::thread([this, input = made.input] { WriteProgram(input); }).detach();
        WriteLog("info", "Keeper", std::format("Keeps the process {}", m_id));
        return "";
    }

    /// The same in a terminal. The job of this process ends it, as the one of a window does, and no ceiling holds it.
    std::string StartTerminal(const Json& size, const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables) {
        auto terminal = std::make_unique<PseudoConsole>();
        m_columns = size.at("columns").get<int>(), m_rows = size.at("rows").get<int>();
        if (std::string problem = terminal->Start(program, arguments, folder, m_columns, m_rows, variables); !problem.empty()) return problem;
        m_terminal = std::move(terminal);
        m_id = m_terminal->Id();
        std::thread([this] { ReadTerminal(); }).detach();
        WriteLog("info", "Keeper", std::format("Keeps the process {} in a terminal", m_id));
        return "";
    }

    void ReadTerminal() {
        for (std::string text; !(text = m_terminal->WaitForMore()).empty();) {
            std::unique_lock lock(m_mutex);
            // A window that does not read holds the program up, as the one of a terminal does, and loses nothing.
            m_changed.wait(lock, [&] { return !m_attached || m_output.Last() + 1 + text.size() - m_attached->next <= KeptOutput::kMost; });
            m_output.Add(text);
            m_changed.notify_all();
        }
        SetEnded(m_terminal->ExitCode());
    }

    void Resize(uint64_t columns, uint64_t rows) {
        constexpr uint64_t kMostCells = 1000;
        m_columns = static_cast<int>(std::min(columns, kMostCells)), m_rows = static_cast<int>(std::min(rows, kMostCells));
        m_terminal->Resize(m_columns, m_rows);
    }

    void SetEnded(unsigned long code) {
        WriteLog("info", "Keeper", std::format("The program ended with the code {}", code));
        const std::scoped_lock lock(m_mutex);
        m_ended = code, m_closesInput = true;
        m_changed.notify_all();
    }

    void WriteProgram(HANDLE input) {
        std::unique_lock lock(m_mutex);
        while (true) {
            m_changed.wait(lock, [this] { return !m_input.empty() || m_closesInput; });
            const std::string text = std::exchange(m_input, {});
            if (text.empty()) break;
            lock.unlock();
            // Waits here until the program reads, which holds up nobody else.
            for (size_t from = 0; from < text.size();) {
                DWORD written = 0;
                if (!WriteFile(input, text.data() + from, static_cast<DWORD>(std::min(text.size() - from, kMostAtOnce)), &written, nullptr)) break;
                from += written;
            }
            lock.lock();
        }
        CloseHandle(input);
    }

    void ReadProgram(HANDLE output) {
        const DWORD reader = GetCurrentThreadId();
        std::atomic<bool> hasEnded = false, isRead = false;
        // What the program left running can hold its output for hours, so the end of the program ends the wait for more.
        std::thread end([&] {
            WaitForSingleObject(m_process, INFINITE);
            hasEnded = true;
            const HANDLE thread = OpenThread(THREAD_TERMINATE, FALSE, reader);
            for (; !isRead; Sleep(10)) CancelSynchronousIo(thread);
            CloseHandle(thread);
        });
        std::string pending, block(kMostAtOnce, '\0');
        DWORD read = 0;
        while (!hasEnded) {
            if (ReadFile(output, block.data(), static_cast<DWORD>(block.size()), &read, nullptr)) TakeOutput(pending, {block.data(), read});
            else if (GetLastError() != ERROR_OPERATION_ABORTED) break;
        }
        isRead = true;
        end.join();
        DWORD available = 0;
        for (size_t taken = 0; taken < kLastWords && PeekNamedPipe(output, nullptr, 0, nullptr, &available, nullptr) && available; taken += read) {
            if (!ReadFile(output, block.data(), std::min(available, static_cast<DWORD>(block.size())), &read, nullptr)) break;
            TakeOutput(pending, {block.data(), read});
        }
        DWORD code = 0;
        GetExitCodeProcess(m_process, &code);
        CloseHandle(output);
        SetEnded(code);
    }

    void TakeOutput(std::string& pending, std::string_view more) {
        size_t looked = pending.size(), start = 0;
        pending.append(more);
        const std::scoped_lock lock(m_mutex);
        for (size_t end; (end = pending.find('\n', looked)) != std::string::npos; start = looked = end + 1) {
            std::string_view line = std::string_view(pending).substr(start, end - start);
            if (line.ends_with('\r')) line.remove_suffix(1);
            m_lines.Add(line);
        }
        pending.erase(0, start);
        if (start) m_changed.notify_all();
    }

    const KeeperOptions m_options;
    RoleBook m_roles;
    std::mutex m_mutex;
    /// Something of what is below is not as before.
    std::condition_variable m_changed;
    KeptLines m_lines;
    /// The one window that gets the lines and speaks to the program.
    Caller* m_attached = nullptr;
    Clock::time_point m_aloneSince = Clock::now();
    HANDLE m_process = nullptr;
    /// The program, when it is in a terminal, and then the places of the lines and of the input stay empty.
    std::unique_ptr<PseudoConsole> m_terminal;
    KeptOutput m_output;
    /// Its size.
    int m_columns = 0, m_rows = 0;
    /// Of the program, 0 until there is one.
    unsigned long m_id = 0;
    /// What the program did not get yet.
    std::string m_input;
    bool m_closesInput = false;
    /// The code of the program that ended, after its last line.
    std::optional<unsigned long> m_ended;
    bool m_isOver = false;
};

/// Takes away the marks of keepers whose window did not come back for months.
void ForgetOldMarks(const std::filesystem::path& folder) {
    std::error_code problem;
    for (const auto& entry : std::filesystem::directory_iterator(folder, problem))
        if (entry.path().extension() == ".alone" && std::filesystem::file_time_type::clock::now() - entry.last_write_time(problem) > kKeptMarks) std::filesystem::remove(entry.path(), problem);
}

} // namespace

int RunKeeper(const KeeperOptions& options) {
    if (options.id.empty() || !std::ranges::all_of(options.id, [](unsigned char letter) { return std::isalnum(letter); })) return kWrongUse;
    std::error_code problem;
    const std::filesystem::path folder = options.store / "host/keep";
    std::filesystem::create_directories(folder, problem);
    // Apart from the ones of the editor, because there is a keeper for each conversation.
    StartCrashReports(folder, true);
    KeepNewestLogs(folder, kKeptLogs);
    ForgetOldMarks(folder);
    // Never destroyed: its threads wait for the program and for windows until the process ends.
    auto* keeper = new Keeper(options);
    return keeper->Run();
}

} // namespace next::keep
