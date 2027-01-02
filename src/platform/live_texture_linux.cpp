#if !defined(_WIN32)

#include "platform/live_texture.h"
#include "platform/host.h"
#include <GL/gl.h>
#include <cstdint>

namespace next {
namespace {

GLuint MakeTexture(const unsigned char* pixels, uint32_t width, uint32_t height) {
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    return id;
}

} // namespace

LiveTexture::Card LiveTexture::CardOf(const Host& host) {
    return {{host.Device(), [](void*) {}}, Host::Card()};
}

std::unique_ptr<LiveTexture> LiveTexture::Still(const Card& card, const unsigned char* pixels, uint32_t width, uint32_t height) {
    if (!card.device || !pixels || width == 0 || height == 0) return nullptr;
    const GLuint id = MakeTexture(pixels, width, height);
    if (!id) return nullptr;
    auto still = std::make_unique<LiveTexture>();
    still->m_view = reinterpret_cast<void*>(static_cast<uintptr_t>(id));
    still->m_texture = still->m_view;
    still->m_width = width;
    still->m_height = height;
    still->m_card = card.number;
    return still;
}

LiveTexture::~LiveTexture() { Clear(); }

bool LiveTexture::IsLost() const { return m_view && m_card != Host::Card(); }

void LiveTexture::Clear() {
    if (m_view) {
        const auto id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(m_view));
        glDeleteTextures(1, &id);
    }
    m_view = nullptr;
    m_texture = nullptr;
    m_width = 0;
    m_height = 0;
}

bool LiveTexture::Update(const Host& /*host*/, const unsigned char* pixels, uint32_t width, uint32_t height) {
    if (!pixels || width == 0 || height == 0) return false;
    if (width != m_width || height != m_height || IsLost() || !m_view) {
        Clear();
        const GLuint id = MakeTexture(pixels, width, height);
        if (!id) return false;
        m_view = reinterpret_cast<void*>(static_cast<uintptr_t>(id));
        m_texture = m_view;
        m_width = width;
        m_height = height;
        m_card = Host::Card();
        return true;
    }
    const auto id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(m_view));
    glBindTexture(GL_TEXTURE_2D, id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

} // namespace next

#endif
