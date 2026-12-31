/// Stands for msiexec in the check of the updater, because no test installs anything. Like msiexec, it ends with 1639, "invalid
/// command line", when a switch is in quotes. Beside its file: given.txt gets the line it was given, "code" says how it ends, and
/// "puts" names a file that an installation which ends well writes.
#include <filesystem>
#include <fstream>
#include <string>
#include <windows.h>

int wmain() {
    wchar_t own[32768];
    GetModuleFileNameW(nullptr, own, static_cast<DWORD>(std::size(own)));
    const std::filesystem::path folder = std::filesystem::path(own).parent_path();
    const std::wstring line = GetCommandLineW();
    std::ofstream(folder / "given.txt", std::ios::binary) << std::filesystem::path(line).string();
    for (const wchar_t* each : {L"\"/i\"", L"\"/qn\"", L"\"/passive\"", L"\"/norestart\""})
        if (line.find(each) != std::wstring::npos) return 1639;
    int code = 1;
    std::ifstream(folder / "code") >> code;
    std::string puts;
    std::getline(std::ifstream(folder / "puts"), puts);
    if (!code && !puts.empty()) std::ofstream(std::filesystem::path(std::u8string(puts.begin(), puts.end()))) << "new";
    return code;
}
