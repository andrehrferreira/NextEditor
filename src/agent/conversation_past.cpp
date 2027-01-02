#include "agent/conversation.h"
#include "agent/conversation_parts.h"
#include "agent/handoff.h"
#include "agent/mentions.h"
#include "agent/relay.h"
#include "app/app.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include "remote/keepers.h"
#include "settings/settings.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <ranges>
#include <utility>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

/// Enough for the last hours of a long conversation. The rest is read when the person asks for it.
constexpr uintmax_t kLargestRead = 24 * 1024 * 1024;
/// Names in the file of the editor, in the order of Attachment::Kind.
constexpr std::string_view kAttachments[] = {"file", "picture", "text"};

} // namespace

Json Conversation::Saved() const {
    Json saved = {{"session", m_session}, {"account", m_account}, {"title", m_title}, {"named", m_isNamed}, {"earlier", m_earlier}, {"mode", m_mode}, {"model", m_model}, {"effort", m_effort}};
    if (m_providerId != "claude") saved["provider"] = m_providerId;
    if (m_session.empty() && !m_file.empty()) saved["from"] = PathText(m_file.stem()); // a fork that said nothing yet
    if (!m_file.empty() && GoesOnWith().Id() != m_account) saved["goesWith"] = GoesOnWith().Id(); // chosen, and nothing was said there yet
    if (m_cut) saved["cut"] = *m_cut;
    if (!m_otherModel.empty()) saved["otherModel"] = m_otherModel;
    if (m_cost > 0) saved["cost"] = m_cost;
    saved["id"] = m_id;
    if (own) saved["agent"] = own->Saved();
    if (!m_briefId.empty()) saved["briefId"] = m_briefId;
    if (m_hasBriefStart) saved["hasBriefStart"] = true;
    if (m_isToldToShare) saved["toldToShare"] = true;
    if (m_work.State() != Work::Rest::None) saved["work"] = m_work.Saved();
    // What was sent and not read yet is lost with the process, so it is kept as something still to be sent.
    std::string text;
    Json attachments = Json::array();
    const auto add = [&](const Draft& each) {
        text += (text.empty() || each.text.empty() ? "" : "\n") + each.text;
        for (const Attachment& attachment : each.attachments)
            attachments.push_back({{"kind", kAttachments[static_cast<size_t>(attachment.kind)]}, {"name", attachment.name}, {"text", attachment.text}, {"data", attachment.data}, {"media", attachment.media}});
    };
    Json relayed = Json::array(); // never in the box of the person, who did not write it
    const auto addRelayed = [&](const auto& messages) {
        for (const auto& [from, whole] : messages) relayed.push_back({{"from", from}, {"text", whole}});
    };
    const auto addAll = [&](const std::vector<Queued>& messages) {
        for (const Queued& message : messages)
            add(message.draft), addRelayed(message.relayed);
    };
    if (!m_isTaken) addAll(m_open);
    if (m_briefPending) add(m_briefPending->draft), addRelayed(m_briefPending->relayed);
    addAll(m_queue);
    addRelayed(m_relayed);
    if (!relayed.empty()) saved["relayed"] = std::move(relayed);
    // What the editor says for the person is not in the draft, so the next start says it again. A message of the person goes from the draft by itself.
    const bool isOnlyUnsent = m_isUnsent && std::ranges::none_of(m_open, [](const Queued& message) { return message.draft.IsEmpty() && message.relayed.empty(); });
    const bool waitsInWork = m_isAtCeiling && !isOnlyUnsent;
    if (m_wasCutOff || (m_isBlocked && !isOnlyUnsent)) saved["interrupted"] = true;
    if (isOnlyUnsent && draft.IsEmpty()) saved["sends"] = true;
    if (m_wasAlone) saved["alone"] = true;
    add(draft);
    saved["draft"] = std::move(text);
    if (!attachments.empty()) saved["attachments"] = std::move(attachments);
    // A restart ends the process in the middle of the work, and the next start goes on with it.
    if (m_isWorking || m_goesOnAfterStart || m_isToldToGoOn || waitsInWork || std::ranges::any_of(m_timeline.Agents(), &RunningAgent::ComesAlong)) {
        Json lost = Json::array(); // it may end again before it went on
        for (const LostAgent& agent : m_lostAgents) lost.push_back({{"name", agent.name}, {"id", agent.id}});
        if (!m_isTaken)
            for (const LostAgent& agent : m_toldAgents) lost.push_back({{"name", agent.name}, {"id", agent.id}});
        for (const RunningAgent& agent : m_timeline.Agents())
            if (agent.ComesAlong()) lost.push_back({{"name", agent.name}, {"id", agent.task}});
        saved["working"] = true, saved["lost"] = std::move(lost);
    }
    if (m_isHelper) saved["helper"] = true;
    if (m_comesBack) saved.update(m_before);
    if (const KeptProcess* kept = m_link ? std::as_const(*m_link).Kept() : nullptr; kept && !m_nextSession.empty()) {
        // The draft above has all that was not read, for a window that finds no process. One that finds it takes the messages apart again.
        Json queue = Json::array(), answered = Json::array();
        const auto wait = [&](const Queued& message) {
            queue.push_back({{"id", message.id}, {"text", message.draft.text}, {"attachments", message.draft.attachments.size()}, {"relayed", message.relayed.size()}, {"held", message.isHeld}});
            if (message.draft.IsEmpty() && message.relayed.empty()) queue.back()["content"] = message.content; // the editor said it
        };
        if (!m_isTaken) std::ranges::for_each(m_open, wait);
        std::ranges::for_each(m_queue, wait);
        for (const auto& [request, tool] : m_answered) answered.push_back({request, tool});
        saved["keeper"] = {{"id", kept->Keeper()}, {"window", OwnId()}, {"born", OwnBirth()}, {"ready", m_link->IsReady()}, {"session", m_nextSession}, {"account", m_processAccount}, {"bypass", m_canBypass}, {"steps", m_handsIn}, {"line", m_restLine}, {"answered", std::move(answered)}, {"queue", std::move(queue)}, {"draft", draft.text}};
    } else if (m_elsewhere.is_object()) {
        saved["keeper"] = m_elsewhere; // for the next window, when the first is gone
    }
    return saved;
}

