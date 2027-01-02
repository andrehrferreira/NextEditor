#include "nexthost/team/look.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include <algorithm>
#include <cmath>
#include <windows.h>

namespace next::team {
namespace {

namespace fs = std::filesystem;

/// After a folder that Windows did not show, or on a disk that tells no changes.
constexpr double kAgainAfter = 60, kAfterMissed = 2, kBetweenSaves = 1, kWaitsForFolder = 5;
constexpr uint64_t kSecond = 10'000'000, k1970 = 11'644'473'600;

uint64_t Whole(DWORD high, DWORD low) { return uint64_t{high} << 32 | low; }

uint64_t NowOfWindows() {
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    return Whole(now.dwHighDateTime, now.dwLowDateTime);
}

/// False for a name that is no whole text, which no record can have.
bool TextOf(std::wstring_view name, std::string& text) {
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), nullptr, 0, nullptr, nullptr);
    text.assign(static_cast<size_t>(std::max(size, 0)), 0);
    if (size > 0) WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name.data(), static_cast<int>(name.size()), text.data(), size, nullptr, nullptr);
    std::ranges::replace(text, '\\', '/');
    return size > 0;
}

bool IsGone(DWORD problem) { return problem == ERROR_FILE_NOT_FOUND || problem == ERROR_PATH_NOT_FOUND; }
/// Files that a cloud keeps have the same mark with another tag, and lead nowhere else.
bool IsLink(const WIN32_FIND_DATAW& found) { return (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && IsReparseTagNameSurrogate(found.dwReserved0); }

HANDLE OpenFolder(const fs::path& folder) {
    return CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
}

/// Who may not write while this handle is open could not save, so it is open for no longer than this look.
bool IsWritten(const fs::path& file) {
    const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(handle);
    return false;
}

bool IsBelow(const std::string& path, const std::string& folder) { return folder.empty() || (path.size() > folder.size() && path[folder.size()] == '/' && path.starts_with(folder)); }

} // namespace

/// The folder, which Windows tells the changes of.
struct Look::Watch {
    HANDLE folder = INVALID_HANDLE_VALUE;
    HANDLE changed = CreateEventW(nullptr, TRUE, FALSE, nullptr), called = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    OVERLAPPED work = {};
    std::vector<DWORD> bytes = std::vector<DWORD>(16 * 1024); // 64 KB, as no disk of a network gives more
    bool isWaiting = false;

    ~Watch() {
        Close();
        CloseHandle(changed), CloseHandle(called);
    }
    void Ask() {
        work = {}, work.hEvent = changed;
        constexpr DWORD kWhat = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE;
        isWaiting = ReadDirectoryChangesW(folder, bytes.data(), static_cast<DWORD>(bytes.size() * sizeof(DWORD)), TRUE, kWhat, nullptr, &work, nullptr) != FALSE;
    }
    void Close() {
        if (folder == INVALID_HANDLE_VALUE) return;
        DWORD size = 0;
        if (std::exchange(isWaiting, false) && (CancelIoEx(folder, &work) || GetLastError() == ERROR_NOT_FOUND)) GetOverlappedResult(folder, &work, &size, TRUE); // it writes to `bytes` until then
        CloseHandle(std::exchange(folder, INVALID_HANDLE_VALUE));
    }
};

Look::Look(Given given) : m_given(std::move(given)), m_watch(std::make_unique<Watch>()), m_thread([this] { Run(); }) {}

Look::~Look() {
    {
        const std::lock_guard lock(m_lock);
        m_isOver = true;
    }
    SetEvent(m_watch->called);
    // A disk of a network that is away holds a call for long
    const HANDLE thread = m_thread.native_handle();
    while (WaitForSingleObject(thread, 50) == WAIT_TIMEOUT) CancelSynchronousIo(thread);
    m_thread.join();
}

// ─── For the thread of the host ─────────────────────────────────────────────

std::vector<Look::Seen> Look::Take(size_t most) {
    const std::lock_guard lock(m_lock);
    const auto end = m_seen.begin() + static_cast<std::ptrdiff_t>(std::min(most, m_seen.size()));
    std::vector<Seen> taken(std::make_move_iterator(m_seen.begin()), std::make_move_iterator(end));
    m_seen.erase(m_seen.begin(), end);
    return taken;
}

std::vector<std::string> Look::ToHash(size_t most) {
    const std::lock_guard lock(m_lock);
    std::vector<std::string> paths;
    for (; paths.size() < most && !m_toHash.empty(); m_toHash.pop_back()) m_hashing.insert(paths.emplace_back(std::move(m_toHash.back())));
    return paths;
}

