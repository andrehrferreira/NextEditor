#include "agent/conversation.h"
#include "agent/agent_words.h"
#include "agent/mentions.h"
#include "agent/relay.h"
#include "app/app.h"
#include "code/editor_code.h"
#include "platform/agent_ceiling.h"
#include "platform/files.h"
#include "platform/guard.h"
#include "platform/host.h"
#include "settings/settings.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <imgui.h>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

/// Enough for the last hours of a long conversation. The rest is read when the person asks for it.
constexpr uintmax_t kLargestRead = 24 * 1024 * 1024;
/// A conversation that somebody else wrote to since then may still be open there. Two writers would ruin its file.
constexpr auto kOthersWork = std::chrono::minutes(2);
/// After this long without stopping, the person is told that only the end of its process stops it.
constexpr double kStopsWithin = 6;
/// Names in the file of the editor, in the order of Attachment::Kind.
constexpr std::string_view kAttachments[] = {"file", "picture", "text"};
/// Name of what Claude Code asks the editor before each tool that reads or changes a file.
constexpr const char* kBeforeFile = "before-file";
/// The same after each command, and the seconds that Claude Code waits for a window that stands still.
constexpr const char* kAfterCommand = "after-command";
constexpr int kLongestHook = 10;
constexpr const char* kBeforeCommand = "before-command";
/// Claude Code says this in every problem that a login solves.
constexpr const char* kAsksLogin = "/login";
constexpr const char* kStop = "The user doesn't want to proceed with this tool use. The tool use was rejected. Stop what you are doing and wait for the user to tell you how to proceed.";

Json TextBlock(const std::string& text) { return {{"type", "text"}, {"text", text}}; }

/// Only an agent whose file the conversation has can go on, so no other one is promised.
std::string LostText(const std::vector<LostAgent>& lost, const std::filesystem::path& conversation) {
    std::string kept, gone;
    for (const LostAgent& agent : lost) {
        std::error_code problem;
        std::string& list = agent.id.empty() || std::filesystem::is_regular_file(FileOfAgent(conversation, agent.id), problem) ? kept : gone;
        list += (list.empty() ? "\"" : ", \"") + NameFromOutside(agent.name) + "\""; // Claude chose them, maybe from a text that it read
    }
    std::string text = "<system-reminder>These agents ended before their work was done, because the process of the conversation ended: ";
    if (!kept.empty()) text += kept + ". They will not report, and their transcripts are kept: resume each one that is still needed by sending it a message with its id, telling it to look at the state and go on, instead of starting it again.";
    if (!gone.empty()) text += (kept.empty() ? "" : " Also: ") + gone + ". They will not report and cannot be resumed, because their transcripts are not here: look at the state of their work before you start one again.";
    return text + "</system-reminder>";
}

