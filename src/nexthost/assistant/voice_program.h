#pragma once
#include "nexthost/part.h"
#include <filesystem>
#include <memory>

namespace next {

/// One run of nextvoice.exe, which has the microphone. The host holds its input and its output, so no other program can speak as the
/// voice. A line that it writes wakes the host. What goes between them is in docs/specs/assistant.md.
class VoiceProgram {
public:
    struct Start {
        /// Or a script in Python that stands for it in a check.
        std::filesystem::path program;
        /// The library and the models.
        std::filesystem::path files;
        std::string name;
        /// Of Windows. Empty is the one that Windows has chosen.
        std::string voice;
        /// In a check: what the microphone hears, a WAV file. What it says goes beside it, as 1.wav, 2.wav and so on.
        std::filesystem::path sound = {};
    };
    struct Line {
        Json told;
        /// When it arrived, by SteadySeconds. The host can look at it later.
        double at = 0;
    };

    ~VoiceProgram() { End(); }
    void Begin(HostBase& host, const Start& start);
    bool IsRunning() const { return m_run != nullptr; }
    /// What it told since the last time. `hasEnded` is true once, when it ended by itself or never came.
    std::vector<Line> Take(HostBase& host, bool& hasEnded);
    void Tell(const Json& line);
    /// Nothing listens after this.
    void End();

private:
    struct Run;
    std::shared_ptr<Run> m_run;
};

} // namespace next
