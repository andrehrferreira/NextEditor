#include "nexthost/team/link.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include "platform/piped_program.h"
#include "platform/process.h"
#include <algorithm>
#include <format>
#include <iterator>
#include <mutex>

namespace next::team {
namespace {

namespace fs = std::filesystem;

/// The whole list of a network, which is at most ten thousand changes, comes in one line.
constexpr size_t kLongestLine = 1 << 24;
constexpr double kSoon[] = {1, 5, 15, 60}, kSoonInACheck[] = {1, 1.2, 1.4, 1.6};
constexpr double kFallsCountFor = 600, kTimeToEnd = 3;

/// A text of JSON between its quotes. What is a secret goes through no other text here.
void AddQuoted(std::string_view text, std::string& to) {
    to += '"';
    for (const char letter : text)
        if (letter == '"' || letter == '\\') to += '\\', to += letter;
        else if (static_cast<unsigned char>(letter) < 0x20) to += std::format("\\u{:04x}", static_cast<unsigned char>(letter));
        else to += letter;
    to += '"';
}

} // namespace

/// One life of the program. Its threads hold what they write to, also a little after the program is gone.
struct Link::Run {
    struct Said {
        std::mutex mutex;
        std::string part;
        std::vector<std::string> lines;
        bool hasEnded = false;
        std::string lastError;
    };
    std::shared_ptr<Said> said = std::make_shared<Said>();
    PipedProgram program;

    bool HasEnded() const {
        const std::scoped_lock lock(said->mutex);
        return said->hasEnded;
    }
};

Link::Link() = default;
Link::~Link() = default;

unsigned long Link::Process() const { return m_run ? m_run->program.Id() : 0; }

void Link::Start(HostBase& host, bool isAgain) {
    if (isAgain) m_falls.clear();
    if (m_run) return;
    m_problem.clear(), m_startsAt = SteadySeconds(), m_state = State::Starting;
    host.Wake();
}

void Link::Stop() {
    if (m_run) {
        m_run->program.CloseInput();
        m_ending.emplace_back(std::move(m_run), SteadySeconds() + kTimeToEnd);
        m_run.reset();
    }
    m_state = State::None, m_startsAt = 0, m_falls.clear(), m_problem.clear();
}

void Link::GiveUp(std::string problem) {
    Stop();
    m_state = State::Stopped, m_problem = std::move(problem);
}

bool Link::Update(HostBase& host) {
    std::erase_if(m_ending, [](const auto& each) { return each.first->HasEnded() || SteadySeconds() > each.second; });
    if (m_run || !m_startsAt || SteadySeconds() < m_startsAt) return false;
    m_startsAt = 0;
    Launch(host);
    return m_run != nullptr;
}

void Link::Launch(HostBase& host) {
    const fs::path program = host.Team().link;
    std::error_code problem;
    if (program.empty() || !fs::exists(program, problem)) {
        m_state = State::Stopped, m_problem = "This build has no program for the network";
        return;
    }
    m_state = State::Starting;
    m_run = std::make_shared<Run>();
    PipedProgram::Calls calls;
    calls.find = [program]() -> PipedProgram::Launch {
        const fs::path folder = program.parent_path();
        if (program.extension() != ".py") return {program, {}, folder, {}};
        const fs::path python = FindPython();
        return {python, {"-X", "utf8", "-B", PathText(program)}, folder, python.empty() ? "There is no Python for the check" : ""};
    };
    calls.read = [said = m_run->said, &host](std::string_view text) {
        {
            const std::scoped_lock lock(said->mutex);
            for (size_t end; (end = text.find('\n')) != std::string_view::npos; text.remove_prefix(end + 1)) {
                said->part.append(text.substr(0, end));
                said->lines.push_back(std::exchange(said->part, {}));
            }
            if (said->part.size() + text.size() > kLongestLine) return false;
            said->part.append(text);
        }
        host.Wake();
        return true;
    };
    calls.ended = [said = m_run->said, &host](const std::string& lastError) {
        {
            const std::scoped_lock lock(said->mutex);
            said->hasEnded = true, said->lastError = lastError;
        }
        host.Wake();
    };
    m_run->program.Start(std::move(calls));
}

std::vector<Json> Link::Take(HostBase& host, bool& hasFallen) {
    hasFallen = false;
    if (!m_run) return {};
    std::vector<std::string> lines;
    {
        const std::scoped_lock lock(m_run->said->mutex);
        lines = std::exchange(m_run->said->lines, {});
        hasFallen = m_run->said->hasEnded;
    }
    std::vector<Json> read;
    for (const std::string& line : lines)
        if (Json each = Json::parse(line, nullptr, false); each.is_object()) read.push_back(std::move(each));
    if (!hasFallen) return read;
    // Its errors can have a name or an address in them, so only their size is told.
    host.Log(LogLevel::Warning, "team", std::format("The connection program ended, with {} letters of errors", m_run->said->lastError.size()));
    m_run.reset();
    const double now = SteadySeconds();
    std::erase_if(m_falls, [&](double fall) { return now - fall > kFallsCountFor; });
    m_falls.push_back(now);
    if (m_falls.size() > std::size(kSoon)) m_state = State::Stopped, m_problem = "The connection program fell five times in ten minutes";
    else m_state = State::Starting, m_startsAt = now + (host.IsHidden() ? kSoonInACheck : kSoon)[m_falls.size() - 1];
    return read;
}

void Link::Say(const Json& order) { Give(order.dump() + "\n"); }

void Link::Give(std::string line) {
    const size_t size = line.size(); // before the line goes away
    if (m_run) m_run->program.Write(size, [line = std::move(line)] { return line; });
}

void Link::Say(const Json& order, std::string_view name, std::string_view secret) {
    if (!m_run) return;
    std::string before = order.dump();
    before.pop_back();
    before += std::format(",\"{}\":", name);
    const size_t size = before.size() + secret.size();
    m_run->program.Write(size, [before = std::move(before), secret = std::make_shared<const SecretText>(secret)] {
        Wiped plain;
        plain.text.reserve(secret->Size());
        secret->AppendTo(plain);
        std::string line;
        line.reserve(before.size() + plain.text.size() * 6 + 4); // no copy of it is left behind
        line += before;
        AddQuoted(plain.text, line);
        line += "}\n";
        return line;
    });
}

} // namespace next::team
