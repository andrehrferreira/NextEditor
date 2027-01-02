#include "nexthost/team/state.h"
#include "platform/files.h"
#include <algorithm>
#include <charconv>
#include <format>
#include <ranges>
#ifdef _WIN32
#include <windows.h>

#include <bcrypt.h>
#else
#include <openssl/sha.h>
#endif

namespace next::team {

namespace {

constexpr size_t kDigestLetters = 16, kMarkLetters = 12, kMostMessage = 60'000, kMostRefused = 20;
/// Somebody who means harm could fill a path with versions. Only their own are refused then. A PC has one, and one more for each time that its
/// state was lost.
constexpr int kMostOfOnePc = 16;
constexpr size_t kMostLives = 64;

/// The same on every PC, so it is no hash that a library may change.
size_t GroupOf(const std::string& path) {
    uint32_t hash = 2166136261;
    for (const unsigned char each : path) hash = (hash ^ each) * 16777619;
    return (hash ^ hash >> 8 ^ hash >> 16 ^ hash >> 24) & 0xFF;
}

std::array<uint64_t, 2> Hash(const std::string& bytes) {
    std::array<uint64_t, 4> hash = {};
#ifdef _WIN32
    BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())), static_cast<ULONG>(bytes.size()), reinterpret_cast<PUCHAR>(hash.data()), sizeof hash);
#else
    SHA256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), reinterpret_cast<unsigned char*>(hash.data()));
#endif
    return {hash[0], hash[1]};
}

uint64_t Short(uint64_t mark) { return mark >> 16; }

/// Numbers of the same length as hex, one after the other. Nothing when it is no such text.
std::optional<std::vector<uint64_t>> NumbersIn(const Json& json, size_t letters) {
    if (!json.is_string()) return {};
    const auto& text = json.get_ref<const std::string&>();
    if (text.size() % letters != 0) return {};
    std::vector<uint64_t> numbers(text.size() / letters);
    for (size_t i = 0; i < numbers.size(); ++i) {
        const char* const start = text.data() + i * letters;
        const auto read = std::from_chars(start, start + letters, numbers[i], 16);
        if (read.ec != std::errc() || read.ptr != start + letters) return {};
    }
    return numbers;
}

/// Marks for each group, in messages that are not too long.
class MarkMessages {
public:
    explicit MarkMessages(const char* name) : m_name(name) {}

    void Add(size_t group, std::string marks) {
        if (m_size + marks.size() > kMostMessage) End();
        m_size += marks.size() + 8;
        m_groups[std::to_string(group)] = std::move(marks);
    }
    void End() {
        if (!m_groups.empty()) messages.push_back({{m_name, std::move(m_groups)}});
        m_groups = Json::object(), m_size = 0;
    }

    std::vector<Json> messages;

private:
    const char* m_name;
    Json m_groups = Json::object();
    size_t m_size = 0;
};

/// Calls with each group of such a message and its marks, sorted.
template<typename Each> void ReadMarks(const Json& groups, Each each) {
    if (!groups.is_object()) return;
    for (const auto& [key, value] : groups.items()) {
        size_t group = 0;
        const auto read = std::from_chars(key.data(), key.data() + key.size(), group);
        auto marks = NumbersIn(value, kMarkLetters);
        if (read.ec != std::errc() || read.ptr != key.data() + key.size() || group > 255 || !marks) continue;
        std::ranges::sort(*marks);
        each(group, *marks);
    }
}

} // namespace

State::State(std::string project, uint32_t pc, Means means) : m_project(std::move(project)), m_pc(pc), m_means(std::move(means)) { BeginLife(); }

void State::BeginLife() {
    uint32_t life = m_means.random();
    while (std::ranges::find(m_lives, life) != m_lives.end()) ++life;
    m_lives.push_back(life);
}

const State::Item* State::FindItem(const std::string& path) const {
    const Group& group = m_groups[GroupOf(path)];
    const auto found = group.find(path);
    return found == group.end() ? nullptr : &*found;
}

State::Entry* State::Find(const std::string& path) {
    Group& group = m_groups[GroupOf(path)];
    const auto found = group.find(path);
    return found == group.end() ? nullptr : &found->second;
}

