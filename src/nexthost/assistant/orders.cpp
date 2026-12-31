#include "nexthost/assistant/orders.h"
#include <format>

namespace next {
namespace {

constexpr size_t kMostOrders = 5;
constexpr const char* kOperation = "take_order";

} // namespace

std::string SpokenOrders::Add(SpokenOrder order) {
    if (m_waiting.size() >= kMostOrders) throw std::runtime_error("5 orders wait already. The person has to send or cancel one first");
    order.id = std::format("order-{}", ++m_last);
    m_waiting.push_back(std::move(order));
    return m_waiting.back().id;
}

SpokenOrder SpokenOrders::Take(const std::string& id) {
    if (m_waiting.empty() || m_waiting.front().id != id) throw std::runtime_error("That order is not on the bar any more");
    SpokenOrder order = std::move(m_waiting.front());
    m_waiting.pop_front();
    problem.clear();
    return order;
}

void SpokenOrders::Confirm(HostBase& host, const std::string& id) {
    const SpokenOrder order = Take(id);
    Json sentences = Json::array();
    for (const Sentence& each : order.sentences) sentences.push_back({{"number", each.number}, {"text", each.text}, {"by", each.by}, {"time", each.time}});
    host.AskWindow(order.process, kOperation, {{"session", order.session}, {"sentences", std::move(sentences)}, {"note", order.note}, {"isConfirmed", true}}, [this, project = order.project](const Json&, const std::string& wrong) {
        if (wrong.empty()) return void(m_results += std::format("- The person sent the order for {}, and its window took it\n", project));
        // A window without the operation names it in its answer.
        problem = wrong.contains(kOperation) ? std::format("The window of {} takes no order. Nothing was sent", project) : std::format("The order did not reach {}: {}", project, wrong);
        m_results += std::format("- The order for {} did not reach its window\n", project);
    });
}

void SpokenOrders::Cancel(const std::string& id) { m_results += std::format("- The person canceled the order for {}\n", Take(id).project); }

} // namespace next
