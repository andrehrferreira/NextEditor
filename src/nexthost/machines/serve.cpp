#include "nexthost/machines/serve.h"
#include "nexthost/lend/checks.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include <algorithm>
#include <format>
#include <limits>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace next::machines {
namespace {

namespace fs = std::filesystem;

constexpr const char* kFile = "serve.json";
constexpr size_t kPcIdSize = 64;
constexpr double kWriteAgain = 5;

Json WordOf(bool isOn, bool forAgents, bool isPaused) { return {{"say", "may-run"}, {"on", isOn}, {"agents", forAgents}, {"paused", isPaused}}; }

} // namespace

// ─── The round ──────────────────────────────────────────────────────────────

void Server::Update(HostBase& host) {
    if (!m_store.IsSettled()) return;
    m_diesAt = host.Team().diesAt;
    if (m_place != m_store.Place()) Read(host);
    TakeOut();
    if (m_isUnwritten && SteadySeconds() >= m_writesAt) TakeAway(m_kept);
    if (m_link.Now() == team::Link::State::On && m_members.Me()) Tell();
}

void Server::Rest() { m_place.clear(), m_kept = {}, m_told.clear(), m_isUnwritten = false; }

void Server::HasFallen() {
    for (auto& [pc, told] : m_told) told = Json();
}

void Server::SetOn(const std::string& pc) {
    if (const auto told = m_told.find(pc); told != m_told.end()) told->second = Json();
}

void Server::TakeOut() {
    if (!m_members.Me()) return; // the list is not here yet
    Kept kept = m_kept;
    if (std::erase_if(kept.marks, [&](const auto& each) { return !MarkOf(each.first); })) TakeAway(std::move(kept));
}

void Server::Tell() {
    for (const auto& [pc, mark] : m_kept.marks)
        if (MarkOf(pc) && IsOn(pc)) m_told.try_emplace(pc);
    std::erase_if(m_told, [&](auto& each) {
        auto& [pc, told] = each;
        if (!MineOf(pc)) return true; // nothing is said to somebody else, also not that a mark ended
        if (!IsOn(pc)) return false;
        const Marked* mark = MarkOf(pc);
        Json word = mark ? WordOf(true, mark->forAgents, m_kept.isPaused) : WordOf(false, false, false);
        if (told != word) told = word, m_link.Say({{"do", "send"}, {"to", pc}, {"line", std::move(word)}});
        return !mark;
    });
}

bool Server::IsOn(const std::string& pc) const {
    const auto found = m_members.Ways().find(pc);
    return found != m_members.Ways().end() && found->second.IsOn();
}

// ─── Who may ────────────────────────────────────────────────────────────────

May Server::MayRun(const std::string& pc, By by) const {
    const Marked* mark = MarkOf(pc);
    if (!mark) return May::Nothing;
    if (by != By::Person && !mark->forAgents) return May::NotAgents;
    return m_kept.isPaused ? May::Paused : May::Run;
}

const team::Members::Pc* Server::MineOf(const std::string& pc) const {
    const team::Members::Person* me = m_members.Me();
    if (!me || m_members.PersonOf(pc) != me) return nullptr;
    return &*std::ranges::find(me->pcs, pc, &team::Members::Pc::id);
}

const Server::Marked* Server::MarkOf(const std::string& pc) const {
    const auto mark = m_kept.marks.find(pc);
    if (mark == m_kept.marks.end()) return nullptr;
    const team::Members::Pc* mine = MineOf(pc);
    return mine && mine->number == mark->second.number && m_members.Me()->id == mark->second.person ? &mark->second : nullptr;
}

// ─── What the person does and sees ──────────────────────────────────────────