void Conversation::LinesAreSaved() {
    if (KeptProcess* kept = m_link ? m_link->Kept() : nullptr; kept && m_restLine > m_savedLine) kept->Have(m_savedLine = m_restLine);
}

void Conversation::Leave() {
    // Before it is ready it got no message, and the next window would only end it.
    if (KeptProcess* kept = m_link ? m_link->Kept() : nullptr; kept && !m_nextSession.empty() && m_link->IsReady()) kept->Leave();
}

void Conversation::Restore(const Json& saved, bool goesOn) {
    m_isNamed = FlagOf(saved, "named"), m_isHelper = FlagOf(saved, "helper");
    const std::string savedProvider = TextOf(saved, "provider");
    m_providerId = savedProvider.empty() ? "claude" : savedProvider;
    m_mode = TextOf(saved, "mode"), m_model = TextOf(saved, "model"), m_effort = TextOf(saved, "effort");
    for (const Json& each : PartOf(saved, "earlier"))
        if (each.is_string()) m_earlier.push_back(each.get<std::string>());
    m_otherModel = TextOf(saved, "otherModel"), m_cost = NumberOf(saved, "cost");
    if (const std::string briefId = TextOf(saved, "briefId"); !briefId.empty()) m_briefId = briefId;
    if (const std::string id = TextOf(saved, "id"); !id.empty()) m_id = id;
    if (const Json& agent = PartOf(saved, "agent"); agent.is_object()) own = OwnAgent::From(agent);
    if (own && !goesOn) own->LeaveHere("The editor was closed while it worked.");
    m_hasBriefStart = FlagOf(saved, "hasBriefStart"), m_isToldToShare = FlagOf(saved, "toldToShare");
    m_work.Restore(PartOf(saved, "work"));
    draft.text = TextOf(saved, "draft");
    for (const Json& each : PartOf(saved, "attachments")) {
        const auto kind = std::ranges::find(kAttachments, TextOf(each, "kind"));
        if (kind != std::end(kAttachments)) draft.attachments.push_back({static_cast<Attachment::Kind>(kind - std::begin(kAttachments)), TextOf(each, "name"), TextOf(each, "text"), TextOf(each, "data"), TextOf(each, "media")});
    }
    for (const Json& each : PartOf(saved, "relayed")) { // an editor of before may have written it, so it gets the frame of now
        const std::string from = NameFromOutside(TextOf(each, "from")), whole = TextOf(each, "text");
        m_relayed.emplace_back(from, whole.starts_with(kFromAgent) || ReadOrder(whole) || IsOfOwnAgent(whole) ? whole : RelayText(from, SentText(whole))); // no editor of before wrote one of another agent
    }
    const std::string session = TextOf(saved, "session"), account = TextOf(saved, "account");
    const bool beginsAgain = own && own->state == OwnAgent::State::Works && session.empty() && !own->next.empty();
    if (beginsAgain) own->state = OwnAgent::State::Waits;
    if (own && (own->IsOver() || beginsAgain)) m_relayed.clear(), m_relayedPictures.clear();
    m_sendsDraft = goesOn && FlagOf(saved, "sends");
    if (m_providerId != "claude") {
        if (IsFree(m_mode) && !GetSettings().On("agent.bypass")) m_mode = "default";
        m_session = session;
        m_title = TextOf(saved, "title");
        m_needsLoad = !m_session.empty();
        if (!goesOn) m_work.LeaveHere();
        m_isAtLimit = m_work.LimitUntil() > 0;
        m_goesOnAfterStart = goesOn && m_needsLoad && FlagOf(saved, "working");
        if (!m_goesOnAfterStart && m_needsLoad && (FlagOf(saved, "working") || FlagOf(saved, "interrupted"))) WaitsToGoOn();
        return;
    }
    // A second window with the same folder leaves the conversation to the first, which is still there.
    const Json& kept = PartOf(saved, "keeper");
    const bool isElsewhere = IsInAnotherWindow(kept);
    if (!isElsewhere && TakeProcess(saved, goesOn)) return void(m_sendsDraft = false); // it has the messages one by one
    if (!goesOn) m_work.LeaveHere(); // the person closed the window, so nothing was cut off
    m_isAtLimit = m_work.LimitUntil() > 0;
    const Account* owner = m_shared.accounts.Find(account);
    if (!owner) return;
    PastConversation past;
    past.session = session, past.account = account, past.title = TextOf(saved, "title");
    past.file = FindConversation(m_shared.accounts.FolderOf(*owner), session.empty() ? TextOf(saved, "from") : session);
    if (!session.empty()) m_shared.written.insert(session);
    if (past.file.empty()) return;
    const Json& chosen = PartOf(saved, "goesWith");
    m_goesWith = chosen.is_string() ? chosen.get<std::string>() : account;
    if (const Json& cut = PartOf(saved, "cut"); cut.is_string()) m_cut = cut.get<std::string>();
    const bool wasAlone = !isElsewhere && (FlagOf(saved, "alone") || KeptProcess::WasAlone(m_shared.store, TextOf(kept, "id")));
    const bool wasCut = goesOn && !wasAlone && !isElsewhere && FlagOf(saved, "working");
    if (wasCut)
        for (const Json& each : PartOf(saved, "lost"))
            m_lostAgents.push_back(each.is_string() ? LostAgent{each.get<std::string>(), ""} : LostAgent{TextOf(each, "name"), TextOf(each, "id")});
    m_goesOnAfterStart = wasCut && !m_work.IsStuck(); // one that stood still beside an agent stays so, and the next message says which agents ended
    m_wasCutOff = !wasCut && !isElsewhere && ((FlagOf(saved, "working") && (!goesOn || wasAlone)) || FlagOf(saved, "interrupted"));
    m_wasAlone = wasAlone && m_wasCutOff;
    Open(past);
    if (isElsewhere) m_elsewhere = kept, m_elsewhere.erase("refused"), m_elsewhere.erase("taken");
}

