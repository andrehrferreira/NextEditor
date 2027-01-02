#pragma once
#include "nexthost/services/service.h"
#include "platform/key_files.h"
#include <atomic>
#include <filesystem>
#include <string>

/// The files of a project that a service gets and makes. Nothing outside of it is read or written, and only in a folder that the
/// person trusts. What goes wrong is thrown, with a text that says what to do.
namespace next::services {

/// The folder of who asks. `store` is the folder of what the editor remembers, which has the folders that the person trusts.
std::filesystem::path TrustedProject(const std::filesystem::path& store, const std::string& folder);
bool IsSameProject(const std::filesystem::path& one, const std::filesystem::path& other);
/// Checks the place for new files, `to` and, for more than one, "door-2.png" and so on: inside of the project, in no folder of a
/// program, with a name for what this kind of work makes, and not there yet.
void CheckPlaces(const std::filesystem::path& project, Kind kind, const std::string& to, int count);
Work::Picture ReadPicture(const std::filesystem::path& project, const std::string& from);
/// The most that goes to a model with one question, about 30 thousand tokens: a decision of Jev takes no more.
inline constexpr size_t kMostText = 96 << 10;
/// The texts that go with a question, of at most `most` bytes together. One that may hold a key is never read for that.
std::vector<Work::File> ReadTexts(const std::filesystem::path& project, const std::vector<std::string>& names, size_t most);
/// Writes the next file of a job and returns its name from the project. The end of the name follows what it is, and a file
/// that came in the meantime is not written over. `files` are the ones that the job has by now. With `wasCut` a host that fell may
/// have written this one without telling the job: a file with the same bytes that is not in `files` is that one.
std::string SaveMade(const std::filesystem::path& project, Kind kind, const std::string& to, const std::vector<std::string>& files, const std::string& bytes, bool wasCut);
/// The same for a file of the script of the person, without its bytes in memory: a copy with `mark` in its name, which gets its own
/// name when it is whole. Throws when it cannot, and when `isStopped`.
std::string TakeMade(const std::filesystem::path& project, const std::string& to, int number, const std::filesystem::path& made, const std::string& mark, const std::atomic<bool>& isStopped);

} // namespace next::services
