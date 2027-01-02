#include "nexthost/team/records.h"
#include "platform/files.h"
#include "platform/key_files.h"
#include <algorithm>
#include <array>
#include <charconv>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next::team {

namespace {

constexpr int64_t kLastSecond = 253'402'300'799; // of the year 9999
constexpr size_t kIdLetters = 64, kMostSign = 512, kMostPerson = 40;
/// What Windows, a shell, Python, Java or an installer runs when it is opened, or that changes what is run.
constexpr std::array kKinds = {".exe", ".dll", ".bat", ".cmd", ".ps1", ".lnk", ".js", ".vbs", ".py", ".scr", ".msi", ".com", ".pif", ".url", ".hta", ".vbe", ".jse", ".wsf", ".wsh", ".reg", ".cpl", ".jar",
                               ".psm1", ".psd1", ".scf", ".pyc", ".pyd", ".pyw", ".pyz", ".msp", ".mst", ".msix", ".appx", ".msc", ".inf", ".sys", ".ocx", ".drv", ".chm", ".application", ".appref-ms"};

/// How long it is for Windows, which counts in units of UTF-16.
size_t Letters(std::string_view text) {
    size_t letters = 0;
    for (const unsigned char each : text) letters += (each & 0xC0) != 0x80, letters += each >= 0xF0;
    return letters;
}

std::string Small(std::string_view text) {
    std::string small(text);
    for (char& each : small) each = each >= 'A' && each <= 'Z' ? static_cast<char>(each - 'A' + 'a') : each;
    return small;
}

bool HasControl(std::string_view text) {
    for (size_t i = 0; i < text.size(); ++i) {
        const auto at = [&](size_t more) { return i + more < text.size() ? static_cast<unsigned char>(text[i + more]) : 0; };
        const int first = at(0), second = at(1), third = at(2);
        if (first < 0x20 || first == 0x7F || (first == 0xC2 && second < 0xA0)) return true;
        // the letters that turn the direction of a line, which show "gnp.exe" as "exe.png"
        if (first == 0xE2 && ((second == 0x80 && (third == 0x8E || third == 0x8F || (third >= 0xAA && third <= 0xAE))) || (second == 0x81 && third >= 0xA6 && third <= 0xA9))) return true;
    }
    return false;
}

/// "con", "con.txt" and "con .txt" are all the console.
bool IsNameOfWindows(std::string_view name) {
    std::string stem = Small(name.substr(0, name.find('.')));
    while (stem.ends_with(' ')) stem.pop_back();
    constexpr std::array kNames = {"con", "prn", "aux", "nul", "conin$", "conout$", "clock$"};
    if (std::ranges::find(kNames, stem) != kNames.end()) return true;
    if (!stem.starts_with("com") && !stem.starts_with("lpt")) return false;
    const std::string_view number = std::string_view(stem).substr(3);
    return (number.size() == 1 && number[0] >= '0' && number[0] <= '9') || number == "\xC2\xB9" || number == "\xC2\xB2" || number == "\xC2\xB3";
}

/// "GIT~1" is another name for ".git" on a disk that makes short names.
bool IsShortName(std::string_view name) {
    const size_t mark = name.find('~');
    return mark != std::string_view::npos && mark + 1 < name.size() && name[mark + 1] >= '0' && name[mark + 1] <= '9' && name.substr(0, name.find('.')).size() <= 8;
}

/// The rule of key_files.cpp takes 50 us, which are 5 s for the assets of a large project. Each name that it knows has one of these words, and
/// test_team_state.py fails when it gets another one.
constexpr std::array kKeyWords = {"env", "pem", "key", "pfx", "p12", "ppk", "jks", "kdb", "ovpn", "id_", "npmrc", "pypirc", "netrc", "pgpass", "credential", "htpasswd",
                                  "secret", "auth", "token", "account", "login", "cookies", "local state", "wallet", "ssh", "aws", "gnupg", "azure", "kube", "docker"};

bool IsForKeys(const std::string& path) {
    const std::string small = Small(path);
    return std::ranges::any_of(kKeyWords, [&](const char* word) { return small.contains(word); }) && IsKeyFile(path);
}

void Field(std::string& bytes, std::string_view text) {
    for (int shift = 0; shift < 32; shift += 8) bytes += static_cast<char>(text.size() >> shift & 0xFF);
    bytes += text;
}

std::string TextOf(Writer writer) { return std::to_string(writer.pc) + "." + std::to_string(writer.life); }

/// Only as TextOf writes it, or one writer would have two names.
std::optional<Writer> WriterFrom(const std::string& text) {
    Writer writer;
    const char* const end = text.data() + text.size();
    const auto pc = std::from_chars(text.data(), end, writer.pc);
    if (pc.ec != std::errc() || pc.ptr == end || *pc.ptr != '.') return {};
    if (std::from_chars(pc.ptr + 1, end, writer.life).ec != std::errc() || TextOf(writer) != text) return {};
    return writer;
}

std::optional<std::string> TextIn(const Json& json, const char* key) {
    const auto found = json.find(key);
    return found != json.end() && found->is_string() ? std::optional(found->get<std::string>()) : std::nullopt;
}

std::optional<uint64_t> NumberFrom(const Json& json, uint64_t most) {
    if (!json.is_number_integer() || (!json.is_number_unsigned() && json.get<int64_t>() < 0)) return {};
    const uint64_t number = json.get<uint64_t>();
    return number <= most ? std::optional(number) : std::nullopt;
}

} // namespace

