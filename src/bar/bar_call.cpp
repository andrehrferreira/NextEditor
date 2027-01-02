#include "bar/bar_call.h"
#include <algorithm>
#include <format>
#include <optional>
#include <ranges>
#include <utility>
#include <windows.h>
// After windows.h, which it needs.
#include <shellapi.h>

namespace next {
namespace {

constexpr UINT kIcon = 7;
constexpr int kSize = 32; // pixels of the icon

struct Keys {
    UINT with = 0;
    UINT key = 0;
    bool operator==(const Keys&) const = default;
};

/// A letter, a digit or F1 to F24 with Ctrl, Alt or Win. Without one of these it would be taken from what the person writes elsewhere.
std::optional<Keys> KeysFrom(const std::string& text) {
    Keys keys;
    for (const auto part : std::views::split(text, '+')) {
        std::string name;
        for (const char letter : part)
            if (letter != ' ') name += static_cast<char>(letter >= 'a' && letter <= 'z' ? letter - 'a' + 'A' : letter);
        if (name == "CTRL") keys.with |= MOD_CONTROL;
        else if (name == "ALT") keys.with |= MOD_ALT;
        else if (name == "SHIFT") keys.with |= MOD_SHIFT;
        else if (name == "WIN") keys.with |= MOD_WIN;
        else if (keys.key) return std::nullopt;
        else if (name == "SPACE") keys.key = VK_SPACE;
        else if (name.size() == 1 && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= '0' && name[0] <= '9'))) keys.key = static_cast<unsigned char>(name[0]);
        else if (name.size() > 1 && name.size() < 4 && name[0] == 'F' && std::ranges::all_of(name.substr(1), [](char letter) { return letter >= '0' && letter <= '9'; })) {
            const int number = std::stoi(name.substr(1));
            if (number < 1 || number > 24) return std::nullopt;
            keys.key = VK_F1 + static_cast<UINT>(number) - 1;
        } else return std::nullopt;
    }
    if (!keys.key || !(keys.with & (MOD_CONTROL | MOD_ALT | MOD_WIN))) return std::nullopt;
    return keys;
}

template <size_t N>
void Copy(wchar_t (&to)[N], const std::string& text) {
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), to, static_cast<int>(N) - 1);
    to[std::max(size, 0)] = 0; // only sentences of this file and the keys come here, which fit
}

