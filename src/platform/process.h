#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

/// Fields of one message between the editor and a child, on one line of text.
std::string JoinFields(const std::vector<std::string>& fields);
std::vector<std::string> SplitFields(std::string_view line);

/// Windows ends this process when the editor ends, however the editor ends.
void EndWithEditor(void* process);

/// A program without a window that does not run yet, for who holds it alone: its process, its first thread for ResumeThread, and the
/// ends of its input and output. All of them are to be closed.
struct WaitingProgram {
    /// Null when it did not start, and `problem` is the error of Windows.
    void* process = nullptr;
    void* thread = nullptr;
    void* input = nullptr;
    void* output = nullptr;
    /// Only from CreateWaitingApart. In the others the errors come with the output.
    void* errors = nullptr;
    unsigned long id = 0;
    unsigned long problem = 0;
};
WaitingProgram CreateWaiting(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables);
/// The same with its errors apart from its output. It ends with the editor from its first moment on.
WaitingProgram CreateWaitingApart(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables);

/// A program started by the editor: an agent, a script or a plugin. It lives in a process of its own, so a crash or an
/// endless loop there never reaches the editor. Windows ends it when the editor ends, however the editor ends.
class ChildProcess {
public:
    ChildProcess();
    ~ChildProcess();
    ChildProcess(ChildProcess&&) noexcept;
    ChildProcess& operator=(ChildProcess&&) noexcept;

    /// The program runs in "folder", or in the one of the editor when it is empty. Without variables it gets OwnVariables.
    /// Windows takes them as NAME=value, each one ended by a zero. `hold` puts it in the job that ends it, before it runs.
    bool Start(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder = {}, const std::wstring& variables = {}, void (*hold)(void* process) = EndWithEditor);
    /// The same, and what the program starts is ended together with it by Kill, such as the hooks of a git push.
    bool StartWithChildren(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder = {}, const std::wstring& variables = {});
    /// The program gets a window of a terminal, where the person types. Nothing of it can be read here.
    bool StartInTerminal(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::wstring& variables = {}, const std::filesystem::path& folder = {});
    void Send(const std::vector<std::string>& fields);
    /// Sends one line of text as it is.
    void SendLine(const std::string& text);
    /// Sends plain text and closes the input, for programs that read all of it first.
    void SendAllAndClose(const std::string& text);
    /// From now on Send keeps what the program has no room for, and ReadLines sends it later. For a program that may not read.
    void NeverWait();
    /// Bytes that are kept here: of a line without an end, and of what the program did not read yet.
    std::size_t Waiting() const;
    /// Complete lines that arrived since the last call. Never waits.
    std::vector<std::string> ReadLines();
    bool IsRunning() const;
    /// Exit code of a program that ended, 0 while it runs.
    unsigned long ExitCode() const;
    unsigned long Id() const;
    void Kill();

private:
    bool Begin(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::wstring& variables, bool withChildren, void (*hold)(void* process));
    /// Starts what is suspended, as a child of the editor.
    void Adopt(void* process, void* thread, unsigned long id, void (*hold)(void* process));

    struct State;
    std::unique_ptr<State> m_state;
};

struct ProgramResult {
    unsigned long code = 1;
    std::string output;
    std::string errors;
    bool started = false;
    /// It was ended because it said too much.
    bool isTooLong = false;
};
using GivenVariables = std::vector<std::pair<std::wstring, std::wstring>>;
/// Variables that everything started from now on gets besides those of this program, in place of the ones with the same name. `find`
/// makes them on another thread, because it may ask a disk that sleeps. What starts meanwhile waits for it, for all of them
/// together no longer than 3 seconds, and then starts without them. While it has something, it is asked again before each program,
/// with what it made last, because a disk can go away.
void GiveVariables(std::function<GivenVariables(const GivenVariables& before)> find);
/// The variables of this program, with the given ones.
std::wstring OwnVariables();
/// Variables for Start and RunProgram: OwnVariables without the ones with these names, and then these, as NAME=value.
std::wstring VariablesWith(const std::vector<std::wstring>& without, const std::vector<std::wstring>& more);
/// Runs a program without a window until it ends. Not on the thread of the interface. Its variables are OwnVariables,
/// or these when there are some, as Start takes them. One that says more than `mostOutput` bytes is ended, 0 is as much as it wants.
ProgramResult RunProgram(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, const std::string& input = {}, const std::wstring& variables = {}, size_t mostOutput = 0);

/// Only on Windows: a program of the variable PATH. The current folder is left out, because it can be one that the person only opened to read.
std::filesystem::path FindProgram(const wchar_t* name);

/// The line that starts a program, as the programs of Windows take it apart.
std::wstring CommandLineOf(const std::filesystem::path& program, const std::vector<std::string>& arguments);
/// Opens a program that goes on when the editor ends. Returns false when it did not start.
bool OpenProgram(const std::filesystem::path& program, const std::vector<std::string>& arguments);
/// Windows ends what was started from inside of an editor, by an agent or in a terminal, together with that editor. So this
/// program starts again, with the same arguments, as if the desktop had opened it. Returns if it did, and then this one ends.
bool StartApart();
/// Starts a program that goes on when this one ends, also when this one was opened by an agent or in a terminal of an editor, as
/// StartApart does. Returns its process, to close with CloseHandle, and null when it did not start.
void* OpenApart(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder);
/// This program, to start itself as a child.
std::filesystem::path OwnProgram();
unsigned long OwnId();
/// While the person uses the editor, Windows serves this process before the usual ones and at full speed, so that a build that
/// takes every processor does not stop the typing. Behind another window it is a usual one, and not in the economy of Windows.
/// Said again each second, because other programs that watch over the computer change it. To call in every frame.
void ComeFirst(bool isInUse);
/// This thread comes after the usual ones from now on, so that the window goes first.
void WorkBehindTheWindow();
/// Python of the computer, empty when there is none.
std::filesystem::path FindPython();
/// Git of the computer, empty when there is none.
std::filesystem::path FindGit();

} // namespace next
