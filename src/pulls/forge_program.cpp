#include "pulls/forge_program.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <format>
#include <ranges>
#include <sstream>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

/// A program of the variable PATH, or where the installer puts it, also when the editor was opened by a program that does not know the
/// new PATH. Never one of the current folder, which can be one that the person only opened to read: Windows also takes an empty folder
/// in PATH, or one without a drive, for a place in it.
fs::path FindProgram(bool isGitLab) {
#ifdef _WIN32
    std::wstring folders(32767, L'\0');
    folders.resize(GetEnvironmentVariableW(L"PATH", folders.data(), static_cast<DWORD>(folders.size())));
    std::wstring whole;
    for (const auto each : std::views::split(folders, L';'))
        if (const fs::path folder(std::wstring(each.begin(), each.end())); folder.is_absolute()) whole += folder.wstring() + L";";
    wchar_t path[MAX_PATH] = {};
    const DWORD size = whole.empty() ? 0 : SearchPathW(whole.c_str(), isGitLab ? L"glab.exe" : L"gh.exe", nullptr, MAX_PATH, path, nullptr);
    if (size && size < MAX_PATH) return path;
    std::error_code problem;
    for (const wchar_t* name : {L"ProgramFiles", L"ProgramFiles(x86)", L"LOCALAPPDATA"})
        if (const wchar_t* folder = _wgetenv(name))
            for (const wchar_t* inside : {isGitLab ? L"glab/glab.exe" : L"GitHub CLI/gh.exe", isGitLab ? L"Programs/glab/glab.exe" : L"Programs/GitHub CLI/gh.exe"})
                if (const fs::path program = fs::path(folder) / inside; fs::is_regular_file(program, problem)) return program;
    return {};
#else
    return next::FindProgram(isGitLab ? L"glab" : L"gh");
#endif
}

} // namespace

ProgramResult RunForge(const ForgePrograms& programs, bool isGitLab, std::vector<std::string> arguments, const std::string& input, size_t mostOutput) {
    fs::path program = programs.script.empty() ? FindProgram(isGitLab) : FindPython();
    if (program.empty()) return {};
    if (programs.isOff) return {1, "", isGitLab ? "glab is off in this window" : "gh is off in this window", false, false};
    if (!programs.script.empty()) arguments.insert(arguments.begin(), {"-X", "utf8", PathText(programs.script), isGitLab ? "glab" : "gh"});
    const std::wstring variables = VariablesWith({L"GH_HOST", L"GH_REPO", L"GH_DEBUG", L"DEBUG", L"GH_FORCE_TTY", L"GITLAB_HOST", L"GL_HOST", L"GITLAB_REPO", L"GITLAB_GROUP", L"GLAB_DEBUG_HTTP"},
                                                 {L"GH_PROMPT_DISABLED=1", L"GH_NO_UPDATE_NOTIFIER=1", L"NO_PROMPT=1", L"GLAB_CHECK_UPDATE=false", L"NO_COLOR=1"});
    return RunProgram(program, arguments, program.parent_path(), input, variables, mostOutput);
}

std::string WhyForgeFailed(const ProgramResult& result, bool isGitLab) {
    if (!result.started && !result.errors.empty()) return result.errors;
    if (!result.started) return isGitLab ? "glab was not found on this computer" : "gh was not found on this computer";
    std::istringstream lines(result.errors.empty() ? result.output : result.errors);
    for (std::string line; std::getline(lines, line);) {
        const size_t from = line.find_first_not_of(" \t\r"), to = line.find_last_not_of(" \t\r");
        if (from != std::string::npos && std::ranges::any_of(line, [](unsigned char letter) { return std::isalnum(letter); })) return line.substr(from, std::min<size_t>(to - from + 1, 300));
    }
    return std::format("{} ended with code {}", isGitLab ? "glab" : "gh", result.code);
}

} // namespace next
