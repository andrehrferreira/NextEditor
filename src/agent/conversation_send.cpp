#include "agent/conversation.h"
#include "agent/conversation_parts.h"
#include "agent/mentions.h"
#include "agent/relay.h"
#include "app/app.h"
#include "platform/guard.h"
#include "platform/host.h"
#include "rulebook/rulebook_program.h"
#include "settings/settings.h"
#include <algorithm>
#include <array>
#include <format>
#include <imgui.h>
#include <ranges>
#include <stdexcept>
#include <utility>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

constexpr double kModelOpensWithin = 30;
constexpr const char* kStoppedWithWork = "Stopped with work left: the editor asked and nothing moved. ";
/// Seconds after a limit returned, and those to wait for one that nobody told the end of. A request that is refused costs nothing.
constexpr int64_t kAfterLimit = 5, kLimitUnknown = 3600;
/// Seconds that a message waits at most for how much of its plan is used. Kimi needs about six for the answer.
constexpr double kPlanReadWithin = 10;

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

/// What Kimi and Grok are told once, about 85 tokens: they do all the work in the main conversation instead of giving it to agents.
/// It names those of the editor, which the person sees in the panel and which go on after a restart. Both have some of their own too.
/// Empty for the others, and in a folder without directives, where nobody asked for a way of working.
std::string ShareText(const std::string& provider, const std::filesystem::path& folder) {
    std::error_code problem;
    if ((provider != "grok" && provider != "kimi") || folder.empty()) return "";
    if (std::ranges::none_of(std::array{"AGENTS.md", "CLAUDE.md", "AGENTS.override.md", ".rulebook"}, [&](const char* name) { return std::filesystem::exists(folder / name, problem); })) return "";
    return "<system-reminder>You coordinate here. Give each part of the work that can stand alone to an agent, with agent_start of nexteditor and not with a tool of your own, several at once when they do not touch the same files. Then end your turn: each report comes as a message. Check it, and go on until all is done. Do only small things yourself.</system-reminder>";
}

/// One short line that asks for an answer and for no work. "Can you correct it?" is work, so only the words of a question count.
bool IsPlainQuestion(std::string text) {
    while (!text.empty() && std::string_view(" \r\n").contains(text.back())) text.pop_back();
    if (!text.ends_with('?') || text.size() > 160 || text.contains('\n')) return false;
    for (char& letter : text) letter = letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter + 32) : letter;
    constexpr std::string_view kWords[] = {"what ", "why ", "who ", "when ", "where ", "which ", "how ", "is ", "are ", "does ", "did ", "o que ", "que ", "qual ", "quais ", "quem ", "quando ", "onde ", "por que ", "porque ", "como ", "quanto ", "quantos ", "quantas "};
    return std::ranges::any_of(kWords, [&](std::string_view word) { return text.starts_with(word); });
}

} // namespace

