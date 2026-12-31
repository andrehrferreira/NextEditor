#include "platform/host.h"
#include "platform/clipboard.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/ico.h"
#include "platform/screen_beat.h"
#include "ui/theme.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <format>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <optional>
#include <utility>
#include <stb_image.h>
#include <stb_image_write.h>
#include <windows.h>

#include <commdlg.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <windowsx.h>
#undef IsMaximized // macros of windowsx.h with the names of our functions
#undef IsMinimized

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND window, UINT message, WPARAM wide, LPARAM low);

namespace next {
namespace {

constexpr float kBackground[4] = {0.078f, 0.078f, 0.078f, 1.0f};
constexpr int kResizeBorder = 6;
constexpr int kMinimumWidth = 960;
constexpr int kMinimumHeight = 600;
constexpr DWORD kUnseenFrame = 15; // milliseconds: a window that is not on the screen does not wait for the monitor
constexpr ULONGLONG kAwake = 1000;  // milliseconds
constexpr ULONGLONG kTryCardAgain = 250; // milliseconds
/// After this the processor draws the window, as on a computer without a card.
constexpr ULONGLONG kWaitForCard = 15000; // milliseconds

uint32_t g_card = 1;

template <typename T>
void Release(T*& object) {
    if (object) object->Release();
    object = nullptr;
}

} // namespace

struct Host::State {
    Host* owner = nullptr;
    HWND window = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain1* swapChain = nullptr;
    ScreenBeat beat;
    /// The last wait was for the screen, so Present does not wait again.
    bool hasBeat = false;
    ID3D11RenderTargetView* target = nullptr;
    std::map<std::filesystem::path, Picture> pictures;
    PictureTaker capture;
    Region region;
    std::function<void()> drawFrame;
    std::vector<CaptionSpan> captionControls;
    float captionHeight = 0;
    float fixedScale = 0;
    float scale = 1;
    bool hidden = false;
    bool isPaced = false;
    /// Until when a minimized window draws.
    std::atomic<ULONGLONG> awakeUntil = 0;
    /// The window is on the screen, and what was asked for.
    bool isShown = false;
    bool shows = true;
    /// How it appears the first time.
    bool opensMaximized = false;
    bool drawing = false;
    /// The card was taken away since then, and when to ask for it again. 0 while the window has one.
    ULONGLONG lostSince = 0;
    ULONGLONG nextTry = 0;
    bool isLossAsked = false;
    bool closing = false;
    /// Files that came from the Explorer and nobody took yet.
    std::vector<std::filesystem::path> dropped;

    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wide, LPARAM low);
    LRESULT Handle(UINT message, WPARAM wide, LPARAM low);
    LRESULT HitTest(POINT point) const;
    bool CreateWindowFor(const Options& options, const std::filesystem::path& icon);
    bool CreateDevice(bool mayUseProcessor);
    void ReleaseDevice();
    /// Gives the window a card again after Windows took it away. Returns false while there is none.
    bool HoldDevice();
    void ClearPictures();
    void CreateTarget();
    void Resize(UINT width, UINT height);
    void Frame();
    void FollowShow();
    void SaveCapture();
};

// ─── Window ─────────────────────────────────────────────────────────────────

LRESULT CALLBACK Host::State::Procedure(HWND window, UINT message, WPARAM wide, LPARAM low) {
    if (message == WM_NCCREATE)
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(low)->lpCreateParams));
    auto* state = reinterpret_cast<State*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!state || !state->window) return DefWindowProcW(window, message, wide, low);
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(window, message, wide, low)) return 1;
    return state->Handle(message, wide, low);
}

