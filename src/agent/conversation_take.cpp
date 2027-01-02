#include "agent/conversation.h"
#include "agent/agent_words.h"
#include "agent/conversation_parts.h"
#include "agent/relay.h"
#include "agent/safe_yes.h"
#include "app/app.h"
#include "code/editor_code.h"
#include "platform/files.h"
#include "platform/guard.h"
#include "settings/settings.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <utility>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

/// What Claude Code calls a login that is not good any more. One that only failed for now has another name, also when its text asks for a login.
constexpr const char* kLostLogin = "authentication_failed";
/// In the question of Claude Code whether a conversation may go on with another login.
constexpr const char* kAsksForOtherLogin = "belongs to another sign-in";
constexpr const char* kNotThis = "The person refused this. Go on in another way, or report what is missing.";

/// "You've hit your session limit, resets 3:45pm". Too many requests at once is another thing, and passes by itself.
bool IsLimitText(const std::string& text) { return text.contains("limit") && (text.contains("You've hit your") || text.contains("You've reached your") || text.contains("usage limit reached")); }

/// The words count only when the message has no name for its problem.
bool IsLostLogin(const std::string& error, const std::string& text) {
    return error == kLostLogin || (error.empty() && (text.contains("/login") || text.contains("OAuth session expired")));
}

/// What the other agents say then. For Claude Code "rate limit" is the thing that passes by itself.
bool IsLimitOfOthers(const std::string& text) {
    return IsLimitText(text) || text.contains("rate limit") || text.contains("RESOURCE_EXHAUSTED") || text.contains("resource_exhausted") || text.contains("quota exceeded") || text.contains("Quota exceeded");
}

bool IsAgyLoginText(const std::string& text) {
    return text.contains("UNAUTHENTICATED") || text.contains("unauthenticated") || text.contains("not logged in") || text.contains("Not logged in") || text.contains("agy login");
}

std::string ResultText(const Json& result) {
    if (std::string text = TextOf(result, "result"); !text.empty()) return text;
    std::string text;
    for (const Json& each : PartOf(result, "errors"))
        if (each.is_string()) text += (text.empty() ? "" : "\n") + each.get<std::string>();
    const std::string kind = TextOf(result, "subtype");
    return !text.empty() ? text : kind.empty() || kind == "success" ? "Claude Code stopped without saying why" : "Claude Code stopped: " + kind;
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

} // namespace

void Conversation::Answer(const std::string& request, const std::string& tool, const Json& answer) {
    m_link->AnswerPermission(request, answer);
    if (!m_link->Kept()) return;
    std::erase_if(m_answered, [&](const auto& each) { return !tool.empty() && each.second == tool; }); // that a later one came says it
    m_answered.emplace_back(request, tool);
}

