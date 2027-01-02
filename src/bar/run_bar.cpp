#include "bar/run_bar.h"
#include "bar/bar_call.h"
#include "bar/bar_window.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/screen_taken.h"
#include "remote/channel.h"
#include "remote/host_link.h"
#include "settings/settings.h"
#include <algorithm>
#include <cstdlib>
#include <format>
#include <fstream>
#include <windows.h>

#include <shellapi.h>

namespace next {
namespace {

namespace fs = std::filesystem;

/// A frame can change the size of the bar, and the ones after it settle.
constexpr int kFramesOfChange = 3;
/// Milliseconds: a note under the mouse comes a moment after the mouse stops, and until then there are frames.
constexpr ULONGLONG kAfterMouse = 1000;
constexpr DWORD kNextFrame = 30, kLooksForHost = 1000;
/// Milliseconds in which a press was still meant for what was there before the order.
constexpr ULONGLONG kJustCame = 700;
constexpr double kZoomStep = 0.25;

double Now() { return static_cast<double>(GetTickCount64()) / 1000; }

class Bar {
public:
    explicit Bar(const BarOptions& options) : m_options(options) {}

    int Run() {
        const std::string id = HostIdOf(m_options.store);
        if (m_options.stateFile.empty()) {
            CreateMutexW(nullptr, TRUE, (kBarMutex + PathFrom(id).wstring()).c_str()); // Windows takes it back when the bar ends
            if (GetLastError() == ERROR_ALREADY_EXISTS) return bar_end::kIsAnother;
        }
        if (!m_window.Open(m_options.root, m_options.isHidden, m_options.scale)) return EXIT_FAILURE;
        OpenCall();
        std::vector<HANDLE> handles{m_wake};
        if (!m_options.stateFile.empty()) {
            handles.push_back(FindFirstChangeNotificationW(m_options.stateFile.parent_path().c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_FILE_NAME));
            if (handles.back() == INVALID_HANDLE_VALUE) return EXIT_FAILURE;
            ReadStateFile();
        } else {
            m_link.Open({}, "", {.store = m_options.store, .forced = m_options.forced, .isHidden = m_options.isHidden, .options = m_options.host, .wakes = [wake = m_wake] { SetEvent(wake); }});
        }
        const size_t owner = handles.size();
        if (const unsigned long process = Owner()) {
            handles.push_back(OpenProcess(SYNCHRONIZE, FALSE, process));
            if (!handles.back()) return Leave(bar_end::kNotWanted); // the check was over before the bar began
        }
        for (ULONGLONG awakeUntil = 0;;) {
            // Before the host and the settings: after this the bar can rest until the host says something, also with what was not told yet.
            for (const Json& act : m_window.TakeActs()) Do(act);
            GetSettings().Update(Now(), true);
            if (IsUnwanted()) return Leave(bar_end::kNotWanted); // before the link, which would start a host
            if (m_options.stateFile.empty()) FollowHost();
            GetSettings().Update(Now(), true);
            if (IsUnwanted()) return Leave(bar_end::kNotWanted);
            if (std::exchange(m_settings, GetSettings().Version()) != GetSettings().Version()) m_window.Restyle(), m_frames = kFramesOfChange;
            if (m_window.ClosesToReopen()) return Leave(bar_end::kUpdate);
            FollowCall();
            FollowShow();
            if (!m_window.IsShown()) m_drawn.clear(), m_told.clear(); // the host forgets the order too, and its time begins again
            const bool isAwake = m_window.IsShown() && (m_frames > 0 || GetTickCount64() < awakeUntil);
            if (isAwake) {
                if (!m_window.Frame(m_state, [this](const Json& act) { Do(act); })) return EXIT_FAILURE; // the host opens it again on the card of then
                LookAtDrawn();
                if (m_frames > 0) {
                    --m_frames;
                    if (m_frames == 0) TakePicture();
                }
            }
            const DWORD rest = m_window.IsShown() && m_frames > 0 ? 0 : isAwake ? kNextFrame : m_options.stateFile.empty() && !m_isAsking ? kLooksForHost : INFINITE;
            const DWORD woke = MsgWaitForMultipleObjectsEx(static_cast<DWORD>(handles.size()), handles.data(), rest, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (woke == WAIT_OBJECT_0 + 1 && owner == 2) FindNextChangeNotification(handles[1]), ReadStateFile();
            else if (woke == WAIT_OBJECT_0 + owner && handles.size() > owner) return Leave(bar_end::kNotWanted); // the check is over
            for (MSG message; PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE);) {
                if (message.message == WM_QUIT) return Leave(bar_end::kNotWanted);
                TranslateMessage(&message);
                DispatchMessageW(&message);
                m_frames = kFramesOfChange, awakeUntil = GetTickCount64() + kAfterMouse;
            }
        }
    }

private:
    bool IsUnwanted() const { return m_options.stateFile.empty() && (!GetSettings().On("host.enabled") || !GetSettings().On("assistant.enabled")); }

