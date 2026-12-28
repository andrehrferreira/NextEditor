#include "ui/key_letter.h"
#include <imgui.h>
#include <imgui_internal.h>
#include <GLFW/glfw3.h>

#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>
#include <X11/XKBlib.h>
#include <X11/keysym.h>

namespace next {
namespace {

/// GLFW and X count the keys 8 above the keyboard.
constexpr unsigned int kFirstKeyOfX = 8;

/// A key that waits for the next letter has no text, but it has a sign on it.
unsigned int DeadSign(unsigned int keycode) {
    Display* const display = glfwGetX11Display();
    XkbStateRec state{};
    if (!display || XkbGetState(display, XkbUseCoreKbd, &state) != Success) return 0;
    switch (XkbKeycodeToKeysym(display, static_cast<KeyCode>(keycode), state.group, 0)) {
    case XK_dead_grave: return '`';
    case XK_dead_acute: return 0xB4;
    case XK_dead_circumflex: return '^';
    case XK_dead_tilde: return '~';
    case XK_dead_diaeresis: return 0xA8;
    default: return 0;
    }
}

} // namespace

unsigned int LetterAtPlace(unsigned int place) {
    const unsigned int keycode = place + kFirstKeyOfX;
    const char* const name = glfwGetKeyName(GLFW_KEY_UNKNOWN, static_cast<int>(keycode));
    if (!name || !*name) return DeadSign(keycode);
    unsigned int letter = 0;
    ImTextCharFromUtf8(&letter, name, nullptr);
    return letter;
}

} // namespace next