Json ContentOf(const Draft& draft) {
    Json content = Json::array();
    if (!draft.seen.empty()) content.push_back(TextBlock(draft.seen));
    std::string text;
    for (const Attachment& attachment : draft.attachments) {
        if (attachment.kind == Attachment::Kind::File) text += MentionOf(attachment.text) + " ";
        if (attachment.kind == Attachment::Kind::Text) content.push_back(TextBlock(ContextText(attachment.name, attachment.text)));
        if (attachment.kind == Attachment::Kind::Picture) content.push_back({{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", attachment.media}, {"data", attachment.data}}}});
    }
    text += draft.text;
    if (!text.empty()) content.push_back(TextBlock(text));
    return content;
}

/// "You've hit your session limit, resets 3:45pm". Too many requests at once is another thing, and passes by itself.
bool IsLimitText(const std::string& text) { return text.contains("limit") && (text.contains("You've hit your") || text.contains("You've reached your") || text.contains("usage limit reached")); }

std::string ResultText(const Json& result) {
    if (std::string text = TextOf(result, "result"); !text.empty()) return text;
    std::string text;
    for (const Json& each : PartOf(result, "errors"))
        if (each.is_string()) text += (text.empty() ? "" : "\n") + each.get<std::string>();
    const std::string kind = TextOf(result, "subtype");
    return !text.empty() ? text : kind.empty() || kind == "success" ? "Claude Code stopped without saying why" : "Claude Code stopped: " + kind;
}

bool IsFresh(const std::filesystem::path& file) {
    std::error_code problem;
    const auto written = std::filesystem::last_write_time(file, problem);
    return !problem && std::filesystem::file_time_type::clock::now() - written < kOthersWork;
}

/// What the person wrote in a file and did not save goes to the disk before Claude Code reads or changes that file. Not
/// when another program changed it meanwhile: the person decides about that.
void SaveForTool(App& app, const Json& input) {
    const std::filesystem::path file = PathFrom(TextOf(input, "file_path"));
    if (file.empty() || !GetSettings().On("agent.autosave")) return;
    for (const Document& document : app.documents) {
        auto* code = app.IsDirty(document) ? dynamic_cast<CodeEditor*>(document.editor.get()) : nullptr;
        std::error_code problem;
        if (code && std::filesystem::equivalent(app.Resolve(code->Path()), file, problem) && code->CanSaveAlone()) code->Save(app);
    }
}

ModelChoice ModelFrom(const Json& json) {
    ModelChoice model{TextOf(json, "value"), TextOf(json, "displayName"), TextOf(json, "description"), {}, FlagOf(json, "supportsAutoMode")};
    for (const Json& effort : PartOf(json, "supportedEffortLevels"))
        if (effort.is_string()) model.efforts.push_back(effort.get<std::string>());
    return model;
}

std::string WhyItEnded(const ClaudeLink& process) {
    if (!process.LastWords().empty()) return process.LastWords();
    if (process.ExitCode() == kNoRoomForAgent) return "Claude Code did not start: the agents of all the windows have as many programs open as they may. Settings > Agent has the limit";
    return std::format("Claude Code ended with code {}", process.ExitCode());
}

} // namespace

const std::vector<AgentMode>& AgentModes() {
    static const std::vector<AgentMode> modes = {{"default", "Ask before edits", "Claude asks before it changes a file or runs a command"},
                                                 {"acceptEdits", "Edit automatically", "Claude changes files without asking. Commands are still asked"},
                                                 {"plan", "Plan mode", "Claude looks at the project and shows a plan before it changes anything"},
                                                 {"auto", "Auto mode", "Claude decides by itself what is safe, and asks about the rest"},
                                                 {"bypassPermissions", "Bypass permissions", "Nothing is asked, not even a command that can delete work"}};
    return modes;
}

// ─── What it is ─────────────────────────────────────────────────────────────

Json Conversation::Saved() const {
    Json saved = {{"session", m_session}, {"account", m_account}, {"title", m_title}, {"named", m_isNamed}, {"earlier", m_earlier}, {"mode", m_mode}, {"model", m_model}, {"effort", m_effort}};
    if (m_session.empty() && !m_file.empty()) saved["from"] = PathText(m_file.stem()); // a fork that said nothing yet
    if (!m_file.empty() && GoesOnWith().Id() != m_account) saved["goesWith"] = GoesOnWith().Id(); // chosen, and nothing was said there yet
    if (m_cut) saved["cut"] = *m_cut;
    if (!m_otherModel.empty()) saved["otherModel"] = m_otherModel;
    if (m_cost > 0) saved["cost"] = m_cost;
    // What was sent and not read yet is lost with the process, so it is kept as something still to be sent.
    std::string text;
    Json attachments = Json::array();
    const auto add = [&](const Draft& each) {
        text += (text.empty() || each.text.empty() ? "" : "\n") + each.text;
        for (const Attachment& attachment : each.attachments)
            attachments.push_back({{"kind", kAttachments[static_cast<size_t>(attachment.kind)]}, {"name", attachment.name}, {"text", attachment.text}, {"data", attachment.data}, {"media", attachment.media}});
    };
    Json relayed = Json::array(); // never in the box of the person, who did not write it
    for (const auto& [from, whole] : m_relayed) relayed.push_back({{"from", from}, {"text", whole}});
    for (const Queued& message : m_queue)
        if (message.from.empty()) add(message.draft);
        else relayed.push_back({{"from", message.from}, {"text", message.draft.text}});
    if (!relayed.empty()) saved["relayed"] = std::move(relayed);
    if (m_wasCutOff) saved["interrupted"] = true;
    add(draft);
    saved["draft"] = std::move(text);
    if (!attachments.empty()) saved["attachments"] = std::move(attachments);
    // A restart ends the process in the middle of the work, and the next start goes on with it.
    if (m_isWorking || m_goesOnAfterStart || !m_timeline.Agents().empty()) {
        Json lost = Json::array();
        if (m_goesOnAfterStart) // it may end again before it went on
            for (const LostAgent& agent : m_lostAgents) lost.push_back({{"name", agent.name}, {"id", agent.id}});
        for (const RunningAgent& agent : m_timeline.Agents()) lost.push_back({{"name", agent.name}, {"id", agent.task}});
        saved["working"] = true, saved["lost"] = std::move(lost);
    }
    return saved;
}

void Conversation::Restore(const Json& saved, bool goesOn) {
    m_isNamed = FlagOf(saved, "named");
    m_mode = TextOf(saved, "mode"), m_model = TextOf(saved, "model"), m_effort = TextOf(saved, "effort");
    for (const Json& each : PartOf(saved, "earlier"))
        if (each.is_string()) m_earlier.push_back(each.get<std::string>());
    m_otherModel = TextOf(saved, "otherModel"), m_cost = NumberOf(saved, "cost");
    draft.text = TextOf(saved, "draft");
    for (const Json& each : PartOf(saved, "attachments")) {
        const auto kind = std::ranges::find(kAttachments, TextOf(each, "kind"));
        if (kind != std::end(kAttachments)) draft.attachments.push_back({static_cast<Attachment::Kind>(kind - std::begin(kAttachments)), TextOf(each, "name"), TextOf(each, "text"), TextOf(each, "data"), TextOf(each, "media")});
    }
    const std::string session = TextOf(saved, "session"), account = TextOf(saved, "account");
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
    if ((m_goesOnAfterStart = goesOn && FlagOf(saved, "working")))
        for (const Json& each : PartOf(saved, "lost"))
            m_lostAgents.push_back(each.is_string() ? LostAgent{each.get<std::string>(), ""} : LostAgent{TextOf(each, "name"), TextOf(each, "id")});
    m_wasCutOff = !goesOn && (FlagOf(saved, "working") || FlagOf(saved, "interrupted"));
    for (const Json& each : PartOf(saved, "relayed")) { // an editor of before may have written it, so it gets the frame of now
        const std::string from = NameFromOutside(TextOf(each, "from"));
        m_relayed.emplace_back(from, RelayText(from, SentText(TextOf(each, "text"))));
    }
    Open(past);
}

void Conversation::Open(const PastConversation& past) {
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
}

void Conversation::Rename(const std::string& title) {
    m_title = title, m_isNamed = true;
    if (m_process.IsRunning()) m_process.Ask({{"subtype", "rename_session"}, {"title", title}});
    Changed();
}

void Conversation::GiveBack(Draft given) {
    if (given.IsEmpty()) return;
    draft.text = given.text + (given.text.empty() || draft.text.empty() ? "" : "\n") + draft.text;
    draft.attachments.insert(draft.attachments.begin(), std::make_move_iterator(given.attachments.begin()), std::make_move_iterator(given.attachments.end()));
}

std::string Conversation::Prompt() const {
    const auto first = std::ranges::find(m_timeline.Entries(), Kind::Person, &ChatEntry::kind);
    return first == m_timeline.Entries().end() ? m_title : first->text;
}

double Conversation::WorkingSeconds() const { return m_isWorking ? ImGui::GetTime() - m_workingSince : 0; }

// ─── The process ────────────────────────────────────────────────────────────

bool Conversation::Start(App& app) {
    if (m_process.IsRunning()) return true;
    const Settings& settings = GetSettings();
    const Account& account = GoesOnWith();
    ClaudeStart start;
    start.program = m_shared.program, start.account = account.folder, start.folder = m_folder;
    start.server = app.ProgramFile("python/nexteditor_mcp.py");
    start.model = m_model, start.effort = m_effort, start.mode = m_mode;
    start.canBypass = m_canBypass = settings.On("agent.bypass");
    start.suggests = settings.On("agent.suggestions");
    start.savesTokens = settings.On("agent.save-tokens"), start.hasHourCache = settings.On("agent.hour-cache");
    if (!account.service.empty()) {
        ModelService& others = m_shared.others;
        others.Want();
        const std::string why = !others.Problem().empty() ? others.Problem() : !others.IsReady() ? "The way to OpenRouter is not ready yet. Send it again in a moment" : !others.HasKey() ? "There is no key of OpenRouter yet. Type it in the page AI Services" : "";
        if (!why.empty()) return m_timeline.Add(Kind::Problem, why), false;
        start.model = m_otherModel = ModelOfOthers(), start.effort.clear(), start.hasHourCache = false;
        start.variables = others.Join(m_line, start.model);
        if (start.variables.empty()) return m_timeline.Add(Kind::Problem, "Windows gave no safe token, so nothing was sent"), false;
    }
    const bool isElsewhere = !m_cut && !m_file.empty() && !m_shared.written.contains(m_session) && IsFresh(m_file);
    start.goesOn = !m_cut && !m_file.empty() && m_account == account.Id() && !isElsewhere;
    start.session = start.goesOn ? m_session : NewUuid();
    if (!start.goesOn && !(m_cut && m_cut->empty())) start.from = m_file, start.until = m_cut.value_or("");
    if (const std::string problem = m_process.Start(start); !problem.empty()) return m_timeline.Add(Kind::Problem, problem), false;
    m_nextSession = start.session;
    m_nextFile = m_file.empty() ? m_file : NextFile(m_file, m_shared.accounts.FolderOf(account), m_nextSession);
    // Not to a fork or a copy: the first goes on by itself, and two would write to the same files.
    if (!start.from.empty() && !m_session.empty() && !isElsewhere) BringAgents(m_file, m_nextFile);
    if (isElsewhere) m_session.clear(), m_timeline.Add(Kind::Notice, "Another program wrote to this conversation a moment ago, so it goes on here as a copy");
    m_processAccount = account.Id(), m_modelOfProcess = account.service.empty() ? "" : start.model;
    AskAbilities();
    app.Log(LogLevel::Info, "Agent", "Claude Code started with the account " + account.name);
    return true;
}

void Conversation::AskAbilities() {
    const Json afterCommand = Json::array({{{"matcher", "Bash|PowerShell"}, {"hookCallbackIds", Json::array({kAfterCommand})}, {"timeout", kLongestHook}}});
    const Json hooks = {{"PreToolUse", Json::array({{{"matcher", "Read|Edit|MultiEdit|Write"}, {"hookCallbackIds", Json::array({kBeforeFile})}}, {{"matcher", "Bash|PowerShell"}, {"hookCallbackIds", Json::array({kBeforeCommand})}, {"timeout", kLongestHook}}})}, {"PostToolUse", afterCommand}, {"PostToolUseFailure", afterCommand}};
    m_process.Ask({{"subtype", "initialize"}, {"hooks", hooks}}, [this](const Json& answer, const std::string&) {
        if (!PartOf(answer, "models").empty()) {
            m_shared.models.clear();
            for (const Json& each : PartOf(answer, "models")) m_shared.models.push_back(ModelFrom(each));
        }
        if (PartOf(answer, "commands").empty()) return;
        m_shared.commands.clear();
        for (const Json& each : PartOf(answer, "commands")) m_shared.commands.push_back({TextOf(each, "name"), TextOf(each, "description"), TextOf(each, "argumentHint")});
    });
}

void Conversation::KeepFile() {
    if (m_nextSession.empty() || (m_nextSession == m_session && !m_file.empty())) return;
    const Account* account = m_shared.accounts.Find(m_processAccount);
    const std::filesystem::path file = account ? FindConversation(m_shared.accounts.FolderOf(*account), m_nextSession) : std::filesystem::path();
    if (file.empty()) return;
    if (!m_session.empty() && m_session != m_nextSession) m_earlier.push_back(m_session);
    m_session = m_nextSession, m_account = m_processAccount, m_file = file;
    m_cut.reset();
    m_shared.written.insert(m_session);
    Changed();
}

void Conversation::CloseProcess() {
    KeepFile();
    std::ranges::move(m_timeline.EndProcess(), std::back_inserter(m_lostAgents));
    m_process.End();
    m_shared.others.Leave(m_line);
    m_nextSession.clear();
}

void Conversation::Update(App& app) {
    if (std::optional<ReadConversation> read = m_reading.Take()) TakePast(*read);
    const bool isReady = !HasOtherModel() || !m_shared.others.IsStarting();
    if (m_goesOnAfterStart && !IsReading() && isReady) {
        m_goesOnAfterStart = false;
        m_timeline.Add(Kind::Notice, "The editor started again. Going on from where it stopped");
        Send(app, {Queued{NewUuid(), Json::array({TextBlock(kAfterRestart)}), {}, false}});
    }
    if (!m_relayed.empty() && !IsReading() && isReady)
        for (auto& [from, whole] : std::exchange(m_relayed, {})) Deliver(app, {NewUuid(), Json::array({TextBlock(whole)}), {whole, {}, ""}, m_leaves, from});
    if (!m_nextSession.empty()) {
        const bool isAlive = m_process.IsRunning(); // asked before reading, so that the last lines are not lost
        for (const Json& message : m_process.Read()) Take(app, message);
        if (!isAlive && !m_process.IsRunning() && !m_nextSession.empty()) {
            const bool isStrange = m_isWorking && !m_isInterrupted;
            const std::string words = WhyItEnded(m_process);
            CloseProcess();
            EndTurn();
            if (isStrange) m_timeline.Add(Kind::Problem, words);
        }
    }
    if (!m_file.empty()) {
        std::vector<AgentFiles::Work> agents;
        for (const RunningAgent& agent : m_timeline.Agents()) agents.push_back({agent.task, agent.tool});
        m_agentFiles.Update(m_file.parent_path() / PathFrom(m_session), agents, [&](const std::string& tool, const Json& message) { m_timeline.CountTokens(tool, message); });
    }
    for (const BackgroundTask& task : m_timeline.Background().Update(TaskClock())) { // for the person only, in the work, when Claude Code did not say it there
        const auto isSaid = [&](const ChatEntry& entry) { return entry.kind == Kind::Relayed && entry.text.contains("<task-id>" + task.id + "<"); };
        if (std::ranges::none_of(m_timeline.Entries(), isSaid)) m_timeline.Add(Kind::Relayed, EndText(task)).from = "Task";
    }
    if (m_rewinds) GiveBack(RewindTo(*std::exchange(m_rewinds, {})));
    if (m_stopBy > 0 && !m_isStuck && ImGui::GetTime() > m_stopBy) { // its agents would end with its process, so the person decides that
        m_isStuck = true;
        m_timeline.Add(Kind::Notice, "Claude Code did not stop yet. Press Esc again to end its process; its agents stop too");
    }
    const bool isHeld = !m_queue.empty() && std::ranges::all_of(m_queue, &Queued::isHeld);
    if (m_leaves && !m_isWorking && (m_isBlocked || m_timeline.Agents().empty()) && (m_queue.empty() || isHeld)) Leave(app);
    else if (!m_leaves && !m_isWorking && isHeld) SendHeld(app);
    if (m_isWorking || IsReading() || m_process.IsRunning()) app.host.Wake();
}

// ─── Messages of the person ─────────────────────────────────────────────────

void Conversation::Show(const Queued& message) {
    ChatEntry& entry = m_timeline.Add(message.from.empty() ? Kind::Person : Kind::Relayed, message.from.empty() ? message.draft.text : SentText(message.draft.text));
    entry.id = message.id, entry.from = message.from;
    entry.attachments = message.draft.attachments;
}

void Conversation::Send(App& app, std::vector<Queued> messages) {
    if (messages.empty()) return;
    const bool isInLine = m_isWorking;
    if (!isInLine) m_open.clear(), m_didSomething = m_isInterrupted = m_isLimited = m_isBlocked = false, m_workingSince = ImGui::GetTime();
    const bool isThere = Start(app);
    m_wasCutOff = false;
    // A command that worked behind the answer has no result that could tell it.
    if (const std::string word = isThere && messages[0].content.is_array() ? GetGuard().TakeWord(m_process.Id(), "") : ""; !word.empty()) messages[0].content.insert(messages[0].content.begin(), TextBlock("<system-reminder>" + word + "</system-reminder>"));
    for (Queued& message : messages) {
        message.isHeld = false;
        if (isThere && !m_lostAgents.empty() && message.content.is_array()) message.content.insert(message.content.begin(), TextBlock(LostText(std::exchange(m_lostAgents, {}), m_nextFile)));
        if (isThere) m_process.Send({{"type", "user"}, {"uuid", message.id}, {"message", {{"role", "user"}, {"content", message.content}}}});
        (isInLine ? m_queue : m_open).push_back(std::move(message)); // also when it did not start, to send it again later
    }
    m_isWorking = isThere;
    m_suggestion.clear();
}

void Conversation::Say(App& app, Draft said) {
    Json content = ContentOf(said);
    const std::string text = said.text;
    Deliver(app, {NewUuid(), std::move(content), std::move(said), m_leaves});
    if (m_title.empty() && m_process.IsRunning()) AskTitle(text);
}

void Conversation::Deliver(App& app, Queued message) {
    Show(message);
    if (m_leaves) return m_queue.push_back(std::move(message)); // the next account gets it
    Send(app, {std::move(message)});
}

bool Conversation::Relay(App& app, const std::string& project, const std::string& text) {
    const std::string from = NameFromOutside(project);
    std::string whole = RelayText(from, text);
    if (IsReading() || m_goesOnAfterStart) return m_relayed.emplace_back(from, std::move(whole)), Changed(), true;
    Json content = Json::array({TextBlock(whole)});
    Deliver(app, {NewUuid(), std::move(content), {std::move(whole), {}, ""}, m_leaves, from});
    if (m_title.empty() && m_process.IsRunning()) AskTitle(text);
    return m_leaves || m_isWorking;
}

void Conversation::AskTitle(const std::string& text) {
    m_title = ShortTitle(text); // until Claude Code gives a better one
    m_process.Ask({{"subtype", "generate_session_title"}, {"description", WithoutFrames(text)}, {"persist", true}}, [this](const Json& answer, const std::string&) {
        if (const std::string title = TextOf(answer, "title"); !title.empty() && !m_isNamed) m_title = title, Changed();
    });
}

void Conversation::Interrupt() {
    for (size_t i = m_questions.size(); i-- > 0;) Refuse(i, "");
    m_isInterrupted = true;
    m_stopBy = ImGui::GetTime() + kStopsWithin;
    m_process.Ask({{"subtype", "interrupt"}}); // what the person wrote meanwhile stays, to be read next
}

void Conversation::Stop() {
    if (!m_isWorking || (IsStopping() && !m_isStuck)) return;
    m_goesOnThere = false;
    if (!IsStopping()) return Interrupt();
    // The person asked twice. What it did not read goes to the next process.
    for (Queued& message : m_queue) message.isHeld = true;
    CloseProcess();
    EndTurn();
    m_timeline.Add(Kind::Notice, "Interrupted");
}

void Conversation::EndTurn() {
    m_timeline.EndTurn();
    m_questions.clear();
    m_status.clear();
    m_isWorking = m_isStuck = false;
    m_stopBy = 0;
}

void Conversation::Repeat(App& app, const std::string& notice) {
    if (!CanContinue()) return;
    std::vector<Queued> open = std::exchange(m_open, {});
    CloseProcess();
    if (m_didSomething) {
        m_timeline.Add(Kind::Notice, notice.empty() ? "Going on from where it stopped" : notice + ". Going on from where it stopped");
        Send(app, {Queued{NewUuid(), Json::array({TextBlock(kGoOn)}), {}, false}});
        m_didSomething = true; // until the request ends well, what was done before still counts
        return;
    }
    // Nothing came back, so the request goes again as if it was never sent, and the history has it once.
    std::vector<ChatEntry>& entries = m_timeline.Entries();
    const auto first = std::ranges::find_if(entries, [&](const ChatEntry& entry) { return (entry.kind == Kind::Person || entry.kind == Kind::Relayed) && entry.id == open.front().id; });
    const bool isCut = first != entries.end();
    if (isCut) m_cut = first->before, m_timeline.CutFrom(static_cast<size_t>(first - entries.begin()));
    if (!notice.empty()) m_timeline.Add(Kind::Notice, notice);
    for (Queued& message : open) message.id = NewUuid(), Show(message);
    if (isCut)
        for (const Queued& message : m_queue) Show(message); // they were after it, and went with the cut
    Send(app, std::move(open));
}

// ─── Another account ────────────────────────────────────────────────────────

Account& Conversation::GoesOnWith() const {
    Account* own = m_goesWith ? m_shared.accounts.Find(*m_goesWith) : nullptr;
    return own ? *own : m_shared.accounts.InUse();
}

void Conversation::FollowAccount(App& app, bool now) {
    m_goesWith.reset();
    if (m_nextSession.empty() && !m_isBlocked) return; // the next message starts with the account in use anyway
    if (m_processAccount == m_shared.accounts.InUse().Id() && !m_isBlocked && (!HasOtherModel() || m_modelOfProcess == ModelOfOthers())) { // the person changed back before it left
        m_leaves = m_goesOnThere = false;
        return m_isWorking ? void() : SendHeld(app);
    }
    if (!m_isWorking && (now || m_isBlocked || m_timeline.Agents().empty())) return Leave(app);
    m_leaves = true;
    for (const Queued& message : m_queue) {
        if (message.isHeld) continue;
        m_process.Ask({{"subtype", "cancel_async_message"}, {"message_uuid", message.id}}, [this, id = message.id](const Json& answer, const std::string&) {
            const auto found = std::ranges::find(m_queue, id, &Queued::id);
            if (found != m_queue.end() && FlagOf(answer, "cancelled")) found->isHeld = true;
        });
    }
    if (!now || !m_isWorking || IsStopping()) return;
    m_goesOnThere = true;
    Interrupt();
}

void Conversation::Leave(App& app) {
    const bool goesOn = (std::exchange(m_goesOnThere, false) || m_isBlocked) && CanContinue();
    const std::string& notice = m_shared.accountNews;
    m_leaves = m_isBlocked = false;
    CloseProcess();
    if (goesOn) Repeat(app, notice);
    else if (!m_timeline.Entries().empty()) m_timeline.Add(Kind::Notice, notice);
    SendHeld(app);
}

void Conversation::SendHeld(App& app) { Send(app, std::exchange(m_queue, {})); }

// ─── What Claude Code says ──────────────────────────────────────────────────

void Conversation::Take(App& app, const Json& message) {
    const std::string type = TextOf(message, "type"), subtype = TextOf(message, "subtype");
    hasNews = true;
    if (type == "control_request") return TakeRequest(app, message);
    if (type == "control_cancel_request") return void(std::erase_if(m_questions, [&](const Question& question) { return question.request == TextOf(message, "request_id"); }));
    if (type == "rate_limit_event") return TakeLimit(PartOf(message, "rate_limit_info"));
    if (type == "prompt_suggestion") return void(m_suggestion = TextOf(message, "suggestion"));
    if (type == "result") return TakeResult(message);
    // An agent that ends behind the answer makes Claude go on by itself, with no message of the person.
    if (!m_isWorking && ((type == "system" && subtype == "init") || (type == "stream_event" && TextOf(PartOf(message, "event"), "type") == "message_start"))) BeginTurn();
    if (type == "user" && FlagOf(message, "isReplay")) TakeReplay(message);
    if (type == "system" && subtype == "init") m_modelInUse = TextOf(message, "model");
    if (type == "system" && subtype == "session_title_changed" && !m_isNamed) m_title = TextOf(message, "title"), Changed();
    if (type == "system" && subtype == "status") {
        m_status = TextOf(message, "status");
        if (const std::string mode = TextOf(message, "permissionMode"); !mode.empty()) m_mode = mode;
    }
    const Timeline::News news = m_timeline.Take(message, false);
    m_didSomething |= news.didSomething;
    if (news.didSomething) KeepFile();
    if (news.changedFiles) app.ScanNow();
}

void Conversation::BeginTurn() {
    m_open.clear();
    m_didSomething = false, m_isWorking = true, m_workingSince = ImGui::GetTime();
}

void Conversation::TakeReplay(const Json& message) {
    const auto found = std::ranges::find(m_queue, TextOf(message, "uuid"), &Queued::id);
    if (found == m_queue.end()) return;
    // It is part of the turn from now on, in the middle of an answer or as the next one, and so is what was sent before it.
    if (!m_isWorking) BeginTurn();
    std::ranges::move(m_queue.begin(), found + 1, std::back_inserter(m_open));
    m_queue.erase(m_queue.begin(), found + 1);
}

void Conversation::TakeLimit(const Json& info) {
    if (Account* account = m_shared.accounts.Find(m_processAccount)) m_shared.accounts.TakeLimit(*account, info);
    m_isLimited |= TextOf(info, "status") == "rejected" && !FlagOf(info, "isUsingOverage"); // with extra usage it goes on
}

void Conversation::TakeResult(const Json& result) {
    KeepFile();
    const std::string text = ResultText(result);
    const bool failed = FlagOf(result, "is_error"), wasInterrupted = std::exchange(m_isInterrupted, false);
    EndTurn();
    const auto endsWith = [&](Kind kind, std::string_view text = {}) { return !m_timeline.Entries().empty() && m_timeline.Entries().back().kind == kind && (text.empty() || m_timeline.Entries().back().text == text); };
    Account* account = m_shared.accounts.Find(m_processAccount);
    std::string words = text;
    if (account && !account->service.empty()) {
        const ModelService::News news = m_shared.others.TakeNews(m_line);
        m_cost += news.cost;
        if (failed && !news.problem.empty()) words = news.problem;
        account = nullptr; // what follows is about the limits and the login of Claude
    }
    m_isBlocked = account && failed && !wasInterrupted && (m_isLimited || IsLimitText(text));
    if (account) {
        if (m_isBlocked) m_shared.accounts.TakeRefusal(*account);
        else if (!failed && account == &GoesOnWith()) account->isSpent = false;
        else if (failed && !wasInterrupted && text.contains(kAsksLogin)) account->state = Account::State::Out;
    }
    if (wasInterrupted && !endsWith(Kind::Notice, "Interrupted")) m_timeline.Add(Kind::Notice, "Interrupted");
    if (failed && !wasInterrupted && (!endsWith(Kind::Problem) || words != text)) m_timeline.Add(Kind::Problem, words);
    // What did not end well can be sent again. What the person stopped cannot, unless it goes on with another account.
    if (wasInterrupted ? !m_goesOnThere : !failed) m_open.clear();
    AskMeters();
    Changed();
}

void Conversation::AskMeters() {
    m_process.Ask({{"subtype", "get_context_usage"}, {"detail", "summary"}}, [this](const Json& answer, const std::string& problem) {
        if (!problem.empty()) return;
        m_context = {NumberOf(answer, "totalTokens"), NumberOf(answer, "maxTokens"), {}};
        for (const Json& part : PartOf(answer, "categories"))
            if (const double tokens = NumberOf(part, "tokens"); tokens > 0) m_context.parts.emplace_back(TextOf(part, "name"), tokens);
    });
    if (HasOtherModel()) return; // it has no limits of a plan
    m_process.Ask({{"subtype", "get_usage"}}, [this, id = m_processAccount](const Json& answer, const std::string&) {
        if (Account* account = m_shared.accounts.Find(id)) Accounts::TakeUsage(*account, answer);
    });
}

// ─── Questions ──────────────────────────────────────────────────────────────

std::string Conversation::WordOfThrift(const std::string& agent) {
    const auto running = std::ranges::find(m_timeline.Agents(), agent, &RunningAgent::task);
    return running == m_timeline.Agents().end() ? "" : m_thrift.TakeWord(agent, m_timeline.ContextOf(running->tool));
}

void Conversation::TakeRequest(App& app, const Json& message) {
    const std::string request = TextOf(message, "request_id");
    const Json& asked = PartOf(message, "request");
    if (TextOf(asked, "subtype") == "hook_callback" && TextOf(asked, "callback_id") == kBeforeFile) {
        const Json& input = PartOf(asked, "input");
        Json answer = {{"continue", true}};
        SaveForTool(app, PartOf(input, "tool_input"));
        if (const std::string word = WordOfThrift(TextOf(input, "agent_id")); !word.empty()) answer["hookSpecificOutput"] = {{"hookEventName", "PreToolUse"}, {"additionalContext", word}};
        return m_process.Answer(request, answer);
    }
    if (TextOf(asked, "subtype") == "hook_callback" && TextOf(asked, "callback_id") == kBeforeCommand) {
        const Json& input = PartOf(asked, "input");
        Json answer = {{"continue", true}};
        if (Json held = m_thrift.BeforeCommand(TextOf(input, "agent_id"), PartOf(input, "tool_input")); !held.is_null()) answer["hookSpecificOutput"] = std::move(held);
        return m_process.Answer(request, answer);
    }
    if (TextOf(asked, "subtype") == "hook_callback" && TextOf(asked, "callback_id") == kAfterCommand) {
        const Json& input = PartOf(asked, "input");
        Json answer = {{"continue", true}};
        const std::string agent = TextOf(input, "agent_id");
        std::string word = GetGuard().TakeWord(m_process.Id(), agent);
        if (const std::string more = WordOfThrift(agent); !more.empty()) word += (word.empty() ? "" : "\n") + more;
        if (!word.empty()) answer["hookSpecificOutput"] = {{"hookEventName", TextOf(input, "hook_event_name")}, {"additionalContext", word}};
        return m_process.Answer(request, answer);
    }
    if (TextOf(asked, "subtype") != "can_use_tool")
        return m_process.Send({{"type", "control_response"}, {"response", {{"subtype", "error"}, {"request_id", request}, {"error", "The editor does not answer this"}}}});
    Question question;
    question.request = request;
    question.id = TextOf(asked, "tool_use_id"), question.tool = TextOf(asked, "tool_name");
    question.input = PartOf(asked, "input"), question.rules = PartOf(asked, "permission_suggestions"), question.reason = TextOf(asked, "decision_reason");
    m_timeline.ToolOf(question.id, question.tool, question.input).tool.state = ToolUse::State::Asking;
    m_questions.push_back(question);
    if (!IsOwnTool(question.tool)) return;
    // The operations of the editor are known here, and those that only look are never worth a question.
    const AgentEffect effect = EffectOf(question.tool, question.input);
    const bool isFree = m_mode == "bypassPermissions" || effect == AgentEffect::Looks || (effect == AgentEffect::Changes && (m_mode == "acceptEdits" || m_mode == "auto"));
    if (m_mode == "plan" && effect != AgentEffect::Looks) Refuse(m_questions.size() - 1, "The person is in plan mode: look, and present the plan before you change anything.");
    else if (isFree) Allow(m_questions.size() - 1, nullptr, nullptr);
}

void Conversation::Allow(size_t index, const Json& rules, const Json& input) {
    if (index >= m_questions.size()) return;
    const Question question = std::move(m_questions[index]);
    m_questions.erase(m_questions.begin() + static_cast<std::ptrdiff_t>(index));
    Json answer = {{"behavior", "allow"}, {"updatedInput", input.is_object() ? input : question.input}};
    if (rules.is_array() && !rules.empty()) answer["updatedPermissions"] = rules;
    m_process.Answer(question.request, answer);
    if (ChatEntry* entry = m_timeline.FindTool(question.id)) entry->tool.state = ToolUse::State::Working, ++entry->revision;
    for (const Json& rule : rules)
        if (TextOf(rule, "type") == "setMode") m_mode = TextOf(rule, "mode");
}

void Conversation::Refuse(size_t index, const std::string& message) {
    if (index >= m_questions.size()) return;
    const Question question = std::move(m_questions[index]);
    m_questions.erase(m_questions.begin() + static_cast<std::ptrdiff_t>(index));
    m_process.Answer(question.request, {{"behavior", "deny"}, {"message", message.empty() ? kStop : message}, {"interrupt", message.empty()}});
    m_isInterrupted |= message.empty();
    if (ChatEntry* entry = m_timeline.FindTool(question.id)) entry->tool.state = ToolUse::State::Refused, ++entry->revision;
}

// ─── In the middle ──────────────────────────────────────────────────────────

void Conversation::SetMode(const std::string& mode) {
    m_mode = mode;
    Changed();
    if (!m_process.IsRunning()) return;
    if (mode == "bypassPermissions" && !m_canBypass && !m_isWorking) return CloseProcess(); // the next message starts one that can
    m_process.Ask({{"subtype", "set_permission_mode"}, {"mode", mode}}, [this](const Json&, const std::string& problem) {
        if (!problem.empty()) m_timeline.Add(Kind::Problem, problem), m_mode = "default";
    });
}

void Conversation::SetModel(const std::string& model) {
    m_model = model;
    if (m_process.IsRunning()) m_process.Ask({{"subtype", "set_model"}, {"model", model.empty() ? "default" : model}});
    Changed();
}

void Conversation::UseModelOfOthers(const std::string& model) {
    m_otherModel = model;
    Changed();
}

void Conversation::SetEffort(const std::string& effort) {
    m_effort = effort;
    if (m_process.IsRunning()) m_process.Ask({{"subtype", "apply_flag_settings"}, {"settings", {{"effortLevel", effort.empty() ? Json() : Json(effort)}}}});
    Changed();
}

void Conversation::AskServers(App& app) {
    if (!Start(app)) return;
    m_process.Ask({{"subtype", "mcp_status"}}, [this](const Json& answer, const std::string&) {
        m_servers.clear();
        for (const Json& each : PartOf(answer, "mcpServers")) m_servers.push_back({TextOf(each, "name"), TextOf(each, "status"), TextOf(each, "error"), TextOf(each, "scope")});
    });
}

void Conversation::ChangeServer(const std::string& name, bool isOn) { m_process.Ask({{"subtype", "mcp_toggle"}, {"serverName", name}, {"enabled", isOn}}); }
void Conversation::ReconnectServer(const std::string& name) { m_process.Ask({{"subtype", "mcp_reconnect"}, {"serverName", name}}); }
void Conversation::StopTask(const std::string& task) {
    for (RunningAgent& agent : m_timeline.Agents())
        if (agent.task == task) agent.isStopping = true;
    m_timeline.Background().SetStopping(task, true);
    m_process.Ask({{"subtype", "stop_task"}, {"task_id", task}}, [this, task](const Json&, const std::string& problem) {
        if (problem.empty()) return;
        for (RunningAgent& agent : m_timeline.Agents())
            if (agent.task == task) agent.isStopping = false;
        m_timeline.Background().SetStopping(task, false);
    });
}

void Conversation::AskAside(App& app, const std::string& text) {
    if (!Start(app)) return;
    m_timeline.Add(Kind::Notice, "Beside the conversation: " + text);
    m_process.Ask({{"subtype", "side_question"}, {"question", text}}, [this](const Json& answer, const std::string& problem) {
        m_timeline.Add(problem.empty() ? Kind::Local : Kind::Problem, problem.empty() ? TextOf(answer, "response") : problem);
    });
}

// ─── Going back ─────────────────────────────────────────────────────────────

void Conversation::RewindFiles(App& app, size_t index, bool isAll) {
    if (index >= m_timeline.Entries().size() || m_isWorking || !Start(app)) return;
    m_process.Ask({{"subtype", "rewind_files"}, {"user_message_id", m_timeline.Entries()[index].id}}, [this, index, isAll](const Json& answer, const std::string& problem) {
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
    if (index >= m_timeline.Entries().size() || m_isWorking) return {};
    const ChatEntry entry = m_timeline.Entries()[index];
    CloseProcess();
    m_cut = entry.before;
    m_open.clear();
    m_isBlocked = false;
    m_timeline.CutFrom(index);
    m_context = {};
    return {entry.text, entry.attachments, ""};
}

std::unique_ptr<Conversation> Conversation::ForkAt(size_t index) const {
    auto fork = std::make_unique<Conversation>(m_shared, m_folder);
    fork->m_timeline = m_timeline;
    fork->m_file = m_file, fork->m_account = m_account, fork->m_goesWith = m_goesWith;
    fork->m_mode = m_mode, fork->m_model = m_model, fork->m_effort = m_effort;
    fork->m_title = m_title, fork->m_isNamed = m_isNamed;
    fork->m_timeline.LeaveAgents();
    if (index >= m_timeline.Entries().size()) {
        fork->m_cut = m_timeline.Last();
        return fork;
    }
    const ChatEntry& entry = m_timeline.Entries()[index];
    fork->m_cut = entry.before;
    fork->draft = {entry.text, entry.attachments, ""};
    fork->m_timeline.CutFrom(index);
    return fork;
}

} // namespace next
