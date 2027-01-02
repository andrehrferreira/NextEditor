#include "nexthost/services/lent_work.h"
#include "nexthost/services/questions.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include <cstdio>
#include <exception>

/// For tests/test_lent_work.py: reads [{"kind", "pictures", "text"}] and writes for each {"why"}, or {"again", "most", "count"}: the
/// work as it is written again, and what it takes. `kind` is the number of it in Kind.
int main(int count, char** values) {
    using namespace next;
    if (count != 2) return 2;
    Json answers = Json::array();
    for (const Json& each : Json::parse(ReadFile(PathFrom(values[1])))) {
        try {
            const services::LentWork read = services::ReadWork(each.at("text").get<std::string>(), static_cast<services::Kind>(each.at("kind").get<int>()), each.at("pictures"));
            answers.push_back({{"again", services::WriteWork(read.work, read.count)}, {"most", services::MostOf(read.work, read.count)}, {"count", read.count}});
        } catch (const std::exception& wrong) { answers.push_back({{"why", wrong.what()}}); }
    }
    std::puts(answers.dump().c_str());
    return 0;
}
