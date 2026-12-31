#include "agent/assistant.h"
#include "agent/acp_link.h"
#include "agent/assistant_view.h"
#include "agent/codex_link.h"
#include "agent/draw_entries.h"
#include "agent/mentions.h"
#include "agent/model_menu.h"
#include "agent/relay.h"
#include "app/app.h"
#include "app/hands.h"
#include "code/editor_code.h"
#include "platform/files.h"
#include "platform/host.h"
#include "remote/channel.h"
#include "settings/settings.h"
#include "ui/widgets.h"
#include <algorithm>
#include <cctype>
#include <format>
#include <map>
#include <stdexcept>
#include <utility>
#include <imgui.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr const char* kStoreFile = "assistant.json";
constexpr double kSaveEvery = 1;
/// Milliseconds that an editor that opens or closes waits for others to finish with the file.
constexpr unsigned long kLastTurn = 2000;
constexpr size_t kMostClosed = 10;
/// Messages between two windows without a word of the person, so that they do not answer each other forever.
constexpr int kMostInARow = 6;
/// Seconds between two readings of the limits of the account in use, which the status bar shows.
constexpr int64_t kUsageEvery = 300;
/// Agents and commands that a line about the work names.
constexpr size_t kNamedWorks = 3;
/// Files of a folder with which Claude Code runs programs by itself.
constexpr const char* kTrusted[] = {".claude/settings.json", ".claude/settings.local.json", ".mcp.json"};

std::string KeyOf(const fs::path& folder) {
    std::string key = PathText(folder.lexically_normal());
    if (key.size() > 1 && key[1] == ':') key[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(key[0]))); // a drive has two spellings
    while (key.size() > 3 && key.ends_with('/')) key.pop_back();
    return key;
}

bool IsAgent(const Document* document) { return document && document->IsChat(); }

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

} // namespace

Assistant::Assistant() = default;

Assistant::~Assistant() {
    if (m_isOpen) Save(true);
}

void Assistant::Open(const App& app, const AssistantPlaces& places) {
    m_places = places;
    m_folder = app.HasFolder() ? app.folder : places.home;
    shared.isTrusted = [this](const fs::path& folder) { return IsTrusted(folder); };
    FindProgram();
    ReadStore();
    m_isOpen = true;
    AskAgyModels();
}

void Assistant::FindProgram() {
    shared.store = m_places.store, shared.keepersOwner = m_places.keepersOwner, shared.keepersIdle = m_places.keepersIdle;
    shared.program = m_places.hasNoClaude ? fs::path() : m_places.program.empty() ? ClaudeLink::Find() : m_places.program;
    shared.agyProgram = m_places.hasNoAgy || (!kOthersAreReady && m_places.agyProgram.empty()) ? fs::path() : m_places.agyProgram.empty() ? AgyLink::Find() : m_places.agyProgram;
    const fs::path opencodeProgram = m_places.hasNoAcp || (!kOthersAreReady && m_places.acpProgram.empty()) ? fs::path() : m_places.acpProgram.empty() ? AcpLink::FindOpenCode() : m_places.acpProgram;
    const fs::path geminiProgram = m_places.hasNoAcp || !kOthersAreReady ? fs::path() : AcpLink::FindGemini();
    const fs::path kimiProgram = m_places.hasNoAcp || !kOthersAreReady ? fs::path() : AcpLink::FindKimi();
    const fs::path codexProgram = m_places.hasNoCodex || (!kOthersAreReady && !kIsCodexReady && m_places.codexProgram.empty()) ? fs::path() : m_places.codexProgram.empty() ? CodexLink::Find() : m_places.codexProgram;

    const std::map<std::string_view, fs::path> programs = {{"claude", shared.program}, {"antigravity", shared.agyProgram}, {"opencode", opencodeProgram}, {"gemini", geminiProgram}, {"kimi", kimiProgram}, {"codex", codexProgram}};
    shared.providers = KnownProviders();
    for (ProviderSpec& spec : shared.providers) spec.program = programs.at(spec.id);
    if (kOthersAreReady || !m_places.isOwnHome)
        for (ProviderSpec& custom : ParseCustomAcpAgents(GetSettings().Text("agent.acp-agents"))) shared.providers.push_back(std::move(custom));

    shared.accounts.Update(shared.program);
    if (m_isOpen) AskAgyModels();
}

void Assistant::AskAgyModels() {
    if (m_isAskingAgyModels || !shared.agyModels.empty()) return;
    m_agyModelsBuffer.clear();
    m_isAskingAgyModels = AgyLink::AskModels(m_agyModels, shared.AgyOfTheDefaultAccount());
}

// ─── What the editor remembers ──────────────────────────────────────────────

