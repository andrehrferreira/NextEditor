#include "app/entry.h"
#include "platform/files.h"
#include "platform/programs.h"
#include <cstdio>
#include <windows.h>

#include <shellapi.h>

namespace next {

const SystemWords kSystemWords = {
    .refused = "Windows did not accept it: ",
    .registered = "The menu of the Explorer has \"Open with NextEditor\" now, and new terminals have the command \"next\"",
    .unregistered = "The menu of the Explorer and the command \"next\" are gone",
    .noMenu = "Windows has none",
    .sessionEnds = "Windows ends the session",
    .graphics = "Direct3D 11 is required.",
    .bin = "the Recycle Bin",
    .moveToBin = "Move to Recycle Bin",
    .reveal = "Reveal in File Explorer",
    .agentLimit = ". Click for the settings, where Agent has the limit",
};

/// A program with a window starts without a terminal, so it takes the one of its parent. There is none after a double click.
bool Print(const std::string& text) {
    const HANDLE given = GetStdHandle(STD_OUTPUT_HANDLE);
    const bool isRedirected = given && given != INVALID_HANDLE_VALUE && GetFileType(given) != FILE_TYPE_UNKNOWN;
    if (!isRedirected && (!AttachConsole(ATTACH_PARENT_PROCESS) || !freopen("CONOUT$", "w", stdout))) return false;
    std::printf("%s%s\n", isRedirected ? "" : "\n", text.c_str());
    std::fflush(stdout);
    return true;
}

void ShowMessage(const std::string& text, bool isProblem) { MessageBoxW(nullptr, PathFrom(text).c_str(), L"NextEditor", isProblem ? MB_ICONERROR : MB_OK); }

} // namespace next

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int count = 0;
    wchar_t** values = CommandLineToArgvW(GetCommandLineW(), &count);
    std::vector<std::string> arguments;
    for (int i = 1; i < count; ++i) arguments.push_back(next::Utf8(values[i]));
    LocalFree(values);
    return next::RunEditor(arguments);
}
