#define GL_GLEXT_PROTOTYPES
#define GLFW_INCLUDE_GLEXT
#include "platform/host.h"
#include "platform/clipboard.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/ico.h"
#include "platform/places.h"
#include "platform/process.h"
#include "ui/theme.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstring>
#include <imgui.h>
#include <imgui_impl_glfw.h>
#include <imgui_impl_opengl3.h>
#include <stb_image.h>
#include <stb_image_write.h>
#include <thread>
#include <utility>
#include <GLFW/glfw3.h>

#define GLFW_EXPOSE_NATIVE_X11
#include <GLFW/glfw3native.h>
#include <X11/cursorfont.h>
#undef Status // a macro of X, and a member of the textures of ImGui

/// Not in the header of the backend, which is why it is named here.
ImGuiKey ImGui_ImplGlfw_KeyToImGuiKey(int keycode, int scancode);

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr float kBackground[4] = {0.078f, 0.078f, 0.078f, 1.0f};
constexpr int kResizeBorder = 6;
constexpr int kMinimumWidth = 960;
constexpr int kMinimumHeight = 600;
constexpr auto kUnseenFrame = std::chrono::milliseconds(15); // a window that is not on the screen does not wait for the monitor
constexpr long long kAwake = 1000;                           // milliseconds
/// A driver that does not wait for the monitor must not draw as fast as the processor can.
constexpr double kShortestFrame = 0.004; // seconds
/// The same for a hidden window with steps, which count frames: the programs and threads that they wait for need time too.
constexpr double kHurriedFrame = 0.002; // seconds
/// How often a hidden window draws all the same: the driver keeps a picture that is gone until the next drawing.
constexpr long long kUnseenPicture = 250; // milliseconds
/// A signal does not end the wait of GLFW, so a minimized window looks for one this often.
constexpr double kSignalLook = 0.2; // seconds
constexpr double kDoubleClick = 0.4; // seconds
/// How far the mouse goes with its button down before the window goes with it, in pixels at 100 percent.
constexpr double kDragStart = 4;
/// How long a window stays at a size before that counts as the one to go back to from maximized.
constexpr double kSettled = 0.3; // seconds
/// GLFW counts the keys as X does, and X counts 8 more than the keyboard.
constexpr unsigned long kFirstKeyOfX = 8;

/// The directions of _NET_WM_MOVERESIZE.
/// @ref https://specifications.freedesktop.org/wm-spec/latest/
constexpr long kEdges[3][3] = {{0, 1, 2}, {7, -1, 3}, {6, 5, 4}};
constexpr long kMove = 8;
constexpr unsigned int kEdgeShapes[8] = {XC_top_left_corner, XC_top_side, XC_top_right_corner, XC_right_side, XC_bottom_right_corner, XC_bottom_side, XC_bottom_left_corner, XC_left_side};

uint32_t g_card = 1;
volatile std::sig_atomic_t g_isEnding = 0;

void NoteEnd(int) { g_isEnding = 1; }

/// The desktop asks a program to end with a signal. One that whoever started the editor ignores stays ignored, and the second of a
/// kind ends the editor at once, for one that hangs.
void WatchForTheEnd() {
    for (const int signal : {SIGTERM, SIGHUP, SIGINT}) {
        struct sigaction before{};
        if (sigaction(signal, nullptr, &before) != 0 || before.sa_handler == SIG_IGN) continue;
        struct sigaction after{};
        after.sa_handler = NoteEnd;
        after.sa_flags = SA_RESTART | static_cast<int>(SA_RESETHAND);
        sigaction(signal, &after, nullptr);
    }
}

long long Now() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string Utf8Of(const wchar_t* text) {
    const std::u8string letters = fs::path(text).u8string();
    return {letters.begin(), letters.end()};
}

/// If a window that ImGui made fits what is asked. Theirs come after the one of the editor.
template <typename Check> bool HasOtherWindow(Check fits) {
    const ImVector<ImGuiViewport*>& all = ImGui::GetPlatformIO().Viewports;
    return std::any_of(all.begin() + std::min(all.Size, 1), all.end(), [&](const ImGuiViewport* each) {
        auto* const window = static_cast<GLFWwindow*>(each->PlatformHandle);
        return window && fits(window);
    });
}

/// The window that has the keyboard in a check, where the desktop gives it to none.
ImGuiID g_checkedFocus = 0;

void* ViewOf(GLuint texture) { return reinterpret_cast<void*>(static_cast<uintptr_t>(texture)); }
void DeleteView(void* view) {
    const auto texture = static_cast<GLuint>(reinterpret_cast<uintptr_t>(view));
    if (texture) glDeleteTextures(1, &texture);
}

} // namespace

