#include "nexthost/team/get.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <format>

namespace next::team {
namespace {

namespace fs = std::filesystem;
constexpr size_t kMostAtOnce = 4;
constexpr int kMostTries = 3;
constexpr double kBetweenTries = 5, kBetweenLooks = 2;
constexpr uint64_t kStaysFree = 5ull << 30;

/// The same for each name of one file, and for no other file of this disk. Empty when it is not there.
std::string NumberOf(const fs::path& file) {
#ifdef _WIN32
    const HANDLE handle = CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return "";
    FILE_ID_INFO about{};
    const bool isRead = GetFileInformationByHandleEx(handle, FileIdInfo, &about, sizeof(about));
    CloseHandle(handle);
    if (!isRead) return "";
    std::string number = std::format("{:x}-", about.VolumeSerialNumber);
    for (const BYTE each : about.FileId.Identifier) number += std::format("{:02x}", each);
    return number;
#else
    struct stat st{};
    if (::lstat(file.c_str(), &st) != 0) return "";
    return std::format("{:x}-{:x}", static_cast<unsigned long long>(st.st_dev), static_cast<unsigned long long>(st.st_ino));
#endif
}

/// After a kill: the second name that Place gave to a file on its way to the bin.
std::string CleanBin(const fs::path& note, const ToBin& toBin) {
    std::error_code ignored;
    if (!fs::exists(note, ignored)) return "";
    std::string problem;
    try {
        const Json was = Json::parse(ReadFile(note));
        const fs::path file = PathFrom(was.at("file"));
        const std::string number = was.at("number");
        const std::wstring begin = file.stem().wstring() + L" (mine";
        std::vector<fs::path> found;
        for (const fs::directory_entry& each : fs::directory_iterator(file.parent_path(), ignored))
            if (each.path().filename().wstring().starts_with(begin) && NumberOf(each.path()) == number) found.push_back(each.path());
        for (const fs::path& each : found)
            if (std::string why = toBin(each); !why.empty()) problem = PathText(each) + ": " + why;
    } catch (const std::exception&) { // half written: then the file had no second name yet
    }
    fs::remove(note, ignored);
    return problem;
}

/// The file that `from` holds gets the new name. Nothing goes to the bin, as nothing is there or it is not done.
std::string RenameNow(const Place& from, const fs::path& folder, const Deed& deed) {
    if (!from.IsStillThere()) return "Somebody put another file there meanwhile";
    if (FoldedPath(deed.from) != FoldedPath(deed.path)) {
        Place to(folder, deed.path);
        if (to.Hold() == Place::Is::kFree) return to.Put(from.File(), {});
        return to.Problem().empty() ? "another file has that name" : to.Problem();
    }
    // Only large and small letters differ, so both names are this file
    const auto folderOf = [](const std::string& path) { return path.substr(0, path.rfind('/') + 1); };
    if (folderOf(deed.from) != folderOf(deed.path)) return "the name of its folder differs by large and small letters, and other files are in it";
#ifdef _WIN32
    return MoveFileExW(from.File().c_str(), (folder / PathFrom(deed.path)).c_str(), 0) ? "" : std::format("It cannot be renamed: Windows answered with code {}", GetLastError());
#else
    std::error_code ec;
    std::filesystem::rename(from.File(), folder / PathFrom(deed.path), ec);
    return ec ? std::format("It cannot be renamed: {}", ec.message()) : std::string{};
#endif
}

bool IsNamed(const std::vector<std::string>& words, const std::string& path) {
    return std::ranges::any_of(words, [&](const std::string& word) { return word.empty() || word == path || (word.ends_with('/') && path.starts_with(word)); });
}

} // namespace

Get::Get(Given given) : m_given(std::move(given)), m_parts(m_given.project.folder / ".next-team") {
    try {
        const fs::path file = m_given.place / "get.json";
        std::error_code ignored;
        if (fs::exists(file, ignored)) m_before = Json::parse(ReadFile(file)).get<std::map<std::string, std::string>>();
    } catch (const std::exception&) { // the person presses again
    }
    for (const auto& [path, id] : m_before) m_words.push_back(path);
    m_cleaning = std::async(std::launch::async, [note = m_given.place / "bin.json", toBin = Bin(), wake = m_given.wake] {
        std::string problem = CleanBin(note, toBin);
        wake();
        return problem;
    });
}

void Get::Close() {
    for (const auto& [id, path] : m_fetched)
        if (!m_stopping.contains(id)) GiveTo(id, {}), m_given.link.Say({{"do", "stop"}, {"file", id}, {"part", PathText(PartOf(id))}});
    if (m_put.valid()) m_put.wait();
    if (m_cleaning.valid()) m_cleaning.wait();
    m_items.clear(); // waits for those that are on their way to hold a file
}

void Get::AtStep(const char* step) const {
#ifdef _WIN32
    if (m_given.programs.diesAt == step) TerminateProcess(GetCurrentProcess(), 9);
#else
    if (m_given.programs.diesAt == step) ::_exit(9);
#endif
}

bool Get::IsClean() {
    if (!m_cleaning.valid()) return true;
    if (m_cleaning.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
    m_problem = m_cleaning.get();
    return true;
}

fs::path Get::FileOf(const std::string& path) const { return m_given.project.folder / PathFrom(path); }

ToBin Get::Bin() const {
    if (!m_given.isCheck) return ToRecycleBin;
    return [folder = m_given.programs.bin](const fs::path& file) -> std::string {
        if (folder.empty()) return "This check has no bin";
        std::error_code why;
        fs::create_directories(folder, why);
        fs::rename(file, folder / file.filename(), why);
        return why ? "The bin of the check did not take it" : "";
    };
}

// ─── What the person wants ──────────────────────────────────────────────────

void Get::Want(const std::vector<std::string>& paths) {
    if (m_items.empty() && m_words.empty()) m_done = m_both = m_failed = 0, m_have = m_of = 0, m_placed.clear();
    m_problem.clear();
    std::ranges::copy(paths, std::back_inserter(m_words));
    m_sweep.clear(), m_swept = 0;
}

std::string Get::Do(Deed deed) {
    if (!m_given.project.state.Has(deed.path)) return "nobody knows it";
    if (m_items.contains(deed.path)) return "something is done with it already";
    if (std::string why = WhyNot(deed, LineOf(deed.path), m_given.project.state.MayChange()); !why.empty()) return why;
    if (m_items.empty() && m_words.empty()) m_done = m_both = m_failed = 0, m_have = m_of = 0, m_placed.clear();
    m_problem.clear();
    Item& item = m_items[deed.path];
    item.version = *WantedBy(deed), m_of += item.version.size;
    m_new.push_back(deed.path);
    item.deed = std::move(deed);
    return "";
}

void Get::Stop(const std::vector<std::string>& paths) {
    std::erase_if(m_words, [&](const std::string& word) { return IsNamed(paths, word); });
    m_sweep.clear(), m_swept = 0;
    std::vector<std::string> stopped;
    for (const auto& [path, item] : m_items)
        if (IsNamed(paths, path) && path != m_putting) stopped.push_back(path);
    for (const std::string& path : stopped) Drop(path);
    Keep();
}

State::Line Get::LineOf(const std::string& path) const {
    return m_given.project.state.LineOf(path, m_given.project.Rules([this](const std::string& asset) { return !m_rules || m_rules->IsAsset(asset); }));
}

std::optional<Record> Get::WantedBy(const Deed& deed) const {
    const State::Line line = LineOf(deed.path);
    if (!WhyNot(deed, line, m_given.project.state.MayChange()).empty()) return {};
    if (deed.Fetches()) return *std::ranges::find(line.versions, deed.take, &Record::id);
    return Record{.path = deed.path, .id = deed.kind == Deed::Kind::kRenameToo ? line.versions.front().id : ""};
}

std::optional<Record> Get::Wanted(const std::string& path, bool counts) {
    if (const auto item = m_items.find(path); item != m_items.end() && item->second.deed) return WantedBy(*item->second.deed);
    const State::Line line = LineOf(path);
    if (line.what == State::What::kBoth && counts) ++m_both;
    if ((line.what != State::What::kNotHere && line.what != State::What::kBehind) || !line.refused.empty() || line.versions.empty()) return {};
    return line.versions.front();
}

void Get::Sweep(double until) {
    if (m_words.empty()) {
        if (!m_new.empty() || m_isFirst) EndSweep(); // the first time also for what a kill left of a deed
        return;
    }
    if (m_sweep.empty()) m_sweep = m_given.project.state.Paths(), m_swept = 0;
    for (; m_swept < m_sweep.size(); ++m_swept) {
        if (SteadySeconds() > until) return void(m_hasMore = true);
        const std::string& path = *m_sweep[m_swept];
        if (m_items.contains(path) || !IsNamed(m_words, path)) continue;
        const std::optional<Record> version = Wanted(path, true);
        if (!version) continue;
        Item& item = m_items[path];
        item.version = *version, m_of += version->size;
        if (const auto before = m_before.find(path); before != m_before.end() && before->second != version->id) item.old = PartOf(before->second);
        m_new.push_back(path);
    }
    EndSweep();
}

void Get::EndSweep() {
    m_words.clear(), m_sweep.clear(), m_before.clear();
    uint64_t needs = kStaysFree;
    for (const auto& [path, item] : m_items)
        if (item.now == Now::kWaits || item.now == Now::kFetches) needs += item.version.size - std::min(item.version.size, item.have);
    std::error_code why;
    const uint64_t room = m_given.programs.room ? *m_given.programs.room : fs::space(m_given.project.folder, why).available;
    const bool hasRoom = why || room >= needs; // a disk that does not say it says so when it is full
    bool isLeftOut = false;
    for (const std::string& path : std::exchange(m_new, {})) {
        const auto item = m_items.find(path);
        if (item == m_items.end()) continue; // stopped meanwhile
        if (!item->second.Fetches()) m_deeds.push_back(path);
        else if (hasRoom) m_waiting.push_back(path);
        else Drop(path), isLeftOut = true;
    }
    if (isLeftOut) m_problem = std::format("The disk needs {:.1f} GB more, and 5 GB of it stay free", static_cast<double>(needs - room) / (1 << 30));
    if (std::exchange(m_isFirst, false)) CleanParts();
    m_triesAt = 0;
    Keep();
}

void Get::CleanParts() const {
    std::set<fs::path> wanted;
    for (const auto& [path, item] : m_items) wanted.insert(PartOf(item.version.id).filename()), wanted.insert(item.old.filename());
    std::error_code ignored;
    std::vector<fs::path> left;
    for (const fs::directory_entry& each : fs::directory_iterator(m_parts, ignored))
        if (each.path().extension() == ".part" && !wanted.contains(each.path().filename())) left.push_back(each.path());
    for (const fs::path& each : left) fs::remove(each, ignored);
}

void Get::Keep() {
    const fs::path file = m_given.place / "get.json";
    std::error_code ignored;
    if (m_items.empty() && m_words.empty()) return void(fs::remove(file, ignored));
    Json wanted = Json::object();
    for (const auto& [path, item] : m_items)
        if (!item.deed) wanted[path] = item.version.id; // after a start nobody knows what the person saw
    for (const std::string& word : m_words)
        if (!word.empty() && !word.ends_with('/')) wanted.emplace(word, "");
    if (const std::string problem = WriteWhole(file, wanted.dump()); !problem.empty()) m_problem = problem;
}

void Get::Drop(const std::string& path) {
    const auto found = m_items.find(path);
    if (found == m_items.end()) return;
    Item& item = found->second;
    std::error_code ignored;
    if (!item.old.empty()) fs::remove(item.old, ignored);
    if (item.now == Now::kFetches) StopFetch(path, item);
    else if (item.Fetches() && item.now != Now::kStops && item.now != Now::kWaits) fs::remove(PartOf(item.version.id), ignored), m_fetched.erase(item.version.id);
    m_of -= std::min(m_of, item.version.size);
    m_items.erase(found), m_active.erase(path);
    if (m_items.empty()) Keep();
}

void Get::StopFetch(const std::string& path, Item& item) {
    GiveTo(item.version.id, {}); // it may be whole by now, and its .part stays for the newer one
    m_given.link.Say({{"do", "stop"}, {"file", item.version.id}, {"part", PathText(PartOf(item.version.id))}});
    m_stopping.insert(item.version.id);
    m_fetched[item.version.id] = path;
    item.now = Now::kStops;
}

void Get::GiveTo(const std::string& id, const std::vector<std::string>& pcs) const { m_given.link.Say({{"do", "offer"}, {"file", id}, {"path", PathText(PartOf(id))}, {"to", pcs}}); }

void Get::RightsChanged() const {
    const std::vector<std::string> pcs = m_given.to();
    for (const auto& [id, path] : m_fetched)
        if (!m_stopping.contains(id)) GiveTo(id, pcs);
}

void Get::Fail(const std::string& path, const std::string& why) {
    m_problem = path + ": " + why;
    ++m_failed;
    Drop(path);
}

void Get::GiveUp(const std::string& path, const Item& item) {
    if (item.deed) Fail(path, "it changed meanwhile");
    else Drop(path);
}

void Get::Again(Item& item, double seconds, std::string why) {
    if (item.place) item.place->Let();
    item.now = Now::kWhole, item.againAt = SteadySeconds() + seconds, item.why = std::move(why);
}

// ─── From the other PC to its place ─────────────────────────────────────────

std::vector<std::string> Get::Update(double until, bool sees, std::shared_ptr<const AssetRules> rules) {
    if (rules) m_rules = std::move(rules);
    m_hasMore = false;
    std::vector<std::string> ready;
    if (!sees && m_isFirst) return ready; // or what is there already would come again
    Sweep(until);
    size_t atOnce = 0, held = 0;
    for (const std::string& path : std::set(m_active)) {
        if (Item& item = m_items.at(path); Go(path, item)) ready.push_back(path);
        const auto item = m_items.find(path);
        if (item == m_items.end() || item->second.isOpen) continue;
        if (item->second.Fetches()) ++atOnce;
        else if (item->second.place) ++held;
    }
    while (!m_deeds.empty() && held < kMostAtOnce) {
        if (SteadySeconds() > until) return m_hasMore = true, ready;
        const std::string path = std::move(m_deeds.front());
        m_deeds.pop_front();
        const auto found = m_items.find(path);
        if (found == m_items.end() || found->second.Fetches() || found->second.now != Now::kWaits) continue; // stopped meanwhile
        Item& item = found->second;
        item.now = Now::kWhole, m_active.insert(path);
        if (const std::string at = item.deed->At(); !at.empty()) item.place = std::make_unique<Place>(m_given.project.folder, at), ++held;
        if (Go(path, item)) ready.push_back(path);
    }
    const double now = SteadySeconds();
    if (now < m_triesAt) return ready;
    for (size_t left = m_waiting.size(); left && atOnce < kMostAtOnce; --left) {
        if (SteadySeconds() > until) return m_hasMore = true, ready;
        const std::string path = std::move(m_waiting.front());
        m_waiting.pop_front();
        const auto item = m_items.find(path);
        if (item == m_items.end() || item->second.now != Now::kWaits || m_active.contains(path)) continue; // stopped meanwhile
        if (Fetch(path, item->second)) ++atOnce;
        else if (m_items.contains(path)) m_waiting.push_back(path);
    }
    if (atOnce < kMostAtOnce) m_triesAt = now + kBetweenLooks; // nobody has the others now
    return ready;
}

bool Get::Fetch(const std::string& path, Item& item) {
    const std::optional<Record> version = Wanted(path, true);
    if (!version) return GiveUp(path, item), false;
    m_of +=version->size, m_of -= std::min(m_of, item.version.size);
    item.version = *version;
    if (item.againAt > SteadySeconds() || m_fetched.contains(version->id) || m_given.isTaken(version->id)) return false;
    const std::vector<std::string> from = m_given.from(*version);
    item.why = from.empty() ? "nobody who has it is connected" : "";
    if (from.empty()) return false;
    std::error_code ignored;
    fs::create_directories(m_parts, ignored);
    if (!fs::exists(m_parts / ".gitignore", ignored))
        if (const std::string problem = WriteWhole(m_parts / ".gitignore", "*\n"); !problem.empty()) return Fail(path, problem), false;
    Json order = {{"do", "fetch"}, {"file", version->id}, {"size", version->size}, {"part", PathText(PartOf(version->id))}, {"from", from}, {"to", m_given.to()}};
    if (const auto same = m_placed.find(version->id); same != m_placed.end()) order["old"] = PathText(FileOf(same->second));
    else if (!item.old.empty() && fs::exists(item.old, ignored)) order["old"] = PathText(item.old);
    else if (!m_given.project.state.HereAt(path).empty()) order["old"] = PathText(FileOf(path));
    m_given.link.Say(order);
    item.now = Now::kFetches, item.asked = {from.begin(), from.end()}, item.have = 0;
    m_fetched[version->id] = path, m_active.insert(path);
    return true;
}

bool Get::Go(const std::string& path, Item& item) {
    if (item.now == Now::kStops || item.now == Now::kReady || item.now == Now::kPuts) return false;
    const bool isHeld = item.now == Now::kHolds && item.hold.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
    if (item.now == Now::kHolds && !isHeld) return false;
    const std::optional<Record> version = Wanted(path, true);
    if (!version) return GiveUp(path, item), false;
    if (version->id != item.version.id) {   // a newer one came meanwhile
        if (item.now == Now::kFetches) return StopFetch(path, item), false;
        if (item.hold.valid()) item.hold.get();
        if (item.Fetches()) GiveTo(item.version.id, {});
        item.place.reset(), item.isOpen = false;
        item.old = PartOf(item.version.id), item.now = Now::kWaits;
        m_fetched.erase(item.version.id), m_active.erase(path), m_waiting.push_front(path), m_triesAt = 0;
        return false;
    }
    if (item.now == Now::kFetches) {
        const std::vector<std::string> from = m_given.from(*version);
        const std::set<std::string> on(from.begin(), from.end());
        item.why = on.empty() ? "nobody who has it is connected" : "";
        if (!std::ranges::includes(item.asked, on)) m_given.link.Say({{"do", "fetch"}, {"file", version->id}, {"size", version->size}, {"part", PathText(PartOf(version->id))}, {"from", from}, {"to", m_given.to()}});
        item.asked = on; // who comes back is asked again
    }
    if (item.now == Now::kWhole && SteadySeconds() >= item.againAt) {
        if (!item.place) return item.now = Now::kReady, true; // a deed without a file
        Hold(item);
    }
    if (item.now == Now::kHashed) return item.now = Now::kReady, true;
    if (!isHeld) return false;
    const Held held = item.hold.get();
    item.isOpen = held.is == Place::Is::kOpen;
    if (held.is == Place::Is::kRefused) return Fail(path, item.place->Problem()), false;
    if (item.isOpen) return Again(item, kBetweenLooks, held.programs), false;
    item.why.clear(), item.held.clear();
    AtStep("held");
    if (held.is == Place::Is::kFree) return item.now = Now::kReady, true;
    item.now = Now::kHashes;
    std::string asks = PathText(item.place->File()); // with \, as the look asks with /
    std::ranges::replace(asks, '/', '\\');
    m_given.link.Say({{"do", "hash"}, {"path", asks}});
    return false;
}

void Get::Hold(Item& item) {
    item.now = Now::kHolds;
    item.hold = std::async(std::launch::async, [place = item.place.get(), wake = m_given.wake] {
        Held held = {.is = place->Hold(), .programs = {}};
        if (held.is == Place::Is::kOpen) held.programs = place->Programs();
        wake();
        return held;
    });
}

bool Get::TakeHash(const std::string& path, const std::string& id) {
    for (const std::string& each : m_active) {
        Item& item = m_items.at(each);
        if (item.now != Now::kHashes) continue;
        std::string asked = PathText(item.place->File());
        std::ranges::replace(asked, '/', '\\');
        if (asked != path) continue;
        item.held = id;
        if (id.empty()) Again(item, kBetweenTries, "the file there cannot be read");
        else item.now = Now::kHashed;
        return true;
    }
    return false;
}

bool Get::TakeLine(const Json& line) {
    const std::string id = line.value("file", ""), what = line.at("is");
    const auto fetched = m_fetched.find(id);
    if (fetched == m_fetched.end() || PathFrom(line.value("part", "")) != PartOf(id)) return false;
    const std::string path = fetched->second;
    const auto item = m_items.find(path);
    if (m_stopping.contains(id)) {
        if (what == "piece-count") return true;
        m_stopping.erase(id), m_fetched.erase(fetched);
        m_triesAt = 0;
        if (item != m_items.end() && item->second.now == Now::kStops) { // for the newer version of it
            item->second.old = PartOf(id), item->second.now = Now::kWaits;
            m_active.erase(path), m_waiting.push_front(path);
        } else if (std::error_code ignored; item == m_items.end()) {
            fs::remove(PartOf(id), ignored);
        }
        return true;
    }
    if (item == m_items.end() || item->second.now != Now::kFetches) return true;
    Item& now = item->second;
    if (what == "piece-count") {
        now.have = static_cast<uint64_t>(static_cast<double>(now.version.size) * line.at("have").get<double>() / std::max(1.0, line.at("of").get<double>()));
    } else if (what == "whole") {
        AtStep("whole");
        std::error_code ignored;
        if (!now.old.empty()) fs::remove(std::exchange(now.old, {}), ignored);
        now.have = now.version.size, now.now = Now::kWhole, now.againAt = 0;
        now.place = std::make_unique<Place>(m_given.project.folder, now.deed ? now.deed->At() : path);
    } else if (const std::string why = line.value("why", ""); why == "nobody-has-it" || why == "nobody-gives" || why == "stopped" || why == "in-use") {
        now.now = Now::kWaits, now.why = why, now.againAt = SteadySeconds() + kBetweenTries;
        m_fetched.erase(fetched), m_active.erase(path), m_waiting.push_back(path);
    } else {
        m_fetched.erase(fetched);
        now.now = Now::kWaits; // the program has it no more, so there is nothing to stop
        Fail(path, why);
    }
    return true;
}

void Get::HasFallen() {
    m_fetched.clear(), m_stopping.clear();
    m_triesAt = 0;
    for (const std::string& path : std::set(m_active)) {
        Item& item = m_items.at(path);
        if (item.now == Now::kHashes) Again(item, 0, ""); // the answer never comes
        if (item.now == Now::kFetches || item.now == Now::kStops) item.now = Now::kWaits, m_active.erase(path), m_waiting.push_front(path);
        else if (item.Fetches()) m_fetched[item.version.id] = path;
    }
}

// ─── The turn in the queue ──────────────────────────────────────────────────

void Get::Put(const std::string& path, const std::function<bool(const std::string& path)>& isQuiet) {
    const auto found = m_items.find(path);
    if (found == m_items.end() || found->second.now != Now::kReady) return; // stopped meanwhile
    Item& item = found->second;
    const State& state = m_given.project.state;
    const std::optional<Record> version = Wanted(path, false);
    const std::string at = item.deed ? item.deed->At() : path;
    const bool renames = item.deed && item.deed->kind == Deed::Kind::kRenameToo;
    m_isThere = !renames && item.held == item.version.id;
    // The look at the folder is some seconds behind: what it does not know yet is a change of here, and stays
    if (!isQuiet(path) || !isQuiet(at) || !version || version->id != item.version.id || (renames && item.held != item.version.id) || (!m_isThere && state.HereAt(at) != item.held)) return Again(item, kBetweenLooks, "it was changed here just now");
    if (!m_isThere && !item.held.empty() && item.deed && item.deed->kind == Deed::Kind::kTakeBoth) return Fail(path, "another file has the name " + at);
    m_putting = path, item.now = Now::kPuts;
    if (m_isThere) return;
    // What a person takes away with a button goes to the bin always, also when another PC made it
    const bool isMine = item.deed ? !item.held.empty() : state.IsMadeHere(path);
    m_put = std::async(std::launch::async, [this, place = item.place.get(), part = item.Fetches() ? PartOf(item.version.id) : fs::path(), isMine, renamed = renames ? item.deed : std::nullopt, folder = m_given.project.folder] {
        std::string problem = renamed ? RenameNow(*place, folder, *renamed) : PutNow(*place, part, isMine);
        m_given.wake();
        return problem;
    });
}

std::string Get::PutNow(Place& place, const fs::path& part, bool isMine) const {
    if (!isMine) return place.Put(part, {});
    const fs::path note = m_given.place / "bin.json";
    if (std::string problem = WriteWhole(note, Json{{"file", PathText(place.File())}, {"number", NumberOf(place.File())}}.dump()); !problem.empty()) return problem;
    const ToBin toBin = [&](const fs::path& second) {
        AtStep("second name");
        std::string why = Bin()(second);
        AtStep("bin");
        return why;
    };
    std::string problem = part.empty() ? place.Remove(toBin) : place.Put(part, toBin);
    std::error_code ignored;
    fs::remove(note, ignored); // who takes the file out of the bin again keeps it
    return problem;
}

std::vector<Took> Get::EndPut() {
    if (m_putting.empty() || (m_put.valid() && m_put.wait_for(std::chrono::seconds(0)) != std::future_status::ready)) return {};
    const std::string problem = m_put.valid() ? m_put.get() : "", path = std::exchange(m_putting, {});
    Item& item = m_items.at(path);
    if (!problem.empty()) {
        if (++item.tries >= kMostTries) return Fail(path, problem), std::vector<Took>();
        return Again(item, kBetweenLooks, problem), std::vector<Took>();
    }
    AtStep("put");
    const State& state = m_given.project.state;
    std::vector<Took> took = item.deed ? AfterDeed(*item.deed, LineOf(path), state.SizeHere(path), next::Now()) : std::vector<Took>{{.path = path, .id = item.version.id, .size = item.version.size, .time = item.version.time}};
    const uint64_t size = item.version.size;
    if (item.Fetches()) m_placed[item.version.id] = item.deed ? item.deed->At() : path;
    item.place.reset();
    Drop(path);
    ++m_done, m_have += size, m_of += size;
    m_triesAt = 0;
    return took;
}

// ─── What the page shows ────────────────────────────────────────────────────

Json Get::About() const {
    uint64_t have = m_have;
    for (const std::string& path : m_active) have += m_items.at(path).have;
    return {{"left", m_items.size()}, {"isBusy", !m_words.empty()}, {"done", m_done}, {"both", m_both}, {"failed", m_failed}, {"have", have}, {"of", m_of}, {"problem", m_problem}};
}

Json Get::AboutOf(const std::string& path) const {
    const auto found = m_items.find(path);
    if (found == m_items.end()) return nullptr;
    const Item& item = found->second;
    const char* const now = item.isOpen ? "open" : item.now == Now::kWaits || item.now == Now::kStops ? "waits" : item.now == Now::kFetches ? "comes" : "puts";
    return {{"now", now}, {"have", item.have}, {"of", item.version.size}, {"why", item.why}};
}

} // namespace next::team