std::string Server::Mark(const std::string& pc, bool isOn, bool forAgents) {
    if (m_place.empty() || !m_members.Me()) return "The network is not ready yet. Try again in a moment";
    Kept kept = m_kept;
    if (!isOn) return kept.marks.erase(pc) ? TakeAway(std::move(kept)) : "";
    const team::Members::Pc* mine = MineOf(pc);
    if (!mine) return "That PC is not one of yours";
    const Marked* before = MarkOf(pc);
    const bool isLess = before && before->forAgents && !forAgents, isSame = before && before->forAgents == forAgents;
    if (isSame) return "";
    kept.marks.insert_or_assign(pc, Marked{m_members.Me()->id, mine->number, forAgents});
    return isLess ? TakeAway(std::move(kept)) : Give(std::move(kept));
}

std::string Server::Pause(bool isPaused) {
    if (m_place.empty()) return "The network is not ready yet. Try again in a moment";
    if (isPaused == m_kept.isPaused) return "";
    Kept kept = m_kept;
    kept.isPaused = isPaused;
    return isPaused ? TakeAway(std::move(kept)) : Give(std::move(kept));
}

Json Server::Board(const std::string& myPc) const {
    Json pcs = Json::array();
    if (const team::Members::Person* me = m_members.Me())
        for (const team::Members::Pc& pc : me->pcs)
            if (pc.id != myPc) pcs.push_back({{"id", pc.id}, {"pc", pc.name}, {"isOn", IsOn(pc.id)}, {"mayRun", MayRun(pc.id, By::Person) != May::Nothing}, {"agents", MarkOf(pc.id) && MarkOf(pc.id)->forAgents}});
    return {{"paused", m_kept.isPaused}, {"pcs", pcs}};
}

// ─── The disk ───────────────────────────────────────────────────────────────

void Server::Read(HostBase& host) {
    Rest();
    m_place = m_store.Place();
    std::error_code problem;
    if (!fs::exists(m_place / kFile, problem)) return;
    try {
        m_kept = KeptFrom(Json::parse(ReadFile(m_place / kFile)));
    } catch (const std::exception& wrong) {
        host.Log(LogLevel::Warning, "team", std::format("No other PC may run commands here, because {} cannot be read: {}", kFile, wrong.what()));
    }
}

Server::Kept Server::KeptFrom(const Json& json) {
    const auto check = [](bool isRight) {
        if (!isRight) throw std::runtime_error("it is not as the editor writes it");
    };
    check(lend::HasOnly(json, {"paused", "marks"}) && json["paused"].is_boolean() && json["marks"].is_object());
    Kept kept{.isPaused = json["paused"], .marks = {}};
    for (const auto& [pc, mark] : json["marks"].items()) {
        check(lend::IsHex(pc, kPcIdSize) && lend::HasOnly(mark, {"person", "number", "agents"}));
        check(mark["person"].is_string() && lend::IsCount(mark["number"], std::numeric_limits<uint32_t>::max()) && mark["agents"].is_boolean());
        kept.marks[pc] = {mark["person"], mark["number"], mark["agents"]};
    }
    return kept;
}

std::string Server::Write(const Kept& kept) const {
    Json marks = Json::object();
    for (const auto& [pc, mark] : kept.marks) marks[pc] = {{"person", mark.person}, {"number", mark.number}, {"agents", mark.forAgents}};
    Dies("serve-write");
    std::string wrong = WriteWhole(m_place / kFile, Json{{"paused", kept.isPaused}, {"marks", marks}}.dump(1));
    Dies("serve-written");
    return wrong;
}

std::string Server::Give(Kept kept) {
    if (const std::string wrong = Write(kept); !wrong.empty()) return "It could not be written, so nothing changed: " + wrong;
    m_kept = std::move(kept), m_isUnwritten = false;
    return {};
}

std::string Server::TakeAway(Kept kept) {
    m_kept = std::move(kept);
    const std::string wrong = Write(m_kept);
    m_isUnwritten = !wrong.empty(), m_writesAt = SteadySeconds() + kWriteAgain;
    return wrong.empty() ? "" : "It counts from now on, but it could not be written and is tried again. Leave the editor open until then: " + wrong;
}

void Server::Dies(const char* step) const {
#ifdef _WIN32
    if (m_diesAt == step) TerminateProcess(GetCurrentProcess(), 9);
#else
    if (m_diesAt == step) _exit(9);
#endif
}

} // namespace next::machines
