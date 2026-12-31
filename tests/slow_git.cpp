/// A git that waits when a test wants it: a storage page that counts, or a move in its middle, holds still that way. All that it is
/// asked goes to the true git. SLOW_GIT_TRUE is that one, and SLOW_GIT_HOLD a file with "folder <name>" or "link <name>": the question
/// if that folder is ignored waits until the file is away. "link" waits only when it is a link by then, as after the swap of a move.
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <windows.h>

namespace {

std::wstring Variable(const wchar_t* name) {
    wchar_t text[MAX_PATH * 2];
    return {text, GetEnvironmentVariableW(name, text, static_cast<DWORD>(std::size(text)))};
}

bool Holds(const std::filesystem::path& hold, const wchar_t* asked) {
    std::ifstream file(hold);
    std::string kind, name;
    file >> kind >> name;
    if (name.empty() || std::filesystem::path(name) != asked) return false;
    const DWORD attributes = GetFileAttributesW(asked);
    return kind == "folder" || (attributes != INVALID_FILE_ATTRIBUTES && attributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

} // namespace

int wmain(int count, wchar_t** arguments) {
    const std::filesystem::path hold = Variable(L"SLOW_GIT_HOLD");
    if (count > 2 && !std::wcscmp(arguments[1], L"check-ignore"))
        while (Holds(hold, arguments[count - 1])) Sleep(20);

    const wchar_t* rest = GetCommandLineW();
    for (bool isQuoted = false; *rest && (isQuoted || *rest != L' '); ++rest) isQuoted ^= *rest == L'"';
    std::wstring line = L"\"" + Variable(L"SLOW_GIT_TRUE") + L"\"" + rest;
    STARTUPINFOW start{.cb = sizeof(start)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &start, &process)) return 99;
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = 99;
    GetExitCodeProcess(process.hProcess, &code);
    return static_cast<int>(code);
}