void Conversation::Take(App& app, const Json& message) {
    const std::string type = TextOf(message, "type"), subtype = TextOf(message, "subtype");
    hasNews |= m_providerId == "claude" || m_isWorking; // the others say nothing new before a message
    m_isBetween |= type == "user" || type == "result";
    if (type == "control_request") return TakeRequest(app, message);
    if (type == "control_cancel_request") return void(std::erase_if(m_questions, [&](const Question& question) { return question.request == TextOf(message, "request_id"); }));
    if (type == "rate_limit_event") return TakeLimit(PartOf(message, "rate_limit_info"));
    if (type == "prompt_suggestion") return void(m_suggestion = TextOf(message, "suggestion"));
    if (type == "result") return TakeResult(message);
    // An agent that ends behind the answer makes Claude go on by itself, with no message of the person.
    if (!m_isWorking && ((type == "system" && subtype == "init") || (type == "stream_event" && TextOf(PartOf(message, "event"), "type") == "message_start"))) BeginTurn();
    if (type == "user" && FlagOf(message, "isReplay")) TakeReplay(message);
    if (type == "user") m_isBehindLimited |= IsLimitText(TextOf(PartOf(PartOf(message, "origin"), "failure"), "message"));
    if (type == "system" && subtype == "init") {
        m_modelInUse = TextOf(message, "model");
        m_canSendNow = std::ranges::any_of(PartOf(message, "capabilities"), [](const Json& each) { return each == "interrupt_send_now_v1"; });
    }
    // Kimi names a conversation by the first words of the message, which are those of the editor when it told what is open.
    if (const std::string title = TextOf(message, "title"); type == "system" && subtype == "session_title_changed" && !m_isNamed && !m_hasAskedTitle && !IsOnlyForModel(title) && !title.starts_with(kHandoffStart) && !title.starts_with(kContextStart))
        m_title = title, Changed();
    if (type == "system" && subtype == "status") {
        m_status = TextOf(message, "status");
        // In this mode the editor says yes for an agent of another maker, which itself stays in one of its own.
        if (const std::string mode = TextOf(message, "permissionMode"); !mode.empty() && (m_providerId == "claude" || m_mode != "bypassPermissions" || !m_canBypass))
            m_mode = mode;
    }
    if (type == "system" && subtype == "pre_tool_use") {
        SaveForTool(app, PartOf(message, "input"));
        return;
    }
    if (type == "system" && subtype == "agent_error") {
        const bool goesOn = FlagOf(message, "goes_on");
        m_timeline.Add(goesOn ? Kind::Notice : Kind::Problem, goesOn ? std::format("{} tries again: {}", ProviderName(), TextOf(message, "text")) : TextOf(message, "text"));
        return;
    }
    if (type == "system" && subtype == "context_usage") {
        if (const Json& usage = PartOf(message, "usage"); usage.is_object()) {
            const double input = NumberOf(usage, "inputTokens", NumberOf(usage, "input_tokens", NumberOf(usage, "used")));
            const double output = NumberOf(usage, "outputTokens", NumberOf(usage, "output_tokens"));
            const double cached = NumberOf(usage, "cachedInputTokens", NumberOf(usage, "cacheReadTokens", NumberOf(usage, "cache_read_input_tokens")));
            const double thought = NumberOf(usage, "thoughtTokens", NumberOf(usage, "reasoningTokens"));
            const double total = NumberOf(usage, "totalTokens", NumberOf(usage, "used", input + output));
            const double maxTokens = NumberOf(usage, "maxTokens", NumberOf(usage, "size", NumberOf(usage, "contextWindow", m_context.most)));
            std::vector<std::pair<std::string, double>> parts;
            if (input > 0) parts.emplace_back("Input", input);
            if (cached > 0) parts.emplace_back("Cache", cached);
            if (output > 0) parts.emplace_back("Output", output);
            if (thought > 0) parts.emplace_back("Thinking", thought);
            if (total > 0 || maxTokens > 0) m_context = {total, maxTokens, std::move(parts)};
        }
        return;
    }
    if (type == "system" && subtype == "past") {
        const std::vector<ChatEntry> since = std::exchange(m_timeline.Entries(), {}); // the person did not wait for it, and can have stopped it too
        m_timeline.Clear();
        if (FlagOf(message, "is_cut")) m_timeline.Add(Kind::Notice, ProviderName() + " has more from before, which does not show here");
        for (const Json& each : PartOf(message, "messages")) m_timeline.Take(each, true);
        m_timeline.EndTurn();
        std::ranges::copy(since, std::back_inserter(m_timeline.Entries()));
        return;
    }
    if (type == "system" && subtype == "commands") {
        std::vector<SlashCommand> cmds;
        for (const Json& each : PartOf(message, "commands"))
            cmds.push_back({TextOf(each, "name"), TextOf(each, "description"), TextOf(each, "argumentHint")});
        m_shared.providerCommands[m_providerId] = cmds;
        if (m_providerId == "antigravity") m_shared.agyCommands = std::move(cmds);
        return;
    }
    if (type == "assistant" && TextOf(message, "parent_tool_use_id").empty()) m_error = TextOf(message, "error");
    if (type == "user" && !m_answered.empty()) // the lines show that these tools ended
        for (const Json& part : PartOf(PartOf(message, "message"), "content"))
            std::erase_if(m_answered, [&](const auto& each) { return !each.second.empty() && each.second == TextOf(part, "tool_use_id"); });
    // The others do not say that they took a message. When they begin to write they have it, and it would go twice after a restart.
    if (m_providerId != "claude" && type == "stream_event" && !m_isTaken && m_link && m_link->IsReady()) SetTaken(), Changed();
    const Timeline::News news = m_timeline.Take(message, false);
    m_didSomething |= news.didSomething;
    FollowWork(message);
    m_hasAnswered |= news.didSomething && TextOf(message, "parent_tool_use_id").empty(); // agents use tools meanwhile
    if (news.didSomething) SetTaken(), KeepFile();
    if (news.changedFiles) app.ScanNow();
}

