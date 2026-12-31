#pragma once
#include "nexthost/services/service.h"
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
/// If this is the name of a file that holds keys or passwords: the same rule as KEY_FILES of python/nextbrowser.py.
bool IsKeyFile(const std::string& path);
/// Writes the next file of a job and returns its name from the project. The end of the name follows what it is, and a file
/// that came in the meantime is not written over.
std::string SaveMade(const std::filesystem::path& project, Kind kind, const std::string& to, int number, const std::string& bytes);

} // namespace next::services