struct Host::State {
    Host* owner = nullptr;
    GLFWwindow* window = nullptr;
    /// Null on a desktop without X11: the window keeps the frame of the desktop then.
    Display* display = nullptr;
    std::map<fs::path, Picture> pictures;
    PictureTaker capture;
    Region region;
    std::function<void()> drawFrame;
    std::vector<CaptionSpan> captionControls;
    float captionHeight = 0;
    float fixedScale = 0;
    float scale = 1;
    bool hidden = false;
    bool isPaced = false;
    long long nextUnseen = 0;
    /// The one of the window.
    std::thread::id thread = std::this_thread::get_id();
    /// Until when a minimized window draws.
    std::atomic<long long> awakeUntil = 0;
    /// When it does that next by itself, 0 for never.
    long long wakesAt = 0;
    /// The window is on the screen, and what was asked for.
    bool isShown = false;
    bool shows = true;
    /// How it appears the first time.
    bool opensMaximized = false;
    /// Where it was asked to be before it was on the screen.
    std::optional<std::pair<int, int>> askedAt;
    bool isLossAsked = false;
    bool closing = false;
    /// Files that came from the file manager and nobody took yet.
    std::vector<fs::path> dropped;
    /// What a hidden window takes for the next place of a new file.
    std::optional<fs::path> place;
    /// Drawn in the place of the window while nobody sees it, because the pixels of such a window are not kept.
    GLuint offscreen = 0;
    GLuint offscreenColor = 0;
    int offscreenWidth = 0;
    int offscreenHeight = 0;
    /// The place to go back to from maximized, which X does not say, and the last one that was seen.
    WindowPlace normal;
    WindowPlace seen;
    double seenAt = 0;
    /// The left button is down on the title bar, at this point of the window.
    bool isTitlePressed = false;
    /// The last press belongs to the window, so ImGui does not get its release either.
    bool isPressOfWindow = false;
    double pressX = 0;
    double pressY = 0;
    double clickedAt = -1;
    Cursor edgeCursors[8] = {};

    bool CreateWindowFor(const Options& options, const fs::path& icon);
    void InitBackends();
    void FollowWindows();
    void ShutdownBackends();
    /// Makes everything on the card again after LoseCard.
    void HoldDevice();
    void ClearPictures();
    void ClearOffscreen();
    bool BindOffscreen(int width, int height);
    void Frame();
    void FollowShow();
    void FollowPlace();
    void FollowTextures();
    void SaveCapture(int width, int height);
    void LimitSize();
    /// The direction to resize for a point of the window, or -1 where it is not an edge.
    long EdgeAt(double x, double y) const;
    bool IsTitle(double x, double y) const;
    void ShowEdge();
    /// Hands the move or the resize to the window manager, so that its snapping goes on working.
    void StartMoveResize(long direction) const;

    static State& Of(GLFWwindow* window) { return *static_cast<State*>(glfwGetWindowUserPointer(window)); }
    static void OnMouseButton(GLFWwindow* window, int button, int action, int mods);
    static void OnCursor(GLFWwindow* window, double x, double y);
};

// ─── Window ─────────────────────────────────────────────────────────────────

long Host::State::EdgeAt(double x, double y) const {
    if (!display || glfwGetWindowAttrib(window, GLFW_MAXIMIZED)) return -1;
    int width = 0, height = 0;
    glfwGetWindowSize(window, &width, &height);
    const int border = static_cast<int>(kResizeBorder * scale);
    if (x < 0 || y < 0 || x >= width || y >= height) return -1;
    const int column = x < border ? 0 : x >= width - border ? 2 : 1;
    const int row = y < border ? 0 : y >= height - border ? 2 : 1;
    return kEdges[row][column];
}

bool Host::State::IsTitle(double x, double y) const {
    if (!display || y < 0 || y >= captionHeight) return false;
    return std::ranges::none_of(captionControls, [&](const CaptionSpan& span) { return x >= span.from && x < span.to; });
}

void Host::State::StartMoveResize(long direction) const {
    const ::Window own = glfwGetX11Window(window), root = DefaultRootWindow(display);
    ::Window under = 0, child = 0;
    int rootX = 0, rootY = 0, x = 0, y = 0;
    unsigned int buttons = 0;
    XQueryPointer(display, root, &under, &child, &rootX, &rootY, &x, &y, &buttons);
    XUngrabPointer(display, CurrentTime); // the press gave the pointer to this window, and the window manager needs it
    XEvent message{};
    message.xclient.type = ClientMessage;
    message.xclient.window = own;
    message.xclient.message_type = XInternAtom(display, "_NET_WM_MOVERESIZE", False);
    message.xclient.format = 32;
    message.xclient.data.l[0] = rootX;
    message.xclient.data.l[1] = rootY;
    message.xclient.data.l[2] = direction;
    message.xclient.data.l[3] = Button1;
    message.xclient.data.l[4] = 1; // from a program, not from a pager
    XSendEvent(display, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &message);
    XFlush(display);
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false); // no release comes after this
}