void Conversation::BeginTurn() {
    if (std::exchange(m_isUnsent, false)) { // it goes after this turn, when it may
        m_queue.insert(m_queue.begin(), std::make_move_iterator(m_open.begin()), std::make_move_iterator(m_open.end()));
        m_open.clear(), m_isAtCeiling = m_isBlocked = m_isAtLimit = false;
    }
    if (!m_isBlocked) m_open.clear(), m_didSomething = false; // what the limit ended is still to be done
    m_error.clear();
    m_isLimited = m_hasAnswered = m_wasStopped = false, m_isWorking = true, m_workingSince = ImGui::GetTime();
}

void Conversation::SetTaken() { m_isTaken = true, m_isToldToGoOn = false; }

void Conversation::TakeReplay(const Json& message) {
    SetTaken();
    const auto found = std::ranges::find(m_queue, TextOf(message, "uuid"), &Queued::id);
    if (found == m_queue.end()) return;
    // It is part of the turn from now on, in the middle of an answer or as the next one, and so is what was sent before it.
    if (!m_isWorking) BeginTurn();
    std::ranges::move(m_queue.begin(), found + 1, std::back_inserter(m_open));
    m_queue.erase(m_queue.begin(), found + 1);
}

void Conversation::TakeLimit(const Json& info) {
    if (m_providerId != "claude") return;
    if (Account* account = m_shared.accounts.Find(m_processAccount)) m_shared.accounts.TakeLimit(*account, info);
    m_isLimited |= TextOf(info, "status") == "rejected" && !FlagOf(info, "isUsingOverage"); // with extra usage it goes on
}

