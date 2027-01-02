#pragma once
#include "nextvoice/sound.h"
#include <string>

struct ISpVoice;

namespace next::voice {

/// A voice that came with Windows. It makes the speech on this computer, into the memory. For the thread that made it only.
class WindowsVoice {
public:
    /// The voice with this name, such as "Microsoft Maria", or else one in the language of the person.
    explicit WindowsVoice(const std::string& name);
    ~WindowsVoice();
    WindowsVoice(const WindowsVoice&) = delete;
    WindowsVoice& operator=(const WindowsVoice&) = delete;

    /// Empty when there is no voice, and cut where `stop` became true.
    Sound Say(const std::string& text, const std::atomic<bool>& stop);

private:
#ifdef _WIN32
    ISpVoice* m_voice = nullptr;
#else
    std::string m_name;
#endif
};

} // namespace next::voice