uint64_t NextCount(uint64_t count, const std::string& id) {
    uint64_t mark = 14695981039346656037ull;
    for (const unsigned char each : id) mark = (mark ^ each) * 1099511628211ull;
    // never 0, which Join gives to a count that nobody made
    return ((count >> kMarkBits) + 1) << kMarkBits | (mark >> (64 - kMarkBits)) | 1;
}

uint64_t Versions::Of(Writer writer) const {
    const auto found = std::ranges::lower_bound(m_all, writer, {}, &std::pair<Writer, uint64_t>::first);
    return found != m_all.end() && found->first == writer ? found->second : 0;
}

void Versions::Set(Writer writer, uint64_t count) {
    const auto found = std::ranges::lower_bound(m_all, writer, {}, &std::pair<Writer, uint64_t>::first);
    if (found != m_all.end() && found->first == writer) found->second = count;
    else m_all.insert(found, {writer, count});
    if (count == 0) m_all.erase(std::ranges::find(m_all, writer, &std::pair<Writer, uint64_t>::first));
}

void Versions::Join(const Versions& other) {
    for (const auto& [writer, count] : other.m_all) {
        const uint64_t ours = Of(writer);
        if (Knows(ours, count)) continue;
        // one number was given to two changes: only a higher one knows both
        Set(writer, Knows(count, ours) ? count : ((count >> kMarkBits) + 1) << kMarkBits);
    }
}

bool Versions::Covers(const Versions& other) const {
    return std::ranges::all_of(other.m_all, [&](const auto& each) { return Knows(Of(each.first), each.second); });
}

std::string SignedBytes(const std::string& project, const Record& record) {
    std::string bytes;
    for (const std::string_view each : {std::string_view("NextEditor asset 1"), std::string_view(project), std::string_view(record.path), std::string_view(record.id), std::string_view(record.from)}) Field(bytes, each);
    for (const std::string& each : {std::to_string(record.size), TextOf(record.by), std::to_string(record.time), std::to_string(record.versions.All().size())}) Field(bytes, each);
    for (const auto& [writer, count] : record.versions.All()) Field(bytes, TextOf(writer)), Field(bytes, std::to_string(count));
    return bytes;
}

Json VersionsJson(const Versions& versions) {
    Json json = Json::object();
    for (const auto& [writer, count] : versions.All()) json.push_back({TextOf(writer), count});
    return json;
}

std::optional<Versions> ReadVersions(const Json& json) {
    if (!json.is_object() || json.empty() || json.size() > kMostWriters) return {};
    Versions versions;
    for (const auto& [key, value] : json.items()) {
        const auto writer = WriterFrom(key);
        const auto count = NumberFrom(value, kMostCount);
        if (!writer || !count || *count >> kMarkBits == 0) return {};
        versions.Set(*writer, *count);
    }
    return versions;
}

Json RecordJson(const Record& record) {
    Json json = {{"path", record.path}};
    if (!record.IsDeleted()) json["id"] = record.id, json["size"] = record.size;
    json["versions"] = VersionsJson(record.versions);
    json["by"] = TextOf(record.by);
    json["time"] = record.time;
    if (!record.from.empty()) json["from"] = record.from;
    json["sign"] = record.sign;
    return json;
}

std::optional<Record> ReadRecord(const Json& json, std::string& problem) {
    const auto wrong = [&](std::string why) { return problem = std::move(why), std::nullopt; };
    if (!json.is_object()) return wrong("it is no record");
    const auto path = TextIn(json, "path"), by = TextIn(json, "by"), sign = TextIn(json, "sign");
    if (!path || !by || !sign || !json.contains("versions") || !json.contains("time")) return wrong("a field is missing");
    if (std::string why = WrongPath(*path); !why.empty()) return wrong(std::move(why));
    Record record;
    record.path = *path;
    if (json.contains("id")) {
        const auto id = TextIn(json, "id");
        const auto size = json.contains("size") ? NumberFrom(json["size"], kMostSize) : std::nullopt;
        if (!id || id->size() != kIdLetters || id->find_first_not_of("0123456789abcdef") != std::string::npos) return wrong("its id is wrong");
        if (!size) return wrong("its size is wrong");
        record.id = *id, record.size = *size;
    }
    const auto versions = ReadVersions(json["versions"]);
    const auto writer = WriterFrom(*by);
    if (!versions || !writer) return wrong("its versions are wrong");
    const auto time = NumberFrom(json["time"], kLastSecond);
    if (!time) return wrong("its time is wrong");
    if (json.contains("from")) {
        const auto from = TextIn(json, "from");
        if (!from || record.IsDeleted() || *from == *path || !WrongPath(*from).empty()) return wrong("the path that it had before is wrong");
        record.from = *from;
    }
    if (sign->empty() || sign->size() > kMostSign || !std::ranges::all_of(*sign, [](char each) { return each > ' ' && each <= '~'; })) return wrong("its signature is wrong");
    record.versions = *versions, record.by = *writer, record.time = static_cast<int64_t>(*time), record.sign = *sign;
    return record;
}

