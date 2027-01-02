#include "nexthost/lend/uses.h"
#include "platform/files.h"
#include <cstdio>

/// For tests/test_lend_limits.py: reads {"folder", "steps": [[what, ...]]} and writes the answer of each step as one list. "read" is a host
/// that begins: nothing of the one before is left but the disk. "as" names the kind of the steps after it, the 3D script before that.
int main(int count, char** values) {
    using namespace next;
    if (count != 2) return 2;
    const Json asked = Json::parse(ReadFile(PathFrom(values[1])));
    lend::Uses uses;
    std::string kind = lend::kScript;
    Json answers = Json::array();
    for (const Json& step : asked.at("steps")) {
        const std::string what = step.at(0);
        const auto text = [&](size_t at) { return step.at(at).get<std::string>(); };
        Json answer;
        if (what == "read") answer = uses.Read(PathFrom(asked.at("folder")), step.at(1));
        else if (what == "as") kind = text(1);
        else if (what == "limit") answer = uses.SetLimit(text(1), kind, {step.at(2), step.at(3)}, step.at(4));
        else if (what == "away") answer = uses.SetOnlyAway(step.at(1));
        else if (what == "forget") answer = uses.Forget(text(1));
        else if (what == "why") answer = uses.WhyNot(text(1), kind, step.at(2), step.at(3));
        else if (what == "used") {
            const lend::Minutes used = uses.Used(text(1), kind, step.at(2));
            answer = {used.day, used.week};
        } else if (what == "take") answer = uses.Take({.id = text(1), .person = text(2), .name = "Bia", .pc = text(3), .kind = kind, .most = step.at(4), .asked = step.at(5), .more = {{"words", "a red door"}, {"line", step.size() > 6 ? step.at(6) : Json::object()}}});
        else if (what == "begin") answer = uses.Begin(text(1), step.at(2));
        else if (what == "close") answer = uses.Close(text(1), step.at(2), text(3));
        else if (what == "open") {
            answer = Json::array();
            for (const lend::Uses::Open& open : uses.All()) answer.push_back(open.id);
        } else if (what == "newest") {
            answer = Json::array();
            for (const lend::Uses::Line& line : uses.Newest(step.at(1), text(2), lend::GroupOf(kind))) answer.push_back(lend::ToJson(line));
        } else if (what == "sums") {
            answer = Json::array();
            for (const lend::Uses::Sum& sum : uses.Sums(step.at(1), lend::GroupOf(kind))) answer.push_back({sum.person, sum.kind, sum.day, sum.week, sum.month});
        } else if (what == "state") answer = {{"onlyAway", uses.IsOnlyAway()}, {"people", uses.People()}};
        else return 3;
        answers.push_back(std::move(answer));
    }
    std::puts(answers.dump().c_str());
    return 0;
}
