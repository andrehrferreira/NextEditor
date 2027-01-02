#include "settings/workspace_file.h"
#include "platform/files.h"
#include "settings/vscode_import.h"
#include <algorithm>
#include <cctype>
#include <cwchar>
#include <format>
#include <json.hpp>
#include <stdexcept>

namespace next {
namespace {

using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr const wchar_t* kEndingOfVsCode = L".code-workspace";

bool EndsWith(const fs::path& file, const wchar_t* ending) {
#ifdef _WIN32
    return _wcsicmp(file.extension().c_str(), ending) == 0;
#else
    std::string ext = PathText(file.extension());
    std::string target = PathText(fs::path(ending));
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    std::ranges::transform(target, target.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == target;
#endif
}

/// What a folder of the list is called. One of VS Code on another computer has an address and no path.
std::string NameOf(const Json& folder) {
    for (const char* key : {"path", "uri", "name"})
        if (folder.is_object() && folder.contains(key) && folder[key].is_string()) return folder[key].get<std::string>();
    return folder.dump();
}

void Read(WorkspaceFile& workspace) {
    std::error_code missing;
    if (!fs::is_regular_file(workspace.path, missing)) throw std::runtime_error("the file is not there");
    const Json all = Json::parse(WithoutComments(ReadFile(workspace.path)));
    if (!all.is_object() || !all.contains("folders") || !all["folders"].is_array() || all["folders"].empty()) throw std::runtime_error("it names no folder");
    const Json& folders = all["folders"];
    if (!folders[0].is_object() || !folders[0].contains("path") || !folders[0]["path"].is_string()) throw std::runtime_error("its first folder has no path on this computer");
    const fs::path named = workspace.path.parent_path() / PathFrom(folders[0]["path"].get<std::string>());
    workspace.folder = fs::weakly_canonical(named, missing);
    if (!fs::is_directory(workspace.folder, missing)) throw std::runtime_error("its folder " + PathText(named.lexically_normal()) + " is missing");
    for (size_t i = 1; i < folders.size(); ++i) workspace.others.push_back(NameOf(folders[i]));
    if (!all.contains("settings") || !all["settings"].is_object()) return;
    const std::string settings = all["settings"].dump();
    workspace.settings = EndsWith(workspace.path, kEndingOfVsCode) ? SettingsFromVsCode(settings) : settings;
}

} // namespace

bool IsWorkspaceFile(const fs::path& file) { return EndsWith(file, kWorkspaceEnding) || EndsWith(file, kEndingOfVsCode); }

WorkspaceFile ReadWorkspace(const fs::path& file) {
    WorkspaceFile workspace;
    workspace.path = file;
    try {
        Read(workspace);
    } catch (const std::exception& problem) {
        workspace.problem = std::format("{} cannot be opened: {}", PathText(file.filename()), problem.what());
    }
    return workspace;
}

std::string WriteWorkspace(const fs::path& file, const fs::path& folder, const std::string& settings) {
    const fs::path inside = folder.lexically_relative(file.parent_path()); // empty for another drive
    const Json values = Json::parse(settings, nullptr, false);
    const Json all = {{"folders", Json::array({{{"path", PathText(inside.empty() ? folder : inside)}}})}, {"settings", values.is_object() ? values : Json::object()}};
    return WriteWhole(file, all.dump(4) + "\n");
}

fs::path ProposedWorkspace(const fs::path& folder) {
    fs::path name = folder.has_filename() ? folder.filename() : fs::path(L"drive");
    return folder.parent_path() / (name += kWorkspaceEnding);
}

} // namespace next
