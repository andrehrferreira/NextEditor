#include "nexthost/assistant/aloud.h"
#include "nexthost/assistant/talk.h"
#include <algorithm>

namespace next {
namespace {

constexpr size_t kLongestName = 80; // bytes

/// The states that a window reports, the one that needs the person most first. Any other is a conversation at rest.
struct StateAloud {
    std::string_view state, english, portuguese;
};
constexpr StateAloud kStates[] = {
    {"waits for the person", "waits for you", "espera por você"},
    {"stopped at the limit of the account", "stopped at the limit of its account", "parou: a conta chegou ao máximo"},
    {"interrupted", "was interrupted", "foi interrompido"},
    {"stands still with work left", "stands still with work left", "está parado com trabalho por fazer"},
    {"working", "is working", "está trabalhando"},
};
constexpr StateAloud kAtRest = {"", "is at rest", "está em repouso"};

/// The place in kStates of what needs the person most in a window.
size_t StateOf(const HostWindow& window) {
    size_t first = std::size(kStates);
    for (const HostConversation& each : window.conversations)
        first = std::min(first, static_cast<size_t>(std::ranges::find(kStates, each.question ? kStates[0].state : std::string_view(each.state), &StateAloud::state) - std::begin(kStates)));
    return first;
}

} // namespace

Phrase WindowsAloud(const std::vector<HostWindow>& windows) {
    if (windows.empty()) return Both("No window is open.", "Nenhuma janela está aberta.");
    std::vector<const HostWindow*> sorted;
    for (const HostWindow& window : windows) sorted.push_back(&window);
    std::ranges::stable_sort(sorted, {}, [](const HostWindow* window) { return StateOf(*window); });
    Phrase all;
    for (const HostWindow* window : sorted) {
        const size_t state = StateOf(*window);
        const StateAloud& words = state < std::size(kStates) ? kStates[state] : kAtRest;
        const std::string project = InOneLine(window->project, kLongestName);
        all += {std::format("{} {}.", project.empty() ? "A window without a folder" : project, words.english), std::format("{} {}.", project.empty() ? "Uma janela sem pasta" : project, words.portuguese)};
    }
    return all;
}

Phrase QuestionAloud(const OpenQuestion& question) {
    const std::string project = InOneLine(question.project, kLongestName);
    if (question.asked.kind == "permission") return Both("{} asks for a permission.", "{} pede uma permissão.", project);
    if (question.asked.kind == "plan") return Both("{} has a plan for you to read.", "{} tem um plano para você ler.", project);
    return Both("{} has a question for you.", "{} tem uma pergunta para você.", project);
}

} // namespace next
