#pragma once
#include "platform/kept_process.h"
#include <filesystem>
#include <optional>
#include <string>

namespace next {

/// Where the keepers of this window run (docs/specs/nexthost.md, Keepers). Nothing when what it starts ends with it: the setting
/// `keep.programs` is off, or the editor remembers nothing. The path of the keeper is empty when it could not be copied. The keepers end
/// with `owner`, 0 for none, and `idle` is how many seconds they stay without a window, 0 for what the settings say: only a check has them.
std::optional<KeeperPlace> PlaceOfKeepers(const std::filesystem::path& store, unsigned long owner, double idle);

/// When this window started, as a text because the numbers of a file lose the end of it. It goes with the number of its process to what the
/// next window reads, because another process can get that number later, but not this too.
const std::string& OwnBirth();
/// The window with this process and this start is another one, and it is still there.
bool IsAnotherWindow(unsigned long process, const std::string& born);
/// What this keeper has is for another window: the one with this process and this start is still there, or one that opened after it took
/// that. The first window that asks here takes it, until it ends, so two that open at the same moment do not both take it.
bool IsWithAnother(unsigned long process, const std::string& born, const std::string& keeper);

} // namespace next
