#if !defined(_WIN32)

#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/look_back.h"
#include "platform/recorder.h"
#include "platform/reports.h"
#include "platform/windows_log.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <format>
#include <fstream>
#include <mutex>
#include <sstream>
#include <thread>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;
constexpr size_t kMaxRecorderLines = 2000;
constexpr size_t kEndLogLines = 60;

std::string FileStamp() {
    std::string stamp = TimeText();
    for (char& c : stamp) {
        if (c == ':' || c == ' ') c = '-';
        if (c == '.') break;
    }
    if (const size_t dot = stamp.find('.'); dot != std::string::npos) stamp.resize(dot);
    return stamp;
}

} // namespace

struct Recorder::State {
    fs::path file;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<std::string> lines;
    bool closing = false;
    bool keepFile = false;
    Pace pace{};
    std::thread writer;

    void Flush() const {
        if (file.empty()) return;
        std::string content;
        for (const auto& line : lines) {
            content += line;
            content.push_back('\n');
        }
        WriteWhole(file, content);
    }
};

Recorder::Recorder() = default;
Recorder::~Recorder() { Close(false); }

void Recorder::Open(const fs::path& reports, const std::string& window, const Pace& pace, void* /*agents*/, void* /*own*/) {
    Close(false);
    auto state = std::make_shared<State>();
    state->pace = pace;
    const fs::path folder = RecorderFolder(reports);
    std::error_code ec;
    fs::create_directories(folder, ec);
    state->file = folder / std::format("window_{}_{}.txt", FileStamp(), ::getpid());
    state->lines.push_back(std::format("{}  start  {}", TimeText(), window));
    state->Flush();
    state->writer = std::thread([state] { Run(state); });
    m_state = std::move(state);
}

void Recorder::Run(const std::shared_ptr<State>& state) {
    const auto wait = std::chrono::duration<double>(std::max(1.0, state->pace.line));
    for (;;) {
        {
            std::unique_lock lock(state->mutex);
            if (state->cv.wait_for(lock, wait, [&] { return state->closing; })) {
                state->Flush();
                return;
            }
            state->Flush();
        }
    }
}

void Recorder::Try(const std::shared_ptr<State>&) {}

void Recorder::Write(std::string_view kind, std::string_view text) {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    if (m_state->closing) return;
    m_state->lines.push_back(std::format("{}  {}  {}", TimeText(), kind, text));
    while (m_state->lines.size() > kMaxRecorderLines) m_state->lines.pop_front();
}

void Recorder::Close(bool keepsFile) {
    if (!m_state) return;
    auto state = std::move(m_state);
    {
        const std::scoped_lock lock(state->mutex);
        state->lines.push_back(std::format("{}  {}  {}", TimeText(), kCloseLine, kClosedWell));
        state->closing = true;
        state->keepFile = keepsFile;
    }
    state->cv.notify_all();
    if (state->writer.joinable()) state->writer.join();
    if (!keepsFile && !state->file.empty()) {
        std::error_code ec;
        fs::remove(state->file, ec);
    }
}

fs::path RecorderFolder(const fs::path& reports) { return reports / "recorder"; }

std::vector<std::string> ReadRecorder(const fs::path& file) {
    std::vector<std::string> out;
    const std::string content = ReadFile(file);
    std::istringstream in(content);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) out.push_back(std::move(line));
    }
    return out;
}

std::map<unsigned long, std::string> CommandsOpen(const std::vector<std::string>& lines) {
    std::map<unsigned long, std::string> open;
    for (const auto& line : lines) {
        if (line.size() <= kKindAt) continue;
        const std::string_view rest = std::string_view(line).substr(kKindAt);
        if (rest.starts_with("start ")) {
            const size_t sp = rest.find(' ', 6);
            if (sp != std::string_view::npos) {
                const unsigned long pid = std::strtoul(std::string(rest.substr(6, sp - 6)).c_str(), nullptr, 10);
                if (pid > 0) open[pid] = line;
            }
        } else if (rest.starts_with("end ")) {
            const unsigned long pid = std::strtoul(std::string(rest.substr(4)).c_str(), nullptr, 10);
            if (pid > 0) open.erase(pid);
        }
    }
    return open;
}

fs::path ReportFolder(const fs::path& reports, unsigned long process, const std::string& time) {
    std::string stamp = time;
    for (char& c : stamp) if (c == ':' || c == ' ') c = '-';
    if (const size_t dot = stamp.find('.'); dot != std::string::npos) stamp.resize(dot);
    return reports / "crashes" / std::format("{}_{}", stamp, process);
}

