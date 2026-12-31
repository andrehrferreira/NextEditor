#pragma once
#include "code/text_buffer.h"
#include "platform/json_text.h"
#include <expected>
#include <filesystem>
#include <string>
#include <vector>

namespace next {

/// A change as a language server says it: lines from 0, and places in them in the units of UTF-16.
struct ServerEdit {
    int line = 0, from = 0;
    int endLine = 0, end = 0;
    std::string text;
};

/// All the changes of one file.
struct ServerEdits {
    std::filesystem::path file;
    std::vector<ServerEdit> edits;
};

/// The answer to a format. The text of the problem when one of them can not be read, as a part of the changes would break the file.
std::expected<std::vector<ServerEdit>, std::string> EditsFrom(const Json& answer);

/// The answer to a rename, one entry for each file. Nothing is changed here. The text of the problem when it creates, moves or deletes files, or changes
/// one that is not under `folder`, which counts after links, is in .git, or is no usual file.
std::expected<std::vector<ServerEdits>, std::string> RenameFrom(const Json& answer, const std::filesystem::path& folder);

/// The changes for a buffer. `lines` are the ones that the server read: of the buffer, or of the file on the disk, whose tabs the buffer shows as spaces.
/// The problem when a place is not in the text, as then the server speaks of another text.
/// The same when two of them are of one place.
std::expected<std::vector<TextChange>, std::string> ChangesIn(const std::vector<std::string>& lines, const std::vector<ServerEdit>& edits, int tab);

/// The text of a file that the server got from the editor.
struct GivenText {
    std::filesystem::path file;
    std::vector<std::string> lines;
};

/// What a rename does to one file.
struct FileChanges {
    /// From the folder on, after its links.
    std::string path;
    /// The text that the places are of, as a buffer has it. With another one in the buffer nothing may be changed.
    std::string text;
    std::vector<TextChange> changes;
};

/// The answer to a rename as changes of buffers. Reads the files that are not in `given`, so it is for another thread. Changes nothing.
std::expected<std::vector<FileChanges>, std::string> PlanOf(const Json& answer, const std::filesystem::path& folder, const std::vector<GivenText>& given, int tab);

/// Whether the path from the folder on is still the file that it names, and no link was put in its way since PlanOf.
bool IsStillThere(const std::string& path, const std::filesystem::path& folder);

} // namespace next