/// The account of a project. A file of before had one for all of them, and there the open conversations tell which it was.
void Assistant::UseAccountOf(const Json& project, const Json& store) {
    std::vector<Json> known = {PartOf(project, "account")};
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
    shared.providerAccounts.Open(m_places.home, store);
    m_providers = shared.providerAccounts.Saved();
    m_accounts = shared.accounts.Saved();
    for (const Json& folder : PartOf(store, "trusted"))
        if (folder.is_string()) m_trusted.insert(folder.get<std::string>());
    if (const Json& notes = PartOf(store, "conversations"); notes.is_object())
        for (const auto& [session, note] : notes.items()) m_notes[session] = {TextOf(note, "name"), FlagOf(note, "archived"), FlagOf(note, "replaced")};
    const Json& open = PartOf(PartOf(store, "projects"), KeyOf(m_folder).c_str());
    UseAccountOf(open, store);
    // The numbers of the tabs stay, so that the session of the window finds its conversations again.
    for (const Json& saved : PartOf(open, "open")) m_nextKey = std::max(m_nextKey, static_cast<int>(NumberOf(saved, "tab")) + 1);
    for (const Json& saved : PartOf(open, "open")) {
        Add().Restore(saved, m_places.goesOn);
        if (Active().IsNew() && Active().draft.IsEmpty()) {
            m_tabs.pop_back(); // its file is gone
        } else if (const int key = static_cast<int>(NumberOf(saved, "tab")); key > 0) {
            m_keys[&Active()] = key;
        }
        m_active = m_tabs.empty() ? 0 : m_tabs.size() - 1;
    }
    if (m_tabs.empty()) Add();
    m_active = std::min(static_cast<size_t>(NumberOf(open, "active")), m_tabs.size() - 1);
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
        if (m_tabs[i]->IsNew() && m_tabs[i]->draft.IsEmpty()) continue;
        if (i <= m_active) active = open.size();
        Json saved = m_tabs[i]->Saved();
        saved["tab"] = std::stoi(TabName(*m_tabs[i]).substr(kAgentDocument.size()));
        open.push_back(std::move(saved));
    }
    Json kept = {{"account", shared.accounts.InUse().Id()}, {"active", active}, {"open", std::move(open)}}, accounts = shared.accounts.Saved();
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
    if (accounts["accounts"] != PartOf(m_accounts, "accounts") || !store.contains("accounts")) {
        const auto has = [](const Json& list, const Json& account) { return std::ranges::any_of(list, [&](const Json& each) { return TextOf(each, "folder") == TextOf(account, "folder"); }); };
        Json list = accounts["accounts"];
        for (const Json& each : PartOf(store, "accounts"))
            if (!has(list, each) && !has(PartOf(m_accounts, "accounts"), each)) list.push_back(each); // another window added it
        store["accounts"] = std::move(list);
    }
    if (accounts["automatic"] != PartOf(m_accounts, "automatic") || !store.contains("automatic")) store["automatic"] = accounts["automatic"];
    Json providers = shared.providerAccounts.Saved();
    if (providers != m_providers) store["providers"] = MergedProviders(PartOf(store, "providers"), m_providers, providers);
    if (m_chosen) store["account"] = *m_chosen;
    for (const Json& folder : PartOf(store, "trusted"))
        if (folder.is_string()) m_trusted.insert(folder.get<std::string>());
    store["trusted"] = m_trusted;
    for (const std::string& session : m_noted) {
        const Note& note = m_notes[session];
        store["conversations"][session] = {{"name", note.name}, {"archived", note.isArchived}, {"replaced", note.isReplaced}};
    }
    store["projects"][KeyOf(m_folder)] = kept;
    if (const std::string text = JsonText(store); text != there && !WriteWhole(file, text).empty()) return false; // it tries again later
    m_kept = std::move(kept), m_accounts = std::move(accounts), m_providers = std::move(providers);
    m_noted.clear(), m_chosen.reset();
    shared.hasChanged = false;
    for (const auto& tab : m_tabs) tab->LinesAreSaved();
    return true;
}

Assistant::Note& Assistant::NoteOf(const std::string& session) {
    m_noted.insert(session);
    shared.hasChanged = true;
    return m_notes[session];
}

// ─── A frame ────────────────────────────────────────────────────────────────

