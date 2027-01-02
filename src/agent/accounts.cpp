#include "agent/accounts.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <format>
#include <limits>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kOwnFolder = ".claude";
constexpr const char* kOtherFolders = ".claude-accounts";
constexpr const char* kOfServices = ".claude-";
/// Seconds between two readings of the limits of an account.
constexpr int64_t kUsageEvery = 300;
/// The same while something works below a ceiling, by how many points are left to it.
constexpr int64_t kUsageNear = 60, kUsageAtCeiling = 30;
constexpr double kNear = 10, kAtCeiling = 3;
/// A week that says no end is looked at again after this time.
constexpr int64_t kUnknownEnd = 3600;

bool IsFolder(const fs::path& folder) {
    std::error_code problem;
    return !folder.empty() && fs::is_directory(folder, problem);
}

bool IsSame(const fs::path& a, const fs::path& b) {
    std::error_code problem;
    return a == b || (!a.empty() && !b.empty() && fs::equivalent(a, b, problem));
}

/// The folder that the program that opened the editor uses.
fs::path GivenFolder() {
#ifdef _WIN32
    const wchar_t* given = _wgetenv(L"CLAUDE_CONFIG_DIR");
    return given ? fs::path(given) : fs::path();
#else
    const char* given = std::getenv("CLAUDE_CONFIG_DIR");
    return given && *given ? fs::path(given) : fs::path();
#endif
}

/// Letters that a folder can have.
std::string FolderName(const std::string& name) {
    std::string folder;
    for (const char letter : name)
        if (static_cast<unsigned char>(letter) >= ' ' && !std::string_view("<>:\"/\\|?*").contains(letter)) folder += letter;
    while (folder.ends_with('.') || folder.ends_with(' ')) folder.pop_back();
    return folder;
}

std::string Joined(std::initializer_list<std::string> parts) {
    std::string text;
    for (const std::string& part : parts)
        if (!part.empty()) text += (text.empty() ? "" : ", ") + part;
    return text;
}

tm LocalTime(int64_t time) {
    tm local{};
    const time_t value = time;
#ifdef _WIN32
    localtime_s(&local, &value);
#else
    ::localtime_r(&value, &local);
#endif
    return local;
}

/// A number for each day of the clock on the wall, in the order of the days.
int64_t DayOf(int64_t time) {
    const tm local = LocalTime(time);
    return local.tm_year * 366LL + local.tm_yday;
}

} // namespace

// ─── Time ───────────────────────────────────────────────────────────────────

int64_t Now() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

std::string ClockText(int64_t time) {
    constexpr const char* kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    const tm then = LocalTime(time), now = LocalTime(Now());
    std::string clock = std::format("{:02}:{:02}", then.tm_hour, then.tm_min);
    if (then.tm_yday == now.tm_yday && then.tm_year == now.tm_year) return clock;
    if (std::abs(time - Now()) < 6 * 24 * 3600) return std::format("{} {}", kDays[then.tm_wday], clock);
    return std::format("{:04}-{:02}-{:02} {}", then.tm_year + 1900, then.tm_mon + 1, then.tm_mday, clock);
}

int64_t TimeOf(const std::string& text) {
    int year = 0, hour = 0, minute = 0, second = 0;
    unsigned month = 0, day = 0;
    if (std::sscanf(text.c_str(), "%d-%u-%uT%d:%d:%d", &year, &month, &day, &hour, &minute, &second) != 6) return 0;
    const std::chrono::year_month_day date{std::chrono::year(year), std::chrono::month(month), std::chrono::day(day)};
    if (!date.ok()) return 0;
    int64_t time = std::chrono::sys_days(date).time_since_epoch().count() * int64_t{86400} + hour * 3600 + minute * 60 + second;
    int zoneHours = 0, zoneMinutes = 0;
    if (const size_t zone = text.find_first_of("+-", 19); zone != std::string::npos && std::sscanf(text.c_str() + zone + 1, "%d:%d", &zoneHours, &zoneMinutes) == 2)
        time += (text[zone] == '-' ? 1 : -1) * (zoneHours * 3600 + zoneMinutes * 60);
    return time;
}

