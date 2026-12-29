#pragma once
#include "platform/crash_report.h"
#include <filesystem>
#include <optional>
#include <vector>

namespace next {

/// Looks for windows of the editor that ended without closing, from the files that their recorders left, and writes a report of what
/// happened and what was running, as crashes/<date>_<process>/crash.txt. When the computer went off, all its windows are in one
/// report. A shutdown of Windows is no crash. The report keeps what is known apart from what is only a guess. Returns the reports
/// that the person may not know, with those of windows that did not answer until something ended them. Also deletes old reports.
///
/// To call when a window opens, not on its thread: the log of Windows takes a second. `log` stands for it in the checks,
/// as a file or as an empty path for a log with nothing.
std::vector<CrashSummary> LookBack(const std::filesystem::path& reports, const std::optional<std::filesystem::path>& log);

} // namespace next