/// The icon of the program, with a red disc and the number when something waits, and at the top the dot of the microphone when it has
/// a colour, which is as ImGui has them.
HICON Draw(int waiting, unsigned tint) {
    HICON plain = nullptr;
    wchar_t program[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, program, MAX_PATH);
    ExtractIconExW(program, 0, &plain, nullptr, 1);
    if ((!waiting && !tint) || !plain) return plain;
    BITMAPINFO form{};
    BITMAPINFOHEADER& size = form.bmiHeader; // from the top, without compression
    size.biSize = sizeof size, size.biWidth = kSize, size.biHeight = -kSize, size.biPlanes = 1, size.biBitCount = 32;
    void* bits = nullptr;
    const HDC canvas = CreateCompatibleDC(nullptr);
    const HBITMAP picture = CreateDIBSection(canvas, &form, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!picture) return DeleteDC(canvas), plain;
    const HGDIOBJ before = SelectObject(canvas, picture);
    DrawIconEx(canvas, 0, 0, plain, kSize, kSize, 0, nullptr, DI_NORMAL);
    GdiFlush();
    auto* pixels = static_cast<DWORD*>(bits);
    /// Changes each point of a disc that begins so far from the left and from the top.
    const auto disc = [&](int from, int radius, const auto& change) {
        const auto apart = [&](int at) { return (2 * (at - from - radius) + 1) * (2 * (at - from - radius) + 1); };
        for (int y = 0; y < kSize; ++y)
            for (int x = 0; x < kSize; ++x)
                if (apart(x) + apart(y) <= 4 * radius * radius) change(pixels[y * kSize + x]);
    };
    if (waiting) {
        constexpr int kLeft = 8, kRadius = 12; // from there to the corner at the bottom right
        disc(kLeft, kRadius, [](DWORD& pixel) { pixel = 0xFFB3261E; });
        LOGFONTW letters{};
        letters.lfHeight = waiting > 9 ? -16 : -21, letters.lfWeight = FW_BOLD, letters.lfQuality = ANTIALIASED_QUALITY;
        Copy(letters.lfFaceName, "Segoe UI");
        const HFONT font = CreateFontIndirectW(&letters);
        const HGDIOBJ fontBefore = SelectObject(canvas, font);
        SetBkMode(canvas, TRANSPARENT), SetTextColor(canvas, RGB(255, 255, 255));
        RECT place{kLeft - 2, kLeft - 1, kSize + 2, kSize};
        const std::wstring number = waiting > 9 ? L"9+" : std::to_wstring(waiting);
        DrawTextW(canvas, number.c_str(), -1, &place, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOCLIP);
        GdiFlush();
        disc(kLeft, kRadius, [](DWORD& pixel) { pixel |= 0xFF000000; }); // letters of Windows leave no opacity
        SelectObject(canvas, fontBefore), DeleteObject(font);
    }
    if (tint) {
        const DWORD color = 0xFF000000 | (tint & 0xFF) << 16 | (tint & 0xFF00) | (tint >> 16 & 0xFF);
        disc(0, 7, [](DWORD& pixel) { pixel = 0xFF1E1E1E; }); // an edge, so that it can be seen on any icon
        disc(1, 6, [color](DWORD& pixel) { pixel = color; });
    }
    SelectObject(canvas, before);
    const HBITMAP mask = CreateBitmap(kSize, kSize, 1, 1, nullptr);
    ICONINFO parts{.fIcon = TRUE, .xHotspot = 0, .yHotspot = 0, .hbmMask = mask, .hbmColor = picture};
    const HICON drawn = CreateIconIndirect(&parts);
    DeleteObject(mask), DeleteObject(picture), DeleteDC(canvas);
    if (!drawn) return plain;
    DestroyIcon(plain);
    return drawn;
}

} // namespace

struct BarCall::State {
    HWND window = nullptr;
    std::optional<Check> check;
    std::optional<std::string> wanted;
    /// Those that work now, and the number that Windows knows them by.
    std::optional<Keys> keys;
    std::string name;
    int id = 1;
    std::string problem;
    /// The keys that mute, while they work, and why they do not.
    std::string muteName, muteProblem;
    std::string word;
    unsigned tint = 0;
    bool canMute = false;
    /// What the person reads of both.
    std::string told;
    int waiting = 0;
    bool isThere = false;

    void Note(const Json& did) const {
        if (check && check->note) check->note(did);
    }

    bool Register(const Keys& now, const std::string& text) {
        const int other = 3 - id;
        if (check ? std::ranges::contains(check->taken, text) : !RegisterHotKey(window, other, now.with | MOD_NOREPEAT, now.key)) return false;
        Unregister();
        id = other, keys = now, name = text;
        return true;
    }

    void Unregister() {
        if (keys && !check) UnregisterHotKey(window, id);
        keys.reset(), name.clear();
    }

    /// The keys of the bar with Shift, as they are now.
    void RegisterMute() {
        const size_t last = name.rfind('+');
        const std::string wants = canMute && keys && !(keys->with & MOD_SHIFT) ? name.substr(0, last + 1) + "Shift+" + name.substr(name.find_first_not_of(' ', last + 1)) : "";
        if (muteProblem.empty() && wants == muteName) return;
        if (!muteName.empty() && !check) UnregisterHotKey(window, kMuteKeys);
        muteName.clear(), muteProblem.clear();
        if (!wants.empty() && (check ? std::ranges::contains(check->taken, wants) : !RegisterHotKey(window, kMuteKeys, keys->with | MOD_SHIFT | MOD_NOREPEAT, keys->key))) muteProblem = std::format("Another program has {} already, so these keys do not mute the voice", wants);
        else muteName = wants;
        Note({{"did", "mute_keys"}, {"keys", muteName}, {"problem", muteProblem}});
    }

