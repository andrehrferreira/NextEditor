#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>

namespace next {

/// Moves a file or a folder without a copy, and never over something that is there. Returns what went wrong, empty when nothing did.
/// `isOtherDisk` tells that only a copy can take it there.
std::string MoveOnDisk(const std::filesystem::path& from, const std::filesystem::path& to, bool* isOtherDisk = nullptr);

/// What a copy on another thread tells while it works, and how it is stopped.
struct CopyWork {
    std::atomic<bool> isStopped = false;
    std::atomic<int> files = 0;
    std::atomic<uint64_t> bytes = 0;
    /// Links to other folders are left out: what is behind them can be large, or the folder itself again.
    std::atomic<int> links = 0;
};

/// Copies a file, or a folder with all that is inside. `to` must not exist, and nothing of it stays when the copy fails or is stopped.
/// Returns what went wrong, empty when nothing did.
std::string CopyOnDisk(const std::filesystem::path& from, const std::filesystem::path& to, CopyWork& work);

/// A name beside it that nothing has: "main copy.txt", then "main copy 2.txt".
std::filesystem::path FreeName(const std::filesystem::path& file);
/// `path` is this folder, or somewhere inside of it.
bool IsWithin(const std::filesystem::path& path, const std::filesystem::path& folder);

} // namespace next
