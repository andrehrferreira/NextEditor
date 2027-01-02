#if !defined(_WIN32)

#include "bar/bar_window.h"
#include "platform/files.h"
#include "settings/settings.h"
#include "ui/theme.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#include <stb_image_write.h>
#include <utility>
#include <vector>

namespace next {
namespace {

constexpr float kWidth = 460.0f;
constexpr float kFromTop = 16.0f;
constexpr float kMostHeight = 0.7f;
constexpr float kMostWidth = 0.9f;
constexpr int kFirstHeight = 200;

} // namespace

struct BarWindow::State {
    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    bool isHidden = false;
    bool isShown = false;
    bool hasMoved = false;
    bool closesToReopen = false;
    bool takesKeyboard = false;
    bool isAsked = false;
    float scale = 1.0f;
    float givenScale = 0.0f;
    int width = static_cast<int>(kWidth);
    int height = kFirstHeight;
    BarLook look{};
    std::vector<Json> acts;
    std::vector<unsigned char> lastPixels;
    int lastW = 0;
    int lastH = 0;

    SDL_Rect UsableArea() const {
        SDL_Rect rect{0, 0, 1920, 1080};
        const SDL_DisplayID display = window ? SDL_GetDisplayForWindow(window) : SDL_GetPrimaryDisplay();
        if (display) SDL_GetDisplayUsableBounds(display, &rect);
        return rect;
    }

    void Restyle() {
        SetBarSizes(scale);
    }

    void PumpEvents() {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            if (ImGui::GetCurrentContext()) ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) {
                acts.push_back({{"do", "hide"}});
            } else if (ev.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && ev.window.windowID == (window ? SDL_GetWindowID(window) : 0)) {
                acts.push_back({{"do", "hide"}});
            } else if (ev.type == SDL_EVENT_KEY_DOWN && ev.key.windowID == (window ? SDL_GetWindowID(window) : 0)) {
                if (ev.key.key == SDLK_ESCAPE) {
                    acts.push_back({{"do", "escape"}});
                } else if ((ev.key.mod & SDL_KMOD_CTRL) && (ev.key.key == SDLK_EQUALS || ev.key.key == SDLK_PLUS)) {
                    acts.push_back({{"do", "zoom"}, {"by", 1}});
                } else if ((ev.key.mod & SDL_KMOD_CTRL) && ev.key.key == SDLK_MINUS) {
                    acts.push_back({{"do", "zoom"}, {"by", -1}});
                }
            }
        }
    }
};

BarWindow::BarWindow() : m_state(std::make_unique<State>()) {}

BarWindow::~BarWindow() {
    State& state = *m_state;
    if (ImGui::GetCurrentContext()) {
        if (state.gl) {
            ImGui_ImplOpenGL3_Shutdown();
            ImGui_ImplSDL3_Shutdown();
        }
        ImGui::DestroyContext();
    }
    if (state.gl) SDL_GL_DestroyContext(state.gl), state.gl = nullptr;
    if (state.window) SDL_DestroyWindow(state.window), state.window = nullptr;
}

bool BarWindow::Open(const std::filesystem::path& root, bool isHidden, float scale) {
    State& state = *m_state;
    state.isHidden = isHidden;
    state.givenScale = scale;
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return false;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    const float initialScale = scale > 0.0f ? scale : std::max(1.0f, SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()));
    const float initialZoom = GetSettings().Find("assistant.zoom") ? std::clamp(GetSettings().Number("assistant.zoom"), 1.0f, 3.0f) : 1.0f;
    state.width = std::max(1, static_cast<int>(std::round(kWidth * initialScale * initialZoom)));
    const SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_BORDERLESS | SDL_WINDOW_ALWAYS_ON_TOP | SDL_WINDOW_HIDDEN | SDL_WINDOW_UTILITY;
    state.window = SDL_CreateWindow("NextEditor, assistant", state.width, state.height, flags);
    if (!state.window) return false;

    state.gl = SDL_GL_CreateContext(state.window);
    if (!state.gl) return false;
    SDL_GL_MakeCurrent(state.window, state.gl);
    SDL_GL_SetSwapInterval(0);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigInputTextCursorBlink = false;

    if (!ImGui_ImplSDL3_InitForOpenGL(state.window, state.gl)) return false;
    if (!ImGui_ImplOpenGL3_Init("#version 130")) return false;

    LoadFonts(PathText(root / "assets/icons/lucide.ttf").c_str(), PathText(root / "assets/icons/logos.ttf").c_str());
    SetBarColors();
    const float displayScale = SDL_GetWindowDisplayScale(state.window);
    state.scale = scale > 0.0f ? scale : (displayScale > 0.0f ? displayScale : 1.0f);
    state.Restyle();
    const int initialW = std::max(1, static_cast<int>(std::round(Px(kWidth))));
    state.width = initialW;
    SDL_SetWindowSize(state.window, state.width, state.height);
    return true;
}

