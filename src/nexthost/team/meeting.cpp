#include "nexthost/team/meeting.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include <algorithm>
#include <charconv>
#include <ranges>

namespace next::team {
namespace {

constexpr size_t kMostInBatch = 500, kMostWaiting = 3000, kMostGives = 20'000, kInPage = 500;
constexpr int kMostOpen = 16, kMostFromOne = 64;
constexpr size_t kMostSeen = 5000, kMostHashing = 64, kMostLists = 16, kMostHeard = 1000;
constexpr const char* kNotReady = "The network is not ready yet. Try again in a moment";
constexpr double kBetweenTries = 5, kBetweenSaves = 1, kListStays = 60;
/// The two halves of a renamed file come together. The new one is hashed first, which can take long, so the old one is remembered for longer.
constexpr double kRenamedWithin = 60, kGoneStays = 3600;
/// How long one pass may hold the thread of the host, which also answers the page.
constexpr double kLongestPass = 0.02;

uint32_t Random() {
    std::string letters;
    uint32_t number = 0;
    if (AddRandomHex(4, letters)) std::from_chars(letters.data(), letters.data() + letters.size(), number, 16);
    return number;
}

const char* NameOf(State::What what) {
    switch (what) {
    case State::What::kSame: return "same";
    case State::What::kBehind: return "behind";
    case State::What::kBoth: return "both";
    case State::What::kNotHere: return "not-here";
    case State::What::kDeleted: return "deleted";
    case State::What::kRenamed: return "renamed";
    default: return "only-here";
    }
}

std::string OrderOf(const std::string& project, const std::string& pc, Json message) {
    message["say"] = "state", message["project"] = project;
    return Json{{"do", "send"}, {"to", pc}, {"line", std::move(message)}}.dump();
}

/// The number of this PC in the list, 0 when it has none.
uint32_t MyNumber(const Members& members, const std::string& me) {
    if (const Members::Person* const person = members.Me())
        for (const Members::Pc& pc : person->pcs)
            if (pc.id == me) return pc.number;
    return 0;
}

/// Everything of the person would be in it.
std::string WrongFolder(const std::filesystem::path& folder) {
    std::error_code problem;
    if (!folder.is_absolute() || !std::filesystem::is_directory(folder, problem)) return "the folder is not there";
    const std::string whole = FoldedPath(PathText(folder.lexically_normal())) + "/";
#ifdef _WIN32
    const wchar_t* const home = _wgetenv(L"USERPROFILE");
    if (!folder.has_relative_path() || (home && (FoldedPath(PathText(std::filesystem::path(home).lexically_normal())) + "/").starts_with(whole))) return "the folder is a whole disk, or has all the files of your user in it. Pick one inside";
#else
    const char* const home = std::getenv("HOME");
    if (!folder.has_relative_path() || (home && (FoldedPath(PathText(std::filesystem::path(home).lexically_normal())) + "/").starts_with(whole))) return "the folder is a whole disk, or has all the files of your user in it. Pick one inside";
#endif
    return "";
}

template<typename Each> void Append(std::vector<Each>& to, std::vector<Each> more) {
    if (to.empty()) to = std::move(more);
    else std::ranges::move(more, std::back_inserter(to));
}

} // namespace

Meeting::Meeting(Link& link, const Store& store, const Members& members)
    : m_link(link), m_store(store), m_members(members), m_projects({.personOf =
                                                                        [this](uint32_t pc) {
                                                                            const auto person = m_members.WithNumber(pc).first;
                                                                            return person ? person->id : std::string();
                                                                        },
                                                            .sign = [](const std::string&) { return std::string(State::kSignedLater); },
                                                            .isSigned = [this](uint32_t, const std::string& bytes, const std::string& sign) { return m_good.contains(bytes + sign); },
                                                            .random = Random}), m_catalogue(members) {}

// ─── The start and the end ──────────────────────────────────────────────────

void Meeting::TryOpen(const std::string& me) {
    const Members::Person* const person = m_members.Me();
    if (!person || !m_store.IsSettled() || SteadySeconds() < m_triesAgainAt) return;
    const auto pc = std::ranges::find(person->pcs, me, &Members::Pc::id);
    if (pc == person->pcs.end() || !pc->number) return;
    m_problem = m_projects.Open(m_store.Place() / "projects", pc->number);
    if (m_problem.empty()) m_problem = m_catalogue.Open(m_store.Place() / "catalogue.json");
    if (!m_problem.empty()) return void(m_triesAgainAt = SteadySeconds() + kBetweenTries);
    m_isOpen = true, m_me = me;
    for (const auto& [id, project] : m_projects.All()) {
        Queue& queue = m_queues[id];
        queue.unsign = project->state.Unsigned(), queue.isDirty = !queue.unsign.empty();
    }
    std::vector<Shared> here;
    for (const auto& [id, project] : m_projects.All()) here.push_back(project->shared);
    for (const Shared& shared : here) { // one that was shared before there was a catalogue is not in it
        if (m_catalogue.Find(shared.id)) Follow(shared.id);
        else if (std::string problem = m_catalogue.Say(shared, pc->number); !problem.empty()) m_problem = std::move(problem);
    }
    FindRemoved();
    for (const auto& [other, peer] : m_peers)
        if (peer.isOn) Meet(other);
}

void Meeting::Update(HostBase& host, const std::string& me) {
    if (m_link.Now() != Link::State::On) return;
    if (!m_isOpen) TryOpen(me);
    if (!m_isOpen) return;
    const double until = SteadySeconds() + kLongestPass;
    WorkCatalogue();
    bool hasMore = Withdraw(until);
    for (auto& [id, queue] : m_queues) {
        LookWhoMayHave(id, queue); // before anybody hears that something is here
        hasMore |= TakeGet(host, id, queue, until);
        hasMore |= TakeLook(host, id, queue);
        SaveAndTell(host, id, queue);
        hasMore |= Work(id, queue, until);
        hasMore |= Offer(id, queue, until);
        SaveAndTell(host, id, queue);
    }
    if (hasMore) host.Wake();
    std::erase_if(m_lists, [now = SteadySeconds()](const auto& each) { return now - each.second.usedAt > kListStays; });
}

void Meeting::Close() {
    for (auto& [id, queue] : m_queues) {
        EndSave(queue), queue.get.reset();
        if (queue.isDirty &&queue.unsign.empty() && queue.asked.empty()) m_projects.Save(id);
    }
    m_projects.Close(), m_catalogue.Close();
    m_heard.clear(), m_askedSaid = {}, m_saidBatch = 0;
    m_queues.clear(), m_peers.clear(), m_has.clear(), m_toWithdraw.clear(), m_removed.clear(), m_problem.clear(), m_lists.clear();
    m_isOpen = false, m_triesAgainAt = 0;
}

void Meeting::HasFallen() {
    for (auto& [pc, peer] : m_peers) peer = {};
    for (auto& [id, queue] : m_queues) {
        std::erase_if(queue.steps, [](const Step& step) { return !step.from.empty(); });
        queue.batch = 0, queue.checks.clear();
        Append(queue.unsign, std::exchange(queue.asked, {}));
        if (queue.look) queue.look->HasFallen();
        if (queue.get) queue.get->HasFallen();
        queue.offersAll = true;
    }
    m_toWithdraw.clear(); // a new program offers nothing
    m_heard.clear(), m_saidBatch = 0;
}

void Meeting::ListChanged() {
    const auto hasLeft = [&](const auto& each) { return !m_members.PersonOf(each.first); };
    std::erase_if(m_peers, hasLeft), std::erase_if(m_has, hasLeft);
    if (!m_isOpen) return;
    m_projects.LookAtRights();
    FindRemoved();
    if (m_members.IsAnyOwner())
        for (const auto& [id, said] : std::map(m_catalogue.All()))
            if (const uint32_t me = MyNumber(m_members, m_me); me && m_catalogue.IsOrphan(said)) m_catalogue.Say(said.shared, me);
    // Each of the two begins: what came from a PC that was not in the list of one yet was refused there
    for (const auto& [pc, peer] : m_peers)
        if (peer.isOn) Meet(pc);
    for (const auto& [id, project] : m_projects.All()) AskHave(id);
}

void Meeting::FindRemoved() {
    std::map<std::string, std::pair<uint32_t, std::string>> pcs; // the number and the person
    std::string owner;
    m_removed.clear();
    for (const Json& change : m_store.Changes()) {
        const std::string what = change.value("change", ""), key = change.value("key", ""), person = change.value("person", ""), by = change.value("by", "");
        const auto takeOut = [&](const auto& isOut) {
            for (const auto& [pc, known] : pcs)
                if (isOut(pc, known.second)) m_removed.insert(known.first);
            std::erase_if(pcs, [&](const auto& each) { return isOut(each.first, each.second.second); });
        };
        if (what == "make" || what == "add") pcs[key] = {change.value("number", 0u), person};
        if (what == "make") owner = person;
        if (what == "remove") takeOut([&](const std::string& pc, const std::string&) { return pc == key; });
        if (what == "takes-over") {
            takeOut([&](const std::string&, const std::string& of) { return of == owner; });
            if (const auto known = pcs.find(by); known != pcs.end()) owner = known->second.second;
        }
    }
    for (auto& [id, queue] : m_queues) queue.looksForRemoved = true;
}

// ─── The queue of a project ─────────────────────────────────────────────────

bool Meeting::Work(const std::string& id, Queue& queue, double until) {
    while (!queue.batch && !queue.save.valid()) {
        if (queue.get && queue.get->IsPutting()) {
            for (Took& took : queue.get->EndPut() | std::views::reverse) queue.steps.push_front({.from = {}, .connection = 0, .message = {}, .change = {.kind = took.isNewest ? Change::Kind::kNewest : Change::Kind::kTook, .path = std::move(took.path), .id = std::move(took.id), .size = took.size, .time = took.time}});
            if (queue.get->IsPutting()) return false;
        }
        if (std::exchange(queue.looksForRemoved, false)) {
            Append(queue.unsign, m_projects.SignAgain(id, m_removed));
            queue.isDirty |= !queue.unsign.empty();
        }
        // Many changes of here are signed at once, and a message waits until all are
        const bool takesMore = !queue.steps.empty() && queue.steps.front().from.empty() && queue.unsign.size() < kMostInBatch;
        if (!queue.unsign.empty() && !takesMore) return AskSigns(id, queue), false;
        if (queue.steps.empty()) return false;
        if (SteadySeconds() > until) return true;
        TakeStep(id, queue);
    }
    return false;
}

void Meeting::TakeStep(const std::string& id, Queue& queue) {
    Step& step = queue.steps.front();
    if (!step.from.empty() && step.message.contains("records") && MayHear(id, step.from)) {
        AskCheck(id, queue, step.message["records"]);
        if (queue.batch) return;
    }
    const Step taken = std::move(step);
    queue.steps.pop_front();
    if (!taken.from.empty()) return TakeMessage(id, queue, taken);
    if (taken.change.kind == Change::Kind::kPut) {
        if (queue.get) queue.get->Put(taken.change.path, [&](const std::string& path) { return std::ranges::none_of(queue.steps, [&](const Step& other) { return other.from.empty() && other.change.path == path; }); });
        return;
    }
    queue.isDirty = true;
    const auto hasAnother = [&](const std::string& path) { queue.toOffer.push_back(path), queue.toHave.push_back(path); };
    hasAnother(taken.change.path);
    for (State::Made& made : TakeChange(*m_projects.Find(id), queue, taken.change)) {
        if (made.record && made.record->path != taken.change.path) hasAnother(made.record->path); // the other half of a renamed one
        if (made.record) queue.unsign.push_back(std::move(*made.record));
        if (!made.problem.empty()) queue.problem = taken.change.path + ": " + made.problem;
    }
    if (taken.change.kind != Change::Kind::kTook && taken.change.kind != Change::Kind::kNewest) return;
    if (queue.look && !m_projects.Find(id)->state.HereAt(taken.change.path).empty()) queue.look->IsPut(taken.change.path);
    if (queue.get) queue.get->AtStep("took");
}

std::vector<State::Made> Meeting::TakeChange(Projects::Project& project, Queue& queue, const Change& change) {
    State& state = project.state;
    switch (change.kind) {
    case Change::Kind::kSeen: {
        if (change.isNew && change.at) {
            const auto [begin, end] = queue.gone.equal_range(change.id);
            const auto old = std::find_if(begin, end, [&](const auto& each) { return std::abs(change.at - each.second.second) <= kRenamedWithin && state.HereAt(each.second.first).empty(); });
            if (old != end) {
                const std::string from = std::move(old->second.first);
                queue.gone.erase(old);
                if (from != change.path) return state.Renamed(from, change.path, change.size, change.time);
            }
        }
        State::Made made = state.Changed(change.path, change.id, change.size, change.time);
        if (change.isNew && change.at && made.record) queue.came.emplace(change.id, change);
        return {std::move(made)};
    }
    case Change::Kind::kLost:
        if (const std::string id = state.HereAt(change.path); change.at && !id.empty()) {
            // The new path can be seen first. It is a copy when the old file was still there after the new one had rested
            const auto [begin, end] = queue.came.equal_range(id);
            const double rest = queue.look ? queue.look->Rest() : 0;
            const auto now = std::find_if(begin, end, [&](const auto& each) { return each.second.path != change.path && change.at <= each.second.at + rest && each.second.at - change.at <= kRenamedWithin && state.HereAt(each.second.path) == id; });
            if (now != end) {
                const Change to = std::move(now->second);
                queue.came.erase(now);
                return state.Renamed(change.path, to.path, to.size, to.time);
            }
            queue.gone.emplace(id, std::pair(change.path, change.at));
        }
        state.Lost(change.path);
        return {};
    case Change::Kind::kDeleted: return {state.Deleted(change.path, change.time)};
    case Change::Kind::kTook:
        for (const Record& version : state.LineOf(change.path, project.Rules([](const std::string&) { return true; })).versions)
            if (version.id == change.id) return {state.Took(version, change.time)};
        return {{.problem = "this version is not the newest one any more"}};
    case Change::Kind::kNewest: return {state.MakeNewest(change.path, change.id, change.size, change.time)};
    case Change::Kind::kPut: break; // TakeStep has it
    }
    return {};
}

bool Meeting::TakeGet(HostBase& host, const std::string& id, Queue& queue, double until) {
    const Projects::Project& project = *m_projects.Find(id);
    if (!queue.get && !project.folder.empty())
        queue.get = std::make_unique<Get>(Get::Given{.project = project, .link = m_link, .place = m_projects.LookOf(id).parent_path(), .programs = host.Team(), .isCheck = host.IsHidden(), .from = [this, id](const Record& version) {
                                                         std::vector<std::string> pcs = WhoHas(id, version);
                                                         std::erase_if(pcs, [&](const std::string& pc) { return !Hearing(id, pc); });
                                                         return pcs;
                                                     },
                                                     .to = [this, id] { return PcsOf(id); },
                                                     .isTaken = [this, id](const std::string& file) { return std::ranges::any_of(m_queues, [&](const auto& other) { return other.first != id && other.second.get && other.second.get->Fetches(file); }); },
                                                     .wake = [&host] { host.Wake(); }});
    if (!queue.get) return false;
    for (std::string& path : queue.get->Update(until, queue.look && !queue.look->About()["isBusy"].get<bool>() && queue.steps.empty(), queue.look ? queue.look->Rules() : nullptr)) queue.steps.push_back({.from = {}, .connection = 0, .message = {}, .change = {.kind = Change::Kind::kPut, .path = std::move(path)}});
    return queue.get->HasMore();
}

void Meeting::TakeFetched(const Json& line) {
    for (auto& [id, queue] : m_queues)
        if (queue.get && queue.get->TakeLine(line)) return;
}

bool Meeting::TakeLook(HostBase& host, const std::string& id, Queue& queue) {
    const Projects::Project& project = *m_projects.Find(id);
    if (!queue.look && queue.get && queue.get->IsClean())
        queue.look = std::make_unique<Look>(Look::Given{.folder = project.folder, .kinds = project.kinds, .rules = project.rules, .file = m_projects.LookOf(id), .here = project.state.Here(), .rest = host.Team().rest, .wake = [&host] { host.Wake(); }});
    if (!queue.look) return false;
    std::vector<Look::Seen> seen = queue.look->Take(kMostSeen);
    if (const double now = SteadySeconds(); !seen.empty()) {
        std::erase_if(queue.gone, [&](const auto& each) { return now - each.second.second > kGoneStays; });
        std::erase_if(queue.came, [&](const auto& each) { return now - each.second.at > kGoneStays; });
    }
    for (Look::Seen& each : seen)
        queue.steps.push_back({.from = {}, .connection = 0, .message = {}, .change = {.kind = each.id.empty() ? Change::Kind::kLost : Change::Kind::kSeen, .path = std::move(each.path), .id = std::move(each.id), .size = each.size, .time = each.time, .at = each.at, .isNew = each.isNew}});
    // Each project has its part of what goes to the program at once, so that a large one does not hold up the others
    const size_t most = std::max<size_t>(1, kMostHashing / m_queues.size()), hashing = queue.look->Hashing();
    for (const std::string& path : queue.look->ToHash(most - std::min(most, hashing))) m_link.Say({{"do", "hash"}, {"path", path}});
    return seen.size() == kMostSeen;
}

void Meeting::TakeHash(const std::string& path, const std::string& id) {
    for (auto& [project, queue] : m_queues)
        if ((queue.get && queue.get->TakeHash(path, id)) || (queue.look &&queue.look->TakeHash(path, id))) return;
}

void Meeting::TakeMessage(const std::string& id, Queue& queue, const Step& step) {
    if (const auto peer = m_peers.find(step.from); peer != m_peers.end()) peer->second.in = std::max(0, peer->second.in - 1);
    if (MayHear(id, step.from)) {
        TakeHave(id, step.from, step.message);
        State& state = m_projects.Find(id)->state;
        State::Received received = state.Receive(step.message);
        for (const Record& record : received.news) // the same file was here before its record came
            if (!record.IsDeleted() && state.HereAt(record.path) == record.id) queue.toOffer.push_back(record.path), queue.toHave.push_back(record.path);
        queue.isDirty |= !received.news.empty() || !received.made.empty();
        queue.refused += received.refused.size();
        if (!received.refused.empty()) queue.why = received.refused.front();
        Append(queue.unsign, std::move(received.made));
        TellLater(id, queue, received.news, step.from);
        for (const Json& answer : received.answers) Say(id, step.from, answer);
        if (!received.gives.empty()) queue.words.push_back({.to = step.from, .butNot = {}, .connection = step.connection, .gives = std::move(received.gives)});
    }
    SayTaken(step.from, step.connection);
}

void Meeting::AskSigns(const std::string& id, Queue& queue) {
    const auto end = queue.unsign.begin() + static_cast<std::ptrdiff_t>(std::min(kMostInBatch, queue.unsign.size()));
    queue.asked.assign(std::make_move_iterator(queue.unsign.begin()), std::make_move_iterator(end));
    queue.unsign.erase(queue.unsign.begin(), end);
    queue.batch = ++m_lastBatch;
    Json records = Json::array();
    for (const Record& record : queue.asked) records.push_back(HexOf(SignedBytes(id, record)));
    m_link.Say({{"do", "sign-records"}, {"batch", queue.batch}, {"records", std::move(records)}});
}

void Meeting::AskCheck(const std::string& id, Queue& queue, const Json& records) {
    if (!records.is_array()) return;
    Json asks = Json::array();
    for (const Json& each : records) {
        std::string problem;
        const std::optional<Record> record = ReadRecord(each, problem);
        const Members::Pc* const pc = record ? m_members.WithNumber(record->by.pc).second : nullptr;
        if (!pc) continue;
        const std::string bytes = SignedBytes(id, *record);
        asks.push_back({{"key", pc->id}, {"bytes", HexOf(bytes)}, {"sign", record->sign}});
        queue.checks.push_back(bytes + record->sign);
    }
    if (asks.empty()) return;
    queue.batch = ++m_lastBatch;
    m_link.Say({{"do", "check-records"}, {"batch", queue.batch}, {"records", std::move(asks)}});
}

void Meeting::TakeBatch(const Json& line) {
    if (m_saidBatch && line.at("batch") == m_saidBatch) return TakeProjectBatch(line);
    const auto found = std::ranges::find_if(m_queues, [batch = line.at("batch").get<uint64_t>()](const auto& each) { return each.second.batch == batch; });
    if (found == m_queues.end()) return; // the project is not shared any more
    auto& [id, queue] = *found;
    queue.batch = 0;
    if (line.at("is") == "signed-records") {
        State& state = m_projects.Find(id)->state;
        std::vector<Record> signedNow;
        size_t i = 0;
        for (Record& record : std::exchange(queue.asked, {})) {
            record.sign = line.at("signs").at(i++);
            if (state.SetSign(record)) signedNow.push_back(std::move(record));
        }
        return TellLater(id, queue, signedNow, "");
    }
    std::vector<std::string> checks = std::exchange(queue.checks, {});
    for (size_t i = 0; i < checks.size(); ++i)
        if (line.at("good").at(i).get<bool>()) m_good.insert(std::move(checks[i]));
    const Step step = std::move(queue.steps.front());
    queue.steps.pop_front();
    TakeMessage(id, queue, step);
    m_good.clear();
}

void Meeting::TellLater(const std::string& id, Queue& queue, const std::vector<Record>& records, const std::string& butNot) {
    // Who is not connected now hears it at the next meeting
    if (records.empty() || std::ranges::none_of(m_peers, [&](const auto& each) { return each.second.isOn && each.first != butNot; })) return;
    if (queue.words.empty() || !queue.words.back().to.empty() || queue.words.back().butNot != butNot) queue.words.push_back({.to = {}, .butNot = butNot, .connection = 0, .gives = {}});
    for (const Record& record : records)
        if (const auto give = m_projects.Find(id)->state.GiveOf(record)) queue.words.back().gives.push_back(*give);
}

void Meeting::EndSave(Queue& queue) {
    if (!queue.save.valid()) return;
    queue.problem = queue.save.get();
    const double now = SteadySeconds();
    queue.saveTook = now - queue.savedAt, queue.savedAt = now;
    queue.isDirty = !queue.problem.empty();
}

void Meeting::SaveAndTell(HostBase& host, const std::string& id, Queue& queue) {
    if (queue.save.valid() && !queue.isWritten) return;
    EndSave(queue);
    if (!queue.unsign.empty() || !queue.asked.empty()) return;
    if (queue.isDirty) { // nobody hears what is not on the disk
        const double now = SteadySeconds();
        if (queue.batch || (queue.savedAt && now - queue.savedAt < std::max(kBetweenSaves, 10 * queue.saveTook))) return;
        queue.savedAt = now, queue.isWritten = false;
        queue.save = std::async(std::launch::async, [save = m_projects.Saver(id), &isWritten = queue.isWritten, &host] {
            std::string problem = save();
            isWritten = true;
            host.Wake();
            return problem;
        });
        return;
    }
    if (queue.offersAll || !queue.toOffer.empty()) return;
    for (const Word& word : std::exchange(queue.words, {})) {
        for (const auto& [pc, peer] : m_peers)
            if (word.to.empty() ? pc != word.butNot : pc == word.to && peer.connection == word.connection) Give(id, pc, word.gives);
    }
    TellHave(id, queue);
}

// ─── Who has which file ─────────────────────────────────────────────────────

bool Meeting::Withdraw(double until) {
    for (; !m_toWithdraw.empty(); m_toWithdraw.pop_front()) {
        if (SteadySeconds() > until) return true;
        m_link.Say({{"do", "withdraw"}, {"file", m_toWithdraw.front().first}, {"path", m_toWithdraw.front().second}});
    }
    return false;
}

std::vector<std::string> Meeting::PcsOf(const std::string& id) const {
    std::vector<std::string> pcs;
    for (const Members::Person& person : m_members.People()) {
        if (m_projects.RightOf(id, person.id) == Right::kNone) continue;
        for (const Members::Pc& pc : person.pcs)
            if (pc.id != m_me) pcs.push_back(pc.id);
    }
    std::ranges::sort(pcs);
    return pcs;
}

void Meeting::LookWhoMayHave(const std::string& id, Queue& queue) {
    std::vector<std::string> pcs = PcsOf(id);
    if (pcs == queue.offeredTo) return;
    queue.offeredTo = std::move(pcs), queue.offersAll = true;
    if (queue.get) queue.get->RightsChanged();
}

std::string Meeting::GivenAt(const Projects::Project& project, const PathRules& rules, const std::string& path) {
    const std::string here = project.state.HereAt(path);
    if (here.empty() || project.folder.empty()) return "";
    const State::Line line = project.state.LineOf(path, rules);
    return line.refused.empty() && std::ranges::contains(line.versions, here, &Record::id) ? here : "";
}

bool Meeting::Offer(const std::string& id, Queue& queue, double until) {
    if (!m_toWithdraw.empty()) return false; // it goes first, as this project may have the same content
    const Projects::Project& project = *m_projects.Find(id);
    if (std::exchange(queue.offersAll, false)) {
        std::vector<std::string> here = project.state.Here();
        queue.toOffer.assign(std::make_move_iterator(here.begin()), std::make_move_iterator(here.end()));
    }
    if (queue.toOffer.empty()) return false;
    const auto isAsset = [](const std::string&) { return true; };
    const PathRules rules = project.Rules(isAsset);
    const std::vector<std::string> pcs = PcsOf(id);
    const Json to = pcs;
    // Another project whose folder is in this one, or the other way round. The program keeps one offer for a path, so it names the PCs of both.
    struct Nested {
        const Projects::Project& project;
        PathRules rules;
        std::string folder;
        std::vector<std::string> pcs;
    };
    std::vector<Nested> nested;
    const std::string folder = PathText(project.folder / "");
    for (const auto& [other, each] : m_projects.All()) {
        std::string others = each->folder.empty() ? "" : PathText(each->folder / "");
        if (other != id && !others.empty() && (others.starts_with(folder) || folder.starts_with(others))) nested.push_back({*each, each->Rules(isAsset), std::move(others), PcsOf(other)});
    }
    for (; !queue.toOffer.empty(); queue.toOffer.pop_front()) {
        if (SteadySeconds() > until) return true;
        const std::string here = GivenAt(project, rules, queue.toOffer.front());
        if (here.empty()) continue;
        const std::string path = PathText(project.folder / PathFrom(queue.toOffer.front()));
        std::set<std::string> more;
        for (const Nested& other : nested)
            if (path.starts_with(other.folder) && GivenAt(other.project, other.rules, path.substr(other.folder.size())) == here) more.insert(other.pcs.begin(), other.pcs.end());
        if (!more.empty()) more.insert(pcs.begin(), pcs.end());
        m_link.Say({{"do", "offer"}, {"file", here}, {"path", path}, {"to", more.empty() ? to : Json(more)}});
    }
    return false;
}

void Meeting::TellHave(const std::string& id, Queue& queue) {
    const State& state = m_projects.Find(id)->state;
    const std::vector<std::string> paths = std::exchange(queue.toHave, {});
    for (size_t i = 0; i < paths.size(); i += kMostInBatch) {
        const Json message = state.Have(std::vector(paths.begin() + static_cast<std::ptrdiff_t>(i), paths.begin() + static_cast<std::ptrdiff_t>(std::min(paths.size(), i + kMostInBatch))));
        for (const auto& [pc, peer] : m_peers)
            if (peer.knowsHave.contains(id)) Say(id, pc, message);
    }
    for (auto& [pc, peer] : m_peers) {
        if (!peer.hasBegun || peer.meetsAgain || peer.knowsHave.contains(id) || !Hearing(id, pc)) continue;
        peer.knowsHave.insert(id);
        for (const Json& message : state.Have(!peer.asksHave.erase(id))) Say(id, pc, message);
    }
}

void Meeting::TakeHave(const std::string& id, const std::string& pc, const Json& message) {
    const auto peer = m_peers.find(pc);
    if (peer != m_peers.end() && message.contains("asks-have")) peer->second.asksHave.insert(id), peer->second.knowsHave.erase(id);
    if (message.contains("have") && !m_projects.Find(id)->state.ReadHave(message, m_has[pc][id])) Say(id, pc, {{"asks-have", true}});
}

/// Another PC tells what it has once. It was lost when it came before this PC shared the project, or could hear that PC on it.
void Meeting::AskHave(const std::string& id) {
    for (const auto& [pc, peer] : m_peers)
        if (!m_has[pc].contains(id)) Say(id, pc, {{"asks-have", true}});
}

std::vector<std::string> Meeting::WhoHas(const std::string& id, const Record& version) const {
    const uint64_t mark = m_projects.Find(id)->state.MarkOf(version);
    std::vector<std::string> pcs;
    for (const auto& [pc, projects] : m_has)
        if (const auto has = projects.find(id); has != projects.end() && has->second.contains(mark) && MayHear(id, pc)) pcs.push_back(pc);
    std::ranges::stable_partition(pcs, [&](const std::string& pc) { return m_peers.contains(pc) && m_peers.at(pc).isOn; });
    return pcs;
}

// ─── The other PCs ──────────────────────────────────────────────────────────

bool Meeting::MayHear(const std::string& id, const std::string& pc) const {
    const Members::Person* const person = m_members.PersonOf(pc);
    return person && m_projects.RightOf(id, person->id) != Right::kNone;
}

void Meeting::Meet(const std::string& pc) {
    Peer& peer = m_peers.at(pc);
    peer.hasBegun = true, peer.knowsHave.clear();
    for (const auto& [id, said] : m_catalogue.All()) SayProjectTo(said, pc);
    m_link.Say({{"do", "send"}, {"to", pc}, {"line", {{"say", "asks-projects"}}}});
    for (const auto& [id, project] : m_projects.All()) Say(id, pc, project->state.Digests());
}

void Meeting::SetOn(const std::string& pc) {
    m_peers[pc] = {.connection = ++m_lastConnection, .isOn = true, .meetsAgain = false, .hasBegun = false, .out = {}, .gives = {}, .open = 0, .in = 0};
    if (m_isOpen && m_me < pc) Meet(pc); // one of the two begins
}

void Meeting::SetOff(const std::string& pc) { m_peers.erase(pc); }

Meeting::Peer* Meeting::Hearing(const std::string& id, const std::string& pc) {
    const auto found = m_peers.find(pc);
    return found != m_peers.end() && found->second.isOn && MayHear(id, pc) ? &found->second : nullptr;
}

void Meeting::Say(const std::string& id, const std::string& pc, const Json& message) {
    Peer* const peer = Hearing(id, pc);
    if (!peer || peer->meetsAgain) return;
    peer->out.push_back(OrderOf(id, pc, message));
    if (peer->out.size() > kMostWaiting) DropAll(*peer);
    Pump(pc, *peer);
}

void Meeting::Give(const std::string& id, const std::string& pc, const std::vector<State::Give>& gives) {
    Peer* const peer = Hearing(id, pc);
    if (!peer || peer->meetsAgain) return;
    std::deque<State::Give>& waiting = peer->gives[id];
    std::ranges::copy(gives, std::back_inserter(waiting));
    if (waiting.size() > std::max(kMostGives, 2 * m_projects.Find(id)->state.Count())) DropAll(*peer);
    Pump(pc, *peer);
}

std::string Meeting::NextOrder(const std::string& pc, Peer& peer) {
    if (!peer.out.empty()) {
        std::string order = std::move(peer.out.front());
        peer.out.pop_front();
        return order;
    }
    while (!peer.gives.empty()) {
        const auto first = peer.gives.begin();
        const Json message = MayHear(first->first, pc) ? m_projects.Find(first->first)->state.NextMessage(first->second) : Json();
        if (!message.is_null()) return OrderOf(first->first, pc, message);
        peer.gives.erase(first);
    }
    return "";
}

void Meeting::Pump(const std::string& pc, Peer& peer) {
    while (peer.open < kMostOpen) {
        std::string order = NextOrder(pc, peer);
        if (order.empty()) break;
        m_link.SayText(std::move(order));
        ++peer.open;
    }
    if (peer.open || !peer.meetsAgain) return;
    peer.meetsAgain = false;
    Meet(pc);
}

void Meeting::SayTaken(const std::string& pc, int connection) {
    const auto peer = m_peers.find(pc);
    if (peer != m_peers.end() && peer->second.isOn && peer->second.connection == connection) m_link.Say({{"do", "send"}, {"to", pc}, {"line", {{"say", "taken"}}}});
}

void Meeting::TakeWord(const std::string& pc, const Json& word) {
    const auto found = m_peers.find(pc);
    if (found == m_peers.end() || !found->second.isOn) return;
    if (word.at("say") == "project" || word.at("say") == "asks-projects") return TakeProjectWord(pc, word);
    Peer& peer = found->second;
    if (word.at("say") == "taken") {
        peer.open = std::max(0, peer.open - 1);
        return Pump(pc, peer);
    }
    peer.hasBegun = true;
    const Json project = word.value("project", Json());
    const auto queue = project.is_string() ? m_queues.find(project.get<std::string>()) : m_queues.end();
    if (queue == m_queues.end()) return SayTaken(pc, peer.connection); // it is not shared here
    if (peer.in >= kMostFromOne) return; // who waits for "taken" never has so many
    ++peer.in;
    queue->second.steps.push_back({.from = pc, .connection = peer.connection, .message = word, .change = {}});
}

// ─── The catalogue ──────────────────────────────────────────────────────────

void Meeting::WorkCatalogue() {
    if (m_saidBatch) return;
    for (const auto& [id, said] : m_catalogue.All()) {
        if (!said.sign.empty()) continue;
        m_askedSaid = said, m_saidBatch = ++m_lastBatch;
        return m_link.Say({{"do", "sign-records"}, {"batch", m_saidBatch}, {"records", {HexOf(SaidBytes(said))}}});
    }
    for (; !m_heard.empty(); m_heard.pop_front()) {
        const Said& said = m_heard.front().second;
        if (!m_catalogue.IsNewer(said)) continue;
        m_saidBatch = ++m_lastBatch;
        return m_link.Say({{"do", "check-records"}, {"batch", m_saidBatch}, {"records", {{{"key", m_members.WithNumber(said.by).second->id}, {"bytes", HexOf(SaidBytes(said))}, {"sign", said.sign}}}}});
    }
}

void Meeting::TakeProjectBatch(const Json& line) {
    m_saidBatch = 0;
    std::string id, from;
    if (line.at("is") == "signed-records") {
        if (!m_catalogue.SetSign(m_askedSaid, line.at("signs").at(0))) return;
        id = m_askedSaid.shared.id;
    } else {
        Said said = std::move(m_heard.front().second);
        from = std::move(m_heard.front().first), id = said.shared.id;
        m_heard.pop_front();
        if (!line.at("good").at(0).get<bool>() || !m_catalogue.IsNewer(said)) return;
        if (const std::string problem = m_catalogue.Take(std::move(said)); !problem.empty()) return void(m_problem = problem);
        Follow(id);
    }
    SayProject(*m_catalogue.Find(id), from);
}

void Meeting::SayProject(const Said& said, const std::string& butNot) {
    for (const auto& [pc, peer] : m_peers)
        if (pc != butNot) SayProjectTo(said, pc);
}

void Meeting::SayProjectTo(const Said& said, const std::string& pc) {
    const auto peer = m_peers.find(pc);
    const Members::Person* const person = m_members.PersonOf(pc);
    if (said.sign.empty() || peer == m_peers.end() || !peer->second.isOn || !person || !Catalogue::MayHear(said, person->id)) return;
    m_link.Say({{"do", "send"}, {"to", pc}, {"line", {{"say", "project"}, {"project", SaidJson(said)}}}});
}

void Meeting::TakeProjectWord(const std::string& pc, const Json& word) {
    if (!m_isOpen) return; // it asks for them when it is
    if (word.at("say") == "asks-projects") {
        for (const auto& [id, said] : m_catalogue.All()) SayProjectTo(said, pc);
        return;
    }
    std::optional<Said> said = ReadSaid(word.value("project", Json()));
    if (said && m_heard.size() < kMostHeard && m_catalogue.IsNewer(*said)) m_heard.emplace_back(pc, std::move(*said));
}

// ─── What the page asks ─────────────────────────────────────────────────────

std::string Meeting::Share(Shared shared, const std::filesystem::path& folder) {
    if (!m_isOpen) return m_problem.empty() ? kNotReady : m_problem;
    const Members::Person* const me = m_members.Me();
    const Said* const known = m_catalogue.Find(shared.id);
    if (!me) return kNotReady;
    if (folder.empty() && !known) return "pick its folder";
    if (const std::string why = folder.empty() ? "" : WrongFolder(folder); !why.empty()) return why;
    if (!known || known->maker == me->id) shared.people[me->id] = Right::kChanges;
    if (known && !m_catalogue.MayChange(shared.id)) {
        // The same again is the folder here alone
        const auto isSame = [&](const Members::Person& person) { return known->shared.Of(person.id) == shared.Of(person.id); };
        if (known->shared.parts != shared.parts || !std::ranges::all_of(m_members.People(), isSame)) return "only who shared it first, or an owner of the network, changes what is shared and who gets it";
        return folder.empty() ? "" : SetHere(known->shared, folder);
    }
    if (!folder.empty())
        if (std::string problem = SetHere(shared, folder); !problem.empty()) return problem;
    if (known && SharedJson(known->shared) == SharedJson(shared)) return "";
    const std::string id = shared.id;
    std::string problem = m_catalogue.Say(std::move(shared), MyNumber(m_members, m_me));
    if (problem.empty()) Follow(id);
    return problem;
}

std::string Meeting::TakeProject(const std::string& id, const std::filesystem::path& folder, bool withFiles, const Json& seen) {
    if (!m_isOpen) return m_problem.empty() ? kNotReady : m_problem;
    const Members::Person* const me = m_members.Me();
    const Said* const said = m_catalogue.Find(id);
    if (!me || !said || said->shared.Of(me->id) == Right::kNone) return "nobody shares this project with you";
    if (seen.is_array() && seen != Json(said->shared.parts)) return "other parts of it are shared since you looked";
    if (std::string why = WrongFolder(folder); !why.empty()) return why;
    std::error_code problem;
    if (said->shared.parts.empty() && !std::filesystem::exists(folder / ".git", problem)) return "this project comes by git, so its folder has to be a clone of it";
    if (!withFiles && !std::filesystem::is_empty(folder, problem)) return "the folder is not empty, and what is in it could go to the team";
    if (problem) return "the folder cannot be read";
    return SetHere(said->shared, folder);
}

std::string Meeting::SetHere(const Shared& shared, const std::filesystem::path& folder) {
    const bool isNew = !Has(shared.id);
    if (!isNew) EndSave(m_queues.at(shared.id)); // with another folder the state changes
    const std::vector<std::string> parts = isNew ? shared.parts : m_projects.Find(shared.id)->shared.parts;
    if (std::string problem = m_projects.Share(shared); !problem.empty()) return problem;
    const std::filesystem::path before = m_projects.Find(shared.id)->folder;
    if (std::string problem = m_projects.SetFolder(shared.id, folder); !problem.empty()) {
        if (isNew) m_projects.Remove(shared.id);
        return problem;
    }
    Queue& queue = m_queues[shared.id];
    queue.looksForRemoved = true; // this PC may have the right to change it only now
    if (m_projects.Find(shared.id)->folder != before) { // all these are of the other folder
        std::erase_if(queue.steps, [](const Step& step) { return step.from.empty(); });
        queue.gone.clear(), queue.came.clear(), queue.look.reset(), queue.get.reset(), queue.offersAll = true;
        for (auto& [pc, peer] : m_peers) peer.knowsHave.erase(shared.id);
    } else if (parts != shared.parts) {
        PartsChanged(shared.id, queue);
    }
    for (const auto& [pc, peer] : m_peers) Say(shared.id, pc, m_projects.Find(shared.id)->state.Digests());
    AskHave(shared.id);
    return "";
}

void Meeting::Follow(const std::string& id) {
    const Said* const said = m_catalogue.Find(id);
    const Projects::Project* const project = m_projects.Find(id);
    const Members::Person* const me = m_members.Me();
    if (!said || !project || !me) return;
    Shared shared = said->shared;
    // Another one could share all of the folder here, with what is private in it, so other parts wait for a press (team.have)
    if (const Members::Person* const by = m_members.WithNumber(said->by).first; !by || by->id != me->id) shared.parts = project->shared.parts;
    if (SharedJson(shared) == SharedJson(project->shared)) return;
    const std::string name = project->shared.name;
    // Without the right nothing of it is told here any more, and the files stay
    const std::string problem = shared.Of(me->id) == Right::kNone ? Unshare(id) : SetHere(shared, project->folder);
    if (!problem.empty()) m_problem = name + ": " + problem;
}

void Meeting::PartsChanged(const std::string& id, Queue& queue) {
    const Projects::Project& project = *m_projects.Find(id);
    const AssetRules rules = project.rules ? *project.rules : AssetRules(ReadFile(project.folder / ".gitignore"));
    for (const std::string& path : project.state.Here()) {
        if (rules.IsAsset(path)) continue;
        m_toWithdraw.emplace_back(project.state.HereAt(path), PathText(project.folder / PathFrom(path)));
        queue.steps.push_back({.from = {}, .connection = 0, .message = {}, .change = {.kind = Change::Kind::kLost, .path = path}});
    }
    for (auto& [other, others] : m_queues) others.offersAll = true;
    queue.look.reset();
}

std::string Meeting::Unshare(const std::string& id) {
    const auto queue = m_queues.find(id);
    if (queue == m_queues.end()) return "";
    EndSave(queue->second);
    queue->second.look.reset(), queue->second.get.reset(); // when the project stays after all, it begins again
    std::error_code ignored;
    std::filesystem::remove(m_projects.LookOf(id), ignored);
    const Projects::Project& project = *m_projects.Find(id);
    std::vector<std::pair<std::string, std::string>> offered;
    for (const std::string& path : project.state.Here()) offered.emplace_back(project.state.HereAt(path), PathText(project.folder / PathFrom(path)));
    if (std::string problem = m_projects.Remove(id); !problem.empty()) return problem;
    for (auto& each : offered)
        if (!each.first.empty()) m_toWithdraw.push_back(std::move(each));
    for (auto& [other, others] : m_queues) others.offersAll = true;
    for (auto& [pc, peer] : m_peers) peer.gives.erase(id), peer.knowsHave.erase(id), peer.asksHave.erase(id);
    for (auto& [pc, projects] : m_has) projects.erase(id);
    for (const Step& step : queue->second.steps) {
        if (step.from.empty()) continue;
        if (const auto peer = m_peers.find(step.from); peer != m_peers.end()) --peer->second.in;
        SayTaken(step.from, step.connection);
    }
    m_queues.erase(queue);
    std::erase_if(m_lists, [&](const auto& each) { return each.second.project == id; });
    return "";
}

void Meeting::Changed(const std::string& id, std::vector<Change> changes) {
    Queue& queue = m_queues.at(id);
    for (Change& change : changes) queue.steps.push_back({.from = {}, .connection = 0, .message = {}, .change = std::move(change)});
}

std::string Meeting::Want(const std::string& id, const std::vector<std::string>& paths) {
    Queue& queue = m_queues.at(id);
    if (!queue.get) return m_projects.Find(id)->folder.empty() ? "You have no copy of this project" : "The project is not ready yet. Try again in a moment";
    queue.get->Want(paths);
    return "";
}

std::string Meeting::Do(const std::string& id, std::vector<Deed> deeds, Json& changed) {
    Queue& queue = m_queues.at(id);
    if (!queue.get) return m_projects.Find(id)->folder.empty() ? "You have no copy of this project" : "The project is not ready yet. Try again in a moment";
    changed = Json::array();
    for (Deed& deed : deeds) {
        const std::string path = deed.path;
        if (deed.kind == Deed::Kind::kTakeBoth && m_projects.Find(id)->state.Has(path)) {
            const State::Line line = m_projects.Find(id)->state.LineOf(path, m_projects.Find(id)->Rules([](const std::string&) { return true; }));
            const auto version = std::ranges::find(line.versions, deed.take, &Record::id);
            const Members::Person* const by = version == line.versions.end() ? nullptr : m_members.WithNumber(version->by.pc).first;
            deed.beside = PathBeside(path, by ? by->name : "another", deed.take);
        }
        if (const std::string why = queue.get->Do(std::move(deed)); !why.empty()) changed.push_back({{"path", path}, {"why", why}});
    }
    return "";
}

std::string Meeting::StopGet(const std::string& id, const std::vector<std::string>& paths) {
    if (Queue& queue = m_queues.at(id); queue.get) queue.get->Stop(paths);
    return "";
}

Json Meeting::List() const {
    Json projects = Json::array(), offered = Json::array();
    const Members::Person* const me = m_members.Me();
    const auto about = [&](const Shared& shared) {
        Json json = SharedJson(shared);
        const Said* const said = m_catalogue.Find(shared.id);
        const Members::Person* const maker = said ? m_members.Find(said->maker) : nullptr;
        json["parts"] = shared.parts, json["by"] = maker ? maker->name : "", json["mayChange"] = m_catalogue.MayChange(shared.id);
        return json;
    };
    for (const auto& [id, said] : m_catalogue.All())
        if (me && !Has(id) && said.shared.Of(me->id) != Right::kNone) offered.push_back(about(said.shared));
    for (const auto& [id, project] : m_projects.All()) {
        const Queue& queue = m_queues.at(id);
        const bool isBusy = queue.batch || queue.isDirty || !queue.steps.empty() || !queue.unsign.empty() || !queue.words.empty() || queue.offersAll || !queue.toOffer.empty() || !queue.toHave.empty();
        projects.push_back(about(project->shared));
        const Said* const said = m_catalogue.Find(id);
        const bool hasOthers = said && said->shared.parts != project->shared.parts;
        projects.back()["newParts"] = hasOthers ? Json(said->shared.parts) : Json();
        const Members::Person* const changer = hasOthers ? m_members.WithNumber(said->by).first : nullptr;
        projects.back()["changedBy"] = changer ? changer->name : "";
        projects.back().update({{"folder", PathText(project->folder)}, {"assets", project->state.Count()}, {"isBusy", isBusy}, {"refused", queue.refused}, {"why", queue.why}, {"problem", queue.problem}, {"look", queue.look ? queue.look->About() : Json()}, {"get", queue.get ? queue.get->About() : Json()}});
    }
    return {{"projects", std::move(projects)}, {"offered", std::move(offered)}, {"problem", m_problem}};
}

Json Meeting::Assets(const std::string& id, long long list, size_t from, const std::string& in) {
    const Projects::Project& project = *m_projects.Find(id);
    if (!list) {
        if (m_lists.size() >= kMostLists) m_lists.erase(std::ranges::min_element(m_lists, {}, [](const auto& each) { return each.second.usedAt; }));
        std::vector<const std::string*> paths = project.state.Paths();
        const std::string place = FoldedPath(in); // who asks has the letters of the disk
        if (!in.empty()) std::erase_if(paths, [&](const std::string* path) { return in.ends_with('/') ? !FoldedPath(*path).starts_with(place) : FoldedPath(*path) != place; });
        m_lists[list = ++m_lastList] = {.project = id, .paths = std::move(paths), .usedAt = 0};
    }
    const auto found = m_lists.find(list);
    if (found == m_lists.end() || found->second.project != id) return nullptr;
    const std::vector<const std::string*>& paths = found->second.paths;
    found->second.usedAt = SteadySeconds();
    Json assets = Json::array();
    const Queue& queue = m_queues.at(id);
    const PathRules rules = project.Rules([asset = queue.look ? queue.look->Rules() : nullptr](const std::string& path) { return !asset || asset->IsAsset(path); });
    const size_t count = paths.size(), end = std::min(count, from + kInPage);
    for (size_t i = from; i < end; ++i) {
        const State::Line line = project.state.LineOf(*paths[i], rules);
        Json versions = Json::array();
        for (const Record& record : line.versions) {
            const auto [person, pc] = m_members.WithNumber(record.by.pc);
            versions.push_back({{"id", record.id}, {"size", record.size}, {"time", record.time}, {"by", person ? person->name : ""}, {"pc", pc ? pc->name : ""}});
        }
        assets.push_back({{"path", line.path}, {"what", NameOf(line.what)}, {"versions", std::move(versions)}, {"here", line.here}, {"from", line.from}, {"refused", line.refused}});
        if (const Json get = queue.get ? queue.get->AboutOf(line.path) : Json(); !get.is_null()) assets.back()["get"] = get;
        if (line.versions.empty() || line.versions[0].IsDeleted()) continue;
        // Of the first version. When none of these PCs is connected, the one that was seen last, or who made it when none ever said that it has it
        std::vector<std::string> has = WhoHas(id, line.versions[0]);
        const auto isOn = [&](const std::string& pc) { return m_peers.contains(pc) && m_peers.at(pc).isOn; };
        const auto off = std::ranges::find_if_not(has, isOn);
        assets.back()["pcs"] = off - has.begin();
        if (off != has.begin()) continue;
        const auto seen = [&](const std::string& pc) { return m_store.kept.seen.contains(pc) ? m_store.kept.seen.at(pc) : int64_t{0}; };
        if (const Members::Pc* const by = m_members.WithNumber(line.versions[0].by.pc).second; has.empty() && by && by->id != m_me && !isOn(by->id)) has.push_back(by->id);
        if (has.empty()) continue;
        const std::string& last = *std::ranges::max_element(has, {}, seen);
        for (const Members::Pc& pc : m_members.PersonOf(last)->pcs)
            if (pc.id == last) assets.back()["only"] = {{"pc", pc.name}, {"since", seen(last)}};
    }
    return {{"list", list}, {"count", count}, {"assets", std::move(assets)}};
}

} // namespace next::team
