#include "terminal/shell_kinds.h"
#include "platform/files.h"
#include "platform/process.h"
#include "settings/settings.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <cwchar>
#include <optional>
#include <tuple>
#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#else
#include <cstdlib>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

#ifdef _WIN32
/// PowerShell has a folder of its own, which its process does not know. So each prompt of these sessions says it too, before the
/// one of the person, whose files and settings stay as they are. A drive that is not of files, such as HKCU:, gives the last one
/// that is. @ref Microsoft "Tutorial: Open a new tab or pane in the same directory"
constexpr const char* kSayFolder = "$NextEditorPrompt = $function:prompt; function prompt { $text = & $NextEditorPrompt; "
                                   "try { $Host.UI.Write([char]27 + ']9;9;' + $ExecutionContext.SessionState.Path.CurrentFileSystemLocation.ProviderPath + [char]7) } catch {}; $text }";

/// A text of the registry, empty when it is not there.
std::wstring RegistryText(HKEY root, const std::wstring& key, const wchar_t* name) {
    wchar_t text[MAX_PATH] = {};
    DWORD size = sizeof text;
    return RegGetValueW(root, key.c_str(), name, RRF_RT_REG_SZ, nullptr, text, &size) == ERROR_SUCCESS ? text : L"";
}

fs::path FindGitBash() {
    for (const HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        const fs::path folder = RegistryText(root, L"SOFTWARE\\GitForWindows", L"InstallPath");
        std::error_code problem;
        if (const fs::path bash = folder / "bin" / "bash.exe"; !folder.empty() && fs::exists(bash, problem)) return bash;
    }
    return {};
}

/// The distributions of WSL, from the registry because its own program can take seconds to answer.
std::vector<std::string> Distributions() {
    const std::wstring place = L"Software\\Microsoft\\Windows\\CurrentVersion\\Lxss";
    std::vector<std::string> names;
    HKEY list = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, place.c_str(), 0, KEY_READ, &list) != ERROR_SUCCESS) return names;
    wchar_t key[MAX_PATH] = {};
    for (DWORD i = 0, size = MAX_PATH; RegEnumKeyExW(list, i, key, &size, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS; ++i, size = MAX_PATH) {
        const std::string name = PathText(RegistryText(HKEY_CURRENT_USER, place + L"\\" + key, L"DistributionName"));
        if (!name.empty() && !name.starts_with("docker-desktop")) names.push_back(name); // those have no shell for a person
    }
    RegCloseKey(list);
    std::ranges::sort(names);
    return names;
}

/// A PowerShell of version 6 or later. The preference is for 64 bits first, and then for the version.
struct PowerShell {
    bool is64 = false;
    std::array<int, 3> version{};
    fs::path program;
};

