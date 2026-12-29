#pragma once
#include "platform/agent_ceiling.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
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
    /// The session has the lines up to this one, so the keeper needs them no more.
    void Have(uint64_t line);
    /// Another window has the program now.
    bool IsTaken() const;
    /// The program takes input. Not when it was alone for too long: it ends after its answer.
    bool TakesInput() const;
    /// Why it did not start or go on, in words for the person. Empty when nothing is wrong.
    std::string Problem() const;

private:
    struct State;
    void Open(std::string id, std::string first, const KeeperPlace* place);

    std::unique_ptr<State> m_state;
};

} // namespace next
