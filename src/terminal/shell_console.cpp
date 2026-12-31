#include "terminal/shell_console.h"
#include <utility>

namespace next {

std::string ShellConsole::Start(const std::optional<KeeperPlace>& place, Program program, int columns, int rows) {
    m_problem.clear(), m_typed.clear();
    m_program = std::move(program), m_columns = columns, m_rows = rows;
    if (!place) return StartWithout();
    m_kept.emplace();
    m_problem = m_kept->Start(*place, m_program.file, m_program.arguments, m_program.folder, columns, rows);
    return "";
}

bool ShellConsole::Attach(const std::string& keeper) {
    m_kept.emplace(), m_problem.clear(), m_typed.clear();
    if (m_kept->Attach(keeper)) return true;
    m_kept.reset();
    return false;
}

std::string ShellConsole::Refusal() const {
    if (!m_kept || m_kept->Id() || m_kept->IsRunning()) return "";
    return m_problem.empty() ? m_kept->Problem() : m_problem;
}

std::string ShellConsole::StartWithout() {
    m_kept.reset();
    const std::string problem = m_own.Start(m_program.file, m_program.arguments, m_program.folder, m_columns, m_rows);
    if (problem.empty()) m_own.Write(std::exchange(m_typed, {}));
    return problem;
}

bool ShellConsole::Write(std::string_view text) {
    if (!m_kept) return m_own.Write(text);
    if (m_kept->Id()) m_typed.clear();
    else if (m_typed.size() + text.size() <= PseudoConsole::kMostTyped) m_typed += text;
    return m_kept->Write(text);
}

void ShellConsole::Resize(int columns, int rows) {
    m_columns = columns, m_rows = rows;
    m_kept ? m_kept->Resize(columns, rows) : m_own.Resize(columns, rows);
}

} // namespace next
