#include "agent/assistant.h"
#include "agent/mentions.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/files.h"
#include "platform/host.h"
#include "remote/channel.h"
#include "settings/settings.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kStoreFile = "assistant.json";
/// Milliseconds that an editor that opens or closes waits for others to finish with the file.
constexpr unsigned long kLastTurn = 2000;
/// Files of a folder with which Claude Code or the editor runs programs by itself.
constexpr const char* kTrusted[] = {".claude/settings.json", ".claude/settings.local.json", ".mcp.json", ".nexteditor/steps.json"};

std::string KeyOf(const fs::path& folder) {
    std::string key = PathText(folder.lexically_normal());
    if (key.size() > 1 && key[1] == ':') key[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0]))); // a drive has two spellings
    while (key.size() > 3 && key.ends_with('/')) key.pop_back();
    return key;
}

/// The accounts of the other makers for the file that all windows write: only what changed here goes over what is there.
Json MergedProviders(const Json& there, const Json& before, const Json& now) {
    Json all = there.is_object() ? there : Json::object(), ids = before.is_object() ? before : Json::object();
    ids.update(now);
    for (const auto& each : ids.items()) {
        const char* id = each.key().c_str();
        const Json mine = PartOf(now, id), old = PartOf(before, id), theirs = PartOf(all, id);
        if (mine == old) continue;
        const auto has = [](const Json& list, const std::string& account) { return std::ranges::any_of(list, [&](const Json& one) { return TextOf(one, "id") == account; }); };
        Json list = PartOf(mine, "list").is_array() ? PartOf(mine, "list") : Json::array();
        for (const Json& account : PartOf(theirs, "list"))
            if (!has(list, TextOf(account, "id")) && !has(PartOf(old, "list"), TextOf(account, "id"))) list.push_back(account);
        std::string active = TextOf(TextOf(mine, "active") == TextOf(old, "active") ? theirs : mine, "active");
        if (!has(list, active)) active.clear();
        all[each.key()] = {{"active", active}, {"list", std::move(list)}};
    }
    return all;
}

/// The list of the accounts for the file that all windows write: only what changed here goes over what is there.
Json MergedAccounts(const Json& there, const Json& before, const Json& now) {
    if (!there.is_array()) return now;
    const auto find = [](const Json& list, const Json& account) -> const Json* {
        const auto found = std::ranges::find_if(list, [&](const Json& each) { return TextOf(each, "folder") == TextOf(account, "folder"); });
        return found == list.end() ? nullptr : &*found;
    };
    const auto both = [&](const Json& list, const Json& other) {
        std::vector<std::string> folders;
        for (const Json& each : list)
            if (find(other, each)) folders.push_back(TextOf(each, "folder"));
        return folders;
    };
    Json all = Json::array();
    const auto add = [&](const Json& account) {
        const Json *theirs = find(there, account), *old = find(before, account), *mine = find(now, account);
        if (find(all, account) || (old && (!theirs || !mine))) return; // taken out, there or here
        Json one = theirs ? *theirs : *mine;
        for (const char* part : {"name", "on", "new", "login", "service", "model"}) {
            const Json &value = mine ? PartOf(*mine, part) : Json(), &was = old ? PartOf(*old, part) : Json();
            if (!mine || value == was) continue;
            if (value.is_null()) one.erase(part);
            else one[part] = value;
        }
        all.push_back(std::move(one));
    };
    const bool isMoved = both(now, before) != both(before, now);
    for (const Json* list : {isMoved ? &now : &there, isMoved ? &there : &now})
        for (const Json& account : *list) add(account);
    return all.empty() ? there : all;
}

/// Time and size, which tell that somebody wrote the file.
std::pair<fs::file_time_type, uintmax_t> StampOf(const fs::path& file) {
    std::error_code problem;
    const fs::file_time_type time = fs::last_write_time(file, problem);
    return {time, fs::file_size(file, problem)};
}

} // namespace

void Assistant::Open(const App& app, const AssistantPlaces& places) {
    m_places = places;
    m_folder = app.HasFolder() ? app.folder : places.home;
    m_key = KeyOf(m_folder);
    if (!app.HasFolder() && places.number > 1) m_key += std::format(" ({})", places.number);
    shared.isTrusted = [this](const fs::path& folder) { return IsTrusted(folder); };
    shared.givenIn = [this](const fs::path& folder) { return IsTrusted(folder) ? GivenIn(m_given, KeyOf(folder)) : std::vector<GivenServer>(); };
    FindProgram();
    ReadStore();
    m_isOpen = true;
    AskAgyModels();
}

