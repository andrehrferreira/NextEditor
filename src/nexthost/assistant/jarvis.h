#pragma once
#include "nexthost/assistant/ci_watch.h"
#include "nexthost/assistant/news.h"
#include "nexthost/assistant/open_questions.h"
#include "nexthost/assistant/phrase.h"
#include "nexthost/assistant/talk.h"
#include "nexthost/assistant/voice.h"
#include "nexthost/assistant/voice_files.h"
#include "nexthost/part.h"
#include <deque>

namespace next {

/// The part of the host that keeps the bar of the assistant alive and tells it what to show. See docs/specs/assistant.md.
class Jarvis : public HostPart {
public:
    ~Jarvis() override;
    std::vector<HostOperation> Operations() override;
    void Open(HostBase& host) override;
    void Update(HostBase& host) override;
    void TakeEvent(HostBase& host, const HostEvent& event) override;
    bool IsBusy() const override { return m_talk.IsAnswering(); }
    void Describe(Json& status) const override;
    void Close(HostBase&) override { m_files.Close(), m_voice.Close(), m_talk.Close(); }

private:
    std::optional<Json> GiveState(HostBase& host, HostCall& call);
    std::optional<Json> ShowBar(HostBase& host, HostCall& call);
    std::optional<Json> HideBar(HostBase& host, HostCall& call);
    std::optional<Json> OpenWindow(HostBase& host, HostCall& call);
    std::optional<Json> Say(HostBase& host, HostCall& call);
    std::optional<Json> Confirm(HostBase& host, HostCall& call);
    std::optional<Json> Cancel(HostBase& host, HostCall& call);
    std::optional<Json> OrderShown(HostBase& host, HostCall& call);
    std::optional<Json> Answer(HostBase& host, HostCall& call);
    std::optional<Json> Later(HostBase& host, HostCall& call);
    std::optional<Json> SetMuted(HostBase& host, HostCall& call);
    // The tools of the assistant
    std::optional<Json> GiveLastAnswer(HostBase& host, HostCall& call);
    std::optional<Json> ShowWindow(HostBase& host, HostCall& call);
    std::optional<Json> GiveNews(HostBase& host, HostCall& call);
    std::optional<Json> Tell(HostBase& host, HostCall& call);

    /// Does a sentence that needs no assistant. False for any other.
    bool DoWord(HostBase& host, const std::string& text, bool isHeard = false);
    /// What the voice heard becomes a sentence of the person, and never when the voice itself spoke then.
    void Hear(HostBase& host, const Voice::Heard& heard);
    /// What confirms, allows or chooses by voice, with what to answer. Nothing when the sentence is none of these.
    std::optional<Phrase> HearApproval(HostBase& host, const Voice::Heard& heard);
    std::optional<Phrase> HearConfirm(HostBase& host, const Voice::Heard& heard, const std::string& name);
    std::optional<Phrase> HearAllow(HostBase& host, const Voice::Heard& heard, const std::string& name);
    /// Why this question takes no answer from these words. Empty when it does.
    Phrase WhyNotByVoice(const HostBase& host, const Voice::Heard& heard, const OpenQuestion& question) const;
    /// It was on the screen since then, and long enough before the person began to speak.
    bool WasSeen(const HostBase& host, double since, const Voice::Heard& heard) const;
    bool IsProject(const HostBase& host, const std::string& name) const;
    /// The name sounds like this project, and like no other one that is open.
    bool IsOnlyAlike(const HostBase& host, const std::string& name, const std::string& project) const;
    /// Says it aloud in the language of the voice, when the voice may speak now.
    void Speak(HostBase& host, const Phrase& phrase);
    /// The same, and on the bar too.
    void Reply(HostBase& host, const Phrase& phrase);
    /// The bar comes to the screen by itself, without the keyboard, for something that the person has to see.
    void ShowNews(HostBase& host);

    /// Keeps what a window did last when it is gone.
    void LookAtClosed(HostBase& host);
    /// What each window does and what the closed ones did, for the assistant or for the bar.
    std::string WindowLines(HostBase& host, bool isForModel) const;

    void StartBar(HostBase& host);
    /// Looks at how the bar ended.
    void LookAtBar(HostBase& host);
    void Forget();
    /// Makes the state again. The bar that waits gets it only when it is another one.
    void Renew(HostBase& host);
    void Keep(HostBase& host) const;

    /// Of the bar, null while none runs.
    void* m_bar = nullptr;
    unsigned long m_process = 0;
    /// When it fell, in seconds.
    std::deque<double> m_falls;
    bool m_isStopped = false;
    /// The bar closed for an update. It comes back with the first window of the new build, or at this time.
    double m_waitsUntil = 0;
    int m_settings = -1;

    Talk m_talk;
    Voice m_voice;
    VoiceFiles m_files;
    /// Nothing listens, also after a restart.
    bool m_isMuted = false;
    SpokenOrders m_orders;
    OpenQuestions m_questions;
    /// The choice that the person said for a question. Only "confirm" with the project answers it, and another question forgets it.
    struct Marked {
        std::string question;
        int choice = 0;
    };
    Marked m_marked;
    /// The last ones, for `news`.
    std::deque<HostEvent> m_events;
    News m_news;
    CiWatch m_ci;
    /// News that came while the bar was hidden.
    int m_unread = 0;

    /// A window that is not open any more, so that "how is it going" still names its project.
    struct Closed {
        std::string folder;
        int64_t time = 0;
        /// What its conversations did, as in the lines of the windows.
        std::string lines;
    };
    std::vector<Closed> m_closed;
    std::vector<HostWindow> m_windows;

    long long m_opens = 1;
    bool m_isShown = true;
    /// Since when the bar is on the screen, by SteadySeconds.
    double m_shownSince = 0;
    bool m_isAsked = false;
    Json m_state;
    /// Of the state. It begins with the time, so a bar of the host of before never has the same one.
    long long m_version = 0;
};

} // namespace next