void Conversation::TakeResult(const Json& result) {
    SetTaken();
    KeepFile();
    const std::string text = ResultText(result);
    const bool wasInterrupted = std::exchange(m_isInterrupted, false), wasCut = std::exchange(m_endsForMessage, false);
    const bool failed = FlagOf(result, "is_error") && !(wasCut && TextOf(result, "subtype") == "error_during_execution");
    EndTurn();
    const auto endsWith = [&](Kind kind, std::string_view text = {}) { return !m_timeline.Entries().empty() && m_timeline.Entries().back().kind == kind && (text.empty() || m_timeline.Entries().back().text == text); };
    Account* account = m_providerId != "claude" ? nullptr : m_shared.accounts.Find(m_processAccount);
    std::string words = text;
    if (account && !account->service.empty()) {
        const ModelService::News news = m_shared.others.TakeNews(m_line);
        m_cost += news.cost;
        if (failed && !news.problem.empty()) words = news.problem;
        account = nullptr; // what follows is about the limits and the login of Claude
    }
    const bool isLoggedOut = failed && !wasInterrupted && account && IsLostLogin(m_error, text);
    // For each agent that ends at the limit Claude Code begins a turn, and after the first it ends them without a request and without a word.
    const bool isSilent = std::exchange(m_isBehindLimited, false) && !m_hasAnswered && !wasInterrupted && !wasCut && account;
    const bool isBlocked = isLoggedOut || isSilent || (failed && !wasInterrupted && (m_providerId != "claude" ? IsLimitOfOthers(text) : account && (m_isLimited || IsLimitText(text))));
    if (isBlocked) m_isBlocked = true, m_isLoggedOut = isLoggedOut;
    else if (wasInterrupted || (!failed && m_hasAnswered)) m_isBlocked = m_isLoggedOut = false; // any other end leaves it as it was
    m_asksPerson = failed && account && text.contains(kAsksForOtherLogin);
    if (m_providerId != "claude") {
        if (m_providerId == "antigravity") {
            if (failed && !wasInterrupted && IsAgyLoginText(text)) m_shared.agyNeedsLogin = true;
            else if (!failed) m_shared.agyNeedsLogin = false;
        }
        if (const Json& usage = PartOf(result, "usage"); usage.is_object()) {
            const double input = NumberOf(usage, "inputTokens", NumberOf(usage, "input_tokens"));
            const double output = NumberOf(usage, "outputTokens", NumberOf(usage, "output_tokens"));
            const double cached = NumberOf(usage, "cachedInputTokens", NumberOf(usage, "cacheReadTokens", NumberOf(usage, "cache_read_input_tokens")));
            const double thought = NumberOf(usage, "thoughtTokens", NumberOf(usage, "reasoningTokens"));
            const double total = NumberOf(usage, "totalTokens", input + output);
            const double maxTokens = NumberOf(usage, "maxTokens", NumberOf(usage, "contextWindow", m_context.most));
            std::vector<std::pair<std::string, double>> parts;
            if (input > 0) parts.emplace_back("Input", input);
            if (cached > 0) parts.emplace_back("Cache", cached);
            if (output > 0) parts.emplace_back("Output", output);
            if (thought > 0) parts.emplace_back("Thinking", thought);
            if (total > 0 || maxTokens > 0) m_context = {total, maxTokens, std::move(parts)};
        }
    }
    if (account) {
        if (isLoggedOut) m_shared.accounts.TakeLostLogin(*account);
        else if (isBlocked) m_shared.accounts.TakeRefusal(*account);
        else if (!failed && m_hasAnswered && account == &GoesOnWith()) {
            account->isSpent = false;
            if (std::exchange(account->isLoginLost, false)) account->state = Account::State::In;
        }
        // Claude went on by itself, as after an agent, so there is no message to send again. It is told to go on instead.
        if (m_isBlocked && m_open.empty()) TellToGoOn();
    }
    if (wasInterrupted && !endsWith(Kind::Notice, "Interrupted")) m_timeline.Add(Kind::Notice, "Interrupted");
    if (failed && !wasInterrupted && !isSilent && (!m_isBlocked || isBlocked) && (!endsWith(Kind::Problem) || words != text)) m_timeline.Add(Kind::Problem, words);
    // What did not end well can be sent again. What the person stopped cannot.
    if (wasInterrupted || (!failed && !m_isBlocked)) m_open.clear();
    m_wasStopped = wasInterrupted;
    if (m_wasStopped) m_work.StopHere();
    m_endedBadly = failed && !wasInterrupted;
    m_isAtLimit = m_endedBadly && !isLoggedOut && (isBlocked || (HasOtherModel() && IsLimitOfOthers(words)));
    if (m_endedBadly && !m_isAtLimit && !isLoggedOut && (IsLostLogin(m_error, words) || IsAgyLoginText(words))) m_work.StopHere(); // only the person has the login
    AskMeters();
    Changed();
}