/// Null when the project has too many.
State::Entry* State::FindOrMake(const std::string& path) {
    if (Entry* const entry = Find(path)) return entry;
    if (m_count >= kMostRecords) return nullptr;
    ++m_count;
    Item& item = *m_groups[GroupOf(path)].try_emplace(path).first;
    m_sorted.insert(&item), m_folded.emplace(std::hash<std::string>()(FoldedPath(path)), &item);
    return &item.second;
}

uint64_t State::MarkOf(const Record& record) const { return Short(Hash(SignedBytes(m_project, record))[0]); }

/// Another PC has a change of this PC that this PC does not know: its state is an older one that was put back. What was changed here since
/// then has numbers that the team gave to something else, and would look old to all.
std::optional<Writer> State::CountedTwice(const Entry& entry, const Record& record) const {
    for (const uint32_t life : m_lives) {
        const Writer me{m_pc, life};
        const uint64_t said = record.versions.Of(me);
        if (!Knows(entry.mine.versions.Of(me), said) && std::ranges::none_of(entry.heads, [&](const Head& head) { return Knows(head.record.versions.Of(me), said); })) return me;
    }
    return {};
}

/// One version alone need not know all of it: what several made the same is known to this PC from each of them.
bool State::IsKnown(const Entry& entry) {
    Versions known;
    for (const Head& head : entry.heads) known.Join(head.record.versions);
    return !entry.heads.empty() && known.Covers(entry.mine.versions);
}

/// The same content made by several is no conflict, and the next change here is newer than all of them.
void State::JoinEqual(Entry& entry) {
    if (entry.mine.versions.All().empty()) return;
    for (const Head& head : entry.heads)
        if (head.record.id == entry.mine.id) entry.mine.versions.Join(head.record.versions);
}

bool State::IsBefore(const Head& one, const Head& other) const {
    const auto place = [&](const Head& head) { return std::tuple(m_removed.contains(head.record.by.pc), head.mark.first, head.mark.second); };
    return place(one) < place(other);
}

State::Merged State::Merge(const Record& record, bool isOurs, std::string& problem, std::vector<Record>* made) {
    const std::string bytes = SignedBytes(m_project, record);
    const auto hash = Hash(bytes);
    const Head now{record, {hash[0], hash[1]}};
    int ofThisPc = 0;
    if (const Entry* const known = Find(record.path)) {
        for (const Head& head : known->heads) {
            if (head.mark == now.mark) return Merged::kKnown;
            // The same version twice: two signed again what somebody left behind, or a PC that counted twice made the same content at another time
            const bool isSame = head.record.versions == record.versions;
            if (isSame ? head.record.id == record.id && IsBefore(head, now) : head.record.versions.Covers(record.versions)) return Merged::kKnown;
            ofThisPc += head.record.by.pc == record.by.pc && !record.versions.Covers(head.record.versions);
        }
    }
    const auto refuse = [&](const char* why) { return problem = why, Merged::kRefused; };
    if (ofThisPc >= kMostOfOnePc) return refuse("one PC has too many versions of it");
    if (!isOurs && !m_means.check(record, bytes)) return refuse("it is not signed by somebody who may change the project");
    Entry* const entry = FindOrMake(record.path);
    if (!entry) return refuse("the project has too many assets");
    const std::optional<Writer> twice = made ? CountedTwice(*entry, record) : std::nullopt;

    uint64_t& digest = m_digests[GroupOf(record.path)];
    std::erase_if(entry->heads, [&](const Head& head) {
        const bool isOlder = record.versions.Covers(head.record.versions) && (head.record.versions != record.versions || head.record.id == record.id);
        if (isOlder) digest -= head.mark.first;
        return isOlder;
    });
    entry->heads.push_back(now);
    digest += now.mark.first;

    Mine& mine = entry->mine;
    if (twice) {
        if (*twice == Me() && m_lives.size() < kMostLives) BeginLife();
        // Also when this record does not cover it: one that comes later may, and the count is known by then
        if (mine.life == twice->life && mine.id != record.id) {
            Record again{.path = record.path, .id = mine.id, .size = mine.size, .versions = mine.versions, .time = record.time};
            again.versions.Set(*twice, mine.before); // the number that was given twice is taken back
            const uint64_t before = again.versions.Of(Me());
            if (const Made issued = Issue(again); issued.record) {
                mine.versions = issued.record->versions, mine.life = Me().life, mine.before = before;
                made->push_back(*issued.record);
            } else if (mine.isHere) mine.untold = mine.id;
        }
    }
    JoinEqual(*entry);
    return Merged::kNew;
}

