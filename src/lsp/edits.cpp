#include "lsp/edits.h"
#include "lsp/json_read.h"
#include "lsp/protocol.h"
#include "platform/files.h"
#include "platform/places.h"
#include <algorithm>
#include <map>

namespace next {
namespace {

constexpr std::size_t kMostFiles = 100; // each one becomes a tab
constexpr std::size_t kMostEdits = 20000;
constexpr std::size_t kMostText = 1 << 20;
constexpr std::string_view kMark = "\xEF\xBB\xBF";

/// "std::unexpected" is also an old function of the C++ library, and the name would be of both.
struct Failure {
    explicit Failure(std::string given) : text(std::move(given)) {}
    std::string text;
    template <class Value>
    operator std::expected<Value, std::string>() const { return std::expected<Value, std::string>(std::unexpect, text); }
};

/// Whether the file is in the folder, both after their links and "..".
bool IsUnder(const std::filesystem::path& file, const std::filesystem::path& folder) {
    std::error_code problem;
    const std::filesystem::path root = std::filesystem::weakly_canonical(folder, problem);
    if (problem) return false;
    const std::filesystem::path real = std::filesystem::weakly_canonical(file, problem);
    if (problem || !std::filesystem::is_regular_file(real, problem)) return false;
    const std::string key = FileKeyOf(real), start = FileKeyOf(root) + (FileKeyOf(root).ends_with('/') ? "" : "/");
    return key.starts_with(start) && !("/" + key.substr(start.size())).contains("/.git/");
}

/// The lines of a file as they are in it, with its tabs.
std::vector<std::string> LinesOf(const std::string& text) {
    std::vector<std::string> lines;
    for (std::size_t at = 0; at <= text.size();) {
        const std::size_t end = std::min(text.find('\n', at), text.size());
        lines.push_back(text.substr(at, end - at - (end > at && end < text.size() && text[end - 1] == '\r')));
        at = end + 1;
    }
    return lines;
}

} // namespace

std::expected<std::vector<ServerEdit>, std::string> EditsFrom(const Json& answer) {
    std::vector<ServerEdit> edits;
    if (answer.is_null()) return edits;
    if (!answer.is_array() || answer.size() > kMostEdits) return Failure("the answer of the language server can not be used");
    std::size_t size = 0;
    for (const Json& each : answer) {
        const Json &start = At(At(each, "range"), "start"), &end = At(At(each, "range"), "end"), &text = At(each, "newText");
        ServerEdit edit{NumberOf(At(start, "line"), -1), NumberOf(At(start, "character"), -1), NumberOf(At(end, "line"), -1), NumberOf(At(end, "character"), -1), TextOf(text)};
        size += edit.text.size();
        if (!text.is_string() || std::min({edit.line, edit.from, edit.endLine, edit.end}) < 0 || std::pair(edit.endLine, edit.end) < std::pair(edit.line, edit.from) || size > kMostText || edit.text.contains('\0'))
            return Failure("the answer of the language server can not be used");
        edits.push_back(std::move(edit));
    }
    return edits;
}

std::expected<std::vector<ServerEdits>, std::string> RenameFrom(const Json& answer, const std::filesystem::path& folder) {
    std::map<std::string, ServerEdits> files; // two ways to write one address are one file
    std::string problem;
    std::size_t count = 0;
    const auto take = [&](const std::string& address, const Json& list) {
        const std::string path = PathOfAddress(address);
        if (!IsOnThisComputer(path) || !IsUnder(PathFrom(path), folder)) return problem = "it would change a file outside of the folder", false;
        std::expected<std::vector<ServerEdit>, std::string> edits = EditsFrom(list);
        if (!edits) return problem = edits.error(), false;
        std::error_code failed;
        const std::filesystem::path real = std::filesystem::weakly_canonical(PathFrom(path), failed);
        ServerEdits& file = files[FileKeyOf(real)];
        file.file = real;
        if (file.edits.empty()) file.edits = std::move(*edits);
        else if (!edits->empty()) return problem = "it changes one file twice", false; // the places of the second list are of a text that is not there yet
        count += file.edits.size();
        if (files.size() > kMostFiles || count > kMostEdits) return problem = "it would change more than 100 files or 20000 places", false;
        return true;
    };
    if (const Json& changes = At(answer, "documentChanges"); changes.is_array()) { // it counts before "changes" when both are there
        for (const Json& each : changes) {
            if (At(each, "kind").is_string() || !At(each, "edits").is_array()) return Failure("it would create, move or delete files");
            if (!take(TextOf(At(At(each, "textDocument"), "uri")), At(each, "edits"))) return Failure(problem);
        }
    } else if (const Json& simple = At(answer, "changes"); simple.is_object()) {
        for (const auto& [address, list] : simple.items())
            if (!take(address, list)) return Failure(problem);
    } else if (!answer.is_null()) return Failure("the answer of the language server can not be used");
    std::vector<ServerEdits> result;
    for (auto& [key, file] : files)
        if (!file.edits.empty()) result.push_back(std::move(file));
    return result;
}

std::expected<std::vector<TextChange>, std::string> ChangesIn(const std::vector<std::string>& lines, const std::vector<ServerEdit>& edits, int tab) {
    std::vector<TextChange> changes;
    const int count = static_cast<int>(lines.size());
    const auto place = [&](int line, int units) -> std::optional<Position> {
        // The end of the text can be said as the start of the line after the last one.
        if (line == count && units == 0) return Position{count - 1, static_cast<int>(AsShown(lines.back(), tab).size())};
        if (line >= count) return {};
        const std::string& text = lines[static_cast<std::size_t>(line)];
        return Position{line, static_cast<int>(AsShown(text.substr(0, static_cast<std::size_t>(BytesFromUnits(text, units))), tab).size())};
    };
    for (const ServerEdit& each : edits) {
        const std::optional<Position> from = place(each.line, each.from), to = place(each.endLine, each.end);
        if (!from || !to) return Failure("the language server read another text");
        changes.push_back({*from, *to, AsShown(each.text, tab)});
    }
    std::ranges::stable_sort(changes, {}, [](const TextChange& each) { return std::pair(each.from, each.to); });
    for (std::size_t i = 1; i < changes.size(); ++i)
        if (changes[i].from < changes[i - 1].to) return Failure("the language server changes one place twice");
    return changes;
}

std::expected<std::vector<FileChanges>, std::string> PlanOf(const Json& answer, const std::filesystem::path& folder, const std::vector<GivenText>& given, int tab) {
    std::expected<std::vector<ServerEdits>, std::string> files = RenameFrom(answer, folder);
    if (!files) return Failure(files.error());
    std::error_code problem;
    const std::filesystem::path root = std::filesystem::weakly_canonical(folder, problem);
    std::map<std::string, const GivenText*> known;
    for (const GivenText& each : given) known[FileKeyOf(std::filesystem::weakly_canonical(each.file, problem))] = &each;
    std::vector<FileChanges> plan;
    for (const ServerEdits& file : *files) {
        FileChanges& result = plan.emplace_back();
        result.path = PathText(file.file.lexically_relative(root));
        std::vector<std::string> read;
        const auto found = known.find(FileKeyOf(file.file));
        if (found == known.end()) {
            if (std::filesystem::file_size(file.file, problem) > kMostText || problem) return Failure(result.path + " is too large or can not be read");
            std::string text = ReadFile(file.file);
            if (!IsText(text)) return Failure(result.path + " is no text");
            if (text.starts_with(kMark)) text.erase(0, kMark.size());
            read = LinesOf(text);
        }
        const std::vector<std::string>& lines = found == known.end() ? read : found->second->lines;
        std::expected<std::vector<TextChange>, std::string> changes = ChangesIn(lines, file.edits, tab);
        if (!changes) return Failure(result.path + ": " + changes.error());
        result.changes = std::move(*changes);
        for (const std::string& line : lines) result.text += (&line == &lines.front() ? "" : "\n") + AsShown(line, tab);
    }
    return plan;
}

bool IsStillThere(const std::string& path, const std::filesystem::path& folder) {
    std::error_code problem, other;
    const std::filesystem::path root = std::filesystem::weakly_canonical(folder, problem), file = root / PathFrom(path);
    return IsUnder(file, folder) && FileKeyOf(std::filesystem::weakly_canonical(file, other)) == FileKeyOf(file) && !problem && !other;
}

} // namespace next
