#pragma once
#include "nextvoice/speaker.h"
#include "nextvoice/speech_runs.h"
#include "nextvoice/text_maker.h"
#include <chrono>
#include <functional>
#include <string>

namespace next::voice {

struct Sentence {
    Text text;  // without the name
    int ms = 0; // from the end of the speech until here
};

/// Waits until somebody speaks, looks for the name in the text of the first words, keeps what is said after it until a silence, and
/// gives its text. There is no small model for the name alone: the one that was tried missed most names with noise or from far. What does not begin with the name is
/// forgotten here and told to nobody. The sound is in one piece of memory of 30 seconds, which is written over.
class Listener {
public:
    struct Tells {
        std::function<void(bool isHearing)> state;
        std::function<void(const Sentence&)> heard;
    };
    Listener(const Library& library, const Files& files, std::string name, TextMaker& text, Speaker& speaker, Tells tells);
    bool Works() const { return m_runs.Works(); }
    bool IsHearing() const { return m_isHearing; }

    void Take(std::span<const float> sound);
    /// The microphone is gone: what was said until now has no end.
    void Lose();

private:
    void Wait(std::span<const float> piece);
    /// While the program speaks itself its words and those of the person are one run, so the name may be at any place.
    void Overhear(const Run& run);
    void Call(uint64_t begin);
    void Hear(std::span<const float> piece, size_t stillWaits);
    /// The sound of the last seconds between two samples.
    Sound Kept(uint64_t from, uint64_t to) const;
    void Forget();

    const std::string m_name;
    TextMaker& m_text;
    Speaker& m_speaker;
    Tells m_tells;
    SpeechRuns m_runs;
    Sound m_kept;
    uint64_t m_now = 0;  // all samples since the program began
    uint64_t m_from = 0; // what came before is forgotten
    std::chrono::steady_clock::time_point m_came;
    uint64_t m_judged = UINT64_MAX;            // the begin of the run that was looked at already
    uint64_t m_spoke = 0, m_overheard = 0;     // until where the program itself spoke, and until where it listened meanwhile
    uint64_t m_saidName = 0;                   // until where it said its own name, which is no call
    uint64_t m_restarted = 0;                  // the runs count from here
    bool m_isHearing = false, m_isOver = false; // `over` its own speech
    uint64_t m_begin = 0, m_read = 0;           // of the sentence: its begin, and until where its text is known
    std::optional<Text> m_sentence;             // that text
};

} // namespace next::voice