/// Counts, signs and keeps a record of this PC. Its versions are those that it is newer than.
State::Made State::Issue(Record record) {
    if (!m_mayChange) return {.problem = "this person may not change the project"};
    const auto next = [&] {
        uint64_t count = record.versions.Of(Me());
        if (const Entry* const entry = Find(record.path)) {
            count = std::max(count, entry->mine.versions.Of(Me()));
            for (const Head& head : entry->heads) count = std::max(count, head.record.versions.Of(Me()));
        }
        return NextCount(count, record.id);
    };
    if (next() > kMostCount) BeginLife(); // only somebody who means harm counts that far for another
    record.by = Me();
    record.versions.Set(Me(), next());
    record.sign = m_means.sign(SignedBytes(m_project, record));
    if (record.sign.empty()) return {.problem = "it was not signed"};
    std::string problem;
    if (!ReadRecord(RecordJson(record), problem)) return {.problem = problem}; // the others would refuse it
    if (Merge(record, true, problem, nullptr) != Merged::kNew) return {.problem = problem};
    return {.record = std::move(record)};
}

State::Made State::Make(const std::string& path, const std::string& id, uint64_t size, const Versions& base, int64_t time, const std::string& from) {
    const Record before{.path = path, .id = id, .size = size, .versions = base, .time = time, .from = from};
    Made made = Issue(before);
    if (made.record) {
        Entry& entry = *Find(path);
        // the count of the life after Issue, which may have begun another one
        entry.mine = {.versions = made.record->versions, .id = id, .size = size, .isHere = !id.empty(), .life = Me().life, .before = before.versions.Of(Me())};
        JoinEqual(entry);
    }
    return made;
}

State::Made State::Change(const std::string& path, const std::string& id, uint64_t size, int64_t time, const std::string& from) {
    if (std::string problem = WrongPath(path); !problem.empty()) return {.problem = std::move(problem)};
    Entry* const entry = FindOrMake(path);
    if (!entry) return {.problem = "the project has too many assets"};
    Mine& mine = entry->mine;
    if (mine.id == id && IsKnown(*entry)) {
        mine.isHere = true, mine.untold.clear();
        return {};
    }
    for (const Head& head : entry->heads) {
        if (head.record.id != id || !head.record.versions.Covers(mine.versions)) continue;
        mine = {.versions = head.record.versions, .id = id, .size = size, .isHere = true};
        JoinEqual(*entry);
        return {};
    }
    if (!m_mayChange) {
        mine.isHere = true, mine.untold = id;
        return {};
    }
    return Make(path, id, size, mine.versions, time, from);
}

State::Made State::Changed(const std::string& path, const std::string& id, uint64_t size, int64_t time) { return Change(path, id, size, time, ""); }

State::Made State::Deleted(const std::string& path, int64_t time) {
    Entry* const entry = Find(path);
    if (!entry || entry->mine.versions.All().empty() || entry->mine.id.empty()) return {};
    if (!m_mayChange) {
        Lost(path);
        return {};
    }
    return Make(path, "", 0, entry->mine.versions, time);
}

void State::Lost(const std::string& path) {
    if (Entry* const entry = Find(path)) entry->mine.isHere = false, entry->mine.untold.clear();
}

void State::LeaveFolder() {
    for (Group& group : m_groups)
        for (auto& [path, entry] : group) entry.mine = {};
    BeginLife();
}

std::vector<State::Made> State::Renamed(const std::string& from, const std::string& to, uint64_t size, int64_t time) {
    const Entry* const entry = Find(from);
    if (!entry || entry->mine.id.empty()) return {{.problem = "the old path is not known"}};
    const std::string id = entry->mine.id;
    const Entry* const there = Find(to);
    // When the new path was seen first, this PC has told it without the old one
    const bool isTold = there && there->mine.isHere && there->mine.life && there->mine.id == id && IsKnown(*there);
    std::vector<Made> made = {isTold ? Make(to, id, size, Versions(there->mine.versions), time, from) : Change(to, id, size, time, from)};
    if (made[0].problem.empty()) made.push_back(Deleted(from, time));
    return made;
}

