#include "nexthost/assistant/voice_program.h"
#include "nexthost/windows.h"
#include "platform/files.h"
#include "platform/piped_program.h"
#include "platform/process.h"
#include <format>
#include <mutex>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr size_t kLongestLine = 64 << 10;

} // namespace

struct VoiceProgram::Run {
    /// Its threads hold it a little longer than this object.
    struct Said {
        std::mutex mutex;
        std::string part;
        std::vector<std::pair<std::string, double>> lines;
        bool hasEnded = false;
        size_t lettersOfError = 0;
    };
    std::shared_ptr<Said> said = std::make_shared<Said>();
    PipedProgram program;
};

void VoiceProgram::Begin(HostBase& host, const Start& start) {
    End();
    m_run = std::make_shared<Run>();
    PipedProgram::Calls calls;
    calls.find = [start]() -> PipedProgram::Launch {
        const fs::path folder = start.program.parent_path();
        std::vector<std::string> arguments = {"--files", PathText(start.files), "--name", start.name};
        if (!start.voice.empty()) arguments.insert(arguments.end(), {"--voice", start.voice});
        if (!start.sound.empty()) arguments.insert(arguments.end(), {"--sound", PathText(start.sound), "--speech", PathText(start.sound.parent_path())});
        if (start.program.extension() != ".py") return {start.program, arguments, folder, {}};
        const fs::path python = FindPython();
        arguments.insert(arguments.begin(), {"-X", "utf8", "-B", PathText(start.program)});
        return {python, arguments, folder, python.empty() ? "There is no Python for the check" : ""};
    };
    calls.read = [said = m_run->said, &host](std::string_view text) { // the host is never destroyed
        {
            const std::scoped_lock lock(said->mutex);
            for (size_t end; (end = text.find('\n')) != std::string_view::npos; text.remove_prefix(end + 1)) {
                said->part.append(text.substr(0, end));
                said->lines.emplace_back(std::exchange(said->part, {}), SteadySeconds());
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
            said->hasEnded = true, said->lettersOfError = lastError.size();
        }
        host.Wake();
    };
    m_run->program.Start(std::move(calls));
}

std::vector<VoiceProgram::Line> VoiceProgram::Take(HostBase& host, bool& hasEnded) {
    hasEnded = false;
    if (!m_run) return {};
    std::vector<std::pair<std::string, double>> lines;
    size_t letters = 0;
    {
        const std::scoped_lock lock(m_run->said->mutex);
        lines = std::exchange(m_run->said->lines, {});
        hasEnded = m_run->said->hasEnded, letters = m_run->said->lettersOfError;
    }
    std::vector<Line> read;
    for (const auto& [line, at] : lines)
        if (Json each = Json::parse(line, nullptr, false); each.is_object()) read.push_back({std::move(each), at});
    if (hasEnded) {
        // Words of the person can be in its errors, so only their size is told.
        host.Log(LogLevel::Warning, "assistant", std::format("The program of the voice ended, with {} letters of errors", letters));
        m_run.reset();
    }
    return read;
}

void VoiceProgram::Tell(const Json& line) {
    if (!m_run) return;
    std::string text = line.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
    const size_t size = text.size();
    m_run->program.Write(size, [text = std::move(text)] { return text; });
}

void VoiceProgram::End() {
    if (m_run) m_run->program.End();
    m_run.reset();
}

} // namespace next
