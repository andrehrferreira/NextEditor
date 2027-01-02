#include "nexthost/team/store.h"
#include "platform/files.h"
#include <algorithm>
#include <charconv>
#include <format>
#ifdef _WIN32
#include <windows.h>

#include <bcrypt.h>
#else
#include <cstring>
#include <strings.h>
#include <openssl/rand.h>
#endif

namespace next::team {
namespace {

namespace fs = std::filesystem;

constexpr const char* kSecrets = "key.dat";
constexpr const char* kKept = "link.json";
constexpr const char* kChanges = "chain.lines";
constexpr const char* kNote = "note.json";
constexpr std::string_view kForm = "team 1";
constexpr size_t kIdSize = 64, kLongestLetters = 64, kRoomForSecrets = 512;
constexpr std::pair<Stage, const char*> kStages[] = {{Stage::Making, "making"}, {Stage::Entering, "entering"}, {Stage::Knocking, "knocking"}, {Stage::Member, "member"}};

std::string_view TakeLine(std::string_view& rest) {
    const size_t end = rest.find('\n');
    const std::string_view line = rest.substr(0, end);
    rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
    return line;
}

void Clean(Wiped& secret) {
#ifdef _WIN32
    SecureZeroMemory(secret.text.data(), secret.text.size());
#else
    if (!secret.text.empty()) ::explicit_bzero(secret.text.data(), secret.text.size());
#endif
    secret.text.clear();
}

} // namespace

bool IsId(std::string_view text) {
    return text.size() == kIdSize && std::ranges::all_of(text, [](char letter) { return (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'f'); });
}

bool IsLetters(std::string_view text) {
    return !text.empty() && text.size() <= kLongestLetters && std::ranges::all_of(text, [](char letter) { return (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || letter == '-'; });
}

bool AddRandomHex(size_t bytes, std::string& to) {
    constexpr std::string_view kDigits = "0123456789abcdef";
    std::vector<unsigned char> random(bytes);
#ifdef _WIN32
    if (BCryptGenRandom(nullptr, random.data(), static_cast<ULONG>(random.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return false;
#else
    if (RAND_bytes(random.data(), static_cast<int>(random.size())) != 1) return false;
#endif
    to.reserve(to.size() + bytes * 2); // so that no copy of a key is left behind
    for (const unsigned char each : random) to += kDigits[each >> 4], to += kDigits[each & 15];
#ifdef _WIN32
    SecureZeroMemory(random.data(), random.size());
#else
    explicit_bzero(random.data(), random.size());
#endif
    return true;
}

// ─── The start ──────────────────────────────────────────────────────────────

void Store::Open(fs::path folder) {
    m_folder = std::move(folder);
    const Json note = Json::parse(ReadFile(m_folder / kNote), nullptr, false);
    if (note.is_object()) m_note = {note.value("why", ""), note.value("by", ""), note.value("time", int64_t{0})};
}

Store::Found Store::Look() {
    Clear();
    std::error_code problem;
    if (!fs::is_directory(m_folder, problem)) return Found::Nothing;
    std::vector<fs::path> places;
    for (const fs::directory_entry& each : fs::directory_iterator(m_folder, problem)) {
        const std::string name = PathText(each.path().filename());
        if (!each.is_directory(problem) || (name != kNew && !IsId(name))) continue;
        // Without its key a folder is one that was being deleted.
        if (fs::exists(each.path() / kSecrets, problem)) places.push_back(each.path());
        else m_toDelete.push_back(each.path());
    }
    TryAgain();
    if (places.empty()) return Found::Nothing;
    std::ranges::sort(places, {}, [&](const fs::path& each) { return each.filename() == kNew; }); // a network comes before one that is not done
    m_place = places.front();
    if (!ReadSecrets() || !ReadKept()) return Found::Broken;
    if (IsSettled()) kept.stage = Stage::Member, kept.network = PathText(m_place.filename());
    if (kept.stage == Stage::Making || kept.stage == Stage::Entering || (!IsSettled() && !IsId(kept.network))) {
        Forget();
        return Found::CutOff;
    }
    ReadChanges();
    return Found::Whole;
}

fs::path Store::Settled() const {
    std::error_code problem;
    for (const fs::directory_entry& each : fs::directory_iterator(m_folder, problem))
        if (IsId(PathText(each.path().filename())) && fs::exists(each.path() / kSecrets, problem)) return each.path();
    return {};
}

bool Store::ReadSecrets() {
    std::error_code problem;
    const fs::path file = m_place / kSecrets;
    const std::string sealed = ReadFile(file);
    // One that another program holds reads as empty or cut.
    if (const uintmax_t size = fs::file_size(file, problem); problem || sealed.empty() || sealed.size() != size) return false;
    Wiped text;
    if (!Unseal(sealed, text)) return false;
    std::string_view rest = text.text;
    if (TakeLine(rest) != kForm) return false;
    secrets.key.text = TakeLine(rest), secrets.letters.text = TakeLine(rest);
    const std::string_view time = TakeLine(rest);
    std::from_chars(time.data(), time.data() + time.size(), secrets.codeTime);
    secrets.codeBy = TakeLine(rest);
    return IsId(secrets.key.text);
}

bool Store::ReadKept() {
    try {
        const Json file = Json::parse(ReadFile(m_place / kKept));
        const std::string stage = file.at("stage");
        const auto known = std::ranges::find(kStages, stage, [](const auto& each) { return std::string_view(each.second); });
        if (known == std::end(kStages)) return false;
        kept = {known->first, file.at("server"), file.at("relay"), file.at("network"), file.at("port"), file.at("addresses"), file.at("seen"), file.at("knock"), file.at("number"), file.at("inviter"), file.at("since")};
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

void Store::ReadChanges() {
    const std::string text = ReadFile(m_place / kChanges);
    for (std::string_view rest = text; !rest.empty();) {
        Json change = Json::parse(TakeLine(rest), nullptr, false);
        if (!change.is_object()) return DropChanges(); // the door has the whole list
        m_changes.push_back(std::move(change));
    }
}

void Store::Clear() {
    kept = {};
    Clean(secrets.key), Clean(secrets.letters);
    secrets.codeTime = 0, secrets.codeBy.clear();
    m_changes = Json::array();
    m_place.clear();
}

// ─── What changes ───────────────────────────────────────────────────────────

std::string Store::Begin(Kept first) {
    TryAgain();
    if (!m_toDelete.empty()) return "Windows did not delete the files of the network before this one yet. Try again in a moment";
    Clear();
    kept = std::move(first);
    m_place = m_folder / kNew;
    std::string problem = AddRandomHex(kIdSize / 2, secrets.key.text) ? WriteSecrets() : "Windows gave no key";
    if (problem.empty()) problem = WriteKept();
    if (!problem.empty()) Forget();
    return problem;
}

std::string Store::WriteSecrets() {
    Wiped text;
    text.text.reserve(kRoomForSecrets);
    for (const std::string_view line : {kForm, std::string_view(secrets.key.text), std::string_view(secrets.letters.text)}) text.text.append(line).append("\n");
    text.text += std::format("{}\n{}\n", secrets.codeTime, secrets.codeBy);
    const std::string sealed = Seal(text);
    return sealed.empty() ? "Windows did not seal the key of this PC" : WriteWhole(m_place / kSecrets, sealed);
}

std::string Store::WriteKept() {
    const Json file = {{"stage", std::ranges::find(kStages, kept.stage, &std::pair<Stage, const char*>::first)->second}, {"server", kept.server}, {"relay", kept.relay}, {"network", kept.network}, {"port", kept.port}, {"addresses", kept.addresses}, {"seen", kept.seen}, {"knock", kept.knock}, {"number", kept.number}, {"inviter", kept.inviter}, {"since", kept.since}};
    return WriteWhole(m_place / kKept, file.dump(2) + "\n");
}

bool Store::Settle() {
    if (IsSettled()) return true;
    std::error_code problem;
    const fs::path to = m_folder / kept.network;
    fs::rename(m_place, to, problem);
    if (problem) return false;
    m_place = to;
    return true;
}

std::string Store::AddChanges(const Json& changes) {
    for (const Json& change : changes) {
        const size_t number = change.at("number").get<size_t>();
        if (!number || number > m_changes.size() + 1) return "The list of the team has a hole";
        m_changes.erase(m_changes.begin() + static_cast<std::ptrdiff_t>(number) - 1, m_changes.end());
        m_changes.push_back(change);
    }
    std::string text;
    for (const Json& change : m_changes) text += change.dump() + "\n";
    return WriteWhole(m_place / kChanges, text);
}

void Store::Forget() {
    if (!m_place.empty()) m_toDelete.push_back(m_place);
    Clear();
    TryAgain();
}

void Store::TryAgain() {
    std::erase_if(m_toDelete, [](const fs::path& place) {
        std::error_code problem;
        fs::remove(place / kSecrets, problem);
        if (problem) return false;
        fs::remove_all(place, problem);
        return !problem;
    });
}

void Store::SetNote(Note note) {
    m_note = std::move(note);
    std::error_code problem;
    if (m_note.why.empty()) fs::remove(m_folder / kNote, problem);
    else WriteWhole(m_folder / kNote, Json{{"why", m_note.why}, {"by", m_note.by}, {"time", m_note.time}}.dump() + "\n");
}

} // namespace next::team