/// The title bar and the edges are of the window: ImGui does not get what is pressed there, as on Windows.
void Host::State::OnMouseButton(GLFWwindow* window, int button, int action, int mods) {
    State& state = Of(window);
    if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
        double x = 0, y = 0;
        glfwGetCursorPos(window, &x, &y);
        const long edge = state.EdgeAt(x, y);
        state.isPressOfWindow = edge >= 0 || state.IsTitle(x, y);
        state.isTitlePressed = false;
        if (edge >= 0) return state.StartMoveResize(edge);
        if (state.isPressOfWindow) {
            const double now = glfwGetTime();
            const bool isDouble = now - state.clickedAt < kDoubleClick && std::abs(x - state.pressX) <= kDragStart * state.scale && std::abs(y - state.pressY) <= kDragStart * state.scale;
            state.pressX = x, state.pressY = y;
            state.clickedAt = isDouble ? -1 : now;
            if (isDouble) return state.owner->ToggleMaximize();
            state.isTitlePressed = true; // it moves only when the mouse does, so that a double click stays one
            return;
        }
    } else if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_RELEASE) {
        state.isTitlePressed = false;
        if (std::exchange(state.isPressOfWindow, false)) return;
    }
    ImGui_ImplGlfw_MouseButtonCallback(window, button, action, mods);
}

void Host::State::OnCursor(GLFWwindow* window, double x, double y) {
    State& state = Of(window);
    const double far = kDragStart * state.scale;
    if (state.isTitlePressed && (std::abs(x - state.pressX) > far || std::abs(y - state.pressY) > far)) {
        state.isTitlePressed = false, state.clickedAt = -1;
        state.StartMoveResize(kMove);
        return;
    }
    // Nothing under an edge lights up, because a press there resizes.
    if (state.EdgeAt(x, y) >= 0 && !ImGui::IsAnyMouseDown()) return ImGui::GetIO().AddMousePosEvent(-FLT_MAX, -FLT_MAX);
    ImGui_ImplGlfw_CursorPosCallback(window, x, y);
}

/// Before the backend sets its cursor. GLFW 3.3 has no cursors for the corners, so these are the ones of X.
void Host::State::ShowEdge() {
    ImGuiIO& io = ImGui::GetIO();
    long edge = -1;
    if (display && !hidden && !ImGui::IsAnyMouseDown() && glfwGetWindowAttrib(window, GLFW_HOVERED)) {
        double x = 0, y = 0;
        glfwGetCursorPos(window, &x, &y);
        edge = EdgeAt(x, y);
    }
    if (edge < 0) {
        io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
        return;
    }
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    if (!edgeCursors[edge]) edgeCursors[edge] = XCreateFontCursor(display, kEdgeShapes[edge]);
    XDefineCursor(display, glfwGetX11Window(window), edgeCursors[edge]);
}

void Host::State::LimitSize() {
    glfwSetWindowSizeLimits(window, static_cast<int>(kMinimumWidth * scale), static_cast<int>(kMinimumHeight * scale), GLFW_DONT_CARE, GLFW_DONT_CARE);
}

bool Host::State::CreateWindowFor(const Options& options, const fs::path& icon) {
    hidden = options.hidden;
    isPaced = options.isPaced;
    fixedScale = options.scale;
    glfwSetErrorCallback([](int code, const char* text) { WriteLog("warning", "Window", std::to_string(code) + " " + text); });
    if (!glfwInit()) return false;
    display = glfwGetX11Display();
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
    glfwWindowHint(GLFW_DECORATED, display ? GLFW_FALSE : GLFW_TRUE);
    glfwWindowHintString(GLFW_X11_CLASS_NAME, "nexteditor");
    glfwWindowHintString(GLFW_X11_INSTANCE_NAME, "nexteditor");
    window = glfwCreateWindow(options.width, options.height, "NextEditor", nullptr, nullptr);
    if (!window) return false;
    glfwMakeContextCurrent(window);
    glfwSwapInterval(hidden ? 0 : 1);

    float across = 1, down = 1;
    glfwGetWindowContentScale(window, &across, &down);
    // Without X11 the backend draws with the scale of the screen already.
    scale = fixedScale > 0 ? fixedScale : display ? across : 1.0f;
    const float grow = hidden ? 1.0f : scale;
    const int leastWidth = static_cast<int>(kMinimumWidth * scale), leastHeight = static_cast<int>(kMinimumHeight * scale);
    int width = static_cast<int>(options.width * grow), height = static_cast<int>(options.height * grow);
    if (GLFWmonitor* const screen = hidden ? nullptr : glfwGetPrimaryMonitor()) {
        int left = 0, top = 0, wide = 0, high = 0;
        glfwGetMonitorWorkarea(screen, &left, &top, &wide, &high);
        if (wide > 0 && high > 0) width = std::min(width, wide), height = std::min(height, high);
    }
    LimitSize();
    glfwSetWindowSize(window, std::max(width, leastWidth), std::max(height, leastHeight));
    glfwGetWindowPos(window, &normal.left, &normal.top);
    normal.right = normal.left + std::max(width, leastWidth), normal.bottom = normal.top + std::max(height, leastHeight);

    Pixels picture = ReadIco(icon);
    if (!picture.rgba.empty()) {
        const GLFWimage image{picture.width, picture.height, picture.rgba.data()};
        glfwSetWindowIcon(window, 1, &image);
    }

    glfwSetWindowUserPointer(window, this);
    glfwSetWindowCloseCallback(window, [](GLFWwindow* closed) {
        glfwSetWindowShouldClose(closed, GLFW_FALSE);
        Of(closed).owner->RequestClose();
    });
    glfwSetDropCallback(window, [](GLFWwindow* target, int count, const char** paths) {
        State& state = Of(target);
        for (int i = 0; i < count; ++i) state.dropped.push_back(PathFrom(paths[i]));
        glfwFocusWindow(target); // the question about them comes next
    });
    glfwSetWindowContentScaleCallback(window, [](GLFWwindow* moved, float changed, float) {
        State& state = Of(moved);
        if (state.fixedScale > 0 || !state.display) return;
        ApplyTheme(state.scale = changed);
        state.LimitSize();
    });
    return true;
}

