#pragma once
#include <cstdint>
#include <memory>

struct ID3D11Texture2D;
struct ID3D11ShaderResourceView;

namespace next {

class Host;

/// A picture on the GPU that changes in every frame, or one that stays as it is.
class LiveTexture {
public:
    /// The card, held for another thread, and its number.
    struct Card {
        std::shared_ptr<void> device;
        uint32_t number = 0;
    };
    static Card CardOf(const Host& host);
    /// One that stays as it is, with smaller copies of itself so that it is clean at every size. Any thread can make it, so the
    /// window does not wait. Null when the card has no room for it.
    static std::unique_ptr<LiveTexture> Still(const Card& card, const unsigned char* pixels, uint32_t width, uint32_t height);

    LiveTexture() = default;
    ~LiveTexture();
    LiveTexture(const LiveTexture&) = delete;
    LiveTexture& operator=(const LiveTexture&) = delete;
    /// Copies rows of RGBA that follow each other without gaps.
    bool Update(const Host& host, const unsigned char* pixels, uint32_t width, uint32_t height);
    /// For ImGui. Null before the first picture.
    void* View() const { return IsLost() ? nullptr : m_view; }
    /// The card was reset, and it needs its picture again.
    bool IsLost() const;
    uint32_t Width() const { return m_width; }
    uint32_t Height() const { return m_height; }

private:
    void Clear();
#ifdef _WIN32
    ID3D11Texture2D* m_texture = nullptr;
    ID3D11ShaderResourceView* m_view = nullptr;
#else
    void* m_texture = nullptr;
    void* m_view = nullptr;
#endif
    uint32_t m_width = 0;
    uint32_t m_height = 0;
    uint32_t m_card = 0;
};

} // namespace next