void Assistant::Update(App& app) {
    if (!m_isOpen) return;
    m_dropped.clear();
    shared.accounts.Update(shared.program);
    shared.others.Update();
    for (const auto& account : shared.accounts.All()) {
        if (account->service.empty()) continue;
        account->state = Account::State::In, account->detail = NameOfOtherModel(account->model);
        if (account.get() == &shared.accounts.InUse() || std::ranges::any_of(m_tabs, [&](const auto& tab) { return &tab->GoesOnWith() == account.get(); })) shared.others.Want();
    }
    if (shared.others.IsStarting()) app.host.Wake();
    if (m_isAskingAgyModels) {
        const bool isAlive = m_agyModels.IsRunning();
        for (const std::string& line : m_agyModels.ReadLines()) m_agyModelsBuffer += line + "\n";
        if (!isAlive && !m_agyModels.IsRunning()) {
            m_isAskingAgyModels = false;
            const std::vector<AgyModelInfo> parsed = AgyLink::ParseModels(m_agyModelsBuffer);
            if (!parsed.empty()) {
                shared.agyModels.clear();
                const std::vector<std::string> efforts = {"low", "medium", "high", "xhigh"};
                for (const AgyModelInfo& each : parsed) shared.agyModels.push_back({each.id, each.name, "", efforts, false});
            }
        } else {
            app.host.Wake();
        }
    }
    // The status bar shows how much of the account in use is used, so that stays fresh once the panel was seen.
    if (Account& used = shared.accounts.InUse(); m_hasAsked && used.state == Account::State::In && !used.IsBusy() && Now() - std::max(used.limitsRead, used.limitsAsked) >= kUsageEvery)
        shared.accounts.AskUsage(used);
    if (shared.accounts.IsBusy()) app.host.Wake();
    FollowTabs(app);
    if (const Document* document = app.ActiveDocument(); document && !document->IsChat() && !document->IsPanel()) m_document = document->IsPreview() ? document->Previewed() : document->Name();
    for (const auto& tab : m_tabs) tab->Update(app);
    m_change.Update(app, *this);
    FollowNews(app);
    if (m_isAskingAgyHistory) {
        const bool isAlive = m_agyHistory.IsRunning();
        for (const std::string& line : m_agyHistory.ReadLines()) m_agyHistoryBuffer += line + "\n";
        if (!isAlive && !m_agyHistory.IsRunning()) {
            m_isAskingAgyHistory = false;
            for (const AgyConversationInfo& each : AgyLink::ParseConversations(m_agyHistoryBuffer)) {
                const bool exists = std::ranges::any_of(m_history, [&](const Past& p) { return p.conversation.session == each.id; });
                if (exists) continue;
                PastConversation past;
                past.session = each.id;
                past.account = "antigravity";
                past.title = each.title.empty() ? each.id : each.title;
                past.time = each.modified;
                const auto note = m_notes.find(past.session);
                bool archived = false;
                if (note != m_notes.end()) {
                    archived = note->second.isArchived;
                    if (!note->second.name.empty()) past.title = note->second.name;
                }
                m_history.push_back({std::move(past), archived});
            }
            std::ranges::sort(m_history, [](const Past& a, const Past& b) { return a.conversation.time > b.conversation.time; });
        } else {
            app.host.Wake();
        }
    }
    if (std::optional<std::vector<Past>> found = m_looking.Take()) {
        std::vector<Past> agyEntries;
        for (Past& existing : m_history)
            if (existing.conversation.account == "antigravity") agyEntries.push_back(std::move(existing));
        m_history = std::move(*found);
        std::erase_if(m_history, [&](const Past& past) { return m_notes.contains(past.conversation.session) && m_notes[past.conversation.session].isReplaced; });
        for (Past& past : m_history) {
            const auto note = m_notes.find(past.conversation.session);
            if (note == m_notes.end()) continue;
            past.isArchived = note->second.isArchived;
            if (!note->second.name.empty()) past.conversation.title = note->second.name;
        }
        for (Past& agy : agyEntries) m_history.push_back(std::move(agy));
        std::ranges::sort(m_history, [](const Past& a, const Past& b) { return a.conversation.time > b.conversation.time; });
    }
    // Antigravity lists only those of its default account, and opens each with the account in use.
    if (shared.AgyOfTheDefaultAccount().empty()) std::erase_if(m_history, [](const Past& past) { return past.conversation.account == "antigravity"; });
    const double now = ImGui::GetTime();
    if (now < m_nextSave) return;
    m_nextSave = now + kSaveEvery;
    // The copy of the extension for VS Code goes away when the extension changes version.
    if (std::error_code problem; m_places.program.empty() && !shared.program.empty() && !fs::is_regular_file(shared.program, problem)) FindProgram();
    Save(); // it writes only when something is different, also a letter in a draft
    std::erase_if(m_trustQuestions, [&](const TrustQuestion& each) { return m_trusted.contains(each.folder) || IsTrustedElsewhere(each.folder); });
}

void Assistant::FollowNews(App& app) {
    for (size_t i = 0; i < m_tabs.size(); ++i) {
        Conversation& tab = *m_tabs[i];
        for (const std::string& session : tab.Earlier())
            if (!m_notes[session].isReplaced) NoteOf(session).isReplaced = true;
        Watched& watched = m_watched[&tab];
        const bool isAsking = !tab.Questions().empty(), isSeen = IsSeen(tab);
        const bool isWorking = GoesOn(tab);
        const std::string name = tab.Title().empty() ? "The conversation" : "\"" + tab.Title() + "\"";
        const bool asks = isAsking && !watched.wasAsking, ends = watched.wasWorking && !isWorking;
        if ((asks || ends) && GetSettings().On("agent.call")) app.host.CallPerson();
        if (!isSeen && asks) app.Notify(LogLevel::Warning, "Agent", name + " needs an answer from you");
        const std::string behind = BackgroundText(tab.Lines().Background().Working()), done = behind.empty() ? " is done" : " is done, with " + behind;
        if (!isSeen && ends) app.Notify(tab.CanContinue() ? LogLevel::Warning : LogLevel::Info, "Agent", name + (tab.CanContinue() ? " stopped with a problem" : done));
        if (isSeen) tab.hasNews = false;
        watched = {isWorking, isAsking};
    }
}

void Assistant::Draw(App& app, std::string_view name) {
    Conversation* shown = Find(name);
    if (!shown) return;
    // Nothing starts for a person who never opens the panel.
    if (!std::exchange(m_hasAsked, true)) shared.accounts.AskStatus(shared.accounts.InUse());
    m_drawn[shown] = ImGui::GetFrameCount();
    WithPanel(*shown, [&](AssistantView& view) { view.Draw(app, *this); });
}

float Assistant::FitTop(std::string_view name, float width, float tabs) {
    float room = 0;
    if (Conversation* shown = Find(name)) WithPanel(*shown, [&](AssistantView& view) { room = view.FitTop(*this, width, tabs); });
    return room;
}

void Assistant::DrawTop(App& app, std::string_view name, float width) {
    if (Conversation* shown = Find(name)) WithPanel(*shown, [&](AssistantView& view) { view.DrawTop(app, *this, width); });
}

void Assistant::AskName(std::string_view name) {
    if (Conversation* shown = Find(name)) WithPanel(*shown, [](AssistantView& view) { view.AskName(); });
}

