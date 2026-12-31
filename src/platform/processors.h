#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <span>
#include <vector>

namespace next {

/// One core of the computer, with the processors that share it.
struct Core {
    uint64_t processors = 0;
    /// Higher is faster, on a computer whose cores are not all the same.
    int speed = 0;
};

/// The cores of this computer, and none on one with more than 64 processors, where Windows counts them in groups.
std::vector<Core> CoresOfComputer();

/// The processors that stay free of the programs of the agents: the two first of the fastest cores, whole, because two programs on one
/// core slow each other down. The first ones, because there Windows does the work of the devices. Never more than a half: a small
/// computer leaves one core. With 3 or 4 processors only one is left out, because a build with the half of them would take twice as
/// long, and with 2 or less none, because the priority is what helps there.
constexpr uint64_t LeftForThePerson(std::span<const Core> cores) {
    constexpr int kCores = 2, kFew = 4, kTooFew = 2;
    int all = 0, fastest = 0;
    for (const Core& core : cores) all += std::popcount(core.processors), fastest = std::max(fastest, core.speed);
    uint64_t left = 0;
    int taken = 0;
    for (const Core& core : cores) {
        if (core.speed != fastest || taken == kCores || all <= kTooFew) continue;
        if (all <= kFew) return core.processors & (~core.processors + 1);
        if (std::popcount(left | core.processors) * 2 > all) break;
        left |= core.processors, ++taken;
    }
    return left;
}

/// The half of the computer that stays free while the person is at it: whole cores, the fastest first, and of those the first ones. Never
/// more than a half, and with few processors what LeftForThePerson leaves.
constexpr uint64_t HalfForThePerson(std::span<const Core> cores) {
    constexpr int kFew = 4;
    int all = 0, fastest = 0;
    for (const Core& core : cores) all += std::popcount(core.processors), fastest = std::max(fastest, core.speed);
    if (all <= kFew) return LeftForThePerson(cores);
    uint64_t half = 0;
    for (int speed = fastest; speed >= 0; --speed)
        for (const Core& core : cores)
            if (core.speed == speed && std::popcount(half | core.processors) * 2 <= all) half |= core.processors;
    return half;
}

/// Up to this limit, in percent of the computer, the agents have enough with their half.
inline constexpr double kHalfOfComputer = 50;

/// What stays free while the person is at it, with the limit that they chose for the agents, and 0 is none. Above a half the agents get as
/// many whole cores as it asks for, from the half of the person the slowest first, and of those the last ones. Never what LeftForThePerson
/// leaves, so on a small computer they reach less than the limit.
constexpr uint64_t FreeForThePerson(std::span<const Core> cores, double limit) {
    const uint64_t half = HalfForThePerson(cores);
    if (limit > 0 && limit <= kHalfOfComputer) return half;
    int all = 0, fastest = 0;
    for (const Core& core : cores) all += std::popcount(core.processors), fastest = std::max(fastest, core.speed);
    const int most = limit > 0 ? static_cast<int>(all * (100 - limit) / 100) : 0;
    uint64_t free = LeftForThePerson(cores);
    for (int speed = fastest; speed >= 0; --speed)
        for (const Core& core : cores) {
            if (core.speed != speed || !(core.processors & half & ~free)) continue;
            if (std::popcount(free | core.processors) > most) return free;
            free |= core.processors;
        }
    return free;
}

/// The most that they can use, in percent of the computer: the limit, or less when their processors are fewer. 0 is no limit, and no
/// processors are all of them.
constexpr double MostInReach(double limit, uint64_t processors, int all) {
    const double reach = processors ? std::popcount(processors) * 100.0 / all : 0;
    return limit > 0 && reach > 0 ? std::min(limit, reach) : std::max(limit, reach);
}

} // namespace next