bool Conversation::TakeProcess(const Json& saved, bool goesOn) {
    const Json& kept = PartOf(saved, "keeper");
    if (!kept.is_object()) return false;
    std::unique_ptr<AgentLink> link = MakeAgentLink(AgentProtocol::Claude);
    if (!link->Attach(TextOf(kept, "id"), static_cast<uint64_t>(NumberOf(kept, "line")))) return false;
    const Account* account = m_shared.accounts.Find(TextOf(kept, "account"));
    if (!account || !FlagOf(kept, "ready")) return link->End(), false; // before it was ready it got no message, so a new one takes its place
    m_link = std::move(link);
    m_nextSession = TextOf(kept, "session"), m_processAccount = account->Id(), m_canBypass = FlagOf(kept, "bypass"), m_handsIn = FlagOf(kept, "steps");
    m_restLine = m_savedLine = static_cast<uint64_t>(NumberOf(kept, "line"));

    m_session = TextOf(saved, "session"), m_account = TextOf(saved, "account"), m_title = TextOf(saved, "title");
    if (const Account* owner = m_shared.accounts.Find(m_account)) m_file = FindConversation(m_shared.accounts.FolderOf(*owner), m_session.empty() ? TextOf(saved, "from") : m_session);
    if (const Json& cut = PartOf(saved, "cut"); cut.is_string()) m_cut = cut.get<std::string>();
    if (const Json& chosen = PartOf(saved, "goesWith"); chosen.is_string()) m_goesWith = chosen.get<std::string>();
    else m_goesWith = m_processAccount;
    KeepFile();
    m_nextFile = m_file.empty() ? m_file : NextFile(m_file, m_shared.accounts.FolderOf(*account), m_nextSession);

    draft.text = TextOf(kept, "draft");
    const auto take = [](auto& from, const Json& message, const char* name) {
        const auto end = from.begin() + static_cast<std::ptrdiff_t>(std::min(static_cast<size_t>(NumberOf(message, name)), from.size()));
        std::remove_reference_t<decltype(from)> taken(std::make_move_iterator(from.begin()), std::make_move_iterator(end));
        from.erase(from.begin(), end);
        return taken;
    };
    for (const Json& each : PartOf(kept, "queue")) {
        Queued message{TextOf(each, "id"), PartOf(each, "content"), {TextOf(each, "text"), take(draft.attachments, each, "attachments"), ""}, FlagOf(each, "held"), take(m_relayed, each, "relayed")};
        if (!message.content.is_array()) {
            message.content = message.draft.IsEmpty() ? Json::array() : ContentOf(message.draft);
            for (size_t i = 0; i < message.relayed.size(); ++i) message.content.insert(message.content.begin() + static_cast<std::ptrdiff_t>(i), TextBlock(message.relayed[i].second));
        }
        m_queue.push_back(std::move(message));
    }
    for (const Json& each : PartOf(kept, "answered"))
        if (each.is_array() && each.size() == 2 && each[0].is_string() && each[1].is_string()) m_answered.emplace_back(each[0], each[1]);
    if (!m_session.empty()) m_shared.written.insert(m_session);
    if (!m_file.empty()) m_reading.Start([file = m_file] { return ReadTranscript(file, kLargestRead); });
    m_before = Json::object(), m_goesOnWithout = goesOn;
    for (const char* name : {"working", "lost", "interrupted"})
        if (saved.contains(name)) m_before[name] = saved[name];
    m_workingSince = ImGui::GetTime();
    return m_comesBack = true;
}

