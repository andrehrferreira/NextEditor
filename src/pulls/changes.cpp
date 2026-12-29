#include "pulls/changes.h"
#include <algorithm>
#include <cstdio>
#include <format>

namespace next {
namespace {

/// Git writes a name with other letters than ASCII between quotes, such as "a/ol\303\241.txt".
std::string WithoutQuotes(std::string_view text) {
    std::string name;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\\' || i + 1 == text.size()) {
            name += text[i];
        } else if (const char next = text[++i]; next >= '0' && next <= '3' && i + 2 < text.size()) {
            name += static_cast<char>((next - '0') * 64 + (text[i + 1] - '0') * 8 + (text[i + 2] - '0'));
            i += 2;
        } else {
            name += next == 't' ? '\t' : next == 'n' ? '\n' : next;
        }
    }
    return name;
}

/// A path in a line of a diff, such as "a/src/main.cpp", without the letter before it. Empty for a file that is not there.
std::string PathIn(std::string_view text) {
    while (text.ends_with('\r') || text.ends_with('\t')) text.remove_suffix(1); // a tab ends a name with spaces
    std::string path(text);
    if (text.size() > 1 && text.front() == '"' && text.back() == '"') path = WithoutQuotes(text.substr(1, text.size() - 2));
    return path == "/dev/null" ? "" : path.substr(std::min<size_t>(2, path.size()));
}

/// "-12,3" of a line with @@: the first line and how many. Without a number there is one line.
void ReadRange(std::string_view line, char mark, int& first, int& count) {
    count = 1;
    const size_t at = line.find(mark);
    if (at != std::string_view::npos) std::sscanf(std::string(line.substr(at + 1)).c_str(), "%d,%d", &first, &count);
}

} // namespace

std::vector<ChangedFile> FilesOf(std::string_view diff, std::string* numbered) {
    std::vector<ChangedFile> files;
    int before = 0, after = 0, leftBefore = 0, leftAfter = 0; // the last two are lines of the part that are still to come
    while (!diff.empty()) {
        const size_t end = std::min(diff.find('\n'), diff.size());
        const std::string_view line = diff.substr(0, end);
        diff.remove_prefix(std::min(end + 1, diff.size()));
        const auto number = [&](bool isCounted) {
            if (numbered) numbered->append(isCounted ? std::format("{:>6} ", after) : "       ").append(line).push_back('\n');
        };
        if (line.starts_with('\\')) { // there is no new line at the end of the file
            number(false);
            continue;
        }
        if (leftBefore > 0 || leftAfter > 0) {
            const bool isAdded = line.starts_with('+'), isRemoved = line.starts_with('-');
            number(!isRemoved);
            std::string text(line.substr(std::min<size_t>(1, line.size())));
            if (text.ends_with('\r')) text.pop_back();
            files.back().isPointer |= text.size() == 75 && text.starts_with("oid sha256:"); // the file of Git LFS that stands for the real one
            files.back().lines.push_back({isAdded ? DiffLine::Kind::Added : isRemoved ? DiffLine::Kind::Removed : DiffLine::Kind::Same, isAdded ? 0 : before, isRemoved ? 0 : after, std::move(text)});
            if (!isAdded) ++before, --leftBefore;
            if (!isRemoved) ++after, --leftAfter;
            continue;
        }
        number(false);
        if (line.starts_with("diff --git ")) {
            // A file without changed lines has its name only here, twice: "a/x b/x"
            const std::string_view names = line.substr(11);
            files.push_back({PathIn(names.substr(std::min(names.size(), names.size() / 2 + 1))), "", {}});
        } else if (files.empty()) {
            continue;
        } else if (line.starts_with("rename from ")) {
            files.back().from = line.substr(12);
        } else if (line.starts_with("rename to ")) {
            files.back().path = line.substr(10);
        } else if (line.starts_with("--- ") || line.starts_with("+++ ")) {
            if (const std::string path = PathIn(line.substr(4)); !path.empty()) files.back().path = path;
        } else if (line.starts_with("Binary files ") || line.starts_with("GIT binary patch")) {
            files.back().isBinary = true;
        } else if (line.ends_with(" 160000")) { // the mode of a submodule
            files.back().isPointer = true;
        } else if (line.starts_with("@@ ")) {
            ReadRange(line, '-', before, leftBefore), ReadRange(line, '+', after, leftAfter);
            if (!files.back().lines.empty()) files.back().lines.push_back({DiffLine::Kind::Gap, 0, 0, ""});
        }
    }
    if (!files.empty()) files.back().isCut = leftBefore > 0 || leftAfter > 0;
    return files;
}

} // namespace next
