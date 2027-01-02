#if !defined(_WIN32)

#include "platform/crash_report.h"
#include "platform/files.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

std::mutex g_logMutex;
fs::path g_logFile;
std::ofstream g_logStream;
fs::path g_crashFolder;
fs::path g_reopenFolder;
std::vector<std::string> g_reopenArgs;

std::string TimestampNow() {
    using clock = std::chrono::system_clock;
    const auto now = clock::now();
    const auto t = clock::to_time_t(now);
    struct tm local{};
    ::localtime_r(&t, &local);
    return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}:{:02d}",
                       local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                       local.tm_hour, local.tm_min, local.tm_sec);
}

std::string FileStampNow() {
    using clock = std::chrono::system_clock;
    const auto now = clock::now();
    const auto t = clock::to_time_t(now);
    struct tm local{};
    ::localtime_r(&t, &local);
    return std::format("{:04d}{:02d}{:02d}_{:02d}{:02d}{:02d}",
                       local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                       local.tm_hour, local.tm_min, local.tm_sec);
}

} // namespace

void StartCrashReports(const fs::path& folder, bool /*quiet*/) {
    std::lock_guard lock(g_logMutex);
    g_crashFolder = folder;
    std::error_code ec;
    fs::create_directories(folder / "logs", ec);
    g_logFile = folder / "logs" / std::format("editor_{}_{}.log", FileStampNow(), ::getpid());
    g_logStream.open(g_logFile, std::ios::out | std::ios::app);
}

void OpenAgainAfterCrash(const fs::path& folder, const std::vector<std::string>& carried) {
    std::lock_guard lock(g_logMutex);
    g_reopenFolder = folder;
    g_reopenArgs = carried;
}

void KeepNewestLogs(const fs::path& folder, int count) {
    if (count < 0) return;
    std::error_code ec;
    const fs::path logs = folder / "logs";
    if (!fs::is_directory(logs, ec)) return;
    std::vector<fs::directory_entry> entries;
    for (const auto& entry : fs::directory_iterator(logs, ec)) {
        if (entry.is_regular_file(ec) && entry.path().extension() == ".log") {
            entries.push_back(entry);
        }
    }
    std::ranges::sort(entries, [](const auto& a, const auto& b) {
        return a.path().filename().string() > b.path().filename().string();
    });
    for (size_t i = static_cast<size_t>(count); i < entries.size(); ++i) {
        fs::remove(entries[i].path(), ec);
    }
}

void ClearInCrash(int /*place*/, void* /*data*/, std::size_t /*size*/) {}

void WriteLog(std::string_view level, std::string_view source, std::string_view text) {
    std::lock_guard lock(g_logMutex);
    if (!g_logStream.is_open()) return;
    g_logStream << TimestampNow() << " [" << level << "] " << source << ": " << text << '\n';
    g_logStream.flush();
}

bool StartHangReport(unsigned long thread, int seconds) {
    if (seconds <= 0) return false;
    std::lock_guard lock(g_logMutex);
    if (g_crashFolder.empty()) return false;
    const fs::path folder = g_crashFolder;
    const fs::path log = g_logFile;
    std::thread([folder, log, thread, seconds] {
        std::this_thread::sleep_for(std::chrono::seconds(seconds));
        std::error_code ec;
        fs::create_directories(folder, ec);
        const fs::path out = folder / ("hang_" + FileStampNow() + ".txt");
        std::ofstream f(out, std::ios::binary | std::ios::trunc);
        if (!f.is_open()) return;
        f << "NextEditor Linux Hang Report\n"
          << "Time: " << TimestampNow() << "\n"
          << "Thread: " << thread << "\n"
          << "PID: " << ::getpid() << "\n";
        if (std::ifstream status("/proc/self/status"); status.is_open()) {
            f << "\n--- /proc/self/status ---\n" << status.rdbuf();
        }
        if (!log.empty()) {
            if (std::ifstream l(log, std::ios::binary); l.is_open()) {
                std::ostringstream ss;
                ss << l.rdbuf();
                const std::string text = ss.str();
                const size_t from = text.size() > 8192 ? text.size() - 8192 : 0;
                f << "\n--- log tail ---\n" << text.substr(from) << "\n";
            }
        }
    }).detach();
    return true;
}

void HangOnPurpose(int seconds) {
    if (seconds > 0) std::this_thread::sleep_for(std::chrono::seconds(seconds));
}

void CrashOnPurpose(std::string_view kind) {
    if (kind == "abort") std::abort();
}

int WriteCrashReport(const std::string& request, const fs::path& log, const fs::path& /*opened*/, const std::vector<std::string>& /*carried*/) {
    std::error_code ec;
    if (!g_crashFolder.empty()) fs::create_directories(g_crashFolder, ec);
    const fs::path out = g_crashFolder.empty() ? fs::path("crash_" + FileStampNow() + ".txt") : g_crashFolder / ("crash_" + FileStampNow() + ".txt");
    std::ofstream f(out, std::ios::binary | std::ios::trunc);
    if (!f.is_open()) return 1;
    f << "NextEditor Linux Crash Report\nTime: " << TimestampNow() << "\nRequest: " << request << "\nPID: " << ::getpid() << "\n";
    if (!log.empty()) {
        if (std::ifstream l(log, std::ios::binary); l.is_open()) f << "\n--- log ---\n" << l.rdbuf();
    }
    return 0;
}

int WriteHangReport(const std::string& request, const fs::path& log) {
    return WriteCrashReport(request, log, {}, {});
}

std::optional<CrashSummary> ReadCrashSummary(const fs::path& folder) {
    const fs::path report = folder / "crash.txt";
    if (!fs::exists(report)) return std::nullopt;
    const std::string text = ReadFile(report);
    if (text.empty()) return std::nullopt;
    CrashSummary summary;
    summary.folder = folder;
    std::istringstream in(text);
    std::getline(in, summary.what);
    std::getline(in, summary.where);
    return summary;
}

} // namespace next

#endif
