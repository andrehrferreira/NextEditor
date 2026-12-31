#include "platform/guard_rules.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <map>
#include <utility>

namespace next {
namespace {

constexpr double kGigabyte = 1 << 30;
constexpr double kBeforeSlow = 5, kBeforeEnd = 10; // seconds that something is too much before the step
constexpr double kWellBefore = 30;                 // seconds without any trouble before the agents get their speed back
constexpr double kLateForgets = 10;                // seconds after which one that came too late does not count any more
constexpr double kProgramsEvery = 5;               // seconds, while all is well
constexpr double kRoomy = 1.5;                     // times the limit: from there on the memory is well, and what grows later is the cause
constexpr double kWorthMemory = 256 << 20;         // a program that took less gives nothing back
constexpr double kWorthWork = 0.1;                 // of one processor
constexpr double kUnknown = 60;                    // seconds of work to compare with, when all was never well

bool Same(std::string_view one, std::string_view other) {
    return std::ranges::equal(one, other, [](unsigned char left, unsigned char right) { return std::tolower(left) == std::tolower(right); });
}

/// Windows works there for the programs of others: what they show as work is not theirs.
bool WorksForOthers(std::string_view name) {
    constexpr std::string_view kNames[] = {"System", "Registry", "MemCompression", "MsMpEng.exe"};
    return std::ranges::any_of(kNames, [&](std::string_view each) { return Same(each, name); });
}

const GuardProgram* Find(const std::vector<GuardProgram>& programs, unsigned long id) {
    const auto found = std::ranges::find(programs, id, &GuardProgram::id);
    return found == programs.end() ? nullptr : &*found;
}

/// The program that started this one, null when it is gone. Another one can have its id now, and is younger than what it started.
const GuardProgram* ParentIn(const std::vector<GuardProgram>& programs, const GuardProgram& program) {
    const GuardProgram* parent = Find(programs, program.parent);
    return parent && parent->id != program.id && parent->born <= program.born ? parent : nullptr;
}

/// An editor put it into the fence.
bool IsAgent(const std::vector<GuardProgram>& programs, const GuardProgram& program) {
    const GuardProgram* parent = ParentIn(programs, program);
    return program.isOfAgents && parent && !parent->isOfAgents;
}

} // namespace

bool IsNeverEnded(std::string_view name) {
    constexpr std::string_view kNames[] = {"claude.exe", "nexteditor.exe", "nexthost.exe", "nextupdate.exe", "nextaskpass.exe"};
    return std::ranges::any_of(kNames, [&](std::string_view each) { return Same(each, name); });
}

GuardProgram AgentOf(const std::vector<GuardProgram>& programs, const GuardProgram& program) {
    // Each one is older than what it started, so this ends.
    const GuardProgram* at = Find(programs, program.id);
    for (std::size_t steps = 0; at && steps < programs.size(); ++steps, at = ParentIn(programs, *at))
        if (IsAgent(programs, *at)) return *at;
    return {};
}

void GuardRules::Trouble::Take(double now, bool isBad, double forgetsAfter) {
    if (isBad) since = since < 0 ? now : since, last = now;
    else if (since >= 0 && now - last >= forgetsAfter) since = -1;
}

bool GuardRules::NeedsPrograms() const { return m_now.Any() || m_before.at < 0 || m_at - m_before.at >= kProgramsEvery; }

void GuardRules::Refuse(const GuardProgram& program) {
    m_refused.insert(program.id), m_ended.erase({program.id, program.born});
    m_now = m_ofLast, m_starter = m_starterBefore;
}

GuardStep GuardRules::Look(const GuardLook& look, const GuardLimits& limits) {
    if (!limits.isOn || !look.running) { // nobody to look after
        const bool wasSlow = m_isSlow;
        *this = GuardRules();
        return {wasSlow ? GuardStep::Kind::GiveBack : GuardStep::Kind::None, {}, {}, {}};
    }
    m_at = look.now;
    const double kept = look.memory * limits.memory / 100, least = std::min(look.free, look.promise);
    m_now.memory.Take(look.now, least < kept, 0);
    m_now.late.Take(look.now, limits.late > 0 && look.late >= limits.late, kLateForgets);
    m_now.start.Take(look.now, limits.start > 0 && look.start >= limits.start, 0);

    if (!m_now.Any()) {
        if (least >= kept * kRoomy && !look.programs.empty()) m_before = {look.now, look.programs};
        if (m_isSlow && m_troubledAt < 0) m_troubledAt = look.now; // of the window before this one
        if (!m_isSlow || look.now - m_troubledAt < kWellBefore) return {};
        m_isSlow = false, m_troubledAt = -1, m_starter = {};
        m_refused.clear(), m_ended.clear(), m_told.clear();
        return {GuardStep::Kind::GiveBack, {}, {}, {}};
    }
    m_troubledAt = look.now;

    const double seconds = m_isSlow ? kBeforeEnd : kBeforeSlow;
    const bool isMemory = m_now.memory.IsHeld(look.now, seconds), isStart = m_now.start.IsHeld(look.now, seconds);
    if (!isMemory && !isStart && !m_now.late.IsHeld(look.now, seconds)) return {};
    std::string reason = isMemory && look.free <= look.promise ? std::format("{:.1f} GB of {:.0f} GB of memory were free, and {:.1f} GB have to stay free", look.free / kGigabyte, look.memory / kGigabyte, kept / kGigabyte)
                         : isMemory ? std::format("Windows could give only {:.1f} GB of memory more, and {:.1f} GB have to stay", look.promise / kGigabyte, kept / kGigabyte)
                         : isStart ? std::format("a new program took {:.1f} s to start, and {:g} s is the most", look.start, limits.start)
                                   : std::format("the computer stood still for {:.1f} s, and {:g} s is the most", look.late, limits.late);
    if (!m_isSlow) return m_isSlow = true, m_now = {}, GuardStep{GuardStep::Kind::SlowDown, {}, std::move(reason), {}};
    if (look.programs.empty()) return {}; // Windows did not give them this time
    return Choose(look, isMemory, std::move(reason));
}

GuardStep GuardRules::Choose(const GuardLook& look, bool isMemory, std::string reason) {
    const auto valueOf = [&](const GuardProgram& each) { return isMemory ? each.memory : each.worked; };
    // What it took since all was well. A program that is new since then took all that it has.
    const auto grew = [&](const GuardProgram& each) {
        const GuardProgram* before = Find(m_before.programs, each.id);
        return valueOf(each) - (before && before->born == each.born ? valueOf(*before) : 0);
    };
    double ofAgents = 0;
    std::map<unsigned long, double> families;         // with what a program started itself
    std::map<std::string, double> outsideByName;      // a browser is many processes and one program
    std::map<std::string, const GuardProgram*> known; // the process of that program that grew most
    const auto isLeaving = [&](const GuardProgram& each) { return m_ended.contains({each.id, each.born}); };
    for (const GuardProgram& each : look.programs) {
        const double more = grew(each);
        if (each.isOfAgents) {
            ofAgents += more;
            if (isLeaving(each)) continue; // it gives that back, so nobody else ends for it
            families[each.id] += more;
            if (const GuardProgram* parent = ParentIn(look.programs, each)) families[parent->id] += more;
        } else if (!WorksForOthers(each.name)) {
            outsideByName[each.name] += more;
            const GuardProgram*& most = known[each.name];
            if (!most || more > grew(*most)) most = &each;
        }
    }
    if (isMemory) // what ended meanwhile gave its memory back
        for (const GuardProgram& each : m_before.programs)
            if (const GuardProgram* now = Find(look.programs, each.id); each.isOfAgents && (!now || now->born != each.born)) ofAgents -= each.memory;
    const auto deedOf = [&](double more) { return isMemory ? std::format("it took {:.1f} GB", more / kGigabyte) : std::format("it worked for {:.0f} s", more); };

    const auto mayEnd = [&](const GuardProgram& each) { return each.isOfAgents && !IsNeverEnded(each.name) && !IsAgent(look.programs, each) && !m_refused.contains(each.id) && !isLeaving(each); };
    const double worth = isMemory ? kWorthMemory : kWorthWork * (m_before.at < 0 ? kUnknown : look.now - m_before.at);
    const GuardProgram *most = nullptr, *starter = nullptr;
    for (const GuardProgram& each : look.programs) {
        if (!mayEnd(each)) continue;
        if (!most || grew(each) > grew(*most)) most = &each;
        if (!starter || families[each.id] > families[starter->id]) starter = &each;
    }
    const auto outside = std::ranges::max_element(outsideByName, {}, [](const auto& each) { return each.second; });
    const bool isOutside = outside != outsideByName.end() && outside->second > std::max(0.0, ofAgents);
    const bool isFamily = most && grew(*most) < worth; // many small ones: who starts them is the one
    if (isFamily) most = families[starter->id] >= worth ? starter : nullptr;
    if (!isOutside && !most && std::ranges::any_of(look.programs, isLeaving)) return {};
    if (isOutside || !most) {
        if (!m_told.insert(isOutside ? outside->first : "").second) return {};
        return {GuardStep::Kind::Leave, isOutside ? *known[outside->first] : GuardProgram{}, std::move(reason), isOutside ? deedOf(outside->second) : ""};
    }
    double more = isFamily ? families[most->id] : grew(*most);
    // The same program started another one like the last: without it no more of them come.
    const GuardProgram* parent = ParentIn(look.programs, *most);
    const bool isAgain = parent && parent->id == m_starter.id && parent->born == m_starter.born && mayEnd(*parent);
    if (isAgain) more += families[parent->id] - grew(*most), most = parent, parent = ParentIn(look.programs, *most); // its family has only `most` itself
    m_starterBefore = std::exchange(m_starter, parent ? *parent : GuardProgram{});
    m_ofLast = std::exchange(m_now, {});
    m_ended.insert({most->id, most->born});
    const std::string deed = deedOf(more) + (isFamily || isAgain ? " with the programs that it started" : "");
    return {GuardStep::Kind::End, *most, std::move(reason), deed};
}

} // namespace next
