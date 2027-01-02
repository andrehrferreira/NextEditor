#include "nexthost/assistant/open_questions.h"
#include "agent/claude_link.h"
#include "nexthost/windows.h"
#include <algorithm>
#include <format>

namespace next {
namespace {

constexpr const char* kOperation = "answer_question";

bool IsSame(const OpenQuestion& one, const OpenQuestion& other) { return one.process == other.process && one.session == other.session && one.asked.id == other.asked.id; }

} // namespace

std::string OpenQuestion::Id() const { return std::format("{}/{}/{}/{}", process, session, asked.id, tries); }

std::optional<OpenQuestion> OpenQuestions::Update(const std::vector<HostWindow>& windows) {
    std::vector<OpenQuestion> now;
    std::optional<OpenQuestion> news;
    for (const HostWindow& window : windows)
        for (const HostConversation& each : window.conversations)
            if (each.question) now.push_back({.process = window.process, .project = window.project.empty() ? "No folder" : window.project, .session = each.session, .asked = *each.question});
    std::erase_if(m_open, [&](const OpenQuestion& old) { return std::ranges::none_of(now, [&](const OpenQuestion& each) { return IsSame(old, each); }); });
    for (OpenQuestion& each : now) {
        if (std::ranges::any_of(m_open, [&](const OpenQuestion& old) { return IsSame(old, each); })) continue;
        const auto window = std::ranges::find(windows, each.process, &HostWindow::process);
        if (PartOf(window->report, "inFront") != true) news = each;
        m_open.push_back(std::move(each));
    }
    LookAtFirst();
    return std::exchange(m_hasLooked, true) ? news : std::nullopt;
}

const OpenQuestion* OpenQuestions::First() const {
    const auto first = std::ranges::find(m_open, false, &OpenQuestion::isAnswered);
    return first == m_open.end() ? nullptr : &*first;
}

size_t OpenQuestions::Others() const {
    const auto all = static_cast<size_t>(std::ranges::count(m_open, false, &OpenQuestion::isAnswered));
    return all ? all - 1 : 0;
}

void OpenQuestions::LookAtFirst() {
    const OpenQuestion* first = First();
    const std::string now = first ? first->Id() : "";
    if (std::exchange(m_first, now) != now) m_since = SteadySeconds();
}

OpenQuestion& OpenQuestions::Take(const std::string& id) {
    const auto first = std::ranges::find(m_open, false, &OpenQuestion::isAnswered);
    if (first == m_open.end() || first->Id() != id) throw std::runtime_error("That question is not on the bar any more");
    return *first;
}

void OpenQuestions::Answer(HostBase& host, const std::string& id, int choice) {
    OpenQuestion& question = Take(id);
    if (choice < 0 || choice >= static_cast<int>(question.asked.choices.size())) throw std::runtime_error("That question has no such choice. Its window has all of them");
    question.isAnswered = true;
    problem.clear();
    host.AskWindow(question.process, kOperation, {{"session", question.session}, {"id", question.asked.id}, {"choice", choice}}, [this, asked = question](const Json&, const std::string& wrong) {
        if (wrong.empty()) return; // the next report is without it
        problem = wrong.contains(kOperation) ? std::format("The window of {} takes no answer from here. Open it to answer", asked.project) : std::format("The answer did not reach {}: {}", asked.project, wrong);
        for (OpenQuestion& each : m_open)
            if (IsSame(each, asked)) each.isAnswered = false, ++each.tries;
    });
    LookAtFirst();
}

void OpenQuestions::Later(const std::string& id) {
    const auto place = m_open.begin() + (&Take(id) - m_open.data());
    std::rotate(place, place + 1, m_open.end());
    LookAtFirst();
}

} // namespace next
