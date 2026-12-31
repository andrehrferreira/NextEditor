#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

/// What storage/ asks the system about disks and folders.
namespace next {

/// The disk of a folder that may not be there yet, as the person knows it: "D:/", or the folder where Linux shows it.
std::string DiskName(const std::filesystem::path& folder);
/// Why this disk takes no folder of a project, empty when it does.
std::string WhyNoDisk(const std::filesystem::path& folder);
/// Bytes that this person can still write there. Nothing when the disk does not answer.
std::optional<uint64_t> FreeOnDisk(const std::filesystem::path& folder);
/// Dates are only the same where the disk keeps them as exactly.
bool KeepsDates(const std::filesystem::path& folder);

/// The system says a folder for temporary files itself, and that one is no choice of the person.
bool IsTemporaryOfSystem(const std::filesystem::path& folder);
/// Makes the folder and writes in it. Returns why not, empty when it worked.
std::string PrepareFolder(const std::filesystem::path& folder);
/// A drive without a disk would open a question of Windows. For this thread, from now on.
void AskNobodyForDisks();

/// Only one window at a time works on the folders of a project. The system ends the turn also when the editor crashes.
class StorageTurn {
public:
    explicit StorageTurn(const std::string& name);
    ~StorageTurn();
    StorageTurn(const StorageTurn&) = delete;
    StorageTurn& operator=(const StorageTurn&) = delete;

    bool IsMine() const { return m_isMine; }

private:
    struct State;
    std::unique_ptr<State> m_state;
    bool m_isMine = false;
};

} // namespace next
