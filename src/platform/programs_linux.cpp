#if !defined(_WIN32)

#include "platform/programs.h"
#include "platform/process.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <signal.h>
#include <sstream>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

std::string ReadSmallFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool AllDigits(std::string_view s) {
    return !s.empty() && std::ranges::all_of(s, [](unsigned char c) { return std::isdigit(c) != 0; });
}

} // namespace

std::vector<Program> ReadPrograms() {
    std::vector<Program> out;
    std::error_code ec;
    const long ticksPerSec = ::sysconf(_SC_CLK_TCK);
    const long pageSize = ::sysconf(_SC_PAGESIZE);

    for (const auto& entry : fs::directory_iterator("/proc", ec)) {
        const std::string name = entry.path().filename().string();
        if (!AllDigits(name)) continue;

        const std::string stat = ReadSmallFile(entry.path() / "stat");
        const size_t openParen = stat.find('(');
        const size_t closeParen = stat.rfind(')');
        if (openParen == std::string::npos || closeParen == std::string::npos || closeParen <= openParen) continue;

        Program prog;
        prog.id = std::strtoul(name.c_str(), nullptr, 10);
        prog.name = stat.substr(openParen + 1, closeParen - openParen - 1);

        std::istringstream rest(stat.substr(closeParen + 2));
        char state = '?';
        unsigned long ppid = 0, pgrp = 0, session = 0, tty = 0, tpgid = 0, flags = 0;
        unsigned long long minflt = 0, cminflt = 0, majflt = 0, cmajflt = 0, utime = 0, stime = 0;
        long long cutime = 0, cstime = 0, priority = 0, nice = 0, numThreads = 0, itrealvalue = 0;
        unsigned long long starttime = 0, vsize = 0;
        long long rss = 0;
        rest >> state >> ppid >> pgrp >> session >> tty >> tpgid >> flags
             >> minflt >> cminflt >> majflt >> cmajflt >> utime >> stime
             >> cutime >> cstime >> priority >> nice >> numThreads >> itrealvalue
             >> starttime >> vsize >> rss;
        prog.parent = ppid;
        prog.threads = numThreads > 0 ? static_cast<unsigned long>(numThreads) : 0;
        prog.born = starttime;
        if (ticksPerSec > 0) prog.worked = static_cast<double>(utime + stime) / static_cast<double>(ticksPerSec);
        if (rss > 0 && pageSize > 0) prog.memory = static_cast<unsigned long long>(rss) * static_cast<unsigned long long>(pageSize);
        out.push_back(std::move(prog));
    }
    return out;
}

std::string CommandOf(void* process) {
    if (!process) return {};
    const auto pid = static_cast<unsigned long>(reinterpret_cast<intptr_t>(process));
    std::string raw = ReadSmallFile(fs::path("/proc") / std::to_string(pid) / "cmdline");
    for (char& c : raw) if (c == '\0') c = ' ';
    while (!raw.empty() && raw.back() == ' ') raw.pop_back();
    return raw;
}

unsigned long ParentOf(void* process) {
    if (!process) return 0;
    const auto pid = static_cast<unsigned long>(reinterpret_cast<intptr_t>(process));
    const std::string stat = ReadSmallFile(fs::path("/proc") / std::to_string(pid) / "stat");
    const size_t closeParen = stat.rfind(')');
    if (closeParen == std::string::npos || closeParen + 2 >= stat.size()) return 0;
    std::istringstream rest(stat.substr(closeParen + 2));
    char state = '?';
    unsigned long ppid = 0;
    rest >> state >> ppid;
    return ppid;
}

std::set<unsigned long> ProgramsIn(void* /*job*/) { return {}; }
int ProgramCountIn(void* /*job*/) { return 0; }

FolderOfShell::~FolderOfShell() = default;

fs::path FolderOfShell::Read(unsigned long shell, bool /*ofChild*/) {
    if (shell == 0) return {};
    std::error_code ec;
    const fs::path cwd = fs::read_symlink(fs::path("/proc") / std::to_string(shell) / "cwd", ec);
    return ec ? fs::path{} : cwd;
}

double SecondsToRun(const fs::path& program, const std::vector<std::string>& arguments, double longest) {
    const auto start = std::chrono::steady_clock::now();
    const std::string progStr = program.string();
    const pid_t pid = ::fork();
    if (pid < 0) return -1.0;
    if (pid == 0) {
        std::vector<char*> argv;
        argv.push_back(const_cast<char*>(progStr.c_str()));
        for (const auto& a : arguments) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        ::execv(progStr.c_str(), argv.data());
        _exit(127);
    }
    int status = 0;
    for (;;) {
        const pid_t r = ::waitpid(pid, &status, WNOHANG);
        const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
        if (r == pid) return elapsed;
        if (r < 0 && errno != EINTR) return -1.0;
        if (elapsed >= longest) {
            ::kill(pid, SIGKILL);
            ::waitpid(pid, &status, 0);
            return longest;
        }
        ::usleep(5000);
    }
}

float WorkOfThread() {
    struct timespec ts{};
    if (::clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts) != 0) return 0.0f;
    return static_cast<float>(ts.tv_sec) * 1000.0f + static_cast<float>(ts.tv_nsec) / 1'000'000.0f;
}

std::string Utf8(std::wstring_view text) {
    std::string out;
    out.reserve(text.size());
    for (wchar_t w : text) {
        const auto ch = static_cast<uint32_t>(w);
        if (ch < 0x80) out.push_back(static_cast<char>(ch));
        else if (ch < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (ch >> 6)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else if (ch < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (ch >> 12)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (ch >> 18)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }
    return out;
}

std::string OneLine(std::string text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '\r' || c == '\n' || c == '\t') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

} // namespace next

#endif
