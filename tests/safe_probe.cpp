// Tells for each use of a tool if the editor may say yes by itself, for test_safe_yes.py.
//   safe_probe <folder>   takes a list of [mode, tool, kind, input, paths] on stdin and gives a list of true and false
#include "agent/safe_yes.h"
#include "platform/files.h"
#include <iostream>
#include <iterator>

int main(int count, char** given) {
    if (count < 2) return 1;
    const next::Json uses = next::Json::parse(std::string(std::istreambuf_iterator<char>(std::cin), {}));
    next::Json said = next::Json::array();
    for (const next::Json& use : uses) said.push_back(next::IsSafeUse(next::PathFrom(given[1]), use[0], {use[1], use[2], use[3], use[4].get<std::vector<std::string>>()}));
    std::cout << said.dump();
}
