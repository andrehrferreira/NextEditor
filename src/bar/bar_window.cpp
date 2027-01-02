#include "bar/bar_window.h"
#include "bar/bar_call.h"
#include "platform/files.h"
#include "platform/host.h"
#include "ui/theme.h"
#include <algorithm>
#include <cmath>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_3.h>
#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <stb_image_write.h>
#include <utility>
#include <windows.h>

#include <shellapi.h>
#include <windowsx.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND window, UINT message, WPARAM wide, LPARAM low);

namespace next {
namespace {

/// The updater closes the windows of this class, also the bar.
constexpr const wchar_t* kClass = L"NextEditor";
constexpr float kWidth = 460, kFromTop = 16; // pixels at 100 percent
/// Part of the monitor that the bar can take.
constexpr float kMostHeight = 0.7f, kMostWidth = 0.9f;
constexpr int kFirstHeight = 200;

template <typename T>
void Release(T*& object) {
    if (object) object->Release(), object = nullptr;
}

} // namespace

struct BarWindow::State {
    HWND window = nullptr;
    bool isHidden = false, isShown = false, hasMoved = false, closesToReopen = false;
    /// The next frame puts the keyboard in the field.
    bool takesKeyboard = false;
    bool isAsked = false;
    float givenScale = 0, scale = 1;
    int width = 0, height = kFirstHeight;
    BarLook look;
    std::vector<Json> acts;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain1* swapChain = nullptr;
    ID3D11RenderTargetView* target = nullptr;

    static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wide, LPARAM low) {
        if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(low)->lpCreateParams));
        auto* state = reinterpret_cast<State*>(GetWindowLongPtrW(window, GWLP_USERDATA));
        return state && state->window ? state->Handle(message, wide, low) : DefWindowProcW(window, message, wide, low);
    }

    LRESULT Handle(UINT message, WPARAM wide, LPARAM low) {
        static const UINT kBarOfWindowsBegan = RegisterWindowMessageW(L"TaskbarCreated");
        if (message == kBarOfWindowsBegan) return acts.push_back({{"do", "icon_again"}}), 0;
        switch (message) {
        case WM_CLOSE:
            if (wide == kClosesToReopen) closesToReopen = true;
            else acts.push_back({{"do", "hide"}});
            return 0;
        case WM_HOTKEY: return acts.push_back(wide == kMuteKeys ? Json{{"do", "mute"}} : Json{{"do", "call"}, {"by", "keys"}}), 0;
        case kFromIcon:
            if (low == WM_LBUTTONUP || low == WM_RBUTTONUP || low == NIN_BALLOONUSERCLICK) acts.push_back({{"do", "call"}, {"by", "icon"}});
            return 0;
        case WM_KEYDOWN:
            if (wide == VK_ESCAPE) return acts.push_back({{"do", "escape"}}), 0;
            if (GetKeyState(VK_CONTROL) < 0 && (wide == VK_OEM_PLUS || wide == VK_ADD)) return acts.push_back({{"do", "zoom"}, {"by", 1}}), 0;
            if (GetKeyState(VK_CONTROL) < 0 && (wide == VK_OEM_MINUS || wide == VK_SUBTRACT)) return acts.push_back({{"do", "zoom"}, {"by", -1}}), 0;
            break;
        case WM_NCHITTEST: {
            POINT point{GET_X_LPARAM(low), GET_Y_LPARAM(low)};
            ScreenToClient(window, &point);
            const float x = static_cast<float>(point.x);
            return static_cast<float>(point.y) < look.grip && x < look.gripEnd && (x < look.holeFrom || x >= look.holeEnd) ? HTCAPTION : HTCLIENT;
        }
        case WM_NCLBUTTONDBLCLK: return 0; // the bar has no whole screen
        case WM_EXITSIZEMOVE: hasMoved = true; break;
        case WM_DPICHANGED:
            if (!givenScale) scale = static_cast<float>(LOWORD(wide)) / USER_DEFAULT_SCREEN_DPI, Restyle();
            return 0;
        case WM_ERASEBKGND: return 1;
        default: break;
        }
        // A check presses in a window that nobody sees. ImGui would hold the mouse there, and look where the one of the person is.
        if (isHidden && message >= WM_MOUSEFIRST && message <= WM_MOUSELAST) {
            ImGuiIO& io = ImGui::GetIO();
            io.AddMousePosEvent(static_cast<float>(GET_X_LPARAM(low)), static_cast<float>(GET_Y_LPARAM(low)));
            if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP) io.AddMouseButtonEvent(0, message == WM_LBUTTONDOWN);
            return 0;
        }
        if (ImGui_ImplWin32_WndProcHandler(window, message, wide, low)) return 1;
        return DefWindowProcW(window, message, wide, low);
    }

    /// The part of the monitor where the bar can be.
    MONITORINFO Monitor() const {
        POINT mouse{};
        GetCursorPos(&mouse);
        MONITORINFO info{};
        info.cbSize = sizeof info;
        GetMonitorInfoW(hasMoved ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(mouse, MONITOR_DEFAULTTONEAREST), &info);
        return info;
    }

    bool CreateDevice() {
        constexpr D3D_FEATURE_LEVEL kLevel = D3D_FEATURE_LEVEL_11_0;
        for (const D3D_DRIVER_TYPE driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
            if (SUCCEEDED(D3D11CreateDevice(nullptr, driver, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &kLevel, 1, D3D11_SDK_VERSION, &device, nullptr, &context))) break;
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
        return SUCCEEDED(result) && CreateTarget();
    }

    bool CreateTarget() {
        ID3D11Texture2D* buffer = nullptr;
        if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&buffer)))) return false;
        device->CreateRenderTargetView(buffer, nullptr, &target);
        buffer->Release();
        return target != nullptr;
    }

    /// Keeps its place at the top when it gets another size.
    bool Resize(int wide, int high) {
        if (wide == width && high == height) return true;
        RECT now{};
        GetWindowRect(window, &now);
        const int left = now.left + (width - wide) / 2;
        width = wide, height = high;
        SetWindowPos(window, nullptr, left, now.top, width, height, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        Release(target);
        return SUCCEEDED(swapChain->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0)) && CreateTarget();
    }

    void Restyle() { SetBarSizes(scale); }
};

