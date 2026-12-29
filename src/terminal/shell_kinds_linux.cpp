#include "terminal/shell_kinds.h"
#include "platform/files.h"
#include "platform/places.h"
#include "settings/settings.h"
#include <algorithm>
#include <fstream>
#include <pwd.h>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

/// The shell of the person, from the variable that terminals give or from the list of the accounts.
std::string ShellOfPerson() {
    if (const std::string shell = Variable("SHELL"); !shell.empty()) return shell;
    const passwd* const person = getpwuid(getuid());
    return person && person->pw_shell ? person->pw_shell : "";
}

/// The shells that the computer says it has.
std::vector<std::string> ShellsOfComputer() {
    std::vector<std::string> shells;
    std::ifstream list("/etc/shells");
    for (std::string line; std::getline(list, line);)
        if (line.starts_with('/')) shells.push_back(line);
    if (shells.empty()) shells = {"/bin/bash", "/bin/sh"};
    return shells;
}

} // namespace

std::vector<ShellKind> FindShells() {
    std::vector<std::string> paths = ShellsOfComputer();
    if (const std::string own = ShellOfPerson(); !own.empty()) paths.insert(paths.begin(), own);
    std::vector<ShellKind> kinds;
    for (const std::string& path : paths) {
        const fs::path program = PathFrom(path);
        const std::string name = PathText(program.filename());
        // rbash is bash with its hands tied, and the other two only refuse a login.
        if (name == "rbash" || name == "nologin" || name == "false" || access(program.c_str(), X_OK) != 0) continue;
        std::error_code problem;
        // One shell has many names, such as /bin/bash and /usr/bin/bash, or sh for dash.
        const bool isThere = std::ranges::any_of(kinds, [&](const ShellKind& kind) { return kind.name == name || fs::equivalent(kind.program, program, problem); });
        // Without arguments a shell is what a terminal of the desktop opens: it reads the files of the person for that.
        if (!isThere) kinds.push_back({name, program, {}, FolderFrom::Process});
    }
    return kinds;
}

ShellKind UsualShell() {
    const std::vector<ShellKind> kinds = FindShells();
    const std::string& wanted = GetSettings().Text("terminal.shell");
    const auto found = std::ranges::find(kinds, wanted, &ShellKind::name);
    return found != kinds.end() ? *found : kinds.empty() ? ShellKind{"Terminal", {}, {}, FolderFrom::Nobody} : kinds.front();
}

} // namespace next
