#include "platform/fonts.h"
#include "platform/files.h"
#include <map>
#include <span>
#include <string>

namespace next {
namespace {

namespace fs = std::filesystem;

/// The files of one family, so that bold and italic are of the same letters as the text.
struct Family {
    const char* text;
    const char* bold;
    const char* italic;
    const char* boldItalic;
};
/// In the order of choice. A variable font draws only its usual weight here, so the last one has no bold.
constexpr Family kFamilies[] = {{"NotoSans-Regular.ttf", "NotoSans-Bold.ttf", "NotoSans-Italic.ttf", "NotoSans-BoldItalic.ttf"},
                                {"Ubuntu-R.ttf", "Ubuntu-B.ttf", "Ubuntu-RI.ttf", "Ubuntu-BI.ttf"},
                                {"DejaVuSans.ttf", "DejaVuSans-Bold.ttf", "DejaVuSans-Oblique.ttf", "DejaVuSans-BoldOblique.ttf"},
                                {"LiberationSans-Regular.ttf", "LiberationSans-Bold.ttf", "LiberationSans-Italic.ttf", "LiberationSans-BoldItalic.ttf"},
                                {"Ubuntu[wdth,wght].ttf", "", "Ubuntu-Italic[wdth,wght].ttf", ""}};
constexpr const char* kMono[] = {"UbuntuMono-R.ttf", "UbuntuMono[wght].ttf", "DejaVuSansMono.ttf", "NotoSansMono-Regular.ttf", "LiberationMono-Regular.ttf"};
constexpr const char* kNarrow[] = {"Ubuntu-C.ttf", "DejaVuSansCondensed.ttf", "LiberationSansNarrow-Regular.ttf"};

/// Every font of the system by the name of its file, because each distribution has its own folders.
const std::map<std::string, fs::path>& Installed() {
    static const std::map<std::string, fs::path> files = [] {
        std::map<std::string, fs::path> found;
        std::error_code problem;
        for (fs::recursive_directory_iterator each("/usr/share/fonts", fs::directory_options::skip_permission_denied, problem), end; !problem && each != end; each.increment(problem))
            found.emplace(each->path().filename().string(), each->path());
        return found;
    }();
    return files;
}

fs::path PathOf(const char* name) {
    const auto found = Installed().find(name);
    return found == Installed().end() ? fs::path() : found->second;
}

fs::path FirstOf(std::span<const char* const> names) {
    for (const char* name : names)
        if (const fs::path path = PathOf(name); !path.empty()) return path;
    return {};
}

/// From the family of the text, or else from the first one that has this kind.
fs::path OfFamily(const char* Family::* kind) {
    for (const Family& family : kFamilies) {
        if (PathOf(family.text).empty()) continue;
        if (const fs::path path = PathOf(family.*kind); !path.empty()) return path;
        break;
    }
    for (const Family& family : kFamilies)
        if (const fs::path path = PathOf(family.*kind); !path.empty()) return path;
    return {};
}

/// Ascent and descent over the size of a letter, as the file of a TrueType font says them in its tables head and hhea. 1 when it
/// does not.
float LineOf(const fs::path& file) {
    const std::string font = ReadFile(file);
    const auto number = [&](size_t at, int bytes) {
        uint32_t value = 0;
        for (int i = 0; i < bytes; ++i) value = value << 8 | (at + i < font.size() ? static_cast<unsigned char>(font[at + i]) : 0u);
        return value;
    };
    size_t head = 0, hhea = 0;
    for (size_t i = 0, tables = number(4, 2); i < tables; ++i) {
        const size_t entry = 12 + i * 16;
        if (entry + 16 > font.size()) break;
        if (font.compare(entry, 4, "head") == 0) head = number(entry + 8, 4);
        if (font.compare(entry, 4, "hhea") == 0) hhea = number(entry + 8, 4);
    }
    const uint32_t units = head ? number(head + 18, 2) : 0;
    if (!units || !hhea) return 1;
    const float line = static_cast<float>(static_cast<int16_t>(number(hhea + 4, 2)) - static_cast<int16_t>(number(hhea + 6, 2))) / static_cast<float>(units);
    return line > 0.5f && line < 3 ? line : 1;
}

} // namespace

FontFile FindFont(Face face) {
    fs::path path;
    switch (face) {
    case Face::Text: path = OfFamily(&Family::text); break;
    case Face::Bold: path = OfFamily(&Family::bold); break;
    case Face::Italic: path = OfFamily(&Family::italic); break;
    case Face::BoldItalic: path = OfFamily(&Family::boldItalic); break;
    case Face::Mono: path = FirstOf(kMono); break;
    case Face::Narrow: path = FirstOf(kNarrow); break;
    }
    return path.empty() ? FontFile() : FontFile{path, LineOf(path)};
}

} // namespace next