void BarWindow::Show(bool isAsked) {
    State& state = *m_state;
    state.isShown = true;
    state.takesKeyboard = state.isAsked = isAsked;
    if (!state.hasMoved) {
        const SDL_Rect area = state.UsableArea();
        SDL_SetWindowPosition(state.window, area.x + (area.w - state.width) / 2, area.y + static_cast<int>(kFromTop * state.scale));
        state.hasMoved = true;
    }
    if (state.isHidden) return;
    SDL_ShowWindow(state.window);
    if (isAsked) SDL_RaiseWindow(state.window);
}

void BarWindow::Hide() {
    m_state->isShown = false;
    if (m_state->window) SDL_HideWindow(m_state->window);
}

bool BarWindow::IsShown() const { return m_state->isShown; }
bool BarWindow::HasKeyboard() const {
    if (!m_state->isShown) return false;
    if (m_state->isHidden) return m_state->isAsked;
    return m_state->window && (SDL_GetWindowFlags(m_state->window) & SDL_WINDOW_INPUT_FOCUS) != 0;
}
void* BarWindow::Handle() const { return m_state->window; }
void BarWindow::Restyle() { m_state->Restyle(); }
const BarLook& BarWindow::Look() const { return m_state->look; }
int BarWindow::Width() const { return m_state->width; }
std::vector<Json> BarWindow::TakeActs() {
    m_state->PumpEvents();
    return std::exchange(m_state->acts, {});
}
bool BarWindow::ClosesToReopen() const { return m_state->closesToReopen; }

bool BarWindow::Frame(const BarState& bar, const BarAct& act) {
    State& state = *m_state;
    if (!state.window || !state.gl) return false;
    state.PumpEvents();

    const SDL_Rect area = state.UsableArea();
    const float width = std::min(std::round(Px(kWidth)), kMostWidth * static_cast<float>(area.w));
    const int wantW = std::max(1, static_cast<int>(width));
    if (state.width != wantW) {
        state.width = wantW;
        SDL_SetWindowSize(state.window, state.width, state.height);
    }

    SDL_GL_MakeCurrent(state.window, state.gl);
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
    state.look = DrawBar(bar, width, kMostHeight * static_cast<float>(area.h), std::exchange(state.takesKeyboard, false), act);
    ImGui::Render();

    const int wantH = std::max(1, static_cast<int>(std::ceil(state.look.height)));
    if (state.height != wantH) {
        state.height = wantH;
        SDL_SetWindowSize(state.window, state.width, state.height);
    }

    int fbW = state.width, fbH = state.height;
    SDL_GetWindowSizeInPixels(state.window, &fbW, &fbH);
    if (fbW <= 0) fbW = state.width;
    if (fbH <= 0) fbH = state.height;

    glViewport(0, 0, fbW, fbH);
    glDisable(GL_SCISSOR_TEST);
    const ImVec4 behind = ImGui::ColorConvertU32ToFloat4(color::kPanel);
    glClearColor(behind.x, behind.y, behind.z, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    glFinish();

    state.lastW = fbW;
    state.lastH = fbH;
    state.lastPixels.resize(static_cast<size_t>(fbW) * static_cast<size_t>(fbH) * 4u);
    glReadPixels(0, 0, fbW, fbH, GL_RGBA, GL_UNSIGNED_BYTE, state.lastPixels.data());
    SDL_GL_SwapWindow(state.window);
    return true;
}

bool BarWindow::Picture(const std::filesystem::path& file) {
    State& state = *m_state;
    if (state.lastPixels.empty() || state.lastW <= 0 || state.lastH <= 0) return false;
    const size_t stride = static_cast<size_t>(state.lastW) * 4u;
    std::vector<unsigned char> flipped(state.lastPixels.size());
    for (int y = 0; y < state.lastH; ++y) {
        const size_t src = static_cast<size_t>(state.lastH - 1 - y) * stride;
        const size_t dst = static_cast<size_t>(y) * stride;
        std::copy_n(state.lastPixels.data() + src, stride, flipped.data() + dst);
    }
    std::error_code ec;
    if (file.has_parent_path()) std::filesystem::create_directories(file.parent_path(), ec);
    return stbi_write_png(file.c_str(), state.lastW, state.lastH, 4, flipped.data(), static_cast<int>(stride)) != 0;
}

} // namespace next

#endif