BarWindow::BarWindow() : m_state(std::make_unique<State>()) {}

BarWindow::~BarWindow() {
    State& state = *m_state;
    if (ImGui::GetCurrentContext()) {
        if (state.target) ImGui_ImplDX11_Shutdown(), ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
    }
    Release(state.target), Release(state.swapChain), Release(state.context), Release(state.device);
    if (const HWND window = std::exchange(state.window, nullptr)) DestroyWindow(window);
}

bool BarWindow::Open(const std::filesystem::path& root, bool isHidden, float scale) {
    State& state = *m_state;
    state.isHidden = isHidden, state.givenScale = scale;
    ImGui_ImplWin32_EnableDpiAwareness();
    WNDCLASSEXW description{};
    description.cbSize = sizeof description;
    description.lpfnWndProc = State::Procedure;
    description.hInstance = GetModuleHandleW(nullptr);
    description.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    description.lpszClassName = kClass;
    RegisterClassExW(&description);
    state.width = static_cast<int>(kWidth);
    // Not in the bar of Windows and not in Alt+Tab, as it is no document.
    state.window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, L"NextEditor, assistant", WS_POPUP, 0, 0, state.width, state.height, nullptr, nullptr, description.hInstance, &state);
    if (!state.window) return false;
    constexpr DWM_WINDOW_CORNER_PREFERENCE kRound = DWMWCP_ROUND; // Windows 10 does not know it and leaves them square
    DwmSetWindowAttribute(state.window, DWMWA_WINDOW_CORNER_PREFERENCE, &kRound, sizeof kRound);
    if (!state.CreateDevice()) return false;
    IMGUI_CHECKVERSION();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigInputTextCursorBlink = false; // it would need a frame for each change
    ImGui_ImplWin32_Init(state.window);
    ImGui_ImplDX11_Init(state.device, state.context);
    LoadFonts(PathText(root / "assets/icons/lucide.ttf").c_str(), PathText(root / "assets/icons/logos.ttf").c_str());
    SetBarColors();
    state.scale = scale ? scale : ImGui_ImplWin32_GetDpiScaleForHwnd(state.window);
    state.Restyle();
    return true;
}

