#include "bar/run_bar.h"
#include "bar/bar_window.h"
#include "platform/crash_report.h"
#include "platform/files.h"
#include "platform/process.h"
#include "remote/channel.h"
#include "remote/host_link.h"
#include "settings/settings.h"
#include <algorithm>
#include <cstdlib>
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
constexpr double kZoomStep = 0.25;

double Now() { return static_cast<double>(GetTickCount64()) / 1000; }

/// Windows says it for a game, a film and a talk with slides.
bool IsScreenTaken() {
    QUERY_USER_NOTIFICATION_STATE state{};
    return SUCCEEDED(SHQueryUserNotificationState(&state)) && (state == QUNS_BUSY || state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE);
}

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
            FollowShow();
            const bool isAwake = m_window.IsShown() && (m_frames > 0 || GetTickCount64() < awakeUntil);
            if (isAwake) {
                if (!m_window.Frame(m_state, [this](const Json& act) { Do(act); })) return EXIT_FAILURE; // the host opens it again on the card of then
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
        m_window.Hide(); // the goodbye can take a moment
        m_link.Close();
        return code;
    }

    /// The process that a check ends with, 0 for a bar of the person.
    unsigned long Owner() const {
        const auto name = std::ranges::find(m_options.host, "--owner");
        if (!m_options.isHidden || name == m_options.host.end() || name + 1 == m_options.host.end()) return 0;
        return std::strtoul((name + 1)->c_str(), nullptr, 10);
    }

    void Take(const Json& json) {
        std::optional<BarState> state = BarStateFrom(json);
        if (!state) return;
        if (!m_hasState && m_isHideDue) state->isShown = false; // the person was faster than the host
        m_wantsShow = state->isShown && (m_wantsShow || !m_hasState || state->opens > m_state.opens);
        if (!state->isShown && m_window.IsShown()) m_window.Hide();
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

    void Do(const Json& act) {
        const std::string what = act.value("do", "");
        if (what == "hide") m_wantsShow = false, m_window.Hide();
        if (what == "zoom") Zoom(act.value("by", 0));
        if (!m_options.stateFile.empty()) {
            std::ofstream(fs::path(m_options.stateFile).concat(".did"), std::ios::app | std::ios::binary) << act.dump(-1, ' ', false, Json::error_handler_t::replace) << "\n";
            return;
        }
        const auto tell = [](const Json&, const std::string& problem) {
            if (!problem.empty()) WriteLog("warning", "Assistant", problem);
        };
        if (what == "hide") m_isHideDue = true;
        if (what == "open") {
            AllowSetForegroundWindow(act.value("process", 0UL)); // Windows lets only who was pressed bring another one to the front
            m_link.Ask("open_window", {{"process", act["process"]}, {"session", act["session"]}}, tell);
        }
        if (what == "say" || what == "confirm" || what == "cancel") {
            AllowSetForegroundWindow(ASFW_ANY); // the assistant may be asked to show any of the windows
            const bool isText = what == "say";
            m_link.Ask(what, {{isText ? "text" : "id", act[isText ? "text" : "id"]}}, [this](const Json&, const std::string& problem) {
                if (!problem.empty()) m_state.problem = problem, m_frames = kFramesOfChange;
            });
        }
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
            << Json{{"did", "picture"}, {"file", std::exchange(m_picture, "")}, {"width", m_window.Width()}, {"height", look.height}, {"text", look.smallestText}, {"contrast", look.lowestContrast}}.dump() << "\n";
    }

    const BarOptions& m_options;
    HANDLE m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr); // the threads of the link use it until the program ends
    BarWindow m_window;
    HostLink m_link;
    BarState m_state;
    bool m_hasState = false, m_wantsShow = false, m_isAsking = false;
    /// The person hid the bar and the host does not know it yet, because it was not there.
    bool m_isHideDue = false;
    int m_frames = 0, m_settings = -1, m_settingsOfHost = -1;
    long long m_version = 0;
    ULONGLONG m_asksAgain = 0;
    std::string m_text, m_picture;
};

} // namespace

int RunBar(const BarOptions& options) { return Bar(options).Run(); }

} // namespace next
