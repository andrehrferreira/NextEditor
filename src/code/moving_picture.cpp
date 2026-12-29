#include "code/moving_picture.h"
#include "platform/read_picture.h"
#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <new>
#include <thread>

namespace next {
namespace {

/// Up to here all the pictures of a file stay on the card.
constexpr uint64_t kRoom = uint64_t{256} << 20;
/// What the next few of a longer one take, but there are always enough to go on while one is made.
constexpr uint64_t kRoomAhead = uint64_t{64} << 20;
constexpr uint64_t kFewest = 3, kMost = 8;
/// The longest side that Direct3D 11 takes.
constexpr int kLongestSide = 16384;

/// The memory of one on the card, with its smaller copies. The smallest one takes a piece of the memory too, so this also
/// limits how many there are.
uint64_t SizeOf(int width, int height) { return std::max(static_cast<uint64_t>(width) * static_cast<uint64_t>(height) * 4 * 4 / 3, uint64_t{64} << 10); }

} // namespace

struct MovingPicture::State {
    std::mutex mutex;
    std::condition_variable changed;
    /// The one of `now`, and those after it. The ones before it are there too when all of them stay.
    std::deque<std::shared_ptr<const Moment>> moments;
    size_t now = 0;
    bool staysWhole = false;
    bool isWhole = false;
    bool hasStopped = false;
    int round = 0;
    /// Nobody looks at it any more.
    bool isOver = false;
};

bool MovingPicture::CanPlay(int width, int height) { return width > 0 && height > 0 && std::max(width, height) <= kLongestSide && SizeOf(width, height) * kFewest <= kRoom; }

MovingPicture::MovingPicture(std::vector<unsigned char> file, LiveTexture::Card card) : m_state(std::make_shared<State>()) {
    std::thread([state = m_state, file = std::move(file), card = std::move(card)] {
        try {
            Work(state, file, card);
        } catch (const std::bad_alloc&) {
            const std::scoped_lock lock(state->mutex);
            state->hasStopped = true;
        }
    }).detach();
}

MovingPicture::~MovingPicture() {
    const std::scoped_lock lock(m_state->mutex);
    m_state->isOver = true;
    m_state->changed.notify_all();
}

void MovingPicture::Work(const std::shared_ptr<State>& state, const std::vector<unsigned char>& file, const LiveTexture::Card& card) {
    PictureReel reel(file);
    const uint64_t each = SizeOf(reel.Width(), reel.Height()), most = std::clamp(kRoomAhead / each, kFewest, kMost);
    const bool staysWhole = each * static_cast<uint64_t>(reel.Count()) <= kRoom;
    bool isFirst = true;
    while (CanPlay(reel.Width(), reel.Height()) && reel.Next()) {
        const bool isRound = reel.Moment() == 0 && !isFirst;
        isFirst = false;
        auto moment = std::make_shared<Moment>();
        if (!isRound || !staysWhole) {
            moment->texture = LiveTexture::Still(card, reel.Rgba().data(), static_cast<uint32_t>(reel.Width()), static_cast<uint32_t>(reel.Height()));
            moment->index = reel.Moment(), moment->milliseconds = reel.Milliseconds(), moment->isTransparent = IsTransparent(reel.Rgba());
            if (!moment->texture) break;
        }
        std::unique_lock lock(state->mutex);
        if (isRound) state->round = reel.Count();
        if (isRound && staysWhole) return void(state->isWhole = true);
        state->staysWhole = staysWhole;
        state->changed.wait(lock, [&] { return state->isOver || staysWhole || state->moments.size() < most; });
        if (state->isOver) return;
        state->moments.push_back(std::move(moment));
    }
    const std::scoped_lock lock(state->mutex);
    state->hasStopped = true;
}

std::shared_ptr<const MovingPicture::Moment> MovingPicture::Now() const {
    const std::scoped_lock lock(m_state->mutex);
    return m_state->now < m_state->moments.size() ? m_state->moments[m_state->now] : nullptr;
}

bool MovingPicture::Advance() {
    State& state = *m_state;
    std::shared_ptr<const Moment> done; // it leaves the card outside of the lock
    const std::scoped_lock lock(state.mutex);
    if (state.now + 1 >= state.moments.size()) return state.isWhole && !state.moments.empty() && (state.now = 0, true);
    if (state.staysWhole) return ++state.now, true;
    done = std::move(state.moments.front());
    state.moments.pop_front();
    state.changed.notify_all();
    return true;
}

int MovingPicture::Round() const {
    const std::scoped_lock lock(m_state->mutex);
    return m_state->round;
}

int MovingPicture::Held() const {
    const std::scoped_lock lock(m_state->mutex);
    return static_cast<int>(m_state->moments.size());
}

bool MovingPicture::HasStopped() const {
    const std::scoped_lock lock(m_state->mutex);
    return m_state->hasStopped;
}

} // namespace next