LRESULT Host::State::Handle(UINT message, WPARAM wide, LPARAM low) {
    switch (message) {
    case WM_NCCALCSIZE:
        // The whole window is ours: the editor draws its own title bar. Maximized windows hang over the edges
        // of the monitor by the width of the frame, so that part is given back.
        if (wide) {
            if (IsZoomed(window)) {
                const UINT dpi = GetDpiForWindow(window);
                const int frame = GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi) + GetSystemMetricsForDpi(SM_CYFRAME, dpi);
                InflateRect(&reinterpret_cast<NCCALCSIZE_PARAMS*>(low)->rgrc[0], -frame, -frame);
            }
            return 0;
        }
        break;
    case WM_NCHITTEST:
        return HitTest({GET_X_LPARAM(low), GET_Y_LPARAM(low)});
    case WM_GETMINMAXINFO: {
        MINMAXINFO& sizes = *reinterpret_cast<MINMAXINFO*>(low);
        sizes.ptMinTrackSize = {static_cast<LONG>(kMinimumWidth * scale), static_cast<LONG>(kMinimumHeight * scale)};
        // Nobody sees a hidden window: it has the size that was asked for, also on a screen that is smaller.
        if (hidden) sizes.ptMaxTrackSize = {SHRT_MAX, SHRT_MAX};
        return 0;
    }
    case WM_SIZE:
        if (wide != SIZE_MINIMIZED && swapChain) {
            Resize(LOWORD(low), HIWORD(low));
            Frame(); // Windows holds the loop while the user drags the border
        }
        return 0;
    case WM_DPICHANGED: {
        if (fixedScale == 0) ApplyTheme(scale = LOWORD(wide) / 96.0f);
        const RECT& area = *reinterpret_cast<RECT*>(low);
        SetWindowPos(window, nullptr, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_CLOSE:
        owner->reopens = wide == kClosesToReopen;
        owner->RequestClose(!owner->reopens);
        return 0;
    case WM_QUERYENDSESSION:
        return !owner->mayClose || owner->mayClose();
    case WM_ENDSESSION: // without `wide` another program did not let Windows end it
        if (wide && owner->sessionEnds) owner->sessionEnds();
        closing = closing || wide;
        return 0;
    case WM_DROPFILES: {
        const HDROP files = reinterpret_cast<HDROP>(wide);
        for (UINT i = 0, count = DragQueryFileW(files, 0xFFFFFFFF, nullptr, 0); i < count; ++i) {
            std::wstring name(DragQueryFileW(files, i, nullptr, 0), L'\0');
            DragQueryFileW(files, i, name.data(), static_cast<UINT>(name.size() + 1));
            dropped.emplace_back(name);
        }
        DragFinish(files);
        SetForegroundWindow(window); // the question about them comes next
        return 0;
    }
    default:
        break;
    }
    return DefWindowProcW(window, message, wide, low);
}

LRESULT Host::State::HitTest(POINT point) const {
    RECT area;
    GetWindowRect(window, &area);
    const int border = static_cast<int>(kResizeBorder * scale);
    if (!IsZoomed(window)) {
        const int column = point.x < area.left + border ? 0 : point.x >= area.right - border ? 2 : 1;
        const int row = point.y < area.top + border ? 0 : point.y >= area.bottom - border ? 2 : 1;
        constexpr LRESULT kEdges[3][3] = {{HTTOPLEFT, HTTOP, HTTOPRIGHT}, {HTLEFT, HTCLIENT, HTRIGHT}, {HTBOTTOMLEFT, HTBOTTOM, HTBOTTOMRIGHT}};
        if (kEdges[row][column] != HTCLIENT) return kEdges[row][column];
    }
    ScreenToClient(window, &point);
    if (point.y >= static_cast<LONG>(captionHeight)) return HTCLIENT;
    const auto isControl = [&](const CaptionSpan& span) { return point.x >= span.from && point.x < span.to; };
    return std::ranges::any_of(captionControls, isControl) ? HTCLIENT : HTCAPTION;
}

bool Host::State::CreateWindowFor(const Options& options, const std::filesystem::path& icon) {
    hidden = options.hidden;
    isPaced = options.isPaced;
    fixedScale = options.scale;
    const HINSTANCE instance = GetModuleHandleW(nullptr);
    const auto loadIcon = [&](int size) { return static_cast<HICON>(LoadImageW(nullptr, icon.c_str(), IMAGE_ICON, size, size, LR_LOADFROMFILE)); };
    WNDCLASSEXW description{};
    description.cbSize = sizeof description;
    description.style = CS_DBLCLKS;
    description.lpfnWndProc = Procedure;
    description.hInstance = instance;
    description.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    description.hIcon = loadIcon(32);
    description.hIconSm = loadIcon(16);
    description.lpszClassName = L"NextEditor";
    RegisterClassExW(&description);

    HWND created = CreateWindowExW(0, description.lpszClassName, L"NextEditor", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                   options.width, options.height, nullptr, nullptr, instance, this);
    if (!created) return false;
    window = created;
    scale = fixedScale > 0 ? fixedScale : GetDpiForWindow(window) / 96.0f;
    DragAcceptFiles(window, TRUE);
    const MARGINS shadow{0, 0, 1, 0}; // keeps the shadow and the round corners of Windows
    DwmExtendFrameIntoClientArea(window, &shadow);
    const float grow = hidden ? 1.0f : scale;
    SetWindowPos(window, nullptr, 0, 0, static_cast<int>(options.width * grow), static_cast<int>(options.height * grow),
                 SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    return true;
}

// ─── Device ─────────────────────────────────────────────────────────────────

bool Host::State::CreateDevice(bool mayUseProcessor) {
    constexpr D3D_FEATURE_LEVEL kLevel = D3D_FEATURE_LEVEL_11_0;
    for (const D3D_DRIVER_TYPE driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP}) {
        if (driver == D3D_DRIVER_TYPE_WARP && !mayUseProcessor) break;
        if (SUCCEEDED(D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &kLevel, 1, D3D11_SDK_VERSION, &device, nullptr, &context)))
            break;
    }
    IDXGIFactory2* factory = nullptr;
    if (!device || FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) return false;

    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    const HRESULT result = factory->CreateSwapChainForHwnd(device, window, &description, nullptr, nullptr, &swapChain);
    factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
    factory->Release();
    if (FAILED(result)) return false;
    CreateTarget();
    return target != nullptr;
}

