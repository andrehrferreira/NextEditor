#pragma once
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// One program that runs now.
struct Program {
    unsigned long id = 0;
    unsigned long parent = 0;
    /// Such as "zig.exe".
    std::string name;
    /// Time of processor that it used since it started, in seconds.
    double worked = 0;
    /// Memory that Windows promised to it, in bytes.
    unsigned long long memory = 0;
    unsigned long threads = 0;
    /// What its threads do, such as "2 run, 5 wait for a processor". Empty when they only wait for something to do.
    std::string state;
    /// When it started, in the units of Windows. Another program can get its id later, but not this too.
    unsigned long long born = 0;
};

/// All the programs of the computer, in one reading of Windows that opens none of them.
std::vector<Program> ReadPrograms();
/// The line that started a program. Empty when Windows does not say it. It can have secrets: see HideSecrets.
std::string CommandOf(void* process);
/// The program that started this one, 0 when Windows does not say it.
unsigned long ParentOf(void* process);
/// The programs that are in a job, and how many, which costs less.
std::set<unsigned long> ProgramsIn(void* job);
int ProgramCountIn(void* job);
/// The folder where a shell is now, which it can have left since it started.
class FolderOfShell {
public:
    FolderOfShell() = default;
    ~FolderOfShell();
    FolderOfShell(const FolderOfShell&) = delete;
    FolderOfShell& operator=(const FolderOfShell&) = delete;

    /// With `ofChild` the one of the program of the same name that it started, as the bash of Git does. Empty when Windows does not
    /// say it.
    std::filesystem::path Read(unsigned long shell, bool ofChild);

private:
    /// The program of the same name, once somebody asked for it.
    [[maybe_unused]] void* m_child = nullptr;
};
/// Runs a small program and gives the seconds until it ended. It is ended after `longest`, which is the answer then. Below 0 when it
/// did not start.
double SecondsToRun(const std::filesystem::path& program, const std::vector<std::string>& arguments, double longest);

/// Milliseconds that this thread has had of a processor. What other programs take of the computer is not in it.
float WorkOfThread();

std::string Utf8(std::wstring_view text);
/// The text in one line, without the marks that Windows puts around a date.
std::string OneLine(std::string text);

} // namespace next
