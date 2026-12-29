#pragma once
#include <cstdlib>
#include <filesystem>

namespace next {
class App;
}

/// The browser of the person, for the agents. See docs/specs/browser.md.
namespace next::browser {

/// If a person can install it. Not before the faults of its safety review are corrected, each with its test.
inline constexpr bool kIsReady = false;
/// Name of the pipe of a bridge, before its process.
inline constexpr const char* kPipe = "NextBrowser-";
inline constexpr const char* kProgram = "nextbrowser.exe";
inline constexpr const char* kExtensionFolder = "extension";
/// What tells Chrome where the bridge is. While this file is there, Chrome was connected.
inline constexpr const char* kHostFile = "com.nexteditor.browser.json";

/// Where the bridge and the extension are kept for Chrome. Empty without a folder of the user.
inline std::filesystem::path Folder() {
    const wchar_t* data = _wgetenv(L"APPDATA");
    return data ? std::filesystem::path(data) / "NextEditor" / "browser" : std::filesystem::path();
}

/// If a bridge runs, which is while Chrome is open and its extension is on.
bool IsConnected();
/// Says that it is connected, or starts the program that asks the person and connects it.
void Connect(App& app);
/// Brings the bridge and the extension of this build to where Chrome has them, when the installed editor was updated.
void Refresh(const App& app);

} // namespace next::browser