void Assistant::WithPanel(Conversation& conversation, const std::function<void(AssistantView&)>& work) {
    const Conversation* shown = &conversation;
    std::unique_ptr<AssistantView>& made = m_views[shown];
    if (!made) made = std::make_unique<AssistantView>();
    AssistantView& view = *made; // a conversation that closes while it is drawn leaves its panel in m_dropped until the next frame
    // The panel works with the active conversation, so the one of this tab is the active one while it is drawn. The keyboard
    // and the jump to the end are for the conversation that the person works with.
    const Conversation* focused = &Active();
    const bool isFocused = shown == focused, focus = std::exchange(wantsFocus, wantsFocus && isFocused), end = std::exchange(showsEnd, showsEnd && isFocused);
    m_active = IndexOf(*shown);
    const bool wasRevealing = m_reveals;
    work(view);
    // A panel that opened another conversation, or that asked for its own, made that one the active one.
    if (isFocused || &Active() != shown || (m_reveals && !wasRevealing)) return;
    wantsFocus = wantsFocus || focus, showsEnd = showsEnd || end;
    if (const auto back = std::ranges::find(m_tabs, focused, &std::unique_ptr<Conversation>::get); back != m_tabs.end()) m_active = static_cast<size_t>(back - m_tabs.begin());
}

// ─── Where it is seen ───────────────────────────────────────────────────────

bool Assistant::IsSeen(const Conversation& conversation) const {
    const auto drawn = m_drawn.find(&conversation);
    return drawn != m_drawn.end() && ImGui::GetFrameCount() - drawn->second <= 1;
}

bool Assistant::IsSeen() const { return IsSeen(Active()); }

bool Assistant::IsInCenter(const App& app) const { return IsAgent(app.ActiveDocument()); }

std::string Assistant::TabName(const Conversation& conversation) const {
    int& key = m_keys[&conversation];
    if (key == 0) key = m_nextKey++;
    return std::string(kAgentDocument) + std::to_string(key);
}

const Conversation* Assistant::Find(std::string_view tab) const {
    if (!tab.starts_with(kAgentDocument)) return nullptr;
    const auto found = std::ranges::find_if(m_tabs, [&](const auto& each) { return TabName(*each) == tab; });
    return found == m_tabs.end() ? nullptr : found->get();
}

Conversation* Assistant::Find(std::string_view tab) { return const_cast<Conversation*>(std::as_const(*this).Find(tab)); }

std::string Assistant::TabTitle(std::string_view tab) const {
    const Conversation* conversation = Find(tab);
    return !conversation || conversation->Title().empty() ? "New conversation" : conversation->Title();
}

size_t Assistant::IndexOf(const Conversation& conversation) const {
    return static_cast<size_t>(std::ranges::find(m_tabs, &conversation, &std::unique_ptr<Conversation>::get) - m_tabs.begin());
}

void Assistant::Reveal(App& app, const Conversation& conversation) {
    const std::string name = TabName(conversation);
    if (!std::ranges::contains(app.documents, name, &Document::Name)) {
        // In a group that was just made for it, or beside the other conversations; at the right of the files when there is none.
        const auto chat = std::ranges::find_if(app.documents, &Document::IsChat);
        app.LeavePanels();
        const bool isTaken = !app.TabsOf(app.activeGroup).empty();
        if (isTaken && FindGroup(app.groups, m_chatGroup)) app.FocusGroup(m_chatGroup);
        else if (isTaken && chat != app.documents.end()) app.FocusGroup(chat->group);
        else if (isTaken) app.NewGroup(Side::Right);
    }
    app.OpenDocument(name);
    m_chatGroup = app.activeGroup;
}

void Assistant::FollowTabs(App& app) {
    // Conversations that ended from inside of their panel take their tabs with them.
    for (size_t i = app.documents.size(); i-- > 0;)
        if (app.documents[i].IsChat() && !Find(app.documents[i].Name())) app.CloseDocument(i);
    if (!std::exchange(m_hasTabs, true)) {
        // After the start, every conversation of before has a tab. A window with nothing open shows the start page.
        const std::string front = app.HasDocument() ? app.ActiveDocument()->Name() : "";
        const size_t active = m_active;
        for (const auto& tab : m_tabs)
            if ((!tab->IsNew() || !tab->draft.IsEmpty()) && !std::ranges::contains(app.documents, TabName(*tab), &Document::Name)) Reveal(app, *tab);
        if (!front.empty()) app.OpenDocument(front);
        m_active = active;
    }
    if (std::exchange(m_reveals, false)) return Reveal(app, Active());
    if (const Document* document = app.ActiveDocument(); document && document->IsChat())
        if (const Conversation* shown = Find(document->Name())) m_active = IndexOf(*shown), m_chatGroup = document->group;
}

void Assistant::Toggle(App& app) {
    if (!IsInCenter(app)) return Focus(app);
    if (std::ranges::contains(app.documents, m_document, &Document::Name)) app.OpenDocument(m_document);
}

void Assistant::Focus(App&) { m_reveals = wantsFocus = true; }

void Assistant::ShowAccounts(App& app) {
    Focus(app);
    std::unique_ptr<AssistantView>& made = m_views[&Active()];
    if (!made) made = std::make_unique<AssistantView>();
    made->OpenAccounts(app, *this);
}

const Document* Assistant::WorkedOn(const App& app) const {
    if (const Document* front = app.ActiveDocument(); !front || (!front->IsChat() && !front->IsPanel() && !front->IsPreview())) return front;
    const auto before = std::ranges::find(app.documents, m_document, &Document::Name);
    return before == app.documents.end() ? nullptr : &*before;
}

void Assistant::Mention(App& app) {
    if (const Document* document = WorkedOn(app)) {
        std::string text = (document->path.empty() ? document->file : MentionOf(document->path)) + " ";
        if (auto* code = dynamic_cast<CodeEditor*>(document->editor.get()); code && code->Buffer().HasSelection()) {
            const int from = code->Buffer().SelectionStart().line + 1, to = code->Buffer().SelectionEnd().line + 1;
            text = document->path.contains(' ') ? std::format("{} (lines {} to {}) ", MentionOf(document->path), from, to) : std::format("@{}#{}-{} ", document->path, from, to);
        }
        std::string& draft = Active().draft.text;
        if (!draft.empty() && !draft.ends_with(' ') && !draft.ends_with('\n')) draft += ' ';
        draft += text;
    }
    Focus(app);
}