void Host::State::CreateTarget() {
    ID3D11Texture2D* buffer = nullptr;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&buffer)))) return;
    device->CreateRenderTargetView(buffer, nullptr, &target);
    buffer->Release();
}

void Host::State::ClearPictures() {
    for (auto& [file, picture] : pictures)
        if (picture.view) static_cast<ID3D11ShaderResourceView*>(picture.view)->Release();
    pictures.clear();
}

void Host::State::ReleaseDevice() {
    ClearPictures();
    Release(target);
    Release(swapChain);
    if (context) context->ClearState(), context->Flush(); // a window takes another swap chain only when the old one is really gone
    Release(context);
    Release(device);
}

/// Windows resets the card when any program hangs it, and all that was made on it is lost.
bool Host::State::HoldDevice() {
    const ULONGLONG now = GetTickCount64();
    if (device && !std::exchange(isLossAsked, false) && SUCCEEDED(device->GetDeviceRemovedReason())) return true;
    if (device) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown(); // the one above closes the windows of ImGui, which are of this one
        ReleaseDevice();
        ++g_card;
        lostSince = now, nextTry = 0;
    }
    if (now < nextTry) return false;
    nextTry = now + kTryCardAgain;
    if (!CreateDevice(now - lostSince > kWaitForCard)) return ReleaseDevice(), false;
    ImGui_ImplWin32_Init(window);
    ImGui_ImplDX11_Init(device, context);
    lostSince = 0;
    return true;
}

void Host::State::Resize(UINT width, UINT height) {
    if (drawing || !width || !height) return;
    Release(target);
    swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    CreateTarget();
}

void Host::State::Frame() {
    if (drawing || !drawFrame || !HoldDevice() || !target) return;
    drawing = true;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    RefreshTheme();
    ImGui::NewFrame();
    drawFrame();
    ImGui::Render();
    context->OMSetRenderTargets(1, &target, nullptr);
    context->ClearRenderTargetView(target, kBackground);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    if (capture) SaveCapture();
    if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable) {
        ImGui::UpdatePlatformWindows();
        ImGui::RenderPlatformWindowsDefault();
    }
    swapChain->Present(hidden || hasBeat ? 0 : 1, 0);
    hasBeat = !hidden && isShown && beat.Wait(window); // after the picture is given, so the next one starts with the screen
    drawing = false;
}

