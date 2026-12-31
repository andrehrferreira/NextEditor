#include "platform/piped_program.h"
#include "platform/process.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <windows.h>

namespace next {
namespace {

constexpr std::size_t kErrorsKept = 2048;
constexpr DWORD kEndAfterOutput = 2000; // milliseconds that a program without output has to end by itself

/// The last line with something in it.
std::string LastLine(std::string_view text) {
    const std::size_t end = text.find_last_not_of(" \t\r\n");
    if (end == std::string_view::npos) return {};
    text = text.substr(0, end + 1);
    const std::size_t start = text.find_last_of("\r\n");
    return std::string(start == std::string_view::npos ? text : text.substr(start + 1));
}

} // namespace

/// Belongs to the object and to its threads. Who comes last closes nothing: Run closes the handles when the threads that use them are gone.
struct PipedProgram::State {
    struct Part {
        std::size_t size = 0;
        std::function<std::string()> make;
    };
    mutable std::mutex mutex;
    std::condition_variable hasWork;
    std::deque<Part> parts;
    std::size_t unsent = 0;
    bool closesInput = false;
    bool isEnded = false;
    /// Holds the program and what it starts, while they run.
    HANDLE family = nullptr;
    unsigned long id = 0;

    void End() {
        const std::scoped_lock lock(mutex);
        isEnded = true;
        parts.clear();
        unsent = 0;
        if (family) TerminateJobObject(family, 1);
        hasWork.notify_all();
    }

    /// The whole life of the thread that writes.
    void WriteParts(HANDLE input) {
        std::unique_lock lock(mutex);
        for (;;) {
            hasWork.wait(lock, [&] { return isEnded || closesInput || !parts.empty(); });
            if (isEnded || parts.empty()) break;
            const Part part = std::move(parts.front());
            parts.pop_front();
            lock.unlock();
            const std::string text = part.make();
            DWORD written = 0;
            bool isTaken = true;
            for (std::size_t at = 0; isTaken && at < text.size(); at += written)
                isTaken = WriteFile(input, text.data() + at, static_cast<DWORD>(std::min<std::size_t>(text.size() - at, 1 << 20)), &written, nullptr) != FALSE;
            lock.lock();
            unsent -= std::min(unsent, part.size);
            if (!isTaken) break;
        }
        CloseHandle(input);
    }
};

void PipedProgram::Start(Calls calls) {
    m_state = std::make_shared<State>(); // before the thread, whose calls can use this object
    std::thread([state = m_state, calls = std::move(calls)] { Run(state, calls); }).detach();
}

void PipedProgram::Run(const std::shared_ptr<State>& state, const Calls& calls) {
    const Launch launch = calls.find();
    if (!launch.problem.empty()) return calls.ended(launch.problem);
    // Not with the mutex held: Windows can take long to start a program, and the window asks for the mutex.
    const WaitingProgram started = CreateWaitingApart(launch.program, launch.arguments, launch.folder, OwnVariables());
    if (started.process) {
        const std::scoped_lock lock(state->mutex);
        state->family = CreateJobObjectW(nullptr, nullptr);
        AssignProcessToJobObject(state->family, started.process);
        SetPriorityClass(started.process, BELOW_NORMAL_PRIORITY_CLASS); // its children get the same
        state->id = started.id;
        if (state->isEnded) TerminateJobObject(state->family, 1);
        else ResumeThread(started.thread);
        CloseHandle(started.thread);
    }
    if (!started.process) {
        for (void* const each : {started.input, started.output, started.errors})
            if (each) CloseHandle(each);
        return calls.ended("it did not start, Windows says error " + std::to_string(started.problem));
    }
    std::string errors;
    std::thread writer([&] { state->WriteParts(started.input); });
    std::thread listener([&] {
        char block[4096];
        for (DWORD size = 0; ReadFile(started.errors, block, sizeof block, &size, nullptr);) {
            errors.append(block, size);
            if (errors.size() > kErrorsKept) errors.erase(0, errors.size() - kErrorsKept);
        }
    });
    std::thread reader([&] {
        std::string block(1 << 16, '\0');
        bool isWanted = true;
        for (DWORD size = 0; isWanted && ReadFile(started.output, block.data(), static_cast<DWORD>(block.size()), &size, nullptr);) isWanted = calls.read(std::string_view(block).substr(0, size));
        if (!isWanted || WaitForSingleObject(started.process, kEndAfterOutput) == WAIT_TIMEOUT) state->End();
    });
    WaitForSingleObject(started.process, INFINITE);
    state->End(); // a child that lives on would hold the pipes open. What the program wrote stays in them to be read
    writer.join();
    listener.join();
    reader.join();
    {
        const std::scoped_lock lock(state->mutex);
        CloseHandle(std::exchange(state->family, nullptr));
        state->id = 0;
    }
    CloseHandle(started.output);
    CloseHandle(started.errors);
    CloseHandle(started.process);
    calls.ended(LastLine(errors));
}

void PipedProgram::Write(std::size_t size, std::function<std::string()> make) {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    if (m_state->isEnded || m_state->closesInput) return;
    m_state->parts.push_back({size, std::move(make)});
    m_state->unsent += size;
    m_state->hasWork.notify_all();
}

std::size_t PipedProgram::Unsent() const {
    if (!m_state) return 0;
    const std::scoped_lock lock(m_state->mutex);
    return m_state->unsent;
}

void PipedProgram::CloseInput() {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    m_state->closesInput = true;
    m_state->hasWork.notify_all();
}

void PipedProgram::End() {
    if (m_state) m_state->End();
}

unsigned long PipedProgram::Id() const {
    if (!m_state) return 0;
    const std::scoped_lock lock(m_state->mutex);
    return m_state->id;
}

} // namespace next