// ─── Device ─────────────────────────────────────────────────────────────────

void Host::State::InitBackends() {
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 330");
    glfwSetMouseButtonCallback(window, OnMouseButton);
    glfwSetCursorPosCallback(window, OnCursor);
    if (hidden) { // a check copies too, and what the person copied stays as it is
        static std::string copied;
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) { copied = text; };
        ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext*) { return copied.c_str(); };
        KeepClipboardApart();
    }
    // The one of ImGui takes a program of the current folder when PATH says so, and the window waits for it.
    ImGui::GetPlatformIO().Platform_OpenInShellFn = [](ImGuiContext*, const char* address) {
        const fs::path opener = FindInPath("xdg-open");
        return !opener.empty() && OpenProgram(opener, {address});
    };
    FollowWindows();
}

/// What the windows of ImGui need besides what its backend does.
void Host::State::FollowWindows() {
    ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
    static void (*create)(ImGuiViewport*) = nullptr;
    create = platform.Platform_CreateWindow;
    if (!create) return;
    ImGui::GetMainViewport()->PlatformHandleRaw = window;
    platform.Platform_CreateWindow = [](ImGuiViewport* viewport) {
        create(viewport);
        viewport->PlatformHandleRaw = viewport->PlatformHandle; // the backend gives none here, and the workbench asks for it
    };
    static void (*focus)(ImGuiViewport*) = nullptr;
    focus = platform.Platform_SetWindowFocus;
    platform.Platform_SetWindowFocus = [](ImGuiViewport* viewport) {
        if (auto* const window = static_cast<GLFWwindow*>(viewport->PlatformHandle); glfwGetWindowAttrib(window, GLFW_ICONIFIED)) glfwRestoreWindow(window);
        focus(viewport);
    };
    if (!hidden) return;
    // A check has the windows, and nobody sees them. They take no keyboard from the person, and do not ask where the mouse of the person is.
    if (!g_checkedFocus) g_checkedFocus = ImGui::GetMainViewport()->ID;
    platform.Platform_ShowWindow = [](ImGuiViewport*) {};
    platform.Platform_SetWindowFocus = [](ImGuiViewport* viewport) { g_checkedFocus = viewport->ID; };
    platform.Platform_GetWindowFocus = [](ImGuiViewport* viewport) { return viewport->ID == g_checkedFocus; };
    ImGui::GetIO().BackendFlags &= ~ImGuiBackendFlags_HasMouseHoveredViewport;
}

void Host::State::ShutdownBackends() {
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
}

void Host::State::ClearPictures() {
    for (auto& [file, picture] : pictures) DeleteView(picture.view);
    pictures.clear();
}

void Host::State::ClearOffscreen() {
    if (offscreen) glDeleteFramebuffers(1, &offscreen);
    if (offscreenColor) glDeleteRenderbuffers(1, &offscreenColor);
    offscreen = offscreenColor = 0, offscreenWidth = offscreenHeight = 0;
}

bool Host::State::BindOffscreen(int width, int height) {
    if (offscreen && width == offscreenWidth && height == offscreenHeight) return glBindFramebuffer(GL_FRAMEBUFFER, offscreen), true;
    ClearOffscreen();
    glGenFramebuffers(1, &offscreen);
    glGenRenderbuffers(1, &offscreenColor);
    glBindRenderbuffer(GL_RENDERBUFFER, offscreenColor);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
    glBindFramebuffer(GL_FRAMEBUFFER, offscreen);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, offscreenColor);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        ClearOffscreen();
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        return false;
    }
    offscreenWidth = width, offscreenHeight = height;
    return true;
}

void Host::State::HoldDevice() {
    if (!std::exchange(isLossAsked, false)) return;
    ShutdownBackends(); // closes the windows of ImGui too
    // The backend asks each window of this list about its keyboard before ImGui makes them again.
    ImVector<ImGuiViewport*>& all = ImGui::GetPlatformIO().Viewports;
    all.resize(std::min(all.Size, 1));
    ClearPictures();
    ClearOffscreen();
    ++g_card;
    InitBackends();
}