/// The account of a project. A file of before had one for all of them, and there the open conversations tell which it was.
void Assistant::UseAccountOf(const Json& project, const Json& store) {
    std::vector<Json> known = {PartOf(project, "account")};
    for (const Json& id : {PartOf(store, "account"), PartOf(project, "claude")}) // the one to go back to from a service
        if (const Account* account = id.is_string() ? shared.accounts.Find(id.get<std::string>()) : nullptr) shared.accounts.Use(*account);
    const Json& open = PartOf(project, "open");
    const auto add = [&](const Json& saved) {
        if (!TextOf(saved, "session").empty() || !TextOf(saved, "from").empty()) known.push_back(PartOf(saved, "account")); // a new one has none
    };
    if (const auto active = static_cast<size_t>(NumberOf(project, "active")); open.is_array() && active < open.size()) add(open[active]);
    for (const Json& saved : open) add(saved);
    known.push_back(PartOf(store, "account"));
    for (const Json& id : known)
        if (const Account* account = id.is_string() ? shared.accounts.Find(id.get<std::string>()) : nullptr) return shared.accounts.Use(*account);
}

void Assistant::ReadStore() {
    Json store = Json::object();
    if (!m_places.store.empty()) {
        const FileTurn turn(m_places.store / kStoreFile, kLastTurn);
        store = Json::parse(ReadFile(m_places.store / kStoreFile), nullptr, false);
    }
    shared.accounts.Open(m_places.home, m_places.isOwnHome, store);
    shared.ceilings.Open(m_places.store);
    FollowCeilings(0); // before the first request
    shared.providerAccounts.Open(m_places.home, store);
    m_providers = shared.providerAccounts.Saved();
    m_accounts = shared.accounts.Saved();
    for (const Json& folder : PartOf(store, "trusted"))
        if (folder.is_string()) m_trusted.insert(folder.get<std::string>());
    m_given = m_keptGiven = GivenFrom(PartOf(store, "given"));
    if (const Json& notes = PartOf(store, "conversations"); notes.is_object())
        for (const auto& [session, note] : notes.items()) m_notes[session] = {TextOf(note, "name"), FlagOf(note, "archived"), FlagOf(note, "replaced")};
    const Json& open = PartOf(PartOf(store, "projects"), m_key.c_str());
    UseAccountOf(open, store);
    // The numbers of the tabs stay, so that the session of the window finds its conversations again.
    for (const Json& saved : PartOf(open, "open")) m_nextKey = std::max(m_nextKey, static_cast<int>(NumberOf(saved, "tab")) + 1);
    for (const Json& saved : PartOf(open, "open")) {
        if (m_places.isNew && TextOf(saved, "draft").empty() && PartOf(saved, "attachments").empty()) continue;
        Add().Restore(saved, m_places.goesOn);
        if (Active().IsNew() && !Active().own && Active().draft.IsEmpty()) {
            m_tabs.pop_back(); // its file is gone
        } else if (const int key = static_cast<int>(NumberOf(saved, "tab")); key > 0) {
            m_keys[&Active()] = key;
        }
        m_active = m_tabs.empty() ? 0 : m_tabs.size() - 1;
    }
    const auto isAlone = [this](const std::unique_ptr<Conversation>& tab) { return tab->own && std::ranges::find(m_tabs, tab->own->parent, &Conversation::Id) == m_tabs.end(); };
    for (size_t i = m_tabs.size(); i-- > 0;)
        if (isAlone(m_tabs[i])) TakeOut(i); // the file of the one that started it is gone
    if (m_tabs.empty()) Add();
    m_active = std::min(static_cast<size_t>(NumberOf(open, "active")), m_tabs.size() - 1);
    LeaveAgent();
}

void Assistant::Leave() {
    // A program that the file does not name would be found by nobody, so it ends then.
    if (!m_isOpen || !Save(true)) return;
    for (const auto& tab : m_tabs) tab->Leave();
    m_isOpen = false; // what was saved names the programs, which are not here any more
}

