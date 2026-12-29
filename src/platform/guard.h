#pragma once
#include "platform/guard_rules.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// Code with which a program ends that the guard ended: "not enough of the computer is left" in the words of Windows.
inline constexpr unsigned long kEndedByGuard = 1450;

/// Measures the computer for the guard.
class GuardSenses {
public:
    GuardSenses() = default;
    virtual ~GuardSenses() = default;
    GuardSenses(const GuardSenses&) = delete;
    GuardSenses& operator=(const GuardSenses&) = delete;

    /// What is so now. `late` are the seconds that the sleep before it ended too late, and `agents` is the job with their programs.
    virtual GuardLook Look(void* agents, double late, bool withPrograms) = 0;
    /// The guard did something, so what a small program took before counts no more.
    virtual void Forget() {}
    /// Seconds of its clock in one of the wall, which is more than 1 in a check.
    virtual double Pace() const { return 1; }
};
/// Those of this computer.
std::unique_ptr<GuardSenses> SensesOfComputer();
/// Those that a check writes in a file of JSON, so that nothing has to be heavy. tests/test_guard.py has its form.
std::unique_ptr<GuardSenses> SensesFromFile(const std::filesystem::path& file);

/// Ends a program of the agents, and nothing else: with the program in its hand, so that no other one can get its id meanwhile, it
/// looks again if it is the one that was chosen, inside of the job, and neither Claude Code nor of the editor. Returns why it did
/// not, empty when it did.
std::string EndProgramOf(void* agents, const GuardProgram& program);

/// Something that the person has to know.
struct GuardNotice {
    std::string text;
    /// It stays on the window until somebody closes it.
    bool stays = false;
};

/// Keeps the agents from taking the whole computer. When there is no memory left, or when Windows does not answer any more, it slows
/// their programs down, and when that is not enough it ends one of them, looks again, and goes on so. It never ends a program of the
/// person, the editor or Claude Code (docs/specs/agent-ceiling.md). All the windows that share the ceiling share the guard: one of
/// them watches, on a thread of its own, and another one goes on when that one closes.
class Guard {
public:
    Guard();
    ~Guard();
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;

    /// Begins, after the ceiling was opened with the same name. `write` puts a line in the recorder, from any thread.
    void Open(const std::string& name, const GuardLimits& limits, std::unique_ptr<GuardSenses> senses, std::function<void(std::string_view)> write);
    /// Puts new limits to use. To call in every frame.
    void Update(const GuardLimits& limits);
    void Close();

    /// The ones that came since the last call, for the messages of this window.
    std::vector<GuardNotice> TakeNew();
    /// The ones that stay and that the person did not close yet, in any window.
    std::vector<GuardNotice> Unread() const;
    void CloseNotices();
    /// What a conversation of this window, by the process of its Claude Code, has to know about its programs that were ended. Each of
    /// its agents `who` is told once, because nobody knows which one had started the program, and an empty name is the conversation.
    std::string TakeWord(unsigned long agent, const std::string& who);

private:
    struct State;
    std::unique_ptr<State> m_state;
};

/// The guard of this editor.
Guard& GetGuard();

} // namespace next
