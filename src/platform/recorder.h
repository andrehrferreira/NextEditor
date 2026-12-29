#pragma once
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// Writes down what the computer and the agents do, for the case that all stops at once: a line each few seconds and one for each
/// command that starts or ends. The file has a fixed size, where the newest lines take the place of the oldest, and each line is on
/// the disk before the next one. A window that closes takes its file away, so one that is left tells of a window that did not:
///
///   recorder/window_<date>_<process>.txt
///
/// It has a thread of its own, which also goes on while the window or the disk stands still. While agents work, it also tries now and
/// then how long Windows and Git Bash take to start a small program.
class Recorder {
public:
    Recorder();
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    /// Seconds between two lines about the computer, and between two tries of a program.
    struct Pace {
        double line = 5, probe = 60;
    };
    /// Begins, with a first line that says what window this is. `agents` is the job with the programs of the agents of all the
    /// windows and `own` the one with those of this window, whose commands are written down.
    void Open(const std::filesystem::path& reports, const std::string& window, const Pace& pace, void* agents, void* own);
    /// Adds a line. From any thread, and never waits.
    void Write(std::string_view kind, std::string_view text);
    /// Ends it. The file stays when Windows closes the window, because the computer can still go off in the wrong way.
    void Close(bool keepsFile);

private:
    struct State;
    static void Run(const std::shared_ptr<State>& state);
    static void Try(const std::shared_ptr<State>& state);
    std::shared_ptr<State> m_state;
};

/// The folder of the files, in the one of the reports.
std::filesystem::path RecorderFolder(const std::filesystem::path& reports);
/// The lines of a file, the oldest first. Each begins with its time, as TimeText writes it, and has its kind at kKindAt.
std::vector<std::string> ReadRecorder(const std::filesystem::path& file);
inline constexpr std::size_t kTimeSize = 23, kKindAt = 25;
/// End of the line of an agent that starts, whose own line with what was asked is never written.
inline constexpr std::string_view kAgentLine = "an agent";
/// Kinds of the lines of a window that stopped answering, and that came back.
inline constexpr std::string_view kHangLine = "hang", kBackLine = "back", kCloseLine = "closes";
/// Text of the last line of a window that closed as it should, whose file could not be deleted.
inline constexpr std::string_view kClosedWell = "the window closed";
/// Commands that started and did not end, by process, with the line of their start.
std::map<unsigned long, std::string> CommandsOpen(const std::vector<std::string>& lines);

} // namespace next
