#include "platform/programs.h"
#include "platform/files.h"
#include "platform/procfs_linux.h"
#include <charconv>
#include <climits>
#include <cstdint>
#include <ctime>
#include <fcntl.h>
#include <format>
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

/// comm of the kernel holds no more.
constexpr size_t kLongestShortName = 15;

fs::path FolderOf(pid_t process) { return fs::path("/proc") / std::to_string(process); }

pid_t NumberIn(const fs::path& entry) {
    const std::string name = entry.filename().string();
    pid_t number = 0;
    const auto [end, problem] = std::from_chars(name.data(), name.data() + name.size(), number);
    return problem == std::errc() && end == name.data() + name.size() ? number : 0;
}

/// A value of /proc/<process>/status in bytes, such as "RssAnon:", and 0 when it has none.
unsigned long long BytesOf(const std::string& status, std::string_view name) {
    const size_t at = status.find(name);
    return at == std::string::npos ? 0 : std::strtoull(status.c_str() + at + name.size(), nullptr, 10) * 1024;
}

std::string StateOf(const fs::path& folder, const ProcessStat& own) {
    int all = 0, running = 0, disk = 0, stopped = 0;
    const auto count = [&](char state) { ++all, running += state == 'R', disk += state == 'D', stopped += state == 'T' || state == 't'; };
    if (own.threads <= 1) {
        count(own.state);
    } else {
        std::error_code problem;
        for (fs::directory_iterator each(folder / "task", problem); !problem && each != fs::directory_iterator(); each.increment(problem))
            if (ProcessStat thread; ReadStat(each->path(), thread)) count(thread.state);
    }
    if (all && stopped == all) return "suspended";
    std::string text;
    const auto add = [&](int number, const char* what) {
        if (number) text += std::format("{}{} {}", text.empty() ? "" : ", ", number, what);
    };
    add(running, "run"), add(disk, "wait for the disk");
    return text;
}

/// A descriptor of /proc/<process>. It stays the one of this process when another one gets its number later, and says nothing more
/// then. Below 0 when there is no such process.
int PlaceOf(pid_t process) { return open(FolderOf(process).c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC); }

/// The link to the folder where the process of a place is now. Empty when it ended.
std::string LinkToFolder(int place) {
    std::string link(PATH_MAX, '\0');
    const ssize_t size = readlinkat(place, "cwd", link.data(), link.size());
    link.resize(size > 0 ? static_cast<size_t>(size) : 0);
    return link;
}

bool IsThere(int place) { return !LinkToFolder(place).empty(); }

fs::path FolderAt(int place) {
    const fs::path folder = LinkToFolder(place);
    std::error_code problem;
    return fs::is_directory(folder, problem) ? folder : fs::path(); // one that was deleted is not there
}

/// The pointer of FolderOfShell holds a place: one more than its number, so that null is none.
void* Kept(int place) { return reinterpret_cast<void*>(static_cast<intptr_t>(place) + 1); }
int PlaceIn(void* kept) { return static_cast<int>(reinterpret_cast<intptr_t>(kept)) - 1; }

} // namespace

bool ReadStat(const fs::path& folder, ProcessStat& stat) {
    const std::string text = ReadFile(folder / "stat");
    // The name is between parentheses, and can have spaces and parentheses of its own.
    const size_t open = text.find('('), close = text.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close < open) return false;
    stat.name = text.substr(open + 1, close - open - 1);
    std::istringstream rest(text.substr(close + 1));
    std::string skipped;
    unsigned long long user = 0, system = 0, childUser = 0, childSystem = 0;
    rest >> stat.state >> stat.parent;
    for (int field = 5; field < 14; ++field) rest >> skipped;
    rest >> user >> system >> childUser >> childSystem >> skipped >> skipped >> stat.threads >> skipped >> stat.started;
    const double second = static_cast<double>(sysconf(_SC_CLK_TCK));
    stat.worked = static_cast<double>(user + system) / second;
    stat.workedByChildren = static_cast<double>(childUser + childSystem) / second;
    return static_cast<bool>(rest);
}

std::vector<pid_t> AllProcesses() {
    std::vector<pid_t> all;
    std::error_code problem;
    for (fs::directory_iterator each("/proc", problem); !problem && each != fs::directory_iterator(); each.increment(problem))
        if (const pid_t process = NumberIn(each->path())) all.push_back(process);
    return all;
}

fs::path ExeOf(pid_t process) {
    std::error_code problem;
    std::string program = fs::read_symlink(FolderOf(process) / "exe", problem).string();
    if (problem) return {};
    constexpr std::string_view kGone = " (deleted)";
    if (program.ends_with(kGone)) program.resize(program.size() - kGone.size());
    return program;
}