void Host::State::SaveCapture() {
    ID3D11Texture2D* source = nullptr;
    ID3D11Texture2D* copy = nullptr;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&source)))) return;
    D3D11_TEXTURE2D_DESC description;
    source->GetDesc(&description);
    description.Usage = D3D11_USAGE_STAGING;
    description.BindFlags = 0;
    description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (SUCCEEDED(device->CreateTexture2D(&description, nullptr, &copy))) {
        context->CopyResource(copy, source);
        if (SUCCEEDED(context->Map(copy, 0, D3D11_MAP_READ, 0, &mapped))) {
            auto* bytes = static_cast<unsigned char*>(mapped.pData);
            for (UINT y = 0; y < description.Height; ++y)
                for (UINT x = 0; x < description.Width; ++x) bytes[y * mapped.RowPitch + x * 4 + 3] = 255;
            const int width = static_cast<int>(description.Width), height = static_cast<int>(description.Height);
            const int x = std::clamp(region.x, 0, width - 1), y = std::clamp(region.y, 0, height - 1);
            capture(bytes + static_cast<std::ptrdiff_t>(y) * mapped.RowPitch + static_cast<std::ptrdiff_t>(x) * 4, region.width > 0 ? std::min(region.width, width - x) : width,
                    region.height > 0 ? std::min(region.height, height - y) : height, static_cast<int>(mapped.RowPitch));
            context->Unmap(copy, 0);
        }
    }
    Release(copy);
    Release(source);
    capture = nullptr;
}

// ─── Host ───────────────────────────────────────────────────────────────────

Host::Host() : m_state(std::make_unique<State>()) { m_state->owner = this; }