void Conversation::AskMeters() {
    if (m_providerId != "claude" || !m_link || m_comesBack) return;
    m_link->AskControl({{"subtype", "get_context_usage"}, {"detail", "summary"}}, [this](const Json& answer, const std::string& problem) {
        if (!problem.empty()) return;
        const int64_t size = m_shared.others.SizeOf(m_modelOfProcess); // Claude Code knows only two sizes
        m_context = {NumberOf(answer, "totalTokens"), size ? static_cast<double>(size) : NumberOf(answer, "maxTokens"), {}};
        for (const Json& part : PartOf(answer, "categories"))
            if (const double tokens = NumberOf(part, "tokens"); tokens > 0) m_context.parts.emplace_back(TextOf(part, "name"), tokens);
    });
    if (HasOtherModel()) return; // it has no limits of a plan
    // Never this process: it asks the internet for them and reads nothing until that answers, and then each command whose hook
    // waits for the editor fails after 10 s.
    if (Account* account = m_shared.accounts.Find(m_processAccount)) m_shared.accounts.Freshen(*account);
}

std::string Conversation::WordOfThrift(const std::string& agent) {
    const auto running = std::ranges::find(m_timeline.Agents(), agent, &RunningAgent::task);
    return running == m_timeline.Agents().end() ? "" : m_thrift.TakeWord(agent, m_timeline.ContextOf(running->tool));
}

std::string Conversation::WhatShutsOther(App& app, const Json& asked) const {
    if (!m_handsIn) return {};
    const auto shuts = [&](std::string tool, const Json& input) {
        if (tool.contains("__") && !tool.starts_with("mcp__")) tool = "mcp__" + tool; // as the list of steps names it
        const std::string why = app.supervisor.WhatShuts(app, *this, tool, input, "");
        return !why.empty() || TextOf(input, "command").empty() ? why : app.supervisor.WhatShuts(app, *this, "", input, ""); // each agent has its own name for a shell
    };
    if (std::string why = shuts(TextOf(asked, "called"), PartOf(asked, "input")); !why.empty()) return why;
    const ChatEntry* told = m_timeline.FindTool(TextOf(asked, "tool_use_id")); // a question can say less than the use before it
    return told ? shuts(told->tool.name, told->tool.input) : "";
}

bool Conversation::IsSafeToAllow(const Json& asked) const {
    const std::string tool = TextOf(asked, "tool_name"), mode = m_link->Mode();
    if (tool == "AskUserQuestion" || tool == "ExitPlanMode" || !m_shared.isTrusted(m_folder)) return false;
    if (PartOf(asked, "starts_agent") == true) { // as Claude Code, which asks about none in any mode. What it does is judged by this folder, so it has to work here
        const Json& input = PartOf(asked, "input");
        const std::string place = TextOf(input, "cwd");
        std::error_code error;
        return TextOf(input, "isolation") != "worktree" && (place.empty() || std::filesystem::equivalent(PathFrom(place), m_folder, error));
    }
    if (!m_link->EditorFills()) return false;
    // Only these two tell the server of a tool in its name, Grok inside of the one that calls them. A command can have any title.
    const bool isGrokCall = m_providerId == "grok" && tool == "use_tool" && TextOf(PartOf(asked, "input"), "tool_name").starts_with("nexteditor__");
    const std::string own = m_providerId == "kimi" ? tool : isGrokCall ? TextOf(asked, "called") : "";
    if (IsOwnTool(own) && TextOf(asked, "kind") != "execute" && !PartOf(asked, "input").contains("command")) {
        const Json& given = PartOf(asked, "input");
        const Json& input = m_providerId == "grok" ? PartOf(given, "tool_input") : given;
        const AgentEffect effect = EffectOf(own, input);
        return effect == AgentEffect::Looks || (effect == AgentEffect::Changes && IsSafeUse(m_folder, mode, {"edit", "edit", {{"path", TextOf(input, "path")}}, {}}));
    }
    AskedUse use{tool, TextOf(asked, "kind"), PartOf(asked, "input"), {}};
    for (const Json& path : PartOf(asked, "paths"))
        if (path.is_string()) use.paths.push_back(path.get<std::string>());
    if (!IsSafeUse(m_folder, mode, use)) return false;
    const ChatEntry* told = m_timeline.FindTool(TextOf(asked, "tool_use_id")); // a question can say less than the use before it
    if (!told || !told->tool.input.is_object() || told->tool.input.empty()) return true;
    use.tool = told->tool.name, use.input = told->tool.input;
    return IsSafeUse(m_folder, mode, use);
}

