#include "platform/look_back.h"
#include "platform/crash_codes.h"
#include "platform/files.h"
#include "platform/recorder.h"
#include "platform/reports.h"
#include "platform/secrets.h"
#include "platform/windows_log.h"
#include <algorithm>
#include <cstdlib>
#include <format>
#include <optional>
#include <string>
#include <windows.h>

namespace next {
namespace {

constexpr int kEventMinutes = 60, kNearMinutes = 5, kUntilEnd = 30;
constexpr unsigned long kTurn = 20000; // milliseconds
constexpr double kFull = 90;           // percent

/// A window that did not close.
struct Lost {
    std::filesystem::path file;
    unsigned long process = 0;
    std::vector<std::string> lines;

    std::string Last() const { return lines.back().substr(0, kTimeSize); }
};

/// A window has its file open while it lives, and then nobody else gets it alone.
bool IsLeft(const std::filesystem::path& file) {
    const HANDLE taken = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (taken == INVALID_HANDLE_VALUE) return false;
    CloseHandle(taken);
    return true;
}

std::vector<Lost> FindLost(const std::filesystem::path& reports) {
    std::vector<Lost> all;
    std::error_code ignored;
    for (const std::filesystem::path& file : In(RecorderFolder(reports))) {
        const unsigned long process = ProcessOfRecorder(file);
        if (!process || !IsPlain(file, false) || !IsLeft(file)) continue;
        Lost lost{file, process, ReadRecorder(file)};
        if (lost.lines.empty()) std::filesystem::remove(file, ignored); // it ended before its first line
        else all.push_back(std::move(lost));
    }
    std::ranges::sort(all, {}, &Lost::Last);
    return all;
}

/// The newest report that this window already has: it broke, or did not answer.
std::optional<CrashSummary> ReportOf(const std::filesystem::path& reports, const Lost& lost) {
    const std::filesystem::path first = ReportFolder(reports, lost.process, lost.lines.front());
    for (CrashSummary& each : ListReports(reports))
        if (ProcessOf(PathText(each.folder.filename())) == lost.process && each.folder >= first) return std::move(each);
    return {};
}

bool IsOfKind(const std::string& line, std::string_view kind) { return std::string_view(line).substr(kKindAt).starts_with(kind); }

/// The last thing that is known of the window is that it did not answer.
bool EndsInHang(const Lost& lost) {
    const auto last = std::ranges::find_if(lost.lines.rbegin(), lost.lines.rend(), [](const std::string& line) { return IsOfKind(line, kHangLine) || IsOfKind(line, kBackLine); });
    return last != lost.lines.rend() && IsOfKind(*last, kHangLine);
}

enum class End { Killed, Broke, WindowsEnded, PowerOff };

/// Why a window ended: the first thing after its last line for which the log of Windows has an answer, which `why` gets.
End EndOf(const Lost& lost, const std::vector<WindowsEvent>& events, const WindowsEvent*& why) {
    const std::string last = lost.Last();
    for (const WindowsEvent& each : events) {
        if (each.time < last) continue;
        why = &each;
        const auto is = [&](std::string_view source, unsigned long id) { return each.source == source && each.id == id; };
        if (is("Microsoft-Windows-Kernel-Power", 41) || is("EventLog", 6008) || each.source == "Microsoft-Windows-WER-SystemErrorReporting") return End::PowerOff;
        if (is("EventLog", 6006) || is("Microsoft-Windows-Winlogon", 7002)) return End::WindowsEnded;
        const bool isOfWindow = each.text.contains(std::format("0x{:X}", lost.process)) || each.text.contains(std::format("0x{:x}", lost.process));
        if (each.source.starts_with("Application ") && each.text.contains("nexteditor.exe") && isOfWindow) return End::Broke;
    }
    why = nullptr;
    return IsOfKind(lost.lines.back(), kCloseLine) ? End::WindowsEnded : End::Killed;
}

/// The same thing many times takes one line.
std::string ListOf(const std::vector<WindowsEvent>& events) {
    std::string text;
    for (std::size_t i = 0, next = 0; i < events.size(); i = next) {
        const WindowsEvent& first = events[i];
        for (next = i + 1; next < events.size() && events[next].source == first.source && events[next].id == first.id && events[next].text == first.text;) ++next;
        const std::string times = next - i > 1 ? std::format(" ({} times until {})", next - i, events[next - 1].time.substr(11, 8)) : "";
        text += std::format("  {}  {} {}{}  {}\n", first.time.substr(0, 19), first.source, first.id, times, HideSecrets(first.text));
    }
    return text.empty() ? "  nothing\n" : text;
}

/// The log of a window, empty when it is gone.
std::filesystem::path LogOf(const std::filesystem::path& reports, unsigned long process) {
    std::filesystem::path newest;
    constexpr std::string_view kStart = "editor_";
    for (const std::filesystem::path& file : In(reports / "logs"))
        if (const std::string name = PathText(file.stem()); name.starts_with(kStart) && ProcessOf(std::string_view(name).substr(kStart.size())) == process && file > newest) newest = file;
    return newest;
}

std::string Counted(std::size_t count, const char* what) { return std::format("{} {}{}", count, what, count == 1 ? "" : "s"); }

/// The number that follows this word in a line, -1 when it is not there.
double After(const std::string& line, std::string_view word) {
    const std::size_t at = line.find(word);
    return at == std::string::npos ? -1 : std::strtod(line.c_str() + at + word.size(), nullptr);
}

/// What the facts can mean. They never prove the cause, and the text says so.
std::string Guesses(const std::vector<const Lost*>& windows, const std::vector<WindowsEvent>& events, bool isPowerOff) {
    const std::string last = windows.back()->Last(), since = TimeBefore(last, kNearMinutes * 60);
    const std::string end = TimeBefore(last, -kUntilEnd); // Windows may still have written after the last line
    std::string text;
    const auto say = [&](const std::string& guess) { text += "  - " + guess + "\n"; };
    struct Kind {
        std::vector<std::string_view> sources;
        const char* what;
    };
    const Kind kinds[] = {{{"nvlddmkm", "amdkmdag", "igfx", "Display"}, "The driver of the graphics card had a problem"},
                          {{"disk", "Ntfs", "Microsoft-Windows-Ntfs", "storahci", "stornvme", "volmgr"}, "A disk, or its driver, had a problem"},
                          {{"Microsoft-Windows-WHEA-Logger"}, "The hardware told of an error"},
                          {{"Microsoft-Windows-Resource-Exhaustion-Detector"}, "Windows ran out of memory"}};
    for (const Kind& kind : kinds) {
        const auto is = [&](const WindowsEvent& each) { return each.time <= end && std::ranges::contains(kind.sources, std::string_view(each.source)); };
        if (const auto count = std::ranges::count_if(events, is); count) say(std::format("{} ({} in the hour before). It can be the cause.", kind.what, Counted(static_cast<std::size_t>(count), "event")));
    }
    double processor = 0, memory = 0, promised = 0;
    bool isLate = false, isSlowDisk = false, isUnanswered = false, isHung = false;
    for (const Lost* window : windows)
        for (const std::string& line : window->lines) {
            if (line < since) continue;
            if (IsOfKind(line, "pc")) processor = std::max(processor, After(line, "cpu ")), memory = std::max(memory, After(line, "memory ")), promised = std::max(promised, After(line, "promised "));
            isLate |= IsOfKind(line, "late"), isSlowDisk |= IsOfKind(line, "disk"), isHung |= IsOfKind(line, kHangLine);
            isUnanswered |= IsOfKind(line, "probe") && line.contains("DID NOT ANSWER");
        }
    if (memory >= kFull || promised >= kFull) say(std::format("The memory was almost full: {:.0f}% in use, {:.0f}% promised. It can be the cause.", memory, promised));
    if (processor >= kFull) say(std::format("The processors were busy, up to {:.0f}%. That alone makes a computer slow, and does not turn it off.", processor));
    if (isLate || isSlowDisk || isUnanswered || isHung) say(std::format("The computer stood still in part before the end:{}{}{}{}.", isLate ? " the recorder ran late," : "", isSlowDisk ? " the disk took long," : "", isUnanswered ? " a small program did not start in its time," : "", isHung ? " the window did not answer," : ""));
    if (const std::size_t extra = text.find(",."); extra != std::string::npos) text.erase(extra, 1);
    if (text.empty()) say("Nothing here points to a cause.");
    if (isPowerOff) say("A computer that hangs until somebody holds its button, one without power and one that turns itself off look the same here.");
    return text;
}

std::optional<CrashSummary> Write(const std::filesystem::path& reports, const std::vector<const Lost*>& windows, const std::string& what, const std::string& where, const std::vector<WindowsEvent>& events, bool isPowerOff) {
    const Lost& last = *windows.back();
    CrashSummary summary{ReportFolder(reports, last.process, last.Last()), what, where};
    std::size_t agents = 0, commands = 0;
    for (const Lost* each : windows)
        for (const auto& [id, line] : CommandsOpen(each->lines)) ++(line.ends_with(kAgentLine) ? agents : commands);
    std::string text = std::format("NextEditor, crash report\n\n{}{}\n{}{}\nWhen:    {}, the last sign of life\nRunning: {} of the editor, {}, {}\n", kWhat, what, kWhere, where, last.Last().substr(0, 19), Counted(windows.size(), "window"),
                                   Counted(agents, "agent"), Counted(commands, "command"));
    text += std::format("\nFacts: what Windows says, from {} on\n{}", TimeBefore(windows.front()->Last(), kEventMinutes * 60).substr(0, 16), ListOf(events));
    text += "\nGuesses: what it can mean\n" + Guesses(windows, events, isPowerOff);
    for (const Lost* each : windows) text += std::format("\n--- Window {}, until {} ---\n  {}\n", each->process, each->Last(), each->lines.front().substr(kKindAt)) + TextOfRecorder(each->lines) + EndOfLog(LogOf(reports, each->process));
    if (!WriteWhole(summary.folder / "crash.txt", text).empty()) return {};
    for (const Lost* each : windows) CopyRecorder(summary.folder, each->process, each->lines);
    CopyLog(summary.folder, LogOf(reports, last.process));
    return summary;
}

} // namespace

std::vector<CrashSummary> LookBack(const std::filesystem::path& reports, const std::optional<std::filesystem::path>& log) {
    std::vector<CrashSummary> found;
    std::error_code ignored;
    if (!IsPlain(RecorderFolder(reports), true)) return found;
    const FileTurn turn(RecorderFolder(reports) / "look", kTurn); // windows that open together would write the same report
    if (!turn.IsMine()) return found;
    KeepNewestReports(reports);
    const std::vector<Lost> lost = FindLost(reports);
    if (lost.empty()) return found;

    const std::string from = TimeBefore(lost.front().Last(), kEventMinutes * 60);
    const std::vector<WindowsEvent> events = log ? ParseWindowsLog(ReadFile(*log), from) : ReadWindowsLog(from);
    const auto finish = [&](const std::vector<const Lost*>& windows, const std::string& what, const std::string& where, bool isPowerOff) {
        std::optional<CrashSummary> summary = Write(reports, windows, what, where, events, isPowerOff);
        if (!summary) return false; // the disk may be full, and the next window tries again
        for (const Lost* each : windows) std::filesystem::remove(each->file, ignored);
        found.push_back(std::move(*summary));
        return true;
    };
    std::vector<const Lost*> off;
    std::string whatOff;
    for (const Lost& each : lost) {
        std::optional<CrashSummary> known = ReportOf(reports, each);
        const bool isClosed = IsOfKind(each.lines.back(), kCloseLine) && each.lines.back().ends_with(kClosedWell);
        if (isClosed || (known && !known->what.starts_with(kStopped))) {
            std::filesystem::remove(each.file, ignored); // nothing happened, or it told the person already
            continue;
        }
        const WindowsEvent* why = nullptr;
        const End end = EndOf(each, events, why);
        if (end == End::PowerOff) {
            off.push_back(&each);
            whatOff = why->source.contains("ErrorReporting") ? "Windows stopped with an error" : "The computer went off, or started again, without closing Windows";
        } else if (end == End::WindowsEnded) {
            std::filesystem::remove(each.file, ignored);
        } else if (known && EndsInHang(each)) {
            CopyRecorder(known->folder, each.process, each.lines); // with what came after the report
            std::filesystem::remove(each.file, ignored);
            known->what += ", and then something ended it";
            found.push_back(std::move(*known));
        } else if (end == End::Broke) {
            finish({&each}, "The editor broke, and could not write its own report", HideSecrets(why->text), false);
        } else if (finish({&each}, "The window ended without closing, and Windows says nothing about it: something ended its process", "The cause is not known", false)) {
            found.back().isQuiet = true;
        }
    }
    if (!off.empty()) finish(off, whatOff, "The cause is not known. The report has what Windows says, and guesses apart from it", true);
    KeepNewestReports(reports);
    return found;
}

} // namespace next