unsigned long ProcessOf(std::string_view name) {
    const size_t us = name.rfind('_');
    if (us == std::string_view::npos) return 0;
    return std::strtoul(std::string(name.substr(us + 1)).c_str(), nullptr, 10);
}

bool IsPlain(const fs::path& path, bool isFolder) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(path, ec);
    if (ec) return false;
    return isFolder ? st.type() == fs::file_type::directory : st.type() == fs::file_type::regular;
}

std::vector<fs::path> In(const fs::path& folder) {
    std::vector<fs::path> out;
    if (!IsPlain(folder, true)) return out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(folder, ec)) out.push_back(entry.path());
    return out;
}

std::vector<CrashSummary> ListReports(const fs::path& reports) {
    std::vector<CrashSummary> out;
    const fs::path crashes = reports / "crashes";
    if (!IsPlain(crashes, true)) return out;
    auto entries = In(crashes);
    std::ranges::sort(entries, [](const fs::path& a, const fs::path& b) {
        return a.filename().string() > b.filename().string();
    });
    for (const auto& dir : entries) {
        if (!IsPlain(dir, true)) continue;
        if (auto summary = ReadCrashSummary(dir)) out.push_back(std::move(*summary));
    }
    return out;
}

void KeepNewestReports(const fs::path& reports) {
    const fs::path crashes = reports / "crashes";
    if (!IsPlain(crashes, true)) return;
    std::vector<fs::path> entries;
    for (const auto& dir : In(crashes)) {
        if (IsPlain(dir, true) && ProcessOf(PathText(dir.filename())) > 0) entries.push_back(dir);
    }
    std::ranges::sort(entries, [](const fs::path& a, const fs::path& b) {
        return a.filename().string() > b.filename().string();
    });
    std::error_code ec;
    for (size_t i = kMostReports; i < entries.size(); ++i) {
        fs::remove_all(entries[i], ec);
    }
}

unsigned long ProcessOfRecorder(const fs::path& file) {
    return ProcessOf(PathText(file.stem()));
}

std::vector<std::string> LinesOfWindow(const fs::path& reports, unsigned long process) {
    for (const auto& file : In(RecorderFolder(reports))) {
        if (ProcessOfRecorder(file) == process) return ReadRecorder(file);
    }
    return {};
}

std::string TextOfRecorder(const std::vector<std::string>& lines) {
    std::string out;
    const size_t start = lines.size() > kEndLogLines ? lines.size() - kEndLogLines : 0;
    for (size_t i = start; i < lines.size(); ++i) {
        out += lines[i];
        out.push_back('\n');
    }
    return out;
}

void CopyRecorder(const fs::path& folder, unsigned long process, const std::vector<std::string>& lines) {
    std::string content;
    for (const auto& line : lines) {
        content += line;
        content.push_back('\n');
    }
    WriteWhole(folder / std::format("recorder_{}.txt", process), content);
}

std::string EndOfLog(const fs::path& log) {
    const auto lines = ReadRecorder(log);
    if (lines.empty()) return {};
    return "## End of log\n" + TextOfRecorder(lines);
}

void CopyLog(const fs::path& folder, const fs::path& log) {
    std::error_code ec;
    if (fs::exists(log, ec)) fs::copy_file(log, folder / "editor.log", fs::copy_options::overwrite_existing, ec);
}

std::vector<CrashSummary> LookBack(const fs::path& reports, const std::optional<fs::path>& /*log*/) {
    std::vector<CrashSummary> found;
    const fs::path folder = RecorderFolder(reports);
    if (!IsPlain(folder, true)) return found;
    std::error_code ec;
    for (const auto& file : In(folder)) {
        if (!IsPlain(file, false) || file.extension() != ".txt") continue;
        const unsigned long pid = ProcessOfRecorder(file);
        if (pid == 0 || pid == static_cast<unsigned long>(::getpid())) continue;
        const auto lines = ReadRecorder(file);
        const bool closedWell = !lines.empty() && lines.back().find(kClosedWell) != std::string::npos;
        if (!closedWell && !lines.empty()) {
            const fs::path crashDir = ReportFolder(reports, pid, TimeText());
            fs::create_directories(crashDir, ec);
            const std::string report = std::format("Previous window (process {}) ended without closing\n", pid) + TextOfRecorder(lines);
            WriteWhole(crashDir / "crash.txt", report);
            CopyRecorder(crashDir, pid, lines);
            found.push_back({crashDir, "A previous window ended without closing", "", false});
        }
        fs::remove(file, ec);
    }
    KeepNewestReports(reports);
    return found;
}

} // namespace next

#endif
