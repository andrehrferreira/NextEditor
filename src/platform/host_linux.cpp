#if !defined(_WIN32)

#include "platform/host.h"
#include <GL/gl.h>
#include <SDL3/SDL.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <future>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#include <mutex>
#include <stb_image.h>
#include <stb_image_write.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>
#include <vector>

namespace next {

namespace fs = std::filesystem;

namespace {

std::atomic<uint32_t> g_card = 1;
constexpr Uint32 kWakeEventType = SDL_EVENT_USER;

std::string WideToUtf8(const wchar_t* text) {
    if (!text || !*text) return {};
    std::string out;
    for (const wchar_t* p = text; *p; ++p) {
        const auto ch = static_cast<uint32_t>(*p);
        if (ch < 0x80) {
            out.push_back(static_cast<char>(ch));
        } else if (ch < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (ch >> 6)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else if (ch < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (ch >> 12)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (ch >> 18)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((ch >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (ch & 0x3F)));
        }
    }
    return out;
}

std::string NormalizeFilterPattern(const std::string& raw) {
    std::string out;
    size_t start = 0;
    while (start <= raw.size()) {
        const size_t sep = raw.find(';', start);
        std::string part = raw.substr(start, sep == std::string::npos ? std::string::npos : sep - start);
        if (part.starts_with("*.")) part.erase(0, 2);
        else if (part.starts_with('.')) part.erase(0, 1);
        if (!part.empty()) {
            if (!out.empty()) out.push_back(';');
            out += part;
        }
        if (sep == std::string::npos) break;
        start = sep + 1;
    }
    return out;
}

GLuint UploadRgbaTexture(const unsigned char* pixels, int width, int height) {
    GLuint id = 0;
    glGenTextures(1, &id);
    glBindTexture(GL_TEXTURE_2D, id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    return id;
}

void FlipRowsInPlace(std::vector<unsigned char>& pixels, int height, size_t rowBytes) {
    std::vector<unsigned char> row(rowBytes);
    for (int y = 0; y < height / 2; ++y) {
        unsigned char* top = pixels.data() + static_cast<size_t>(y) * rowBytes;
        unsigned char* bot = pixels.data() + static_cast<size_t>(height - 1 - y) * rowBytes;
        std::memcpy(row.data(), top, rowBytes);
        std::memcpy(top, bot, rowBytes);
        std::memcpy(bot, row.data(), rowBytes);
    }
}

void OpenWithXdg(const fs::path& target) {
    const std::string arg = target.string();
    const pid_t pid = fork();
    if (pid == 0) {
        execlp("xdg-open", "xdg-open", arg.c_str(), static_cast<char*>(nullptr));
        _exit(127);
    }
    if (pid > 0) {
        int status = 0;
        waitpid(pid, &status, WNOHANG);
    }
}

struct CaptureRequest {
    Host::Region region;
    Host::PictureTaker taker;
    fs::path file;
};

struct SingleFileDialogContext {
    std::shared_ptr<std::promise<fs::path>> promise;
};

struct ManyFilesDialogContext {
    std::shared_ptr<std::promise<std::vector<fs::path>>> promise;
};

void SDLCALL OnSingleFileChosen(void* userdata, const char* const* filelist, int /*filter*/) {
    std::unique_ptr<SingleFileDialogContext> ctx(static_cast<SingleFileDialogContext*>(userdata));
    if (!ctx || !ctx->promise) return;
    if (!filelist || !filelist[0]) {
        ctx->promise->set_value({});
        return;
    }
    ctx->promise->set_value(fs::path(filelist[0]));
}

void SDLCALL OnManyFilesChosen(void* userdata, const char* const* filelist, int /*filter*/) {
    std::unique_ptr<ManyFilesDialogContext> ctx(static_cast<ManyFilesDialogContext*>(userdata));
    if (!ctx || !ctx->promise) return;
    std::vector<fs::path> chosen;
    if (filelist) {
        for (int i = 0; filelist[i]; ++i) chosen.emplace_back(filelist[i]);
    }
    ctx->promise->set_value(std::move(chosen));
}

} // namespace

struct Host::State {
    SDL_Window* window = nullptr;
    SDL_GLContext gl = nullptr;
    bool imguiReady = false;
    bool sdlReady = false;
    bool hidden = false;
    bool hasWindows = false;
    bool isPaced = false;
    bool running = false;
    bool shouldClose = false;
    float forcedScale = 0;
    float scale = 1.0f;
    float captionHeight = 0;
    std::vector<CaptionSpan> captionControls;
    std::optional<fs::path> answerPlace;
    std::string graphicsCard;
    std::vector<fs::path> dropped;
    std::mutex droppedMutex;
    std::vector<CaptureRequest> captures;
    std::map<fs::path, Picture> pictures;
    std::chrono::steady_clock::time_point wakeAt{};
    bool hasWakeAt = false;
    uint32_t wakeEvent = kWakeEventType;
    Uint32 windowId = 0;

    static SDL_HitTestResult SDLCALL OnWindowHitTest(SDL_Window* win, const SDL_Point* point, void* data) {
        auto* state = static_cast<Host::State*>(data);
        if (!state || !win || !point) return SDL_HITTEST_NORMAL;

        int w = 0, h = 0;
        SDL_GetWindowSize(win, &w, &h);
        const int border = static_cast<int>(6.0f * state->scale);
        if ((SDL_GetWindowFlags(win) & SDL_WINDOW_MAXIMIZED) == 0 && w > 0 && h > 0) {
            const int col = point->x < border ? 0 : point->x >= w - border ? 2 : 1;
            const int row = point->y < border ? 0 : point->y >= h - border ? 2 : 1;
            static constexpr SDL_HitTestResult kEdges[3][3] = {
                {SDL_HITTEST_RESIZE_TOPLEFT, SDL_HITTEST_RESIZE_TOP, SDL_HITTEST_RESIZE_TOPRIGHT},
                {SDL_HITTEST_RESIZE_LEFT, SDL_HITTEST_NORMAL, SDL_HITTEST_RESIZE_RIGHT},
                {SDL_HITTEST_RESIZE_BOTTOMLEFT, SDL_HITTEST_RESIZE_BOTTOM, SDL_HITTEST_RESIZE_BOTTOMRIGHT},
            };
            if (kEdges[row][col] != SDL_HITTEST_NORMAL) return kEdges[row][col];
        }

        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(win, &pw, &ph);
        const float sx = w > 0 && pw > 0 ? static_cast<float>(pw) / static_cast<float>(w) : 1.0f;
        const float sy = h > 0 && ph > 0 ? static_cast<float>(ph) / static_cast<float>(h) : 1.0f;
        const float px = static_cast<float>(point->x) * sx;
        const float py = static_cast<float>(point->y) * sy;

        if (py >= state->captionHeight) return SDL_HITTEST_NORMAL;
        for (const CaptionSpan& span : state->captionControls) {
            if (px >= span.from && px < span.to) return SDL_HITTEST_NORMAL;
        }
        return SDL_HITTEST_DRAGGABLE;
    }

    void RefreshScale() {
        if (forcedScale > 0) {
            scale = forcedScale;
            return;
        }
        if (window) {
            const float detected = SDL_GetWindowDisplayScale(window);
            scale = detected > 0.1f ? detected : 1.0f;
        }
    }

    void ApplyIcon(const fs::path& icon) {
        if (icon.empty() || !fs::exists(icon)) return;
        int w = 0, h = 0, ch = 0;
        unsigned char* data = stbi_load(icon.c_str(), &w, &h, &ch, 4);
        if (!data) return;
        SDL_Surface* surface = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGBA32, data, w * 4);
        if (surface) {
            SDL_SetWindowIcon(window, surface);
            SDL_DestroySurface(surface);
        }
        stbi_image_free(data);
    }

    void ProcessCaptures() {
        if (captures.empty()) return;
        int fbW = 0, fbH = 0;
        SDL_GetWindowSizeInPixels(window, &fbW, &fbH);
        if (fbW <= 0 || fbH <= 0) return;

        auto pending = std::move(captures);
        captures.clear();
        for (const auto& req : pending) {
            const int rx = std::clamp(req.region.x, 0, fbW);
            const int ry = std::clamp(req.region.y, 0, fbH);
            const int rw = req.region.width > 0 ? std::min(req.region.width, fbW - rx) : fbW - rx;
            const int rh = req.region.height > 0 ? std::min(req.region.height, fbH - ry) : fbH - ry;
            if (rw <= 0 || rh <= 0) continue;

            const size_t rowBytes = static_cast<size_t>(rw) * 4;
            std::vector<unsigned char> pixels(rowBytes * static_cast<size_t>(rh));
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(rx, fbH - ry - rh, rw, rh, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            FlipRowsInPlace(pixels, rh, rowBytes);

            if (req.taker) {
                req.taker(pixels.data(), rw, rh, static_cast<int>(rowBytes));
            } else if (!req.file.empty()) {
                stbi_write_png(req.file.c_str(), rw, rh, 4, pixels.data(), static_cast<int>(rowBytes));
            }
        }
    }

    void ReleasePictures() {
        for (auto& [path, pic] : pictures) {
            if (pic.view) {
                const auto id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(pic.view));
                glDeleteTextures(1, &id);
            }
        }
        pictures.clear();
    }
};

Host::Host() : m_state(std::make_unique<State>()) {}

Host::~Host() {
    if (!m_state) return;
    if (m_state->imguiReady) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
        ImGui::DestroyContext();
        m_state->imguiReady = false;
    }
    m_state->ReleasePictures();
    if (m_state->gl) {
        SDL_GL_DestroyContext(m_state->gl);
        m_state->gl = nullptr;
    }
    if (m_state->window) {
        SDL_DestroyWindow(m_state->window);
        m_state->window = nullptr;
    }
    if (m_state->sdlReady) {
        SDL_Quit();
        m_state->sdlReady = false;
    }
}

bool Host::Open(const Options& options, const fs::path& icon) {
    m_state->hidden = options.hidden;
    m_state->hasWindows = options.hasWindows;
    m_state->isPaced = options.isPaced;
    m_state->forcedScale = options.scale;

    SDL_SetHint(SDL_HINT_IME_IMPLEMENTED_UI, "none");
    if (!SDL_Init(SDL_INIT_VIDEO)) return false;
    m_state->sdlReady = true;
    m_state->wakeEvent = SDL_RegisterEvents(1);

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (options.hidden) flags |= SDL_WINDOW_HIDDEN;

    m_state->window = SDL_CreateWindow("NextEditor", options.width, options.height, flags);
    if (!m_state->window) return false;
    m_state->windowId = SDL_GetWindowID(m_state->window);
    SDL_SetWindowHitTest(m_state->window, Host::State::OnWindowHitTest, m_state.get());
    m_state->ApplyIcon(icon);

    m_state->gl = SDL_GL_CreateContext(m_state->window);
    if (!m_state->gl) return false;
    SDL_GL_MakeCurrent(m_state->window, m_state->gl);
    SDL_GL_SetSwapInterval(1);

    if (const unsigned char* renderer = glGetString(GL_RENDERER)) {
        m_state->graphicsCard = reinterpret_cast<const char*>(renderer);
    }

    m_state->RefreshScale();

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    if (!options.hidden || options.hasWindows) {
        io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    }

    if (!ImGui_ImplSDL3_InitForOpenGL(m_state->window, m_state->gl)) return false;
    if (!ImGui_ImplOpenGL3_Init("#version 130")) return false;
    m_state->imguiReady = true;
    return true;
}

void Host::Run(const std::function<void()>& drawFrame) {
    m_state->running = true;
    m_state->shouldClose = false;
    ImGuiIO& io = ImGui::GetIO();

    while (!m_state->shouldClose) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) {
                RequestClose(true);
            } else if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == m_state->windowId) {
                RequestClose(true);
            } else if (event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED && event.window.windowID == m_state->windowId) {
                m_state->RefreshScale();
            } else if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) {
                std::lock_guard lock(m_state->droppedMutex);
                m_state->dropped.emplace_back(event.drop.data);
            }
        }

        if (m_state->shouldClose) break;

        if (m_state->hasWakeAt && std::chrono::steady_clock::now() >= m_state->wakeAt) {
            m_state->hasWakeAt = false;
        }

        if (IsMinimized() && !m_state->hasWakeAt) {
            SDL_WaitEventTimeout(nullptr, 50);
            continue;
        }

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        if (drawFrame) drawFrame();

        ImGui::Render();
        int fbW = 0, fbH = 0;
        SDL_GetWindowSizeInPixels(m_state->window, &fbW, &fbH);
        glViewport(0, 0, fbW, fbH);
        glClearColor(0.118f, 0.118f, 0.118f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        m_state->ProcessCaptures();

        if (io.ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
            SDL_Window* backupWindow = SDL_GL_GetCurrentWindow();
            SDL_GLContext backupContext = SDL_GL_GetCurrentContext();
            ImGui::UpdatePlatformWindows();
            ImGui::RenderPlatformWindowsDefault();
            SDL_GL_MakeCurrent(backupWindow, backupContext);
        }

        SDL_GL_SwapWindow(m_state->window);

        if (m_state->hidden && m_state->isPaced) {
            SDL_Delay(16);
        }
    }
    m_state->running = false;
}

