#include "platform/processors.h"
#include <array>
#include <windows.h>

namespace next {
namespace {

template <int Count, int Threads, auto Rule = LeftForThePerson>
consteval uint64_t LeftOf(int slowFirst = 0) {
    Core cores[Count];
    for (int i = 0; i < Count; ++i) cores[i] = {((1ull << Threads) - 1) << (i * Threads), i < slowFirst ? 0 : 1};
    return Rule(cores);
}

template <int Count, int Threads>
consteval uint64_t HalfOf(int slowFirst = 0) { return LeftOf<Count, Threads, HalfForThePerson>(slowFirst); }

// 16 and 8 cores of two processors, 6 of one, then the small ones.
static_assert(LeftOf<16, 2>() == 0b1111 && LeftOf<8, 2>() == 0b1111 && LeftOf<6, 1>() == 0b11 && LeftOf<4, 2>() == 0b1111);
static_assert(LeftOf<3, 2>() == 0b11 && LeftOf<4, 1>() == 0b1 && LeftOf<2, 2>() == 0b1 && LeftOf<2, 1>() == 0 && LeftOf<1, 2>() == 0);
// The slow cores come first in the list, and the person keeps two of the fast ones.
static_assert(LeftOf<12, 1>(4) == 0b110000);

// While the person is there: the first 16 of 32 processors, whole cores of an odd number, and with few what is left at all times.
static_assert(HalfOf<16, 2>() == 0xFFFF && HalfOf<8, 2>() == 0xFF && HalfOf<6, 1>() == 0b111 && HalfOf<3, 2>() == 0b11);
static_assert(HalfOf<2, 2>() == 0b1 && HalfOf<4, 1>() == 0b1 && HalfOf<2, 1>() == 0 && HalfOf<1, 2>() == 0);
// The fast ones first, and slow ones only when the fast ones are less than a half.
static_assert(HalfOf<12, 1>(4) == 0b1111110000 && HalfOf<12, 1>(8) == 0b111100000011);

template <int Count, int Threads, int Limit>
consteval uint64_t FreeOf(int slowFirst = 0) {
    return LeftOf<Count, Threads, [](std::span<const Core> cores) { return FreeForThePerson(cores, Limit); }>(slowFirst);
}

/// What stays free with these limits: 40 and 50, then 80, then 100 and none.
template <int Count, int Threads>
consteval bool Frees(uint64_t half, uint64_t at80, uint64_t least) {
    return std::array{FreeOf<Count, Threads, 40>(), FreeOf<Count, Threads, 50>(), FreeOf<Count, Threads, 80>(), FreeOf<Count, Threads, 100>(), FreeOf<Count, Threads, 0>()} == std::array{half, half, at80, least, least};
}

// 32 processors: 80% are 26 of them. 16: two cores are more than the other 20%, so the agents have 12.
static_assert(Frees<16, 2>(0xFFFF, 0b111111, 0b1111) && Frees<8, 2>(0xFF, 0b1111, 0b1111) && Frees<16, 1>(0xFF, 0b111, 0b11));
// 8, 6, 4 and 2 processors, where two cores can be the whole half.
static_assert(Frees<4, 2>(0b1111, 0b1111, 0b1111) && Frees<8, 1>(0b1111, 0b11, 0b11) && Frees<3, 2>(0b11, 0b11, 0b11) && Frees<6, 1>(0b111, 0b11, 0b11));
static_assert(Frees<2, 2>(0b1, 0b1, 0b1) && Frees<4, 1>(0b1, 0b1, 0b1) && Frees<1, 2>(0, 0, 0) && Frees<2, 1>(0, 0, 0));
// Just above the half, and a limit between two cores gives the whole one.
static_assert(FreeOf<16, 2, 55>() == 0x3FFF && FreeOf<16, 2, 70>() == 0xFF);
// The slow cores of the half go first, and then the last ones of the fast ones.
static_assert(FreeOf<12, 1, 60>(8) == 0b111100000000 && FreeOf<12, 1, 75>(8) == 0b011100000000 && FreeOf<12, 1, 70>(4) == 0b1110000);

static_assert(MostInReach(80, 0xFFFFFFC0, 32) == 80 && MostInReach(80, 0xF0, 8) == 50 && MostInReach(40, 0xF0, 8) == 40);
static_assert(MostInReach(0, 0xFFFFFFF0, 32) == 87.5 && MostInReach(40, 0, 32) == 40 && MostInReach(0, 0, 32) == 0);

} // namespace

std::vector<Core> CoresOfComputer() {
    std::vector<Core> cores;
    DWORD size = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &size);
    std::vector<unsigned char> bytes(size);
    if (GetActiveProcessorGroupCount() > 1 || !GetLogicalProcessorInformationEx(RelationProcessorCore, reinterpret_cast<SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(bytes.data()), &size)) return cores;
    for (DWORD at = 0; at < size;) {
        const auto& each = *reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(bytes.data() + at);
        cores.push_back({each.Processor.GroupMask[0].Mask, each.Processor.EfficiencyClass});
        at += each.Size;
    }
    std::ranges::sort(cores, {}, &Core::processors);
    return cores;
}

} // namespace next
