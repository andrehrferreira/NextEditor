#pragma once
#include "platform/crash_report.h"
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace next {

// The folders crashes/<date>_<process>, one for each report, and what is in all of them. No text goes there with its secrets.

inline constexpr std::size_t kMostReports = 20;
inline constexpr unsigned long long kMostBytes = 200ULL << 20;

/// The folder of a report of now, or of another time of the recorder. It is not made.
std::filesystem::path ReportFolder(const std::filesystem::path& reports, unsigned long process, const std::string& time);
/// "2026-12-27_19-32-28_4321" gives the process at its end. 0 for a name of any other form.
unsigned long ProcessOf(std::string_view name);
/// A folder, or a file, that is really there and not a link to another place.
bool IsPlain(const std::filesystem::path& path, bool isFolder);
/// What is directly in a folder. Nothing when the folder is a link.
std::vector<std::filesystem::path> In(const std::filesystem::path& folder);

/// The reports that are there, the newest first.
std::vector<CrashSummary> ListReports(const std::filesystem::path& reports);
/// Deletes the oldest reports, so that at most this many stay, and at most this many bytes. The newest always stays. It deletes
/// only a folder that is named as the editor names a report and has nothing but the files that the editor writes there. A link,
/// or anything else that lies there, stays and does not count.
void KeepNewestReports(const std::filesystem::path& reports, std::size_t count = kMostReports, unsigned long long bytes = kMostBytes);

/// The process of a file recorder/window_<date>_<process>.txt, 0 for any other file.
unsigned long ProcessOfRecorder(const std::filesystem::path& file);
/// What the recorder of a window wrote, also while it writes. Empty when it has no file.
std::vector<std::string> LinesOfWindow(const std::filesystem::path& reports, unsigned long process);
/// Commands that did not end and the last minutes, from the lines of a recorder.
std::string TextOfRecorder(const std::vector<std::string>& lines);
/// Puts all the lines of a recorder in the folder of the report.
void CopyRecorder(const std::filesystem::path& folder, unsigned long process, const std::vector<std::string>& lines);
/// The last lines of a log, with a title.
std::string EndOfLog(const std::filesystem::path& log);
/// Puts all of a log in the folder of the report, as editor.log.
void CopyLog(const std::filesystem::path& folder, const std::filesystem::path& log);

} // namespace next
