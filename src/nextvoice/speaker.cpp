#include "nextvoice/speaker.h"
#include "nextvoice/windows_voice.h"
#include "nextvoice/words.h"
#include <utility>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next::voice {

namespace {

constexpr auto kRoom = std::chrono::milliseconds(300); // how long it sounds after the end

} // namespace

Speaker::Speaker(Loudspeaker& loudspeaker, std::string name, std::string voice, std::function<void(int64_t)> spoke)
    : m_loudspeaker(loudspeaker), m_name(std::move(name)), m_spoke(std::move(spoke)), m_ended(std::chrono::steady_clock::now() - std::chrono::hours(1)),
      m_thread([this, voice = std::move(voice)] { Run(voice); }) {}

Speaker::~Speaker() {
    {
        const std::scoped_lock lock(m_mutex);
        m_isEnding = m_stop = true;
    }
    m_changed.notify_all();
    m_thread.join();
}

void Speaker::Say(int64_t id, std::string text) {
    {
        const std::scoped_lock lock(m_mutex);
        m_waits.push_back({id, std::move(text)});
    }
    m_changed.notify_all();
}

void Speaker::Hush() {
    std::deque<Sentence> dropped;
    {
        const std::scoped_lock lock(m_mutex);
        m_stop = true;
        dropped.swap(m_waits);
    }
    for (const Sentence& sentence : dropped) m_spoke(sentence.id);
}

void Speaker::Hold(bool isHeld) {
    {
        const std::scoped_lock lock(m_mutex);
        m_isHeld = isHeld;
    }
    m_changed.notify_all();
}

bool Speaker::IsSpeaking() {
    const std::scoped_lock lock(m_mutex);
    return m_isPlaying || std::chrono::steady_clock::now() - m_ended < kRoom;
}

bool Speaker::SaysName() {
    const std::scoped_lock lock(m_mutex);
    return m_saysName;
}

void Speaker::Run(const std::string& voice) {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); // the program itself is below the others
#endif
    WindowsVoice windows(voice);
    std::unique_lock lock(m_mutex);
    while (true) {
        m_changed.wait(lock, [this] { return m_isEnding || (!m_waits.empty() && !m_isHeld); });
        if (m_isEnding) return;
        const Sentence sentence = std::move(m_waits.front());
        m_waits.pop_front();
        m_stop = false;
        lock.unlock();

        const Sound sound = windows.Say(sentence.text, m_stop);
        lock.lock();
        m_saysName = AfterNameInside(sentence.text, m_name).has_value();
        m_played = 0;
        m_isPlaying = !m_stop;
        lock.unlock();
        if (!m_stop) m_loudspeaker.Play(sound, m_stop, m_played);
        lock.lock();
        if (std::exchange(m_isPlaying, false)) m_ended = std::chrono::steady_clock::now();
        lock.unlock();
        m_spoke(sentence.id);
        lock.lock();
    }
}

} // namespace next::voice
