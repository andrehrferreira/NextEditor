#include "platform/live_texture.h"
#include "platform/host.h"
#include <GLFW/glfw3.h>

namespace next {
namespace {

/// The header is of both systems, and here its pointers hold the name of a texture of OpenGL, which is its own view.
GLuint NameIn(const void* view) { return static_cast<GLuint>(reinterpret_cast<uintptr_t>(view)); }

} // namespace

LiveTexture::~LiveTexture() { Clear(); }

bool LiveTexture::IsLost() const { return m_view && m_card != Host::Card(); }

void LiveTexture::Clear() {
    const GLuint texture = NameIn(m_texture);
    if (texture && glfwGetCurrentContext()) glDeleteTextures(1, &texture); // after the window there is nothing to delete
    m_texture = nullptr, m_view = nullptr, m_width = m_height = 0;
}

bool LiveTexture::Update(const Host&, const unsigned char* pixels, uint32_t width, uint32_t height) {
    if (width != m_width || height != m_height || IsLost()) {
        Clear();
        GLint largest = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &largest);
        if (!width || !height || width > static_cast<uint32_t>(largest) || height > static_cast<uint32_t>(largest)) return false;
        GLuint texture = 0;
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        m_texture = reinterpret_cast<ID3D11Texture2D*>(static_cast<uintptr_t>(texture));
        m_view = reinterpret_cast<ID3D11ShaderResourceView*>(m_texture);
        m_width = width, m_height = height, m_card = Host::Card();
    }
    glBindTexture(GL_TEXTURE_2D, NameIn(m_texture));
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

} // namespace next
