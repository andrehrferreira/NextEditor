#pragma once
#include "nexthost/assistant/voice_program.h"
#include <set>

namespace next {

/// Below this the voice asks again or the order waits for the person. Not measured with a human voice yet.
inline constexpr double kSureHeard = 0.6;

/// Keeps the program of the voice alive, and knows what it heard, what it says and when. It decides nothing: see Jarvis::Hear.
class Voice {
public:
    struct Heard {
        std::string text;
        double confidence = 0;
        /// When the person began to say it, by SteadySeconds, and rather too early than too late.
        double beganAt = 0;
        /// The voice itself spoke then, so these can be its own words out of the loudspeaker.
        bool isOverSpeech = false;
    };

    /// Starts, ends and listens as the settings say. Without `isOn` nothing listens.
    void Update(HostBase& host, bool isOn, bool isMuted);
    /// Ends the program, so nothing can listen.
    void Close();
    /// Another try after it fell too often. The person pressed something.
    void Retry();
    std::vector<Heard> TakeHeard() { return std::exchange(m_heard, {}); }

    /// Says it aloud when the settings let it speak now, and drops it otherwise: the bar has the text anyway.
    void Say(HostBase& host, const std::string& text);
    /// Stops at once what it says.
    void Hush();

    /// For the bar: "none" without a voice, "muted", "missing" without its files, "stopped" after too many falls, "starting",
    /// "listening", "hearing" or "no-microphone".
    const std::string& Microphone() const { return m_microphone; }
    /// What its program said before it ended. Empty when it listens.
    std::string problem;

private:
    /// A time in which something was said aloud. Without an end it goes on.
    struct Speech {
        double from = 0, to = 0;
    };

    void Take(const VoiceProgram::Line& line);
    void TakeHeardLine(const Json& heard, double at);
    bool IsOverSpeech(double from, double to) const;
    void EndSpeech(double at);
    void Fall(double at);
    std::string LookAt(HostBase& host, bool isOn, bool isMuted);

    VoiceProgram m_program;
    std::string m_microphone = "none", m_state;
    /// The name and the voice that it started with.
    std::string m_startedWith;
    int m_settings = -1;
    std::vector<Heard> m_heard;
    /// When the last "hearing" came, 0 after its sentence.
    double m_hearingAt = 0;

    int m_falls = 0;
    double m_startsAt = 0, m_startedAt = 0;

    std::vector<Speech> m_speeches;
    /// Sentences that were given to the program and that it did not end yet.
    std::set<long long> m_saying;
    long long m_lastSaid = 0;
};

/// If it is now between the two hours, such as "22-7", which goes over midnight. An empty or a wrong text has no such hours.
bool IsQuietHour(std::string_view hours, int hour);
/// The beginning of a text that is not too long to listen to, up to the end of a sentence when there is one.
std::string ShortToSay(const std::string& text);

} // namespace next
