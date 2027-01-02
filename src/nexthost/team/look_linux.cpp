#if !defined(_WIN32)

#include "nexthost/team/look.h"
#include "platform/files.h"
#include <algorithm>
#include <chrono>
#include <system_error>

namespace next::team {
namespace {
namespace fs = std::filesystem;

uint64_t FileTimeUnix(fs::file_time_type t) {
    using namespace std::chrono;
    const auto sctp = time_point_cast<seconds>(t - fs::file_time_type::clock::now() + system_clock::now());
    const auto val = sctp.time_since_epoch().count();
    return val > 0 ? static_cast<uint64_t>(val) : 0;
}

} // namespace

struct Look::Watch {};

Look::Look(Given given) : m_given(std::move(given)), m_watch(std::make_unique<Watch>()) {
    m_rules = m_given.rules;
    m_shownRules = m_rules;
    m_thread = std::thread([this] { Run(); });
}

Look::~Look() {
    {
        const std::scoped_lock lock(m_lock);
        m_isOver = true;
    }
    if (m_thread.joinable()) m_thread.join();
}

void Look::Run() {
    for (;;) {
        {
            const std::scoped_lock lock(m_lock);
            if (m_isOver) return;
        }
        LookAll();
        std::this_thread::sleep_for(std::chrono::seconds(2));
    }
}

bool Look::Begin() { return true; }
void Look::Listen(double) {}
void Look::ReadRules() {}

void Look::LookAll() {
    std::error_code ec;
    if (m_given.folder.empty() || !fs::is_directory(m_given.folder, ec)) return;
    ++m_looks;
    std::vector<std::string> toAsk;
    for (const auto& entry : fs::recursive_directory_iterator(m_given.folder, fs::directory_options::skip_permission_denied, ec)) {
        if (ec) break;
        std::error_code stEc;
        const fs::file_status st = fs::symlink_status(entry.path(), stEc);
        if (stEc || st.type() == fs::file_type::symlink || st.type() != fs::file_type::regular) continue;
        const fs::path rel = fs::relative(entry.path(), m_given.folder, stEc);
        if (stEc) continue;
        const std::string path = PathText(rel);
        const uint64_t size = entry.file_size(stEc);
        const uint64_t time = stEc ? 0 : FileTimeUnix(entry.last_write_time(stEc));
        auto& f = m_known[path];
        if (f.size != size || f.time != time || f.look == 0) {
            f.size = size;
            f.time = time;
            f.look = m_looks;
            toAsk.push_back(path);
        } else {
            f.look = m_looks;
        }
    }
    {
        const std::scoped_lock lock(m_lock);
        for (const auto& p : toAsk) {
            if (!m_hashing.contains(p) && !std::ranges::contains(m_toHash, p)) m_toHash.push_back(p);
        }
        m_shown.isBusy = false;
        m_shown.files = m_known.size();
    }
    if (!toAsk.empty() && m_given.wake) m_given.wake();
}

void Look::Visit(const std::string&, AssetRules::Named, double) {}
void Look::TakePut() {}
void Look::LookAtTouched() {}
void Look::LookAtFile(const std::string&, uint64_t, uint64_t, double) {}
void Look::TakeHashes() {}
bool Look::IsThere() {
    std::error_code ec;
    return !m_given.folder.empty() && fs::is_directory(m_given.folder, ec);
}
void Look::TellGone(const std::vector<std::string>&, double) {}
void Look::Say(Seen seen) {
    const std::scoped_lock lock(m_lock);
    m_seen.push_back(std::move(seen));
}
void Look::Touched(const std::string&, double, bool) {}
Look::Is Look::Find(const std::string& path, uint64_t& size, uint64_t& time) const {
    std::error_code ec;
    const fs::path full = Full(path);
    const fs::file_status st = fs::symlink_status(full, ec);
    if (ec || st.type() == fs::file_type::not_found) return Is::kGone;
    if (st.type() == fs::file_type::symlink) return Is::kLink;
    if (st.type() == fs::file_type::directory) return Is::kFolder;
    if (st.type() == fs::file_type::regular) {
        size = fs::file_size(full, ec);
        time = ec ? 0 : FileTimeUnix(fs::last_write_time(full, ec));
        return Is::kFile;
    }
    return Is::kUnknown;
}
bool Look::MayOffer(const std::string&) { return true; }
AssetRules::Named Look::NamedOf(const std::string&) const { return {}; }
fs::path Look::PathFromText(const std::string& path) { return PathFrom(path); }
void Look::Load() {}
void Look::Keep() {}
void Look::SetAbout() {}

std::vector<Look::Seen> Look::Take(size_t most) {
    const std::scoped_lock lock(m_lock);
    const size_t n = std::min(most, m_seen.size());
    std::vector<Seen> out(m_seen.begin(), m_seen.begin() + static_cast<ptrdiff_t>(n));
    m_seen.erase(m_seen.begin(), m_seen.begin() + static_cast<ptrdiff_t>(n));
    return out;
}

std::vector<std::string> Look::ToHash(size_t most) {
    const std::scoped_lock lock(m_lock);
    const size_t n = std::min(most, m_toHash.size());
    std::vector<std::string> out(m_toHash.begin(), m_toHash.begin() + static_cast<ptrdiff_t>(n));
    m_toHash.erase(m_toHash.begin(), m_toHash.begin() + static_cast<ptrdiff_t>(n));
    for (const auto& p : out) m_hashing.insert(p);
    return out;
}

size_t Look::Hashing() const {
    const std::scoped_lock lock(m_lock);
    return m_hashing.size();
}

bool Look::TakeHash(const std::string& path, const std::string& id) {
    const std::scoped_lock lock(m_lock);
    if (m_hashing.erase(path) == 0) return false;
    if (!id.empty()) m_seen.push_back({.path = path, .id = id});
    return true;
}

void Look::HasFallen() {
    const std::scoped_lock lock(m_lock);
    for (const auto& p : m_hashing) m_toHash.push_back(p);
    m_hashing.clear();
}

void Look::IsPut(std::string path) {
    const std::scoped_lock lock(m_lock);
    m_put.push_back(std::move(path));
}

std::shared_ptr<const AssetRules> Look::Rules() const {
    const std::scoped_lock lock(m_lock);
    return m_shownRules;
}

Json Look::About() const {
    const std::scoped_lock lock(m_lock);
    return {{"isBusy", m_shown.isBusy}, {"files", m_shown.files}, {"refused", m_shown.refused}, {"why", m_shown.why}, {"problem", m_shown.problem}};
}

} // namespace next::team

#endif