void Host::RequestClose(bool asks) {
    if (asks && asksFirst && asksFirst()) return;
    if (mayClose && !mayClose()) return;
    CloseNow();
}

void Host::CloseNow() {
    m_state->shouldClose = true;
}

void Host::SetTitle(const std::string& title) const {
    if (m_state->window) SDL_SetWindowTitle(m_state->window, title.c_str());
}

void* Host::Device() const { return m_state->gl; }
void* Host::Context() const { return m_state->gl; }
void* Host::Window() const { return m_state->window; }

const Picture* Host::Load(const fs::path& file) {
    const auto found = m_state->pictures.find(file);
    if (found != m_state->pictures.end()) return &found->second;

    int w = 0, h = 0, ch = 0;
    unsigned char* pixels = stbi_load(file.c_str(), &w, &h, &ch, 4);
    if (!pixels) return nullptr;

    const GLuint id = UploadRgbaTexture(pixels, w, h);
    stbi_image_free(pixels);

    Picture pic;
    pic.view = reinterpret_cast<void*>(static_cast<uintptr_t>(id));
    pic.width = w;
    pic.height = h;
    auto [it, _] = m_state->pictures.emplace(file, pic);
    return &it->second;
}

void Host::Forget(const fs::path& file) {
    const auto found = m_state->pictures.find(file);
    if (found == m_state->pictures.end()) return;
    if (found->second.view) {
        const auto id = static_cast<GLuint>(reinterpret_cast<uintptr_t>(found->second.view));
        glDeleteTextures(1, &id);
    }
    m_state->pictures.erase(found);
}