namespace {

/// What does not work in the document, or in the last messages of the log.
std::string ProblemsOf(const App& app, const Document* document) {
    constexpr size_t kMost = 12;
    std::string text;
    size_t count = 0;
    if (const auto* code = document ? dynamic_cast<const CodeEditor*>(document->editor.get()) : nullptr)
        for (const CodeProblem& problem : code->Problems())
            if (count++ < kMost) text += std::format("- {}:{}: {}\n", code->Path(), problem.line, problem.text);
    if (count) return text;
    for (size_t i = app.log.size(); i-- > 0 && count < kMost;)
        if (app.log[i].level == LogLevel::Error) ++count, text.insert(0, std::format("- {}: {}{}\n", app.log[i].source, app.log[i].text, app.log[i].file.empty() ? "" : std::format(" ({}:{})", app.log[i].file, app.log[i].line)));
    return text;
}

} // namespace

void Assistant::Fix(App& app) {
    const std::string problems = ProblemsOf(app, WorkedOn(app));
    if (problems.empty()) return app.Notify(LogLevel::Info, "Agent", "There is no problem in this document, and no error in the log");
    std::string& draft = Active().draft.text;
    draft += (draft.empty() || draft.ends_with('\n') ? "" : "\n") + ("Fix these problems:\n" + problems);
    Focus(app);
}

bool Assistant::TakeDropped(App& app, const std::vector<fs::path>& files) {
    if (!m_isOpen) return false;
    for (const auto& [conversation, view] : m_views) {
        if (!view->IsOver(ImGui::GetMousePos())) continue;
        m_active = IndexOf(*conversation); // the files go to the conversation that they were dropped on
        view->Attach(app, *this, files);
        return true;
    }
    return false;
}

// ─── Conversations ──────────────────────────────────────────────────────────

void Assistant::Show(size_t index) {
    if (index < m_tabs.size()) m_active = index, m_reveals = true;
}

Conversation& Assistant::New() {
    m_reveals = true;
    return Add();
}

Conversation& Assistant::Add() {
    const Settings& settings = GetSettings();
    auto tab = std::make_unique<Conversation>(shared, m_folder);
    const std::string chosenProvider = settings.Text("agent.provider");
    if (const ProviderSpec* preferred = shared.FindProviderByName(chosenProvider); preferred && !preferred->program.empty()) {
        tab->SetProvider(preferred->id);
    } else if (shared.program.empty()) {
        if (const auto installed = shared.InstalledProviders(); !installed.empty()) tab->SetProvider(installed.front()->id);
    }
    const auto mode = std::min(static_cast<size_t>(settings.Choice("agent.permission")), AgentModes().size() - 1);
    tab->SetMode(AgentModes()[mode].id);
    tab->SetModel(settings.Text("agent.model"));
    if (const int effort = settings.Choice("agent.effort"); effort > 0) tab->SetEffort(settings.Text("agent.effort"));
    m_tabs.push_back(std::move(tab));
    m_active = m_tabs.size() - 1;
    return Active();
}

void Assistant::Close(size_t index) {
    if (index >= m_tabs.size()) return;
    if (!m_tabs[index]->IsNew()) {
        m_closed.push_back(m_tabs[index]->Saved());
        m_closed.back().erase("keeper"); // its program ends with the tab
        if (m_closed.size() > kMostClosed) m_closed.erase(m_closed.begin());
    }
    const Conversation* closed = m_tabs[index].get();
    m_watched.erase(closed);
    m_keys.erase(closed);
    m_drawn.erase(closed);
    if (const auto view = m_views.find(closed); view != m_views.end()) m_dropped.push_back(std::move(view->second)), m_views.erase(view);
    m_tabs.erase(m_tabs.begin() + static_cast<std::ptrdiff_t>(index));
    if (m_active > index || (m_active == index && m_active == m_tabs.size())) m_active = m_active ? m_active - 1 : 0;
    if (m_tabs.empty()) Add(); // there is always one, also without a tab
    shared.hasChanged = true;
}

void Assistant::Close(std::string_view tab) {
    if (const Conversation* conversation = Find(tab)) Close(IndexOf(*conversation));
}

void Assistant::Reopen() {
    if (m_closed.empty()) return;
    Json saved = std::move(m_closed.back());
    m_closed.pop_back();
    saved["goesWith"] = shared.accounts.InUse().Id(); // the project can have another one since it was closed
    New().Restore(saved);
}

void Assistant::Open(const PastConversation& past) {
    const auto open = std::ranges::find_if(m_tabs, [&](const auto& tab) { return tab->Session() == past.session; });
    if (open != m_tabs.end()) return Show(static_cast<size_t>(open - m_tabs.begin()));
    if (!Active().IsNew() || !Active().draft.IsEmpty()) New(); // an empty tab gives its place
    Active().Open(past);
    m_reveals = true;
}

void Assistant::Fork(size_t entry) {
    m_tabs.insert(m_tabs.begin() + static_cast<std::ptrdiff_t>(m_active) + 1, Active().ForkAt(entry));
    ++m_active;
    m_reveals = wantsFocus = true;
}

