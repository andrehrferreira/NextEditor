#pragma once
#include "platform/live_texture.h"
#include <memory>
#include <vector>

namespace next {

/// The pictures of a GIF or WebP that moves. A thread of its own makes each one a little before it is needed. When all of them
/// fit in the memory for this they stay, and the thread ends. Of a longer one only the next few are there, so its length does
/// not matter, and the thread waits while nobody takes one.
class MovingPicture {
public:
    struct Moment {
        std::unique_ptr<LiveTexture> texture;
        /// Which one it is, from 0.
        int index = 0;
        int milliseconds = 0;
        bool isTransparent = false;
    };

    /// False for one so large that not even a few of its pictures fit.
    static bool CanPlay(int width, int height);
    MovingPicture(std::vector<unsigned char> file, LiveTexture::Card card);
    /// Does not wait for the thread.
    ~MovingPicture();
    MovingPicture(const MovingPicture&) = delete;
    MovingPicture& operator=(const MovingPicture&) = delete;

    /// The picture of now, null while the first one is made.
    std::shared_ptr<const Moment> Now() const;
    /// Goes to the next one, and from the last one to the first. False while it is not made yet.
    bool Advance();
    /// How many go round, less than the file has when a part of it is damaged. 0 until that is known.
    int Round() const;
    /// The pictures in memory.
    int Held() const;
    /// No more can be made, because there is no room for them.
    bool HasStopped() const;

private:
    struct State;
    static void Work(const std::shared_ptr<State>& state, const std::vector<unsigned char>& file, const LiveTexture::Card& card);
    std::shared_ptr<State> m_state;
};

} // namespace next
