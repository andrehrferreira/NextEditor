#pragma once
#include <string>
#include <vector>

// Where the program starts, and how it answers there. The rest of the start is in main.cpp, the same for both systems.

/// The line of --help about --register, to be a part of one text with the rest.
#ifdef _WIN32
#define NEXT_HELP_OF_REGISTER                                                                                                  \
    "put \"Open with NextEditor\" in the menu of the Explorer, and the command \"next\" in\n"                                 \
    "                                       new terminals, for your user"
#else
#define NEXT_HELP_OF_REGISTER                                                                                                  \
    "put NextEditor in the menu of applications, and the command \"next\" in\n"                                               \
    "                                       ~/.local/bin, for your user"
#endif

namespace next {

/// The editor, with the arguments that came after the name of the program, in UTF-8.
int RunEditor(const std::vector<std::string>& arguments);

/// Writes for who called from a terminal. Returns false when nobody reads it, as after a start from the desktop.
bool Print(const std::string& text);
/// A message in a window of its own, for who has no terminal.
void ShowMessage(const std::string& text, bool isProblem);

/// What names a thing of the system.
struct SystemWords {
    const char* refused;
    const char* registered;
    const char* unregistered;
    const char* noMenu;
    const char* sessionEnds;
    const char* graphics;
    /// Where a file goes that is deleted, and the button that sends it there.
    const char* bin;
    const char* moveToBin;
    const char* reveal;
    /// After what the agents use of the processors.
    const char* agentLimit;
};
extern const SystemWords kSystemWords;

} // namespace next
