#include "nextvoice/listener.h"
#include "nextvoice/words.h"
#include <algorithm>

namespace next::voice {

namespace {

constexpr size_t kMost = Samples(30), kPiece = Samples(0.1);
constexpr size_t kFirstWords = Samples(1.75); // of a run, in which the name must be: "Ok, Jarvis" takes 1.3
constexpr size_t kPause = Samples(0.2);      // ends the first words when they are shorter. A piece less than the pause that begins another run, which would take their place
constexpr size_t kLooksBack = Samples(2.5), kLooksEvery = Samples(1); // while it speaks itself: the name is whole in one of these pieces
constexpr size_t kRestarts = Samples(600);   // the model of the silence counts in 32 bits, which a day of sound would fill
constexpr size_t kSilence = Samples(0.8);    // ends a sentence
constexpr size_t kReadsAt = Samples(0.3);    // of that silence: the text is made while the rest of it passes, and again when the person goes on
constexpr size_t kWaitsForWords = Samples(5); // after the name alone
constexpr size_t kEdge = Samples(0.25);      // the first and the last letter are quiet

uint64_t Before(uint64_t sample, size_t samples) {
    return sample - std::min<uint64_t>(sample, samples);
}

} // namespace

Listener::Listener(const Library& library, const Files& files, std::string name, TextMaker& text, Speaker& speaker, Tells tells)
    : m_name(std::move(name)), m_text(text), m_speaker(speaker), m_tells(std::move(tells)), m_runs(library, files), m_kept(kMost) {}

void Listener::Take(std::span<const float> sound) {
    m_came = std::chrono::steady_clock::now();
    while (!sound.empty()) {
        const std::span<const float> piece = sound.first(std::min(sound.size(), kPiece));
        sound = sound.subspan(piece.size());
        for (const float sample : piece) m_kept[m_now++ % kMost] = sample;
        if (m_isHearing) Hear(piece, sound.size());
        else Wait(piece);
    }
    if (!m_isHearing) m_text.RestWhenIdle();
}

void Listener::Lose() {
    if (m_isHearing) Forget();
    m_runs.StartAt(m_restarted = m_now);
    m_from = m_now;
}

void Listener::Wait(std::span<const float> piece) {
    m_runs.Feed(piece);
    if (m_speaker.IsSpeaking()) {
        m_spoke = m_now;
        if (m_speaker.SaysName()) m_saidName = m_now + kEdge;
    }
    const Run run = m_runs.Last();
    if (m_now - m_restarted > kRestarts && m_now > run.end + kSilence) return m_runs.StartAt(m_restarted = m_now);
    if (!run.end) return;
    if (run.begin < m_spoke) return Overhear(run);
    if (run.begin == m_judged) return;
    m_text.Warm();
    if (m_now < run.begin + kFirstWords && m_now < run.end + kPause) return;
    m_judged = run.begin;
    const uint64_t until = std::min<uint64_t>({run.begin + kFirstWords, run.end + kEdge, m_now});
    std::optional<Text> text = m_text.Read(Kept(std::max(Before(run.begin, kEdge), m_from), until));
    if (!text || !AfterName(text->text, m_name)) return;
    Call(run.begin);
    if (until < run.end || m_now < run.end + kPause) return;
    m_read = run.end; // a short sentence: these words are all of it
    m_sentence = std::move(text);
}

void Listener::Overhear(const Run& run) {
    if (m_now < m_overheard + kLooksEvery || Before(m_overheard, kEdge) > run.end) return;
    const uint64_t from = std::max({Before(m_now, kLooksBack), m_from, m_saidName});
    if (from + kEdge > m_now) return;
    m_overheard = m_now;
    const std::optional<Text> text = m_text.Read(Kept(from, m_now));
    if (!text || !AfterNameInside(text->text, m_name)) return;
    m_speaker.Hush();
    m_isOver = true;
    Call(from);
}

void Listener::Call(uint64_t begin) {
    m_begin = begin;
    m_speaker.Hold(true);
    m_isHearing = true;
    m_read = 0;
    m_tells.state(true);
}

void Listener::Hear(std::span<const float> piece, size_t stillWaits) {
    m_runs.Feed(piece);
    const uint64_t end = std::max(m_runs.Last().end, m_begin);
    const uint64_t quiet = Before(m_now, end), length = m_now - m_begin;
    const bool isFull = length + kPiece + kEdge > kMost;
    if (end != m_read && (quiet >= kReadsAt || isFull)) {
        m_sentence = m_text.Read(Kept(std::max(Before(m_begin, kEdge), m_from), std::min(end + kEdge, m_now)));
        m_read = end;
    }
    if (quiet < kSilence && !isFull) return;
    std::optional<std::string> order = !m_sentence ? std::nullopt : m_isOver ? AfterNameInside(m_sentence->text, m_name) : AfterKnownName(m_sentence->text, m_name);
    while (order && !order->empty()) { // who got no answer to the name says it again
        std::optional<std::string> again = AfterName(*order, m_name);
        if (!again) break;
        order = std::move(again);
    }
    if (order && order->empty() && !isFull && quiet < kWaitsForWords) return; // only the name until now
    if (order && !order->empty()) {
        const auto work = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_came);
        m_tells.heard({.text = {.text = *order, .confidence = m_sentence->confidence}, .ms = static_cast<int>((quiet + stillWaits) * 1000 / kRate) + static_cast<int>(work.count())});
    }
    Forget();
}

Sound Listener::Kept(uint64_t from, uint64_t to) const {
    Sound sound;
    sound.reserve(to - from);
    for (uint64_t i = from; i < to; ++i) sound.push_back(m_kept[i % kMost]);
    return sound;
}

void Listener::Forget() {
    std::ranges::fill(m_kept, 0.0f);
    m_from = m_now;
    m_judged = m_runs.Last().begin;
    m_overheard = m_now;
    m_sentence.reset();
    m_isHearing = m_isOver = false;
    m_speaker.Hold(false);
    m_tells.state(false);
}

} // namespace next::voice