Host::~Host() {
    State& state = *m_state;
    if (ImGui::GetCurrentContext()) {
        if (state.device) ImGui_ImplDX11_Shutdown(), ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    state.ReleaseDevice();
    if (state.window) DestroyWindow(state.window);
}

bool Host::Open(const Options& options, const std::filesystem::path& icon) {
    State& state = *m_state;
    ImGui_ImplWin32_EnableDpiAwareness();
    if (!state.CreateWindowFor(options, icon) || !state.CreateDevice(true)) return false;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (!options.hidden) io.ConfigFlags |= ImGuiConfigFlags_ViewportsEnable;
    io.ConfigWindowsMoveFromTitleBarOnly = true;
    if (options.hidden) { // a check copies too, and what the person copied stays as it is
        static std::string copied;
        ImGui::GetPlatformIO().Platform_SetClipboardTextFn = [](ImGuiContext*, const char* text) { copied = text; };
        ImGui::GetPlatformIO().Platform_GetClipboardTextFn = [](ImGuiContext*) { return copied.c_str(); };
        KeepClipboardApart();
    }
    ImGui_ImplWin32_Init(state.window);
    ImGui_ImplDX11_Init(state.device, state.context);
    return true;
}

void Host::Show(bool on) { m_state->shows = on; }

/// Between two frames, because a window that appears can change its size.
void Host::State::FollowShow() {
    if (hidden || isShown == shows) return;
    isShown = shows;
    ShowWindow(window, !isShown ? SW_HIDE : std::exchange(opensMaximized, false) ? SW_SHOWMAXIMIZED : SW_SHOWDEFAULT);
    if (isShown) SetForegroundWindow(window);
}

void Host::PutAt(WindowPlace place) {
    State& state = *m_state;
    RECT area{place.left, place.top, place.right, place.bottom};
    if (area.right - area.left < kMinimumWidth / 2 || area.bottom - area.top < kMinimumHeight / 2) return;
    state.opensMaximized = place.isMaximized;
    if (!MonitorFromRect(&area, MONITOR_DEFAULTTONULL)) {
        RECT now;
        GetWindowRect(state.window, &now);
        OffsetRect(&area, now.left - area.left, now.top - area.top);
    }
    // Twice, because Windows changes the size when the window goes to a screen with another scale.
    for (int i = 0; i < 2; ++i) SetWindowPos(state.window, nullptr, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_NOZORDER | SWP_NOACTIVATE);
}

std::optional<WindowPlace> Host::Place() const {
    const State& state = *m_state;
    if (IsIconic(state.window) || (!state.hidden && !state.isShown)) return std::nullopt;
    RECT area;
    GetWindowRect(state.window, &area);
    const bool isMaximized = IsZoomed(state.window) || state.opensMaximized;
    if (IsZoomed(state.window)) {
        WINDOWPLACEMENT placement{};
        placement.length = sizeof placement;
        GetWindowPlacement(state.window, &placement);
        area = placement.rcNormalPosition;
        MONITORINFO screen{};
        screen.cbSize = sizeof screen;
        GetMonitorInfoW(MonitorFromWindow(state.window, MONITOR_DEFAULTTONEAREST), &screen);
        OffsetRect(&area, screen.rcWork.left - screen.rcMonitor.left, screen.rcWork.top - screen.rcMonitor.top); // it counts from where the task bar ends
        // Win+Shift+arrow takes a maximized window to another screen, and its other place can stay on the first one.
        const POINT middle{(area.left + area.right) / 2, (area.top + area.bottom) / 2};
        if (!PtInRect(&screen.rcMonitor, middle)) OffsetRect(&area, (screen.rcWork.left + screen.rcWork.right) / 2 - middle.x, (screen.rcWork.top + screen.rcWork.bottom) / 2 - middle.y);
    }
    return WindowPlace{area.left, area.top, area.right, area.bottom, isMaximized};
}

void Host::Run(const std::function<void()>& drawFrame) {
    State& state = *m_state;
    state.drawFrame = drawFrame;
    state.awakeUntil = GetTickCount64() + kAwake; // a window that starts minimized opens its folder too
    while (!state.closing) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        state.FollowShow();
        const bool isMinimized = !state.hidden && IsIconic(state.window);
        if (isMinimized && GetTickCount64() > state.awakeUntil) {
            WaitMessage();
            continue;
        }
        state.Frame();
        if (state.target && state.hidden && state.isPaced) MsgWaitForMultipleObjectsEx(0, nullptr, kUnseenFrame, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        else if (!state.target || (!state.hidden && (!state.isShown || isMinimized))) Sleep(kUnseenFrame);
    }
    state.drawFrame = nullptr;
}

void Host::RequestClose(bool asks) {
    if (asks) reopens = false; // the person closes it, also after a restart that was given up
    const bool isAsked = asks && asksFirst && asksFirst();
    if (!isAsked && (!mayClose || mayClose())) return CloseNow();
    if (IsIconic(m_state->window)) ShowWindow(m_state->window, SW_RESTORE); // the question is inside the window
    if (!m_state->hidden) SetForegroundWindow(m_state->window); // the task bar closes one that is behind others
}

void Host::CloseNow() { m_state->closing = true; }
void Host::SetTitle(const std::string& title) const { SetWindowTextW(m_state->window, std::filesystem::path(std::u8string(title.begin(), title.end())).c_str()); }

uint32_t Host::Card() { return g_card; }
void Host::LoseCard() { m_state->isLossAsked = true; }

bool Host::UseKeyboard(unsigned long language) const {
    std::array<HKL, 32> keyboards{};
    const int count = GetKeyboardLayoutList(static_cast<int>(keyboards.size()), keyboards.data());
    const auto end = keyboards.begin() + count, found = std::find_if(keyboards.begin(), end, [&](HKL each) { return LOWORD(each) == language; });
    return found != end && ActivateKeyboardLayout(*found, 0);
}

void Host::PressWithCtrl(unsigned long place) const {
    std::array<BYTE, 256> before{}, keys{}; // no key that the person holds just now
    GetKeyboardState(before.data());
    keys[VK_CONTROL] = keys[VK_LCONTROL] = 0x80;
    const WPARAM key = MapVirtualKeyW(place, MAPVK_VSC_TO_VK);
    const LPARAM where = static_cast<LPARAM>(place) << 16 | 1;
    SetKeyboardState(keys.data());
    SendMessageW(m_state->window, WM_KEYDOWN, key, where);
    keys = {};
    SetKeyboardState(keys.data());
    SendMessageW(m_state->window, WM_KEYUP, key, where | 0xC0000000);
    SetKeyboardState(before.data());
}

void* Host::Device() const { return m_state->device; }
void* Host::Context() const { return m_state->context; }
void* Host::Window() const { return m_state->window; }

const Picture* Host::Load(const std::filesystem::path& file) {
    State& state = *m_state;
    const auto known = state.pictures.find(file);
    if (known != state.pictures.end()) return known->second.view ? &known->second : nullptr;

    Picture picture;
    const Pixels icon = IsIco(file) ? ReadIco(file) : Pixels();
    unsigned char* loaded = icon.rgba.empty() ? stbi_load(reinterpret_cast<const char*>(file.u8string().c_str()), &picture.width, &picture.height, nullptr, 4) : nullptr;
    if (!loaded) picture.width = icon.width, picture.height = icon.height;
    if (const unsigned char* pixels = loaded ? loaded : icon.rgba.empty() ? nullptr : icon.rgba.data()) {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = static_cast<UINT>(picture.width);
        description.Height = static_cast<UINT>(picture.height);
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        description.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
        ID3D11Texture2D* texture = nullptr;
        ID3D11ShaderResourceView* view = nullptr;
        if (SUCCEEDED(state.device->CreateTexture2D(&description, nullptr, &texture)) &&
            SUCCEEDED(state.device->CreateShaderResourceView(texture, nullptr, &view))) {
            state.context->UpdateSubresource(texture, 0, nullptr, pixels, description.Width * 4, 0);
            state.context->GenerateMips(view);
        }
        Release(texture);
        picture.view = view;
        stbi_image_free(loaded);
    }
    const Picture& stored = state.pictures.emplace(file, picture).first->second;
    return stored.view ? &stored : nullptr;
}

void Host::Forget(const std::filesystem::path& file) {
    const auto found = m_state->pictures.find(file);
    if (found == m_state->pictures.end()) return;
    if (found->second.view) static_cast<ID3D11ShaderResourceView*>(found->second.view)->Release();
    m_state->pictures.erase(found);
}

void Host::CaptureTo(const std::filesystem::path& file, Region region) {
    Capture([name = file.u8string()](const unsigned char* pixels, int width, int height, int rowBytes) { stbi_write_png(reinterpret_cast<const char*>(name.c_str()), width, height, 4, pixels, rowBytes); }, region);
}

void Host::Capture(PictureTaker taker, Region region) {
    m_state->capture = std::move(taker);
    m_state->region = region;
}

void Host::Wake() const {
    m_state->awakeUntil = GetTickCount64() + kAwake;
    if (m_state->hidden && GetWindowThreadProcessId(m_state->window, nullptr) == GetCurrentThreadId()) return; // it draws anyway, and a message would take its rest
    PostMessageW(m_state->window, WM_NULL, 0, 0);
}

void Host::SetPaced(bool on) { m_state->isPaced = on; }

void Host::SetCaption(float height, std::vector<CaptionSpan> controls) {
    m_state->captionHeight = height;
    m_state->captionControls = std::move(controls);
}

void Host::Minimize() { ShowWindow(m_state->window, SW_MINIMIZE); }
void Host::ToggleMaximize() { ShowWindow(m_state->window, IsMaximized() ? SW_RESTORE : SW_MAXIMIZE); }
bool Host::IsMaximized() const { return IsZoomed(m_state->window); }

namespace {

/// One path from the dialog of Windows that opens or saves a file.
std::filesystem::path AskForPath(HWND owner, const std::wstring& filter, bool saves) {
    wchar_t file[32768] = {};
    OPENFILENAMEW request{};
    request.lStructSize = sizeof(request);
    request.hwndOwner = owner;
    request.lpstrFilter = filter.c_str();
    request.lpstrFile = file;
    request.nMaxFile = ARRAYSIZE(file);
    request.Flags = (saves ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST) | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    return (saves ? GetSaveFileNameW(&request) : GetOpenFileNameW(&request)) ? file : L"";
}

std::wstring FilterOf(const wchar_t* name, const wchar_t* pattern) { return std::wstring(name) + L'\0' + pattern + L'\0'; }

/// What the person chooses in the dialog of Windows. A thread of its own calls it, because the dialog holds the one that opens it.
std::vector<std::filesystem::path> AskForItems(HWND owner, FILEOPENDIALOGOPTIONS options, const COMDLG_FILTERSPEC* kind) {
    std::vector<std::filesystem::path> chosen;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return chosen;
    IFileOpenDialog* dialog = nullptr;
    IShellItemArray* items = nullptr;
    DWORD count = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) && SUCCEEDED(dialog->SetOptions(options | FOS_FORCEFILESYSTEM)) &&
        (!kind || SUCCEEDED(dialog->SetFileTypes(1, kind))) && SUCCEEDED(dialog->Show(owner)) && SUCCEEDED(dialog->GetResults(&items)))
        items->GetCount(&count);
    for (DWORD i = 0; i < count; ++i) {
        IShellItem* item = nullptr;
        wchar_t* name = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) chosen.emplace_back(name);
        CoTaskMemFree(name);
        Release(item);
    }
    Release(items);
    Release(dialog);
    CoUninitialize();
    return chosen;
}

} // namespace