bool Assistant::Save(bool isLast) {
    if (m_places.store.empty()) return false;
    Json open = Json::array();
    size_t active = 0;
    for (size_t i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs[i]->IsNew() && !m_tabs[i]->own && m_tabs[i]->draft.IsEmpty()) continue;
        if (i <= m_active) active = open.size();
        m_tabs[i]->KeepWhatBegan();
        Json saved = m_tabs[i]->Saved();
        saved["tab"] = std::stoi(TabName(*m_tabs[i]).substr(kAgentDocument.size()));
        open.push_back(std::move(saved));
    }
    Json kept = {{"account", shared.accounts.InUse().Id()}, {"active", active}, {"open", std::move(open)}}, accounts = shared.accounts.Saved();
    if (const Account* claude = shared.accounts.OfClaude(); claude && claude != &shared.accounts.InUse()) kept["claude"] = claude->Id();
    if (!shared.hasChanged && kept == m_kept && accounts == m_accounts) return true;
    const fs::path file = m_places.store / kStoreFile;
    // Another window of the editor writes the same file, so only what changed here goes over what is there, and nobody writes
    // between the reading and the writing. When it is not the turn of this one, it tries again in a second.
    const FileTurn turn(file, isLast ? kLastTurn : 0);
    if (!turn.IsMine() && !isLast) return false;
    const std::string there = ReadFile(file);
    if (std::error_code none; there.empty() && fs::exists(file, none) && fs::file_size(file, none) > 0) return false; // it could not be read, and what others keep is in it
    Json store = Json::parse(there, nullptr, false);
    if (!store.is_object()) store = Json::object();
    if (accounts["accounts"] != PartOf(m_accounts, "accounts") || !store.contains("accounts")) store["accounts"] = MergedAccounts(PartOf(store, "accounts"), PartOf(m_accounts, "accounts"), accounts["accounts"]);
    if (accounts["automatic"] != PartOf(m_accounts, "automatic") || !store.contains("automatic")) store["automatic"] = accounts["automatic"];
    Json providers = shared.providerAccounts.Saved();
    if (providers != m_providers) store["providers"] = MergedProviders(PartOf(store, "providers"), m_providers, providers);
    if (m_chosen) store["account"] = *m_chosen;
    for (const Json& folder : PartOf(store, "trusted"))
        if (folder.is_string()) m_trusted.insert(folder.get<std::string>());
    store["trusted"] = m_trusted;
    std::set<GivenServer> given = MergedGiven(GivenFrom(PartOf(store, "given")), m_keptGiven, m_given);
    store["given"] = SavedGiven(given);
    for (const std::string& session : m_noted) {
        const Note& note = m_notes[session];
        store["conversations"][session] = {{"name", note.name}, {"archived", note.isArchived}, {"replaced", note.isReplaced}};
    }
    store["projects"][m_key] = kept;
    if (const std::string text = JsonText(store); text != there && !WriteWhole(file, text).empty()) return false; // it tries again later
    if (store["accounts"] == accounts["accounts"] && store["automatic"] == accounts["automatic"]) m_storeSeen = StampOf(file); // else FollowAccounts takes what is new there
    m_kept = std::move(kept), m_accounts = std::move(accounts), m_providers = std::move(providers), m_given = m_keptGiven = std::move(given);
    m_noted.clear(), m_chosen.reset();
    shared.hasChanged = false;
    for (const auto& tab : m_tabs) tab->LinesAreSaved();
    return true;
}

void Assistant::FollowAccounts() {
    if (m_places.store.empty() || shared.accounts.Saved() != m_accounts) return; // what the person changed here is written first
    const auto isUsed = [&](const Account& account) { return std::ranges::any_of(m_tabs, [&](const auto& tab) { return tab->Uses(account.Id()); }); };
    const fs::path file = m_places.store / kStoreFile;
    if (StampOf(file) != m_storeSeen) {
        const FileTurn turn(file, 0); // nobody puts another file in its place meanwhile
        const auto seen = StampOf(file);
        const std::string text = turn.IsMine() ? ReadFile(file) : "";
        if (text.empty()) return; // it looks again in a second
        const Json store = Json::parse(text, nullptr, false);
        shared.accounts.Follow(store, isUsed);
        if (store.is_object()) {
            std::set<GivenServer> given = GivenFrom(PartOf(store, "given"));
            m_given = MergedGiven(given, m_keptGiven, m_given), m_keptGiven = std::move(given);
        }
        m_storeSeen = seen;
    }
    shared.accounts.Drop(isUsed);
    m_accounts = shared.accounts.Saved();
}

Assistant::Note& Assistant::NoteOf(const std::string& session) {
    m_noted.insert(session);
    shared.hasChanged = true;
    return m_notes[session];
}

void Assistant::FollowCeilings(double now) {
    shared.ceilings.Update(now);
    for (const auto& account : shared.accounts.All()) {
        const std::string key = AccountCeilings::KeyOf(*account);
        const AccountCeilings::Entry* kept = shared.ceilings.Find(key);
        account->ceiling = kept ? kept->most : kNoCeiling, account->ceilingSince = kept ? kept->since : 0;
        if (!kept) continue;
        if (kept->read > account->usageRead) account->limits = kept->limits, account->usageRead = kept->read, account->limitsRead = std::max(account->limitsRead, kept->read);
        else if (account->usageRead > kept->read) shared.ceilings.Tell(key, account->limits, account->usageRead);
    }
}

