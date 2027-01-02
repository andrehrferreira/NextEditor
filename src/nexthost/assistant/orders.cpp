#include "nexthost/assistant/orders.h"
#include "nexthost/windows.h"
#include <algorithm>
#include <cmath>
#include <format>

namespace next {
namespace {

constexpr size_t kMostOrders = 5;
/// Seconds that an order is on the bar before it goes by itself.
constexpr double kTimeToStop = 2;
constexpr const char* kOperation = "take_order";

} // namespace

const SpokenOrder& SpokenOrders::Add(SpokenOrder order) {
    if (m_waiting.size() >= kMostOrders) throw std::runtime_error("5 orders wait already. The person has to send or cancel one first");
    for (const Sentence& sentence : order.sentences) {
        if (m_given.insert(sentence.number).second) continue;
        order.needsConfirm = true;
        for (SpokenOrder& other : m_waiting)
            if (!other.IsFor(order) && std::ranges::contains(other.sentences, sentence.number, &Sentence::number)) other.needsConfirm = true;
    }
    order.id = std::format("order-{}", ++m_last);
    m_waiting.push_back(std::move(order));
    return m_waiting.back();
}

SpokenOrder SpokenOrders::Take(const std::string& id) {
    if (m_waiting.empty() || m_waiting.front().id != id) throw std::runtime_error("That order is not on the bar any more");
    SpokenOrder order = std::move(m_waiting.front());
    m_waiting.pop_front();
    problem.clear();
    return order;
}

void SpokenOrders::Confirm(HostBase& host, const std::string& id, bool isByVoice) { Send(host, Take(id), true, isByVoice); }

void SpokenOrders::Send(HostBase& host, const SpokenOrder& order, bool isConfirmed, bool isByVoice) {
    Json sentences = Json::array();
    for (const Sentence& each : order.sentences) sentences.push_back({{"number", each.number}, {"text", each.text}, {"by", each.by}, {"time", each.time}});
    Json parameters = {{"session", order.session}, {"sentences", std::move(sentences)}, {"note", order.note}, {"isConfirmed", isConfirmed}};
    if (isByVoice) parameters["isByVoice"] = true; // a window of a build of before refuses the name
    host.AskWindow(order.process, kOperation, std::move(parameters), [this, isConfirmed, project = order.project](const Json&, const std::string& wrong) {
        if (wrong.empty()) {
            m_results += std::format("- The order for {} reached its window. {}\n", project, isConfirmed ? "The person sent it" : "It went by itself, and the person did not confirm it");
            return m_sent.push_back(project);
        }
        // A window without the operation names it in its answer.
        problem = wrong.contains(kOperation) ? std::format("The window of {} takes no order. Nothing was sent", project) : std::format("The order did not reach {}: {}", project, wrong);
        m_results += std::format("- The order for {} did not reach its window\n", project);
    });
}

void SpokenOrders::Cancel(const std::string& id) { m_results += std::format("- The person canceled the order for {}\n", Take(id).project); }

void SpokenOrders::Show(const std::string& id) {
    if (!m_waiting.empty() && m_waiting.front().id == id && !m_waiting.front().shownAt) m_waiting.front().shownAt = SteadySeconds();
}

void SpokenOrders::Hide() {
    if (!m_waiting.empty()) m_waiting.front().shownAt = m_waiting.front().goesAt = 0;
}

void SpokenOrders::Update(HostBase& host, bool isAnswering) {
    if (m_waiting.empty()) return;
    SpokenOrder& first = m_waiting.front();
    if (first.needsConfirm || !first.shownAt || isAnswering) return void(first.goesAt = 0);
    if (!first.goesAt) first.goesAt = SteadySeconds() + kTimeToStop;
    else if (SteadySeconds() >= first.goesAt) Send(host, Take(first.id), false, false);
}

int SpokenOrders::SecondsLeft() const {
    if (m_waiting.empty() || !m_waiting.front().goesAt) return 0;
    return std::max(1, static_cast<int>(std::ceil(m_waiting.front().goesAt - SteadySeconds())));
}

} // namespace next
