#pragma once
#include "agent/diff.h"
#include <string>
#include <string_view>
#include <vector>

namespace next {

/// A file in the changes of a pull request.
struct ChangedFile {
    std::string path;
    /// Another path that it had before, empty when it is the same.
    std::string from;
    std::vector<DiffLine> lines;
    /// It is not text, so nobody sees here what changed.
    bool isBinary = false;
    /// What changed is not here: a commit of a submodule, or a file that Git LFS keeps elsewhere.
    bool isPointer = false;
    /// The diff ends before the lines that it said would come.
    bool isCut = false;
};
/// The files of a diff in the form of git. `numbered` gets the same diff with the number in the new file before each line that is there.
std::vector<ChangedFile> FilesOf(std::string_view diff, std::string* numbered = nullptr);

} // namespace next