void Assistant::HandOff(size_t entry, const std::string& targetProviderId) {
    m_tabs.insert(m_tabs.begin() + static_cast<std::ptrdiff_t>(m_active) + 1, Active().HandOffAt(entry, targetProviderId));
    ++m_active;
    m_reveals = wantsFocus = true;
    shared.hasChanged = true;
}

// ─── The ones of before ─────────────────────────────────────────────────────

AccountFolders Assistant::AllFolders() const {
    AccountFolders folders;
    for (const auto& account : shared.accounts.All())
        if (fs::path folder = shared.accounts.FolderOf(*account); !folder.empty()) folders.emplace_back(account->Id(), std::move(folder));
    return folders;
}

void Assistant::LookAtHistory() {
    if (m_looking.IsWorking()) return;
    if (!m_isAskingAgyHistory) {
        m_agyHistoryBuffer.clear();
        m_isAskingAgyHistory = AgyLink::AskConversations(m_agyHistory, shared.AgyOfTheDefaultAccount());
    }
    m_looking.Start([accounts = AllFolders(), folder = m_folder] {
        std::vector<Past> all;
        for (PastConversation& each : ListConversations(accounts, folder)) all.push_back({std::move(each), false});
        return all;
    });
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

// ─── What the person asks ───────────────────────────────────────────────────

std::string Assistant::Seen(App& app) const {
    const Document* document = WorkedOn(app);
    // Its name has no quote inside, so only the end of the line has "].
    return document && GetSettings().On("agent.attach") ? kSeenStart + ("\"" + WithoutFrames(NameFromOutside(document->Name(), kLongestPlace))) + "\"]" : "";
}

std::optional<Attachment> Assistant::Selection(App& app) const {
    const Document* document = WorkedOn(app);
    auto* code = document ? dynamic_cast<CodeEditor*>(document->editor.get()) : nullptr;
    if (!code || !code->Buffer().HasSelection()) return {};
    const int from = code->Buffer().SelectionStart().line + 1, to = code->Buffer().SelectionEnd().line + 1;
    return Attachment{Attachment::Kind::Text, from == to ? std::format("{}:{}", code->Path(), from) : std::format("{}:{}-{}", code->Path(), from, to), code->Buffer().SelectedText(), "", ""};
}

void Assistant::Send(App& app) {
    Conversation& tab = Active();
    if (tab.draft.IsEmpty() || !HasProgram()) return;
    if (MustAskTrust(tab)) return; // the panel shows the question
    Draft draft = std::exchange(tab.draft, {});
    if (GetSettings().On("agent.attach") && !hidesSelection)
        if (std::optional<Attachment> selection = Selection(app); selection && !std::ranges::contains(draft.attachments, selection->name, &Attachment::name)) draft.attachments.push_back(std::move(*selection));
    draft.seen = Seen(app);
    showsEnd = true;
    m_inARow.clear(); // the person is here, so the windows may talk again
    tab.Say(app, std::move(draft));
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

// ─── Accounts ───────────────────────────────────────────────────────────────

void Assistant::UseAccount(App& app, const Account& account, bool now, const std::string& why) {
    // What was said with Claude goes to another company only in the conversation where the person asked for it, and the other way too.
    const bool isOneOnly = !account.service.empty() || !shared.accounts.InUse().service.empty(), isByItself = !why.empty() && account.service.empty();
    std::vector<Conversation*> follow;
    for (const auto& tab : m_tabs) {
        const bool stays = !tab->IsNew() && (isByItself ? tab->HasOtherModel() : tab.get() != &Active() && (isOneOnly || tab->HasOtherModel()));
        if (stays) tab->KeepAccount();
        else follow.push_back(tab.get());
    }
    shared.accounts.Use(account);
    // A project of which nothing is known never begins with a service that is paid for each answer.
    if (why.empty() && account.service.empty()) m_chosen = account.Id();
    shared.hasChanged = true;
    shared.accountNews = why.empty() ? "The account is " + account.name + " now" : why;
    app.Log(LogLevel::Info, "Agent", why.empty() ? "The person chose the account " + account.name : why);
    for (Conversation* tab : follow) tab->FollowAccount(app, now);
}

void Assistant::UseOtherModel(App& app, const std::string& model) {
    Account* account = shared.accounts.OfService(kOpenRouterAccount, "OpenRouter");
    if (!account) return app.Notify(LogLevel::Error, "Agent", "There is no place for the conversations with OpenRouter");
    account->model = model, account->state = Account::State::In, account->detail = NameOfOtherModel(model);
    Active().UseModelOfOthers(model);
    UseAccount(app, *account, false, "OpenRouter answers now, with " + NameOfOtherModel(model));
}

const Account& Assistant::Shown() const {
    const Conversation& tab = *m_tabs[m_active];
    return tab.HasOtherModel() || !shared.accounts.InUse().service.empty() ? tab.GoesOnWith() : shared.accounts.InUse();
}

// ─── Other windows ──────────────────────────────────────────────────────────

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

void Assistant::AskTrust() {
    if (IsAgentInput() || IsTrusted()) return;
    const std::string folder = KeyOf(m_folder);
    std::erase_if(m_trustQuestions, [&](const TrustQuestion& each) { return each.folder == folder; });
    m_trustQuestions.insert(m_trustQuestions.begin(), {folder, "The conversations of this window and those of other windows send messages to each other only between folders that you trust."});
}

std::vector<std::string> Assistant::Works() const {
    const auto counted = [](const std::vector<std::string>& names, const char* one, const char* many) {
        std::string text = std::format("{} {} (", names.size(), names.size() == 1 ? one : many);
        for (size_t i = 0; i < std::min(names.size(), kNamedWorks); ++i) text += (i ? ", " : "") + names[i];
        return text + (names.size() > kNamedWorks ? ", ...)" : ")");
    };
    std::vector<std::string> works;
    for (const auto& tab : m_tabs) {
        std::vector<std::string> parts, agents, commands;
        if (GoesOn(*tab)) parts.emplace_back(tab->Questions().empty() ? "Claude is working" : "Claude waits for your answer");
        for (const RunningAgent& agent : tab->Lines().Agents()) agents.push_back(agent.name.empty() ? agent.about : agent.name);
        for (const BackgroundTask* task : tab->Lines().Background().Shown())
            if (!task->ended) commands.push_back(task->about);
        if (!agents.empty()) parts.push_back(counted(agents, "agent", "agents"));
        if (!commands.empty()) parts.push_back(counted(commands, "command in the background", "commands in the background"));
        if (parts.empty()) continue;
        std::string line = tab->Title().empty() ? "New conversation: " : "\"" + tab->Title() + "\": ";
        for (size_t i = 0; i < parts.size(); ++i) line += (i ? ", " : "") + parts[i];
        works.push_back(std::move(line));
    }
    return works;
}

Json Assistant::Describe() const {
    Json list = Json::array();
    for (const auto& tab : m_tabs) {
        const std::string behind = BackgroundText(tab->Lines().Background().Working());
        const std::string state = !tab->Questions().empty() ? "waits for the person" : tab->IsWorking() ? "working" : tab->IsBlocked() ? "stopped at the limit of the account" : tab->WasCutOff() || tab->CanContinue() ? "interrupted" : !behind.empty() ? behind : "idle";
        Json each = {{"title", tab->Title().empty() ? "New conversation" : tab->Title()}, {"session", tab->Session()}, {"account", shared.accounts.InUse().name}, {"state", state}};
        if (tab.get() == &Active()) each["active"] = true;
        list.push_back(std::move(each));
    }
    return list;
}

int& Assistant::InARow(const OtherWindow& other) {
    std::string key = KeyOf(other.folder);
    std::ranges::transform(key, key.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); }); // as the person opened it, once so and once so
    return m_inARow[other.editor + " " + key];
}