/// Reads "...\Microsoft.PowerShell_7.5.4.0_x64__8wekyb3d8bbwe\pwsh.exe", where the link of a Store package leads to. Nothing
/// when the file is not such a link. It has no bytes of its own, and most calls that read a file refuse it.
/// @ref Microsoft "[MS-FSCC] Reparse Tags", IO_REPARSE_TAG_APPEXECLINK
std::optional<PowerShell> ReadStoreLink(const fs::path& file) {
    const HANDLE link = CreateFileW(file.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (link == INVALID_HANDLE_VALUE) return {};
    constexpr DWORD kStoreLink = 0x8000001B;
    constexpr size_t kHeader = 12; // the tag, the length and the version, before its strings
    std::vector<char> data(16 * 1024); // the longest that Windows keeps
    DWORD size = 0;
    const BOOL isRead = DeviceIoControl(link, FSCTL_GET_REPARSE_POINT, nullptr, 0, data.data(), static_cast<DWORD>(data.size()), &size, nullptr);
    CloseHandle(link);
    DWORD tag = 0;
    std::memcpy(&tag, data.data(), sizeof tag);
    if (!isRead || tag != kStoreLink || size <= kHeader) return {};
    std::wstring text((size - kHeader) / sizeof(wchar_t), L'\0');
    std::memcpy(text.data(), data.data() + kHeader, text.size() * sizeof(wchar_t));
    PowerShell found{true, {}, file};
    for (size_t at = text.find(L'_'); at != std::wstring::npos; at = text.find(L'_', at + 1)) {
        wchar_t* end = text.data() + at;
        std::array<int, 3> version{};
        for (int& part : version) part = *end ? static_cast<int>(std::wcstol(end + 1, &end, 10)) : 0;
        if (*end != L'.') continue; // the fourth number follows
        found.version = version;
        found.is64 = text.find(L"_x86_", at) == std::wstring::npos;
        break;
    }
    return found;
}

std::array<int, 3> VersionOf(const fs::path& program) {
    std::vector<char> data(GetFileVersionInfoSizeW(program.c_str(), nullptr));
    void* found = nullptr;
    UINT size = 0;
    if (data.empty() || !GetFileVersionInfoW(program.c_str(), 0, static_cast<DWORD>(data.size()), data.data()) || !VerQueryValueW(data.data(), L"\\", &found, &size)) return {};
    const auto& version = *static_cast<const VS_FIXEDFILEINFO*>(found);
    return {HIWORD(version.dwFileVersionMS), LOWORD(version.dwFileVersionMS), HIWORD(version.dwFileVersionLS)};
}

/// The newest one of 64 bits: of its installer, of the Store or of the PATH. One of 32 bits only when there is no other.
fs::path FindPowerShell() {
    constexpr const wchar_t* kName = L"pwsh.exe";
    std::vector<fs::path> places;
    for (const wchar_t* variable : {L"ProgramW6432", L"ProgramFiles", L"ProgramFiles(x86)"}) {
        const wchar_t* programs = _wgetenv(variable);
        std::error_code problem;
        if (!programs) continue;
        for (const fs::directory_entry& each : fs::directory_iterator(fs::path(programs) / "PowerShell", problem))
            if (PathText(each.path().filename()).find_first_not_of("0123456789") == std::string::npos) places.push_back(each.path() / kName); // "7", and not "7-preview"
    }
    if (const wchar_t* local = _wgetenv(L"LOCALAPPDATA")) places.push_back(fs::path(local) / "Microsoft" / "WindowsApps" / kName);
    places.push_back(FindProgram(kName));
    PowerShell best;
    for (const fs::path& place : places) {
        if (GetFileAttributesW(place.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        DWORD kind = 0;
        std::optional<PowerShell> found = ReadStoreLink(place);
        if (!found) found = PowerShell{GetBinaryTypeW(place.c_str(), &kind) && kind == SCS_64BIT_BINARY, VersionOf(place), place};
        if (best.program.empty() || std::tie(found->is64, found->version) > std::tie(best.is64, best.version)) best = std::move(*found);
    }
    return best.program;
}
#endif

} // namespace

std::vector<ShellKind> FindShells() {
    std::vector<ShellKind> kinds;
#ifdef _WIN32
    fs::path powershell = FindPowerShell();
    if (powershell.empty()) powershell = FindProgram(L"powershell.exe");
    if (!powershell.empty()) kinds.push_back({"PowerShell", powershell, {"-NoLogo", "-NoExit", "-Command", kSayFolder}, FolderFrom::Text});
    if (const fs::path prompt = FindProgram(L"cmd.exe"); !prompt.empty()) kinds.push_back({"Command Prompt", prompt, {}, FolderFrom::Process});
    if (const fs::path bash = FindGitBash(); !bash.empty()) kinds.push_back({"Git Bash", bash, {"--login", "-i"}, FolderFrom::Child});
    if (const fs::path linux = FindProgram(L"wsl.exe"); !linux.empty())
        for (const std::string& name : Distributions()) kinds.push_back({name + " (WSL)", linux, {"-d", name}, FolderFrom::Nobody});
#else
    auto add = [&](const std::string& name, const fs::path& prog, std::vector<std::string> args) {
        if (prog.empty()) return;
        if (std::ranges::any_of(kinds, [&](const ShellKind& k) { return k.program == prog; })) return;
        kinds.push_back({name, prog, std::move(args), FolderFrom::Process});
    };
    if (const char* env = std::getenv("SHELL"); env && *env) {
        const fs::path shell(env);
        std::error_code ec;
        if (fs::exists(shell, ec)) add(PathText(shell.filename()), shell, {"-i"});
    }
    add("bash", FindProgram(L"bash"), {"-i"});
    add("zsh", FindProgram(L"zsh"), {"-i"});
    add("sh", FindProgram(L"sh"), {});
#endif
    return kinds;
}

ShellKind UsualShell() {
    const std::vector<ShellKind> kinds = FindShells();
    const std::string& wanted = GetSettings().Text("terminal.shell");
    const auto found = std::ranges::find_if(kinds, [&](const ShellKind& kind) { return kind.name == wanted || (wanted == "WSL" && kind.name.ends_with("(WSL)")); });
    return found != kinds.end() ? *found : kinds.empty() ? ShellKind{"Terminal", {}, {}, FolderFrom::Nobody} : kinds.front();
}

} // namespace next
