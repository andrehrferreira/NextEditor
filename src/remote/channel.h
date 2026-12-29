#pragma once
#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// One line of text that another program sent, until it gets its line of answer.
class RemoteRequest {
public:
    explicit RemoteRequest(std::string line, unsigned long from) : text(std::move(line)), process(from) {}
    void Answer(std::string line);
    /// Waits for the answer. Nothing when it takes longer than this.
    std::optional<std::string> Wait(double seconds);
    /// Call when the answer left.
    void MarkSent() { m_isSent = true; }
    bool IsSent() const { return m_isSent; }

    const std::string text;
    /// The program that asks, as Windows says it. 0 when it is not known.
    const unsigned long process;

private:
    std::mutex m_mutex;
    std::condition_variable m_arrived;
    std::optional<std::string> m_answer;
    std::atomic<bool> m_isSent = false;
};

/// Where other programs of the same user talk to this one: a pipe with one line of JSON for each request and one for each
/// answer. An editor has \\.\pipe\NextEditor-<process>, and the host has \\.\pipe\NextHost-<id>. Other users and other
/// computers cannot open it.
class RemoteChannel {
public:
    ~RemoteChannel();
    /// Opens the pipe with this name. `arrived` is called from another thread for each request. Returns false when another program
    /// has the pipe, or when Windows refuses.
    bool Open(const std::string& name, std::function<void()> arrived);
    /// Requests that arrived since the last call, the oldest first.
    std::vector<std::shared_ptr<RemoteRequest>> Take();
    /// Programs that are connected now.
    int Clients() const;
    /// Seconds until a program is told that nobody answers.
    void SetPatience(double seconds);

private:
    struct State;
    /// Shared with the threads of the programs, which end with the process.
    std::shared_ptr<State> m_state;
};

/// A place in the pipe with this name, for one program of this user and nobody else, with more flags of CreateNamedPipeW. Null when
/// another program has the pipe, for the first place, or when Windows refuses.
void* PlaceInPipe(const std::string& name, bool isFirst, unsigned long flags);

// ─── Asking another program ─────────────────────────────────────────────────

/// Name of the pipe of the editor in this process.
std::string EditorPipe(unsigned long process);
/// What tells the host of a folder of settings from the others: the first 16 letters of the SHA-256 of its whole path, in lower
/// case and with /. Empty for an empty path.
std::string HostIdOf(const std::filesystem::path& store);
/// Name of the pipe of that host.
std::string HostPipe(const std::string& id);

struct PipeAnswer {
    /// The line of the answer. Nothing when nobody has the pipe, when the other program ended, or when it took too long.
    std::optional<std::string> line;
    /// The process that has the pipe, as Windows says it. 0 when nobody has it.
    unsigned long process = 0;
};
/// Sends one line through a pipe and waits for the answer, no longer than these seconds. 0 waits for as long as it takes.
PipeAnswer AskPipe(const std::string& name, const std::string& line, double seconds);

/// The program of a process, empty when it ended or belongs to another user.
std::filesystem::path ProgramOf(unsigned long process);

// ─── The other editors ──────────────────────────────────────────────────────

/// Name of this editor for the other ones, as agents read it.
inline constexpr std::string_view kOwnEditor = "NextEditor";

/// An editor of this user that takes requests: one like this, or UzEditor, the editor of a game engine. Both speak the same way.
struct ListeningEditor {
    unsigned long process = 0;
    /// "NextEditor" or "UzEditor".
    std::string editor;
};
/// All that listen now, also this one. Each has the pipe of its own process and a program with the name of that editor, so a
/// script or an agent is not one.
std::vector<ListeningEditor> ListeningEditors();
/// If the program of this process is NextEditor, and not UzEditor, a script or an agent.
bool IsEditor(unsigned long process);
/// Sends one line to an editor and returns its line of answer, or nothing when it is gone. It waits for as long as that editor
/// takes, so never on the thread of the window.
std::optional<std::string> AskEditor(const ListeningEditor& editor, const std::string& line);

} // namespace next
