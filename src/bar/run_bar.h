#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace next {

struct BarOptions {
    /// Folder with the files that come with the editor.
    std::filesystem::path root;
    /// Folder of what the editor remembers, which says which host it belongs to.
    std::filesystem::path store;
    /// A file that stands for the host in a check. What the person does goes to <file>.did, one line of JSON each. The member
    /// "picture" of the file names a PNG that the bar writes when it has drawn the state.
    std::filesystem::path stateFile;
    std::vector<std::string> forced;
    /// More arguments for the host that it starts, from a check.
    std::vector<std::string> host;
    bool isHidden = false;
    float scale = 0;
};

/// How the bar ended, for the host that starts it. Anything else is a fall.
namespace bar_end {
inline constexpr int kNotWanted = 0; ///< the setting is off, or the check is over
inline constexpr int kIsAnother = 3; ///< this host has a bar already
inline constexpr int kUpdate = 4;    ///< the updater closed it
} // namespace bar_end

/// While a bar runs it holds a mutex with this name and the id of the host.
inline constexpr const wchar_t* kBarMutex = L"Local\\NextEditorBar-";

/// nexteditor.exe --bar: the bar of the assistant, a program of its own so that it stays when the windows close or fall. It asks
/// nobody anything while nothing changes, so at rest it costs no processor. The settings are open already.
int RunBar(const BarOptions& options);

} // namespace next