Json Assistant::TakeMessage(App& app, const OtherWindow& from, const std::string& project, const std::string& text, const std::string& session, int inARow) {
    if (const std::string problem = WhyNoMessages(from); !problem.empty()) throw std::runtime_error(problem);
    const auto found = session.empty() ? m_tabs.begin() + static_cast<std::ptrdiff_t>(m_active) : std::ranges::find_if(m_tabs, [&](const auto& tab) { return tab->Session() == session; });
    if (found == m_tabs.end()) throw std::runtime_error("No open conversation there has the session " + session + ". The operation windows lists them");
    Conversation& tab = **found;
    if (!HasProgram()) throw std::runtime_error("No agent CLI (Claude Code or Antigravity) is on this computer");
    if (!tab.Questions().empty()) throw std::runtime_error("That conversation has a question that only the person answers. Try again after it");
    if (tab.IsBlocked()) throw std::runtime_error("That conversation stopped at the limit of its account, and the person chooses how it goes on");
    // Each window counts, and the smaller one is right: the person wrote in that window since then.
    int& count = InARow(from);
    const int next = std::min(count + 1, inARow);
    if (next > kMostInARow) throw std::runtime_error(std::format("{} messages went between these two windows without a word of the person. Tell the person what you need, and wait until they write in one of the two", kMostInARow));
    const bool wasWorking = tab.IsWorking();
    if (!tab.Relay(app, project, text)) throw std::runtime_error("The agent does not start in that window. It shows the reason to the person");
    count = next;
    const double seconds = GetSettings().Number("agent.join-messages");
    const std::string state = tab.CountRelayed() > 0 && seconds > 0 ? std::format("It waits up to {:.0f} s there, so that messages that come one after the other go in together. It goes in sooner when the person writes", seconds)
                              : wasWorking                    ? "It was working, and reads the message as soon as it can"
                                                              : "It began to work on the message";
    return {{"delivered", true}, {"conversation", tab.Title()}, {"session", tab.Session()}, {"state", state}, {"inARow", count}};
}

// ─── For the checks ─────────────────────────────────────────────────────────

Json Assistant::Tokens() const {
    Json all = Json::array();
    for (const auto& tab : m_tabs) {
        const Timeline& lines = tab->Lines();
        for (const auto& [tool, count] : lines.Tokens()) {
            const auto running = std::ranges::find(lines.Agents(), tool, &RunningAgent::tool);
            const ChatEntry* entry = lines.FindTool(tool);
            const bool isAgent = !tool.empty(), isWorking = isAgent ? running != lines.Agents().end() : tab->IsWorking();
            const std::string name = !isAgent ? "main" : entry ? AgentNameOf(entry->tool) : isWorking ? running->name : "Agent";
            const TokenUse& use = count.Total();
            Json each = {{"name", name}, {"in", use.input}, {"out", use.output}, {"cache", use.cache}, {"context", count.Context()}, {"working", isWorking}, {"conversation", tab->Title()}, {"session", tab->Session()}};
            if (isAgent && isWorking) each["seconds"] = std::max<int64_t>(0, Now() - running->started), each["doing"] = running->doing;
            all.push_back(std::move(each));
        }
    }
    return all;
}

Json Assistant::Keeps() const {
    Json all = Json::array();
    for (const auto& tab : m_tabs)
        if (std::string session = tab->KeptSession(); !session.empty()) all.push_back(std::move(session));
    return all;
}

bool Assistant::TypesSecret() const {
    return std::ranges::any_of(m_views, [](const auto& each) { return each.second->TypesSecret(); });
}

