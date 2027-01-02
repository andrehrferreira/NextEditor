#include "nexthost/lend/borrower.h"
#include "nexthost/lend/checks.h"
#include "nexthost/lend/uses.h"
#include "nexthost/services/own_script.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include "platform/move_files.h"
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif
#include <array>
#include <cmath>
#include <format>
#include <ranges>
#include <stdexcept>
#include <tuple>

namespace next::lend {
namespace {

namespace fs = std::filesystem;

constexpr const char *kFile = "asked.json", *kFolder = "asked";
constexpr double kSayAgain = 10, kFetchAgain = 10, kSweepAgain = 2, kWriteAgain = 5, kUsesAgain = 1.5;
/// In seconds: until the first answer, for all of it, and for a PC that never hears that something is over.
constexpr int64_t kNoAnswer = 10 * 60, kMostTime = 24 * 60 * 60, kOverKept = 2 * kMostTime;
constexpr size_t kMostFiles = 50, kLongestWhy = 200, kMostThings = 20;
constexpr uint64_t kMostBytes = 1ull << 30;
/// More than any PC has, so that each sum and sentence of what another one said stays one.
constexpr double kMostNumber = 100'000, kMostMinutes = 24 * 60;
constexpr std::array<std::string_view, 8> kEnds{"made", "failed", "by-time", "stopped", "given-up", "refused", "taken-out", "cut-off"};
constexpr const char* kOff = "The network of the team is off";
constexpr const char* kNotReady = "The network is not ready yet. Try it again in a moment";

bool IsThing(const Json& thing) {
    return HasOnly(thing, {"kind", "takes", "most", "day", "week", "before", "forAway"}) && thing["kind"] == kScript && thing["takes"].is_array() && !thing["takes"].empty() && thing["takes"].size() <= kMostPictures + 1 &&
        std::ranges::all_of(thing["takes"], [](const Json& each) { return IsCount(each, kMostPictures); }) && IsNumber(thing["most"], kMostMinutes) && IsUse(thing["day"], kMostNumber) && IsUse(thing["week"], kMostNumber) && IsCount(thing["before"], kMostNumber) && thing["forAway"].is_boolean();
}

bool IsLine(const Json& line, bool isOfServices) {
    return HasOnly(line, {"time", "pc", "kind", "minutes", "end"}) && line["time"].is_number_unsigned() && line["time"].get<uint64_t>() < (1ull << 40) && line["pc"].is_string() && (isOfServices ? ServiceKindOf(line["kind"]).words != nullptr : line["kind"] == kScript) && IsNumber(line["minutes"], isOfServices ? kMostOfService : kMostMinutes) && line["end"].is_string() &&
        std::ranges::contains(kEnds, line["end"].get_ref<const std::string&>());
}

} // namespace

std::string TeamBorrower::Said(const std::string& pc, const Json& why) {
    std::string text = team::ShownName(why.get_ref<const std::string&>(), kLongestWhy);
    std::ranges::replace(text, '"', '\'');
    return text.empty() ? std::format("{} did not make it and did not say why", pc) : std::format("{} said: \"{}\"", pc, text);
}

TeamBorrower::~TeamBorrower() {
    if (TheDesk().borrower == this) TheDesk().borrower = nullptr;
}

int64_t TeamBorrower::TimeNow() { return Now(); }

// ─── The round ──────────────────────────────────────────────────────────────

void TeamBorrower::Update(HostBase& host) {
    if (!m_store.IsSettled()) return HasNoNetwork(false);
    const TeamPrograms programs = host.Team();
    m_diesAt = programs.diesAt, m_room = programs.room, m_isLocked = false;
    ReadOnce();
    GiveUpOld();
    const bool isWritten = !m_isUnwritten || (SteadySeconds() >= m_writesAt && Write());
    // Until the list is here nobody is known.
    if (isWritten && m_link.Now() == team::Link::State::On && m_members.Me()) {
        for (Request& request : m_open) Step(request);
        for (Over& over : m_overs) SayOver(over);
    }
    Sweep();
    if (!m_problem.empty()) host.Log(LogLevel::Warning, "team", std::exchange(m_problem, {}));
}

void TeamBorrower::HasFallen() {
    m_fetches.clear(), m_stopping.clear(), m_services.Clear();
    for (Request& request : m_open) request.Restart();
    for (auto& [pc, lent] : m_lends) lent.isSaid = false;
}

void TeamBorrower::ReadOnce() {
    if (m_store.IsSettled() && (m_isAtRest || m_place != m_store.Place())) Read(m_store.Place());
}

void TeamBorrower::Read(const fs::path& place) {
    Forget();
    m_place = place;
    std::error_code problem;
    if (!fs::exists(m_place / kFile, problem)) return;
    try {
        const Json kept = Json::parse(ReadFile(m_place / kFile));
        for (const Json& each : kept.at("open"))
            m_open.push_back({.name = each.at("name"), .id = each.at("id"), .pc = each.at("pc"), .pcName = each.at("pcName"), .words = each.at("words"), .pictures = each.at("pictures"), .asked = each.at("asked"), .isHeard = each.at("isHeard"), .stage = static_cast<Request::Stage>(each.at("stage").get<int>()), .files = each.at("files"), .why = each.at("why"), .kind = each.value("kind", kScript), .most = each.value("most", uint64_t(0)), .model = each.value("model", ""), .isNotMade = each.value("isNotMade", false)});
        for (const Json& each : kept.at("overs")) m_overs.push_back({.id = each.at("id"), .pc = each.at("pc"), .time = each.at("time")});
        for (const auto& [pc, thing] : kept.at("lends").items())
            if (IsThing(thing)) m_lends[pc] = {.thing = thing};
    } catch (const std::exception& wrong) {
        m_open.clear(), m_overs.clear(), m_lends.clear();
        m_problem = std::format("What was asked of the team is lost, because {} cannot be read: {}", kFile, wrong.what());
    }
}

void TeamBorrower::Forget() {
    m_place.clear(), m_open.clear(), m_overs.clear(), m_lends.clear(), m_fetches.clear(), m_stopping.clear(), m_lines.clear(), m_services.Clear();
    m_toSweep = true, m_isUnwritten = m_isAtRest = false;
}

bool TeamBorrower::Write() {
    Json open = Json::array(), overs = Json::array(), lends = Json::object();
    for (const Request& each : m_open)
        open.push_back({{"name", each.name}, {"id", each.id}, {"pc", each.pc}, {"pcName", each.pcName}, {"words", each.words}, {"pictures", each.pictures}, {"asked", each.asked}, {"isHeard", each.isHeard}, {"stage", static_cast<int>(each.stage)}, {"files", each.files}, {"why", each.why}, {"kind", each.kind}, {"most", each.most}, {"model", each.model}, {"isNotMade", each.isNotMade}});
    for (const Over& each : m_overs) overs.push_back({{"id", each.id}, {"pc", each.pc}, {"time", each.time}});
    for (const auto& [pc, lent] : m_lends) lends[pc] = lent.thing;
    const std::string wrong = WriteWhole(m_place / kFile, Json{{"open", open}, {"overs", overs}, {"lends", lends}}.dump(1, ' ', false, Json::error_handler_t::replace));
    m_isUnwritten = !wrong.empty();
    if (m_isUnwritten) m_problem = "What was asked of the team could not be written: " + wrong, m_writesAt = SteadySeconds() + kWriteAgain;
    return !m_isUnwritten;
}

void TeamBorrower::HasNoNetwork(bool isLocked) {
    if (!m_place.empty()) Forget();
    m_isLocked = isLocked;
}

void TeamBorrower::Rest() {
    if (m_place.empty()) return;
    for (Request& request : m_open) {
        // All of it can be here since the last round.
        if (request.stage == Request::Stage::Fetches && IsAllHere(request)) TakeMade(request);
        Withdraw(request);
        if (!request.HasEnded() && request.stage != Request::Stage::Hashes) AddOver(request);
    }
    for (Over& over : m_overs) over.saysAt = 0, SayOver(over);
    // What was made is paid for, and needs nobody any more on its way into the project.
    std::erase_if(m_open, [](const Request& request) { return request.stage != Request::Stage::Made; });
    Write();
    m_fetches.clear(), m_stopping.clear(), m_lines.clear(), m_services.Clear();
    for (auto& [pc, lent] : m_lends) lent.isSaid = false;
    m_isAtRest = m_toSweep = true, m_sweepsAt = 0;
}

void TeamBorrower::IsTurnedOff(HostBase& host) {
    if (!m_isAtRest) {
        if (const fs::path place = m_store.Settled(); !place.empty()) Read(place), Rest();
        m_isAtRest = true;
    }
    if (!m_place.empty()) Sweep();
    if (!m_problem.empty()) host.Log(LogLevel::Warning, "team", std::exchange(m_problem, {}));
}

void TeamBorrower::GiveUpOld() {
    const int64_t now = Now();
    // Until the list is here each PC would look as if it was taken out.
    const auto isGone = [&](const std::string& pc) { return m_members.Me() && !m_members.PersonOf(pc); };
    for (Request& request : m_open) {
        if (request.HasEnded()) continue;
        if (isGone(request.pc)) Fail(request, std::format("{} is not in the team any more", request.pcName), true);
        else if (!request.isHeard && now - request.asked > kNoAnswer) Fail(request, std::format("{} did not answer for {} minutes", request.pcName, kNoAnswer / 60));
        else if (now - request.asked > kMostTime) Fail(request, std::format("{} did not make it in {} hours", request.pcName, kMostTime / 60 / 60));
    }
    const size_t gone = std::erase_if(m_overs, [&](const Over& over) { return isGone(over.pc) || now - over.time > kOverKept; }) + std::erase_if(m_lends, [&](const auto& each) { return isGone(each.first); });
    if (gone) Write();
}

void TeamBorrower::Sweep() {
    if (!m_toSweep || SteadySeconds() < m_sweepsAt) return;
    m_toSweep = false, m_sweepsAt = SteadySeconds() + kSweepAgain;
    std::error_code problem;
    std::vector<fs::path> old;
    for (const auto& each : fs::directory_iterator(m_place / kFolder, problem))
        if (!Find(PathText(each.path().filename()))) old.push_back(each.path());
    for (const fs::path& folder : old) {
        // The connection program writes there until it says that it stopped.
        const bool isInUse = std::ranges::any_of(m_stopping, [&](const std::string& part) { return PathFrom(part).parent_path() == folder; });
        if (isInUse || !DeleteOnDisk(folder)) m_toSweep = true;
    }
}

void TeamBorrower::Dies(const char* step) const {
#ifdef _WIN32
    if (m_diesAt == step) TerminateProcess(GetCurrentProcess(), 9);
#else
    if (m_diesAt == step) ::_exit(9);
#endif
}

// ─── One request ────────────────────────────────────────────────────────────

void TeamBorrower::Step(Request& request) {
    using Stage = Request::Stage;
    if (request.HasEnded()) return;
    if (request.stage == Stage::Hashes) {
        if (std::exchange(request.isHashing, true)) return;
        for (size_t i = 0; i < request.pictures.size(); ++i) m_link.Say({{"do", "hash"}, {"path", PathText(PictureOf(request, i))}});
        return;
    }
    if (IsOn(request.pc)) {
        if (!std::exchange(request.isOffered, true))
            for (size_t i = 0; i < request.pictures.size(); ++i) m_link.Say({{"do", "offer"}, {"file", request.pictures[i].at("file")}, {"path", PathText(PictureOf(request, i))}, {"to", Json::array({request.pc})}});
        if (!request.isAnswered && SteadySeconds() >= request.saysAt) {
            request.saysAt = SteadySeconds() + kSayAgain;
            SayTo(request.pc, WordFor(request));
            Dies("borrow-said");
        }
    }
    if (request.stage == Stage::Fetches) Fetch(request);
}

bool TeamBorrower::IsAllHere(const Request& request) const {
    return std::ranges::all_of(std::views::iota(size_t(0), request.files.size()), [&](size_t i) {
        std::error_code problem;
        return fs::exists(FileOf(request, i), problem);
    });
}

void TeamBorrower::Fetch(Request& request) {
    if (IsAllHere(request)) return TakeMade(request);
    std::error_code problem;
    for (size_t i = 0; i < request.files.size(); ++i) {
        if (fs::exists(FileOf(request, i), problem)) continue;
        const std::string part = PathText(FolderOf(request) / std::format("{}.part", i));
        if (m_fetches.contains(part) || !IsOn(request.pc) || SteadySeconds() < request.fetchesAt) continue;
        m_link.Say({{"do", "fetch"}, {"file", request.files[i].at("file")}, {"size", request.files[i].at("size")}, {"part", part}, {"from", Json::array({request.pc})}, {"to", Json::array()}});
        m_fetches[part] = request.id;
    }
}

void TeamBorrower::TakeMade(Request& request) {
    Dies("borrow-fetched");
    Withdraw(request);
    request.stage = Request::Stage::Made;
    AddOver(request);
    if (Write()) Dies("borrow-made");
}

void TeamBorrower::Fail(Request& request, std::string why, bool isOver) {
    Withdraw(request);
    if (!isOver && request.stage != Request::Stage::Hashes) AddOver(request);
    request.stage = Request::Stage::Failed, request.why = std::move(why);
    Write();
}

void TeamBorrower::Withdraw(Request& request) {
    for (size_t i = 0; i < request.files.size(); ++i)
        if (const std::string part = PathText(FolderOf(request) / std::format("{}.part", i)); m_fetches.erase(part)) {
            m_link.Say({{"do", "stop"}, {"file", request.files[i].at("file")}, {"part", part}});
            m_stopping.insert(part);
        }
    if (std::exchange(request.isOffered, false))
        for (size_t i = 0; i < request.pictures.size(); ++i) m_link.Say({{"do", "withdraw"}, {"file", request.pictures[i].at("file")}, {"path", PathText(PictureOf(request, i))}});
}

void TeamBorrower::SayOver(Over& over) {
    if (!IsOn(over.pc) || SteadySeconds() < over.saysAt) return;
    over.saysAt = SteadySeconds() + kSayAgain;
    SayTo(over.pc, {{"say", "lend-over"}, {"id", over.id}});
}

fs::path TeamBorrower::PictureOf(const Request& request, size_t number) const {
    const std::string& type = request.pictures[number].at("type").get_ref<const std::string&>();
    return FolderOf(request) / (type == kWork ? "work.json" : PictureName(number, type));
}

fs::path TeamBorrower::FileOf(const Request& request, size_t number) const { return FolderOf(request) / std::format("model-{}{}", number + 1, request.files[number].at("end").get<std::string>()); }

TeamBorrower::Request* TeamBorrower::Find(std::string_view id) {
    const auto found = std::ranges::find(m_open, id, &Request::id);
    return found == m_open.end() ? nullptr : &*found;
}

// ─── The files, by the connection program ───────────────────────────────────

bool TeamBorrower::TakeHash(const std::string& path, const std::string& file) {
    const fs::path picture = PathFrom(path);
    if (!IsHere(picture)) return false;
    Request* request = Find(PathText(picture.parent_path().filename()));
    if (!request || request->stage != Request::Stage::Hashes) return true;
    if (file.empty()) return Fail(*request, "Its picture could not be read"), true;
    for (size_t i = 0; i < request->pictures.size(); ++i)
        if (picture.filename() == PictureOf(*request, i).filename()) request->pictures[i]["file"] = file;
    if (std::ranges::any_of(request->pictures, [](const Json& each) { return !each.contains("file"); })) return true;
    request->stage = Request::Stage::Asks;
    if (Write()) Dies("borrow-hashed");
    return true;
}

bool TeamBorrower::TakeFetched(const Json& line) {
    const std::string part = line.value("part", "");
    const fs::path from = PathFrom(part);
    if (!IsHere(from)) return false;
    const std::string kind = line.at("is");
    if (kind == "piece-count") return true;
    if (kind == "whole") m_link.Say({{"do", "withdraw"}, {"file", line.at("file")}, {"path", part}}); // it is offered to nobody, and moves now
    m_stopping.erase(part);
    const auto found = m_fetches.find(part);
    if (found == m_fetches.end()) return true;
    Request& request = *Find(found->second);
    m_fetches.erase(found);
    const std::string notSo = std::format("The files of {} are not what it said of them", request.pcName);
    if (kind == "failed") {
        if (line.value("why", "") == "not-this-size") Fail(request, notSo);
        else request.fetchesAt = SteadySeconds() + kFetchAgain;
        return true;
    }
    const size_t number = std::stoul(PathText(from.stem()));
    std::error_code problem;
    if (fs::file_size(from, problem) != request.files.at(number).at("size").get<uint64_t>()) return Fail(request, notSo), true;
    fs::rename(from, FileOf(request, number), problem);
    if (problem) request.fetchesAt = SteadySeconds() + kFetchAgain;
    return true;
}

// ─── The other PCs ──────────────────────────────────────────────────────────

bool TeamBorrower::IsOn(const std::string& pc) const {
    const auto found = m_members.Ways().find(pc);
    return found != m_members.Ways().end() && found->second.IsOn();
}

std::string TeamBorrower::NameOf(const std::string& pc) const {
    if (const team::Members::Person* person = m_members.PersonOf(pc))
        if (const auto found = std::ranges::find(person->pcs, pc, &team::Members::Pc::id); found != person->pcs.end()) return team::ShownName(found->name);
    return "A PC of the team";
}

bool TeamBorrower::IsNeeded() const {
    return std::ranges::any_of(m_overs, [&](const Over& over) { return IsOn(over.pc); });
}

void TeamBorrower::SetOn(const std::string& pc) {
    m_services.Erase(pc);
    if (const auto lent = m_lends.find(pc); lent != m_lends.end()) lent->second.isSaid = false;
    for (Request& request : m_open)
        if (request.pc == pc) request.isAnswered = false, request.saysAt = request.fetchesAt = 0;
    for (Over& over : m_overs)
        if (over.pc == pc) over.saysAt = 0;
}

void TeamBorrower::SetOff(const std::string& pc) {
    // It was connected and said nothing, so it lends nothing any more.
    if (const auto lent = m_lends.find(pc); IsOn(pc) && lent != m_lends.end() && !lent->second.isSaid) m_lends.erase(lent), Write();
}

void TeamBorrower::TakeWord(const std::string& pc, const Json& word) {
    // It can come with the list that lets this PC in, before the first round. What is lent is said once.
    ReadOnce();
    if (!IsInNetwork()) return;
    const Json& say = word.at("say");
    if (say == "lends") TakeLent(pc, word);
    else if (say == "lend-uses") TakeUses(pc, word);
    else if (say == "lend-state") TakeState(pc, word);
}

void TeamBorrower::TakeLent(const std::string& pc, const Json& word) {
    if (!HasOnly(word, {"say", "things"}) || !word["things"].is_array() || word["things"].size() > kMostThings) return;
    m_services.Take(pc, word["things"]);
    const auto thing = std::ranges::find_if(word["things"], [](const Json& each) { return each.is_object() && each.value("kind", Json()) == kScript; });
    if (thing == word["things"].end()) {
        if (m_lends.erase(pc)) Write();
        return;
    }
    if (!IsThing(*thing)) return;
    // The numbers change with each run. Only that it lends has to be known at the next start.
    const bool isNew = !m_lends.contains(pc);
    m_lends[pc] = {.thing = *thing, .isSaid = true};
    if (isNew) Write();
}

void TeamBorrower::TakeUses(const std::string& pc, const Json& word) {
    const auto found = m_lines.find(pc);
    const bool isOfServices = HasOnly(word, {"say", "of", "lines"}) && word["of"] == "services";
    if (found == m_lines.end() || (isOfServices && !found->second.isOfServices)) return; // it was not asked
    Lines::Part& part = isOfServices ? found->second.services : found->second.script;
    if (part.cameAt >= found->second.askedAt) return; // nor was it here
    if ((!isOfServices && !HasOnly(word, {"say", "lines"})) || !word["lines"].is_array() || word["lines"].size() > kNewest || !std::ranges::all_of(word["lines"], [&](const Json& line) { return IsLine(line, isOfServices); })) return;
    const team::Members::Person* me = m_members.Me();
    if (!me) return;
    Json lines = Json::array();
    for (Json line : word["lines"]) {
        line["pc"] = team::ShownName(line["pc"].get_ref<const std::string&>()), line["person"] = me->id, line["name"] = me->name;
        lines.push_back(std::move(line));
    }
    part = {.cameAt = SteadySeconds(), .lines = std::move(lines)};
}

void TeamBorrower::TakeState(const std::string& pc, const Json& word) {
    using Stage = Request::Stage;
    if (!word.contains("id") || !IsHex(word["id"], kIdSize)) return;
    const std::string id = word["id"];
    const Json state = word.value("state", Json());
    const bool isOver = state == "over" && HasOnly(word, {"say", "id", "state"});
    if (isOver && std::erase_if(m_overs, [&](const Over& over) { return over.id == id && over.pc == pc; })) {
        if (Write()) Dies("borrow-over");
        return;
    }
    Request* request = Find(id);
    if (!request || request->pc != pc || (request->stage != Stage::Asks && request->stage != Stage::Fetches)) return;
    if (isOver) return Fail(*request, std::format("{} does not have it any more", request->pcName), true);
    if (state == "failed" || state == "no") {
        if (!HasOnly(word, {"say", "id", "state", "why"}) || !word["why"].is_string()) return;
        request->isNotMade = state == "no" && request->stage == Stage::Asks;
        return Fail(*request, Said(request->pcName, word["why"]));
    }
    const bool isOfKey = IsOfService(request->kind);
    const double mostNumber = isOfKey ? kMostOfService : kMostMinutes;
    const bool isDone = state == "done" && (isOfKey ? HasOnly(word, {"say", "id", "state", "files", "used", "model"}) && IsNumber(word["used"], kMostOfService) && word["model"].is_string() : HasOnly(word, {"say", "id", "state", "files"}));
    // It is made, and nothing better comes: each wait more would only be longer.
    if (isOfKey && state == "done" && !isDone) return Fail(*request, std::format("{} gave an answer that this PC does not know", request->pcName));
    const bool isProgress = (state == "brings" && HasOnly(word, {"say", "id", "state"})) || (state == "waits" && HasOnly(word, {"say", "id", "state", "before", "forAway"}) && IsCount(word["before"], kMostNumber) && word["forAway"].is_boolean()) ||
        (state == "runs" && HasOnly(word, {"say", "id", "state", "minutes", "most"}) && IsNumber(word["minutes"], mostNumber) && IsNumber(word["most"], mostNumber));
    if (!isDone && !isProgress) return;
    request->isAnswered = true;
    if (request->stage == Stage::Fetches) return; // what it gives was said once, and does not change
    const bool isFirst = !std::exchange(request->isHeard, true);
    if (isDone) {
        if (const std::string why = WhyNotFetch(*request, word["files"]); !why.empty()) return Fail(*request, std::format("{} gave {}", request->pcName, why));
        request->files = word["files"], request->stage = Stage::Fetches;
        if (isOfKey) request->model = team::ShownName(word["model"].get_ref<const std::string&>());
    } else {
        request->told = word;
    }
    if (isFirst || isDone) Write();
}

std::string TeamBorrower::WhyNotFetch(const Request& request, const Json& files) const {
    const bool isOfKey = IsOfService(request.kind);
    const size_t most = !isOfKey ? kMostFiles : services::IsAnswer(ServiceKindOf(request.kind).words->kind) ? 1 : std::min<size_t>(request.most, kMostFiles);
    if (!files.is_array() || files.empty() || files.size() > most) return std::format("no files, or more than {}", most);
    uint64_t sum = 0;
    for (const Json& file : files) {
        if (!HasOnly(file, {"end", "file", "size"}) || !IsHex(file["file"], kFileIdSize) || !file["end"].is_string() || (!isOfKey && !services::own::CanGive(file["end"].get_ref<const std::string&>())) || !file["size"].is_number_unsigned() || file["size"] == 0) return isOfKey ? "a file that is none" : "a file that is no 3D model";
        if (std::string why = isOfKey ? WhyNotOfKey(request, file) : ""; !why.empty()) return why;
        const uint64_t size = file["size"];
        if (size > kMostBytes || (sum += size) > kMostBytes) return "more than 1 GB";
    }
    // Once here and once in the project.
    std::error_code problem;
    const uint64_t room = m_room ? *m_room : fs::space(m_place, problem).available;
    return !problem && room < 2 * sum ? std::format("{} MB, and the disk of this PC has no room for it", (sum >> 20) + 1) : "";
}

// ─── For the part with the services ─────────────────────────────────────────

bool TeamBorrower::IsLent() const {
    return std::ranges::any_of(m_lends, [&](const auto& each) { return each.second.isSaid && IsOn(each.first); });
}

std::string TeamBorrower::WhyNotOn(const std::string& pc, const Json& thing, size_t pictures) const {
    const std::string name = NameOf(pc);
    if (!std::ranges::contains(thing["takes"], Json(pictures))) return pictures ? std::format("The 3D script of {} does not take {} {}", name, pictures, pictures == 1 ? "picture" : "pictures") : std::format("The 3D script of {} takes pictures and no words", name);
    const auto isThere = [&](const Request& each) { return each.pc == pc && each.kind == kScript && !each.HasEnded(); };
    if (std::ranges::count_if(m_open, isThere) >= static_cast<std::ptrdiff_t>(kMostOpen)) return std::format("{} of your requests are at {} already", kMostOpen, name);
    // What it did not hear of yet is not in what it said.
    const double most = thing["most"], more = most * static_cast<double>(std::ranges::count_if(m_open, [&](const Request& each) { return isThere(each) && !each.isHeard; }));
    for (const auto& [use, when] : {std::pair("week", "until Monday"), std::pair("day", "today")}) {
        const double used = thing[use][0].get<double>() + more, limit = thing[use][1];
        if (used + most > limit) return std::format("One run on {} can take {} minutes, and {} of {} are left {}", name, most, std::max(0.0, std::round((limit - used) * 10) / 10), limit, when);
    }
    return {};
}

TeamBorrower::Choice TeamBorrower::Choose(size_t pictures, size_t largestPicture) const {
    Choice best, off = {.pc = {}, .why = kNobodyLends};
    if (!IsInNetwork()) return off;
    std::optional<std::tuple<bool, uint64_t>> soonest;
    std::string whyNot, takesNot;
    for (const auto& [pc, lent] : m_lends) {
        if (!IsOn(pc)) {
            off.why = std::format("{}, which lends its 3D script to you, is off", NameOf(pc));
            continue;
        }
        if (!lent.isSaid) continue;
        if (const std::string why = WhyNotOn(pc, lent.thing, pictures); !why.empty()) {
            (std::ranges::contains(lent.thing["takes"], Json(pictures)) ? whyNot : takesNot) = why;
            continue;
        }
        const std::tuple now(lent.thing["forAway"].get<bool>(), lent.thing["before"].get<uint64_t>());
        if (!soonest || now < *soonest) soonest = now, best.pc = pc;
    }
    if (!soonest) return !whyNot.empty() ? Choice{{}, whyNot} : !takesNot.empty() ? Choice{{}, takesNot} : off;
    if (largestPicture > kLargestPicture) return {{}, std::format("The team takes pictures of at most {} MB", kLargestPicture >> 20)};
    return best;
}

std::string TeamBorrower::Ask(const std::string& name, const std::vector<Picture>& pictures, const std::string& words) {
    if (!IsInNetwork()) return kOff;
    if (std::ranges::contains(m_open, name, &Request::name)) return {};
    if (pictures.empty() && (words.empty() || words.size() > kLongestWords)) return std::format("The team takes words of at most {} bytes", kLongestWords);
    size_t largest = 0;
    for (const Picture& picture : pictures) {
        if (!IsPictureType(picture.type) || picture.bytes.empty()) return "The team takes pictures in PNG, JPEG and WebP";
        largest = std::max(largest, picture.bytes.size());
    }
    const Choice choice = Choose(pictures.size(), largest);
    if (!choice.why.empty()) return choice.why;
    Request request = {.name = name, .id = {}, .pc = choice.pc, .pcName = NameOf(choice.pc), .words = pictures.empty() ? words : "", .asked = Now(), .stage = pictures.empty() ? Request::Stage::Asks : Request::Stage::Hashes};
    if (!team::AddRandomHex(kIdSize / 2, request.id)) return "Windows gave no number for the request";
    return Keep(std::move(request), pictures);
}

Asked TeamBorrower::LookAt(const std::string& name) const {
    using State = Asked::State;
    if (m_place.empty()) return m_isLocked ? Asked{.state = State::Works, .progress = "The key of the network of the team cannot be opened now"} : Asked{.state = State::Failed, .why = kOff};
    const auto request = std::ranges::find(m_open, name, &Request::name);
    if (request == m_open.end()) return m_isAtRest ? Asked{.state = State::Failed, .why = kOff} : Asked();
    Asked asked = {.pc = request->pcName, .isNotMade = request->isNotMade, .model = request->model, .folder = FolderOf(*request)};
    if (request->stage == Request::Stage::Failed) return asked.state = State::Failed, asked.why = request->why, asked;
    if (request->stage != Request::Stage::Made) return asked.state = State::Works, asked.progress = ProgressOf(*request), asked;
    asked.state = State::Made;
    for (size_t i = 0; i < request->files.size(); ++i) asked.files.push_back({.path = FileOf(*request, i), .end = request->files[i].at("end"), .size = request->files[i].at("size")});
    return asked;
}

std::string TeamBorrower::ProgressOf(const Request& request) const {
    const std::string& pc = request.pcName;
    if (!IsOn(request.pc)) return std::format("{} is off. It goes on when it is back", pc);
    if (request.stage == Request::Stage::Fetches) return std::format("Its files are on their way from {}", pc);
    const std::string state = request.told.is_object() ? request.told.at("state").get<std::string>() : "";
    if (state == "brings") return std::format("Its pictures are on their way to {}", pc);
    if (IsOfService(request.kind) && (state == "runs" || state == "waits")) return std::format("{} makes it", pc);
    if (state == "runs") return std::format("On the card of {} for {:.0f} of at most {:.0f} minutes", pc, request.told["minutes"].get<double>(), request.told["most"].get<double>());
    if (state != "waits") return std::format("{} is asked", pc);
    return request.told["forAway"].get<bool>() ? std::format("Waits until the person at {} is away", pc) : std::format("In the queue of {}, {} before it", pc, request.told["before"].get<uint64_t>());
}

void TeamBorrower::KeepAsked(std::set<std::string> wanted) {
    const auto isWanted = [&](const Request& request) { return wanted.contains(request.name); };
    if (m_place.empty() || std::ranges::all_of(m_open, isWanted)) return;
    for (Request& request : m_open) {
        if (isWanted(request)) continue;
        Withdraw(request);
        if (!request.HasEnded() && request.stage != Request::Stage::Hashes) AddOver(request);
    }
    std::erase_if(m_open, [&](const Request& request) { return !isWanted(request); });
    m_toSweep = true;
    Write();
}

// ─── What the person of this PC does and sees ───────────────────────────────

Json TeamBorrower::Others() const {
    Json others = Json::array();
    for (const auto& [pc, lent] : m_lends) {
        const team::Members::Person* person = m_members.PersonOf(pc);
        if (!person) continue;
        Json other = lent.thing;
        other.erase("kind");
        other["id"] = pc, other["pc"] = NameOf(pc), other["person"] = person->id, other["name"] = person->name, other["isOn"] = lent.isSaid && IsOn(pc);
        others.push_back(std::move(other));
    }
    return others;
}

Json TeamBorrower::AskedNow() const {
    Json now = Json::array();
    for (const Request& request : m_open)
        if (!request.HasEnded()) now.push_back({{"id", request.id}, {"pc", request.pcName}, {"kind", request.kind}, {"asked", request.asked}, {"progress", ProgressOf(request)}});
    return now;
}

std::string TeamBorrower::Cancel(const std::string& id) {
    Request* request = Find(id);
    if (!request || request->HasEnded()) return "It has ended already";
    Fail(*request, "You ended it");
    return {};
}

void TeamBorrower::AskUses(const std::string& pc) {
    if (!IsInNetwork()) throw std::runtime_error(kNotReady);
    if (!m_members.PersonOf(pc)) throw std::runtime_error("This PC is not in the team");
    if (!IsOn(pc)) throw std::runtime_error(std::format("{} is off", NameOf(pc)));
    Lines& lines = m_lines[pc];
    if (!lines.CameSince(lines.askedAt) && SteadySeconds() - lines.askedAt < kUsesAgain) return; // the answer to the ask before is for this one too
    lines.askedAt = SteadySeconds(), lines.isOfServices = m_services.Has(pc);
    SayTo(pc, {{"say", "lend-uses"}});
    if (lines.isOfServices) SayTo(pc, {{"say", "lend-uses"}, {"of", "services"}});
}

std::optional<Json> TeamBorrower::UsesSince(const std::string& pc, double time) const {
    const auto found = m_lines.find(pc);
    if (found == m_lines.end() || !found->second.CameSince(time)) return {};
    Json uses = {{"lines", found->second.script.lines}, {"sums", Json::array()}};
    if (found->second.isOfServices) uses["services"] = {{"lines", found->second.services.lines}, {"sums", Json::array()}};
    return uses;
}

} // namespace next::lend
