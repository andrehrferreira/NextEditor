// The guard of the agents without the editor, for test_guard.py: its rules with any numbers, what it measures, and how it ends a
// program. The programs of the tests only sleep, and this is them too.
#include "platform/crash_report.h"
#include "platform/guard.h"
#include "platform/json_text.h"
#include "platform/process.h"
#include "platform/programs.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <windows.h>

/// The log of the editor, which would bring the reports of crashes with it.
void next::WriteLog(std::string_view level, std::string_view source, std::string_view text) { std::fprintf(stderr, "%s %s %s\n", std::string(level).c_str(), std::string(source).c_str(), std::string(text).c_str()); }

using namespace next;

namespace {

constexpr double kGigabyte = 1 << 30;
constexpr DWORD kLongestSleep = 120000; // milliseconds, for the case that the test is gone

GuardProgram ProgramFrom(const Json& said) {
    return {.id = said["id"], .parent = said.value("parent", 0UL), .born = said.value("born", 1ULL), .name = said.value("name", "tool.exe"), .memory = said.value("memory", 0.0) * kGigabyte, .worked = said.value("worked", 0.0), .isOfAgents = said.value("ofAgents", false)};
}

/// Each look of the scene goes to the rules, and what they answer is told with the time of the look.
Json Rules(const Json& scene) {
    constexpr const char* kNames[] = {"none", "slow", "back", "end", "leave"};
    const GuardLimits limits{scene.value("on", true), scene.value("memory", 5.0), scene.value("start", 5.0), scene.value("late", 1.0)};
    GuardRules rules(scene.value("isSlow", false));
    Json steps = Json::array(), asked = Json::array();
    for (const Json& said : scene["looks"]) {
        GuardLook look{.now = said["now"], .memory = 64 * kGigabyte, .free = said.value("free", 32.0) * kGigabyte, .promise = said.value("promise", 32.0) * kGigabyte, .late = said.value("late", 0.0), .start = said.value("start", 0.0), .running = said.value("running", 1)};
        if (rules.NeedsPrograms()) {
            asked.push_back(look.now);
            for (const Json& each : said["programs"]) look.programs.push_back(ProgramFrom(each));
        }
        const GuardStep step = rules.Look(look, limits);
        if (step.kind == GuardStep::Kind::None) continue;
        steps.push_back({{"at", look.now}, {"kind", kNames[static_cast<int>(step.kind)]}, {"id", step.program.id}, {"name", step.program.name}, {"reason", step.reason}, {"deed", step.deed}, {"agent", AgentOf(look.programs, step.program).id}});
        if (step.kind == GuardStep::Kind::End && scene.value("refuses", 0UL) == step.program.id) rules.Refuse(step.program);
    }
    return {{"steps", steps}, {"asked", asked}};
}

/// What the guard sees of this computer, two looks with a second between them.
Json Senses(HANDLE job) {
    const std::unique_ptr<GuardSenses> senses = SensesOfComputer();
    senses->Look(job, 0, false);
    Sleep(1000);
    const GuardLook look = senses->Look(job, 0.25, true);
    Json programs = Json::array();
    for (const GuardProgram& each : look.programs)
        if (each.isOfAgents) programs.push_back(each.id);
    return {{"memory", look.memory / kGigabyte}, {"free", look.free / kGigabyte}, {"promise", look.promise / kGigabyte}, {"late", look.late}, {"start", look.start}, {"running", look.running}, {"all", look.programs.size()}, {"ofAgents", programs}};
}

/// Starts a program after a line on the input, tells its id, and goes on until the input ends. Then the program ends too.
int StartOne(const std::string& program, const std::vector<std::string>& arguments) {
    std::string line;
    std::getline(std::cin, line);
    ChildProcess child;
    if (!child.Start(program, arguments, {}, {}, [](void*) {})) return EXIT_FAILURE;
    std::printf("%lu\n", child.Id());
    std::fflush(stdout);
    std::getline(std::cin, line);
    return EXIT_SUCCESS;
}

HANDLE JobNamed(const std::string& name) { return OpenJobObjectW(JOB_OBJECT_QUERY, FALSE, std::wstring(name.begin(), name.end()).c_str()); }

} // namespace

int main(int count, char** values) {
    const std::vector<std::string> given(values + 1, values + count);
    if (given.empty()) return EXIT_FAILURE;
    const std::string& command = given[0];
    if (command == "sleep") return Sleep(kLongestSleep), EXIT_SUCCESS;
    if (command == "parent") return StartOne(given.at(1), {given.begin() + 2, given.end()});
    Json answer;
    if (command == "rules") {
        std::ifstream file(given.at(1));
        answer = Rules(Json::parse(file));
    }
    if (command == "senses") answer = Senses(JobNamed(given.at(1)));
    if (command == "born")
        for (const Program& each : ReadPrograms())
            if (std::to_string(each.id) == given.at(1)) answer = each.born;
    if (command == "end") answer = EndProgramOf(JobNamed(given.at(1)), {.id = std::strtoul(given.at(2).c_str(), nullptr, 10), .born = std::strtoull(given.at(3).c_str(), nullptr, 10), .name = ""});
    std::printf("%s\n", answer.dump().c_str());
    return EXIT_SUCCESS;
}
