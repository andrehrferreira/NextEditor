#include "pulls/notice.h"
#include "platform/places.h"
#include "platform/process.h"
#include <utility>

/// A notice of the desktop, shown by notify-send. Without it there is none.
namespace next {
namespace {

/// The desktop reads the body as markup.
std::string Plain(const std::string& text) {
    std::string result;
    for (const char letter : text) {
        if (letter == '&') result += "&amp;";
        else if (letter == '<') result += "&lt;";
        else if (letter == '>') result += "&gt;";
        else result += letter;
    }
    return result;
}

} // namespace

struct Notice::State {
    /// Waits for the click, and writes what was pressed.
    ChildProcess sender;
    std::filesystem::path program;
    bool isLooked = false;
    bool canWait = false;

    /// Versions of before know no actions, and could not tell about a click.
    void Look() {
        if (std::exchange(isLooked, true)) return;
        program = FindInPath("notify-send");
        if (program.empty()) return;
        const std::string help = RunProgram(program, {"--help"}, {}).output;
        canWait = help.contains("--action") && help.contains("--wait");
    }
};

Notice::Notice() : m_state(std::make_unique<State>()) {}

Notice::~Notice() = default;

void Notice::Show(const std::string& title, const std::string& text) {
    State& state = *m_state;
    state.Look();
    if (state.program.empty()) return;
    std::vector<std::string> arguments = {"--app-name=NextEditor"};
    if (state.canWait) arguments.insert(arguments.end(), {"--action=default=Open", "--wait"});
    arguments.insert(arguments.end(), {"--", title, Plain(text)});
    state.sender.Start(state.program, arguments, {});
}

bool Notice::WasPressed() {
    bool wasPressed = false;
    for (const std::string& line : m_state->sender.ReadLines()) wasPressed = wasPressed || line == "default";
    return wasPressed;
}

} // namespace next