void Host::PickFile(Later<std::filesystem::path>& result, const wchar_t* name, const wchar_t* pattern) const {
    result.Start([owner = m_state->window, filter = FilterOf(name, pattern)] { return AskForPath(owner, filter, false); });
}

void Host::PickSaveFile(Later<std::filesystem::path>& result, const wchar_t* name, const wchar_t* pattern) const {
    result.Start([owner = m_state->window, filter = FilterOf(name, pattern)] { return AskForPath(owner, filter, true); });
}

void Host::PickFolder(Later<std::filesystem::path>& result) const {
    result.Start([owner = m_state->window] {
        const std::vector<std::filesystem::path> chosen = AskForItems(owner, FOS_PICKFOLDERS, nullptr);
        return chosen.empty() ? std::filesystem::path() : chosen.front();
    });
}

void Host::PickFiles(Later<std::vector<std::filesystem::path>>& result, const wchar_t* name, const wchar_t* patterns) const {
    result.Start([owner = m_state->window, name = std::wstring(name), patterns = std::wstring(patterns)] {
        const COMDLG_FILTERSPEC kind{name.c_str(), patterns.c_str()};
        return AskForItems(owner, FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST, &kind);
    });
}

std::vector<std::filesystem::path> Host::TakeDropped() { return std::exchange(m_state->dropped, {}); }

