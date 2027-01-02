#include "nexthost/services/own_keeper.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include "platform/process.h"
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <format>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>
#include <windows.h>

namespace next::services::own {
namespace {

namespace fs = std::filesystem;

constexpr int kNotKept = 3;
constexpr size_t kLastWords = 16 << 10;
constexpr DWORD kLooksEvery = 200, kWaitsForEnd = 10000; // milliseconds
constexpr uint64_t kFirstKept = 8ULL << 20, kLastKept = 56ULL << 20; // bytes of `kOutput`
constexpr DWORD kBlock = 64 << 10;

/// Seconds without those that the computer slept, in which the script did nothing either.
double Awake() {
    ULONGLONG ticks = 0;
    QueryUnbiasedInterruptTime(&ticks);
    return static_cast<double>(ticks) / 1e7;
}

/// The whole output on the disk, as the bytes came: no letter is read, so none is broken by us. A program that prints for ever fills
/// neither the disk nor the memory, because all after the first part goes round in a file of the size of the last part. A write that
/// fails, as on a full disk, is passed over: the program must never wait for us.
class Kept {
public:
    explicit Kept(const fs::path& folder) : m_ringPath(folder / kOutputRing), m_whole(Create(folder / kOutput)), m_ring(Create(m_ringPath)) {
        if (m_whole != INVALID_HANDLE_VALUE && m_ring != INVALID_HANDLE_VALUE) return;
        const DWORD why = GetLastError();
        Close();
        throw std::runtime_error(std::format("Its output cannot be kept, Windows error {}", why));
    }
    ~Kept() { Close(); }
    Kept(const Kept&) = delete;
    Kept& operator=(const Kept&) = delete;

    void Add(const char* bytes, DWORD count) {
        if (m_first < kFirstKept) {
            const DWORD part = static_cast<DWORD>(std::min<uint64_t>(count, kFirstKept - m_first));
            Write(m_whole, bytes, part);
            m_first += part, bytes += part, count -= part;
        }
        while (count) {
            const uint64_t at = m_after % kLastKept;
            const DWORD part = static_cast<DWORD>(std::min<uint64_t>(count, kLastKept - at));
            Seek(m_ring, at);
            Write(m_ring, bytes, part);
            m_after += part, bytes += part, count -= part;
        }
    }

    /// Puts the last part behind the first one.
    void End() {
        const uint64_t next = m_after % kLastKept;
        if (m_after > kLastKept) {
            const std::string line = std::format("\n[... {} bytes are missing here ...]\n", m_after - kLastKept);
            Write(m_whole, line.data(), static_cast<DWORD>(line.size()));
            Copy(next, kLastKept);
            Copy(0, next);
        } else {
            Copy(0, m_after);
        }
        Close();
        std::error_code problem;
        fs::remove(m_ringPath, problem);
    }

private:
    static HANDLE Create(const fs::path& path) { return CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr); }
    static void Write(HANDLE file, const char* bytes, DWORD count) {
        DWORD written = 0;
        WriteFile(file, bytes, count, &written, nullptr);
    }
    static void Seek(HANDLE file, uint64_t at) { SetFilePointerEx(file, {.QuadPart = static_cast<LONGLONG>(at)}, nullptr, FILE_BEGIN); }
    void Copy(uint64_t from, uint64_t to) {
        const auto block = std::make_unique<char[]>(kBlock);
        Seek(m_ring, from);
        for (DWORD count = 0; from < to && ::ReadFile(m_ring, block.get(), static_cast<DWORD>(std::min<uint64_t>(kBlock, to - from)), &count, nullptr) && count; from += count)
            Write(m_whole, block.get(), count);
    }
    void Close() {
        for (HANDLE* file : {&m_whole, &m_ring})
            if (*file != INVALID_HANDLE_VALUE) CloseHandle(*file), *file = INVALID_HANDLE_VALUE;
    }

