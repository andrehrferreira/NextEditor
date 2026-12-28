#include "platform/processors.h"
#include "platform/files.h"
#include <cstdlib>
#include <string>

namespace next {
namespace {

/// The most that Core can say.
constexpr int kMostProcessors = 64;

/// The processors of a list of Linux, such as "0-3,8". False when one of them does not fit.
bool Read(const std::filesystem::path& file, uint64_t& processors) {
    const std::string text = ReadFile(file);
    processors = 0;
    for (const char* at = text.c_str(); *at >= '0' && *at <= '9';) {
        char* end = nullptr;
        const long first = std::strtol(at, &end, 10);
        const long last = *end == '-' ? std::strtol(end + 1, &end, 10) : first;
        if (last >= kMostProcessors) return false;
        for (long each = first; each <= last; ++each) processors |= 1ull << each;
        at = *end == ',' ? end + 1 : end;
    }
    return true;
}

} // namespace

std::vector<Core> CoresOfComputer() {
    std::vector<Core> cores;
    uint64_t online = 0, slow = 0;
    if (!Read("/sys/devices/system/cpu/online", online)) return cores;
    Read("/sys/devices/cpu_atom/cpus", slow); // only a processor with two kinds of cores has it
    uint64_t taken = 0;
    for (int each = 0; each < kMostProcessors; ++each) {
        const uint64_t one = 1ull << each;
        if (!(online & one) || (taken & one)) continue;
        uint64_t core = 0;
        Read("/sys/devices/system/cpu/cpu" + std::to_string(each) + "/topology/thread_siblings_list", core);
        core = (core | one) & online;
        taken |= core;
        cores.push_back({core, slow & one ? 0 : 1});
    }
    return cores;
}

} // namespace next
