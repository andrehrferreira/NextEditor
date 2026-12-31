#include "remote/keepers.h"
#include "platform/process.h"
#include "platform/procfs_linux.h"

namespace next {
namespace {

/// Empty when there is no such process. One that ended keeps its number until its parent has looked, and counts as gone.
std::string BornAt(unsigned long process) {
    ProcessStat stat;
    return ReadStat(std::filesystem::path("/proc") / std::to_string(process), stat) && stat.state != 'Z' ? std::to_string(stat.started) : "";
}

} // namespace

/// A keeper is a copy of nexthost, and there is no nexthost on Linux yet. So what a window starts ends with it, as when the setting
/// `keep.programs` is off.
std::optional<KeeperPlace> PlaceOfKeepers(const std::filesystem::path&, unsigned long, double) { return {}; }

const std::string& OwnBirth() {
    static const std::string birth = BornAt(OwnId());
    return birth;
}

bool IsAnotherWindow(unsigned long process, const std::string& born) { return !born.empty() && born != OwnBirth() && BornAt(process) == born; }

/// No window took a keeper here, because there is none.
bool IsWithAnother(unsigned long process, const std::string& born, const std::string&) { return IsAnotherWindow(process, born); }

} // namespace next
