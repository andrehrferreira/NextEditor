#pragma once
#include "platform/later.h"
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace next {

/// A picture on the GPU, with mipmaps so that thumbnails stay clean.
struct Picture {
    void* view = nullptr;
    int width = 0;
    int height = 0;
};

/// Span of the title bar, in pixels from its left edge, that belongs to a control and must not drag the window.
struct CaptionSpan {
    float from = 0;
    float to = 0;
};

/// Where a window is when it is not maximized, in pixels over all the screens, and if it is maximized there.
struct WindowPlace {
    bool operator==(const WindowPlace&) const = default;

    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
    bool isMaximized = false;
};

/// Goes with WM_CLOSE when a program closes the window to open it again, as the updater does, so that it does not ask about the work.
inline constexpr unsigned kClosesToReopen = 1;

/// The window, the graphics device and the ImGui backends. The only file that knows Windows and Direct3D.
class Host {
public:
    struct Options {
        int width = 1720;
        int height = 1000;
        /// Runs without showing the window, for captures and checks.
        bool hidden = false;
        /// A hidden one makes the windows beside it too, which nobody sees either.
        bool hasWindows = false;
        /// 0 follows the scale of the monitor.
        float scale = 0;
        /// As SetPaced.
        bool isPaced = false;
    };

    Host();
    ~Host();
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;

    bool Open(const Options& options, const std::filesystem::path& icon);
    /// Runs until the window closes. Draws also while the window is being resized.
    void Run(const std::function<void()>& drawFrame);
    /// Closes the window, unless `asksFirst` or `mayClose` says that something has to be decided first. `asks` is false when the
    /// person said yes to the first one already, or when no person closes it.
    void RequestClose(bool asks = true);
    void CloseNow();
    /// Asked when a person closes the window. True when it asked the person about it, and the answer decides.
    std::function<bool()> asksFirst;
    /// Asked before the window closes, by whatever way. Empty when it always may.
    std::function<bool()> mayClose;
    /// It closes to open again, for a restart or a new build, so what can go on without a window does.
    bool reopens = false;
    /// Called when Windows shuts down, restarts or logs off. It has to write everything before it returns, because Windows may end
    /// the process right after that. The window closes then, without a question.
    std::function<void()> sessionEnds;
    /// Name in the task bar.
    void SetTitle(const std::string& title) const;

    /// ID3D11Device and ID3D11DeviceContext, for LiveTexture.
    void* Device() const;
    void* Context() const;
    /// HWND, for who has to ask Windows about it.
    void* Window() const;

    /// Loads on first use and keeps the picture. Returns nullptr when the file cannot be read.
    const Picture* Load(const std::filesystem::path& file);
    /// Forgets a picture whose file changed. Not after it was drawn in the same frame.
    void Forget(const std::filesystem::path& file);
    /// Saves the frame that is being drawn once it is complete.
    void CaptureTo(const std::filesystem::path& file) { CaptureTo(file, {}); }
    /// The same for a part of the window. Without a size it is the whole window.
    struct Region {
        int x = 0, y = 0, width = 0, height = 0;
    };
    void CaptureTo(const std::filesystem::path& file, Region region);
    /// The same, given as rows of RGBA instead of a file.
    using PictureTaker = std::function<void(const unsigned char* pixels, int width, int height, int rowBytes)>;
    void Capture(PictureTaker taker, Region region);

    /// The number of the card that everything is made on. It grows when Windows resets the card, as it does when a program
    /// hangs it. What was made on the card before is lost then, and whoever made it has to make it again.
    static uint32_t Card();
    /// Goes through the same without a reset, for the checks.
    void LoseCard();
    /// For the checks: uses a keyboard that Windows already has for this person, by its language, only in this window. False
    /// when it has none.
    bool UseKeyboard(unsigned long language) const;
    /// For the checks: Ctrl and the key at this place, with the messages that a real keyboard sends.
    void PressWithCtrl(unsigned long place) const;

    /// Shows the dialog of Windows that chooses a file, and goes on drawing. The path is empty when the person gives up.
    void PickFile(Later<std::filesystem::path>& result, const wchar_t* name, const wchar_t* pattern) const;
    /// The same for any number of files, with patterns such as "*.png;*.jpg". Empty when the person gives up.
    void PickFiles(Later<std::vector<std::filesystem::path>>& result, const wchar_t* name, const wchar_t* patterns) const;
    /// Where a new file goes, with a proposal, and asks before it takes the place of another. A hidden window takes the proposal,
    /// unless a file is there.
    void PickPlace(Later<std::filesystem::path>& result, const std::filesystem::path& proposed, const wchar_t* name, const wchar_t* pattern) const;
    /// For the checks: what a hidden window takes the next time instead of the proposal, also when a file is there. Empty gives up.
    void AnswerPlace(std::filesystem::path place);
    /// Files and folders dropped on the window from the Explorer since the last call.
    std::vector<std::filesystem::path> TakeDropped();

    /// The same for a folder.
    void PickFolder(Later<std::filesystem::path>& result) const;

    /// Shows a folder in the Explorer of Windows.
    void OpenFolder(const std::filesystem::path& folder) const;
    /// Moves a file or folder to the Recycle Bin. A check deletes it, to leave nothing in the bin of the person.
    /// Returns what went wrong, empty when nothing did.
    std::string MoveToBin(const std::filesystem::path& path) const;
    std::string GraphicsCard() const;

    void SetCaption(float height, std::vector<CaptionSpan> controls);
    void Minimize();
    void ToggleMaximize();
    bool IsMaximized() const;
    bool IsMinimized() const;
    bool IsHidden() const;
    /// Goes on drawing for a moment also when the window is minimized. Any thread can call it.
    void Wake() const;
    /// The same once, after this many seconds. A minimized window does nothing until then. Only for the thread of the window.
    void WakeIn(double seconds) const;
    /// A hidden window that nobody hurries draws at the pace of a monitor, and what another thread brings wakes it before that.
    void SetPaced(bool on);
    /// Puts the window on the screen or takes it away, before the next frame. It goes on drawing while nobody sees it.
    void Show(bool on);
    /// Puts a window that is not on the screen yet where it was another time. When that screen is gone, it takes only the size.
    void PutAt(WindowPlace place);
    /// Nothing while the window is minimized or is not on the screen yet.
    std::optional<WindowPlace> Place() const;
    /// If this window has the keyboard. A hidden one of a check always does.
    bool IsFocused() const;
    /// A person works in it now. Never so for a check, which has no window.
    bool IsInUse() const { return !IsHidden() && IsFocused(); }
    /// The button of the window blinks in the task bar until the person comes, when they work in another one.
    void CallPerson() const;
    float Scale() const;
    /// The same for a window that ImGui made, by its handle.
    void Maximize(void* window) const;
    bool IsMaximized(void* window) const;

private:
    struct State;
    std::unique_ptr<State> m_state;
};

} // namespace next
