#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// What the log of Windows says about the computer going off, its devices, and programs that crashed or stopped answering.
struct WindowsEvent {
    /// Local time, "2026-12-27 19:02:39.120", which sorts as text.
    std::string time;
    /// Such as "Microsoft-Windows-Kernel-Power".
    std::string source;
    unsigned long id = 0;
    std::string text;
};

/// The events from this local time until now, the oldest first. Only reads. Not on the thread of the window: it can take a second.
std::vector<WindowsEvent> ReadWindowsLog(const std::string& from);
/// The same from a text that stands for the log of Windows in the checks, one event in each line: time, source, id and text, with
/// a tab between them.
std::vector<WindowsEvent> ParseWindowsLog(std::string_view text, const std::string& from);

/// The time now, in the form of the events and of the recorder.
std::string TimeText();
/// The same, this many seconds before a time, or after it when they are below 0. Empty when it is not a time.
std::string TimeBefore(const std::string& time, int seconds);

} // namespace next
