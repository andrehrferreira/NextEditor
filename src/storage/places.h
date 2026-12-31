#pragma once
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace next {

/// The folder of what is the same for all projects, so that each one does not download it again.
constexpr const char* kSharedStorage = "shared";
/// The editor makes a folder with this name in the shared one.
bool IsSharedCache(std::string_view name);

/// Where the programs that the editor starts for a project put temporary files and caches: docs/specs/storage.md.
class StoragePlaces {
public:
    /// To call when the settings may have changed. Both are folders for all projects, and an empty one leaves its files where the
    /// programs put them. The disks are asked on another thread.
    void Keep(const std::filesystem::path& project, const std::string& temporary, const std::string& builds);
    /// Why a folder is not used, once. Empty when there is nothing to tell.
    std::string TakeProblem();

private:
    struct Said;
    std::shared_ptr<Said> m_said;
    std::string m_temporary, m_builds;
};

} // namespace next
