#include "platform/watch.h"
#include "platform/crash_report.h"
#include "platform/recorder.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <format>
#include <mutex>
#include <thread>
#include <utility>
#include <windows.h>

namespace next {
namespace {

constexpr std::chrono::milliseconds kLook{500};
constexpr int kLooksOfHang = 20; // 10 seconds
constexpr UINT kLongestAnswer = 2000; // milliseconds
constexpr int kMostReportsOfWindow = 3;

/// The dialogs of Windows and the moving of a window draw no frame, and still take messages. So does a minimized window.
bool TakesMessages(HWND window) {
    DWORD_PTR ignored = 0;
    return SendMessageTimeoutW(window, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, kLongestAnswer, &ignored) != 0;
}

} // namespace

struct Watch::State {
    Recorder& recorder;
    HWND window;
    DWORD thread = GetCurrentThreadId();
    std::atomic<unsigned long long> beats = 0;
    std::atomic<int> still = 0;
    std::mutex mutex;
    std::condition_variable wakes;
    bool ends = false;
    std::thread watcher;

    State(Recorder& given, HWND of) : recorder(given), window(of) {}

    bool Ends() {
        const std::scoped_lock lock(mutex);
        return ends;
    }
    void Run();
    void SayBack(int seconds);
};

void Watch::State::Run() {
    unsigned long long last = 0;
    int reports = 0;
    bool isHung = false;
    // Looks are counted and not the time, so a computer that slept or stood still as a whole does not look like a window that hangs.
    for (int looks = 0;;) {
        {
            std::unique_lock lock(mutex);
            if (wakes.wait_for(lock, kLook, [this] { return ends; })) return;
        }
        if (const unsigned long long now = beats; now != last || !now) {
            if (isHung) SayBack(static_cast<int>(looks * kLook / std::chrono::seconds(1)));
            last = now, looks = 0, isHung = false;
            continue;
        }
        if (++looks < kLooksOfHang || isHung) continue;
        if (IsDebuggerPresent() || TakesMessages(window)) {
            looks = 0;
            continue;
        }
        if (Ends()) return; // the window waits for this thread, and not for something that hangs
        isHung = true;
        // First of all, and without memory of the heap, which the thread that hangs may hold.
        const bool isWritten = reports < kMostReportsOfWindow && StartHangReport(thread, static_cast<int>(kLooksOfHang * kLook / std::chrono::seconds(1)));
        reports += isWritten;
        recorder.Write(kHangLine, isWritten ? "the window does not answer, and its report is being written" : "the window does not answer");
        WriteLog("error", "Watch", "The window does not answer");
    }
}

void Watch::State::SayBack(int seconds) {
    recorder.Write(kBackLine, std::format("the window answers again after {} s", seconds));
    WriteLog("warning", "Watch", std::format("The window answers again after {} s", seconds));
    still = seconds;
}

Watch::Watch() = default;
Watch::~Watch() { Close(); }

void Watch::Open(Recorder& recorder, void* window) {
    m_state = std::make_unique<State>(recorder, static_cast<HWND>(window));
    m_state->watcher = std::thread([state = m_state.get()] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        state->Run();
    });
}

void Watch::Beat() {
    if (m_state) ++m_state->beats;
}

std::optional<int> Watch::TakeStill() {
    const int seconds = m_state ? m_state->still.exchange(0) : 0;
    return seconds ? std::optional(seconds) : std::nullopt;
}

void Watch::Close() {
    if (!m_state) return;
    {
        const std::scoped_lock lock(m_state->mutex);
        m_state->ends = true;
    }
    m_state->wakes.notify_all();
    m_state->watcher.join();
    m_state.reset();
}

} // namespace next
