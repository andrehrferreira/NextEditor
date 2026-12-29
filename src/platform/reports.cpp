#include "platform/reports.h"
#include "platform/files.h"
#include "platform/recorder.h"
#include "platform/secrets.h"
#include "platform/windows_log.h"
#include <algorithm>
#include <cstdlib>
#include <deque>
#include <format>
#include <fstream>
#include <functional>
#include <optional>
#include <windows.h>

namespace next {
namespace {

constexpr int kShownMinutes = 5;
constexpr std::size_t kMostLines = 300, kShownLog = 40, kShownCommands = 30, kLongestProcess = 10;
constexpr std::string_view kCopy = "recorder_", kText = ".txt";

bool IsNumber(std::string_view text) {
    return !text.empty() && text.size() <= kLongestProcess && std::ranges::all_of(text, [](char letter) { return letter >= '0' && letter <= '9'; });
}

/// The editor writes a file with this name in a report.
bool IsOurs(std::string_view name) {
    if (name == "crash.txt" || name == "crash.dmp" || name == "editor.log") return true;
    return name.size() > kCopy.size() + kText.size() && name.starts_with(kCopy) && name.ends_with(kText) && IsNumber(name.substr(kCopy.size(), name.size() - kCopy.size() - kText.size()));
}

/// The files of a report, when it is one, with nothing else in its folder.
std::optional<std::vector<std::filesystem::path>> FilesOf(const std::filesystem::path& folder) {
    if (!ProcessOf(PathText(folder.filename())) || !IsPlain(folder, true)) return {};
    std::vector<std::filesystem::path> files = In(folder);
    if (!std::ranges::all_of(files, [](const std::filesystem::path& file) { return IsOurs(PathText(file.filename())) && IsPlain(file, false); })) return {};
    return files;
}

} // namespace

std::filesystem::path ReportFolder(const std::filesystem::path& reports, unsigned long process, const std::string& time) {
    std::string name = time.substr(0, 19);
    std::ranges::replace(name, ' ', '_'), std::ranges::replace(name, ':', '-');
    return reports / "crashes" / std::format("{}_{}", name, process);
}

unsigned long ProcessOf(std::string_view name) {
    constexpr std::string_view kShape = "0000-00-00_00-00-00_";
    if (name.size() <= kShape.size() || !IsNumber(name.substr(kShape.size()))) return 0;
    if (!std::ranges::equal(kShape, name.substr(0, kShape.size()), [](char shape, char letter) { return shape == '0' ? letter >= '0' && letter <= '9' : letter == shape; })) return 0;
    return std::strtoul(std::string(name.substr(kShape.size())).c_str(), nullptr, 10);
}

bool IsPlain(const std::filesystem::path& path, bool isFolder) {
    const DWORD kind = GetFileAttributesW(path.c_str());
    return kind != INVALID_FILE_ATTRIBUTES && !(kind & FILE_ATTRIBUTE_REPARSE_POINT) && ((kind & FILE_ATTRIBUTE_DIRECTORY) != 0) == isFolder;
}

std::vector<std::filesystem::path> In(const std::filesystem::path& folder) {
    std::vector<std::filesystem::path> all;
    std::error_code ignored;
    if (!IsPlain(folder, true)) return all;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ignored)) all.push_back(entry.path());
    return all;
}

std::vector<CrashSummary> ListReports(const std::filesystem::path& reports) {
    std::vector<std::filesystem::path> folders = In(reports / "crashes");
    std::erase_if(folders, [](const std::filesystem::path& folder) { return !ProcessOf(PathText(folder.filename())) || !IsPlain(folder, true); });
    std::ranges::sort(folders, std::greater{}); // the names begin with the date
    std::vector<CrashSummary> all;
    for (const std::filesystem::path& folder : folders)
        if (std::optional<CrashSummary> summary = ReadCrashSummary(folder)) all.push_back(std::move(*summary));
    return all;
}

void KeepNewestReports(const std::filesystem::path& reports, std::size_t count, unsigned long long bytes) {
    std::error_code ignored;
    if (!IsPlain(reports, true)) return;
    std::vector<std::filesystem::path> folders = In(reports / "crashes");
    std::erase_if(folders, [](const std::filesystem::path& folder) { return !FilesOf(folder); });
    std::ranges::sort(folders, std::greater{});
    unsigned long long used = 0;
    for (std::size_t i = 0; i < folders.size(); ++i) {
        const std::vector<std::filesystem::path> files = FilesOf(folders[i]).value_or(std::vector<std::filesystem::path>());
        for (const std::filesystem::path& file : files)
            if (const auto size = std::filesystem::file_size(file, ignored); !ignored) used += size;
        if (i < count && (!i || used <= bytes)) continue;
        for (const std::filesystem::path& file : files) DeleteFileW(file.c_str());
        RemoveDirectoryW(folders[i].c_str()); // only an empty one
    }
}

std::vector<std::string> LinesOfWindow(const std::filesystem::path& reports, unsigned long process) {
    std::filesystem::path newest;
    for (const std::filesystem::path& file : In(RecorderFolder(reports)))
        if (ProcessOfRecorder(file) == process && file > newest) newest = file;
    return newest.empty() ? std::vector<std::string>() : ReadRecorder(newest);
}

unsigned long ProcessOfRecorder(const std::filesystem::path& file) {
    constexpr std::string_view kWindow = "window_";
    const std::string name = PathText(file.filename());
    if (!name.starts_with(kWindow) || !name.ends_with(kText)) return 0;
    return ProcessOf(std::string_view(name).substr(kWindow.size(), name.size() - kWindow.size() - kText.size()));
}

std::string TextOfRecorder(const std::vector<std::string>& lines) {
    if (lines.empty()) return "\nThe recorder has no lines\n";
    std::string text = "\nCommands that did not end\n";
    std::size_t shown = 0;
    for (const auto& [id, line] : CommandsOpen(lines))
        if (!line.ends_with(kAgentLine) && ++shown <= kShownCommands) text += "  " + line + "\n";
    if (!shown) text += "  none\n";
    const std::string from = TimeBefore(lines.back().substr(0, kTimeSize), kShownMinutes * 60);
    auto first = static_cast<std::size_t>(std::ranges::find_if(lines, [&](const std::string& line) { return line >= from; }) - lines.begin());
    first = std::max(first, lines.size() - std::min(lines.size(), kMostLines));
    text += std::format("\nThe last {} minutes of the recorder (all that it has is in {}<process>.txt)\n", kShownMinutes, kCopy);
    for (; first < lines.size(); ++first) text += "  " + lines[first] + "\n";
    return text;
}

void CopyRecorder(const std::filesystem::path& folder, unsigned long process, const std::vector<std::string>& lines) {
    if (lines.empty()) return;
    std::ofstream copy(folder / std::format("{}{}{}", kCopy, process, kText));
    for (const std::string& line : lines) copy << line << '\n';
}

std::string EndOfLog(const std::filesystem::path& log) {
    std::deque<std::string> lines;
    std::ifstream file(log);
    for (std::string line; std::getline(file, line);) {
        lines.push_back(std::move(line));
        if (lines.size() > kShownLog) lines.pop_front();
    }
    std::string text = "\nEnd of the log\n";
    for (const std::string& line : lines) text += "  " + HideSecrets(line) + "\n";
    return text;
}

void CopyLog(const std::filesystem::path& folder, const std::filesystem::path& log) {
    std::ifstream file(log);
    std::ofstream copy(folder / "editor.log");
    for (std::string line; std::getline(file, line);) copy << HideSecrets(line) << '\n';
}

} // namespace next
