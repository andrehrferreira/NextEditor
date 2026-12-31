#include "platform/places.h"
#include "platform/files.h"
#include <algorithm>
#include <cstdlib>
#include <pwd.h>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>

namespace next {

namespace fs = std::filesystem;

std::string Variable(const std::string& name) {
    const char* const value = std::getenv(name.c_str());
    return value ? value : "";
}

std::vector<std::string> AllVariables() {
    std::vector<std::string> all;
    for (char** each = environ; *each; ++each) all.emplace_back(*each);
    return all;
}

void SetVariable(const std::string& name, const std::string& value) { setenv(name.c_str(), value.c_str(), 1); }
void ForgetVariable(const std::string& name) { unsetenv(name.c_str()); }

fs::path HomeFolder() {
    if (const std::string home = Variable("HOME"); !home.empty()) return PathFrom(home);
    const passwd* const person = getpwuid(getuid());
    return person ? fs::path(person->pw_dir) : fs::path();
}

fs::path SettingsFolder() {
    // The rule of the desktops for Linux: one that is not a whole path does not count.
    // @ref https://specifications.freedesktop.org/basedir-spec/latest/
    if (const fs::path given = PathFrom(Variable("XDG_CONFIG_HOME")); given.is_absolute()) return given;
    const fs::path home = HomeFolder();
    return home.empty() ? home : home / ".config";
}

void MakeOwnFolder(const fs::path& folder) {
    std::error_code problem;
    fs::create_directories(folder.parent_path(), problem);
    mkdir(folder.c_str(), 0700);
}

bool IsPlain(const fs::path& path, bool isFolder) {
    std::error_code problem;
    const fs::file_status status = fs::symlink_status(path, problem); // which does not follow a link
    return isFolder ? fs::is_directory(status) : fs::is_regular_file(status);
}

bool IsOnThisComputer(const std::string& path) { return path.size() > 1 && path[0] == '/' && path[1] != '/' && !path.contains('\0'); }
std::string FromGitBash(std::string path) { return path; }
bool IsSameName(const fs::path& one, const fs::path& other) { return one.native() == other.native(); }
std::string AsCompared(std::string_view name) { return std::string(name); }

fs::path FindFileInPath(const std::string& name) {
    const std::string folders = Variable("PATH");
    for (std::string_view rest = folders; !rest.empty();) {
        const size_t end = std::min(rest.find(':'), rest.size());
        const fs::path folder = rest.substr(0, end), program = folder / name;
        rest.remove_prefix(std::min(end + 1, rest.size()));
        std::error_code problem;
        // Not in the current folder, which can be one that the person only opened to read.
        if (folder.is_absolute() && fs::is_regular_file(program, problem) && access(program.c_str(), X_OK) == 0) return program;
    }
    return {};
}

fs::path FindInPath(const std::string& name) { return FindFileInPath(name); }

} // namespace next
