#include "agent/conversation.h"
#include "agent/codex_link.h"
#include "agent/conversation_parts.h"
#include "agent/handoff.h"
#include "app/app.h"
#include "platform/host.h"
#include "settings/settings.h"
#include <algorithm>
#include <format>
#include <stdexcept>
#include <utility>

namespace next {
namespace {

using Kind = ChatEntry::Kind;

std::string NotGiven(const std::string& server) { return "The person does not give you the server " + server + " now, or it changed since you started. Nothing was done, so go on without it."; }

} // namespace

const std::vector<AgentMode>& AgentModes() {
    static const std::vector<AgentMode> modes = {{"default", "Default", "Ask before edits", "Claude asks before it changes a file or runs a command"},
                                                 {"acceptEdits", "Accept edits", "Edit automatically", "Claude changes files without asking. Commands are still asked"},
                                                 {"auto", "Auto", "Auto mode", "Claude decides by itself what is safe, and asks about the rest"},
                                                 {"plan", "Plan", "Plan mode", "Claude looks at the project and shows a plan before it changes anything"},
                                                 {"bypassPermissions", "Bypass permissions", "Bypass permissions", "Nothing is asked, not even a command that can delete work"}};
    return modes;
}

std::string Conversation::UseServer(App& app, const std::string& server, const std::string& tool, const Json& input) {
    const auto found = std::ranges::find(m_given, server, &GivenServer::name);
    if (found == m_given.end() || !IsGiven(*found)) throw std::runtime_error(NotGiven(server));
    ServerUses::Use use{*found, tool, input};
    const std::string name = use.Name();
    if (own) OwnAgents::Follow(app, *this); // the parent can be stricter since the last frame
    if (m_mode == "plan" || (own && OwnAgents::OnlyPlans(app, *this))) throw std::runtime_error("The person is in plan mode, so nothing was done: look with your own tools, and present the plan before you change anything.");
    if (const std::string why = m_handsIn ? app.supervisor.WhatShuts(app, *this, name, input, "") : ""; !why.empty()) throw std::runtime_error(why);
    const bool isFree = (m_mode == "bypassPermissions" || IsFree(m_mode)) && m_canBypass && GetSettings().On("agent.bypass");
    if (isFree || m_serverUses.TakeYes(use)) return "";
    Question question;
    question.request = question.id = m_serverUses.Ask(std::move(use)), question.tool = name, question.input = input, question.isOfServer = true;
    question.rules = Json::array({{{"type", "addRules"}, {"behavior", "allow"}, {"destination", "session"}, {"rules", Json::array({{{"toolName", name}}})}}});
    m_questions.push_back(question);
    app.host.Wake();
    return question.id;
}

bool Conversation::HasYes(const std::string& question) {
    if (const std::optional<ServerUses::Answer> answer = m_serverUses.Take(question)) {
        if (answer->isYes) return true;
        throw std::runtime_error("The person refused this, so nothing was done. " + (answer->words.empty() ? "Do not try it in another way: go on without it, or end your answer." : "They said: " + answer->words));
    }
    const ServerUses::Use* use = m_serverUses.Asked(question);
    const auto drop = [&](const std::string& why) {
        std::erase_if(m_questions, [&](const Question& each) { return each.isOfServer && each.id == question; });
        m_serverUses.Forget(question);
        throw std::runtime_error(why);
    };
    if (!use || !std::ranges::contains(m_questions, question, &Question::id)) drop("The question to the person is gone, so nothing was done");
    if (!IsGiven(use->server)) drop(NotGiven(use->server.name));
    return false;
}

bool Conversation::IsGiven(const GivenServer& server) const { return std::ranges::contains(m_shared.givenIn(m_folder), server); }

AgentProvider Conversation::Provider() const {
    if (m_providerId == "claude") return AgentProvider::Claude;
    if (m_providerId == "antigravity") return AgentProvider::Antigravity;
    if (const ProviderSpec* spec = m_shared.FindProvider(m_providerId); spec && spec->protocol == AgentProtocol::Codex) return AgentProvider::Codex;
    return AgentProvider::Acp;
}

std::string Conversation::ProviderName() const {
    if (const ProviderSpec* spec = m_shared.FindProvider(m_providerId)) return spec->name;
    if (m_providerId == "antigravity") return "Antigravity";
    if (m_providerId == "claude") return "Claude Code";
    return m_providerId;
}

void Conversation::SetProvider(AgentProvider provider) {
    if (provider == AgentProvider::Claude) SetProvider(std::string("claude"));
    else if (provider == AgentProvider::Antigravity) SetProvider(std::string("antigravity"));
    else if (provider == AgentProvider::Codex) SetProvider(std::string("codex"));
    else SetProvider(std::string("opencode"));
}

void Conversation::SetProvider(const std::string& providerId) {
    if (providerId.empty() || m_providerId == providerId) return;
    if (m_comesBack) return void(m_timeline.Add(Kind::Notice, "Claude Code went on without this window and did not answer yet. Change the agent after that, or stop it first"));
    const std::string previousName = ProviderName();
    const bool hadWork = m_isWorking;
    CloseProcess();
    if (hadWork) EndTurn();
    m_providerId = providerId;
    if (m_mode != "plan") m_mode = "default"; // a mode of another maker can do more here than its name says
    m_nextMode.clear();
    if (!m_timeline.Entries().empty()) {
        m_handoff = BuildHandoff(m_timeline, previousName);
        if (!m_handoff.empty())
            m_timeline.Add(Kind::Notice, std::format("Switched to {} — prior context will be sent with your next message", ProviderName()));
    }
    m_model.clear();
    m_modelInUse.clear();
    m_session.clear();
    m_file.clear();
    m_cut.reset();
    m_hasBriefStart = m_isToldToShare = false;
    Changed();
}

void Conversation::SetMode(const std::string& mode) {
    if (m_providerId != "claude") return SetModeOfOther(mode);
    m_mode = mode;
    Changed();
    if (!m_link || !m_link->IsRunning()) return;
    if (mode == "bypassPermissions" && !m_canBypass && !m_isWorking && !m_comesBack) return CloseProcess();
    m_link->AskControl({{"subtype", "set_permission_mode"}, {"mode", mode}}, [this](const Json&, const std::string& problem) {
        if (!problem.empty()) m_timeline.Add(Kind::Problem, problem), m_mode = "default";
    });
}

void Conversation::SetModeOfOther(std::string mode) {
    const bool offersFree = GetSettings().On("agent.bypass");
    const std::vector<ProviderModeInfo> modes = m_shared.ModesOf(m_providerId);
    const auto found = std::ranges::find(modes, mode, &ProviderModeInfo::id);
    // The modes of Codex are known before it starts. Those of others are not, and their link says what became of the wish.
    if (mode.empty() || (IsFree(mode) && !offersFree) || (Provider() == AgentProvider::Codex && found == modes.end())) mode = "default";
    const std::string waited = std::exchange(m_nextMode, {});
    Changed();
    if (!m_link || !m_link->IsRunning()) return void(m_mode = mode);

    const bool wasFree = IsFree(m_mode), leavesFree = wasFree && !IsFree(mode);
    const bool restarts = m_link->NeedsNewStart(mode) || (IsFree(mode) && !m_canBypass) || (wasFree && m_mode != "bypassPermissions" && !offersFree);
    const std::string name = found != modes.end() && found->id == mode ? found->name : mode;
    if (restarts && m_isWorking && !leavesFree) {
        m_nextMode = mode;
        if (waited != mode) m_timeline.Add(Kind::Notice, std::format("{} goes to the mode {} when this answer ends", ProviderName(), name));
        return;
    }
    if (restarts) {
        const bool wasWorking = m_isWorking;
        for (Queued& message : m_queue) message.isHeld = true;
        CloseProcess();
        m_mode = mode;
        if (!wasWorking) return;
        EndTurn();
        m_timeline.Add(Kind::Notice, std::format("Interrupted: {} worked without asking, and stopped to go to the mode {}", ProviderName(), name));
        return;
    }
    if (mode == "bypassPermissions") { // the editor says yes, and the agent stays in the mode that it is in
        m_mode = mode;
        if (m_handsIn && m_providerId == "kimi") m_link->SetMode(mode); // its Auto does not ask about usual commands, which the lock has to see
        return;
    }
    if (m_mode == "bypassPermissions") m_mode = m_link->Mode().empty() ? "default" : m_link->Mode();
    m_link->SetMode(mode); // it tells the mode that it is in after that
}

bool Conversation::IsFree(const std::string& mode) const {
    const auto known = m_shared.providerModes.find(m_providerId);
    if (known == m_shared.providerModes.end()) return NeverAsks(mode);
    const auto found = std::ranges::find(known->second, mode, &ProviderModeInfo::id);
    return found == known->second.end() ? NeverAsks(mode) : NeverAsks(mode, found->name, found->description);
}

std::vector<ProviderModeInfo> AgentShared::ModesOf(const std::string& providerId) const {
    const ProviderModeInfo first = {"default", "Default", "The mode that the agent starts in."};
    const ProviderSpec* spec = FindProvider(providerId);
    std::vector<ProviderModeInfo> modes;
    if (const auto known = providerModes.find(providerId); known != providerModes.end()) modes = known->second;
    else if (spec && spec->protocol == AgentProtocol::Codex) modes = CodexLink::Modes();
    else if (providerId == "antigravity")
        modes = {{"default", "Default", "Ask before edits and commands, per your permission settings."},
                 {"acceptEdits", "Accept edits", "Approve file edits in the workspace without asking."},
                 {"auto", "Auto", "Approve edits and safe commands; ask before irreversible actions."},
                 {"plan", "Plan", "Plan carefully before executing a task."}};
    if (!GetSettings().On("agent.bypass")) std::erase_if(modes, [](const ProviderModeInfo& mode) { return NeverAsks(mode.id, mode.name, mode.description); });
    // One menu for every maker. What an agent does not have, the editor answers for (IsSafeUse).
    const std::vector<ProviderModeInfo> shared = {{"default", "Default", "Asks before it changes a file or runs a command."},
                                                  {"acceptEdits", "Accept edits", "Changes the files of the folder without asking. Commands are still asked."},
                                                  {"auto", "Auto", "Does by itself what is safe, and asks about the rest."},
                                                  {"plan", "Plan", "Looks at the project and shows a plan before it changes anything."}};
    const auto known = providerModes.find(providerId);
    const auto has = [&](const char* id) { return std::ranges::contains(modes, id, &ProviderModeInfo::id) || (known != providerModes.end() && std::ranges::contains(known->second, id, &ProviderModeInfo::id)); };
    const bool hasPlan = providerId == "kimi" || providerId == "grok";
    if (modes.empty()) modes.push_back(first);
    for (const ProviderModeInfo& mode : shared)
        if (mode.id != "default" && (mode.id != "plan" || hasPlan) && !has(mode.id.c_str())) modes.push_back(mode);
    for (ProviderModeInfo& mode : modes)
        if (const auto same = std::ranges::find(shared, mode.id, &ProviderModeInfo::id); same != shared.end()) {
            mode.name = same->name;
            if (mode.description.empty()) mode.description = same->description;
        }
    const auto place = [](const ProviderModeInfo& mode) { return mode.id == "acceptEdits" ? 1 : mode.id == "auto" ? 2 : mode.id == "plan" ? 4 : NeverAsks(mode.id, mode.name, mode.description) ? 5 : 3; };
    if (modes.size() > 1) std::ranges::stable_sort(modes.begin() + 1, modes.end(), {}, place); // the first one is the usual one of the agent
    if (GetSettings().On("agent.bypass") && !std::ranges::contains(modes, "bypassPermissions", &ProviderModeInfo::id)) modes.push_back({"bypassPermissions", "Bypass permissions", "Auto-approve all tool permission requests without prompting"});
    return modes;
}

void Conversation::SetModel(const std::string& model) {
    m_model = model;
    if (m_link && m_link->IsRunning() && !IsProcessOfOthers()) m_link->SetModel(model);
    Changed();
}

void Conversation::UseModelOfOthers(const std::string& model) {
    m_otherModel = model;
    Changed();
}

void Conversation::SetEffort(const std::string& effort) {
    m_effort = effort;
    if (m_link && m_link->IsRunning()) m_link->SetEffort(effort);
    Changed();
}

void Conversation::AskServers(App& app) {
    if (m_providerId == "antigravity") {
        m_servers.clear();
        m_servers.push_back({"nexteditor", (m_link && m_link->IsRunning()) ? "connected" : "idle", "", "editor"});
        if (!m_isAskingAgyServers) {
            m_agyServersBuffer.clear();
            m_isAskingAgyServers = AgyLink::AskServers(m_agyServers, m_shared.AgyOfTheDefaultAccount());
        }
        return;
    }
    if (m_providerId != "claude") {
        m_servers.clear();
        if (m_providerId == "codex") return; // it gets none from the editor, see CodexLink::OpenThread
        m_servers.push_back({"nexteditor", (m_link && m_link->IsRunning()) ? "connected" : "idle", "", "editor"});
        return;
    }
    if (!Start(app) || !m_link) return;
    m_link->AskControl({{"subtype", "mcp_status"}}, [this](const Json& answer, const std::string&) {
        m_servers.clear();
        for (const Json& each : PartOf(answer, "mcpServers")) m_servers.push_back({TextOf(each, "name"), TextOf(each, "status"), TextOf(each, "error"), TextOf(each, "scope")});
    });
}

void Conversation::ChangeServer(const std::string& name, bool isOn) {
    if (m_providerId == "antigravity") {
        if (name == "nexteditor" || m_isRunningAgyServerOp) return;
        m_agyReconnectAfter.clear();
        m_isRunningAgyServerOp = AgyLink::SetServerEnabled(m_agyServerOp, m_shared.AgyOfTheDefaultAccount(), name, isOn);
        return;
    }
    if (m_providerId == "claude" && m_link) m_link->AskControl({{"subtype", "mcp_toggle"}, {"serverName", name}, {"enabled", isOn}});
}
void Conversation::ReconnectServer(const std::string& name) {
    if (m_providerId == "antigravity") {
        if (name == "nexteditor") {
            if (!m_isWorking) CloseProcess();
            return;
        }
        if (m_isRunningAgyServerOp) return;
        m_isRunningAgyServerOp = AgyLink::SetServerEnabled(m_agyServerOp, m_shared.AgyOfTheDefaultAccount(), name, false);
        m_agyReconnectAfter = m_isRunningAgyServerOp ? name : "";
        return;
    }
    if (m_providerId == "claude" && m_link) m_link->AskControl({{"subtype", "mcp_reconnect"}, {"serverName", name}});
}
void Conversation::StopTask(const std::string& task) {
    if (m_providerId != "claude") {
        for (RunningAgent& agent : m_timeline.Agents())
            if (agent.task == task) agent.isStopping = true;
        m_timeline.Add(Kind::Notice, ProviderName() + " does not support stopping a single subagent; use Esc to stop the turn");
        return;
    }
    // One that waits does not run for Claude Code, so what it waits for is stopped, and then nothing wakes it.
    if (std::ranges::any_of(m_timeline.Agents(), [&](const RunningAgent& agent) { return agent.task == task && agent.isWaiting; })) {
        std::vector<std::string> work;
        for (const BackgroundTask* job : m_timeline.Background().Shown())
            if (!job->ended && job->owner == task) work.push_back(job->id);
        for (const RunningAgent& agent : m_timeline.Agents())
            if (agent.owner == task) work.push_back(agent.task);
        for (const std::string& each : work) StopTask(each);
        if (!work.empty()) return;
    }
    for (RunningAgent& agent : m_timeline.Agents())
        if (agent.task == task) agent.isStopping = true;
    m_timeline.Background().SetStopping(task, true);
    if (m_link) {
        m_link->AskControl({{"subtype", "stop_task"}, {"task_id", task}}, [this, task](const Json&, const std::string& problem) {
            if (problem.empty()) return;
            for (RunningAgent& agent : m_timeline.Agents())
                if (agent.task == task) agent.isStopping = false;
            m_timeline.Background().SetStopping(task, false);
        });
    }
}

void Conversation::AskAside(App& app, const std::string& text) {
    if (m_providerId == "antigravity") {
        if (m_shared.agyProgram.empty()) {
            m_timeline.Add(Kind::Problem, "Antigravity CLI (agy.exe) was not found");
            return;
        }
        if (const std::string why = m_shared.WhyNoAgyCommands(); !why.empty()) {
            m_timeline.Add(Kind::Problem, "Your question was not sent: /btw works " + why);
            return;
        }
        if (!m_shared.isTrusted(m_folder)) return;
        if (m_isAskingAgyAside) {
            m_timeline.Add(Kind::Notice, "A side question is already running");
            return;
        }
        m_timeline.Add(Kind::Notice, "Beside the conversation (/btw): " + text);
        m_agyAsideBuffer.clear();
        m_isAskingAgyAside = AgyLink::AskAside(m_agyAside, m_shared.AgyOfTheDefaultAccount(), m_folder, text);
        if (!m_isAskingAgyAside) m_timeline.Add(Kind::Problem, "Could not run /btw side question");
        return;
    }
    if (m_providerId != "claude") {
        m_timeline.Add(Kind::Notice, ProviderName() + " does not support /btw side questions");
        return;
    }
    if (const int64_t until = CeilingUntil(app))
        return void(m_timeline.Add(Kind::Problem, std::format("Your question beside the conversation was not sent: {}\nThe account reached {}. Ask again after {}, or allow more", text, CeilingText(CeilingOf().second), ClockText(until))));
    if (!Start(app) || !m_link) return;
    m_timeline.Add(Kind::Notice, "Beside the conversation: " + text);
    m_link->AskControl({{"subtype", "side_question"}, {"question", text}}, [this](const Json& answer, const std::string& problem) {
        m_timeline.Add(problem.empty() ? Kind::Local : Kind::Problem, problem.empty() ? TextOf(answer, "response") : problem);
    });
}

} // namespace next
