#pragma once
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// Starts the log of this session and the watch for crashes. Everything stays inside `folder`:
///
///   logs/editor_<date>_<process>.log       one line for each thing that happened, written at once
///   crashes/<date>_<process>/crash.txt     what broke, where in the code, what was running, and the end of the log
///   crashes/<date>_<process>/crash.dmp     for a debugger: the calls of each thread, and none of its texts
///   crashes/<date>_<process>/editor.log    the whole log of the session
///   crashes/<date>_<process>/recorder_<process>.txt   what the recorder of the window had
///
/// What looks like a password or a key is taken out of all of them (platform/secrets.h). The newest 20 reports stay.
/// Another process writes the report, because the memory of the one that broke cannot be trusted. Nothing is sent.
/// `quiet` leaves out the question that offers to open the editor again.
void StartCrashReports(const std::filesystem::path& folder, bool quiet);

/// Folder that the editor opens again after a crash, and the arguments that it gets then too.
void OpenAgainAfterCrash(const std::filesystem::path& folder, const std::vector<std::string>& carried);

/// Deletes the oldest logs of `folder`.
void KeepNewestLogs(const std::filesystem::path& folder, int count);

/// Memory that a report must never have, such as a passphrase while the person types it. A crash clears it first. There are three
/// places: 0 for what is typed, 1 for the field of ImGui, 2 for the values of an MCP server. Null empties one. From the thread of the window.
void ClearInCrash(int place, void* data, std::size_t size);

/// Adds a line to the log of the session. Works from any thread, and does nothing before StartCrashReports.
void WriteLog(std::string_view level, std::string_view source, std::string_view text);

/// Starts the process that writes the report of a window whose thread does not answer. Uses no memory of the heap. This process
/// goes on meanwhile and after it. Returns if it started.
bool StartHangReport(unsigned long thread, int seconds);
/// Holds this thread for so long, to check that report.
void HangOnPurpose(int seconds);

/// Breaks the editor for real, to check the report: "memory", "exception", "stack" or "abort".
void CrashOnPurpose(std::string_view kind);

/// The process that writes the report. All of it comes from the editor that broke, which starts this program with
/// --crash-report <request> --log <log> <folder that was open, or ""> <arguments of the editor that opens again>.
/// Ends with kStaysClosed when the person does not want the editor open again.
inline constexpr int kStaysClosed = 3;
int WriteCrashReport(const std::string& request, const std::filesystem::path& log, const std::filesystem::path& opened, const std::vector<std::string>& carried);

/// The process of StartHangReport: --hang-report "<process> <thread> <seconds>" --log <log>. It ends nothing.
int WriteHangReport(const std::string& request, const std::filesystem::path& log);

/// The first lines of a report, to show when the editor opens again.
struct CrashSummary {
    std::filesystem::path folder;
    std::string what;
    std::string where;
    /// Nothing that the person has to be told: another program ended the editor, such as the Task Manager.
    bool isQuiet = false;
};
std::optional<CrashSummary> ReadCrashSummary(const std::filesystem::path& folder);

} // namespace next