void Conversation::GoOnWithout(bool goesOn) {
    KeepFile();
    Json saved = Saved();
    saved["alone"] = FlagOf(saved, "alone") || KeptProcess::WasAlone(m_shared.store, TextOf(PartOf(saved, "keeper"), "id"));
    Json keeper = PartOf(saved, "keeper");
    saved.erase("keeper");
    const KeptProcess* kept = m_link ? std::as_const(*m_link).Kept() : nullptr;
    const bool isRefused = kept && kept->IsRefused(); // its program still works, and two would write the same conversation
    CloseProcess();
    m_earlier.clear(), m_relayed.clear(), m_relayedPictures.clear(), m_toldShut.clear(), m_queue.clear(), m_answered.clear(), m_lostAgents.clear();
    m_session.clear(), m_account.clear(), m_file.clear(), m_title.clear();
    m_cut.reset(), m_goesWith.reset(), draft = {};
    m_leaves = false;
    Restore(saved, goesOn && !isRefused);
    if (isRefused) keeper["refused"] = true, m_elsewhere = std::move(keeper), m_wasCutOff = m_wasAlone = false;
    Changed();
}

void Conversation::ComeBack(App& app) {
    const bool isAlive = m_link->IsRunning(); // asked before reading, so that the last lines are not lost
    std::ranges::move(m_link->Read(), std::back_inserter(m_back));
    const KeptProcess& kept = *m_link->Kept();
    if (!kept.Id()) return isAlive ? void() : GoOnWithout(m_goesOnWithout);
    if (isAlive && kept.LastLine() < kept.LastBefore()) return;

    // The file of Claude Code can have a part of what the process says now, so the screen begins again where that begins.
    std::set<std::string> said;
    for (const Json& message : m_back) {
        const std::string type = TextOf(message, "type");
        if ((type != "user" && type != "assistant") || !TextOf(message, "parent_tool_use_id").empty()) continue;
        said.insert(TextOf(message, "uuid"));
        for (const Json& part : PartOf(PartOf(message, "message"), "content")) said.insert(TextOf(part, "id"));
    }
    said.erase("");
    const std::vector<ChatEntry>& entries = m_timeline.Entries();
    const auto first = std::ranges::find_if(entries, [&](const ChatEntry& entry) { return said.contains(entry.id) || said.contains(entry.tool.id); });
    if (first != entries.end()) m_timeline.CutFrom(static_cast<size_t>(first - entries.begin()));

    // What was asked and is over: it was answered or taken back, or the same tool went on after it.
    std::set<std::string> over, went;
    for (const auto& [request, tool] : m_answered) over.insert(request);
    for (const Json& message : m_back | std::views::reverse) {
        const std::string type = TextOf(message, "type");
        if (type == "control_cancel_request") over.insert(TextOf(message, "request_id"));
        if (type == "control_request")
            if (const std::string tool = TextOf(PartOf(message, "request"), "tool_use_id"); !tool.empty() && !went.insert(tool).second) over.insert(TextOf(message, "request_id"));
        if (type != "user") continue;
        for (const Json& part : PartOf(PartOf(message, "message"), "content"))
            if (const std::string tool = TextOf(part, "tool_use_id"); !tool.empty()) went.insert(tool);
    }
    for (const Json& message : std::exchange(m_back, {})) {
        if (TextOf(message, "type") == "control_request" && over.contains(TextOf(message, "request_id"))) continue;
        Take(app, message);
        const std::string id = TextOf(message, "uuid");
        if (TextOf(message, "type") != "user" || !FlagOf(message, "isReplay") || std::ranges::contains(m_open, id, &Queued::id)) continue;
        // The window before this one had it, and it may have to go again.
        const auto shown = std::ranges::find_if(entries, [&](const ChatEntry& entry) { return entry.kind == Kind::Person && entry.id == id; });
        m_open.push_back({id, PartOf(PartOf(message, "message"), "content"), shown == entries.end() ? Draft() : Draft{shown->text, shown->attachments, ""}});
    }
    for (const Queued& message : m_queue)
        if ((!message.draft.IsEmpty() || !message.relayed.empty()) && std::ranges::none_of(entries, [&](const ChatEntry& entry) { return entry.id == message.id; })) Show(message);
    if (!m_isWorking && !m_queue.empty() && !m_queue.front().isHeld) { // the process has it and did not begin to read it
        BeginTurn();
        m_open.push_back(std::move(m_queue.front())), m_queue.erase(m_queue.begin());
        m_isTaken = false;
    }
    m_comesBack = false;
    if (!m_questions.empty() && !kept.TakesInput()) { // it was alone for too long, and an answer does not reach it
        CloseProcess();
        EndTurn();
        m_wasCutOff = true;
    } else if (!m_isWorking) {
        AskMeters();
    }
    app.Log(LogLevel::Info, "Agent", "Claude Code went on without the window, which has it again");
}