void Conversation::TakeRequest(App& app, const Json& message) {
    if (!m_link) return;
    const std::string request = TextOf(message, "request_id");
    const Json& asked = PartOf(message, "request");
    if (TextOf(asked, "subtype") == "hook_callback" && TextOf(asked, "callback_id") == kBeforeFile) {
        const Json& input = PartOf(asked, "input");
        Json answer = {{"continue", true}};
        SaveForTool(app, PartOf(input, "tool_input"));
        if (const std::string word = WordOfThrift(TextOf(input, "agent_id")); !word.empty()) answer["hookSpecificOutput"] = {{"hookEventName", "PreToolUse"}, {"additionalContext", word}};
        return Answer(request, TextOf(asked, "tool_use_id"), answer);
    }
    if (TextOf(asked, "subtype") == "hook_callback" && TextOf(asked, "callback_id") == kBeforeCommand) {
        const Json& input = PartOf(asked, "input");
        const std::string tool = TextOf(input, "tool_name");
        Json answer = {{"continue", true}};
        if (const std::string why = m_handsIn ? app.supervisor.WhatShuts(app, *this, tool, PartOf(input, "tool_input"), TextOf(input, "cwd")) : ""; !why.empty())
            answer["hookSpecificOutput"] = {{"hookEventName", "PreToolUse"}, {"permissionDecision", "deny"}, {"permissionDecisionReason", why}};
        else if (tool.empty() || tool == "Bash" || tool == "PowerShell")
            if (Json held = m_thrift.BeforeCommand(TextOf(input, "agent_id"), PartOf(input, "tool_input")); !held.is_null()) answer["hookSpecificOutput"] = std::move(held);
        return Answer(request, TextOf(asked, "tool_use_id"), answer);
    }
    if (TextOf(asked, "subtype") == "hook_callback" && TextOf(asked, "callback_id") == kAfterCommand) {
        const Json& input = PartOf(asked, "input");
        Json answer = {{"continue", true}};
        const std::string agent = TextOf(input, "agent_id");
        std::string word = GetGuard().TakeWord(m_link->Id(), agent);
        if (const std::string more = WordOfThrift(agent); !more.empty()) word += (word.empty() ? "" : "\n") + more;
        if (!word.empty()) answer["hookSpecificOutput"] = {{"hookEventName", TextOf(input, "hook_event_name")}, {"additionalContext", word}};
        return Answer(request, TextOf(asked, "tool_use_id"), answer);
    }
    if (TextOf(asked, "subtype") != "can_use_tool") {
        return m_link->Decline(request);
    }
    Question question;
    question.request = request;
    question.id = TextOf(asked, "tool_use_id"), question.agent = TextOf(asked, "agent_id"), question.tool = TextOf(asked, "tool_name");
    question.input = PartOf(asked, "input"), question.rules = PartOf(asked, "permission_suggestions"), question.reason = TextOf(asked, "decision_reason");
    if (own) question.rules = OwnAgents::RulesFor(question.rules);
    const std::string shut = m_providerId != "claude" ? WhatShutsOther(app, asked) : "";
    if (own && m_providerId != "claude") OwnAgents::Follow(app, *this); // the parent can be stricter since the last frame
    const bool isSafe = m_providerId != "claude" && shut.empty() && IsSafeToAllow(asked);
    if (m_providerId != "claude" && shut.empty()) SaveForTool(app, question.input);
    // Grok calls the tools of servers through one of its own. The use keeps the name and the input of the one inside, by which the editor finds who calls it.
    const bool isInside = m_providerId == "grok" && question.tool == "use_tool" && PartOf(question.input, "tool_input").is_object();
    m_timeline.ToolOf(question.id, isInside ? TextOf(asked, "called") : question.tool, isInside ? PartOf(question.input, "tool_input") : question.input).tool.state = ToolUse::State::Asking;
    m_questions.push_back(question);
    if (own && question.tool == "ExitPlanMode" && OwnAgents::OnlyPlans(app, *this)) return Refuse(m_questions.size() - 1, "You only plan here. End your turn with the plan as your report.");
    if (!shut.empty()) {
        Refuse(m_questions.size() - 1, shut);
        if (m_toldShut.insert(shut).second) Relay(app, "supervisor", "Refused: " + shut); // these agents hear a no without its words
        return;
    }
    if (m_providerId != "claude") { // Claude Code allows by itself in this mode, and what it asks all the same is for the person
        m_questions.back().isByItself = true;
        if (m_mode == "bypassPermissions" && m_canBypass && GetSettings().On("agent.bypass") && question.tool != "AskUserQuestion") Allow(m_questions.size() - 1, nullptr, nullptr);
        else if (isSafe) Allow(m_questions.size() - 1, nullptr, nullptr);
        else m_questions.back().isByItself = false;
        return; // the name of a tool comes from the agent, so it proves nothing about whose tool it is
    }
    if (!IsOwnTool(question.tool)) return;
    // The operations of the editor are known here, and those that only look are never worth a question.
    const AgentEffect effect = EffectOf(question.tool, question.input);
    const bool isFree = m_mode == "bypassPermissions" || effect == AgentEffect::Looks || (effect == AgentEffect::Changes && (m_mode == "acceptEdits" || m_mode == "auto"));
    if (m_mode == "plan" && effect != AgentEffect::Looks) Refuse(m_questions.size() - 1, "The person is in plan mode: look, and present the plan before you change anything.");
    else if (isFree) Allow(m_questions.size() - 1, nullptr, nullptr);
}