void Host::CaptureTo(const fs::path& file, Region region) {
    m_state->captures.push_back({region, {}, file});
}

void Host::Capture(PictureTaker taker, Region region) {
    m_state->captures.push_back({region, std::move(taker), {}});
}

uint32_t Host::Card() { return g_card.load(); }

void Host::LoseCard() {
    m_state->ReleasePictures();
    ++g_card;
}

bool Host::UseKeyboard(unsigned long language) const {
    const unsigned long primary = language & 0xFFFFu;
    const char* layout = nullptr;
    switch (primary) {
    case 0x0416: layout = "br"; break;
    case 0x0816: layout = "pt"; break;
    case 0x0409: case 0x0809: layout = "us"; break;
    case 0x0c0a: case 0x040a: layout = "es"; break;
    case 0x040c: layout = "fr"; break;
    case 0x0407: layout = "de"; break;
    case 0x0410: layout = "it"; break;
    case 0x0419: layout = "ru"; break;
    case 0x0411: layout = "jp"; break;
    case 0x0412: layout = "kr"; break;
    default: return false;
    }
    const std::string cmd = std::string("setxkbmap ") + layout + " >/dev/null 2>&1";
    return std::system(cmd.c_str()) == 0;
}
void Host::PressWithCtrl(unsigned long /*place*/) const {}

