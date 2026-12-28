#include "platform/file_types.h"
#include "platform/desktop_linux.h"
#include "platform/places.h"
#include "platform/process.h"
#include <algorithm>
#include <system_error>

/// Linux has no registry. The "Open with" of the file manager reads the desktop entry, and a link puts the commands in the PATH.
/// The two parameters that are keys of the registry on Windows are the places that stand for the real ones in the checks: any
/// other value than the usual one is a folder.
namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kCommand = "next";

fs::path FolderOfCheck(const std::wstring& key) {
    std::wstring folder = key;
    std::ranges::replace(folder, L'\\', L'/');
    return folder;
}

fs::path EntryIn(const std::wstring& classes) {
    const fs::path folder = classes == kUserClasses ? ApplicationsFolder() : FolderOfCheck(classes) / "applications";
    return folder.empty() ? fs::path() : folder / kDesktopFile;
}

/// The link in ~/.local/bin, which Ubuntu puts in the PATH.
fs::path LinkIn(const std::wstring& variables) {
    if (variables != kUserVariables) return FolderOfCheck(variables) / kCommand;
    const fs::path home = HomeFolder();
    return home.empty() ? fs::path() : home / ".local/bin" / kCommand;
}

/// Only a link to the command of an editor is ours. Others have a program named next too.
bool IsOfAnEditor(const fs::path& link, const fs::path& command) {
    std::error_code problem;
    if (!fs::is_symlink(link, problem)) return false;
    const fs::path target = fs::read_symlink(link, problem);
    return !problem && (target == command || (target.filename() == kCommand && fs::exists(target.parent_path().parent_path() / "nexteditor", problem)));
}

} // namespace

std::string RegisterMenu(const fs::path& icon, const std::wstring& classes) {
    const fs::path entry = EntryIn(classes);
    if (entry.empty()) return "this person has no home folder";
    // The one that is given is for Windows. The other one of the same picture is next to it.
    fs::path picture = icon;
    std::error_code problem;
    if (const fs::path other = fs::path(icon).replace_extension(".png"); fs::exists(other, problem)) picture = other;
    return WriteDesktopEntry(entry, picture, {});
}

std::string UnregisterMenu(const std::wstring& classes) {
    const fs::path entry = EntryIn(classes);
    std::error_code problem;
    if (!entry.empty() && IsOurEntry(entry)) fs::remove(entry, problem);
    return problem ? problem.message() : "";
}

bool HasMenu(const std::wstring& classes) { return StartsThisProgram(EntryIn(classes)); }

std::string AddToPath(const fs::path& folder, const std::wstring& variables) {
    const fs::path link = LinkIn(variables), command = fs::absolute(folder) / kCommand;
    if (link.empty()) return "this person has no home folder";
    std::error_code problem;
    if (fs::exists(fs::symlink_status(link, problem))) {
        if (!IsOfAnEditor(link, command)) return link.string() + " is another program, which stays";
        fs::remove(link, problem);
    }
    fs::create_directories(link.parent_path(), problem);
    fs::create_symlink(command, link, problem);
    return problem ? problem.message() : "";
}

std::string RemoveFromPath(const fs::path& folder, const std::wstring& variables) {
    const fs::path link = LinkIn(variables), command = fs::absolute(folder) / kCommand;
    std::error_code problem;
    if (!link.empty() && fs::is_symlink(link, problem) && fs::read_symlink(link, problem) == command) fs::remove(link, problem);
    else problem.clear();
    return problem ? problem.message() : "";
}

} // namespace next
