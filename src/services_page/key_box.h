#pragma once
#include <array>
#include <memory>
#include <string>

namespace next {

class App;

/// The box where the person types the key of an AI service. What is typed is sealed here for this user, and only then goes to the
/// host: never to a log, an agent, a setting or a file. While it is open, no agent uses the window.
class ServiceKeyBox {
public:
    ServiceKeyBox();
    ~ServiceKeyBox();
    ServiceKeyBox(const ServiceKeyBox&) = delete;
    ServiceKeyBox& operator=(const ServiceKeyBox&) = delete;

    void Ask(std::string service, std::string name);
    bool IsOpen() const { return m_typed != nullptr; }
    void Draw(App& app);

private:
    using Typed = std::array<char, 1024>;
    /// What the host said to a key. The box may be closed by then.
    struct Said {
        bool isWaiting = false, isDone = false;
        std::string problem;
    };

    void Send(App& app);
    void Close();
    /// Clears what was typed, also what the field keeps.
    void Wipe();

    std::string m_service, m_name;
    std::unique_ptr<Typed> m_typed;
    std::shared_ptr<Said> m_said;
    /// The field, whose text ImGui keeps.
    unsigned m_field = 0;
    bool m_takesFocus = false;
};

} // namespace next