void Host::PickFile(Later<fs::path>& result, const wchar_t* name, const wchar_t* pattern) const {
    if (m_state->hidden) {
        result.Start([]() { return fs::path{}; });
        return;
    }
    auto promise = std::make_shared<std::promise<fs::path>>();
    auto future = promise->get_future().share();
    auto* ctx = new SingleFileDialogContext{promise};
    const std::string label = WideToUtf8(name);
    const std::string pat = NormalizeFilterPattern(WideToUtf8(pattern));
    SDL_DialogFileFilter filter{label.empty() ? "Files" : label.c_str(), pat.empty() ? "*" : pat.c_str()};
    SDL_ShowOpenFileDialog(OnSingleFileChosen, ctx, m_state->window, &filter, 1, nullptr, false);
    result.Start([f = std::move(future)]() { return f.get(); });
}

void Host::PickFiles(Later<std::vector<fs::path>>& result, const wchar_t* name, const wchar_t* patterns) const {
    if (m_state->hidden) {
        result.Start([]() { return std::vector<fs::path>{}; });
        return;
    }
    auto promise = std::make_shared<std::promise<std::vector<fs::path>>>();
    auto future = promise->get_future().share();
    auto* ctx = new ManyFilesDialogContext{promise};
    const std::string label = WideToUtf8(name);
    const std::string pat = NormalizeFilterPattern(WideToUtf8(patterns));
    SDL_DialogFileFilter filter{label.empty() ? "Files" : label.c_str(), pat.empty() ? "*" : pat.c_str()};
    SDL_ShowOpenFileDialog(OnManyFilesChosen, ctx, m_state->window, &filter, 1, nullptr, true);
    result.Start([f = std::move(future)]() { return f.get(); });
}