    fs::path m_ringPath;
    HANDLE m_whole, m_ring;
    uint64_t m_first = 0, m_after = 0;
};

/// The numbers of `limits`.
struct Ceiling {
    int processor = 0, memory = 0, programs = 0;
};

/// Throws when the field is not as it must be, so that nothing is started with less than was asked for.
std::optional<Ceiling> CeilingOf(const Json& run) {
    if (!run.contains("limits")) return std::nullopt;
    const Json& asked = run.at("limits");
    if (!asked.is_object() || asked.size() != 3) throw std::runtime_error("limits must have processor, memory and programs, and nothing else");
    const auto number = [&](const char* name, int most) {
        const auto found = asked.find(name);
        if (found == asked.end() || !found->is_number_integer() || found->get<double>() < 1 || found->get<double>() > most)
            throw std::runtime_error(std::format("limits.{} must be a whole number from 1 to {}", name, most));
        return found->get<int>();
    };
    return Ceiling{number("processor", 100), number("memory", 100), number("programs", 100000)};
}

bool KeepsOutput(const Json& run) {
    if (!run.contains("output")) return false;
    if (!run.at("output").is_boolean()) throw std::runtime_error("output must be true or false");
    return run.at("output").get<bool>();
}

/// A job that ends all in it with this keeper, and holds it to the ceiling when there is one.
HANDLE JobFor(const std::optional<Ceiling>& ceiling) {
    // Without KILL_ON_JOB_CLOSE an end of this keeper, such as in the Task Manager, would leave the script alone on the card.
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    bool isHeld = job != nullptr;
    if (ceiling) {
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof memory;
        isHeld = isHeld && GlobalMemoryStatusEx(&memory);
        limits.BasicLimitInformation.LimitFlags |= JOB_OBJECT_LIMIT_JOB_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PRIORITY_CLASS;
        limits.BasicLimitInformation.ActiveProcessLimit = static_cast<DWORD>(ceiling->programs);
        limits.BasicLimitInformation.PriorityClass = BELOW_NORMAL_PRIORITY_CLASS;
        limits.JobMemoryLimit = static_cast<SIZE_T>(memory.ullTotalPhys / 100 * ceiling->memory);
        JOBOBJECT_CPU_RATE_CONTROL_INFORMATION rate{};
        rate.ControlFlags = JOB_OBJECT_CPU_RATE_CONTROL_ENABLE | JOB_OBJECT_CPU_RATE_CONTROL_HARD_CAP;
        rate.CpuRate = static_cast<DWORD>(ceiling->processor) * 100; // of 10000, for all the processors together
        isHeld = isHeld && SetInformationJobObject(job, JobObjectCpuRateControlInformation, &rate, sizeof rate);
    }
    if (!isHeld || !SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) throw std::runtime_error(std::format("Windows error {}", GetLastError()));
    return job;
}

/// All that the script says until nobody has its output any more. Only the end of it stays here, and all of it goes to `kept` when
/// there is one.
void Listen(HANDLE output, std::string& last, Kept* kept) {
    const auto block = std::make_unique<char[]>(kBlock);
    for (DWORD count = 0; ::ReadFile(output, block.get(), kBlock, &count, nullptr) && count;) {
        if (kept) kept->Add(block.get(), count);
        last.append(block.get(), count);
        if (last.size() > 2 * kLastWords) last.erase(0, last.size() - kLastWords);
    }
    if (last.size() > kLastWords) last.erase(0, last.size() - kLastWords);
}

struct End {
    DWORD code = 1;
    bool isByTime = false, isStopped = false;
    std::string words = {};
};

/// Throws when the program does not start.
End RunIt(const fs::path& folder) {
    const Json run = Json::parse(next::ReadFile(folder / kRun));
    const double endsAt = Awake() + run.at("minutes").get<double>() * 60;
    const std::optional<Ceiling> ceiling = CeilingOf(run);
    const bool keepsOutput = KeepsOutput(run);
    const HANDLE job = JobFor(ceiling);
    std::optional<Kept> kept;
    if (keepsOutput) kept.emplace(folder);
    const WaitingProgram made = CreateWaiting(PathFrom(run.at("program")), run.at("arguments").get<std::vector<std::string>>(), PathFrom(run.at("folder")), OwnVariables());
    if (made.input) CloseHandle(made.input); // it has nobody to ask
    if (!made.process) {
        if (made.output) CloseHandle(made.output);
        throw std::runtime_error(std::format("It did not start: {}", std::system_category().message(static_cast<int>(made.problem))));
    }
    if (!AssignProcessToJobObject(job, made.process)) {
        const DWORD why = GetLastError();
        TerminateProcess(made.process, 1);
        throw std::runtime_error(std::format("It could not be held, Windows error {}", why));
    }
    End end;
    std::thread listener(Listen, made.output, std::ref(end.words), kept ? &*kept : nullptr);
    // The computer must not go to sleep in the middle of such a run; its screen may. Windows forgets it with the end of this thread too.
    const bool keepsAwake = ceiling || keepsOutput;
    if (keepsAwake) SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);
    ResumeThread(made.thread);
    std::error_code problem;
    while (WaitForSingleObject(made.process, kLooksEvery) == WAIT_TIMEOUT) {
        end.isStopped = fs::exists(folder / kStop, problem), end.isByTime = !end.isStopped && Awake() >= endsAt;
        if (end.isStopped || end.isByTime) break;
    }
    if (!end.isStopped && !end.isByTime) GetExitCodeProcess(made.process, &end.code);
    TerminateJobObject(job, 1);
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION left{};
    for (DWORD waited = 0; waited < kWaitsForEnd && QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &left, sizeof left, nullptr) && left.ActiveProcesses; waited += 20) Sleep(20);
    listener.join();
    if (kept) kept->End();
    if (keepsAwake) SetThreadExecutionState(ES_CONTINUOUS);
    CloseHandle(made.output), CloseHandle(made.thread), CloseHandle(made.process), CloseHandle(job);
    return end;
}

} // namespace

int RunKeeper(const fs::path& folder) {
    std::error_code problem;
    const HANDLE alive = CreateFileW((folder / kAlive).c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (alive == INVALID_HANDLE_VALUE) return kNotKept;
    if (fs::exists(folder / kEnded, problem) || fs::exists(folder / kStop, problem)) return CloseHandle(alive), kNotKept;
    const std::string id = std::to_string(OwnId());
    DWORD written = 0;
    WriteFile(alive, id.data(), static_cast<DWORD>(id.size()), &written, nullptr);
    Json said;
    try {
        const End end = RunIt(folder);
        said = {{"code", end.code}, {"isByTime", end.isByTime}, {"isStopped", end.isStopped}, {"words", Decoded(end.words)}};
    } catch (const std::exception& wrong) {
        said = {{"problem", wrong.what()}};
    }
    const std::string wrong = WriteWhole(folder / kEnded, said.dump(1, ' ', false, Json::error_handler_t::replace));
    CloseHandle(alive); // only now, so that one who sees it gone finds how it ended
    return wrong.empty() ? EXIT_SUCCESS : EXIT_FAILURE;
}

bool IsKept(const fs::path& folder) {
    const HANDLE file = CreateFileW((folder / kAlive).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) return CloseHandle(file), false; // left by a computer that lost its power
    const DWORD why = GetLastError();
    return why != ERROR_FILE_NOT_FOUND && why != ERROR_PATH_NOT_FOUND;
}

} // namespace next::services::own
