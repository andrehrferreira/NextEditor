#pragma once
#include "platform/agent_ceiling.h"
#include "platform/programs.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// Where a keeper runs, and for whom.
struct KeeperPlace {
    /// A copy of nexthost.exe out of the folder of the editor, so that an update does not wait for it.
    std::filesystem::path keeper;
    /// Folder of what the editor remembers.
    std::filesystem::path store;
    /// The ceiling that the program goes under, as the windows open it. Empty for one that is not of an agent.
    std::string ceiling;
    AgentLimits limits = {};
    /// Without a window. After that the program gets no more input, and after as long again it is ended.
    double hours = 2;
    /// The keeper ends with this process, 0 for none. Only a check has one.
    unsigned long owner = 0;
};

/// A program that goes on when the editor restarts or falls: a keeper has it, a process of its own (docs/specs/nexthost.md, Keepers).
/// It is used as a ChildProcess. A window that comes back takes it again with Attach, by the name of its keeper and the number of the
/// last line that it has.
///
/// Nothing here waits for the keeper, except Kill and Leave, for a moment. So a program that cannot start has begun and ended, and
/// Problem says why.
class KeptProcess {
public:
    KeptProcess();
    /// Ends the program, as Kill does. When this process falls instead, the program goes on.
    ~KeptProcess();
    KeptProcess(KeptProcess&&) noexcept;
    KeptProcess& operator=(KeptProcess&&) noexcept;

    /// As ChildProcess::Start. The variables go to the keeper through its pipe, and are never in a file or in a command line.
    bool Start(const KeeperPlace& place, const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder = {}, const std::wstring& variables = {});
    /// Takes the program of this keeper, with the lines after this number. The window that had it gets nothing more. Returns false when
    /// that keeper is gone.
    bool Attach(const std::string& keeper, uint64_t after);
    /// That keeper is gone because no window came for too long, and not because it fell or was told to end.
    static bool WasAlone(const std::filesystem::path& store, const std::string& keeper);

    void Send(const std::vector<std::string>& fields);
    void SendLine(const std::string& text);
    void SendAllAndClose(const std::string& text);
    /// Complete lines that arrived since the last call. Never waits.
    std::vector<std::string> ReadLines();
    /// Until its last line was read.
    bool IsRunning() const;
    /// Exit code of a program that ended, 0 while it runs, and 1 when its keeper fell or another window has it.
    unsigned long ExitCode() const;
    /// 0 until the keeper started it.
    unsigned long Id() const;
    void Kill();

    /// Lets go of the program, which goes on until a window takes it again.
    void Leave();
    /// The name of the keeper, to remember with the conversation. It is known when Start returns.
    const std::string& Keeper() const;
    /// Number of the last line that ReadLines gave.
    uint64_t LastLine() const;
    /// Number of the last line that the keeper had when this window took the program. Until ReadLines gave it, what comes was said before that.
    uint64_t LastBefore() const;
    /// The session has the lines up to this one, so the keeper needs them no more.
    void Have(uint64_t line);
    /// The keeper has the program and does not give it to this window. It lets in only the editor at the path that started it.
    bool IsRefused() const;
    /// Ends the program of a keeper that refuses this window, with the keeper. False when it is still there.
    static bool EndRefused(const std::string& keeper);
    /// Another window has the program now.
    bool IsTaken() const;
    /// The program takes input. Not when it was alone for too long: it ends after its answer.
    bool TakesInput() const;
    /// Why it did not start or go on, in words for the person. Empty when nothing is wrong.
    std::string Problem() const;

private:
    friend class KeptTerminal;
    struct State;
    void Open(std::string id, std::string first, const KeeperPlace* place);

    std::unique_ptr<State> m_state;
};

/// The same for a program in a terminal, used as a PseudoConsole. Its keeper has the last of what it said, 1 MB, and a window that comes
/// back gets that and then what comes. The size that it gives then makes a program of the whole screen draw itself again.
class KeptTerminal {
public:
    /// Returns what went wrong, empty when nothing did. What goes wrong later is in Problem. A terminal has no ceiling.
    std::string Start(const KeeperPlace& place, const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, int columns, int rows, const std::wstring& variables = {});
    /// Takes the terminal of this keeper. Returns false when that keeper is gone.
    bool Attach(const std::string& keeper);

    /// False when there is no room for it, and then the program gets nothing of it.
    bool Write(std::string_view text);
    /// What came since the last call. Never waits.
    std::string Read();
    /// What Read gave last was said before this window came. The questions of the terminal in it had their answers from the window of
    /// then, and one more would be as if somebody typed it.
    bool WasBefore() const { return m_wasBefore; }
    /// All that was said before this window came was read.
    bool HasAllBefore() const;
    void Resize(int columns, int rows);
    struct Size {
        int columns = 0, rows = 0;
    };
    /// The size that it had when this window came, for what was said before that. 0 until the first of it can be read.
    Size SizeBefore() const;
    /// Until its last output was read.
    bool IsRunning() const { return m_process.IsRunning(); }
    unsigned long ExitCode() const { return m_process.ExitCode(); }
    /// 0 until the keeper started it.
    unsigned long Id() const { return m_process.Id(); }
    /// The folder where the program is now, as FolderOfShell gives it.
    std::filesystem::path Folder(bool ofChild) { return m_folder.Read(Id(), ofChild); }

    /// As those of KeptProcess, and so is the end of this object: it ends the program.
    void Kill() { m_process.Kill(); }
    void Leave() { m_process.Leave(); }
    const std::string& Keeper() const { return m_process.Keeper(); }
    bool IsRefused() const { return m_process.IsRefused(); }
    bool IsTaken() const { return m_process.IsTaken(); }
    std::string Problem() const { return m_process.Problem(); }

private:
    KeptProcess m_process;
    FolderOfShell m_folder;
    bool m_wasBefore = false;
};

} // namespace next
