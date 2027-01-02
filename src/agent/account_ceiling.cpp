#include "agent/account_ceiling.h"
#include "platform/files.h"
#include "platform/json_text.h"
#include <algorithm>
#include <optional>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kFile = "account-ceilings.json";
constexpr double kLookEvery = 1;
/// Milliseconds that a change of the person waits for another window that writes.
constexpr unsigned long kLongestWait = 2000;

fs::file_time_type StampOf(const fs::path& file) {
    std::error_code problem;
    const fs::file_time_type stamp = fs::last_write_time(file, problem);
    return problem ? fs::file_time_type{} : stamp;
}

/// Nothing when the file is not there or is not whole.
std::optional<std::map<std::string, AccountCeilings::Entry, std::less<>>> ReadEntries(const fs::path& file) {
    const Json all = Json::parse(ReadFile(file), nullptr, false);
    if (!all.is_object()) return std::nullopt;
    std::map<std::string, AccountCeilings::Entry, std::less<>> entries;
    for (const auto& [key, each] : all.items()) {
        AccountCeilings::Entry entry{std::clamp(static_cast<int>(NumberOf(each, "most", kNoCeiling)), 1, kNoCeiling), static_cast<int64_t>(NumberOf(each, "since")), {}, static_cast<int64_t>(NumberOf(each, "read"))};
        for (const Json& limit : PartOf(each, "limits")) entry.limits.push_back({TextOf(limit, "kind"), NumberOf(limit, "used"), static_cast<int64_t>(NumberOf(limit, "returns"))});
        if (entry.most < kNoCeiling) entries.emplace(key, std::move(entry));
    }
    return entries;
}

} // namespace

void AccountCeilings::Open(const fs::path& store) {
    m_file = store.empty() ? fs::path() : store / kFile;
    m_entries.clear(), m_seen = {}, m_nextLook = 0;
    Update(0);
}

void AccountCeilings::Update(double now) {
    if (m_file.empty() || now < m_nextLook) return;
    m_nextLook = now + kLookEvery;
    const fs::file_time_type stamp = StampOf(m_file);
    if (stamp == m_seen) return;
    const FileTurn turn(m_file, 0); // nobody puts another file in its place meanwhile
    if (!turn.IsMine()) return;
    if (std::optional<Entries> entries = ReadEntries(m_file)) m_entries = std::move(*entries), m_seen = StampOf(m_file);
    // A file that is gone or broken takes no ceiling away: what this window knows stays, and the next reading writes it again.
}

const AccountCeilings::Entry* AccountCeilings::Find(std::string_view key) const {
    const auto found = m_entries.find(key);
    return found == m_entries.end() ? nullptr : &found->second;
}

int AccountCeilings::Of(std::string_view key) const {
    const Entry* entry = Find(key);
    return entry ? entry->most : kNoCeiling;
}

std::string AccountCeilings::Set(const std::string& key, int percent, const std::vector<AccountLimit>& limits, int64_t read) {
    const Entry* before = Find(key);
    Entry entry{std::clamp(percent, 1, kNoCeiling), before ? before->since : 0, limits, read};
    const bool holds = CeilingUntil(limits, entry.most, "", Now()) > 0;
    entry.since = !holds ? 0 : entry.since ? entry.since : Now();
    return Write(key, entry, kLongestWait) ? "" : "The ceiling was not saved, because the file of the editor could not be written. Try again";
}

void AccountCeilings::Tell(const std::string& key, const std::vector<AccountLimit>& limits, int64_t read) {
    const Entry* before = Find(key);
    if (!before || before->read >= read) return;
    Entry entry{before->most, before->since, limits, read};
    entry.since = !CeilingUntil(limits, entry.most, "", Now()) ? 0 : entry.since ? entry.since : read;
    Write(key, entry, 0); // when another window writes, the next second does it
}

bool AccountCeilings::Write(const std::string& key, const Entry& entry, unsigned long wait) {
    const auto put = [&](Entries& entries) {
        if (entry.most < kNoCeiling) entries[key] = entry;
        else entries.erase(key);
    };
    if (m_file.empty()) return put(m_entries), true;
    const FileTurn turn(m_file, wait);
    if (!turn.IsMine()) return false;
    Entries entries = ReadEntries(m_file).value_or(m_entries);
    // A reading never changes what the person chose in another window since this one looked.
    if (const auto there = entries.find(key); !wait && (there == entries.end() ? StampOf(m_file) != fs::file_time_type{} : there->second.most != entry.most || there->second.read >= entry.read)) return false;
    put(entries);
    Json all = Json::object();
    for (const auto& [name, each] : entries) {
        Json limits = Json::array();
        for (const AccountLimit& limit : each.limits) limits.push_back({{"kind", limit.kind}, {"used", limit.used}, {"returns", limit.returns}});
        all[name] = {{"most", each.most}, {"since", each.since}, {"read", each.read}, {"limits", std::move(limits)}};
    }
    if (!WriteWhole(m_file, JsonText(all)).empty()) return false;
    m_entries = std::move(entries), m_seen = StampOf(m_file);
    return true;
}

} // namespace next
