#include "platform/shortcut.h"
#include "platform/desktop_linux.h"
#include "platform/files.h"
#include "platform/places.h"
#include "platform/process.h"

namespace next {
namespace {

namespace fs = std::filesystem;

/// A value of the file, where a \ starts a code.
std::string Value(const std::string& text) {
    std::string result;
    for (const char letter : text) {
        if (letter == '\\') result += "\\\\";
        else if (letter == '\n') result += "\\n";
        else if (letter == '\r') result += "\\r";
        else result += letter;
    }
    return result;
}

/// The program of an Exec line: in quotes, so that spaces stay inside, with the two layers of codes that the specification asks for.
std::string Command(const fs::path& program) {
    std::string quoted = "\"";
    for (const char letter : PathText(program)) {
        if (letter == '"' || letter == '`' || letter == '$' || letter == '\\') quoted += '\\';
        quoted += letter;
        if (letter == '%') quoted += '%';
    }
    return Value(quoted + '"');
}

/// The line of a file that starts with this key, empty when there is none.
std::string LineOf(const std::string& text, const std::string& key) {
    const size_t at = ("\n" + text).find("\n" + key + "=");
    return at == std::string::npos ? "" : text.substr(at, text.find('\n', at) - at);
}

std::string ExecLine() { return "Exec=" + Command(OwnProgram()) + " %F"; }

} // namespace

fs::path ApplicationsFolder() {
    const fs::path data = PathFrom(Variable("XDG_DATA_HOME"));
    if (data.is_absolute()) return data / "applications";
    const fs::path home = HomeFolder();
    return home.empty() ? fs::path() : home / ".local/share/applications";
}

bool StartsThisProgram(const fs::path& file) { return LineOf(ReadFile(file), "Exec") == ExecLine(); }

bool IsOurEntry(const fs::path& file) { return LineOf(ReadFile(file), "StartupWMClass") == "StartupWMClass=nexteditor"; }

std::string WriteDesktopEntry(const fs::path& file, const fs::path& icon, const fs::path& folder) {
    const std::string old = ReadFile(file), exec = ExecLine(), image = "Icon=" + Value(PathText(icon));
    const std::string start = folder.empty() ? LineOf(old, "Path") : "Path=" + Value(PathText(folder));
    // What the person added to the one that is there stays while these are right.
    if (LineOf(old, "Exec") == exec && LineOf(old, "Icon") == image && LineOf(old, "Path") == start) return "";
    std::string text = "[Desktop Entry]\nType=Application\nName=NextEditor\n" + exec + "\n" + image + "\n";
    if (!start.empty()) text += start + "\n";
    text += "Terminal=false\nCategories=Development;TextEditor;IDE;\nStartupWMClass=nexteditor\nMimeType=text/plain;inode/directory;\n";
    return WriteWhole(file, text);
}

/// The window says its class when it is made, which is what ties it to the entry. There is nothing to say for the process.
void NameProgramForWindows() {}

fs::path StartMenuOfUser() { return ApplicationsFolder(); }

std::string KeepShortcut(const fs::path& menu, const fs::path& folder) {
    return WriteDesktopEntry(menu / kDesktopFile, OwnProgram().parent_path() / "assets/icon.png", folder);
}

} // namespace next
