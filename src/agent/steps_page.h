#pragma once
#include "agent/lessons.h"
#include "platform/later.h"
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace next {

class App;
class Steps;
struct Step;
struct StepRecord;

/// The steps of this project: what was learned and may be taken back, how far each piece of work is, and how each step goes with each
/// model: docs/specs/supervisor.md. It reads files of this computer only, so it costs no token.
class StepsPage {
public:
    void Draw(App& app);
    /// The numbers and what can be pressed as a JSON object, for the checks.
    std::string State() const;

private:
    struct Numbers {
        std::vector<StepCount> counts;
        int corrected = 0;
    };
    struct Press {
        std::string work, step;
        bool isYes = false;
    };

    /// Reads the numbers again when somebody wrote them, and looks which accepted files were written again.
    void Look(App& app);
    void DrawChecks(App& app);
    void DrawLessons(App& app);
    void DrawWorks(App& app);
    void DrawStep(App& app, const std::string& work, const Step& step, const StepRecord& record);
    void DrawNumbers(const App& app);
    bool DrawButton(const char* icon, const char* text, const std::string& name);

    const Steps* m_steps = nullptr;
    Later<Numbers> m_reading;
    Numbers m_numbers;
    std::filesystem::path m_file;
    std::filesystem::file_time_type m_time{};
    double m_next = 0;
    /// Piece of work and step.
    std::set<std::pair<std::string, std::string>> m_other;
    Press m_pressed;
    std::string m_problem;
    bool m_showsAll = false, m_isOnlyPerson = false, m_isWide = false;
};

} // namespace next