void Host::State::Frame() {
    if (!drawFrame) return;
    HoldDevice();
    ShowEdge();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    RefreshTheme();
    ImGui::NewFrame();
    // The sampler of the backend has no mipmaps, so each texture keeps its own settings.
    const ImGuiPlatformIO& platform = ImGui::GetPlatformIO();
    for (ImGuiViewport* viewport : platform.Viewports) ImGui::GetBackgroundDrawList(viewport)->AddCallback(platform.DrawCallback_SetSamplerFromTex, nullptr);
    drawFrame();
    ImGui::Render();
    if (hidden && !capture && Now() < nextUnseen) return FollowTextures();
    nextUnseen = Now() + kUnseenPicture;

    const bool isUnseen = hidden || !isShown || glfwGetWindowAttrib(window, GLFW_ICONIFIED);
    int width = 0, height = 0;
    glfwGetFramebufferSize(window, &width, &height);
    const bool isOffscreen = isUnseen && width > 0 && height > 0 && BindOffscreen(width, height);
    if (!isOffscreen) glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, width, height);
    glDisable(GL_SCISSOR_TEST);
    glClearColor(kBackground[0], kBackground[1], kBackground[2], kBackground[3]);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    if (capture) SaveCapture(width, height);
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        ImGui::UpdatePlatformWindows();
        if (!hidden) ImGui::RenderPlatformWindowsDefault();
        glfwMakeContextCurrent(window);
    }
    if (isUnseen) glFlush();
    else glfwSwapBuffers(window);
}

/// Of a frame that nobody sees, only what the next ones need goes to the card. Without a graphics card the processors draw, and
/// the first new letter waited for all the frames of before.
void Host::State::FollowTextures() {
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        ImGui::UpdatePlatformWindows();
        glfwMakeContextCurrent(window);
    }
    for (ImTextureData* texture : ImGui::GetPlatformIO().Textures)
        if (texture->Status != ImTextureStatus_OK) ImGui_ImplOpenGL3_UpdateTexture(texture);
    glFlush();
}

void Host::State::SaveCapture(int width, int height) {
    const PictureTaker taker = std::exchange(capture, nullptr);
    if (width <= 0 || height <= 0) return;
    const size_t row = static_cast<size_t>(width) * 4;
    std::vector<unsigned char> read(row * static_cast<size_t>(height)), pixels(read.size());
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, width, height, GL_RGBA, GL_UNSIGNED_BYTE, read.data());
    // OpenGL counts the rows from the bottom.
    for (int y = 0; y < height; ++y) std::memcpy(pixels.data() + static_cast<size_t>(y) * row, read.data() + static_cast<size_t>(height - 1 - y) * row, row);
    for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;
    const int x = std::clamp(region.x, 0, width - 1), y = std::clamp(region.y, 0, height - 1);
    taker(pixels.data() + static_cast<size_t>(y) * row + static_cast<size_t>(x) * 4, region.width > 0 ? std::min(region.width, width - x) : width,
          region.height > 0 ? std::min(region.height, height - y) : height, static_cast<int>(row));
}

// ─── Host ───────────────────────────────────────────────────────────────────

Host::Host() : m_state(std::make_unique<State>()) { m_state->owner = this; }

Host::~Host() {
    State& state = *m_state;
    if (ImGui::GetCurrentContext()) {
        if (ImGui::GetIO().BackendPlatformUserData) state.ShutdownBackends();
        ImGui::DestroyContext();
    }
    if (state.window) {
        state.ClearPictures();
        state.ClearOffscreen();
        for (const Cursor cursor : state.edgeCursors)
            if (cursor) XFreeCursor(state.display, cursor);
        glfwDestroyWindow(state.window);
    }
    glfwTerminate();
}

bool Host::Open(const Options& options, const fs::path& icon) {
    State& state = *m_state;
    if (!state.CreateWindowFor(options, icon)) return false;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (!options.hidden || options.hasWindows) io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    state.InitBackends();
    return true;
}

void Host::Show(bool on) { m_state->shows = on; }

/// Between two frames, because a window that appears can change its size.
void Host::State::FollowShow() {
    if (hidden || isShown == shows) return;
    isShown = shows;
    if (!isShown) return glfwHideWindow(window);
    glfwShowWindow(window);
    if (askedAt) glfwSetWindowPos(window, askedAt->first, askedAt->second), askedAt.reset(); // some window managers place a new window themselves
    if (std::exchange(opensMaximized, false)) glfwMaximizeWindow(window);
    glfwFocusWindow(window);
}

void Host::State::FollowPlace() {
    if (!isShown || glfwGetWindowAttrib(window, GLFW_MAXIMIZED) || glfwGetWindowAttrib(window, GLFW_ICONIFIED)) return;
    WindowPlace place;
    int width = 0, height = 0;
    glfwGetWindowPos(window, &place.left, &place.top);
    glfwGetWindowSize(window, &width, &height);
    place.right = place.left + width, place.bottom = place.top + height;
    if (place != seen) seen = place, seenAt = glfwGetTime();
    else if (glfwGetTime() - seenAt > kSettled) normal = place;
}

void Host::PutAt(WindowPlace place) {
    State& state = *m_state;
    const int width = place.right - place.left, height = place.bottom - place.top;
    if (width < kMinimumWidth / 2 || height < kMinimumHeight / 2) return;
    state.opensMaximized = place.isMaximized;
    int count = 0;
    GLFWmonitor** const screens = glfwGetMonitors(&count);
    const bool isSeen = std::any_of(screens, screens + count, [&](GLFWmonitor* screen) {
        int x = 0, y = 0;
        glfwGetMonitorPos(screen, &x, &y);
        const GLFWvidmode* const mode = glfwGetVideoMode(screen);
        return mode && place.left < x + mode->width && place.right > x && place.top < y + mode->height && place.bottom > y;
    });
    int left = place.left, top = place.top;
    if (!isSeen) glfwGetWindowPos(state.window, &left, &top);
    glfwSetWindowSize(state.window, width, height);
    glfwSetWindowPos(state.window, left, top);
    state.askedAt = {left, top};
    state.normal = {left, top, left + width, top + height, false};
}