std::vector<std::string> ArgumentsOfProcess(pid_t process) {
    const std::string all = ReadFile(FolderOf(process) / "cmdline");
    std::vector<std::string> arguments;
    for (size_t from = 0, end = 0; from < all.size(); from = end + 1) {
        end = std::min(all.find('\0', from), all.size());
        arguments.push_back(all.substr(from, end - from));
    }
    return arguments;
}

FolderOfShell::~FolderOfShell() {
    if (m_child) close(PlaceIn(m_child));
}

fs::path FolderOfShell::Read(unsigned long shell, bool ofChild) {
    if (!shell) return {};
    const auto process = static_cast<pid_t>(shell);
    if (!ofChild) {
        const int place = PlaceOf(process);
        if (place < 0) return {};
        fs::path folder = FolderAt(place);
        close(place);
        return folder;
    }
    if (m_child && !IsThere(PlaceIn(m_child))) close(PlaceIn(std::exchange(m_child, nullptr)));
    if (!m_child) {
        ProcessStat own, other;
        if (!ReadStat(FolderOf(process), own)) return {};
        for (const pid_t each : AllProcesses()) {
            if (!ReadStat(FolderOf(each), other) || other.parent != process || other.name != own.name || other.state == 'Z') continue;
            if (const int place = PlaceOf(each); place >= 0) m_child = Kept(place);
            break;
        }
    }
    return m_child ? FolderAt(PlaceIn(m_child)) : fs::path();
}

std::string Utf8(std::wstring_view text) {
    std::string result;
    for (const wchar_t letter : text) {
        const auto code = static_cast<uint32_t>(letter); // a wchar_t has 4 bytes here. NOLINT(bugprone-signed-char-misuse)
        // A byte that was not UTF-8 travels as one of these, and comes back as it was.
        if (code >= 0xDC80 && code <= 0xDCFF) result += static_cast<char>(code - 0xDC00);
        else if (code < 0x80) result += static_cast<char>(code);
        else if (code < 0x800) result += {static_cast<char>(0xC0 | code >> 6), static_cast<char>(0x80 | (code & 63))};
        else if (code < 0x10000) result += {static_cast<char>(0xE0 | code >> 12), static_cast<char>(0x80 | (code >> 6 & 63)), static_cast<char>(0x80 | (code & 63))};
        else result += {static_cast<char>(0xF0 | code >> 18), static_cast<char>(0x80 | (code >> 12 & 63)), static_cast<char>(0x80 | (code >> 6 & 63)), static_cast<char>(0x80 | (code & 63))};
    }
    return result;
}

std::vector<Program> ReadPrograms() {
    std::vector<Program> programs;
    for (const pid_t process : AllProcesses()) {
        const fs::path folder = FolderOf(process);
        ProcessStat stat;
        if (!ReadStat(folder, stat) || stat.state == 'Z') continue;
        std::string name = stat.name;
        if (name.size() == kLongestShortName)
            if (const std::vector<std::string> arguments = ArgumentsOfProcess(process); !arguments.empty())
                if (const std::string whole = fs::path(arguments.front()).filename().string(); whole.starts_with(name)) name = whole;
        const std::string status = ReadFile(folder / "status");
        // The memory that is its own, in the computer or moved to the disk: the closest to what Windows promised to it.
        programs.push_back({static_cast<unsigned long>(process), static_cast<unsigned long>(stat.parent), name, stat.worked, BytesOf(status, "RssAnon:") + BytesOf(status, "VmSwap:"), stat.threads, StateOf(folder, stat), stat.started});
    }
    return programs;
}

std::string CommandOf(void* process) {
    std::string line;
    for (const std::string& argument : ArgumentsOfProcess(static_cast<pid_t>(reinterpret_cast<intptr_t>(process)))) {
        if (!line.empty()) line += ' ';
        const bool isQuoted = argument.empty() || argument.find_first_of(" \t\n") != std::string::npos;
        line += isQuoted ? '"' + argument + '"' : argument;
    }
    return line;
}

float WorkOfThread() {
    timespec used{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &used);
    return static_cast<float>(used.tv_sec) * 1e3f + static_cast<float>(used.tv_nsec) / 1e6f;
}

unsigned long ParentOf(void* process) {
    ProcessStat stat;
    return ReadStat(FolderOf(static_cast<pid_t>(reinterpret_cast<intptr_t>(process))), stat) ? static_cast<unsigned long>(stat.parent) : 0;
}

} // namespace next
