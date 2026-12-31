#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// A program of the console, such as PowerShell, that believes it runs in a terminal. What it writes comes with the
/// sequences of a terminal, and what is sent to it is as if somebody typed. It ends with the editor.
/// @ref Microsoft "Creating a Pseudoconsole session"
class PseudoConsole {
public:
    PseudoConsole();
    ~PseudoConsole();
    PseudoConsole(PseudoConsole&&) noexcept;
    PseudoConsole& operator=(PseudoConsole&&) noexcept;

    /// Bytes that wait for a program that does not read, at most.
    static constexpr size_t kMostTyped = 1 << 26;

    /// Returns what went wrong, empty when nothing did. The variables are as ChildProcess::Start takes them.
    std::string Start(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, int columns, int rows, std::wstring variables = {});
    /// False when there is no room for it, and then the program gets nothing of it.
    bool Write(std::string_view text);
    /// What came since the last call. Never waits.
    std::string Read();
    /// The same for a thread that only reads: waits for something. Empty when the program ended and all of it was read.
    /// It has to come back before the console goes away.
    std::string WaitForMore();
    void Resize(int columns, int rows);
    /// If the system draws the whole screen again after a new size, as Windows does. On Linux the program does what it wants with it.
    static bool DrawsAgain();
    bool IsRunning() const;
    unsigned long ExitCode() const;
    unsigned long Id() const;
    /// The folder where the program is now, as FolderOfShell gives it.
    std::filesystem::path Folder(bool ofChild);

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace next
