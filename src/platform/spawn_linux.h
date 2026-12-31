#pragma once
#include <condition_variable>
#include <csignal>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <thread>
#include <vector>

namespace next {

/// How a program starts on Linux. It gets these three descriptors and no other one of the editor.
struct ChildStart {
    std::filesystem::path program;
    std::vector<std::string> arguments;
    /// The one of the editor when it is empty.
    std::filesystem::path folder;
    /// Those of the editor when there are none, else all of them, as NAME=value.
    std::vector<std::string> variables;
    /// -1 is /dev/null.
    int input = -1, output = -1, errors = -1;
    /// Sent to the program when the editor ends, however it ends. 0 sends nothing.
    int endSignal = SIGKILL;
    /// The input is a terminal, which becomes the one of the program.
    bool isTerminal = false;
    /// The program is not a child of the editor, and goes on when it ends.
    bool isApart = false;
    /// Runs before the program does, with the process that waits for it.
    std::function<void(pid_t)> hold;
};

/// The process, in a session of its own. One that is not apart leads it, and a group of processes with it. -1 when the program did not start, and errno says
/// why. A process that is not apart has to be waited for.
pid_t StartChild(const ChildStart& start);
/// Code with which a program ended, from what waitpid says. 128 and the signal for one that a signal ended.
unsigned long ExitCodeOf(int status);
/// Sends SIGKILL to the process, or to its whole group, and waits for it without holding the caller up.
void KillAndReap(pid_t process, bool withGroup);
/// Takes the code of a process that ended. False while it runs. Never waits.
bool Reap(pid_t process, unsigned long& code);
/// A pipe whose two ends close when a program starts.
bool OpenPipe(int& read, int& write);
void CloseDescriptor(int& descriptor);
void DoNotWait(int descriptor);
/// The variables as ChildProcess::Start takes them, NAME=value\0..., as one text for each.
std::vector<std::string> LinesOfVariables(const std::wstring& variables);

/// Text for a program that takes what it has not read yet from a thread of its own, so that the window never waits for it.
class PipeFeeder {
public:
    /// Takes the descriptor and closes it at the end.
    explicit PipeFeeder(int descriptor);
    ~PipeFeeder();
    PipeFeeder(const PipeFeeder&) = delete;
    PipeFeeder& operator=(const PipeFeeder&) = delete;
    void Write(std::string_view text);
    /// Bytes that the program did not take yet.
    size_t Waiting();
    /// Closes when all that was written has left.
    void CloseWhenSent();

private:
    void Run();
    /// Writes what the pipe takes now. With the lock.
    void Push();

    std::mutex m_mutex;
    std::condition_variable m_arrived;
    std::string m_waiting;
    std::thread m_thread;
    int m_descriptor;
    bool m_isEnding = false;
    bool m_closes = false;
};

} // namespace next
