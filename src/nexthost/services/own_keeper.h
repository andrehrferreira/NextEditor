#pragma once
#include <filesystem>

/// Keeps one run of the script of the person, apart from the host, which may end and come back meanwhile. It is `nexthost --run`.
namespace next::services::own {

/// In the folder of a run. `kRun` has what to start, and the others are written by the keeper: `kAlive` is held while it is there and
/// goes away with it, `kEnded` has how the script ended, and `kStop` of the host ends it.
inline constexpr const char *kRun = "run.json", *kAlive = "alive", *kEnded = "ended.json", *kStop = "stop", *kOutFolder = "out";

/// Two more fields that `kRun` may have. With `"output": true` all that the program prints is kept in `kOutput`: of a long one the first
/// 8 MB and the last 56, with a line between them that says how many bytes are missing. Until the end those after the first part are in
/// `kOutputRing`. With `"limits": {"processor": 80, "memory": 75, "programs": 512}` the program and all that it starts are held to these
/// percent of the processors and of the memory and to this many programs, behind the usual ones. While such a run works, the computer
/// does not sleep.
inline constexpr const char *kOutput = "output.txt", *kOutputRing = "output.ring";

/// Runs the program of the folder until its end or the end of its minutes, and then ends all that it started, because a server that
/// stays would hold the graphics card. Nothing happens when another keeper is there or the run has ended.
int RunKeeper(const std::filesystem::path& folder);

/// If a keeper holds this folder now.
bool IsKept(const std::filesystem::path& folder);

} // namespace next::services::own