void Host::PickPlace(Later<fs::path>& result, const fs::path& proposed, const wchar_t* name, const wchar_t* pattern) const {
    if (m_state->hidden) {
        fs::path chosen;
        if (m_state->answerPlace) {
            chosen = *m_state->answerPlace;
            m_state->answerPlace.reset();
        } else {
            chosen = fs::exists(proposed) ? fs::path{} : proposed;
        }
        result.Start([p = std::move(chosen)]() { return p; });
        return;
    }
    auto promise = std::make_shared<std::promise<fs::path>>();
    auto future = promise->get_future().share();
    auto* ctx = new SingleFileDialogContext{promise};
    const std::string label = WideToUtf8(name);
    const std::string pat = NormalizeFilterPattern(WideToUtf8(pattern));
    const std::string defaultPath = proposed.string();
    SDL_DialogFileFilter filter{label.empty() ? "Files" : label.c_str(), pat.empty() ? "*" : pat.c_str()};
    SDL_ShowSaveFileDialog(OnSingleFileChosen, ctx, m_state->window, &filter, 1, defaultPath.empty() ? nullptr : defaultPath.c_str());
    result.Start([f = std::move(future)]() { return f.get(); });
}

void Host::AnswerPlace(fs::path place) { m_state->answerPlace = std::move(place); }

std::vector<fs::path> Host::TakeDropped() {
    std::lock_guard lock(m_state->droppedMutex);
    auto out = std::move(m_state->dropped);
    m_state->dropped.clear();
    return out;
}

void Host::PickFolder(Later<fs::path>& result) const {
    if (m_state->hidden) {
        result.Start([]() { return fs::path{}; });
        return;
    }
    auto promise = std::make_shared<std::promise<fs::path>>();
    auto future = promise->get_future().share();
    auto* ctx = new SingleFileDialogContext{promise};
    SDL_ShowOpenFolderDialog(OnSingleFileChosen, ctx, m_state->window, nullptr, false);
    result.Start([f = std::move(future)]() { return f.get(); });
}

bool Host::CopySecret(const std::string& token) const {
    return SDL_SetClipboardText(token.c_str());
}

void Host::OpenFolder(const fs::path& folder) const { OpenWithXdg(folder); }

std::string MoveToTrashLinux(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(fs::symlink_status(path, ec))) return "File does not exist";
    fs::path dataHome;
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) dataHome = xdg;
    else if (const char* home = std::getenv("HOME"); home && *home) dataHome = fs::path(home) / ".local/share";
    else return "HOME is not set";

    const fs::path trashFiles = dataHome / "Trash/files";
    const fs::path trashInfo = dataHome / "Trash/info";
    fs::create_directories(trashFiles, ec);
    fs::create_directories(trashInfo, ec);
    if (ec) return ec.message();

    const fs::path abs = fs::absolute(path, ec);
    std::string base = path.filename().string();
    std::string destName = base;
    for (int i = 1; fs::exists(trashFiles / destName, ec) || fs::exists(trashInfo / (destName + ".trashinfo"), ec); ++i) {
        destName = base + "." + std::to_string(i);
    }

    std::string encoded;
    for (unsigned char c : abs.string()) {
        if (std::isalnum(c) || c == '/' || c == '-' || c == '_' || c == '.' || c == '~') {
            encoded.push_back(static_cast<char>(c));
        } else {
            static constexpr char kHex[] = "0123456789ABCDEF";
            encoded.push_back('%');
            encoded.push_back(kHex[c >> 4]);
            encoded.push_back(kHex[c & 0xF]);
        }
    }

    const time_t now = std::time(nullptr);
    struct tm local{};
    ::localtime_r(&now, &local);
    char stamp[32]{};
    std::snprintf(stamp, sizeof(stamp), "%04d-%02d-%02dT%02d:%02d:%02d",
                  local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                  local.tm_hour, local.tm_min, local.tm_sec);

    const fs::path infoPath = trashInfo / (destName + ".trashinfo");
    if (std::FILE* f = std::fopen(infoPath.c_str(), "wb")) {
        std::fprintf(f, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", encoded.c_str(), stamp);
        std::fclose(f);
    } else {
        return "Could not write trash metadata";
    }

    const fs::path target = trashFiles / destName;
    fs::rename(path, target, ec);
    if (ec) {
        fs::remove(infoPath, ec);
        return ec.message();
    }
    return {};
}