void Host::OpenFolder(const std::filesystem::path& folder) const {
    if (m_state->hidden) return WriteLog("info", "Host", "Would show " + PathText(folder)); // for the tests
    ShellExecuteW(m_state->window, L"explore", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::string Host::MoveToBin(const std::filesystem::path& path) const {
    std::error_code problem;
    if (!std::filesystem::exists(path, problem)) return "";
    if (m_state->hidden) return std::filesystem::remove_all(path, problem), problem ? problem.message() : "";
    std::wstring names = std::filesystem::path(path).make_preferred().wstring();
    names.push_back(L'\0'); // the list of names ends with an empty one
    SHFILEOPSTRUCTW work{};
    work.hwnd = m_state->window;
    work.wFunc = FO_DELETE;
    work.pFrom = names.c_str();
    work.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING | FOF_SILENT | FOF_NOERRORUI;
    const int code = SHFileOperationW(&work);
    if (work.fAnyOperationsAborted) return "it was canceled";
    return code ? std::format("Windows answered with code {}", code) : "";
}

std::string Host::GraphicsCard() const {
    IDXGIDevice* device = nullptr;
    IDXGIAdapter* adapter = nullptr;
    DXGI_ADAPTER_DESC description{};
    if (SUCCEEDED(m_state->device->QueryInterface(IID_PPV_ARGS(&device))) && SUCCEEDED(device->GetAdapter(&adapter))) adapter->GetDesc(&description);
    Release(adapter);
    Release(device);
    const std::wstring_view name = description.Description;
    return std::string(name.begin(), name.end());
}

bool Host::IsMinimized() const { return !m_state->hidden && IsIconic(m_state->window); }
bool Host::IsHidden() const { return m_state->hidden; }
void Host::CallPerson() const {
    if (IsFocused()) return;
    FLASHWINFO call{sizeof(FLASHWINFO), m_state->window, FLASHW_TRAY | FLASHW_TIMERNOFG, 3, 0};
    FlashWindowEx(&call);
}

bool Host::IsFocused() const { return m_state->hidden || !m_state->isShown || GetForegroundWindow() == m_state->window; }

float Host::Scale() const { return m_state->scale; }

} // namespace next
