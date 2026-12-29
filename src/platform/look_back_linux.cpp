#include "platform/look_back.h"
#include "platform/reports.h"

namespace next {

/// Without a recorder nothing tells of a window that ended without closing. An editor that broke still writes its own report.
std::vector<CrashSummary> LookBack(const std::filesystem::path& reports, const std::optional<std::filesystem::path>&) {
    KeepNewestReports(reports);
    return {};
}

} // namespace next