std::string AgoText(int64_t time) {
    const int64_t seconds = Now() - time;
    if (seconds < 60) return "now";
    if (seconds < 3600) return std::format("{}m", seconds / 60);
    if (seconds < 86400) return std::format("{}h", seconds / 3600);
    return std::format("{}d", seconds / 86400);
}

std::string LimitName(const std::string& kind) {
    constexpr std::pair<std::string_view, const char*> kNames[] = {{"five_hour", "Session, 5 hours"}, {"seven_day", "Week"}, {"seven_day_opus", "Week, Opus"}, {"seven_day_sonnet", "Week, Sonnet"}, {"month", "Month"}, {"month_code", "Month, coding"}, {"overage", "Extra usage"}};
    const auto known = std::ranges::find(kNames, std::string_view(kind), &std::pair<std::string_view, const char*>::first);
    return known == std::end(kNames) ? kind : known->second;
}

std::string StatusText(const Account& account) {
    constexpr const char* kDot = " · ";
    std::string text = account.name;
    if (!account.service.empty()) return text + kDot + account.detail;
    if (account.state == Account::State::Out) return text + kDot + "not logged in";
    if (!account.plan.empty()) text += kDot + std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(account.plan[0])))) + account.plan.substr(1);
    if (const int64_t until = account.FullUntil(Now())) return text + kDot + "full until " + ClockText(until);
    if (const AccountLimit* fullest = account.Fullest(Now())) text += std::format("{}{:.0f}%", kDot, fullest->used * 100);
    return text;
}

// ─── The ceiling of the person ──────────────────────────────────────────────