void BarWindow::Show(bool isAsked) {
    State& state = *m_state;
    state.isShown = true, state.takesKeyboard = state.isAsked = isAsked;
    if (!state.hasMoved || !MonitorFromWindow(state.window, MONITOR_DEFAULTTONULL)) {
        state.hasMoved = false;
        const RECT area = state.Monitor().rcWork;
        SetWindowPos(state.window, nullptr, (area.left + area.right - state.width) / 2, area.top + static_cast<int>(kFromTop * state.scale), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    if (state.isHidden) return;
    SetWindowPos(state.window, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    if (isAsked) SetForegroundWindow(state.window);
}

void BarWindow::Hide() {
    m_state->isShown = false;
    ShowWindow(m_state->window, SW_HIDE);
}

bool BarWindow::IsShown() const { return m_state->isShown; }
bool BarWindow::HasKeyboard() const { return m_state->isShown && (m_state->isHidden ? m_state->isAsked : GetForegroundWindow() == m_state->window); }
void* BarWindow::Handle() const { return m_state->window; }
void BarWindow::Restyle() { m_state->Restyle(); }
const BarLook& BarWindow::Look() const { return m_state->look; }
int BarWindow::Width() const { return m_state->width; }
std::vector<Json> BarWindow::TakeActs() { return std::exchange(m_state->acts, {}); }
bool BarWindow::ClosesToReopen() const { return m_state->closesToReopen; }

bool BarWindow::Frame(const BarState& bar, const BarAct& act) {
    State& state = *m_state;
    const RECT area = state.Monitor().rcWork;
    const float width = std::min(std::round(Px(kWidth)), kMostWidth * static_cast<float>(area.right - area.left));
    if (!state.Resize(static_cast<int>(width), state.height)) return false;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplWin32_NewFrame();
    ImGui::NewFrame();
    state.look = DrawBar(bar, width, kMostHeight * static_cast<float>(area.bottom - area.top), std::exchange(state.takesKeyboard, false), act);
    ImGui::Render();
    if (!state.Resize(state.width, std::max(1, static_cast<int>(std::ceil(state.look.height))))) return false;
    const ImVec4 behind = ImGui::ColorConvertU32ToFloat4(color::kPanel);
    const float clear[4] = {behind.x, behind.y, behind.z, 1};
    state.context->OMSetRenderTargets(1, &state.target, nullptr);
    state.context->ClearRenderTargetView(state.target, clear);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    return SUCCEEDED(state.swapChain->Present(state.isHidden ? 0 : 1, 0));
}

bool BarWindow::Picture(const std::filesystem::path& file) {
    State& state = *m_state;
    ID3D11Texture2D* source = nullptr;
    ID3D11Texture2D* copy = nullptr;
    // After Present the first buffer is the one of before, so the last frame is drawn again.
    state.context->OMSetRenderTargets(1, &state.target, nullptr);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    bool isWritten = false;
    if (FAILED(state.swapChain->GetBuffer(0, IID_PPV_ARGS(&source)))) return false;
    D3D11_TEXTURE2D_DESC description;
    source->GetDesc(&description);
    description.Usage = D3D11_USAGE_STAGING, description.BindFlags = 0, description.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (SUCCEEDED(state.device->CreateTexture2D(&description, nullptr, &copy))) {
        state.context->CopyResource(copy, source);
        if (SUCCEEDED(state.context->Map(copy, 0, D3D11_MAP_READ, 0, &mapped))) {
            auto* bytes = static_cast<unsigned char*>(mapped.pData);
            for (UINT y = 0; y < description.Height; ++y)
                for (UINT x = 0; x < description.Width; ++x) bytes[y * mapped.RowPitch + x * 4 + 3] = 255;
            isWritten = stbi_write_png(PathText(file).c_str(), static_cast<int>(description.Width), static_cast<int>(description.Height), 4, bytes, static_cast<int>(mapped.RowPitch)) != 0;
            state.context->Unmap(copy, 0);
        }
    }
    Release(copy), Release(source);
    return isWritten;
}

} // namespace next
