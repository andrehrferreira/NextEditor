#pragma once
#include <filesystem>
#include <string>
#include <sys/types.h>
#include <vector>

namespace next {

/// What /proc says about a process or a thread.
struct ProcessStat {
    /// At most 15 letters.
    std::string name;
    /// R runs or waits for a processor, D waits for the disk, T is stopped, Z ended.
    char state = 0;
    pid_t parent = 0;
    /// Time of processor, in seconds, that it used, and that the children that it waited for used.
    double worked = 0, workedByChildren = 0;
    unsigned long threads = 0;
    /// When it started, in ticks of the clock since the computer did. Another process can get its number later, but not this too.
    unsigned long long started = 0;
};

/// False when there is no such process any more. `folder` is /proc/<process>, or the one of a thread in it.
bool ReadStat(const std::filesystem::path& folder, ProcessStat& stat);
/// Every process of the computer.
std::vector<pid_t> AllProcesses();
/// The program of a process, also when its file was replaced since it started. Empty when it ended or belongs to another user.
std::filesystem::path ExeOf(pid_t process);
/// The arguments that started a process, the first one being its program.
std::vector<std::string> ArgumentsOfProcess(pid_t process);

} // namespace next