    /// True when the person reads another problem than before.
    bool Tell() {
        std::string now = problem.empty() ? muteProblem : problem;
        return std::exchange(told, now) != now;
    }

    std::string Text() const {
        const std::string how = name.empty() ? "" : std::format(" ({})", name);
        std::string text = waiting ? std::format("NextEditor, assistant{}: {} new", how, waiting) : "NextEditor, assistant" + how;
        if (word.empty()) return text;
        return std::format("{}\n{}{}", text, word, muteName.empty() ? "" : std::format(" ({})", muteName));
    }

    /// `news` comes as a notice of Windows.
    void Show(const std::string& news = {}) {
        if (!window) return;
        if (check) return Note({{"did", "icon"}, {"waiting", waiting}, {"text", Text()}, {"tint", tint}, {"news", news}});
        NOTIFYICONDATAW icon{};
        icon.cbSize = sizeof icon, icon.hWnd = window, icon.uID = kIcon;
        icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | (news.empty() ? 0 : NIF_INFO);
        icon.uCallbackMessage = kFromIcon, icon.dwInfoFlags = NIIF_USER | NIIF_RESPECT_QUIET_TIME;
        icon.hIcon = Draw(waiting, tint);
        Copy(icon.szTip, Text()), Copy(icon.szInfo, news), Copy(icon.szInfoTitle, news.empty() ? "" : "NextEditor, assistant");
        isThere = Shell_NotifyIconW(isThere ? NIM_MODIFY : NIM_ADD, &icon) != FALSE;
        if (icon.hIcon) DestroyIcon(icon.hIcon);
    }
};

BarCall::BarCall() : m_state(std::make_unique<State>()) {}
BarCall::~BarCall() { Close(); }

void BarCall::Open(void* window, const Check* check) {
    m_state->window = static_cast<HWND>(window);
    if (check) m_state->check = *check;
    m_state->Show();
}

void BarCall::Close() {
    State& state = *m_state;
    state.canMute = false, state.RegisterMute();
    state.Unregister();
    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof icon, icon.hWnd = state.window, icon.uID = kIcon;
    if (std::exchange(state.isThere, false)) Shell_NotifyIconW(NIM_DELETE, &icon);
    state.window = nullptr;
}

bool BarCall::SetKeys(const std::string& keys) {
    State& state = *m_state;
    if (state.wanted == keys) return false;
    state.wanted = keys;
    state.problem.clear();
    const std::optional<Keys> now = KeysFrom(keys);
    if (keys.find_first_not_of(' ') == std::string::npos) state.Unregister();
    else if (!now) state.problem = std::format("\"{}\" are no keys for the assistant. Write them as Ctrl+Alt+J", keys.substr(0, 30));
    else if (now == state.keys) state.name = keys;
    else if (!state.Register(*now, keys)) state.problem = std::format("Another program has {} already. Choose other keys in the settings of the assistant", keys);
    if (!state.problem.empty() && state.keys) state.problem += std::format(". {} goes on", state.name);
    state.Note({{"did", "keys"}, {"keys", state.name}, {"problem", state.problem}});
    state.RegisterMute();
    state.Show(state.problem);
    return state.Tell();
}

bool BarCall::SetMicrophone(const std::string& word, unsigned tint, bool canMute) {
    State& state = *m_state;
    if (state.word == word && state.tint == tint && state.canMute == canMute) return false;
    state.word = word, state.tint = tint;
    if (std::exchange(state.canMute, canMute) != canMute) state.RegisterMute();
    state.Show();
    return state.Tell();
}

const std::string& BarCall::Problem() const { return m_state->told; }

void BarCall::SetWaiting(int waiting) {
    if (std::exchange(m_state->waiting, waiting) != waiting) m_state->Show();
}

void BarCall::ShowAgain() {
    m_state->isThere = false;
    m_state->Show();
}

} // namespace next
