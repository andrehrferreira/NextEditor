// A window without the editor, for test_keep.py: it has one program through a keeper, as a conversation will have it, and does what
// the lines on its input say. Each answer is one line of JSON.
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/guard.h"
#include "platform/json_text.h"
#include "platform/kept_process.h"
#include "platform/programs.h"
#include "remote/host_copy.h"
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <windows.h>

/// The log of the editor, which would bring the reports of crashes with it.
void next::WriteLog(std::string_view level, std::string_view source, std::string_view text) { std::fprintf(stderr, "%s %s %s\n", std::string(level).c_str(), std::string(source).c_str(), std::string(text).c_str()); }

using namespace next;

namespace {

KeptProcess g_kept;

std::filesystem::path PathIn(const Json& said, const char* name) {
    const std::string text = said.value(name, "");
    return std::u8string(text.begin(), text.end());
}

Json Start(const Json& said) {
    KeeperPlace place{.keeper = PathIn(said, "keeper"), .store = PathIn(said, "store"), .ceiling = said.value("ceiling", "")};
    place.hours = said.value("hours", 0.1), place.owner = said.value("owner", 0UL);
    return g_kept.Start(place, PathIn(said, "program"), said.value("arguments", std::vector<std::string>()), PathIn(said, "folder"));
}

/// The next lines, as many as asked. Fewer when the program ended, or after 20 seconds.
Json Read(size_t count) {
    Json lines = Json::array();
    for (const ULONGLONG giveUp = GetTickCount64() + 20000; lines.size() < count && g_kept.IsRunning() && GetTickCount64() < giveUp; Sleep(5))
        for (std::string& line : g_kept.ReadLines()) lines.push_back(std::move(line));
    return lines;
}

Json State() {
    return {{"running", g_kept.IsRunning()}, {"code", g_kept.ExitCode()}, {"process", g_kept.Id()}, {"keeper", g_kept.Keeper()}, {"last", g_kept.LastLine()}, {"taken", g_kept.IsTaken()}, {"takesInput", g_kept.TakesInput()}, {"problem", g_kept.Problem()}};
}

/// What the guard of the agents does with a program: whose it is, and why it does not end it.
Json Guarded(const Json& said) {
    const std::string name = "Local\\NextEditor-agents-" + said.value("ceiling", "");
    const HANDLE job = OpenJobObjectW(JOB_OBJECT_QUERY, FALSE, std::wstring(name.begin(), name.end()).c_str());
    const GuardLook look = SensesOfComputer()->Look(job, 0, true);
    for (const GuardProgram& each : look.programs)
        if (each.id == said.value("process", 0UL)) return {{"agent", AgentOf(look.programs, each).id}, {"refuses", EndProgramOf(job, each)}};
    return nullptr;
}

Json Answer(const std::string& word, const Json& said) {
    if (word == "start") return Start(said);
    if (word == "attach") return g_kept.Attach(said.value("keeper", ""), said.value("after", uint64_t{0}));
    if (word == "copy") return PathText(CopyOfHost(PathIn(said, "store")));
    if (word == "read") return Read(said.get<size_t>());
    if (word == "send") g_kept.SendLine(said.get<std::string>());
    else if (word == "last") g_kept.SendAllAndClose(said.get<std::string>());
    else if (word == "have") g_kept.Have(said.get<uint64_t>());
    else if (word == "leave") g_kept.Leave();
    else if (word == "kill") g_kept.Kill();
    else if (word == "end") g_kept.Attach(said.value("keeper", ""), 0), g_kept.Kill();
    else if (word == "guard") return Guarded(said);
    return State();
}

} // namespace

int main() {
    for (std::string line; std::getline(std::cin, line);) {
        const size_t end = line.find(' ');
        std::printf("%s\n", Answer(line.substr(0, end), end == std::string::npos ? Json() : Json::parse(line.substr(end + 1))).dump().c_str());
        std::fflush(stdout);
    }
    return EXIT_SUCCESS;
}
