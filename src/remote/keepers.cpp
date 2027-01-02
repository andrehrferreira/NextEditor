#include "remote/keepers.h"
#include "platform/agent_ceiling.h"
#include "platform/process.h"
#include "platform/programs.h"
#include "remote/channel.h"
#include "remote/host_copy.h"
#include "settings/settings.h"
#include <algorithm>
#include <set>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

/// Empty when there is no such process.
std::string BornAt(unsigned long process) {
    const std::vector<Program> programs = ReadPrograms();
    const auto found = std::ranges::find(programs, process, &Program::id);
    return found == programs.end() ? "" : std::to_string(found->born);
}

} // namespace

std::optional<KeeperPlace> PlaceOfKeepers(const std::filesystem::path& store, unsigned long owner, double idle) {
    if (!GetSettings().On("keep.programs") || store.empty()) return {};
    return KeeperPlace{.keeper = CopyOfHost(store), .store = std::filesystem::absolute(store), .ceiling = HostIdOf(store), .limits = GetAgentCeiling().Given(), .hours = idle > 0 ? idle / 3600 : GetSettings().Number("keep.hours"), .owner = owner};
}

const std::string& OwnBirth() {
    static const std::string birth = BornAt(OwnId());
    return birth;
}

bool IsAnotherWindow(unsigned long process, const std::string& born) { return !born.empty() && born != OwnBirth() && BornAt(process) == born; }

bool IsWithAnother(unsigned long process, const std::string& born, const std::string& keeper) {
    if (IsAnotherWindow(process, born)) return true;
#ifdef _WIN32
    static std::set<std::string> own; // Windows gives them back when this process ends, however it does
    if (keeper.empty() || own.contains(keeper)) return false;
    const HANDLE sign = CreateMutexW(nullptr, FALSE, (L"Local\\NextEditor-has-" + std::wstring(keeper.begin(), keeper.end())).c_str());
    if (sign && GetLastError() == ERROR_ALREADY_EXISTS) return CloseHandle(sign), true;
    if (sign) own.insert(keeper);
#else
    (void)keeper;
#endif
    return false;
}

} // namespace next