namespace {

constexpr std::string_view kWeek = "seven_day", kWeekOf = "seven_day_", kWeekOfModel = "Week, ";

std::string Lower(std::string_view text) {
    std::string lower(text);
    std::ranges::transform(lower, lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return lower;
}

/// If this week counts a request with that model. Of a week for something else than a model, such as other programs, the editor uses nothing.
bool Counts(const AccountLimit& limit, std::string_view model) {
    if (limit.kind == kWeek) return true;
    const bool isNamed = limit.kind.starts_with(kWeekOfModel);
    std::string family = Lower(std::string_view(limit.kind).substr(isNamed ? kWeekOfModel.size() : kWeekOf.size()));
    family = family.substr(0, family.find(' '));
    if (!isNamed && family != "opus" && family != "sonnet" && family != "haiku" && family != "fable") return false;
    return model.empty() || Lower(model).contains(family);
}

/// In points from 0 to 100, without the last bits of a part such as 0.6.
double Points(const AccountLimit& limit) { return limit.used * 100 + 1e-6; }

} // namespace

bool IsOfWeek(const AccountLimit& limit) { return limit.kind == kWeek || limit.kind.starts_with(kWeekOf) || limit.kind.starts_with(kWeekOfModel); }

int64_t CeilingUntil(const std::vector<AccountLimit>& limits, int ceiling, std::string_view model, int64_t now) {
    int64_t until = 0;
    if (ceiling >= kNoCeiling) return until;
    for (const AccountLimit& limit : limits)
        if (IsOfWeek(limit) && Counts(limit, model) && Points(limit) >= ceiling && (!limit.returns || limit.returns > now)) until = std::max(until, limit.returns ? limit.returns : now + kUnknownEnd);
    return until;
}

int64_t PaceAtCeiling(const std::vector<AccountLimit>& limits, int ceiling) {
    double left = kNoCeiling;
    for (const AccountLimit& limit : limits) // one that is there already holds back what it counts for, so nothing has to hurry for it
        if (IsOfWeek(limit) && Counts(limit, "") && Points(limit) < ceiling && (!limit.returns || limit.returns > Now())) left = std::min(left, ceiling - Points(limit));
    return left <= kAtCeiling ? kUsageAtCeiling : left <= kNear ? kUsageNear : kUsageEvery;
}

std::string CeilingText(int ceiling) { return std::format("the {}% that you allow for a week", ceiling); }

// ─── One account ────────────────────────────────────────────────────────────

std::string Account::Id() const { return PathText(folder); }

const AccountLimit* Account::Fullest(int64_t now) const {
    const AccountLimit* fullest = nullptr;
    for (const AccountLimit& limit : limits)
        if ((!limit.returns || limit.returns > now) && (!fullest || limit.used > fullest->used)) fullest = &limit;
    return fullest;
}

int64_t Account::LimitUntil(int64_t now) const {
    int64_t until = 0;
    for (const AccountLimit& limit : limits)
        if (limit.used >= 1 && limit.returns > now) until = std::max(until, limit.returns);
    return until;
}

int64_t Account::WeekEnds(int64_t now) const {
    int64_t ends = 0;
    for (const AccountLimit& limit : limits)
        if (IsOfWeek(limit) && Counts(limit, "") && limit.returns > now) ends = ends ? std::min(ends, limit.returns) : limit.returns;
    return ends;
}

int64_t Account::FullUntil(int64_t now) const { return std::max(LimitUntil(now), CeilingUntil(limits, ceiling, "", now)); }

double Account::Fill(int64_t now) const {
    double fill = 0;
    for (const AccountLimit& limit : limits)
        if (!limit.returns || limit.returns > now) fill = std::max(fill, IsOfWeek(limit) && Counts(limit, "") ? limit.used * kNoCeiling / ceiling : limit.used);
    return fill;
}

std::string HeldText(const Account& account, std::string_view model) {
    const int64_t until = CeilingUntil(account.limits, account.ceiling, model == "default" ? "" : model, Now());
    return until ? std::format("The account {} reached {}, so it rests until {}, or until you allow more", account.name, CeilingText(account.ceiling), ClockText(until)) : "";
}

// ─── The list ───────────────────────────────────────────────────────────────

void Accounts::Open(const fs::path& home, bool isOwnHome, const Json& saved) {
    m_home = home, m_isOwnHome = isOwnHome;
    m_all.clear(), m_inUse = 0;
    for (const Json& each : PartOf(saved, "accounts")) {
        Add(PathFrom(TextOf(each, "folder")), TextOf(each, "name"));
        Take(*m_all.back(), each);
    }
    if (m_all.empty()) {
        const fs::path given = isOwnHome ? GivenFolder() : fs::path();
        const bool isOwn = given.empty() || IsSame(given, home / kOwnFolder);
        Add(isOwn ? (isOwnHome || home.empty() ? fs::path() : home / kOwnFolder) : given, isOwn ? "Claude Code" : PathText(given.filename()));
    }
    isAutomatic = FlagOf(saved, "automatic");
}

void Accounts::Take(Account& account, const Json& saved) {
    if (const std::string name = TextOf(saved, "name"); !name.empty()) account.name = name;
    account.isOn = PartOf(saved, "on").is_null() || FlagOf(saved, "on");
    account.isNew = FlagOf(saved, "new"), account.isTakenOut = false;
    account.service = TextOf(saved, "service"), account.model = TextOf(saved, "model");
    account.loginEnded = static_cast<int64_t>(NumberOf(saved, "login"));
}

void Accounts::Follow(const Json& saved, const std::function<bool(const Account&)>& isUsed) {
    if (PartOf(saved, "automatic").is_boolean()) isAutomatic = FlagOf(saved, "automatic");
    const Json& list = PartOf(saved, "accounts");
    if (!list.is_array() || list.empty()) return;
    const Account* const used = &InUse();
    std::vector<std::unique_ptr<Account>> all;
    for (const Json& each : list) {
        const fs::path folder = InList(PathFrom(TextOf(each, "folder")));
        auto known = std::ranges::find_if(m_all, [&](const auto& account) { return account && account->folder == folder; });
        if (known == m_all.end()) Add(folder, TextOf(each, "name")), known = m_all.end() - 1;
        Account& account = **known;
        const std::string model = account.model;
        const int64_t login = account.loginEnded;
        Take(account, each);
        if (!model.empty() && (&account == used || isUsed(account))) account.model = model;
        if (account.loginEnded > login && account.state != Account::State::Unknown) AskAfterLogin(account);
        all.push_back(std::move(*known));
    }
    for (auto& account : m_all)
        if (account) account->isTakenOut = true, all.push_back(std::move(account));
    m_all = std::move(all);
    m_inUse = static_cast<size_t>(std::ranges::find(m_all, used, &std::unique_ptr<Account>::get) - m_all.begin());
}

void Accounts::Drop(const std::function<bool(const Account&)>& isUsed) {
    const Account* const used = &InUse();
    std::erase_if(m_all, [&](const auto& account) { return account->isTakenOut && account.get() != used && !account->isLoggingIn && !account->isLoggingOut && !isUsed(*account); });
    m_inUse = static_cast<size_t>(std::ranges::find(m_all, used, &std::unique_ptr<Account>::get) - m_all.begin());
}

Json Accounts::Saved() const {
    Json list = Json::array();
    for (const auto& account : m_all) {
        list.push_back({{"name", account->name}, {"folder", account->Id()}, {"on", account->isOn}});
        if (account->isNew) list.back()["new"] = true;
        if (account->loginEnded) list.back()["login"] = account->loginEnded;
        if (!account->service.empty()) list.back()["service"] = account->service, list.back()["model"] = account->model;
    }
    return {{"accounts", std::move(list)}, {"automatic", isAutomatic}};
}

Account* Accounts::Find(const std::string& id) const {
    const auto found = std::ranges::find_if(m_all, [&](const auto& account) { return account->Id() == id; });
    return found == m_all.end() ? nullptr : found->get();
}

void Accounts::Use(const Account& account) {
    const auto found = std::ranges::find_if(m_all, [&](const auto& each) { return each.get() == &account; });
    if (found == m_all.end()) return;
    if (InUse().service.empty()) m_lastOfClaude = InUse().Id();
    m_inUse = static_cast<size_t>(found - m_all.begin());
}

const Account* Accounts::OfClaude() const {
    if (InUse().service.empty()) return &InUse();
    if (const Account* last = Find(m_lastOfClaude); last && last->service.empty()) return last;
    const auto first = std::ranges::find_if(m_all, [](const auto& each) { return each->service.empty(); });
    return first == m_all.end() ? nullptr : first->get();
}

fs::path Accounts::FolderOf(const Account& account) const {
    return !account.folder.empty() ? account.folder : m_home.empty() ? fs::path() : m_home / kOwnFolder;
}

fs::path Accounts::ConfigOf(const Account& account) const {
    const fs::path folder = account.folder.empty() ? m_home : account.folder;
    return folder.empty() ? folder : folder / ".claude.json";
}

std::vector<fs::path> Accounts::Offers() const {
    if (m_home.empty()) return {};
    std::vector<fs::path> folders = {m_home / kOwnFolder};
    if (m_isOwnHome) folders.push_back(GivenFolder());
    std::error_code problem;
    for (const fs::directory_entry& entry : fs::directory_iterator(m_home / kOtherFolders, problem)) folders.push_back(entry.path());
    std::vector<fs::path> offers;
    for (const fs::path& folder : folders) {
        const bool isKnown = std::ranges::any_of(m_all, [&](const auto& account) { return IsSame(FolderOf(*account), folder); }) || std::ranges::any_of(offers, [&](const fs::path& other) { return IsSame(other, folder); });
        if (!isKnown && IsFolder(folder)) offers.push_back(folder);
    }
    return offers;
}

fs::path Accounts::InList(const fs::path& folder) const { return m_isOwnHome && IsSame(folder, m_home / kOwnFolder) ? fs::path() : folder; }

void Accounts::Add(const fs::path& folder, std::string name) {
    auto account = std::make_unique<Account>();
    account->folder = InList(folder);
    account->name = !name.empty() ? std::move(name) : account->folder.empty() ? "Claude Code" : PathText(folder.filename());
    m_all.push_back(std::move(account));
}

std::string Accounts::AddNew(const std::string& name) {
    const std::string folder = FolderName(name);
    if (folder.empty()) return "The account needs a name";
    if (m_home.empty()) return "This editor has no folder for the accounts";
    const fs::path path = m_home / kOtherFolders / PathFrom(folder);
    if (std::ranges::any_of(m_all, [&](const auto& account) { return IsSame(account->folder, path); })) return folder + " is in the list already";
    std::error_code problem;
    fs::create_directories(path, problem);
    if (problem) return "The folder of the account was not made: " + problem.message();
    Add(path, name);
    m_all.back()->isNew = true;
    return "";
}

Account* Accounts::OfService(const std::string& service, const std::string& name) {
    const auto known = std::ranges::find_if(m_all, [&](const auto& account) { return account->service == service; });
    if (known != m_all.end()) return known->get();
    if (m_home.empty()) return nullptr;
    // A folder of its own, without a login, so that nothing of an account of Claude can go there.
    const fs::path folder = m_home / (std::string(kOfServices) + service);
    std::error_code problem;
    fs::create_directories(folder, problem);
    if (problem) return nullptr;
    Add(folder, name);
    m_all.back()->service = service;
    return m_all.back().get();
}

void Accounts::Forget(const Account& account) {
    if (m_all.size() < 2) return;
    const std::string used = &account == &InUse() ? "" : InUse().Id();
    const bool wasUsed = &account == &InUse();
    std::erase_if(m_all, [&](const auto& each) { return each.get() == &account; });
    m_inUse = 0;
    if (const Account* same = wasUsed ? nullptr : Find(used)) Use(*same);
}

void Accounts::Move(size_t from, size_t to) {
    if (from >= m_all.size() || to >= m_all.size()) return;
    const Account& used = InUse();
    std::swap(m_all[from], m_all[to]);
    Use(used);
}

// ─── What Claude Code says about them ───────────────────────────────────────

void Accounts::AskStatus(Account& account) {
    if (m_program.empty() || account.isAskingStatus || !account.service.empty()) return;
    account.isAskingStatus = next::AskStatus(account.status, m_program, account.folder);
    if (!account.isAskingStatus) account.state = Account::State::Failed, account.detail = "Claude Code could not be started";
}

void Accounts::ReadStatus(Account& account) {
    std::string text;
    // It ended, so everything that it said is there already, in as many reads as it takes.
    for (std::vector<std::string> lines = account.status.ReadLines(); !lines.empty(); lines = account.status.ReadLines())
        for (const std::string& line : lines) text += line + "\n";
    account.status.Kill();
    account.isAskingStatus = false;
    const Json said = Json::parse(text, nullptr, false);
    if (!said.is_object()) return account.state = Account::State::Failed, void(account.detail = "Claude Code did not tell who this is");
    if (!FlagOf(said, "loggedIn")) account.isLoginLost = false; // it knows by itself now
    account.state = FlagOf(said, "loggedIn") && !account.isLoginLost ? Account::State::In : Account::State::Out;
    if (account.state == Account::State::In) account.isNew = false;
    if (const std::string plan = TextOf(said, "subscriptionType"); !plan.empty() || account.state == Account::State::Out) account.plan = plan;
    account.detail = account.state == Account::State::Out ? "" : Joined({TextOf(said, "email"), TextOf(said, "orgName"), TextOf(said, "subscriptionType")});
}

void Accounts::AskUsage(Account& account) {
    if (m_program.empty() || account.isAskingUsage || !account.service.empty()) return;
    ClaudeStart start;
    start.program = m_program, start.account = account.folder, start.folder = FolderOf(account);
    if (!IsFolder(start.folder) || !account.usage.Start(start).empty()) return;
    account.isAskingUsage = true;
    account.limitsAsked = Now();
    account.usage.Ask({{"subtype", "initialize"}, {"hooks", nullptr}}, [&account](const Json& answer, const std::string&) {
        const Json& who = PartOf(answer, "account");
        if (const std::string text = Joined({TextOf(who, "email"), TextOf(who, "organization"), TextOf(who, "subscriptionType")}); !text.empty()) account.detail = text;
        if (const std::string plan = TextOf(who, "subscriptionType"); !plan.empty()) account.plan = plan;
    });
    ++account.lostAsks; // until the answer is there
    account.usage.Ask({{"subtype", "get_usage"}}, [&account](const Json& answer, const std::string&) {
        TakeUsage(account, answer);
        account.isAskingUsage = false;
    });
}

void Accounts::Freshen(Account& account) {
    if (account.state == Account::State::In && !account.IsBusy() && Now() - std::max(account.limitsRead, account.limitsAsked) >= kUsageEvery) AskUsage(account);
}

void Accounts::FreshenAtWork(Account& account) {
    if (account.ceiling >= kNoCeiling || !account.service.empty()) return Freshen(account);
    // A service that does not answer is not asked the more often for it.
    const int64_t every = std::min(kUsageEvery, PaceAtCeiling(account.limits, account.ceiling) << std::min(account.lostAsks, 4));
    if (!account.IsBusy() && Now() - std::max(account.usageRead, account.limitsAsked) >= every) AskUsage(account);
}

void Accounts::TakeUsage(Account& account, const Json& usage) {
    if (const std::string plan = TextOf(usage, "subscription_type"); !plan.empty()) account.plan = plan;
    const Json& all = PartOf(usage, "rate_limits");
    if (!all.is_object()) return;
    account.limits.clear();
    for (const auto& [kind, limit] : all.items())
        if (PartOf(limit, "utilization").is_number()) account.limits.push_back({kind, NumberOf(limit, "utilization") / 100, TimeOf(TextOf(limit, "resets_at"))});
    for (const Json& limit : PartOf(all, "model_scoped"))
        if (PartOf(limit, "utilization").is_number()) account.limits.push_back({"Week, " + TextOf(limit, "display_name"), NumberOf(limit, "utilization") / 100, TimeOf(TextOf(limit, "resets_at"))});
    account.limitsRead = account.usageRead = Now(), account.lostAsks = 0;
}

void Accounts::TakeLimit(Account& account, const Json& info) {
    const std::string kind = TextOf(info, "rateLimitType"), status = TextOf(info, "status");
    if (kind.empty()) return;
    auto limit = std::ranges::find(account.limits, kind, &AccountLimit::kind);
    // Most of these only say that the message was allowed, which is not how much is used.
    const bool tellsUse = status == "rejected" || PartOf(info, "utilization").is_number();
    if (limit == account.limits.end() && !tellsUse) return;
    if (limit == account.limits.end()) limit = account.limits.insert(limit, {kind, 0, 0});
    limit->returns = static_cast<int64_t>(NumberOf(info, "resetsAt", static_cast<double>(limit->returns)));
    limit->used = status == "rejected" ? 1 : std::min(NumberOf(info, "utilization", std::min(limit->used, 0.99)), 0.99);
    account.limitsRead = Now();
}

void Accounts::TakeRefusal(Account& account) {
    account.isSpent = true;
    account.spentUntil = account.LimitUntil(Now());
    ++m_refusals;
}

void Accounts::TakeLostLogin(Account& account) {
    account.isLoginLost = true;
    account.state = Account::State::Out;
    ++m_refusals;
}

void Accounts::Login(Account& account, bool isLogin) {
    if (m_program.empty() || !account.service.empty()) return;
    account.login.Kill();
    const bool isOpen = OpenLogin(account.login, m_program, account.folder, isLogin);
    account.isLoggingIn = isOpen && isLogin, account.isLoggingOut = isOpen && !isLogin;
    if (!isOpen) account.state = Account::State::Failed, account.detail = "The login of Claude Code could not be opened";
}

void Accounts::AskAfterLogin(Account& account) {
    account.limits.clear(), account.limitsRead = account.usageRead = 0;
    account.isSpent = account.isLoginLost = false;
    AskStatus(account);
}

void Accounts::CancelLogin(Account& account) {
    account.login.Kill();
    account.isLoggingIn = false;
    if (account.isNew && &account != &InUse()) return Forget(account);
    AskStatus(account);
}

void Accounts::Update(const fs::path& program) {
    m_program = program;
    for (const auto& account : m_all) {
        if (account->isAskingStatus && !account->status.IsRunning()) ReadStatus(*account);
        if (account->isAskingUsage) {
            const bool isAlive = account->usage.IsRunning();
            account->usage.Read();
            if (!isAlive) account->isAskingUsage = false;
        }
        if (!account->isAskingUsage && account->usage.IsRunning()) account->usage.End();
        if ((account->isLoggingIn || account->isLoggingOut) && !account->login.IsRunning()) {
            account->isLoggingIn = account->isLoggingOut = false;
            account->loginEnded = Now();
            AskAfterLogin(*account);
        }
        if (!account->isSpent) continue;
        if (!account->spentUntil) account->spentUntil = account->LimitUntil(Now()); // told only after the refusal
        else if (account->spentUntil <= Now()) account->isSpent = false;
    }
}

bool Accounts::IsBusy() const {
    return std::ranges::any_of(m_all, [](const auto& account) { return account->IsBusy() || account->isLoggingIn || account->isLoggingOut; });
}

std::vector<Account*> Accounts::WithRoom(const Account& other) const {
    std::vector<Account*> rested;
    for (const auto& account : m_all)
        if (account.get() != &other && account->service.empty() && account->isOn && !account->isTakenOut && account->state != Account::State::Out && !account->FullUntil(Now())) rested.push_back(account.get());
    return rested;
}

Accounts::Choice Accounts::NextAfter(const Account& other) const {
    const int64_t now = Now();
    struct Rank {
        bool isUnknown;
        int64_t day;
        double fill;
        auto operator<=>(const Rank&) const = default;
    };
    const auto rankOf = [&](const Account& account) {
        const int64_t ends = account.WeekEnds(now);
        return Rank{!account.Fullest(now) && !account.limitsRead, ends ? DayOf(ends) : std::numeric_limits<int64_t>::max(), account.Fill(now)};
    };
    std::vector<const Account*> able;
    for (const Account* account : WithRoom(other))
        if (account->state == Account::State::In && !account->isAskingStatus && !account->isSpent) able.push_back(account);
    const auto best = std::ranges::min_element(able, {}, [&](const Account* account) { return rankOf(*account); });
    if (best == able.end()) return {};
    const int64_t ends = (*best)->WeekEnds(now);
    Choice choice{*best};
    if (ends && std::ranges::none_of(able, [&](const Account* account) { const int64_t its = account->WeekEnds(now); return its && its < ends; })
        && std::ranges::any_of(able, [&](const Account* account) { return rankOf(*account).day > rankOf(**best).day && !rankOf(*account).isUnknown; })) choice.resetsFirst = ends;
    return choice;
}

int64_t Accounts::FirstReturn() const {
    int64_t first = 0;
    for (const auto& account : m_all) {
        if (!account->service.empty() || (!account->isOn && account.get() != &InUse()) || account->state == Account::State::Out) continue;
        const int64_t until = account->FullUntil(Now());
        if (!until) return 0;
        first = first ? std::min(first, until) : until;
    }
    return first;
}

} // namespace next