void Conversation::Open(const PastConversation& past) {
    if (past.account == "antigravity") {
        CloseProcess();
        m_providerId = "antigravity";
        m_session = past.session;
        m_account.clear();
        m_file.clear();
        m_title = past.title;
        m_timeline.Clear();
        m_needsLoad = !m_session.empty();
        return;
    }
    m_providerId = "claude";
    m_session = past.session, m_account = past.account, m_file = past.file, m_title = past.title;
    m_reading.Start([file = m_file] { return ReadTranscript(file, kLargestRead); });
}

void Conversation::ReadAll() {
    if (!m_file.empty() && !m_isWorking) m_reading.Start([file = m_file] { return ReadTranscript(file, 0); });
}

void Conversation::TakePast(const ReadConversation& read) {
    m_timeline.Clear();
    for (const Json& message : read.messages) m_timeline.Take(message, true);
    m_timeline.EndTurn();
    if (m_cut) { // it went back, or it is a fork, and goes on only from there
        const std::vector<ChatEntry>& entries = m_timeline.Entries();
        const auto first = std::ranges::find_if(entries, [&](const ChatEntry& entry) { return (entry.kind == Kind::Person || entry.kind == Kind::Relayed) && entry.before == *m_cut; });
        if (first != entries.end()) m_timeline.CutFrom(static_cast<size_t>(first - entries.begin()));
    }
    m_isCut = read.isCut;
    // The start of a long file is not read, so its first message is not there to make the title.
    if (!m_isNamed) m_title = read.hasName || m_title.empty() || !read.isCut ? read.title : ShortTitle(m_title);
    if (!read.problem.empty()) m_timeline.Add(Kind::Problem, read.problem);
    if (m_wasAlone) m_timeline.Add(Kind::Notice, "Claude Code was without a window for too long, so it ended. It stopped here and goes on with your next message");
    if (FlagOf(m_elsewhere, "refused")) m_timeline.Add(Kind::Notice, "Another window or another copy of the editor has this conversation, and its Claude Code still works here. Your next message ends that one and goes on in this window");
}

