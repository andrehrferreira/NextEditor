#pragma once
#include <algorithm>
#include <cstdlib>
#include <filesystem>

namespace next {
class App;
}

/// The browser of the person, for the agents. See docs/specs/browser.md.
namespace next::browser {

/// Name of the pipe of a bridge, before its process.
inline constexpr const char* kPipe = "NextBrowser-";
#ifdef _WIN32
inline constexpr const char* kProgram = "nextbrowser.exe";
#else
inline constexpr const char* kProgram = "nextbrowser";
#endif
inline constexpr const char* kExtensionFolder = "extension";
/// What tells Chrome where the bridge is. While this file is there, Chrome was connected.
inline constexpr const char* kHostFile = "com.nexteditor.browser.json";

/// Where the bridge and the extension are kept for Chrome. Empty without a folder of the user.
inline std::filesystem::path Folder() {
#ifdef _WIN32
    const wchar_t* data = _wgetenv(L"APPDATA");
    return data ? std::filesystem::path(data) / "NextEditor" / "browser" : std::filesystem::path();
#else
    if (const char* xdg = std::getenv("XDG_CONFIG_HOME"); xdg && *xdg) return std::filesystem::path(xdg) / "NextEditor" / "browser";
    if (const char* home = std::getenv("HOME"); home && *home) return std::filesystem::path(home) / ".config" / "NextEditor" / "browser";
    return {};
#endif
}

/// When the bridge or a file of the extension in this folder changed last. A build that changes only the extension leaves the bridge as old as it is.
inline std::filesystem::file_time_type LastChange(const std::filesystem::path& folder) {
    std::error_code problem;
    auto last = std::filesystem::last_write_time(folder / kProgram, problem);
    for (std::filesystem::recursive_directory_iterator entry(folder / kExtensionFolder, problem), end; !problem && entry != end; entry.increment(problem))
        if (std::error_code isGone; entry->is_regular_file(isGone)) last = std::max(last, entry->last_write_time(isGone));
    return last;
}

/// If a bridge runs, which is while Chrome is open and its extension is on.
bool IsConnected();
/// Says that it is connected, or starts the program that asks the person and connects it.
void Connect(App& app);
/// Brings the bridge and the extension of this build to where Chrome has them, when the installed editor was updated.
void Refresh(const App& app);

} // namespace next::browser
