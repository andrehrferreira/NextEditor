#pragma once
#include <utility>

namespace next::voice {

/// Holds one object of Windows and lets it go.
template <typename Object>
class Com {
public:
    Com() = default;
    Com(Com&& other) noexcept : m_object(std::exchange(other.m_object, nullptr)) {}
    Com& operator=(Com&& other) noexcept {
        std::swap(m_object, other.m_object);
        return *this;
    }
    ~Com() { Drop(); }

    void Drop() {
        if (m_object) std::exchange(m_object, nullptr)->Release();
    }
    /// The place where a function of Windows writes the object.
    Object** Place() {
        Drop();
        return &m_object;
    }
    Object* Get() const { return m_object; }
    Object* operator->() const { return m_object; }
    explicit operator bool() const { return m_object != nullptr; }

private:
    Object* m_object = nullptr;
};

} // namespace next::voice