void Assistant::Archive(const std::string& session, bool isArchived) {
    NoteOf(session).isArchived = isArchived;
    for (Past& past : m_history)
        if (past.conversation.session == session) past.isArchived = isArchived;
}

void Assistant::Rename(const std::string& session, const std::string& title) {
    NoteOf(session).name = title;
    for (Past& past : m_history)
        if (past.conversation.session == session) past.conversation.title = title;
    for (const auto& tab : m_tabs)
        if (tab->Session() == session) tab->Rename(title);
}

bool Assistant::MustAskTrust(const Conversation& conversation) const {
    if (IsTrusted(conversation.Folder())) return false;
    if (conversation.ProviderId() != "claude") return true;
    std::error_code problem;
    return std::ranges::any_of(kTrusted, [&](const char* file) { return fs::exists(conversation.Folder() / file, problem); });
}

bool Assistant::IsTrusted(const fs::path& folder) const {
    const std::string key = KeyOf(folder);
    return m_trusted.contains(key) || key == KeyOf(m_places.home); // there those are the settings of the person, which the agent uses everywhere
}

void Assistant::Trust(const fs::path& folder) {
    m_trusted.insert(KeyOf(folder));
    shared.hasChanged = true;
}

std::vector<GivenServer> Assistant::GivenFor(const fs::path& folder) const {
    std::vector<GivenServer> given;
    std::ranges::copy_if(m_given, std::back_inserter(given), [key = KeyOf(folder)](const GivenServer& each) { return each.folder.empty() || each.folder == key; });
    return given;
}

void Assistant::GiveServer(GivenServer server, bool isOn) {
    if (IsAgentInput()) return;
    server.folder = server.scope == "user" ? "" : KeyOf(PathFrom(server.folder));
    std::erase_if(m_given, [&](const GivenServer& each) { return each.IsSame(server); });
    if (isOn) m_given.insert(std::move(server));
    shared.hasChanged = true;
}

std::string Assistant::WhyNoMessages(const OtherWindow& other) const {
    if (!GetSettings().On("agent.messages")) return "The settings of the editor do not let the conversations of different windows talk. Only the person changes that";
    const std::vector<std::string> folders = Untrusted(other);
    if (folders.empty()) return "";
    return "The person did not say that they trust " + folders.front() + ", and messages go only between folders that they trust. They say it in the window of that folder, with the command \"Agent: Trust This Folder\", or in the notice that a refused message leaves";
}

bool Assistant::IsTrustedElsewhere(const std::string& key) const {
    if (m_places.store.empty()) return false;
    // A file that another window replaces at this moment cannot be read, so that needs the turn.
    const FileTurn turn(m_places.store / kStoreFile, kLastTurn);
    return std::ranges::contains(PartOf(Json::parse(ReadFile(m_places.store / kStoreFile), nullptr, false), "trusted"), Json(key));
}

std::vector<std::string> Assistant::Untrusted(const OtherWindow& other) const {
    std::vector<std::string> folders;
    for (const fs::path& folder : {m_folder, other.editor == kOwnEditor ? other.folder : fs::path()})
        if (const std::string key = KeyOf(folder); !folder.empty() && !m_trusted.contains(key) && !IsTrustedElsewhere(key)) folders.push_back(key);
    return folders;
}

bool Assistant::IsTrusted() const { return m_trusted.contains(KeyOf(m_folder)); }

void Assistant::AskTrust(App& app, const OtherWindow& other, const std::string& why) {
    for (const std::string& folder : Untrusted(other)) {
        // Without an open folder it is the one of the person, with all that they have.
        if (folder == KeyOf(m_places.home) || m_notNow.contains(folder) || std::ranges::contains(m_trustQuestions, folder, &TrustQuestion::folder)) continue;
        m_trustQuestions.push_back({folder, why + " It did not arrive: messages go only between folders that you trust. After your yes it can be sent again."});
        app.Log(LogLevel::Warning, "Agent", std::format("{} It did not arrive, because the person did not say that they trust {}", why, folder));
        app.host.Wake();
    }
}

bool Assistant::IsFolderTrusted() const { return IsTrusted(m_folder); }

void Assistant::AskTrust(const std::string& why) {
    if (IsAgentInput() || IsTrusted()) return;
    const std::string folder = KeyOf(m_folder);
    std::erase_if(m_trustQuestions, [&](const TrustQuestion& each) { return each.folder == folder; });
    m_trustQuestions.insert(m_trustQuestions.begin(), {folder, why});
}

int& Assistant::InARow(const OtherWindow& other) {
    std::string key = KeyOf(other.folder);
    std::ranges::transform(key, key.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); }); // as the person opened it, once so and once so
    return m_inARow[other.editor + " " + key];
}

} // namespace next