    int Leave(int code) {
        m_window.Hide(), m_call.Close(); // the goodbye can take a moment
        m_link.Close();
        return code;
    }

    /// The process that a check ends with, 0 for a bar of the person.
    unsigned long Owner() const {
        const auto name = std::ranges::find(m_options.host, "--owner");
        if (!m_options.isHidden || name == m_options.host.end() || name + 1 == m_options.host.end()) return 0;
        return std::strtoul((name + 1)->c_str(), nullptr, 10);
    }

    /// The keys and the icon. In a check they are only written down, and it presses with a message to the window.
    void OpenCall() {
        BarCall::Check check;
        if (!m_options.stateFile.empty()) {
            const Json json = Json::parse(ReadFile(m_options.stateFile), nullptr, false);
            if (json.is_object()) check.taken = json.value("taken", std::vector<std::string>());
            check.note = [this](const Json& did) { WriteDown(did); };
        }
        m_call.Open(m_window.Handle(), m_options.isHidden || check.note ? &check : nullptr);
    }

    void FollowCall() {
        const std::string before = m_call.Problem();
        const MicrophoneWord word = m_state.microphone == "none" ? MicrophoneWord() : WordOfMicrophone(m_state);
        bool isNew = m_call.SetKeys(GetSettings().Text("assistant.shortcut"));
        isNew |= m_call.SetMicrophone(word.text, word.tint, word.canMute);
        if (isNew) {
            if (m_state.problem == before) m_state.problem = m_call.Problem(), m_frames = kFramesOfChange;
            if (!m_call.Problem().empty()) WriteLog("warning", "Assistant", m_call.Problem());
        }
        m_call.SetWaiting(m_state.waiting);
    }

    void WriteDown(const Json& did) const {
        std::ofstream(fs::path(m_options.stateFile).concat(".did"), std::ios::app | std::ios::binary) << did.dump(-1, ' ', false, Json::error_handler_t::replace) << "\n";
    }

    void Take(const Json& json) {
        std::optional<BarState> state = BarStateFrom(json);
        if (!state) return;
        if (!m_hasState && m_isHideDue) state->isShown = false; // the person was faster than the host
        m_wantsShow = state->isShown && (m_wantsShow || !m_hasState || state->opens > m_state.opens);
        if (!state->isShown && m_window.IsShown()) m_window.Hide();
        if (state->problem.empty()) state->problem = m_call.Problem();
        m_state = std::move(*state), m_hasState = true, m_frames = kFramesOfChange;
    }

    void ReadStateFile() {
        const std::string text = ReadFile(m_options.stateFile);
        const Json json = Json::parse(text, nullptr, false);
        if (text == m_text || !json.is_object()) return; // half of a file is read again when the rest is there
        m_text = text, m_picture = json.value("picture", "");
        Take(json);
    }