std::string State::LostWith(const std::string& id) const {
    for (const Group& group : m_groups)
        for (const auto& [path, entry] : group)
            if (!id.empty() && entry.mine.id == id && !entry.mine.isHere) return path;
    return "";
}

State::Made State::Took(const Record& version, int64_t time) {
    Entry* const entry = Find(version.path);
    if (!entry) return {.problem = "the asset is not known"};
    Mine& mine = entry->mine;
    const bool isAgainstOurs = std::ranges::any_of(mine.versions.All(), [&](const auto& each) { return each.first.pc == m_pc && !Knows(version.versions.Of(each.first), each.second); });
    if (isAgainstOurs && m_mayChange) {
        Versions both = mine.versions;
        both.Join(version.versions);
        return Make(version.path, version.id, version.size, both, time);
    }
    const bool isSame = mine.id == version.id; // it was lost and is here again, and who made it stays known
    mine = {.versions = version.versions, .id = version.id, .size = version.size, .isHere = !version.IsDeleted(), .life = isSame ? mine.life : std::nullopt, .before = isSame ? mine.before : 0};
    JoinEqual(*entry);
    return {};
}

State::Made State::MakeNewest(const std::string& path, const std::string& id, uint64_t size, int64_t time) {
    const Entry* const entry = Find(path);
    if (!entry) return {.problem = "the asset is not known"};
    Versions all = entry->mine.versions;
    for (const Head& head : entry->heads) all.Join(head.record.versions);
    return Make(path, id, size, all, time);
}

std::vector<Record> State::SignAgain(std::set<uint32_t> removed) {
    m_removed = std::move(removed);
    std::vector<Record> made;
    if (m_removed.empty() || m_removed.contains(m_pc) || !m_mayChange) return made;
    for (const Group& group : m_groups)
        for (const auto& [path, entry] : group) {
            std::vector<Record> theirs;
            for (const Head& head : entry.heads)
                if (m_removed.contains(head.record.by.pc)) theirs.push_back(head.record);
            for (Record& record : theirs) {
                record.by = Me(), record.sign = m_means.sign(SignedBytes(m_project, record));
                std::string problem;
                if (!record.sign.empty() && Merge(record, true, problem, nullptr) == Merged::kNew) made.push_back(std::move(record));
            }
        }
    return made;
}

bool State::SetSign(const Record& record) {
    Entry* const entry = Find(record.path);
    if (!entry) return false;
    const auto hash = Hash(SignedBytes(m_project, record)); // the signature is not in it
    const auto head = std::ranges::find(entry->heads, Mark{hash[0], hash[1]}, &Head::mark);
    if (head == entry->heads.end()) return false;
    head->record.sign = record.sign;
    return true;
}

std::vector<Record> State::Unsigned() const {
    std::vector<Record> records;
    for (const Group& group : m_groups)
        for (const auto& [path, entry] : group)
            for (const Head& head : entry.heads)
                if (head.record.sign == kSignedLater) records.push_back(head.record);
    return records;
}

Json State::Digests() const {
    std::string all;
    for (const uint64_t digest : m_digests) all += std::format("{:016x}", digest);
    return {{"digests", all}};
}

std::optional<State::Give> State::GiveOf(const Record& record) const {
    const Item* const item = FindItem(record.path);
    if (!item) return {};
    const auto hash = Hash(SignedBytes(m_project, record));
    if (std::ranges::find(item->second.heads, Mark{hash[0], hash[1]}, &Head::mark) == item->second.heads.end()) return {};
    return Give{&item->first, Short(hash[0])};
}

Json State::NextMessage(std::deque<Give>& gives) const {
    Json records = Json::array();
    for (size_t size = 0; !gives.empty(); gives.pop_front()) {
        const std::vector<Head>& heads = FindItem(*gives.front().path)->second.heads;
        const auto head = std::ranges::find(heads, gives.front().mark, [](const Head& each) { return Short(each.mark.first); });
        if (head == heads.end()) continue;
        const Record& record = head->record;
        size += 220 + record.path.size() + record.from.size() + record.sign.size() + record.versions.All().size() * 40; // at least what it is as text
        if (size > kMostMessage && !records.empty()) break;
        records.push_back(RecordJson(record));
    }
    return records.empty() ? Json() : Json{{"records", std::move(records)}};
}