std::string Assistant::State() const {
    if (!m_isOpen) return "\"agentTabs\":0";
    using Kind = ChatEntry::Kind;
    const Conversation& tab = Active();
    const auto list = [](const auto& items, auto name) {
        std::string text;
        for (const auto& item : items)
            if (const std::string each = name(item); !each.empty()) text += (text.empty() ? "" : ",") + each;
        return "[" + text + "]";
    };
    const std::vector<ChatEntry>& entries = tab.Lines().Entries();
    const auto last = std::ranges::find_if(entries.rbegin(), entries.rend(), [](const ChatEntry& entry) { return entry.kind != Kind::Tool && entry.kind != Kind::Thinking; });
    constexpr const char* kTools[] = {"writing", "working", "asking", "done", "failed", "refused"};
    constexpr const char* kAccounts[] = {"unknown", "in", "out", "failed"};
    constexpr const char* kKinds[] = {"person", "text", "thinking", "tool", "local", "notice", "problem", "relayed"};
    std::string text = std::format("\"agentTabs\":{},\"agentActive\":{},\"agentMessages\":{},\"agentWaiting\":{},\"agentAnswering\":{},\"agentLast\":{},\"agentTitle\":{},\"agentSession\":{}", m_tabs.size(), m_active,
                                   entries.size(), tab.Questions().size(), tab.IsWorking(), Quoted(last == entries.rend() ? "" : last->text), Quoted(tab.Title()), Quoted(tab.Session()));
    text += std::format(",\"agentMode\":{},\"agentModel\":{},\"agentEffort\":{},\"agentProvider\":{},\"agentBlocked\":{},\"agentLeaving\":{},\"agentDraft\":{},\"agentQueue\":{},\"agentRelayed\":{},\"agentContext\":{:.0f},\"agentTodos\":{}", Quoted(tab.Mode()),
                        Quoted(tab.Model()), Quoted(tab.Effort()), Quoted(tab.ProviderId()), tab.IsBlocked(), tab.WillLeave(), Quoted(tab.draft.text), tab.Queue().size(), tab.CountRelayed(), tab.Context().Share() * 100, tab.Lines().Todos().size());
    text += ",\"agentProviders\":" + list(shared.InstalledProviders(), [](const ProviderSpec* spec) { return Quoted(spec->id); });
    text += ",\"agentRunningFaces\":{" + [&] {
        std::string faces;
        for (const RunningAgent& agent : tab.Lines().Agents()) faces += (faces.empty() ? "" : ",") + Quoted(agent.name) + ":" + Quoted(FaceOf(agent.name).Code());
        return faces;
    }() + "}";
    text += ",\"agentRunning\":" + list(tab.Lines().Agents(), [&](const RunningAgent& agent) { return Quoted(agent.name + ": " + agent.doing); });
    text += ",\"agentBackground\":" + list(tab.Lines().Background().Shown(), [](const BackgroundTask* task) { return Quoted(task->about + ": " + StateText(*task)); });
    text += ",\"agentTokens\":" + Tokens().dump(-1, ' ', false, Json::error_handler_t::replace);
    text += std::format(",\"agentSize\":{},\"agentIsLong\":{}", tab.Size(), tab.IsLong());
    text += ",\"agentAfresh\":" + Quoted(tab.WhyAfresh());
    text += ",\"agentSteps\":" + list(entries, [&](const ChatEntry& entry) { return entry.kind == Kind::Tool ? Quoted(entry.tool.name + " " + kTools[static_cast<int>(entry.tool.state)]) : std::string(); });
    text += ",\"agentLines\":" + list(entries, [&](const ChatEntry& entry) { return entry.kind == Kind::Tool ? std::string() : Quoted(std::string(kKinds[static_cast<int>(entry.kind)]) + ": " + entry.text); });
    text += ",\"agentAccount\":" + Quoted(shared.accounts.InUse().name) + ",\"agentStatus\":" + Quoted(StatusText(shared.accounts.InUse())) + ",\"agentAutomatic\":" + (shared.accounts.isAutomatic ? "true" : "false");
    text += ",\"agentOther\":" + Quoted(tab.HasOtherModel() ? OtherModelText(tab) : "") + ",\"agentOtherKey\":" + (shared.others.HasKey() ? "true" : "false");
    text += ",\"agentAccounts\":" + list(shared.accounts.All(), [&](const auto& account) { return Quoted(account->name + " " + kAccounts[static_cast<int>(account->state)] + (account->FullUntil(Now()) ? " full" : "") + (account->isOn ? "" : " off") + (account->isLoggingIn ? " waiting" : "")); });
    text += ",\"agentLimits\":" + std::to_string(std::ranges::count_if(shared.accounts.All(), [](const auto& account) { return account->limitsRead != 0; }));
    text += ",\"agentHistory\":" + list(m_history, [](const Past& past) { return past.isArchived ? std::string() : Quoted(past.conversation.title); });
    text += ",\"agentTrustAsks\":" + list(m_trustQuestions, [](const TrustQuestion& each) { return Quoted(each.folder); });
    text += ",\"agentWorkingTabs\":" + std::to_string(std::ranges::count_if(m_tabs, [](const auto& each) { return each->IsWorking(); }));
    text += std::format(",\"agentSeen\":{},\"agentUnread\":{}", IsSeen(), std::ranges::count_if(m_tabs, [](const auto& each) { return each->hasNews; }));
    const auto view = m_views.find(&tab);
    return text + "," + (view == m_views.end() ? AssistantView().State() : view->second->State());
}

} // namespace next