std::optional<WindowPlace> Host::Place() const {
    const State& state = *m_state;
    if (glfwGetWindowAttrib(state.window, GLFW_ICONIFIED) || (!state.hidden && !state.isShown)) return std::nullopt;
    int left = 0, top = 0, width = 0, height = 0;
    glfwGetWindowPos(state.window, &left, &top);
    glfwGetWindowSize(state.window, &width, &height);
    const bool isZoomed = IsMaximized();
    WindowPlace place{left, top, left + width, top + height, isZoomed || state.opensMaximized};
    if (!isZoomed) return place;
    place = state.normal, place.isMaximized = true;
    // A maximized window can be taken to another screen, and its other place stays on the first one.
    const int middleX = (place.left + place.right) / 2, middleY = (place.top + place.bottom) / 2;
    if (middleX < left || middleX >= left + width || middleY < top || middleY >= top + height) {
        const int x = left + width / 2 - middleX, y = top + height / 2 - middleY;
        place.left += x, place.right += x, place.top += y, place.bottom += y;
    }
    return place;
}

void Host::Run(const std::function<void()>& drawFrame) {
    State& state = *m_state;
    state.drawFrame = drawFrame;
    state.awakeUntil = Now() + kAwake; // a window that starts minimized opens its folder too
    WatchForTheEnd();
    while (!state.closing) {
        glfwPollEvents();
        if (g_isEnding) {
            if (sessionEnds) sessionEnds();
            state.closing = true;
            break;
        }
        state.FollowShow();
        const bool isMinimized = !state.hidden && glfwGetWindowAttrib(state.window, GLFW_ICONIFIED);
        if (state.wakesAt && Now() >= state.wakesAt) state.wakesAt = 0, state.awakeUntil = Now() + kAwake;
        if (isMinimized && Now() > state.awakeUntil && !HasOtherWindow([](GLFWwindow* each) { return glfwGetWindowAttrib(each, GLFW_VISIBLE) && !glfwGetWindowAttrib(each, GLFW_ICONIFIED); })) {
            const double rest = state.wakesAt ? static_cast<double>(std::max(state.wakesAt - Now(), 1LL)) / 1000 : kSignalLook;
            glfwWaitEventsTimeout(std::min(rest, kSignalLook));
            continue;
        }
        const double began = glfwGetTime();
        state.Frame();
        state.FollowPlace();
        if (state.hidden && state.isPaced) glfwWaitEventsTimeout(std::chrono::duration<double>(kUnseenFrame).count()); // what Wake brings ends it
        else if (!state.hidden && (!state.isShown || isMinimized)) std::this_thread::sleep_for(kUnseenFrame);
        else if (const double left = (state.hidden ? kHurriedFrame : kShortestFrame) - (glfwGetTime() - began); left > 0) std::this_thread::sleep_for(std::chrono::duration<double>(left));
    }
    state.drawFrame = nullptr;
}

void Host::RequestClose(bool asks) {
    if (asks) reopens = false; // the person closes it, also after a restart that was given up
    const bool isAsked = asks && asksFirst && asksFirst();
    if (!isAsked && (!mayClose || mayClose())) return CloseNow();
    if (glfwGetWindowAttrib(m_state->window, GLFW_ICONIFIED)) glfwRestoreWindow(m_state->window); // the question is inside the window
    if (!m_state->hidden) glfwFocusWindow(m_state->window);
}

void Host::CloseNow() { m_state->closing = true; }
void Host::SetTitle(const std::string& title) const { glfwSetWindowTitle(m_state->window, title.c_str()); }

uint32_t Host::Card() { return g_card; }
void Host::LoseCard() { m_state->isLossAsked = true; }

/// The keyboards of this system are not named by a language, so a check cannot ask for one.
bool Host::UseKeyboard(unsigned long) const { return false; }

/// Straight to ImGui, because a program cannot send a key to its own window here.
void Host::PressWithCtrl(unsigned long place) const {
    const int scancode = static_cast<int>(place + kFirstKeyOfX);
    ImGuiKey key = ImGuiKey_None;
    for (int each = GLFW_KEY_SPACE; each <= GLFW_KEY_LAST && key == ImGuiKey_None; ++each)
        if (glfwGetKeyScancode(each) == scancode) key = ImGui_ImplGlfw_KeyToImGuiKey(each, scancode);
    ImGuiIO& io = ImGui::GetIO();
    for (const bool isDown : {true, false}) {
        io.AddKeyEvent(ImGuiMod_Ctrl, isDown);
        io.AddKeyEvent(ImGuiKey_LeftCtrl, isDown);
        if (key != ImGuiKey_None) io.AddKeyEvent(key, isDown);
    }
}