void Conversation::RewindFiles(App& app, size_t index, bool isAll) {
    if (index >= m_timeline.Entries().size() || m_isWorking) return;
    if (m_providerId != "claude") {
        if (isAll) return void(m_rewinds = index);
        m_timeline.Add(Kind::Notice, ProviderName() + " does not expose file checkpoint rewind");
        return;
    }
    if (!Start(app) || !m_link) return;
    m_link->AskControl({{"subtype", "rewind_files"}, {"user_message_id", m_timeline.Entries()[index].id}}, [this, index, isAll](const Json& answer, const std::string& problem) {
        if (!problem.empty() || !FlagOf(answer, "canRewind")) {
            const std::string reason = problem.empty() ? TextOf(answer, "error") : problem;
            return void(m_timeline.Add(Kind::Problem, "The files were not changed. " + (reason.empty() ? "Claude Code has no copy of them from that moment" : reason)));
        }
        if (isAll) return void(m_rewinds = index); // the process that answers now ends with it, so not in the middle of its answer
        const size_t files = PartOf(answer, "filesChanged").size();
        m_timeline.Add(Kind::Notice, files ? std::format("{} file{} as before that message", files, files == 1 ? " is" : "s are") : "No file had changed since that message");
    });
}

Draft Conversation::RewindTo(size_t index) {
    if (index >= m_timeline.Entries().size() || m_isWorking || m_comesBack) return {};
    const ChatEntry entry = m_timeline.Entries()[index];
    const auto isBeside = [&](const ChatEntry& other) { return other.kind == Kind::Relayed && !entry.id.empty() && other.id == entry.id; };
    while (index > 0 && isBeside(m_timeline.Entries()[index - 1])) --index; // it is one message with what came from other windows, and goes whole
    CloseProcess();
    if (m_providerId != "claude") m_session.clear();
    m_cut = entry.before;
    m_open.clear();
    m_isBlocked = false;
    m_timeline.CutFrom(index);
    if (m_providerId != "claude" && !m_timeline.Entries().empty())
        m_handoff = BuildHandoff(m_timeline, ProviderName());
    m_context = {};
    return {entry.text, entry.attachments, ""};
}