    /// One question waits in the host until something changes. When the host ends, the link starts it again.
    void FollowHost() {
        m_link.Follow();
        if (m_isHideDue && m_link.Now() == HostLink::State::On) {
            m_isHideDue = false;
            m_link.Ask("hide_bar", Json::object(), [this](const Json&, const std::string& problem) { m_isHideDue |= !problem.empty() && !m_window.IsShown(); });
        }
        if (m_isShowDue && m_link.Now() == HostLink::State::On) {
            m_isShowDue = false;
            m_link.Ask("show_bar", Json::object(), [this](const Json&, const std::string& problem) { m_isShowDue |= !problem.empty() && !m_window.IsShown(); });
        }
        if (m_isAsking || m_link.Now() != HostLink::State::On || GetTickCount64() < m_asksAgain) return;
        m_isAsking = true;
        m_link.Ask("bar_state", {{"after", m_version}}, [this](const Json& answer, const std::string& problem) {
            m_isAsking = false;
            const bool isAnswered = problem.empty() && answer.is_object();
            // The host saw a change of the settings, or ended because of one. Nothing else wakes the bar for it.
            if (!isAnswered || std::exchange(m_settingsOfHost, answer.value("settings", 0)) != answer.value("settings", 0)) GetSettings().LookNow();
            if (!isAnswered) return void(m_asksAgain = GetTickCount64() + kLooksForHost);
            m_version = answer.value("version", 0LL);
            Take(answer);
        });
        m_link.Follow();
    }

    void FollowShow() {
        if (!m_wantsShow || (!m_state.isAsked && !m_options.isHidden && IsScreenTaken())) return;
        m_wantsShow = false, m_frames = kFramesOfChange;
        m_window.Show(m_state.isAsked);
    }

    /// What stands above the projects. When a part of it comes or goes, the others move under the mouse.
    std::string Standing() const { return std::format("{}\n{}\n{}", m_state.question ? m_state.question->id : "", m_state.order ? m_state.order->id : "", m_state.problem.empty() ? "" : "problem"); }

    /// The time of an order that goes by itself runs only while the person sees all of it.
    void LookAtDrawn() {
        if (std::string now = Standing(); m_drawn != now) m_drawn = std::move(now), m_drawnAt = GetTickCount64();
        const std::string order = m_state.order ? m_state.order->id : "", seen = m_window.Look().isOrderWhole ? order : "";
        if (m_frames > 1 || seen == m_told) return; // the window can still get another size
        const std::string before = std::exchange(m_told, seen);
        if (!seen.empty()) Do({{"do", "order_shown"}, {"id", seen}, {"isWhole", true}});
        else if (before == order) Do({{"do", "order_shown"}, {"id", before}, {"isWhole", false}});
    }

    /// Esc stops the order that goes by itself, and else hides the bar.
    void Escape() {
        const bool stops = m_state.order && !m_state.order->needsConfirm && TakesPress(m_state.order->id);
        Do(stops ? Json{{"do", "cancel"}, {"id", m_state.order->id}} : Json{{"do", "hide"}});
    }

    /// Not in the first moment, and only once.
    bool TakesPress(const std::string& id) const {
        const bool isThere = (m_state.order && m_state.order->id == id) || (m_state.question && m_state.question->id == id);
        return isThere && m_drawn == Standing() && id != m_pressed && GetTickCount64() >= m_drawnAt + kJustCame;
    }

    /// A press on the dot, or the keys. They can still come when there is nothing to mute.
    void Mute() {
        if (WordOfMicrophone(m_state).canMute) Do({{"do", "set_muted"}, {"isMuted", m_state.microphone != "muted"}});
    }