State::Received State::Receive(const Json& message) {
    Received received;
    if (!message.is_object()) return received;
    if (const auto digests = message.find("digests"); digests != message.end()) {
        const auto theirs = NumbersIn(*digests, kDigestLetters);
        if (!theirs || theirs->size() != m_digests.size()) return received;
        MarkMessages marks("marks");
        for (size_t i = 0; i < m_digests.size(); ++i) {
            if ((*theirs)[i] == m_digests[i]) continue;
            std::string ours;
            for (const auto& [path, entry] : m_groups[i])
                for (const Head& head : entry.heads) ours += std::format("{:012x}", Short(head.mark.first));
            marks.Add(i, std::move(ours));
        }
        marks.End();
        received.answers = std::move(marks.messages);
    }
    if (const auto marks = message.find("marks"); marks != message.end()) {
        MarkMessages asks("ask");
        ReadMarks(*marks, [&](size_t group, const std::vector<uint64_t>& theirs) {
            std::vector<uint64_t> ours;
            for (const auto& [path, entry] : m_groups[group])
                for (const Head& head : entry.heads) {
                    ours.push_back(Short(head.mark.first));
                    if (!std::ranges::binary_search(theirs, ours.back())) received.gives.push_back({&path, ours.back()});
                }
            std::ranges::sort(ours);
            std::string missing;
            for (const uint64_t mark : theirs)
                if (!std::ranges::binary_search(ours, mark)) missing += std::format("{:012x}", mark);
            if (!missing.empty()) asks.Add(group, std::move(missing));
        });
        asks.End();
        received.answers = std::move(asks.messages);
    }
    if (const auto ask = message.find("ask"); ask != message.end())
        ReadMarks(*ask, [&](size_t group, const std::vector<uint64_t>& asked) {
            for (const auto& [path, entry] : m_groups[group])
                for (const Head& head : entry.heads)
                    if (std::ranges::binary_search(asked, Short(head.mark.first))) received.gives.push_back({&path, Short(head.mark.first)});
        });
    if (const auto records = message.find("records"); records != message.end() && records->is_array())
        for (const Json& each : *records) {
            std::string problem;
            const auto record = ReadRecord(each, problem);
            const Merged merged = record ? Merge(*record, false, problem, &received.made) : Merged::kRefused;
            if (merged == Merged::kNew) received.news.push_back(*record);
            if (merged == Merged::kRefused && received.refused.size() < kMostRefused) received.refused.push_back((record ? record->path + ": " : "") + problem);
        }
    return received;
}

uint64_t State::Total() const {
    uint64_t total = 0;
    for (const uint64_t digest : m_digests) total = total * 31 + digest;
    return total;
}

/// "all" says that every current version is here, with a number that is only the same for equal states. Then come those that are and that are not.
std::vector<Json> State::Have(bool mayCount) const {
    std::string yes, no;
    for (const Group& group : m_groups)
        for (const auto& [path, entry] : group)
            for (const Head& head : entry.heads)
                if (!head.record.IsDeleted()) (entry.mine.isHere && entry.mine.untold.empty() && entry.mine.id == head.record.id ? yes : no) += std::format("{:012x}", Short(head.mark.first));
    const bool isMost = mayCount && yes.size() > no.size();
    const std::string& marks = isMost ? no : yes;
    std::vector<Json> messages = {{{"have", {{isMost ? "all" : "none", std::format("{:016x}", Total())}}}}};
    for (size_t at = 0; at < marks.size(); at += kMostMessage) messages.push_back({{"have", {{isMost ? "no" : "yes", marks.substr(at, kMostMessage)}}}});
    return messages;
}

Json State::Have(const std::vector<std::string>& paths) const {
    std::string yes, no;
    for (const std::string& path : paths) {
        const Group& group = m_groups[GroupOf(path)];
        const auto found = group.find(path);
        if (found == group.end()) continue;
        const Mine& mine = found->second.mine;
        for (const Head& head : found->second.heads) (mine.isHere && mine.untold.empty() && mine.id == head.record.id ? yes : no) += std::format("{:012x}", Short(head.mark.first));
    }
    return {{"have", {{"yes", yes}, {"no", no}}}};
}