std::unique_ptr<Conversation> Conversation::ForkAt(size_t index) const {
    auto fork = std::make_unique<Conversation>(m_shared, m_folder);
    fork->m_providerId = m_providerId;
    fork->m_timeline = m_timeline;
    fork->m_file = m_file, fork->m_account = m_account, fork->m_goesWith = m_goesWith;
    fork->m_mode = m_mode, fork->m_model = m_model, fork->m_effort = m_effort;
    fork->m_title = m_title, fork->m_isNamed = m_isNamed;
    fork->m_briefId = m_briefId;
    fork->m_hasBriefStart = m_hasBriefStart, fork->m_isToldToShare = m_isToldToShare;
    fork->m_timeline.LeaveAgents();
    if (index >= m_timeline.Entries().size()) {
        fork->m_cut = m_timeline.Last();
        if (m_providerId != "claude" && !fork->m_timeline.Entries().empty())
            fork->m_handoff = BuildHandoff(fork->m_timeline, ProviderName());
        return fork;
    }
    const ChatEntry& entry = m_timeline.Entries()[index];
    fork->m_cut = entry.before;
    fork->draft = {entry.text, entry.attachments, ""};
    fork->m_timeline.CutFrom(index);
    if (m_providerId != "claude" && !fork->m_timeline.Entries().empty())
        fork->m_handoff = BuildHandoff(fork->m_timeline, ProviderName());
    return fork;
}

std::unique_ptr<Conversation> Conversation::HandOffAt(size_t index, const std::string& targetProviderId) const {
    auto next = std::make_unique<Conversation>(m_shared, m_folder);
    next->m_providerId = targetProviderId;
    next->m_mode = m_mode == "plan" ? m_mode : "default";
    next->m_title = m_title;
    next->m_isNamed = m_isNamed;
    next->m_briefId = m_briefId;
    next->m_hasBriefStart = false;
    next->m_timeline = m_timeline;
    next->m_timeline.EndTurn();
    if (index < next->m_timeline.Entries().size()) next->m_timeline.CutFrom(index + 1);
    next->m_handoff = BuildHandoff(next->m_timeline, ProviderName());
    if (!next->m_handoff.empty())
        next->m_timeline.Add(Kind::Notice, std::format("Handed off from {} to {} — prior context will be sent with your next message", ProviderName(), next->ProviderName()));
    return next;
}

} // namespace next
