#if !defined(_WIN32)

#include "storage/places.h"
#include "platform/files.h"
#include "platform/process.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <mutex>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr std::array<std::string_view, 4> kSharedNames = {"zig", "pip", "npm", "cargo"};

struct SaidState {
    std::mutex mutex;
    std::string problem;
};

} // namespace

bool IsSharedCache(std::string_view name) {
    return std::ranges::find(kSharedNames, name) != kSharedNames.end();
}

struct StoragePlaces::Said : SaidState {};

void StoragePlaces::Keep(const fs::path& /*project*/, const std::string& temporary, const std::string& builds) {
    m_temporary = temporary;
    m_builds = builds;
    if (!m_said) m_said = std::make_shared<Said>();
}

std::string StoragePlaces::TakeProblem() {
    if (!m_said) return {};
    const std::scoped_lock lock(m_said->mutex);
    std::string out = std::move(m_said->problem);
    m_said->problem.clear();
    return out;
}

} // namespace next

#endif