bool State::ReadHave(const Json& message, std::unordered_set<uint64_t>& has) const {
    if (!message.is_object() || !message.contains("have") || !message["have"].is_object()) return true;
    const Json& have = message["have"];
    bool isEqual = true;
    if (have.contains("none")) has.clear();
    if (have.contains("all")) {
        has.clear();
        const auto total = NumbersIn(have["all"], kDigestLetters);
        isEqual = total && total->size() == 1 && total->front() == Total();
        for (const Group& group : m_groups)
            for (const auto& [path, entry] : group)
                for (const Head& head : entry.heads)
                    if (isEqual && !head.record.IsDeleted()) has.insert(Short(head.mark.first));
    }
    const auto marks = [&](const char* key) { return have.contains(key) ? NumbersIn(have[key], kMarkLetters).value_or(std::vector<uint64_t>()) : std::vector<uint64_t>(); };
    for (const uint64_t mark : marks("yes"))
        if (has.size() < kMostRecords) has.insert(mark);
    for (const uint64_t mark : marks("no")) has.erase(mark);
    return isEqual;
}

std::optional<State::What> State::WhatOf(const Entry& entry, std::vector<const Record*>& versions) {
    const Mine& mine = entry.mine;
    const bool isAlive = std::ranges::any_of(entry.heads, [](const Head& head) { return !head.record.IsDeleted(); });
    std::vector<const Head*> heads;
    for (const Head& head : entry.heads)
        if (head.record.IsDeleted() != isAlive) heads.push_back(&head); // the change wins over a deletion that did not know of it
    std::ranges::sort(heads, [](const Head* one, const Head* other) { return std::tuple(-one->record.time, one->mark.first, one->mark.second) < std::tuple(-other->record.time, other->mark.first, other->mark.second); });
    versions.clear();
    for (const Head* const head : heads)
        if (std::ranges::none_of(versions, [&](const Record* each) { return each->id == head->record.id; })) versions.push_back(&head->record);
    if (!mine.untold.empty()) return What::kOnlyHere;
    if (!isAlive) return mine.isHere ? std::optional(What::kDeleted) : std::nullopt;
    if (versions.size() > 1) return What::kBoth;
    if (!mine.isHere) return What::kNotHere;
    return mine.id == versions[0]->id ? What::kSame : IsKnown(entry) ? What::kBehind : What::kBoth;
}

const State::Item* State::RenamedFrom(const Record& version) const {
    const Item* const old = version.from.empty() ? nullptr : FindItem(version.from);
    std::vector<const Record*> ignored;
    return old && old->second.mine.id == version.id && WhatOf(old->second, ignored) == What::kDeleted ? old : nullptr;
}

std::vector<std::string> State::Here() const {
    std::vector<std::string> paths;
    for (const Item* const item : m_sorted)
        if (item->second.mine.isHere) paths.push_back(item->first);
    return paths;
}

std::string State::HereAt(const std::string& path) const {
    const Item* const item = FindItem(path);
    return item && item->second.mine.isHere && item->second.mine.untold.empty() ? item->second.mine.id : "";
}

uint64_t State::SizeHere(const std::string& path) const {
    const Item* const item = FindItem(path);
    return item && item->second.mine.isHere ? item->second.mine.size : 0;
}

bool State::IsMadeHere(const std::string& path) const {
    const Item* const item = FindItem(path);
    return item && item->second.mine.life.has_value();
}

std::vector<const std::string*> State::Paths() const {
    std::vector<const Item*> items;
    std::vector<const Record*> versions;
    std::unordered_set<const Item*> renamed;
    items.reserve(m_count);
    for (const Item* const item : m_sorted) {
        const std::optional<What> what = WhatOf(item->second, versions);
        if (!what) continue;
        items.push_back(item);
        if (what == What::kNotHere)
            if (const Item* const old = RenamedFrom(*versions[0])) renamed.insert(old);
    }
    std::vector<const std::string*> paths;
    paths.reserve(items.size());
    for (const Item* const item : items)
        if (!renamed.contains(item)) paths.push_back(&item->first);
    return paths;
}

/// Windows has one file for two such paths. That which is here has it, otherwise the first one.
const std::string* State::TakenBy(const Item& item) const {
    const std::string folded = FoldedPath(item.first);
    const auto [begin, end] = m_folded.equal_range(std::hash<std::string>()(folded));
    const Item* kept = nullptr;
    std::vector<const Record*> ignored;
    for (auto each = begin; each != end; ++each) {
        const Item* const other = each->second;
        if (other != &item && FoldedPath(other->first) != folded) continue;
        if (const auto what = WhatOf(other->second, ignored); !what || what == What::kDeleted) continue;
        const auto place = [](const Item* one) { return std::pair<bool, const std::string&>(!one->second.mine.isHere, one->first); };
        if (!kept || place(other) < place(kept)) kept = other;
    }
    return !kept || kept == &item ? nullptr : &kept->first;
}

