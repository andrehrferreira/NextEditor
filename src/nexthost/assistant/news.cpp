#include "nexthost/assistant/news.h"
#include "agent/claude_link.h"
#include "nexthost/assistant/talk.h"
#include "nexthost/windows.h"
#include <algorithm>
#include <format>
#include <optional>

namespace next {
namespace {

constexpr double kTogether = 10;    // seconds
constexpr int64_t kLongTurn = 120;  // seconds
constexpr size_t kLongestName = 80, kLongestText = 200; // bytes
constexpr int kMostSentences = 5;

struct Line {
    const char* setting;
    std::string text;
    Phrase aloud = {};
    /// It never brings the bar, whatever the setting says.
    bool isQuiet = false;
};

/// The person has that conversation before their eyes, so they know it.
bool IsInFront(const HostBase& host, const HostEvent& event) {
    return std::ranges::any_of(host.Windows(), [&](const HostWindow& window) {
        return PartOf(window.report, "inFront") == true && std::ranges::any_of(window.conversations, [&](const HostConversation& each) { return each.isActive && each.session == event.session; });
    });
}

std::optional<Line> SentenceOf(const HostBase& host, const HostEvent& event) {
    const std::string project = event.project.empty() ? "a window without a folder" : InOneLine(event.project, kLongestName), text = InOneLine(event.text, kLongestText);
    // Aloud it is the name of the project and what became of it. The bar has the rest.
    const auto aloud = [&](std::format_string<const std::string&> english, std::format_string<const std::string&> portuguese) {
        const std::string inPortuguese = event.project.empty() ? "uma janela sem pasta" : project;
        return Phrase{std::format(english, project), std::format(portuguese, inPortuguese)};
    };
    if (event.kind == "account.limit") return Line{"assistant.news-person", std::format("{} stopped: its account{} is at its limit.", project, text.empty() ? "" : " " + text), aloud("{} stopped at the limit of its account.", "{} parou: a conta chegou ao máximo.")};
    if (event.kind == "service.empty") return Line{"assistant.news-person", text + ".", Both("An AI service needs you. The bar says why.", "Um serviço de IA precisa de você. A barra diz por quê.")};
    if (event.kind == "turn.ended") {
        if (NumberOf(event.more, "seconds") < kLongTurn || IsInFront(host, event)) return std::nullopt;
        return Line{"assistant.news-ended", std::format("{} finished \"{}\".", project, InOneLine(event.title, kLongestName)), aloud("{} finished.", "{} terminou.")};
    }
    if (event.kind == "window.crashed") return Line{"assistant.news-failed", std::format("The window of {} ended without a goodbye.", project), aloud("The window of {} fell.", "A janela de {} caiu.")};
    if (event.kind == "job.failed") return Line{"assistant.news-failed", std::format("A job of the AI services failed: {}", text), Both("A job of the AI services failed.", "Um trabalho dos serviços de IA falhou.")};
    if (event.kind == "ci.failed") return Line{"assistant.news-ci", std::format("CI failed in {}: {}.", project, text), aloud("CI failed in {}.", "O CI falhou em {}.")};
    if (event.kind == "ci.passed") return Line{"assistant.news-ci", std::format("CI passed in {}.", project), {}, true};
    return std::nullopt;
}

} // namespace

News::Way News::WayOf(const HostBase& host, const char* setting) {
    const std::string way = host.SettingText(setting);
    return way == "Off" ? Way::Off : way == "Number" ? Way::Number : Way::Bar;
}

void News::Take(const HostBase& host, const HostEvent& event) {
    const std::optional<Line> said = SentenceOf(host, event);
    if (!said) return;
    const Way way = WayOf(host, said->setting);
    if (way == Way::Off) return;
    if (!m_waiting.count++) m_since = SteadySeconds();
    const bool comes = way == Way::Bar && !said->isQuiet;
    m_waiting.comes |= comes;
    if (m_waiting.count > kMostSentences) return;
    m_waiting.text += (m_waiting.text.empty() ? "" : " ") + said->text;
    if (comes) m_waiting.aloud += said->aloud;
}

News::Said News::TakeDue() {
    if (!m_waiting.count || SteadySeconds() < m_since + kTogether) return {};
    Said said = std::exchange(m_waiting, {});
    if (said.count > kMostSentences) said.text += std::format(" And {} more.", said.count - kMostSentences);
    return said;
}

} // namespace next
