#include "nextvoice/stand_in.h"
#include "nextvoice/wave_file.h"
#include <algorithm>
#include <string>
#include <thread>

namespace next::voice {

namespace {

constexpr auto kPiece = std::chrono::milliseconds(100);
constexpr size_t kEndsAfter = Samples(7); // longer than a sentence waits for its words

} // namespace

StandIn::StandIn(Sound said, float echo, bool isFast) : m_said(std::move(said)), m_echo(echo), m_isFast(isFast) {}

MicrophoneIs StandIn::Read(Sound& sound) {
    size_t until = m_given + Samples(0.1);
    if (m_isFast) {
        if (m_given > m_said.size() + kEndsAfter) return MicrophoneIs::Ended;
    } else {
        std::this_thread::sleep_for(kPiece);
        until = Samples(std::chrono::duration<double>(std::chrono::steady_clock::now() - m_start).count());
    }
    sound.assign(until - m_given, 0.0f);
    if (m_given < m_said.size()) std::copy_n(m_said.begin() + static_cast<ptrdiff_t>(m_given), std::min(sound.size(), m_said.size() - m_given), sound.begin());
    const std::scoped_lock lock(m_mutex);
    for (float& sample : sound) {
        if (m_played == m_plays.size()) break;
        sample = std::clamp(sample + m_echo * m_plays[m_played++], -1.0f, 1.0f);
    }
    m_given = until;
    return MicrophoneIs::There;
}

void StandIn::Play(const Sound& sound, const std::atomic<bool>& stop, std::atomic<size_t>& played) {
    {
        const std::scoped_lock lock(m_mutex);
        m_plays = sound;
        m_played = 0;
    }
    while (!stop && played < sound.size()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        const std::scoped_lock lock(m_mutex);
        played = m_played;
    }
    const std::scoped_lock lock(m_mutex);
    m_plays.clear();
    m_played = 0;
}

void FileLoudspeaker::Play(const Sound& sound, const std::atomic<bool>&, std::atomic<size_t>& played) {
    WriteWave(m_folder / (std::to_string(++m_count) + ".wav"), sound);
    played = sound.size();
}

} // namespace next::voice