State::Line State::LineOf(const std::string& path, const PathRules& rules) const {
    const Item& item = *FindItem(path);
    const Mine& mine = item.second.mine;
    std::vector<const Record*> versions;
    Line line{.path = path, .what = WhatOf(item.second, versions).value_or(What::kDeleted), .here = !mine.isHere ? "" : mine.untold.empty() ? mine.id : mine.untold};
    for (const Record* const each : versions) line.versions.push_back(*each);
    if (line.what == What::kNotHere)
        if (const Item* const old = RenamedFrom(line.versions[0])) line.what = What::kRenamed, line.from = old->first;
    line.refused = RefusedHere(path, rules);
    if (line.what == What::kDeleted) return line;
    if (const std::string* const other = TakenBy(item)) line.refused = "it differs from " + *other + " only by large and small letters";
    return line;
}

std::string State::Text() const {
    std::string text = Json{{"state", 1}, {"project", m_project}, {"pc", m_pc}, {"lives", m_lives}}.dump() + "\n";
    size_t count = 1;
    for (const Group& group : m_groups)
        for (const auto& [path, entry] : group) {
            for (const Head& head : entry.heads) text += RecordJson(head.record).dump() + "\n", ++count;
            const Mine& mine = entry.mine;
            if (mine.versions.All().empty() && mine.untold.empty()) continue;
            Json here = {{"here", path}, {"id", mine.id}, {"size", mine.size}, {"is", mine.isHere}};
            if (mine.life) here["made"] = {*mine.life, mine.before};
            if (!mine.versions.All().empty()) here["versions"] = VersionsJson(mine.versions);
            if (!mine.untold.empty()) here["untold"] = mine.untold;
            text += here.dump() + "\n", ++count;
        }
    return text + Json{{"end", count}}.dump() + "\n";
}

bool State::Read(const std::string& text) {
    m_sorted.clear(), m_folded.clear();
    m_groups = {}, m_digests = {}, m_count = 0;
    bool isWhole = false, isGood = true;
    size_t count = 0;
    const auto read = [&](const Json& line) {
        if (!line.is_object() || isWhole) return false;
        if (line.contains("end")) return isWhole = line["end"] == count;
        if (count == 1) {
            if (line.value("state", 0) != 1 || line.value("project", "") != m_project || line.value("pc", 0u) != m_pc || line.at("lives").empty()) return false;
            m_lives = line["lives"].get<std::vector<uint32_t>>();
            return true;
        }
        std::string problem;
        if (!line.contains("here")) {
            const auto record = ReadRecord(line, problem);
            return record && Merge(*record, true, problem, nullptr) != Merged::kRefused;
        }
        Mine mine{.id = line.at("id"), .size = line.at("size"), .isHere = line.at("is"), .untold = line.value("untold", "")};
        if (line.contains("made")) mine.life = line["made"].at(0).get<uint32_t>(), mine.before = line["made"].at(1).get<uint64_t>();
        if (line.contains("versions")) {
            const auto versions = ReadVersions(line["versions"]);
            if (!versions) return false;
            mine.versions = *versions;
        }
        const std::string path = line["here"];
        Entry* const entry = WrongPath(path).empty() ? FindOrMake(path) : nullptr;
        if (entry) entry->mine = std::move(mine);
        return entry != nullptr;
    };
    for (const auto part : std::views::split(text, '\n')) {
        if (part.empty()) continue;
        const Json line = Json::parse(part.begin(), part.end(), nullptr, false);
        if (!line.is_object() || !line.contains("end")) ++count;
        try {
            isGood = read(line) && isGood;
        } catch (const Json::exception&) { // a field of another kind
            isGood = false;
        }
    }
    if (isGood && isWhole) return true;
    BeginLife(); // what was counted may be missing here
    return false;
}

std::string State::Save(const std::filesystem::path& file) const { return WriteWhole(file, Text()); }

bool State::Load(const std::filesystem::path& file) { return Read(ReadFile(file)); }

} // namespace next::team