size_t Look::Hashing() const {
    const std::lock_guard lock(m_lock);
    return m_hashing.size();
}

bool Look::TakeHash(const std::string& path, const std::string& id) {
    const std::lock_guard lock(m_lock);
    if (!m_hashing.erase(path)) return false;
    m_hashed.emplace_back(path, id);
    SetEvent(m_watch->called);
    return true;
}

void Look::HasFallen() {
    const std::lock_guard lock(m_lock);
    for (const std::string& path : std::exchange(m_hashing, {})) m_toHash.push_back(path);
}

void Look::IsPut(std::string path) {
    const std::lock_guard lock(m_lock);
    m_put.push_back(std::move(path));
    SetEvent(m_watch->called);
}

std::shared_ptr<const AssetRules> Look::Rules() const {
    const std::lock_guard lock(m_lock);
    return m_shownRules;
}

Json Look::About() const {
    const std::lock_guard lock(m_lock);
    return {{"isBusy", m_shown.isBusy || !m_toHash.empty() || !m_hashing.empty() || !m_hashed.empty() || !m_put.empty() || !m_seen.empty()}, {"files", m_shown.files}, {"refused", m_shown.refused}, {"why", m_shown.why}, {"problem", m_shown.problem}};
}

// ─── Its own thread ─────────────────────────────────────────────────────────

fs::path Look::PathFromText(const std::string& path) { return PathFrom(path); }

void Look::SetAbout() {
    m_about.files = m_known.size();
    m_about.isBusy = m_looksAgain || m_hasMissed || !m_touched.empty() || !m_waits.empty();
    m_about.refused = m_refused.size(), m_about.why = m_refused.empty() ? "" : m_refused.begin()->first + ": " + m_refused.begin()->second;
    const std::lock_guard lock(m_lock);
    m_shown = m_about, m_shownRules = m_rules;
}

void Look::Run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    Load();
    const auto isOver = [this] {
        const std::lock_guard lock(m_lock);
        return m_isOver;
    };
    while (!isOver()) {
        if (m_watch->folder == INVALID_HANDLE_VALUE && !Begin()) {
            m_about.problem = "The folder of the project is not there";
            SetAbout();
            WaitForSingleObject(m_watch->called, static_cast<DWORD>(std::min(kWaitsForFolder, m_given.rest) * 1000));
            continue;
        }
        if (m_looksAgain || (m_againAt && SteadySeconds() > m_againAt)) LookAll();
        if (!IsThere()) continue; // nobody tells that the folder has another name or another place now
        TakeHashes();
        TakePut();
        LookAtTouched();
        Keep();
        SetAbout();
        double wait = m_given.rest;
        for (const double at : {m_againAt, m_touchedAt, m_isUnkept ? m_keptAt + std::max(kBetweenSaves, 10 * m_keepTook) : 0})
            if (at) wait = std::min(wait, at - SteadySeconds());
        if (!m_looksAgain) Listen(std::max(wait, 0.01));
    }
}

bool Look::Begin() {
    m_watch->folder = OpenFolder(m_given.folder);
    if (m_watch->folder == INVALID_HANDLE_VALUE) return false;
    m_watch->Ask(); // before the look, so that nothing is missed between the two
    m_looksAgain = m_isFirst = true, m_about.problem.clear(); // nobody knows since when it is as it is now
    return true;
}

void Look::Listen(double seconds) {
    if (m_watch->folder == INVALID_HANDLE_VALUE) return;
    const HANDLE events[] = {m_watch->called, m_watch->changed};
    const DWORD which = WaitForMultipleObjects(m_watch->isWaiting ? 2 : 1, events, FALSE, static_cast<DWORD>(std::ceil(seconds * 1000)));
    if (!seconds && which == WAIT_OBJECT_0) SetEvent(m_watch->called); // in the middle of a look: for later
    if (!m_watch->isWaiting || WaitForSingleObject(m_watch->changed, 0) != WAIT_OBJECT_0) return;
    DWORD size = 0;
    m_watch->isWaiting = false;
    if (!GetOverlappedResult(m_watch->folder, &m_watch->work, &size, FALSE)) {
        if (GetLastError() != ERROR_NOTIFY_ENUM_DIR) return m_watch->Close(); // the folder is away
        size = 0;
    }
    const double now = SteadySeconds();
    if (!size) { // there were more changes than Windows could keep, and there may be many more of them
        const double at = now + std::min(m_given.rest, kAfterMissed);
        m_hasMissed = true, m_againAt = m_againAt ? std::min(m_againAt, at) : at;
    }
    for (const char* at = reinterpret_cast<const char*>(m_watch->bytes.data()); size;) {
        const auto& each = *reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(at);
        if (std::string path; TextOf({each.FileName, each.FileNameLength / sizeof(wchar_t)}, path)) Touched(path, now, each.Action != FILE_ACTION_MODIFIED);
        if (!each.NextEntryOffset) break;
        at += each.NextEntryOffset;
    }
    m_watch->Ask();
}

