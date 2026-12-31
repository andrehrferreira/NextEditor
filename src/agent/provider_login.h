#pragma once
#include "agent/agent_link.h"
#include "platform/later.h"
#include "platform/process.h"
#include <filesystem>
#include <string>

namespace next {

/// The login of one account of a provider, as its own program tells it. The editor asks that program and reads none of its files.
class ProviderLogin {
public:
    enum class State { Unknown, In, Out, Failed };
    struct Answer {
        State state = State::Unknown;
        /// How it is logged in, why that does not count, or what went wrong.
        std::string detail;
    };
    /// To call in every frame of the page. Asks the program when the page opens and when a login ends, and at no other time, because each
    /// question starts a program. One without a command for it is never asked.
    void Update(const ProviderSpec& spec, const std::filesystem::path& folder, bool isOpening);
    /// Opens the login of the program. One that still waits ends first.
    void Open(const ProviderSpec& spec, const std::filesystem::path& folder);

    State Now() const { return m_answer.state; }
    /// The login waits for the person, in a window of its own and in their browser.
    bool IsWaiting() const { return m_isWaiting; }
    /// It is asked just now.
    bool IsAsking() const { return m_asked.IsWorking(); }
    /// The state for the person.
    std::string Text(const ProviderSpec& spec) const;

private:
    static Answer Ask(const ProviderSpec& spec, const std::filesystem::path& folder);

    Answer m_answer;
    Later<Answer> m_asked;
    ChildProcess m_login;
    bool m_isWaiting = false;
    bool m_wasAsked = false;
};

} // namespace next
