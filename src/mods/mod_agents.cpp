#include "mods/mod_agents.h"
#include "agent/tool_look.h"
#include "app/app.h"
#include <ranges>
#include <imgui.h>

namespace next {
namespace {

constexpr double kLookEvery = 0.25;

Json Told(const Conversation& tab, const RunningAgent& agent, const char* state, const std::string& doing, int64_t since) {
    const TokenUse use = tab.Lines().TokensOf(agent.tool);
    return {{"name", agent.name}, {"kind", agent.kind}, {"description", agent.about}, {"state", state}, {"doing", doing}, {"since", since}, {"input", use.input}, {"output", use.output}, {"cache", use.cache}};
}

/// Those that work, in the order in which they began, and then the ones that ended, the last one first.
Json AgentsOf(const App& app, const Conversation& tab) {
    constexpr const char* kEnds[] = {"done", "failed", "stopped", "ended"};
    Json agents = Json::array();
    for (const RunningAgent& agent : tab.Lines().Agents()) agents.push_back(Told(tab, agent, "working", DoingOf(app, agent, tab.Lines().FindTool(agent.tool), false), agent.started));
    for (const EndedAgent& ended : tab.Lines().Ended() | std::views::reverse) agents.push_back(Told(tab, ended.agent, kEnds[static_cast<int>(ended.end)], "", ended.time));
    return agents;
}

} // namespace

const Json& ModAgents::Look(const App& app) {
    if (ImGui::GetTime() < m_nextLook) return m_all;
    m_nextLook = ImGui::GetTime() + kLookEvery;
    Json now = Json::array();
    const Json known = app.chat.Describe();
    for (size_t i = 0; i < app.chat.Tabs().size(); ++i) {
        const Json& about = known[i]; // without its account, which is of the person
        now.push_back({{"title", about["title"]}, {"session", about["session"]}, {"state", about["state"]}, {"active", about.contains("active")}, {"agents", AgentsOf(app, *app.chat.Tabs()[i])}});
    }
    if (now != m_all) m_all = std::move(now), ++m_revision;
    return m_all;
}

} // namespace next
