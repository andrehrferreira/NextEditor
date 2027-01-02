#include "nexthost/lend/lender.h"
#include "nexthost/lend/checks.h"
#include "nexthost/services/file_kinds.h"
#include "nexthost/services/lent_work.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include "platform/last_input.h"
#include "platform/move_files.h"
#include <algorithm>
#include <format>
#include <ranges>

namespace next::lend {
namespace {

namespace fs = std::filesystem;

constexpr double kAway = 10 * 60, kFetchAgain = 10, kSweepAgain = 2, kBetweenAsks = 1;
constexpr int64_t kKept = 24 * 60 * 60;
/// Requests of one person that ended and whose result nobody took.
constexpr size_t kMostEnded = 20;
/// Requests that are at one service at once. The others wait.
constexpr size_t kMostAtService = 2;
/// The most that a request can say that it takes.
constexpr uint64_t kMostAsked = 1'000'000'000;
constexpr const char* kNoPicture = "One of the pictures is not in PNG, JPEG or WebP, or not what was said of it";
constexpr const char* kNoWork = "The file with the work is not what was said of it";
/// The type of the last file of a request to a service: what is asked for.
constexpr const char* kWork = "work";

bool IsPicture(const Json& picture) {
    if (!HasOnly(picture, {"file", "size", "type"}) || !IsHex(picture["file"], kFileIdSize) || !picture["size"].is_number_unsigned()) return false;
    const uint64_t size = picture["size"];
    return size > 0 && size <= kLargestPicture && picture["type"].is_string() && IsPictureType(picture["type"].get_ref<const std::string&>());
}

/// How many pictures the request has, 0 for words. Nothing when it is not as it should be.
std::optional<size_t> PicturesIn(const Json& word) {
    if (word.value("kind", Json()) != kScript) return {};
    if (HasOnly(word, {"say", "id", "kind", "words"})) {
        const Json& words = word["words"];
        return words.is_string() && !words.get_ref<const std::string&>().empty() && words.get_ref<const std::string&>().size() <= kLongestWords ? std::optional<size_t>(0) : std::nullopt;
    }
    if (!HasOnly(word, {"say", "id", "kind", "pictures"})) return {};
    const Json& pictures = word["pictures"];
    return pictures.is_array() && !pictures.empty() && pictures.size() <= kMostPictures && std::ranges::all_of(pictures, IsPicture) ? std::optional(pictures.size()) : std::nullopt;
}

/// The files of a request to a service, as the lender keeps them: its pictures, and the work behind them. Nothing when it is not as it
/// should be.
std::optional<Json> FilesIn(const Json& word) {
    if (!HasOnly(word, {"say", "id", "kind", "most", "work", "pictures"})) return {};
    const Json &most = word["most"], &work = word["work"], &pictures = word["pictures"];
    if (!most.is_number_unsigned() || most < 1 || most > kMostAsked) return {};
    if (!HasOnly(work, {"file", "size"}) || !IsHex(work["file"], kFileIdSize) || !work["size"].is_number_unsigned() || work["size"] < 1 || work["size"] > services::kMostWorkFile) return {};
    if (!pictures.is_array() || pictures.size() > kMostPictures || !std::ranges::all_of(pictures, IsPicture)) return {};
    Json files = pictures;
    files.push_back({{"file", work["file"]}, {"size", work["size"]}, {"type", kWork}});
    return files;
}

bool IsWork(const Json& file) { return file.at("type") == kWork; }

fs::path PictureFile(const fs::path& folder, const Json& pictures, size_t number) {
    return folder / (IsWork(pictures[number]) ? "work.json" : PictureName(number, pictures[number].at("type").get_ref<const std::string&>()));
}

/// The service in the name of a kind, such as "openai" of "openai:image".
std::string_view ServiceOf(std::string_view kind) { return kind.substr(0, kind.find(':')); }

/// Without one there is nothing to lend it to.
bool HasOtherPc(const team::Members& members, const team::Members::Person& person) { return &person != members.Me() || person.pcs.size() > 1; }

std::string Stage(const Uses::Open& open) { return open.more.at("state"); }
std::string PcOf(const Uses::Open& open) { return open.more.at("from"); }
long long NumberOf(const Uses::Open& open) { return open.more.at("number"); }
bool HasEnded(const Uses::Open& open) { return open.spent.has_value(); }

double RestOf(const TeamPrograms& programs) {
    if (programs.input.empty()) return SecondsOfRest();
    const Json said = Json::parse(ReadFile(programs.input), nullptr, false);
    return said.is_number() ? said.get<double>() : 0;
}

} // namespace

// ─── The round ──────────────────────────────────────────────────────────────

void Lender::Update(HostBase& host) {
    TakeDesk();
    if (!m_maker || !m_store.IsSettled()) return;
    const TeamPrograms programs = host.Team();
    m_diesAt = programs.diesAt, m_isAway = RestOf(programs) >= kAway;
    if (m_place != m_store.Place()) Read(host, m_store.Place());
    m_isAtRest = false;
    // Until the list is here nobody is known, and nothing new begins.
    if (m_link.Now() == team::Link::State::On && m_members.Me()) {
        if (std::exchange(m_isFresh, false)) m_fetches.clear(), m_stopping.clear(), m_hashes.clear(), m_offered.clear();
        TakeOut();
        std::vector<std::string> ids;
        for (const Uses::Open& open : m_uses.All()) ids.push_back(open.id);
        for (const std::string& id : ids) Step(id);
        Tell();
    }
    KeepWanted();
    Sweep();
    if (!m_problem.empty()) host.Log(LogLevel::Warning, "team", std::exchange(m_problem, {}));
}

void Lender::TakeDesk() {
    m_keys = TheDesk().keys;
    m_maker = m_keys ? TheDesk().maker : nullptr;
}

LentRuns& Lender::MakerOf(const Uses::Open& open) const {
    if (IsOfService(open.kind)) return *m_keys;
    return *m_maker;
}

void Lender::Read(HostBase& host, const fs::path& place) {
    Forget();
    m_place = place;
    if (const std::string wrong = m_uses.Read(m_place, Now()); !wrong.empty()) host.Log(LogLevel::Warning, "team", wrong);
    for (const Uses::Open& open : m_uses.All()) m_last = std::max(m_last, NumberOf(open));
}

void Lender::Forget() {
    m_uses = {}, m_place.clear(), m_isFresh = m_toSweep = true;
    m_fetches.clear(), m_stopping.clear(), m_again.clear(), m_hashes.clear(), m_offered.clear(), m_told.clear(), m_lends.clear(), m_asksAgain.clear();
}

void Lender::HasNoNetwork() {
    if (!m_place.empty()) Forget();
    TakeDesk();
    if (!m_maker) return;
    m_maker->KeepLent({}), m_keys->KeepLent({});
    m_isAtRest = true;
}

void Lender::Rest() {
    if (m_place.empty()) return;
    for (const Uses::Open& open : m_uses.All())
        // One that waits can be on the card too: the host fell before it was written.
        if (!HasEnded(open) && MakerOf(open).LookAtLent(NumberOf(open)).state == LentRun::State::Runs) End(open.id, "stopped", "That PC left the network of the team or turned it off");
    KeepWanted();
    Forget();
    m_isAtRest = true;
}

void Lender::RestAt(HostBase& host, const fs::path& place) {
    TakeDesk();
    if (!m_maker) return;
    if (place.empty()) return HasNoNetwork();
    Read(host, place);
    Rest();
}

void Lender::HasFallen() { m_isFresh = true, m_told.clear(), m_lends.clear(); }

void Lender::SetOn(const std::string& pc) {
    m_lends.erase(pc), m_asksAgain.erase({pc, Lent::Script}), m_asksAgain.erase({pc, Lent::Services});
    for (const Uses::Open& open : m_uses.All())
        if (PcOf(open) == pc) m_told.erase(open.id), m_again.erase(open.id);
}

void Lender::TakeOut() {
    std::vector<std::string> gone;
    for (const Uses::Open& open : m_uses.All())
        if (const team::Members::Person* person = m_members.PersonOf(PcOf(open)); !person || person->id != open.person) gone.push_back(open.id);
    for (const std::string& id : gone) Close(id, "taken-out");
    for (const std::string& person : m_uses.People())
        if (!m_members.Find(person))
            if (std::string wrong = m_uses.Forget(person); !wrong.empty()) m_problem = std::move(wrong);
}

void Lender::KeepWanted() const {
    if (!m_maker || m_place.empty()) return;
    std::set<long long> wanted, ofServices;
    for (const Uses::Open& open : m_uses.All())
        if (const std::string stage = Stage(open); stage == "waits" || stage == "runs" || stage == "done") (IsOfService(open.kind) ? ofServices : wanted).insert(NumberOf(open));
    m_maker->KeepLent(std::move(wanted)), m_keys->KeepLent(std::move(ofServices));
}

void Lender::Sweep() {
    if (!m_toSweep || SteadySeconds() < m_sweepsAt) return;
    m_toSweep = false, m_sweepsAt = SteadySeconds() + kSweepAgain;
    std::error_code problem;
    std::vector<fs::path> old;
    for (const auto& each : fs::directory_iterator(m_place / "lent", problem)) {
        const std::string name = PathText(each.path().filename());
        if (!std::ranges::any_of(m_uses.All(), [&](const Uses::Open& open) { return std::to_string(NumberOf(open)) == name && open.more.contains("pictures"); })) old.push_back(each.path());
    }
    for (const fs::path& folder : old) {
        // The connection program writes there until it says that it stopped.
        const bool isInUse = std::ranges::any_of(m_stopping, [&](const std::string& part) { return PathFrom(part).parent_path() == folder; });
        if (isInUse || !DeleteOnDisk(folder)) m_toSweep = true;
    }
}

void Lender::Dies(const char* step) const {
#ifdef _WIN32
    if (m_diesAt == step) TerminateProcess(GetCurrentProcess(), 9);
#else
    if (m_diesAt == step) std::_Exit(9);
#endif
}

// ─── One request ────────────────────────────────────────────────────────────

void Lender::Step(const std::string& id) {
    const Uses::Open& open = *m_uses.Find(id);
    const std::string stage = Stage(open);
    if (open.more.contains("close")) return Close(id, open.more["close"]); // its line could not be written
    if (HasEnded(open)) {
        if (Now() - open.more.at("ended").get<int64_t>() > kKept) return Close(id, open.more["end"]);
        if (stage == "done") OfferFiles(open);
        return;
    }
    if (stage == "runs") return LookAtRun(open);
    // It came on the card, and the host fell before it was written.
    if (MakerOf(open).LookAtLent(NumberOf(open)).state != LentRun::State::None) {
        Json more = open.more;
        more["state"] = "runs", more.erase("words"), more.erase("pictures");
        m_toSweep = true;
        return Keep(id, std::move(more));
    }
    if (!IsOfService(open.kind) && !m_maker->AbleNow()) return End(id, "refused", "Nothing is lent there any more");
    if (const std::string why = m_uses.WhyNotOnCard(id, Now()); !why.empty()) return End(id, "refused", why);
    if (stage == "brings") return Bring(open);
    Start(open);
}

void Lender::Bring(const Uses::Open& open) {
    const Json& pictures = open.more.at("pictures");
    const fs::path folder = PicturesOf(NumberOf(open));
    bool isAll = true;
    std::error_code problem;
    for (size_t i = 0; i < pictures.size(); ++i) {
        if (fs::exists(PictureFile(folder, pictures, i), problem)) continue;
        isAll = false;
        const std::string part = PathText(folder / std::format("{}.part", i));
        const auto again = m_again.find(open.id);
        if (m_fetches.contains(part) || !IsOn(PcOf(open)) || (again != m_again.end() && SteadySeconds() < again->second)) continue;
        fs::create_directories(folder, problem);
        m_link.Say({{"do", "fetch"}, {"file", pictures[i].at("file")}, {"size", pictures[i].at("size")}, {"part", part}, {"from", Json::array({PcOf(open)})}, {"to", Json::array()}});
        m_fetches[part] = open.id;
    }
    if (!isAll) {
        if (Now() - open.asked > kKept) End(open.id, "given-up", "The pictures did not come");
        return;
    }
    Dies("lend-brought");
    Json more = open.more;
    more["state"] = "waits";
    Keep(open.id, std::move(more));
}

void Lender::Start(const Uses::Open& open) {
    const bool isOfService = IsOfService(open.kind);
    if (isOfService) {
        // Those that were asked for before had their turn in this round.
        if (std::ranges::count_if(m_uses.All(), [&](const Uses::Open& each) { return Stage(each) == "runs" && ServiceOf(each.kind) == ServiceOf(open.kind); }) >= static_cast<std::ptrdiff_t>(kMostAtService)) return;
        if (const std::string why = m_keys->WhyNot(open.kind, open.most); !why.empty()) return End(open.id, "refused", why);
    } else if (WaitsForAway() || Before(open.id)) return;
    if (std::string wrong = m_uses.Begin(open.id, Now()); !wrong.empty()) return void(m_problem = std::move(wrong)); // the disk: the next round tries again
    Dies("lend-began");
    std::vector<fs::path> files;
    Json more = open.more;
    const Json pictures = more.value("pictures", Json::array());
    for (size_t i = 0; i < pictures.size(); ++i) files.push_back(PictureFile(PicturesOf(NumberOf(open)), pictures, i));
    const auto make = [&] {
        if (!isOfService) return m_maker->MakeLent(NumberOf(open), files, more.value("words", ""), open.most);
        const fs::path work = files.back();
        files.pop_back();
        return m_keys->MakeLent(NumberOf(open), open.kind, files, work, open.most);
    };
    if (const std::string why = make(); !why.empty()) return End(open.id, "failed", why);
    Dies("lend-started");
    more["state"] = "runs", more.erase("words"), more.erase("pictures");
    m_toSweep = true;
    Keep(open.id, std::move(more));
}

void Lender::LookAtRun(const Uses::Open& open) {
    LentRun run = MakerOf(open).LookAtLent(NumberOf(open));
    switch (run.state) {
    case LentRun::State::Runs:
        if (!IsOfService(open.kind) && !m_maker->AbleNow()) End(open.id, "stopped", "The script of that PC was turned off");
        return;
    case LentRun::State::None: return End(open.id, "cut-off", "Its files are gone", open.most);
    case LentRun::State::Failed: return End(open.id, run.end.c_str(), run.why);
    case LentRun::State::Made: break;
    }
    const auto [found, isNew] = m_hashes.try_emplace(open.id);
    if (isNew) {
        for (LentRun::File& file : run.files) {
            m_link.Say({{"do", "hash"}, {"path", PathText(file.path)}});
            found->second.push_back({std::move(file)});
        }
        return;
    }
    if (std::ranges::any_of(found->second, [](const Hashed& each) { return each.hash.empty(); })) return;
    Dies("lend-ended");
    Json more = open.more, files = Json::array();
    for (const Hashed& each : found->second) files.push_back({{"end", each.file.end}, {"file", each.hash}, {"size", each.file.size}, {"path", PathText(each.file.path)}});
    more["state"] = "done", more["end"] = "made", more["ended"] = Now(), more["files"] = std::move(files);
    if (!run.line.empty()) more["line"] = std::move(run.line);
    m_hashes.erase(found);
    EndWith(open.id, run.minutes, std::move(more));
    OfferFiles(*m_uses.Find(open.id));
    Dies("lend-done");
}

void Lender::OfferFiles(const Uses::Open& open) {
    if (!m_offered.insert(open.id).second) return;
    for (const Json& file : open.more.at("files")) m_link.Say({{"do", "offer"}, {"file", file.at("file")}, {"path", file.at("path")}, {"to", Json::array({PcOf(open)})}});
}

double Lender::MinutesOf(const Uses::Open& open) const {
    if (HasEnded(open)) return *open.spent;
    return open.began && m_maker ? MakerOf(open).LookAtLent(NumberOf(open)).minutes : 0;
}

void Lender::End(const std::string& id, const char* end, const std::string& why, std::optional<double> minutes) {
    const Uses::Open& open = *m_uses.Find(id);
    Json more = {{"from", PcOf(open)}, {"number", NumberOf(open)}, {"state", std::string_view(end) == "refused" ? "no" : "failed"}, {"end", end}, {"why", why}, {"ended", Now()}};
    const double spent = minutes ? *minutes : MinutesOf(open);
    if (IsOfService(open.kind) && open.began)
        if (Json line = m_keys->LookAtLent(NumberOf(open)).line; !line.empty()) more["line"] = std::move(line);
    Withdraw(id);
    EndWith(id, spent, std::move(more));
}

void Lender::EndWith(const std::string& id, double minutes, Json more) {
    if (std::string wrong = m_uses.End(id, minutes, std::move(more)); !wrong.empty()) m_problem = std::move(wrong);
}

void Lender::Close(const std::string& id, const std::string& end) {
    const Uses::Open& open = *m_uses.Find(id);
    const double minutes = MinutesOf(open);
    Withdraw(id);
    std::string wrong = m_uses.Close(id, minutes, end);
    if (!wrong.empty()) m_problem = std::move(wrong);
    if (const Uses::Open* left = m_uses.Find(id)) {
        Json more = left->more;
        if (!more.contains("close")) more["close"] = end, Keep(id, std::move(more));
        return;
    }
    m_told.erase(id), m_again.erase(id);
    Dies("lend-closed");
}

void Lender::Withdraw(const std::string& id) {
    for (const auto& [part, request] : m_fetches)
        if (request == id) {
            const Json& pictures = m_uses.Find(id)->more.at("pictures");
            m_link.Say({{"do", "stop"}, {"file", pictures.at(static_cast<size_t>(PathText(PathFrom(part).stem())[0] - '0')).at("file")}, {"part", part}});
            m_stopping.insert(part);
        }
    std::erase_if(m_fetches, [&](const auto& each) { return each.second == id; });
    if (m_offered.erase(id))
        for (const Json& file : m_uses.Find(id)->more.at("files")) m_link.Say({{"do", "withdraw"}, {"file", file.at("file")}, {"path", file.at("path")}});
    m_hashes.erase(id);
    m_toSweep = true;
}

void Lender::Keep(const std::string& id, Json more) {
    if (std::string wrong = m_uses.Keep(id, std::move(more)); !wrong.empty()) m_problem = std::move(wrong);
}

size_t Lender::Before(const std::string& id) const {
    const Uses::Open* own = m_uses.Find(id);
    const bool isOfService = own && IsOfService(own->kind);
    size_t before = isOfService ? 0 : m_maker->Ahead();
    for (const Uses::Open& open : m_uses.All()) {
        if (open.id == id) break;
        before += Stage(open) == "waits" && (isOfService ? ServiceOf(open.kind) == ServiceOf(own->kind) : !IsOfService(open.kind));
    }
    return before;
}

// ─── The files, by the connection program ───────────────────────────────────

bool Lender::TakeHash(const std::string& path, const std::string& file) {
    for (auto& [id, files] : m_hashes)
        for (Hashed& each : files) {
            if (PathText(each.file.path) != path) continue;
            if (file.empty()) End(std::string(id), "failed", "Its files could not be read");
            else each.hash = file;
            return true;
        }
    return false;
}

bool Lender::TakeFetched(const Json& line) {
    const std::string part = line.value("part", "");
    if (m_place.empty() || PathFrom(part).parent_path().parent_path() != m_place / "lent") return false;
    const std::string kind = line.at("is"), why = line.value("why", "");
    if (kind == "piece-count") return true;
    if (kind == "whole") m_link.Say({{"do", "withdraw"}, {"file", line.at("file")}, {"path", part}}); // it is offered to nobody, and moves now
    m_stopping.erase(part);
    const auto found = m_fetches.find(part);
    if (found == m_fetches.end()) return true;
    const std::string id = found->second;
    m_fetches.erase(found);
    const Uses::Open& open = *m_uses.Find(id);
    const Json& pictures = open.more.at("pictures");
    const fs::path from = PathFrom(part);
    const size_t number = static_cast<size_t>(PathText(from.stem())[0] - '0');
    if (kind == "failed") {
        if (why == "not-this-size") End(id, "refused", IsWork(pictures.at(number)) ? kNoWork : kNoPicture);
        else m_again[id] = SteadySeconds() + kFetchAgain;
        return true;
    }
    // The bytes say what it is. What was said of it, and a name, can be anything.
    const std::string bytes = ReadFile(from), format = services::FormatOf(bytes);
    if (IsWork(pictures.at(number))) {
        if (bytes.size() != pictures[number].at("size").get<uint64_t>()) return End(id, "refused", kNoWork), true;
        // What it takes is counted here. What was said of it can be anything.
        const std::expected<double, std::string> most = m_keys->MostOf(open.kind, bytes, pictures.size() - 1);
        if (!most) return End(id, "refused", most.error()), true;
        if (*most > open.most) return End(id, "refused", "It takes more than what was asked for"), true;
    } else if (bytes.size() != pictures.at(number).at("size").get<uint64_t>() || !services::Makes(services::Kind::Image, format) || pictures[number].at("type") != "image/" + format) return End(id, "refused", kNoPicture), true;
    std::error_code problem;
    fs::rename(from, PictureFile(from.parent_path(), pictures, number), problem);
    if (problem) m_again[id] = SteadySeconds() + kFetchAgain;
    return true;
}

// ─── The other PCs ──────────────────────────────────────────────────────────

bool Lender::IsNeeded() const {
    return std::ranges::any_of(m_uses.All(), [](const Uses::Open& open) { return !HasEnded(open) || Stage(open) == "done"; });
}

bool Lender::IsOn(const std::string& pc) const {
    const auto found = m_members.Ways().find(pc);
    return found != m_members.Ways().end() && found->second.IsOn();
}

void Lender::TakeWord(const std::string& pc, const Json& word) {
    if (!m_maker || m_place.empty()) return; // not ready yet, and it says it again
    const Json& say = word.at("say");
    if (say == "lend-uses") {
        const team::Members::Person* person = m_members.PersonOf(pc);
        const bool isOfServices = HasOnly(word, {"say", "of"}) && word["of"] == "services";
        if (!person || (!isOfServices && !HasOnly(word, {"say"}))) return;
        double& again = m_asksAgain[{pc, isOfServices ? Lent::Services : Lent::Script}];
        if (again > SteadySeconds()) return;
        again = SteadySeconds() + kBetweenAsks;
        Json answer = word;
        answer["lines"] = Json::array();
        for (const Uses::Line& line : m_uses.Newest(kNewest, person->id, isOfServices ? Lent::Services : Lent::Script)) answer["lines"].push_back({{"time", line.time}, {"pc", line.pc}, {"kind", line.kind}, {"minutes", line.minutes}, {"end", line.end}});
        return SayTo(pc, std::move(answer));
    }
    if (!word.contains("id") || !IsHex(word["id"], kIdSize)) return;
    if (say == "lend-make") return TakeRequest(pc, word);
    if (say != "lend-over" || !HasOnly(word, {"say", "id"})) return;
    const std::string id = word["id"];
    if (const Uses::Open* open = m_uses.Find(id); open && PcOf(*open) == pc) {
        Close(id, open->more.value("end", "given-up"));
        if (m_uses.Find(id)) return; // it is said again, and then there is a line of it
    }
    SayTo(pc, {{"say", "lend-state"}, {"id", id}, {"state", "over"}});
}

void Lender::TakeRequest(const std::string& pc, const Json& word) {
    const std::string id = word["id"];
    const auto says = [&](const char* state, const std::string& why = {}) {
        Json answer = {{"say", "lend-state"}, {"id", id}, {"state", state}};
        if (!why.empty()) answer["why"] = why;
        SayTo(pc, std::move(answer));
    };
    // Who uses the id of somebody else learns nothing of it.
    if (const Uses::Open* open = m_uses.Find(id)) return PcOf(*open) == pc ? void(m_told.erase(id)) : says("over");
    if (m_uses.HasLine(id)) return says("over");
    const team::Members::Person* person = m_members.PersonOf(pc);
    if (!person) return;
    const auto named = std::ranges::find(person->pcs, pc, &team::Members::Pc::id);
    const auto take = [&](const std::string& kind, double most, Json more) {
        m_last = std::max<long long>(m_last + 1, Now());
        more["from"] = pc, more["number"] = m_last;
        if (std::string wrong = m_uses.Take({.id = id, .person = person->id, .name = person->name, .pc = named->name, .kind = kind, .most = most, .asked = Now(), .more = std::move(more)}); !wrong.empty()) return void(m_problem = std::move(wrong));
        DropOldest(person->id);
        Dies("lend-taken");
    };
    const std::vector<Lendable> all = m_keys->All();
    if (const auto thing = std::ranges::find_if(all, [&](const Lendable& each) { return word.value("kind", Json()) == each.kind; }); thing != all.end()) {
        if (m_uses.LimitOf(person->id, thing->kind).day <= 0) return says("no", "It is not lent to you");
        std::optional<Json> files = FilesIn(word);
        if (!files) return says("no", "That is no request that this PC knows");
        if (files->size() - 1 > thing->takes) return says("no", std::format("{} does not take {} pictures to start from", thing->name, files->size() - 1));
        const double most = word["most"];
        if (const std::string why = m_keys->WhyNot(thing->kind, most); !why.empty()) return says("no", why);
        if (const std::string why = m_uses.WhyNot(person->id, thing->kind, most, Now()); !why.empty()) return says("no", why);
        return take(thing->kind, most, {{"state", "brings"}, {"pictures", std::move(*files)}});
    }
    const std::optional<Able> able = m_maker->AbleNow();
    if (!able || m_uses.LimitOf(person->id, kScript).day <= 0) return says("no", "It is not lent to you");
    const std::optional<size_t> pictures = PicturesIn(word);
    if (!pictures) return says("no", std::format("That is no request that this PC knows. It takes words of at most {} bytes, or pictures of at most 16 MB", kLongestWords));
    if (!std::ranges::contains(able->takes, *pictures)) return says("no", *pictures ? std::format("The script of that PC does not take {} pictures", *pictures) : "The script of that PC does not take words");
    if (const std::string why = m_uses.WhyNot(person->id, kScript, able->most, Now()); !why.empty()) return says("no", why);
    Json more = {{"state", *pictures ? "brings" : "waits"}};
    if (*pictures) more["pictures"] = word["pictures"];
    else more["words"] = word["words"];
    take(kScript, able->most, std::move(more));
}

void Lender::DropOldest(const std::string& person) {
    const auto isLeft = [&](const Uses::Open& open) { return open.person == person && HasEnded(open); };
    if (static_cast<size_t>(std::ranges::count_if(m_uses.All(), isLeft)) <= kMostEnded) return;
    const Uses::Open& oldest = *std::ranges::find_if(m_uses.All(), isLeft);
    Close(std::string(oldest.id), oldest.more.at("end"));
}

Json Lender::StateOf(const Uses::Open& open) const {
    const std::string stage = Stage(open);
    Json state = {{"say", "lend-state"}, {"id", open.id}, {"state", stage}};
    if (stage == "waits") state["before"] = Before(open.id), state["forAway"] = !IsOfService(open.kind) && WaitsForAway();
    else if (stage == "runs") state["minutes"] = static_cast<int>(MinutesOf(open)), state["most"] = open.most;
    else if (stage == "done") {
        for (const Json& file : open.more.at("files")) state["files"].push_back({{"end", file.at("end")}, {"file", file.at("file")}, {"size", file.at("size")}});
        if (IsOfService(open.kind)) state["used"] = *open.spent, state["model"] = open.more.value("line", Json::object()).value("model", "");
    } else if (HasEnded(open)) state["why"] = open.more.at("why");
    return state;
}

Json Lender::LentTo(const std::string& person, const std::vector<Lendable>& all) const {
    Json things = Json::array();
    const auto add = [&](const std::string& kind, Json thing) {
        const Minutes limit = m_uses.LimitOf(person, kind);
        if (limit.day <= 0) return;
        const Minutes used = m_uses.Used(person, kind, Now());
        thing["kind"] = kind, thing["day"] = {used.day, limit.day}, thing["week"] = {used.week, limit.week};
        things.push_back(std::move(thing));
    };
    if (const std::optional<Able> able = m_maker->AbleNow()) add(kScript, {{"takes", able->takes}, {"most", able->most}, {"before", Before({})}, {"forAway", WaitsForAway()}});
    for (const Lendable& each : all) add(each.kind, {{"name", each.name}, {"takes", std::min(each.takes, kMostPictures)}, {"isReady", each.isReady}, {"why", each.why}});
    return things;
}

void Lender::Tell() {
    for (const Uses::Open& open : m_uses.All()) {
        if (!IsOn(PcOf(open))) continue;
        Json state = StateOf(open);
        if (Json& told = m_told[open.id]; told != state) told = state, SayTo(PcOf(open), std::move(state));
    }
    const std::vector<Lendable> all = m_keys->All();
    for (const auto& [pc, way] : m_members.Ways()) {
        const team::Members::Person* person = way.IsOn() ? m_members.PersonOf(pc) : nullptr;
        if (!person) continue;
        // Nothing is what a PC takes for granted that has just been connected.
        Json things = LentTo(person->id, all);
        if (Json& last = m_lends.try_emplace(pc, Json::array()).first->second; last != things) last = things, SayTo(pc, {{"say", "lends"}, {"things", std::move(things)}});
    }
}

// ─── What the person of this PC does and sees ───────────────────────────────

std::string Lender::Lend(const std::string& person, const std::string& kind, Minutes limit) {
    const bool isTaken = limit.day == 0 && limit.week == 0;
    if (!m_maker || m_place.empty()) return "The network is not ready yet. Try it again in a moment";
    if (!isTaken && !m_members.Find(person)) return "This person is not in the team";
    if (IsOfService(kind)) {
        if (!isTaken && !std::ranges::contains(m_keys->All(), kind, &Lendable::kind)) return "This cannot be lent";
        return m_uses.SetLimit(person, kind, limit, 1);
    }
    const std::optional<Able> able = m_maker->AbleNow();
    if (!isTaken && !able) return "There is no 3D script on this PC. Name it in AI Services first";
    return m_uses.SetLimit(person, kind, limit, able ? able->most : 0);
}

std::string Lender::SetOnlyAway(bool isOnlyAway) { return m_place.empty() ? "The network is not ready yet. Try it again in a moment" : m_uses.SetOnlyAway(isOnlyAway); }

std::string Lender::Stop(const std::string& id) {
    const Uses::Open* open = m_uses.Find(id);
    if (!open || HasEnded(*open)) return "It has ended already";
    End(id, "stopped", "The person of that PC ended it");
    return {};
}

Json Lender::Board() const {
    Json people = Json::array();
    const std::optional<Able> able = m_maker ? m_maker->AbleNow() : std::nullopt;
    for (const team::Members::Person& person : m_members.People()) {
        if (!HasOtherPc(m_members, person)) continue;
        const Minutes limit = m_uses.LimitOf(person.id, kScript), used = m_uses.Used(person.id, kScript, Now());
        people.push_back({{"person", person.id}, {"name", person.name}, {"day", limit.day}, {"week", limit.week}, {"usedDay", used.day}, {"usedWeek", used.week}});
    }
    return {{"hasScript", able.has_value()}, {"most", able ? able->most : 0}, {"onlyAway", m_uses.IsOnlyAway()}, {"isAway", m_isAway}, {"people", std::move(people)}, {"now", NowOf(Lent::Script)}, {"services", ServicesBoard()}};
}

Json Lender::ServicesBoard() const {
    Json all = Json::array(), people = Json::array();
    for (const Lendable& each : m_maker ? m_keys->All() : std::vector<Lendable>{}) {
        all.push_back({{"kind", each.kind}, {"service", ServiceOf(each.kind)}, {"name", each.name}, {"title", each.title}, {"unit", each.unit}, {"isReady", each.isReady}, {"why", each.why}, {"beginDay", each.usualDay}, {"beginWeek", 3 * each.usualDay}});
        for (const team::Members::Person& person : m_members.People()) {
            const Minutes limit = m_uses.LimitOf(person.id, each.kind), used = m_uses.Used(person.id, each.kind, Now());
            if (!HasOtherPc(m_members, person) || (limit.day <= 0 && used.week <= 0)) continue;
            people.push_back({{"person", person.id}, {"name", person.name}, {"kind", each.kind}, {"day", limit.day}, {"week", limit.week}, {"usedDay", used.day}, {"usedWeek", used.week}});
        }
    }
    return {{"all", std::move(all)}, {"people", std::move(people)}, {"now", NowOf(Lent::Services)}};
}

Json Lender::NowOf(Lent group) const {
    Json now = Json::array();
    for (const Uses::Open& open : m_uses.All())
        if (GroupOf(open.kind) == group) now.push_back({{"id", open.id}, {"person", open.person}, {"name", open.name}, {"pc", open.pc}, {"kind", open.kind}, {"state", Stage(open)}, {"before", Stage(open) == "waits" && m_maker ? Before(open.id) : 0}, {"minutes", MinutesOf(open)}, {"most", open.most}, {"asked", open.asked}, {"began", open.began}});
    return now;
}

Json Lender::History() const {
    Json history = HistoryOf(Lent::Script);
    history["services"] = HistoryOf(Lent::Services);
    return history;
}

Json Lender::HistoryOf(Lent group) const {
    Json lines = Json::array(), sums = Json::array();
    if (m_place.empty()) return {{"lines", lines}, {"sums", sums}};
    for (const Uses::Line& line : m_uses.Newest(kNewest, "", group)) lines.push_back(ToJson(line));
    for (const Uses::Sum& sum : m_uses.Sums(Now(), group)) sums.push_back({{"person", sum.person}, {"name", sum.name}, {"kind", sum.kind}, {"day", sum.day}, {"week", sum.week}, {"month", sum.month}});
    return {{"lines", std::move(lines)}, {"sums", std::move(sums)}};
}

} // namespace next::lend
