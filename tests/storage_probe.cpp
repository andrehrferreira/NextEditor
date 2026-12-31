// Asks platform/process.cpp for the variables of a program while a disk does not answer. Built by tests/test_storage.py.
#include "platform/process.h"
#include <chrono>
#include <cstdio>
#include <string_view>
#include <thread>

using namespace std::chrono_literals;

namespace {

bool Has(std::wstring_view variable) { return next::OwnVariables().contains(variable); }

double SecondsOf(auto work) {
    const auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

} // namespace

int main() {
    bool isEarly = false, isLate = false, isNew = false, isOld = false;
    next::GiveVariables([](const next::GivenVariables& before) {
        if (!before.empty()) return before;
        std::this_thread::sleep_for(5s);
        return next::GivenVariables{{L"NEXT_PROBE", L"slow"}};
    });
    const double first = SecondsOf([&] { isEarly = Has(L"NEXT_PROBE="); }), second = SecondsOf([] { Has(L"NEXT_PROBE="); });
    std::this_thread::sleep_for(3s);
    isLate = Has(L"NEXT_PROBE=slow");

    next::GiveVariables([](const next::GivenVariables&) {
        std::this_thread::sleep_for(1s);
        return next::GivenVariables{{L"NEXT_PROBE", L"old"}};
    });
    next::GiveVariables([](const next::GivenVariables& before) { return before.empty() ? next::GivenVariables{{L"NEXT_PROBE", L"new"}} : before; });
    isNew = Has(L"NEXT_PROBE=new");
    std::this_thread::sleep_for(2s);
    isOld = Has(L"NEXT_PROBE=old");
    std::printf(R"({"first": %f, "second": %f, "early": %d, "late": %d, "new": %d, "old": %d})", first, second, isEarly, isLate, isNew, isOld);
}
