#pragma once
#include <filesystem>
#include <string>
#include <string_view>

namespace next {

/// All of a file, empty when it cannot be read.
std::string ReadFile(const std::filesystem::path& file);
/// The bytes 0 are in no text of UTF-8, and at the start of almost any other file. The same look as git takes.
bool IsText(std::string_view bytes);
/// Every letter of it is whole UTF-8.
bool IsUtf8(std::string_view bytes);
/// The text of an address, with "%20" as the letter that it means.
std::string Decoded(std::string_view text);
/// Bytes that are in the order in which Windows sorts the texts for the person: a, á, B. Large and small letters come together.
std::string SortKey(std::string_view text);
/// Writes the file whole or not at all: a crash in the middle leaves the old one. Makes its folder when it is missing.
/// Returns what went wrong, empty when nothing did.
std::string WriteWhole(const std::filesystem::path& file, const std::string& text);
/// If this person can make files in a folder. Tries it with one of its own, which is gone after.
bool CanWriteIn(const std::filesystem::path& folder);
/// The turn to read a file and write it again. Two editors that do that at the same time would lose what one of them wrote.
/// The turn is a file beside it that only one can have open, and Windows takes that away also when the editor crashes.
class FileTurn {
public:
    /// Waits for it no longer than this many milliseconds.
    FileTurn(const std::filesystem::path& file, unsigned long wait);
    ~FileTurn();
    FileTurn(const FileTurn&) = delete;
    FileTurn& operator=(const FileTurn&) = delete;

    bool IsMine() const { return m_lock != nullptr; }

private:
    void* m_lock = nullptr;
};

/// Path as text in UTF-8, with /.
std::string PathText(const std::filesystem::path& path);
std::filesystem::path PathFrom(const std::string& text);
/// The path as Windows and JavaScript count it, in units of UTF-16: one for a letter with an accent and two for an emoji.
/// A byte of a name of Linux that is no UTF-8 counts as the letter U+FFFD.
std::u16string PathUnits(const std::filesystem::path& path);
/// The same place, for a file whose path can pass the 260 letters of Windows. Linux has no such end.
std::filesystem::path LongPath(const std::filesystem::path& path);
/// Name for what belongs to a folder: its own name to read, and a number of the whole path to tell two of them apart.
std::string NameOfFolder(const std::filesystem::path& folder);

} // namespace next
