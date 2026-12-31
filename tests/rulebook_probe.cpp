// Runs the part of src/rulebook that needs no window, for test_rulebook.py. Answers with one JSON.
//   rulebook_probe find | look FOLDER | install FOLDER | lessons FOLDER | brief FOLDER CONVERSATION start|next REQUEST
#include "platform/files.h"
#include "platform/json_text.h"
#include "rulebook/lessons.h"
#include "rulebook/rulebook_program.h"
#include <cstdio>
#include <string>
#include <vector>

using namespace next;

int main(int count, char** given) {
    const std::vector<std::string> arguments(given + 1, given + count);
    const std::string what = arguments.empty() ? "" : arguments[0];
    const std::filesystem::path folder = arguments.size() > 1 ? PathFrom(arguments[1]) : std::filesystem::path();
    Json answer = Json::object();
    if (what == "find") {
        const RulebookProgram program = FindRulebook();
        answer = {{"found", program.IsFound()}, {"version", program.version}};
    } else if (what == "look") {
        const RulebookFolder found = LookAtFolder(folder);
        answer = {{"installed", found.isInstalled}, {"never", found.never}};
    } else if (what == "install") {
        const RulebookInstall install = InstallRulebook(FindRulebook(), folder, {});
        answer = {{"problem", install.problem}, {"made", install.made}, {"changed", install.changed}};
    } else if (what == "lessons") {
        answer = Json::array();
        for (const Lesson& each : ReadLessons(folder))
            answer.push_back({{"kind", static_cast<int>(each.kind)}, {"title", each.title}, {"path", each.path}, {"subjects", each.subjects}, {"seen", each.seen}, {"cameBack", each.cameBack}, {"proven", each.isProven}, {"retired", each.isRetired}});
    } else if (what == "brief" && arguments.size() == 5) {
        answer = {{"text", AgentBrief(FindRulebook(), {.folder = folder, .conversation = arguments[2], .request = arguments[4], .isStart = arguments[3] == "start"})}};
    } else {
        return 2;
    }
    std::puts(answer.dump(-1, ' ', true, Json::error_handler_t::replace).c_str());
    return 0;
}
