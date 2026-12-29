#define GL_GLEXT_PROTOTYPES
#include "platform/live_texture.h"
#include "platform/host.h"
#include <algorithm>
#include <mutex>
#include <utility>
#include <vector>
#include <GLFW/glfw3.h>
#include <GL/glext.h>

namespace next {
namespace {

/// OpenGL works only in the thread of the window. A picture that another thread made waits here until it is drawn for the first time.
struct Texture {
    GLuint name = 0;
    std::vector<unsigned char> waiting;
};

/// The header is of both systems, and here its pointer is to a Texture.
Texture* TextureIn(const void* held) { return static_cast<Texture*>(const_cast<void*>(held)); }

/// Those whose picture went away in another thread. The next one that is made or drawn deletes them.
struct Left {
    std::mutex mutex;
    std::vector<std::pair<GLuint, uint32_t>> names;
};
Left& GetLeft() {
    static Left left;
    return left;
}

void DeleteLeft() {
    const std::scoped_lock lock(GetLeft().mutex);
    for (const auto& [name, card] : GetLeft().names)
        if (card == Host::Card()) glDeleteTextures(1, &name);
    GetLeft().names.clear();
}

uint32_t Largest() {
    GLint largest = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &largest);
    return static_cast<uint32_t>(largest);
}

GLuint Make(const unsigned char* pixels, uint32_t width, uint32_t height, GLint smaller) {
    DeleteLeft();
    GLuint name = 0;
    glGenTextures(1, &name);
    glBindTexture(GL_TEXTURE_2D, name);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, smaller);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, static_cast<GLsizei>(width), static_cast<GLsizei>(height), 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    return name;
}

} // namespace

LiveTexture::Card LiveTexture::CardOf(const Host&) { return {std::make_shared<uint32_t>(Largest()), Host::Card()}; }

std::unique_ptr<LiveTexture> LiveTexture::Still(const Card& card, const unsigned char* pixels, uint32_t width, uint32_t height) {
    const uint32_t largest = card.device ? *static_cast<const uint32_t*>(card.device.get()) : 0;
    if (!width || !height || width > largest || height > largest) return nullptr;
    auto still = std::make_unique<LiveTexture>();
    auto texture = std::make_unique<Texture>();
    texture->waiting.assign(pixels, pixels + size_t{width} * height * 4);
    still->m_texture = reinterpret_cast<ID3D11Texture2D*>(texture.release());
    still->m_width = width, still->m_height = height, still->m_card = card.number;
    return still;
}

LiveTexture::~LiveTexture() { Clear(); }

bool LiveTexture::IsLost() const { return m_texture && m_card != Host::Card(); }

void* LiveTexture::View() const {
    if (!m_texture || IsLost()) return nullptr;
    Texture& texture = *TextureIn(m_texture);
    if (!texture.name) {
        texture.name = Make(texture.waiting.data(), m_width, m_height, GL_LINEAR_MIPMAP_LINEAR);
        glGenerateMipmap(GL_TEXTURE_2D);
        glBindTexture(GL_TEXTURE_2D, 0);
        texture.waiting = {};
    }
    return reinterpret_cast<void*>(static_cast<uintptr_t>(texture.name));
}

void LiveTexture::Clear() {
    const std::unique_ptr<Texture> texture(TextureIn(m_texture));
    if (texture && texture->name) {
        if (glfwGetCurrentContext()) {
            glDeleteTextures(1, &texture->name);
        } else { // another thread, or the window is gone and with it the texture
            const std::scoped_lock lock(GetLeft().mutex);
            GetLeft().names.emplace_back(texture->name, m_card);
        }
    }
    m_texture = nullptr, m_view = nullptr, m_width = m_height = 0;
}

bool LiveTexture::Update(const Host&, const unsigned char* pixels, uint32_t width, uint32_t height) {
    if (width != m_width || height != m_height || IsLost()) {
        Clear();
        const uint32_t largest = Largest();
        if (!width || !height || width > largest || height > largest) return false;
        auto texture = std::make_unique<Texture>();
        texture->name = Make(nullptr, width, height, GL_LINEAR);
        m_texture = reinterpret_cast<ID3D11Texture2D*>(texture.release());
        m_width = width, m_height = height, m_card = Host::Card();
    }
    glBindTexture(GL_TEXTURE_2D, TextureIn(m_texture)->name);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, static_cast<GLsizei>(width), static_cast<GLsizei>(height), GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    return true;
}

} // namespace next
