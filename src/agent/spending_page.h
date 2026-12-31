#pragma once
#include "agent/spending.h"
#include "platform/later.h"
#include <string>

namespace next {

class App;
class Assistant;

/// Where the tokens went: the last 7 days beside the 7 days before them, for this project and for all.
class SpendingPage {
public:
    /// Begins to read, when it was not read a short time ago. Called when the page opens.
    void Open(Assistant& assistant);
    void Draw(App& app, Assistant& assistant);
    /// The numbers as a JSON object, for the checks.
    std::string State() const;

private:
    void Read(Assistant& assistant);
    void DrawModels(const SpendingDays& days);
    void DrawTable(const SpendingWeeks& weeks);
    void DrawChoices(const SpendingDays& days);
    void DrawOffer(const SpendingWeeks& weeks);

    Later<Spending> m_reading;
    std::shared_ptr<SpendingProgress> m_progress;
    std::optional<Spending> m_spending;
    int64_t m_time = 0;
    bool m_showsAll = false;
};

} // namespace next