void Look::Touched(const std::string& path, double last, bool isOther) {
    if (path == ".git" || (path.starts_with('.') && path.contains('/'))) return; // it changes all the time
    Touch& touch = m_touched[path];
    if (!touch.first) touch.first = last;
    touch.last = last, touch.isOther |= isOther;
    const double at = last + m_given.rest;
    m_touchedAt = m_touchedAt ? std::min(m_touchedAt, at) : at;
}

bool Look::IsThere() {
    if (m_watch->folder == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION watched = {}, there = {};
    const HANDLE folder = OpenFolder(m_given.folder);
    const bool isSame = folder != INVALID_HANDLE_VALUE && GetFileInformationByHandle(folder, &there) && GetFileInformationByHandle(m_watch->folder, &watched) && there.dwVolumeSerialNumber == watched.dwVolumeSerialNumber && there.nFileIndexHigh == watched.nFileIndexHigh && there.nFileIndexLow == watched.nFileIndexLow;
    if (folder != INVALID_HANDLE_VALUE) CloseHandle(folder);
    if (!isSame) m_watch->Close();
    return isSame;
}

void Look::ReadRules() {
    if (m_given.rules) return void(m_rules = m_given.rules);
    std::error_code problem;
    const fs::path file = m_given.folder / ".gitignore";
    const std::string text = ReadFile(file);
    if (const auto size = fs::file_size(file, problem); !problem && size != text.size()) m_againAt = SteadySeconds() + m_given.rest; // another program holds it
    m_rules = std::make_shared<const AssetRules>(text);
    m_about.problem = m_rules->IsThere() ? "" : ".gitignore does not say which files are assets";
}

void Look::LookAll() {
    m_looksAgain = m_hasMissed = false, m_againAt = 0, ++m_looks;
    m_refused.clear(), m_unread.clear();
    ReadRules();
    SetAbout();
    if (!m_rules->IsThere()) return;
    // What changed while nobody looked can have been so for long, and only changes that Windows lost are of now
    const double at = m_isFirst ? 0 : SteadySeconds();
    if (!m_watch->isWaiting) m_againAt = SteadySeconds() + kAgainAfter;
    Visit("", {}, at);
    Listen(0);
    std::vector<std::string> gone;
    for (auto known = m_known.begin(); known != m_known.end();) {
        const std::string& path = known->first;
        uint64_t size = 0, time = 0;
        if (known->second.look == m_looks || m_touched.contains(path) || std::ranges::any_of(m_unread, [&](const std::string& folder) { return IsBelow(path, folder); })) {
            ++known;
        } else if (!m_rules->IsAsset(path)) {
            known = m_known.erase(known), m_isUnkept = true; // it is there, and no asset any more
        } else {
            if (Find(path, size, time) == Is::kGone) gone.push_back(path);
            ++known;
        }
    }
    {
        const std::lock_guard lock(m_lock);
        if (m_isOver) return;
    }
    if (!IsThere()) return;
    TellGone(gone, at);
    m_isFirst = false;
}

AssetRules::Named Look::NamedOf(const std::string& folder) const {
    AssetRules::Named named;
    for (size_t end = 0; end < folder.size();) {
        end = std::min(folder.find('/', end + 1), folder.size());
        named = m_rules->Look(named, std::string_view(folder).substr(0, end), true);
    }
    return named;
}

void Look::Visit(const std::string& start, AssetRules::Named named, double at) {
    std::vector<std::pair<std::string, AssetRules::Named>> folders = {{start, named}};
    while (!folders.empty()) {
        const auto [folder, of] = std::move(folders.back());
        folders.pop_back();
        Listen(0); // Windows keeps only some changes
        {
            const std::lock_guard lock(m_lock);
            if (m_isOver) return;
        }
        WIN32_FIND_DATAW found;
        const HANDLE search = FindFirstFileExW((Full(folder) / "*").c_str(), FindExInfoBasic, &found, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        bool hasMore = search != INVALID_HANDLE_VALUE;
        for (; hasMore; hasMore = FindNextFileW(search, &found)) {
            std::string path;
            if (!TextOf(found.cFileName, path) || path == "." || path == ".." || IsLink(found)) continue;
            const bool isFolder = found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
            if (isFolder && path.starts_with('.')) continue;
            if (!folder.empty()) path.insert(0, folder + "/");
            const AssetRules::Named each = m_rules->Look(of, path, isFolder);
            if (isFolder) {
                if (!each.byOthers && m_rules->MayHold(path) && path.size() < 3 * kMostLetters) folders.emplace_back(std::move(path), each);
            } else if (each.IsAsset()) LookAtFile(path, Whole(found.nFileSizeHigh, found.nFileSizeLow), Whole(found.ftLastWriteTime.dwHighDateTime, found.ftLastWriteTime.dwLowDateTime), at);
        }
        const DWORD problem = GetLastError();
        if (search != INVALID_HANDLE_VALUE) FindClose(search);
        if (problem != ERROR_NO_MORE_FILES && !IsGone(problem)) m_unread.push_back(folder), m_againAt = SteadySeconds() + kAgainAfter;
    }
}

Look::Is Look::Find(const std::string& path, uint64_t& size, uint64_t& time) const {
    WIN32_FIND_DATAW found;
    const HANDLE search = FindFirstFileW(Full(path).c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return IsGone(GetLastError()) ? Is::kGone : Is::kUnknown;
    FindClose(search);
    std::string name;
    if (!TextOf(found.cFileName, name) || name != path.substr(path.rfind('/') + 1)) return Is::kGone; // it has other large and small letters now
    size = Whole(found.nFileSizeHigh, found.nFileSizeLow), time = Whole(found.ftLastWriteTime.dwHighDateTime, found.ftLastWriteTime.dwLowDateTime);
    return IsLink(found) ? Is::kLink : found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? Is::kFolder : Is::kFile;
}

bool Look::MayOffer(const std::string& path) {
    const std::string why = RefusedHere(path, {m_given.folder, [](const std::string&) { return true; }, m_given.kinds});
    if (!why.empty()) m_refused[path] = why;
    return why.empty();
}

void Look::LookAtFile(const std::string& path, uint64_t size, uint64_t time, double at) {
    if (!MayOffer(path)) return void(m_known.erase(path));
    if (const auto known = m_known.find(path); known != m_known.end()) {
        File& file = known->second;
        file.look = m_looks;
        if (!file.id.empty() && file.size == size && file.time == time) {
            // The state may have been lost, or the host fell before it was written
            if (m_isFirst) Say({.path = path, .id = file.id, .size = size, .time = static_cast<int64_t>(time / kSecond - k1970)});
            return;
        }
    }
    const std::string full = PathText(Full(path));
    if (m_waits.contains(full) || m_touched.contains(path)) return; // it is looked at again when that is over
    const double now = SteadySeconds(), age = (static_cast<double>(NowOfWindows()) - static_cast<double>(time)) / kSecond;
    if (age >= 0 && age < m_given.rest) return Touched(path, now - age, false);
    if (IsWritten(Full(path))) return Touched(path, now, false);
    m_waits[full] = {.path = path, .size = size, .time = time, .at = at};
    bool isFirst = false;
    {
        const std::lock_guard lock(m_lock);
        isFirst = m_toHash.empty();
        m_toHash.push_back(full);
    }
    if (isFirst) m_given.wake();
}

void Look::TakeHashes() {
    std::vector<std::pair<std::string, std::string>> hashed;
    {
        const std::lock_guard lock(m_lock);
        hashed.swap(m_hashed);
    }
    for (const auto& [full, id] : hashed) {
        const auto waits = m_waits.find(full);
        if (waits == m_waits.end()) continue;
        const Ask ask = std::move(waits->second);
        m_waits.erase(waits);
        uint64_t size = 0, time = 0;
        const Is is = Find(ask.path, size, time);
        if (is == Is::kGone || m_touched.contains(ask.path)) continue; // the folder says so too
        if (is != Is::kFile || id.empty() || size != ask.size || time != ask.time) {
            Touched(ask.path, SteadySeconds(), false);
            continue;
        }
        const bool isNew = !m_known.contains(ask.path);
        m_known[ask.path] = {.size = size, .time = time, .id = id, .look = m_looks};
        m_isUnkept = true;
        Say({.path = ask.path, .id = id, .size = size, .time = static_cast<int64_t>(time / kSecond - k1970), .at = ask.at, .isNew = isNew});
    }
}

void Look::TakePut() {
    std::vector<std::string> put;
    {
        const std::lock_guard lock(m_lock);
        put.swap(m_put);
    }
    // The folder may have said already that it came and went, when nobody knew it
    for (const std::string& path : put)
        if (m_known.try_emplace(path).second) Touched(path, SteadySeconds(), false);
}

void Look::LookAtTouched() {
    const double now = SteadySeconds();
    if (!m_touchedAt || now < m_touchedAt || m_looksAgain || !IsThere()) return;
    std::vector<std::pair<std::string, Touch>> rested;
    m_touchedAt = 0;
    for (auto each = m_touched.begin(); each != m_touched.end();) {
        const double at = each->second.last + m_given.rest;
        if (at <= now) {
            rested.emplace_back(*each);
            each = m_touched.erase(each);
        } else {
            m_touchedAt = m_touchedAt ? std::min(m_touchedAt, at) : at;
            ++each;
        }
    }
    if (std::ranges::any_of(rested, [](const auto& each) { return FoldedPath(each.first) == ".GITIGNORE"; })) {
        for (auto& [path, touch] : rested)
            if (FoldedPath(path) != ".GITIGNORE") m_touched[path] = touch;
        if (!m_touched.empty()) m_touchedAt = now;
        m_looksAgain = true;
        return;
    }
    if (!m_rules || !m_rules->IsThere()) return;
    std::vector<std::pair<std::string, double>> gone;
    for (const auto& [path, touch] : rested) {
        uint64_t size = 0, time = 0;
        const size_t slash = path.rfind('/');
        const std::string folder = slash == std::string::npos ? "" : path.substr(0, slash);
        switch (Find(path, size, time)) {
        case Is::kGone:
            std::erase_if(m_refused, [&](const auto& each) { return each.first == path || IsBelow(each.first, path); });
            if (m_known.contains(path)) gone.emplace_back(path, touch.first);
            for (auto known = m_known.lower_bound(path + "/"); known != m_known.end() && IsBelow(known->first, path); ++known) gone.emplace_back(known->first, touch.first);
            break;
        case Is::kFile:
            if (!m_rules->IsAsset(path)) m_known.erase(path);
            else if (!folder.contains("/.")) LookAtFile(path, size, time, touch.first);
            break;
        case Is::kFolder:
            if (const AssetRules::Named named = NamedOf(path); touch.isOther && !named.byOthers && m_rules->MayHold(path) && !path.starts_with('.') && !path.contains("/.")) Visit(path, named, touch.first);
            break;
        case Is::kUnknown: Touched(path, now, touch.isOther), m_touched[path].first = touch.first; break; // it may have gone then
        case Is::kLink: break;
        }
    }
    if (gone.empty()) return;
    if (!IsThere()) return; // all of them are still known, and the next look at all says what is gone
    for (const auto& [path, at] : gone) TellGone({path}, at);
}

void Look::TellGone(const std::vector<std::string>& paths, double at) {
    for (const std::string& path : paths) {
        if (!m_known.erase(path)) continue;
        m_isUnkept = true;
        Say({.path = path, .at = at});
    }
}

void Look::Say(Seen seen) {
    bool isFirst = false;
    {
        const std::lock_guard lock(m_lock);
        isFirst = m_seen.empty();
        m_seen.push_back(std::move(seen));
    }
    if (isFirst) m_given.wake();
}

// ─── What it keeps ──────────────────────────────────────────────────────────

void Look::Load() {
    for (const std::string& path : m_given.here) m_known[path] = {};
    const std::string text = ReadFile(m_given.file);
    bool isOurs = false;
    for (size_t start = 0, end; (end = text.find('\n', start)) != std::string::npos; start = end + 1) {
        const Json line = Json::parse(text.begin() + static_cast<std::ptrdiff_t>(start), text.begin() + static_cast<std::ptrdiff_t>(end), nullptr, false);
        if (!start) isOurs = line.is_string() && line == PathText(m_given.folder);
        if (!isOurs) break;
        if (line.is_array() && line.size() == 4 && line[0].is_string() && line[1].is_number_unsigned() && line[2].is_number_unsigned() && line[3].is_string()) m_known[line[0]] = {.size = line[1], .time = line[2], .id = line[3]};
    }
}

void Look::Keep() {
    const double began = SteadySeconds();
    if (!m_isUnkept || began < m_keptAt + std::max(kBetweenSaves, 10 * m_keepTook)) return;
    std::string text = Json(PathText(m_given.folder)).dump() + "\n";
    for (const auto& [path, file] : m_known)
        if (!file.id.empty()) text += Json{path, file.size, file.time, file.id}.dump() + "\n";
    m_isUnkept = !WriteWhole(m_given.file, text).empty(); // without it the next start hashes more
    m_keptAt = SteadySeconds(), m_keepTook = m_keptAt - began;
}

} // namespace next::team
