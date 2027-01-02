#if !defined(_WIN32)

#include "platform/watch.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace next {
namespace {

constexpr std::chrono::milliseconds kLook{500};
constexpr int kLooksOfHang = 20; // 10 seconds

} // namespace

struct Watch::State {
    std::atomic<unsigned long long> beats = 0;
    std::atomic<int> still = 0;
    std::mutex mutex;
    std::condition_variable wakes;
    bool ends = false;
    std::thread watcher;

    void Run() {
        unsigned long long last = 0;
        bool isHung = false;
        for (int looks = 0;;) {
            {
                std::unique_lock lock(mutex);
                if (wakes.wait_for(lock, kLook, [this] { return ends; })) return;
            }
            if (const unsigned long long now = beats; now != last || !now) {
                if (isHung) still = static_cast<int>(looks * kLook / std::chrono::seconds(1));
                last = now;
                looks = 0;
                isHung = false;
                continue;
            }
            if (++looks < kLooksOfHang || isHung) continue;
            isHung = true;
        }
    }
};

Watch::Watch() = default;
Watch::~Watch() { Close(); }

void Watch::Open(Recorder& /*recorder*/, void* /*window*/) {
    m_state = std::make_unique<State>();
    m_state->watcher = std::thread([state = m_state.get()] { state->Run(); });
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

#endif