void Conversation::Allow(size_t index, const Json& given, const Json& input) {
    if (index >= m_questions.size()) return;
    const Json rules = own ? OwnAgents::RulesFor(given) : given;
    const Question question = std::move(m_questions[index]);
    m_questions.erase(m_questions.begin() + static_cast<std::ptrdiff_t>(index));
    if (question.isOfServer) return m_serverUses.Say(question.id, {true, ""}, std::ranges::any_of(rules, [](const Json& rule) { return TextOf(rule, "type") == "addRules"; }));
    if (!m_given.empty() && !question.isByItself) m_serverUses.Keep(question.tool, question.input);
    if (m_link) {
        Json answer = {{"behavior", "allow"}, {"updatedInput", input.is_object() ? input : question.input}};
        if (rules.is_array() && !rules.empty()) answer["updatedPermissions"] = rules;
        Answer(question.request, question.id, answer);
    }
    if (ChatEntry* entry = m_timeline.FindTool(question.id)) entry->tool.state = ToolUse::State::Working, ++entry->revision;
    for (const Json& rule : rules)
        if (TextOf(rule, "type") != "setMode") continue;
        else if (m_providerId == "claude") m_mode = TextOf(rule, "mode");
        else SetMode(TextOf(rule, "mode"));
}

void Conversation::Refuse(size_t index, const std::string& message) {
    if (index >= m_questions.size()) return;
    const Question question = std::move(m_questions[index]);
    m_questions.erase(m_questions.begin() + static_cast<std::ptrdiff_t>(index));
    if (question.isOfServer) return m_serverUses.Say(question.id, {false, message == question.message ? message : ""}, false); // the agent hears it as the result of its tool, so nothing has to stop
    const bool stops = message.empty() && !own; // an agent of the editor has nobody who tells it how to go on
    if (m_link) Answer(question.request, question.id, {{"behavior", "deny"}, {"message", !message.empty() ? message : own ? kNotThis : kStop}, {"interrupt", stops}});
    m_isInterrupted |= stops;
    if (ChatEntry* entry = m_timeline.FindTool(question.id)) entry->tool.state = ToolUse::State::Refused, ++entry->revision;
}

} // namespace next
