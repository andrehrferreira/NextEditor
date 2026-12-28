#include "platform/crash_codes.h"
#include "platform/crash_report.h"
#include <algorithm>
#include <fstream>
#include <functional>
#include <vector>

namespace next {

void KeepNewestLogs(const std::filesystem::path& folder, int count) {
    std::error_code ignored;
    std::vector<std::filesystem::path> logs;
    for (const auto& entry : std::filesystem::directory_iterator(folder / "logs", ignored))
        if (entry.path().extension() == ".log" && entry.path().filename().wstring().starts_with(L"editor_")) logs.push_back(entry.path());
    std::ranges::sort(logs, std::greater{});
    for (std::size_t i = static_cast<std::size_t>(count); i < logs.size(); ++i) std::filesystem::remove(logs[i], ignored);
}

std::optional<CrashSummary> ReadCrashSummary(const std::filesystem::path& folder) {
    std::ifstream file(folder / "crash.txt");
    if (!file) return std::nullopt;
    CrashSummary summary{folder, "", ""};
    for (std::string line; std::getline(file, line);) {
        if (line.starts_with(kWhat)) summary.what = line.substr(kWhat.size());
        if (line.starts_with(kWhere)) {
            summary.where = line.substr(kWhere.size());
            break;
        }
    }
    return summary;
}

} // namespace next