/// Direct3D only. A texture of OpenGL needs no device.
void* Host::Device() const { return nullptr; }
void* Host::Context() const { return nullptr; }
/// The clipboard has a window of its own here, and nobody else asks for this one.
void* Host::Window() const { return nullptr; }

const Picture* Host::Load(const fs::path& file) {
    State& state = *m_state;
    const auto known = state.pictures.find(file);
    if (known != state.pictures.end()) return known->second.view ? &known->second : nullptr;

    Picture picture;
    const Pixels icon = IsIco(file) ? ReadIco(file) : Pixels();
    unsigned char* loaded = icon.rgba.empty() ? stbi_load(reinterpret_cast<const char*>(file.u8string().c_str()), &picture.width, &picture.height, nullptr, 4) : nullptr;
    if (!loaded) picture.width = icon.width, picture.height = icon.height;
    if (const unsigned char* pixels = loaded ? loaded : icon.rgba.empty() ? nullptr : icon.rgba.data()) {
        GLint largest = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &largest);
        if (picture.width <= largest && picture.height <= largest) {
            GLuint texture = 0;
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, picture.width, picture.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
            glGenerateMipmap(GL_TEXTURE_2D);
            glBindTexture(GL_TEXTURE_2D, 0);
            picture.view = ViewOf(texture);
        }
        stbi_image_free(loaded);
    }
    const Picture& stored = state.pictures.emplace(file, picture).first->second;
    return stored.view ? &stored : nullptr;
}

void Host::Forget(const fs::path& file) {
    const auto found = m_state->pictures.find(file);
    if (found == m_state->pictures.end()) return;
    DeleteView(found->second.view);
    m_state->pictures.erase(found);
}

void Host::CaptureTo(const fs::path& file, Region region) {
    Capture([name = file.u8string()](const unsigned char* pixels, int width, int height, int rowBytes) { stbi_write_png(reinterpret_cast<const char*>(name.c_str()), width, height, 4, pixels, rowBytes); }, region);
}

void Host::Capture(PictureTaker taker, Region region) {
    m_state->capture = std::move(taker);
    m_state->region = region;
}

void Host::Wake() const {
    m_state->awakeUntil = Now() + kAwake;
    if (m_state->hidden && std::this_thread::get_id() == m_state->thread) return; // it draws anyway, and an event would take its rest
    glfwPostEmptyEvent();
}

void Host::WakeIn(double seconds) const {
    const long long at = Now() + static_cast<long long>(seconds * 1000);
    if (!m_state->wakesAt || at < m_state->wakesAt) m_state->wakesAt = at;
}

void Host::SetPaced(bool on) { m_state->isPaced = on; }

void Host::SetCaption(float height, std::vector<CaptionSpan> controls) {
    m_state->captionHeight = height;
    m_state->captionControls = std::move(controls);
}

void Host::Minimize() { glfwIconifyWindow(m_state->window); }
void Host::ToggleMaximize() {
    if (!m_state->hidden) return IsMaximized() ? glfwRestoreWindow(m_state->window) : glfwMaximizeWindow(m_state->window);
    int left = 0, top = 0, width = 0, height = 0; // to maximize a hidden window would show it
    if (GLFWmonitor* const screen = glfwGetPrimaryMonitor()) glfwGetMonitorWorkarea(screen, &left, &top, &width, &height);
    if (width > 0 && height > 0) glfwSetWindowSize(m_state->window, width, height);
}
void Host::Maximize(void* window) const {
    if (!m_state->hidden) glfwMaximizeWindow(static_cast<GLFWwindow*>(window));
}
bool Host::IsMaximized(void* window) const { return glfwGetWindowAttrib(static_cast<GLFWwindow*>(window), GLFW_MAXIMIZED); }
bool Host::IsMaximized() const { return glfwGetWindowAttrib(m_state->window, GLFW_MAXIMIZED); }

// ─── Dialogs ────────────────────────────────────────────────────────────────

