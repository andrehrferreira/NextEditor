#include "nexthost/team/rules.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <utility>

namespace next::team {
namespace {

constexpr std::string_view kBegin = "# NextEditor assets: shared by the network of the team", kEnd = "# NextEditor assets end";
constexpr size_t kNone = std::string_view::npos;

char Small(char letter) { return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter; }

using IsOfClass = int (*)(int);
const std::array<std::pair<std::string_view, IsOfClass>, 12> kClasses = {{{"alnum", std::isalnum}, {"alpha", std::isalpha}, {"blank", std::isblank}, {"cntrl", std::iscntrl}, {"digit", std::isdigit}, {"graph", std::isgraph}, {"lower", std::islower}, {"print", std::isprint}, {"punct", std::ispunct}, {"space", std::isspace}, {"upper", std::isupper}, {"xdigit", std::isxdigit}}};

/// What stands between [ and ], from the letter at `at` on, which is behind the ] afterwards. False when it has no end.
bool ReadLetters(std::string_view text, size_t& at, std::bitset<256>& letters) {
    const bool isNot = at < text.size() && (text[at] == '!' || text[at] == '^');
    at += isNot;
    const auto add = [&](int first, int last) {
        for (int each = first; each <= last; ++each) letters.set(static_cast<size_t>(each));
        // the path comes in small letters, and git looks for large ones only in a range
        for (int each = 'A'; first != last && each <= 'Z'; ++each)
            if (each >= first && each <= last) letters.set(static_cast<size_t>(Small(static_cast<char>(each))));
    };
    int before = -1;
    for (bool isFirst = true; isFirst || (at < text.size() && text[at] != ']'); isFirst = false) {
        if (at >= text.size()) return false;
        if (text[at] == '-' && before > 0 && at + 1 < text.size() && text[at + 1] != ']') {
            at += text[at + 1] == '\\' ? 2 : 1;
            if (at >= text.size()) return false;
            add(before, static_cast<unsigned char>(text[at++]));
            before = -1;
        } else if (text.substr(at).starts_with("[:")) {
            const size_t end = text.find(']', at + 2);
            if (end == kNone) return false;
            const std::string_view name = text.substr(at + 2, end - at - 2);
            const auto known = std::ranges::find_if(kClasses, [&](const auto& each) { return name == std::string(each.first) + ":"; });
            if (known == kClasses.end()) return false;
            for (int each = 0; each < 0x80; ++each)
                if (known->second(each) || (known->first == "upper" && std::islower(each))) letters.set(static_cast<size_t>(each));
            at = end + 1, before = -1;
        } else {
            if (text[at] == '\\') ++at;
            if (at >= text.size()) return false;
            before = static_cast<unsigned char>(text[at++]);
            letters.set(static_cast<size_t>(before));
        }
    }
    if (at >= text.size()) return false;
    ++at;
    if (isNot) letters.flip();
    letters.reset('/');
    return true;
}

} // namespace

AssetRules::AssetRules(std::string_view gitignore) {
    if (gitignore.starts_with("\xEF\xBB\xBF")) gitignore.remove_prefix(3);
    bool isForAssets = false, hasBroken = false;
    while (!gitignore.empty()) {
        const size_t end = std::min(gitignore.find('\n'), gitignore.size());
        std::string_view text = gitignore.substr(0, end);
        gitignore.remove_prefix(std::min(end + 1, gitignore.size()));
        if (text.ends_with('\r')) text.remove_suffix(1);
        while (text.ends_with(' ') && !text.ends_with("\\ ")) text.remove_suffix(1);
        if (text == kBegin) hasBroken |= isForAssets, isForAssets = true;
        if (text == kEnd && std::exchange(isForAssets, false)) m_isThere = true;
        Line line{.isForAssets = isForAssets};
        if (Read(text, line)) m_lines.push_back(std::move(line));
    }
    m_isThere &= !isForAssets && !hasBroken;
}

AssetRules AssetRules::Of(const std::vector<std::string>& parts) {
    std::string without, with;
    for (const std::string& part : parts) part.starts_with('!') ? without += part.substr(1) + "\n" : with += part + "\n";
    AssetRules rules(without + std::string(kBegin) + "\n" + with + std::string(kEnd) + "\n");
    for (const std::string& part : parts) {
        if (part.starts_with('!')) continue;
        const size_t start = part.starts_with('/'), name = part.find_last_not_of('/');
        const size_t end = part.rfind('/', std::min(part.find_first_of("*?[\\"), name));
        if (end == kNone || end <= start) return rules.m_within.clear(), rules;
        std::string folder = part.substr(start, end + 1 - start);
        std::ranges::transform(folder, folder.begin(), Small);
        rules.m_within.push_back(std::move(folder));
    }
    return rules;
}

bool AssetRules::MayHold(std::string_view folder) const {
    std::string small = std::string(folder) + "/";
    std::ranges::transform(small, small.begin(), Small);
    return m_within.empty() || std::ranges::any_of(m_within, [&](const std::string& within) { return small.starts_with(within) || within.starts_with(small); });
}

bool AssetRules::Read(std::string_view text, Line& line) {
    if (text.empty() || text.starts_with('#')) return false;
    if (text.starts_with('!')) line.brings = true, text.remove_prefix(1);
    if (text.ends_with('/')) line.isOnlyFolders = true, text.remove_suffix(1);
    line.isName = !text.contains('/');
    if (text.starts_with('/')) text.remove_prefix(1);
    if (text.empty()) return false;
    for (size_t at = 0; at < text.size();) {
        const char letter = text[at++];
        Part part;
        if (letter == '*') {
            const size_t start = at - 1;
            at = std::min(text.find_first_not_of('*', at), text.size());
            const bool isWhole = at - start > 1 && (!start || text[start - 1] == '/') && (at == text.size() || text[at] == '/');
            part.kind = !isWhole ? Kind::kStar : at == text.size() ? Kind::kAll : Kind::kFolders;
            at += part.kind == Kind::kFolders;
        } else if (letter == '?') {
            part.kind = Kind::kOneOf, part.letters.set().reset('/');
        } else if (letter == '[') {
            part.kind = Kind::kOneOf;
            if (!ReadLetters(text, at, part.letters)) return false;
        } else {
            if (letter == '\\' && at == text.size()) return false;
            part.letter = letter == '\\' ? text[at++] : Small(letter); // git too never finds a large letter behind a \ here
        }
        line.parts.push_back(part);
    }
    return true;
}

bool AssetRules::Fits(const std::vector<Part>& parts, std::string_view text) {
    if (const Part& last = parts.back(); last.kind == Kind::kLetter && !text.ends_with(last.letter)) return false; // almost every line ends here
    // Only the last star and the last ** have to be tried again, so a line with many of them costs no more than its length by that of the path
    size_t at = 0, part = 0, star = kNone, starAt = 0, folders = kNone, foldersAt = 0;
    while (true) {
        if (part < parts.size()) {
            const Part& now = parts[part];
            if (now.kind == Kind::kAll) return true;
            if (now.kind == Kind::kStar) {
                star = ++part, starAt = at;
                continue;
            }
            if (now.kind == Kind::kFolders) {
                folders = ++part, foldersAt = at, star = kNone;
                continue;
            }
            if (at < text.size() && (now.kind == Kind::kLetter ? now.letter == text[at] : now.letters.test(static_cast<unsigned char>(text[at])))) {
                ++part, ++at;
                continue;
            }
        } else if (at == text.size()) {
            return true;
        }
        if (star != kNone && starAt < text.size() && text[starAt] != '/') {
            at = ++starAt, part = star;
            continue;
        }
        star = kNone;
        const size_t next = folders == kNone ? kNone : text.find('/', foldersAt);
        if (next == kNone) return false;
        at = foldersAt = next + 1, part = folders;
    }
}

AssetRules::Named AssetRules::Look(Named folder, std::string_view path, bool isFolder) const {
    std::string small(path);
    std::ranges::transform(small, small.begin(), Small);
    const std::string_view whole = small, name = whole.substr(whole.rfind('/') + 1);
    // The last line that names it counts, for each of the three
    bool knowsAssets = false, knowsOthers = false, knowsAll = false;
    for (auto line = m_lines.rbegin(); line != m_lines.rend() && !(knowsAssets && knowsOthers); ++line) {
        if ((line->isForAssets ? knowsAssets : knowsOthers) || (line->isOnlyFolders && !isFolder) || !Fits(line->parts, line->isName ? name : whole)) continue;
        if (!std::exchange(knowsAll, true)) folder.byAll |= !line->brings;
        (line->isForAssets ? knowsAssets : knowsOthers) = true;
        (line->isForAssets ? folder.byAssets : folder.byOthers) |= !line->brings;
    }
    return folder;
}

bool AssetRules::IsAsset(std::string_view path) const {
    if (!m_isThere) return false;
    Named named;
    for (size_t end = path.find('/'); end != kNone; end = path.find('/', end + 1)) named = Look(named, path.substr(0, end), true);
    return Look(named, path, false).IsAsset();
}

} // namespace next::team
