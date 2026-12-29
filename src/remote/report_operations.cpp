#include "app/app.h"
#include "platform/files.h"
#include "platform/reports.h"
#include "platform/secrets.h"
#include "remote/operations.h"
#include <algorithm>
#include <stdexcept>

/// What was left when the editor or the computer stopped, for the agents.
namespace next {
namespace {

constexpr size_t kLongestText = 60000;

std::optional<Json> Reports(App& app, RemoteCall& call) {
    const std::vector<CrashSummary> all = ListReports(app.reports);
    if (!call.Has("name")) {
        Json list = Json::array();
        for (const CrashSummary& each : all) list.push_back({{"name", PathText(each.folder.filename())}, {"what", each.what}, {"where", each.where}});
        return Json{{"folder", PathText(app.reports)}, {"reports", std::move(list)}};
    }
    const std::string name = call.Get<std::string>("name", "");
    const auto found = std::ranges::find_if(all, [&](const CrashSummary& each) { return PathText(each.folder.filename()) == name; });
    if (found == all.end()) throw std::runtime_error("There is no report " + name + ". Without a name, reports lists them");
    std::string text = HideSecrets(ReadFile(found->folder / "crash.txt"));
    const bool isCut = text.size() > kLongestText;
    if (isCut) text.resize(text.rfind('\n', kLongestText));
    return Json{{"name", name}, {"folder", PathText(found->folder)}, {"text", std::move(text)}, {"cut", isCut}};
}

} // namespace

std::vector<RemoteOperation> ReportOperations() {
    return {
        {"reports", "What was left when a window of the editor broke, stopped answering or was ended, or when the computer went off: the newest first, with what happened and where. With a name, "
                    "the text of that report: the calls or the last minutes, the commands of the agents that did not end, the programs that ran, and what Windows says. What is under Guesses is not proven.",
         R"({"name": {"type": "string", "description": "As the list gives it, such as 2026-01-31_10-20-30_1234"}})", {}, RemoteEffect::Reads, Reports},
    };
}

} // namespace next