namespace {

enum class Ask { File, Place, Files, Folder };

/// What the person chooses in a dialog of zenity, or of kdialog. Not on the thread of the window, which goes on drawing.
/// `patterns` are those of Windows, such as "*.png;*.jpg". `proposed` is only for a place.
std::vector<fs::path> AskForItems(Ask what, const std::string& name, std::string patterns, const fs::path& proposed = {}) {
    std::ranges::replace(patterns, ';', ' ');
    if (patterns == "*.*") patterns = "*"; // here it would leave out names without a point
    std::vector<std::string> arguments;
    std::string between = "//"; // no path has it, and a name can have a line break
    fs::path program = FindInPath("zenity");
    if (!program.empty()) {
        arguments = {"--file-selection"};
        if (!name.empty()) arguments.push_back("--title=" + name), arguments.push_back("--file-filter=" + name + " | " + patterns);
        if (what == Ask::Place) arguments.insert(arguments.end(), {"--save", "--confirm-overwrite", "--filename=" + PathText(proposed)});
        if (what == Ask::Files) arguments.insert(arguments.end(), {"--multiple", "--separator=//"});
        if (what == Ask::Folder) arguments.push_back("--directory");
    } else if (program = FindInPath("kdialog"); !program.empty()) {
        const char* const kind = what == Ask::Place ? "--getsavefilename" : what == Ask::Folder ? "--getexistingdirectory" : "--getopenfilename";
        arguments = {kind, PathText(what == Ask::Place ? proposed : HomeFolder())};
        if (what != Ask::Folder) arguments.push_back(name + " (" + patterns + ")");
        if (what == Ask::Files) arguments.insert(arguments.end(), {"--multiple", "--separate-output"}), between = "\n";
        if (!name.empty()) arguments.insert(arguments.end(), {"--title", name});
    } else {
        WriteLog("warning", "Dialog", "There is no zenity and no kdialog, so no file can be chosen in a dialog");
        return {};
    }
    ProgramResult result = RunProgram(program, arguments, {});
    std::vector<fs::path> chosen;
    if (!result.started || result.code != 0) return chosen;
    if (result.output.ends_with('\n')) result.output.pop_back();
    for (size_t from = 0; from < result.output.size();) {
        const size_t end = what == Ask::Files ? std::min(result.output.find(between, from), result.output.size()) : result.output.size();
        if (end > from) chosen.push_back(PathFrom(result.output.substr(from, end - from)));
        from = end + between.size();
    }
    return chosen;
}

fs::path AskForPath(Ask what, const std::string& name, const std::string& patterns) {
    const std::vector<fs::path> chosen = AskForItems(what, name, patterns);
    return chosen.empty() ? fs::path() : chosen.front();
}

} // namespace

void Host::PickFile(Later<fs::path>& result, const wchar_t* name, const wchar_t* pattern) const {
    result.Start([name = Utf8Of(name), pattern = Utf8Of(pattern)] { return AskForPath(Ask::File, name, pattern); });
}

void Host::PickPlace(Later<fs::path>& result, const fs::path& proposed, const wchar_t* name, const wchar_t* pattern) const {
    result.Start([isHidden = m_state->hidden, answer = std::exchange(m_state->place, {}), proposed, name = Utf8Of(name), pattern = Utf8Of(pattern)] {
        std::error_code problem;
        if (isHidden && answer) return *answer;
        if (isHidden) return fs::exists(proposed, problem) ? fs::path() : proposed;
        const std::vector<fs::path> chosen = AskForItems(Ask::Place, name, pattern, proposed);
        if (chosen.empty()) return fs::path();
        fs::path place = chosen.front();
        // The dialog asked about the name without an ending, so nothing may be at the one with it.
        if (pattern != "*.*" && !place.has_extension() && !fs::exists(fs::path(place) += proposed.extension(), problem)) place += proposed.extension();
        return place;
    });
}

void Host::AnswerPlace(fs::path place) { m_state->place = std::move(place); }

void Host::PickFolder(Later<fs::path>& result) const {
    result.Start([] { return AskForPath(Ask::Folder, "", ""); });
}

void Host::PickFiles(Later<std::vector<fs::path>>& result, const wchar_t* name, const wchar_t* patterns) const {
    result.Start([name = Utf8Of(name), patterns = Utf8Of(patterns)] { return AskForItems(Ask::Files, name, patterns); });
}

std::vector<fs::path> Host::TakeDropped() { return std::exchange(m_state->dropped, {}); }

void Host::OpenFolder(const fs::path& folder) const {
    if (m_state->hidden) return WriteLog("info", "Host", "Would show " + PathText(folder)); // for the tests
    const fs::path opener = FindInPath("xdg-open");
    if (opener.empty() || !OpenProgram(opener, {PathText(folder)})) WriteLog("warning", "Folder", "xdg-open did not open " + PathText(folder));
}

std::string Host::MoveToBin(const fs::path& path) const {
    std::error_code problem;
    if (!fs::exists(fs::symlink_status(path, problem))) return ""; // a link that leads nowhere is there too
    if (m_state->hidden) return fs::remove_all(path, problem), problem ? problem.message() : "";
    const fs::path gio = FindInPath("gio");
    if (gio.empty()) return "gio is not installed, so nothing can go to the bin";
    // It only renames, so the window can wait for it, as it waits for Windows.
    const ProgramResult result = RunProgram(gio, {"trash", PathText(fs::absolute(path))}, {});
    if (result.started && result.code == 0) return "";
    return result.errors.empty() ? "gio did not move it to the bin" : result.errors;
}

std::string Host::GraphicsCard() const {
    const auto* const name = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    return name ? name : "";
}

bool Host::IsMinimized() const { return !m_state->hidden && glfwGetWindowAttrib(m_state->window, GLFW_ICONIFIED); }
bool Host::IsHidden() const { return m_state->hidden; }
void Host::CallPerson() const {
    if (!IsFocused()) glfwRequestWindowAttention(m_state->window);
}

bool Host::IsFocused() const { return m_state->hidden || !m_state->isShown || glfwGetWindowAttrib(m_state->window, GLFW_FOCUSED) || HasOtherWindow([](GLFWwindow* each) { return glfwGetWindowAttrib(each, GLFW_FOCUSED) != 0; }); }

float Host::Scale() const { return m_state->scale; }

} // namespace next