    void Do(const Json& act) {
        const std::string what = act.value("do", "");
        if (what == "mute") return Mute();
        if (what == "escape") return Escape();
        if (what == "icon_again") return m_call.ShowAgain();
        // The keys bring the keyboard to a bar that is there without it. A press on the icon took the keyboard away already.
        if (what == "call") return Do({{"do", m_window.IsShown() && (act.value("by", "") == "icon" || m_window.HasKeyboard()) ? "hide" : "show"}});
        if (what == "confirm" || what == "cancel" || what == "answer" || what == "later") {
            const std::string id = act.value("id", "");
            if (!TakesPress(id)) return;
            m_pressed = what == "later" ? "" : id; // the same question comes back later
        }
        if (what == "hide") m_wantsShow = false, m_window.Hide();
        if (what == "zoom") Zoom(act.value("by", 0));
        if (!m_options.stateFile.empty()) {
            WriteDown(act);
            return;
        }
        const auto tell = [](const Json&, const std::string& problem) {
            if (!problem.empty()) WriteLog("warning", "Assistant", problem);
        };
        if (what == "hide") m_isHideDue = true, m_isShowDue = false;
        if (what == "show") m_isShowDue = true, m_isHideDue = false; // it comes with all that is on it now
        if (what == "open") {
            AllowSetForegroundWindow(act.value("process", 0UL)); // Windows lets only who was pressed bring another one to the front
            m_link.Ask("open_window", {{"process", act["process"]}, {"session", act["session"]}}, tell);
        }
        if (what == "set_muted" || what == "get_voice_files" || what == "stop_voice_files" || what == "say" || what == "confirm" || what == "cancel" || what == "answer" || what == "later") {
            AllowSetForegroundWindow(ASFW_ANY); // the assistant may be asked to show any of the windows
            Json parameters = act;
            parameters.erase("do");
            m_link.Ask(what, std::move(parameters), [this](const Json&, const std::string& problem) {
                if (!problem.empty()) m_state.problem = problem, m_frames = kFramesOfChange, m_pressed.clear();
            });
        }
        if (what == "order_shown") m_link.Ask(what, {{"id", act["id"]}, {"isWhole", act["isWhole"]}}, [this](const Json&, const std::string& problem) {
            if (!problem.empty()) m_told.clear(); // the next frame tells it again
        });
    }

    static void Zoom(int by) {
        Settings& settings = GetSettings();
        const double zoom = std::clamp(settings.Number("assistant.zoom") + by * kZoomStep, 1.0, 3.0);
        settings.Of(SettingLayer::Editor)["assistant.zoom"] = zoom;
    }

    void TakePicture() {
        if (m_picture.empty()) return;
        const fs::path file = PathFrom(m_picture);
        const BarLook& look = m_window.Look();
        if (!m_window.Picture(file)) return;
        std::ofstream(fs::path(m_options.stateFile).concat(".did"), std::ios::app | std::ios::binary)
            << Json{{"did", "picture"}, {"file", std::exchange(m_picture, "")}, {"width", m_window.Width()}, {"height", look.height}, {"text", look.smallestText}, {"contrast", look.lowestContrast}, {"microphone", {look.holeFrom, look.holeEnd}}}.dump() << "\n";
    }

    const BarOptions& m_options;
    HANDLE m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr); // the threads of the link use it until the program ends
    BarWindow m_window;
    BarCall m_call; // after the window, which it uses
    HostLink m_link;
    BarState m_state;
    bool m_hasState = false, m_wantsShow = false, m_isAsking = false;
    /// The person hid the bar and the host does not know it yet, because it was not there.
    bool m_isHideDue = false;
    /// The person called it, and the host has to say what is on it.
    bool m_isShowDue = false;
    int m_frames = 0, m_settings = -1, m_settingsOfHost = -1;
    long long m_version = 0;
    ULONGLONG m_asksAgain = 0;
    std::string m_text, m_picture;
    /// What the last frame had, and since when.
    std::string m_drawn;
    /// The order that the host knows to be on the screen.
    std::string m_told;
    /// The order or the question that got its press already.
    std::string m_pressed;
    ULONGLONG m_drawnAt = 0;
};

} // namespace

int RunBar(const BarOptions& options) { return Bar(options).Run(); }

} // namespace next