std::string Host::MoveToBin(const fs::path& path) const {
    if (m_state->hidden) {
        std::error_code ec;
        fs::remove_all(path, ec);
        return ec ? ec.message() : std::string{};
    }
    return MoveToTrashLinux(path);
}

std::string Host::GraphicsCard() const { return m_state->graphicsCard; }

void Host::SetCaption(float height, std::vector<CaptionSpan> controls) {
    m_state->captionHeight = height;
    m_state->captionControls = std::move(controls);
}

void Host::Minimize() {
    if (m_state->window) SDL_MinimizeWindow(m_state->window);
}

void Host::ToggleMaximize() {
    if (!m_state->window) return;
    if (IsMaximized()) SDL_RestoreWindow(m_state->window);
    else SDL_MaximizeWindow(m_state->window);
}

bool Host::IsMaximized() const {
    return m_state->window && (SDL_GetWindowFlags(m_state->window) & SDL_WINDOW_MAXIMIZED) != 0;
}

bool Host::IsMinimized() const {
    return m_state->window && (SDL_GetWindowFlags(m_state->window) & SDL_WINDOW_MINIMIZED) != 0;
}

bool Host::IsHidden() const { return m_state->hidden; }

void Host::Wake() const {
    if (m_state->wakeEvent == 0) return;
    SDL_Event event{};
    event.type = m_state->wakeEvent;
    SDL_PushEvent(&event);
}

void Host::WakeIn(double seconds) const {
    const auto delay = std::chrono::duration<double>(std::max(0.0, seconds));
    m_state->wakeAt = std::chrono::steady_clock::now() + std::chrono::duration_cast<std::chrono::steady_clock::duration>(delay);
    m_state->hasWakeAt = true;
}

void Host::SetPaced(bool on) { m_state->isPaced = on; }

void Host::Show(bool on) {
    m_state->hidden = !on;
    if (!m_state->window) return;
    if (on) SDL_ShowWindow(m_state->window);
    else SDL_HideWindow(m_state->window);
}

void Host::PutAt(WindowPlace place) {
    if (!m_state->window) return;
    const int width = place.right - place.left;
    const int height = place.bottom - place.top;
    if (width > 0 && height > 0) {
        SDL_SetWindowSize(m_state->window, width, height);
        SDL_SetWindowPosition(m_state->window, place.left, place.top);
    }
    if (place.isMaximized) SDL_MaximizeWindow(m_state->window);
}

std::optional<WindowPlace> Host::Place() const {
    if (!m_state->window || IsMinimized() || m_state->hidden) return std::nullopt;
    int x = 0, y = 0, w = 0, h = 0;
    SDL_GetWindowPosition(m_state->window, &x, &y);
    SDL_GetWindowSize(m_state->window, &w, &h);
    return WindowPlace{x, y, x + w, y + h, IsMaximized()};
}

bool Host::IsFocused() const {
    if (m_state->hidden) return true;
    return m_state->window && (SDL_GetWindowFlags(m_state->window) & SDL_WINDOW_INPUT_FOCUS) != 0;
}

void Host::CallPerson() const {
    if (m_state->window) SDL_FlashWindow(m_state->window, SDL_FLASH_UNTIL_FOCUSED);
}

float Host::Scale() const { return m_state->scale; }

void Host::Maximize(void* window) const {
    if (window) SDL_MaximizeWindow(static_cast<SDL_Window*>(window));
}

bool Host::IsMaximized(void* window) const {
    return window && (SDL_GetWindowFlags(static_cast<SDL_Window*>(window)) & SDL_WINDOW_MAXIMIZED) != 0;
}

} // namespace next

#endif