std::string WrongPath(const std::string& path) {
    if (path.empty()) return "the path is empty";
    if (path.size() > kMostLetters * 3 || Letters(path) > kMostLetters) return "the path is too long";
    if (!IsUtf8(path) || HasControl(path)) return "the path has a letter that is not shown";
    if (path.find_first_of("\\:*?\"<>|") != std::string::npos) return "the path has a letter that Windows does not allow";
    for (size_t start = 0; start <= path.size();) {
        const size_t end = std::min(path.find('/', start), path.size());
        const std::string_view name = std::string_view(path).substr(start, end - start);
        const bool isFolder = end < path.size();
        if (name.empty()) return "the path is not relative";
        if (name.ends_with('.') || name.ends_with(' ')) return "a name ends with a point or a space"; // also . and ..
        if (IsNameOfWindows(name)) return "a name belongs to Windows";
        if (IsShortName(name)) return "a name is a short name of Windows";
        if (isFolder && name.starts_with('.')) return "a folder begins with a point";
        if (!isFolder && Small(name).starts_with(".git")) return "the file belongs to git";
        start = end + 1;
    }
    return IsForKeys(path) ? "the file is one for keys" : "";
}

std::string KindThatRuns(const std::string& path) {
    const size_t point = path.find_last_of("./");
    if (point == std::string::npos || path[point] == '/') return "";
    std::string kind = Small(std::string_view(path).substr(point));
    return std::ranges::find(kKinds, kind) != kKinds.end() ? kind : "";
}

bool GoesThroughLink(const std::filesystem::path& project, const std::string& path) {
#ifdef _WIN32
    for (size_t end = 0; end < path.size();) {
        end = std::min(path.find('/', end + 1), path.size());
        WIN32_FIND_DATAW found;
        const HANDLE search = FindFirstFileW((project / PathFrom(path.substr(0, end))).c_str(), &found);
        if (search == INVALID_HANDLE_VALUE) return false; // what is not there is made by us
        FindClose(search);
        // files that a cloud keeps have the same mark with another tag, and lead nowhere else
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(found.dwReserved0)) return true;
    }
    return false;
#else
    for (size_t end = 0; end < path.size();) {
        end = std::min(path.find('/', end + 1), path.size());
        std::error_code ec;
        const auto status = std::filesystem::symlink_status(project / PathFrom(path.substr(0, end)), ec);
        if (ec) return false;
        if (std::filesystem::is_symlink(status)) return true;
    }
    return false;
#endif
}

std::string RefusedHere(const std::string& path, const PathRules& rules) {
    if (std::string why = WrongPath(path); !why.empty()) return why;
    if (Letters(PathText(rules.project)) + 1 + Letters(path) > kMostLetters) return "the path is too long with the folder of the project";
    if (!rules.isAsset || !rules.isAsset(path)) return "it is not in what the project shares";
    if (const std::string kind = KindThatRuns(path); !kind.empty() && !rules.allowedKinds.contains(kind)) return kind + " runs by itself and is not allowed here";
    return "";
}

std::string FoldedPath(const std::string& path) {
    if (std::ranges::all_of(path, [](char each) { return static_cast<unsigned char>(each) < 0x80; })) {
        std::string large = path;
        for (char& each : large) each = each >= 'a' && each <= 'z' ? static_cast<char>(each - 'a' + 'A') : each;
        return large;
    }
#ifdef _WIN32
    std::wstring wide = PathFrom(path).generic_wstring(), folded(wide.size(), 0);
    const int size = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, wide.data(), static_cast<int>(wide.size()), folded.data(), static_cast<int>(folded.size()), nullptr, nullptr, 0);
    return size > 0 ? PathText(std::filesystem::path(folded)) : path;
#else
    std::string large = path;
    for (char& each : large) each = each >= 'a' && each <= 'z' ? static_cast<char>(each - 'a' + 'A') : each;
    return large;
#endif
}

std::string PathBeside(const std::string& path, const std::string& person, const std::string& id) {
    std::string name;
    for (const char each : person) name += static_cast<unsigned char>(each) < 0x20 || std::string_view("\\/:*?\"<>|~\x7F").contains(each) ? '_' : each;
    if (!IsUtf8(name) || HasControl(name)) name = "another";
    while (Letters(name) > kMostPerson) {
        while ((name.back() & 0xC0) == 0x80) name.pop_back();
        name.pop_back();
    }
    const size_t start = path.rfind('/') + 1, point = path.rfind('.');
    const size_t end = point == std::string::npos || point <= start ? path.size() : point;
    return path.substr(0, end) + " (" + name + " " + id.substr(0, 4) + ")" + path.substr(end);
}

} // namespace next::team
