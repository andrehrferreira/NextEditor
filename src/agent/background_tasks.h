#pragma once
#include "platform/json_text.h"
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace next {

struct ToolUse;

/// A command that Claude started and did not wait for, such as a long check. It goes on after the answer ends.
struct BackgroundTask {
    /// Ended: it is gone, and nobody told how.
    enum class State { Working, Done, Failed, Stopped, Ended };
    std::string id;
    /// The use of the tool that started it.
    std::string tool;
    /// The agent that started it, by its own task. Empty for one of the conversation itself.
    std::string owner;
    /// What it is for, in the words of Claude.
    std::string about;
    /// Where it writes what it says. Empty until Claude Code tells it.
    std::string file;
    State state = State::Working;
    std::optional<int> exitCode;
    /// In the seconds of TaskClock, as the other times here.
    int64_t started = 0;
    std::optional<int64_t> ended;
    /// When it wrote last, as far as the editor saw.
    int64_t wrote = 0;
    uintmax_t size = 0;
    /// False for a command that the answer waits for, which is not in the list.
    bool isBackground = false;
    bool isStopping = false;
    /// False for one of Kimi, which has no way to stop it and does not tell what it writes.
    bool canStop = true;
};

/// The commands behind the answer of one conversation. It only reads what Claude Code tells: nothing goes to the conversation.
class BackgroundTasks {
public:
    using FindTool = std::function<const ToolUse*(const std::string& id)>;

    /// A message of the stream, never one of the file: what an ended process had started is gone.
    void Take(const Json& message, const FindTool& find, int64_t now);
    /// Looks from time to time if they write. Takes away those that ended a while ago, and returns them.
    std::vector<BackgroundTask> Update(int64_t now);
    /// The process ended, and they ended with it.
    void Clear() { m_tasks.clear(), m_hidden.clear(); }
    void SetStopping(const std::string& id, bool isStopping);

    /// Those that work, and for a while those that ended, in the order in which they began.
    std::vector<const BackgroundTask*> Shown() const;
    const BackgroundTask* Find(const std::string& id) const;
    size_t Working() const;
    /// One that works and that this agent started. Null for none.
    const BackgroundTask* WorkOf(const std::string& agent) const;

private:
    BackgroundTask& Get(const std::string& id, int64_t now);
    static void End(BackgroundTask& task, const std::string& status, int64_t now);

    std::vector<BackgroundTask> m_tasks;
    /// Of Claude Code itself, which says that they are not for people.
    std::set<std::string> m_hidden;
    int64_t m_looked = 0;
};

/// Seconds since the editor started. A check moves this clock, and not that of the computer.
int64_t TaskClock();
/// How long it works, or worked.
int64_t SecondsOf(const BackgroundTask& task);
/// "1h 5m", "3m 20s", "12s".
std::string LongText(int64_t seconds);
/// "Working", "No output for 5 min", "Failed with exit code 3".
std::string StateText(const BackgroundTask& task);
/// The line of the work about one that ended.
std::string EndText(const BackgroundTask& task);
/// "1 running in the background", empty for none.
std::string BackgroundText(size_t count);
/// The end of what a task wrote, without a line or a letter that is cut.
std::string EndOfOutput(const std::string& file);

} // namespace next