Json ContentOf(const Draft& draft) {
    Json content = Json::array();
    if (!draft.seen.empty() && !draft.text.starts_with('/')) content.push_back(TextBlock(draft.seen)); // a command has to be the beginning of its message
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

void Conversation::GiveBack(Draft given) {
    if (given.IsEmpty()) return;
    draft.text = given.text + (given.text.empty() || draft.text.empty() ? "" : "\n") + draft.text;
    draft.attachments.insert(draft.attachments.begin(), std::make_move_iterator(given.attachments.begin()), std::make_move_iterator(given.attachments.end()));
}

bool Conversation::IsModelStarting() const { return HasOtherModel() && m_shared.others.IsStarting(GoesOnWith().service); }

bool Conversation::HasToWaitForModel(const App& app) {
    if (!m_isWorking && !m_goesUnread && HasToReadPlan(app)) {
        if (m_modelBy <= 0) m_modelBy = ImGui::GetTime() + kPlanReadWithin;
        m_goesUnread = ImGui::GetTime() >= m_modelBy;
        return !m_goesUnread;
    }
    if (m_isWorking || !HasOtherModel()) return false;
    const std::string& service = GoesOnWith().service;
    m_shared.others.Want();
    if (!m_shared.others.IsStarting(service)) return false;
    if (m_modelBy <= 0) m_modelBy = ImGui::GetTime() + kModelOpensWithin;
    return ImGui::GetTime() < m_modelBy;
}

void Conversation::Show(const Queued& message) {
    for (const auto& [from, whole] : message.relayed) m_timeline.AddRelayed(whole, message.id, from);
    if (!message.relayed.empty() && message.draft.IsEmpty()) return;
    ChatEntry& entry = m_timeline.Add(Kind::Person, message.draft.text);
    entry.id = message.id;
    entry.attachments = message.draft.attachments;
}

void Conversation::Send(App& app, std::vector<Queued> messages) {
    if (messages.empty()) return;
    if (HasToWaitForModel(app)) {
        for (Queued& message : messages) message.isHeld = message.isBriefed = true;
        m_queue.insert(m_queue.begin(), std::make_move_iterator(messages.begin()), std::make_move_iterator(messages.end()));
        return Changed();
    }
    m_modelBy = 0, m_goesUnread = false;
    if (!m_isWorking && (m_isAtCeiling || CeilingUntil(app))) return KeepForCeiling(app, std::move(messages));
    m_endedBadly = m_isAtLimit = false, m_work.LeaveLimit();
    const bool isInLine = m_isWorking;
    if (!isInLine) m_open.clear(), m_toldAgents.clear(), m_didSomething = m_isInterrupted = m_isLimited = m_isBlocked = m_isTaken = m_isToldToGoOn = m_asksPerson = m_hasAnswered = m_wasStopped = m_isBehindLimited = false, m_error.clear(), m_workingSince = ImGui::GetTime();
    const bool isThere = Start(app);
    m_wasCutOff = m_wasAlone = false;
    bool sentTurn = false;
    const bool serialTurns = m_providerId != "claude" || (isInLine && m_link && m_link->Kept() && !m_link->Kept()->TakesInput());
    // A command that worked behind the answer has no result that could tell it.
    if (const std::string word = isThere && m_link && !(serialTurns && isInLine) && messages[0].content.is_array() ? GetGuard().TakeWord(m_link->Id(), "") : ""; !word.empty()) messages[0].content.insert(messages[0].content.begin(), TextBlock("<system-reminder>" + word + "</system-reminder>"));
    if (isThere && !own && messages[0].content.is_array())
        if (const std::string stopped = OwnAgents::TakeStopped(app, *this); !stopped.empty()) messages[0].content.insert(messages[0].content.begin(), TextBlock(stopped));
    for (Queued& message : messages) {
        if (serialTurns && (isInLine || sentTurn)) {
            message.isHeld = true;
            m_queue.push_back(std::move(message));
            continue;
        }
        message.isHeld = false;
        if (isThere && !m_isToldToShare && !m_isHelper && !own && message.content.is_array() && !message.draft.text.starts_with('/') && !IsPlainQuestion(message.draft.text))
            if (const std::string share = ShareText(m_providerId, m_folder); !share.empty()) message.content.insert(message.content.begin(), TextBlock(share)), m_isToldToShare = true, Changed();
        if (isThere && m_providerId != "claude" && !m_isToldSilence && message.content.is_array() && !message.draft.text.starts_with('/'))
            message.content.insert(message.content.begin(), TextBlock("<system-reminder>" + std::string(kSilence) + "</system-reminder>")), m_isToldSilence = true;
        if (isThere && !m_handoff.empty() && message.content.is_array()) message.content.insert(message.content.begin(), TextBlock(std::exchange(m_handoff, {})));
        if (isThere && m_link) {
            if (m_lostAgents.empty() || !message.content.is_array()) {
                m_link->SendPrompt(message.content, message.id);
            } else { // the message is kept without them, because it may go again, and they with it
                Json content = message.content;
                content.insert(content.begin(), TextBlock(LostText(m_lostAgents, m_nextFile)));
                std::ranges::move(std::exchange(m_lostAgents, {}), std::back_inserter(m_toldAgents));
                m_link->SendPrompt(content, message.id);
            }
            sentTurn = true;
        }
        (isInLine ? m_queue : m_open).push_back(std::move(message)); // also when it did not start, to send it again later
    }
    m_isWorking = isThere;
    m_suggestion.clear();
    if (isThere && !m_titleFrom.empty()) AskTitle(std::exchange(m_titleFrom, {}));
}

std::string Conversation::PlanToRead() const {
    if (!PlanUsage::IsTold(m_providerId)) return {};
    std::string account = CeilingOf().first;
    const AccountCeilings::Entry* kept = m_shared.ceilings.Find(account);
    if (!kept) return {};
    const bool isEndUnknown = m_isAtCeiling && std::ranges::any_of(kept->limits, [](const AccountLimit& limit) { return IsOfWeek(limit) && !limit.returns; });
    return m_isWorking || m_timeline.HasAgentAtWork() || WaitsForModel() || isEndUnknown ? account : std::string();
}

bool Conversation::HasToReadPlan(const App& app) const {
    if (!PlanUsage::IsTold(m_providerId) || m_isAtCeiling) return false; // what it holds back waits for the week or the person
    const auto [account, ceiling] = CeilingOf();
    const AccountCeilings::Entry* kept = m_shared.ceilings.Find(account);
    if (!kept || CeilingUntil(app)) return false;
    if (const auto login = m_shared.logins.find(account); login != m_shared.logins.end() && login->second.Now() != ProviderLogin::State::In && login->second.Now() != ProviderLogin::State::Unknown) return false; // nobody can tell it
    const auto use = app.chat.planUse.find(account);
    const PlanUsage none;
    const PlanUsage& usage = use == app.chat.planUse.end() ? none : use->second;
    return usage.IsOld(PaceAtCeiling(usage.ReadAt() >= kept->read ? usage.Limits() : kept->limits, ceiling), kept->read);
}

void Conversation::Say(App& app, Draft said) {
    m_toldShut.clear();
    if (!said.text.starts_with('/')) std::ranges::move(std::exchange(m_relayedPictures, {}), std::back_inserter(said.attachments));
    m_work.TakeWords(said.text, true);
    if (!said.text.starts_with(kBoardAnswers) && !said.text.starts_with('/')) app.board.WithdrawOfWork(app, *this); // these words are the answer
    Json content = ContentOf(said);
    const std::string text = said.text;
    std::vector<std::pair<std::string, std::string>> relayed;
    // What waits goes in with it. Not with a command, which has to be the beginning of a message.
    if (!text.starts_with('/') && !IsReading() && !m_goesOnAfterStart) relayed = std::exchange(m_relayed, {});
    for (size_t i = 0; i < relayed.size(); ++i) content.insert(content.begin() + static_cast<std::ptrdiff_t>(i), TextBlock(relayed[i].second));
    Deliver(app, {NewUuid(), std::move(content), std::move(said), m_leaves, std::move(relayed)});
    TitleFrom(app, text);
}

void Conversation::Deliver(App& app, Queued message) {
    if (m_comesBack) return message.isHeld = true, m_queue.push_back(std::move(message)); // it is shown after what was said before it
    Show(message);
    if (m_leaves) return m_queue.push_back(std::move(message)); // the next account gets it
    if (WaitsForModel()) return message.isHeld = true, m_queue.push_back(std::move(message)), Changed();
    if (m_briefing.IsWorking() || (m_isWorking && (m_providerId != "claude" || std::ranges::any_of(m_queue, &Queued::isHeld))))
        return message.isHeld = true, m_queue.push_back(std::move(message)); // after those that wait
    SendOrBrief(app, std::move(message));
}

void Conversation::SendOrBrief(App& app, Queued message) {
    // A command has to be the beginning of its message, and nothing of a folder runs before the person trusts it.
    if (m_providerId != "claude" && !message.isBriefed && !m_folder.empty() && message.content.is_array() && !message.draft.text.starts_with('/') && m_shared.isTrusted(m_folder) && !m_briefCancelled) {
        const ProviderSpec* spec = m_shared.FindProvider(m_providerId);
        std::string requestText = message.draft.text;
        if (requestText.empty() && !message.relayed.empty()) requestText = SentText(message.relayed.front().second);
        BriefRequest req{
            .folder = m_folder,
            .conversation = m_briefId,
            .request = std::move(requestText),
            .isStart = !m_hasBriefStart,
            .readsAgentsFile = spec ? spec->readsAgentsFile : false,
        };
        m_briefPending = std::move(message);
        m_workingSince = ImGui::GetTime();
        m_briefing.Start([program = app.rulebook.Program(), req = std::move(req)] {
            const RulebookProgram active = program.IsFound() ? program : FindRulebook();
            return AgentBrief(active, req);
        });
        return;
    }
    Send(app, {std::move(message)});
}

bool Conversation::Relay(App& app, const std::string& project, const std::string& text, const std::string& agent) {
    return RelayFramed(app, SenderName(project, agent), RelayText(project, text, agent), true);
}

bool Conversation::RelayFramed(App& app, const std::string& from, std::string framed, bool joins, std::vector<Attachment> pictures) {
    std::ranges::move(pictures, std::back_inserter(m_relayedPictures));
    if (!joins) m_relayedUntil = 0;
    else if (m_relayed.empty()) m_relayedUntil = ImGui::GetTime() + GetSettings().Number("agent.join-messages");
    m_wasAlone = false; // somebody asks it for something now
    m_work.TakeWords(SentText(framed), ReadOrder(framed).has_value());
    m_relayed.emplace_back(from, std::move(framed));
    Changed();
    return !SendRelayed(app) || m_leaves || IsWorking(); // also while the lessons of the project are read for it
}

void Conversation::DropRelayed(const std::string& framed) {
    if (std::erase_if(m_relayed, [&](const auto& each) { return each.second == framed; }) > 0) Changed();
}

bool Conversation::SendRelayed(App& app) {
    if (m_relayed.empty() || ImGui::GetTime() < m_relayedUntil) return false;
    if (m_providerId != "claude" && !m_isWorking && m_link && !m_link->IsReady()) return false; // it still tells what was said before
    // At the limit of the account, or without its login, the request that ended there is still open, and a new one would take its place.
    if (IsReading() || m_goesOnAfterStart || m_wasAlone || m_needsLoad || !m_questions.empty() || m_isBlocked || m_isAtCeiling || m_asksPerson || IsModelStarting()) return false;
    Queued message{NewUuid(), Json::array(), {}, m_leaves, std::exchange(m_relayed, {})};
    for (const auto& [from, whole] : message.relayed) message.content.push_back(TextBlock(whole));
    message.draft.attachments = std::exchange(m_relayedPictures, {});
    for (const Json& picture : ContentOf(message.draft)) message.content.push_back(picture);
    const std::string first = SentText(message.relayed.front().second);
    Deliver(app, std::move(message));
    TitleFrom(app, first);
    return true;
}

void Conversation::FollowWork(const Json& message) {
    m_lastSign = TaskClock();
    const std::string type = TextOf(message, "type");
    if (!TextOf(message, "parent_tool_use_id").empty()) return;
    if (type == "assistant")
        for (const Json& part : PartOf(PartOf(message, "message"), "content"))
            if (TextOf(part, "type") == "tool_use") m_work.TakeTool(TextOf(part, "name"));
    // What comes after the first answer of the turn can be read over. A report that begins a turn is what that turn is about.
    if (type != "user" || !m_isWorking || !m_hasAnswered || m_timeline.Entries().empty()) return;
    const ChatEntry& last = m_timeline.Entries().back();
    if (last.kind != Kind::Relayed || !last.text.contains("<task-id>")) return;
    const auto between = [&](const std::string& name) {
        const size_t from = last.text.find("<" + name + ">"), to = last.text.find("</" + name + ">");
        return from == std::string::npos || to == std::string::npos ? std::string() : last.text.substr(from + name.size() + 2, to - from - name.size() - 2);
    };
    // Such as: Agent "Review the sheet" finished. A command in the background says it too, and that is no report.
    const std::string line = between("summary");
    const size_t end = line.rfind('"');
    if (line.starts_with("Agent \"") && end != std::string::npos) m_work.TakeReport(line.substr(0, end + 1), line.substr(std::min(end + 2, line.size())));
}

int64_t Conversation::LimitReturns(const App& app) const {
    const int64_t now = Now();
    int64_t until = CeilingUntil(app);
    if (m_providerId == "claude" && !HasOtherModel()) {
        if (const Account* account = m_shared.accounts.Find(m_account.empty() ? m_processAccount : m_account)) until = std::max(until, account->LimitUntil(now));
    } else if (const auto use = app.chat.planUse.find(m_providerId + "/" + m_shared.providerAccounts.Active(m_providerId).id); use != app.chat.planUse.end()) {
        for (const AccountLimit& limit : use->second.Limits())
            if (limit.used >= 1) until = std::max(until, limit.returns);
    }
    return until > now ? until + kAfterLimit : now + kLimitUnknown;
}

Work::Facts Conversation::FactsOfWork() const {
    Work::Facts facts;
    facts.now = TaskClock(), facts.ended = m_lastSign;
    facts.still = GetSettings().Number("agent.keep-going-still") * 60;
    facts.isAskedWithoutList = HasOtherModel() || (m_providerId != "claude" && m_providerId != "codex");
    facts.hasFailed = m_endedBadly;
    for (const ChatEntry& entry : m_timeline.Entries() | std::views::reverse) {
        if (entry.kind != Kind::Text) {
            if (entry.kind == Kind::Tool || entry.kind == Kind::Person || entry.kind == Kind::Relayed) break;
            continue;
        }
        const size_t last = entry.text.find_last_not_of(" \t\r\n*_\"`)");
        facts.asksInText = last != std::string::npos && entry.text[last] == '?';
        break;
    }
    for (const RunningAgent& agent : m_timeline.Agents()) {
        const ChatEntry* begun = m_timeline.FindTool(agent.tool);
        const bool isInCommand = !begun || begun->tool.steps.empty() || IsInStep(begun->tool); // the makers without steps do not tell it
        facts.running.push_back({agent.name, std::max(agent.moved, agent.waited), true, isInCommand});
    }
    for (const BackgroundTask* task : m_timeline.Background().Shown())
        if (task->state == BackgroundTask::State::Working) facts.running.push_back({task->about, std::max(task->started, task->wrote), false, true});
    if (!m_work.Own().name.empty()) facts.running.push_back(m_work.Own());
    return facts;
}

std::string Conversation::TakeWorkSaid(App& app, const Json& said) {
    const auto textsOf = [&](const char* name) {
        std::vector<std::string> texts;
        for (const Json& each : PartOf(said, name))
            if (each.is_string()) texts.push_back(each.get<std::string>());
        return texts;
    };
    std::string answer;
    for (const std::string& each : m_work.TakeEntries(textsOf("open"), textsOf("done"))) answer += (answer.empty() ? "Not in the list: " : ", ") + each;
    if (!answer.empty()) answer += ". ";
    m_timeline.KeepTodos(m_work.List());
    Changed();
    const std::string rest = TextOf(said, "rest"), question = TextOf(said, "question");
    if (rest == "done") {
        const std::string open = m_work.SayDone();
        return answer + (open.empty() ? "ok" : "Not done, still open: " + open + ". Do it now, or close it with done.");
    }
    if (rest == "person") {
        if (question.empty()) throw std::runtime_error("Give the question");
        if (!GetSettings().On("agent.board")) return answer + "The Board is off. End your text with the question.";
        Json asked = {{"text", question}};
        for (const char* name : {"options", "look"})
            if (said.contains(name) && !said[name].is_null() && (!said[name].is_string() || !TextOf(said, name).empty())) asked[name] = said[name];
        const std::string stands = app.board.AskOfWork(app, *this, std::move(asked));
        m_work.SayAsked();
        return answer + (stands.empty() ? "Asked on the Board." : "Your question on the Board stands for it: " + stands + ".") + " The answer comes as a message. Do now what does not need it.";
    }
    if (rest == "own") {
        if (!m_timeline.Agents().empty() || m_timeline.Background().Working()) return answer + "ok. You go on when it ends.";
        m_work.SayOwn(question.empty() ? "What you started" : question, TaskClock());
        return answer + "ok. The editor does not see it, and asks again later.";
    }
    return answer + (NumberOf(m_work.Told(), "open") > 0 ? "ok" : "ok. Nothing is open. If all is done, say rest \"done\".");
}

void Conversation::KeepWorking(App& app) {
    if (m_timeline.TodoChanges() != m_todosSeen) m_todosSeen = m_timeline.TodoChanges(), m_work.TakeList(m_timeline.Todos()), Changed();
    else if (m_timeline.Todos().empty() && !m_work.List().empty() && !IsReading()) m_timeline.KeepTodos(m_work.List()); // a summary or another process does not tell it
    const int64_t now = TaskClock();
    if (now == std::exchange(m_workLooked, now) || now < m_lastSign + kSettles) return; // Claude Code begins a turn by itself a moment after an agent ended
    if (!GetSettings().On("agent.keep-going") || m_isHelper || IsWorking() || IsReading() || WaitsForModel() || IsModelStarting() || !m_questions.empty() || !m_queue.empty()) return;
    if (!m_relayed.empty() && !m_isBlocked) return; // at a limit it waits for the end of that, and goes in after it
    if (m_leaves || m_goesOnAfterStart || m_asksPerson || m_wasAlone || (m_wasCutOff && !m_work.LimitUntil()) || m_needsLoad || m_isLoading || m_rewinds || !m_status.empty() || !m_elsewhere.is_null()) return;
    if (m_providerId != "claude" && !m_shared.isTrusted(m_folder)) return; // Claude Code is asked about a folder only when that has programs of its own
    const bool waitsForPerson = app.board.Waits(app, *this);
    if (IsLoggedOut() || app.supervisor.HoldsUp(app, *this)) return;
    if (m_isAtLimit || m_isBlocked) {
        if (waitsForPerson) return;
        if (m_isBlocked && app.chat.IsLookingForAccount()) return; // it may go on with another one in a moment
        if (m_isAtCeiling) { // it said so itself, and LeaveCeiling goes on
            if (m_work.State() != Work::Rest::Limit && m_work.State() != Work::Rest::Stopped) m_work.TakeLimit(LimitReturns(app)), Changed();
            return;
        }
        if (m_work.State() != Work::Rest::Limit && m_work.State() != Work::Rest::Stopped) {
            m_work.TakeLimit(LimitReturns(app));
            if (const int64_t until = m_work.LimitUntil()) m_timeline.Add(Kind::Notice, "At the limit of its model. The editor goes on by itself at " + ClockText(until));
            Changed();
        }
        if (!m_work.HasLimitEnded(Now())) return;
        if (CanContinue()) return Repeat(app, "The limit is over");
        m_timeline.Add(Kind::Notice, "The limit is over. Going on from where it stopped"); // the editor started again meanwhile
        return Send(app, {Queued{NewUuid(), Json::array({TextBlock(kGoOn)}), {}, false}});
    }
    if (own || OwnAgents::AreAtWork(app, *this)) return; // OwnAgents sees the end of an agent and sends again what failed, and a report wakes the other
    Work::Facts facts = FactsOfWork();
    facts.waitsForPerson = waitsForPerson;
    const Work::Rest before = m_work.State();
    const std::string why = m_work.Why(facts);
    const Work::Step step = m_work.Next(facts);
    if (step != Work::Step::Nothing || m_work.State() != before) Changed();
    // A question of these in a text alone was not seen for hours, and this costs no turn.
    if (m_work.State() == Work::Rest::Asks && facts.isAskedWithoutList && GetSettings().On("agent.board")) return void(app.board.AskOfWork(app, *this, {{"text", LastLine()}}));
    if (step == Work::Step::GiveUp) {
        m_work.StandStill(facts, Now());
        // What the server refused three times no advice mends.
        if (!facts.hasFailed && m_work.MayAskLarger() && app.supervisor.AdviseWork(app, *this)) m_work.WaitForAdvice(), m_timeline.Add(Kind::Notice, "Nothing moved. A larger model is asked once what to do next");
        else m_timeline.Add(Kind::Problem, kStoppedWithWork + why);
    } else if (step == Work::Step::Repeat && CanContinue()) Repeat(app, "The request did not end well");
    else if (step != Work::Step::Nothing) {
        m_timeline.Add(Kind::Notice, "The editor told it to go on: " + why);
        Send(app, {Queued{NewUuid(), Json::array({TextBlock(m_work.Text(facts))}), {}, false}});
        m_isToldToGoOn = true;
    }
}

void Conversation::TakeAdvice(App& app, const Verdict& said) {
    const bool isAdvice = said.kind == Verdict::Kind::Advice;
    if (m_work.TakeAdvice(isAdvice ? said.act : "", said.needsPerson)) {
        Relay(app, "supervisor", std::format("You stopped with work left. A larger model looked at it. Cause: {}\nDo this next: {}\nThis is a check, not a word of the person.", said.cause, said.act));
    } else if (m_work.IsStuck()) {
        m_timeline.Add(Kind::Problem, kStoppedWithWork + m_work.Needs());
    }
    Changed();
}

void Conversation::TellToGoOn() { m_open.push_back({NewUuid(), Json::array({TextBlock(kGoOn)}), {}, false}), m_didSomething = true; }

void Conversation::SendHeld(App& app) {
    if (m_queue.empty()) return;
    if (m_providerId != "claude") {
        Queued next = std::move(m_queue.front());
        m_queue.erase(m_queue.begin());
        SendOrBrief(app, std::move(next));
        return;
    }
    Send(app, std::exchange(m_queue, {}));
}

void Conversation::SendWaited(App& app) {
    const auto first = std::ranges::find_if(m_queue, [](const Queued& message) { return !message.draft.text.empty() || !message.relayed.empty(); });
    const std::string words = first == m_queue.end() ? "" : first->draft.text.empty() ? SentText(first->relayed.front().second) : first->draft.text;
    SendHeld(app);
    m_modelBy = 0, m_goesUnread = false; // also when the person took back all that waited
    TitleFrom(app, words);
}

void Conversation::RemoveQueued(const std::string& id) {
    const auto found = std::ranges::find(m_queue, id, &Queued::id);
    if (found == m_queue.end()) return;
    const bool keepsRelayed = !found->draft.IsEmpty() && !found->relayed.empty();
    if (!found->isHeld && m_providerId == "claude" && m_link && m_link->IsRunning())
        m_link->AskControl({{"subtype", "cancel_async_message"}, {"message_uuid", id}}, [this, relayed = keepsRelayed ? found->relayed : decltype(m_relayed)()](const Json& answer, const std::string&) {
            if (relayed.empty() || !answer.contains("cancelled") || FlagOf(answer, "cancelled")) return;
            // Claude was already reading it, so what other windows said does not wait to go again.
            for (const auto& each : relayed)
                if (const auto waits = std::ranges::find(m_relayed, each); waits != m_relayed.end()) m_relayed.erase(waits);
            Show({"", {}, {}, false, relayed});
            Changed();
        });
    if (keepsRelayed) { // the person takes back only what they wrote
        if (m_relayed.empty()) m_relayedUntil = ImGui::GetTime() + GetSettings().Number("agent.join-messages");
        m_relayed.insert(m_relayed.begin(), std::make_move_iterator(found->relayed.begin()), std::make_move_iterator(found->relayed.end()));
    }
    m_queue.erase(found);
    m_timeline.Remove(id);
    Changed();
}

void Conversation::EditQueued(const std::string& id) {
    const auto found = std::ranges::find(m_queue, id, &Queued::id);
    if (found == m_queue.end()) return;
    Draft restored = found->draft;
    RemoveQueued(id);
    GiveBack(std::move(restored));
}

void Conversation::SendQueuedNow(App& app, const std::string& id) {
    const auto found = std::ranges::find(m_queue, id, &Queued::id);
    if (found == m_queue.end()) return;
    if (m_providerId == "claude" && m_isWorking && !m_leaves) return ReadNow(app, id);
    Queued chosen = std::move(*found);
    chosen.isHeld = true;
    m_queue.erase(found);
    for (Queued& other : m_queue) {
        if (!other.isHeld && m_providerId == "claude" && m_link && m_link->IsRunning())
            m_link->AskControl({{"subtype", "cancel_async_message"}, {"message_uuid", other.id}});
        other.isHeld = true;
    }
    m_queue.insert(m_queue.begin(), std::move(chosen));
    if (m_leaves) {
        if (!IsReading() && !IsStopping()) Leave(app, true);
    } else if (m_isWorking) Interrupt();
    else if (!m_comesBack) SendHeld(app);
    Changed();
}

void Conversation::ReadNow(App& app, const std::string& id) {
    if (m_comesBack || IsStopping()) return;
    const auto find = [&] { return std::ranges::find(m_queue, id, &Queued::id); };
    if (find()->isHeld) {
        std::vector<Queued> chosen, held;
        for (Queued& message : m_queue)
            if (message.isHeld) (message.id == id ? chosen : held).push_back(std::move(message));
        std::erase_if(m_queue, [](const Queued& message) { return message.isHeld; });
        Send(app, std::move(chosen));
        std::ranges::move(held, std::back_inserter(m_queue));
        Changed();
        if (const auto sent = find(); sent == m_queue.end() || sent->isHeld) return;
    }
    if (!m_link) return;
    std::vector<std::string> tools;
    for (const ChatEntry& entry : m_timeline.Entries())
        if (entry.kind == Kind::Tool && (entry.tool.state == ToolUse::State::Working || entry.tool.state == ToolUse::State::Asking)) tools.push_back(entry.tool.id);
    if (tools.empty()) return CutFor(id);
    struct Answers {
        size_t missing;
        bool allMoved = true;
    };
    const auto answers = std::make_shared<Answers>(tools.size());
    for (const std::string& tool : tools)
        m_link->AskControl({{"subtype", "background_tasks"}, {"tool_use_id", tool}}, [this, id, answers](const Json& answer, const std::string& problem) {
            answers->allMoved &= problem.empty() && FlagOf(answer, "backgrounded");
            if (--answers->missing == 0 && !answers->allMoved) CutFor(id);
        });
}

void Conversation::CutFor(const std::string& id) {
    if (!m_isWorking || IsStopping() || !m_link || std::ranges::find(m_queue, id, &Queued::id) == m_queue.end()) return;
    if (!m_canSendNow && m_timeline.HasAgentAtWork()) {
        m_timeline.Add(Kind::Notice, "Claude reads it when this answer ends. This version of Claude Code would stop the agents to read it now");
        return Changed();
    }
    if (!m_canSendNow) return Interrupt();
    m_endsForMessage = true;
    m_link->AskControl({{"subtype", "interrupt"}, {"send_now", true}, {"message_uuid", id}}, [this](const Json& answer, const std::string& problem) {
        if (!problem.empty() || TextOf(answer, "send_now") == "nothing_waiting") m_endsForMessage = false;
    });
}

} // namespace next
