#if !defined(_WIN32)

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
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <format>
#include <fstream>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/file.h>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr int kFramesOfChange = 3;
constexpr unsigned long long kAfterMouse = 1000;
constexpr int kNextFrame = 30;
constexpr int kLooksForHost = 1000;
constexpr unsigned long long kJustCame = 700;
constexpr double kZoomStep = 0.25;

std::atomic<bool> g_stopBar = false;
void HandleBarSignal(int) { g_stopBar = true; }

unsigned long long NowMs() {
    return static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

double NowSeconds() {
    return static_cast<double>(NowMs()) / 1000.0;
}

class Bar {
public:
    explicit Bar(const BarOptions& options) : m_options(options), m_wake(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) {}
    ~Bar() {
        if (m_wake >= 0) ::close(m_wake);
        if (m_lockFd >= 0) ::close(m_lockFd);
    }

    int Run() {
        const std::string id = HostIdOf(m_options.store);
        if (m_options.stateFile.empty()) {
            const fs::path lockPath = m_options.store / ("bar-" + id + ".lock");
            std::error_code ec;
            fs::create_directories(m_options.store, ec);
            m_lockFd = ::open(lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
            if (m_lockFd >= 0 && ::flock(m_lockFd, LOCK_EX | LOCK_NB) != 0) {
                return bar_end::kIsAnother;
            }
        }
        if (!m_window.Open(m_options.root, m_options.isHidden, m_options.scale)) return EXIT_FAILURE;
        OpenCall();
        if (!m_options.stateFile.empty()) {
            ReadStateFile();
        } else {
            const int wakeFd = m_wake;
            m_link.Open({}, "", {.store = m_options.store, .forced = m_options.forced, .isHidden = m_options.isHidden, .options = m_options.host, .wakes = [wakeFd] {
                const uint64_t one = 1;
                if (wakeFd >= 0) (void)::write(wakeFd, &one, sizeof(one));
            }});
        }
        g_stopBar = false;
        std::signal(SIGTERM, HandleBarSignal);
        std::signal(SIGINT, HandleBarSignal);
        const unsigned long owner = Owner();
        unsigned long long awakeUntil = 0;
        for (;;) {
            if (g_stopBar) return Leave(bar_end::kNotWanted);
            if (owner && ::kill(static_cast<pid_t>(owner), 0) != 0) return Leave(bar_end::kNotWanted);
            for (const Json& act : m_window.TakeActs()) Do(act);
            if (!m_options.stateFile.empty()) ReadStateFile();
            GetSettings().Update(NowSeconds(), true);
            if (IsUnwanted()) return Leave(bar_end::kNotWanted);
            if (m_options.stateFile.empty()) FollowHost();
            GetSettings().Update(NowSeconds(), true);
            if (IsUnwanted()) return Leave(bar_end::kNotWanted);
            if (std::exchange(m_settings, GetSettings().Version()) != GetSettings().Version()) {
                m_window.Restyle();
                m_frames = kFramesOfChange;
            }
            if (m_window.ClosesToReopen()) return Leave(bar_end::kUpdate);
            FollowCall();
            FollowShow();
            if (!m_window.IsShown()) m_drawn.clear(), m_told.clear();
            const bool isAwake = m_window.IsShown() && (m_frames > 0 || NowMs() < awakeUntil);
            if (isAwake) {
                if (!m_window.Frame(m_state, [this](const Json& act) { Do(act); })) return EXIT_FAILURE;
                LookAtDrawn();
                if (m_frames > 0) {
                    --m_frames;
                    if (m_frames == 0) TakePicture();
                }
            }
            const int rest = (m_window.IsShown() && m_frames > 0) ? 0 : (isAwake ? kNextFrame : kLooksForHost);
            struct pollfd pfd{m_wake, POLLIN, 0};
            if (m_wake >= 0 && ::poll(&pfd, 1, rest) > 0) {
                uint64_t val = 0;
                (void)::read(m_wake, &val, sizeof(val));
                m_frames = kFramesOfChange;
                awakeUntil = NowMs() + kAfterMouse;
            }
        }
    }

private:
    bool IsUnwanted() const { return m_options.stateFile.empty() && (!GetSettings().On("host.enabled") || !GetSettings().On("assistant.enabled")); }

    int Leave(int code) {
        m_window.Hide();
        m_call.Close();
        m_link.Close();
        return code;
    }

    unsigned long Owner() const {
        const auto name = std::ranges::find(m_options.host, "--owner");
        if (!m_options.isHidden || name == m_options.host.end() || name + 1 == m_options.host.end()) return 0;
        return std::strtoul((name + 1)->c_str(), nullptr, 10);
    }

    void OpenCall() {
        BarCall::Check check;
        if (!m_options.stateFile.empty()) {
            const Json json = Json::parse(ReadFile(m_options.stateFile), nullptr, false);
            if (json.is_object()) check.taken = json.value("taken", std::vector<std::string>());
            check.note = [this](const Json& did) { WriteDown(did); };
        }
        m_call.Open(m_window.Handle(), (m_options.isHidden || check.note) ? &check : nullptr);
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
        if (!m_hasState && m_isHideDue) state->isShown = false;
        m_wantsShow = state->isShown && (m_wantsShow || !m_hasState || state->opens > m_state.opens);
        if (!state->isShown && m_window.IsShown()) m_window.Hide();
        if (state->problem.empty()) state->problem = m_call.Problem();
        m_state = std::move(*state);
        m_hasState = true;
        m_frames = kFramesOfChange;
    }

    void ReadStateFile() {
        const std::string text = ReadFile(m_options.stateFile);
        const Json json = Json::parse(text, nullptr, false);
        if (text == m_text || !json.is_object()) return;
        m_text = text;
        m_picture = json.value("picture", "");
        Take(json);
    }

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
        if (m_isAsking || m_link.Now() != HostLink::State::On || NowMs() < m_asksAgain) return;
        m_isAsking = true;
        m_link.Ask("bar_state", {{"after", m_version}}, [this](const Json& answer, const std::string& problem) {
            m_isAsking = false;
            const bool isAnswered = problem.empty() && answer.is_object();
            if (!isAnswered || std::exchange(m_settingsOfHost, answer.value("settings", 0)) != answer.value("settings", 0)) GetSettings().LookNow();
            if (!isAnswered) return void(m_asksAgain = NowMs() + kLooksForHost);
            m_version = answer.value("version", 0LL);
            Take(answer);
        });
        m_link.Follow();
    }

    void FollowShow() {
        if (!m_wantsShow || (!m_state.isAsked && !m_options.isHidden && IsScreenTaken())) return;
        m_wantsShow = false;
        m_frames = kFramesOfChange;
        m_window.Show(m_state.isAsked);
    }

    std::string Standing() const { return std::format("{}\n{}\n{}", m_state.question ? m_state.question->id : "", m_state.order ? m_state.order->id : "", m_state.problem.empty() ? "" : "problem"); }

    void LookAtDrawn() {
        if (std::string now = Standing(); m_drawn != now) m_drawn = std::move(now), m_drawnAt = NowMs();
        const std::string order = m_state.order ? m_state.order->id : "";
        const std::string seen = m_window.Look().isOrderWhole ? order : "";
        if (m_frames > 1 || seen == m_told) return;
        const std::string before = std::exchange(m_told, seen);
        if (!seen.empty()) Do({{"do", "order_shown"}, {"id", seen}, {"isWhole", true}});
        else if (before == order) Do({{"do", "order_shown"}, {"id", before}, {"isWhole", false}});
    }

    void Escape() {
        const bool stops = m_state.order && !m_state.order->needsConfirm && TakesPress(m_state.order->id);
        Do(stops ? Json{{"do", "cancel"}, {"id", m_state.order->id}} : Json{{"do", "hide"}});
    }

    bool TakesPress(const std::string& id) const {
        const bool isThere = (m_state.order && m_state.order->id == id) || (m_state.question && m_state.question->id == id);
        return isThere && m_drawn == Standing() && id != m_pressed && NowMs() >= m_drawnAt + kJustCame;
    }

    void Mute() {
        if (WordOfMicrophone(m_state).canMute) Do({{"do", "set_muted"}, {"isMuted", m_state.microphone != "muted"}});
    }

    void Do(const Json& act) {
        const std::string what = act.value("do", "");
        if (what == "mute") return Mute();
        if (what == "escape") return Escape();
        if (what == "icon_again") return m_call.ShowAgain();
        if (what == "call") return Do({{"do", m_window.IsShown() && (act.value("by", "") == "icon" || m_window.HasKeyboard()) ? "hide" : "show"}});
        if (what == "confirm" || what == "cancel" || what == "answer" || what == "later") {
            const std::string id = act.value("id", "");
            if (!TakesPress(id)) return;
            m_pressed = what == "later" ? "" : id;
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
        if (what == "show") m_isShowDue = true, m_isHideDue = false;
        if (what == "open") {
            m_link.Ask("open_window", {{"process", act["process"]}, {"session", act["session"]}}, tell);
        }
        if (what == "set_muted" || what == "get_voice_files" || what == "stop_voice_files" || what == "say" || what == "confirm" || what == "cancel" || what == "answer" || what == "later") {
            Json parameters = act;
            parameters.erase("do");
            m_link.Ask(what, std::move(parameters), [this](const Json&, const std::string& problem) {
                if (!problem.empty()) m_state.problem = problem, m_frames = kFramesOfChange, m_pressed.clear();
            });
        }
        if (what == "order_shown") m_link.Ask(what, {{"id", act["id"]}, {"isWhole", act["isWhole"]}}, [this](const Json&, const std::string& problem) {
            if (!problem.empty()) m_told.clear();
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
    int m_wake = -1;
    int m_lockFd = -1;
    BarWindow m_window;
    BarCall m_call;
    HostLink m_link;
    BarState m_state;
    bool m_hasState = false;
    bool m_wantsShow = false;
    bool m_isAsking = false;
    bool m_isHideDue = false;
    bool m_isShowDue = false;
    int m_frames = 0;
    int m_settings = -1;
    int m_settingsOfHost = -1;
    long long m_version = 0;
    unsigned long long m_asksAgain = 0;
    std::string m_text;
    std::string m_picture;
    std::string m_drawn;
    std::string m_told;
    std::string m_pressed;
    unsigned long long m_drawnAt = 0;
};

} // namespace

int RunBar(const BarOptions& options) { return Bar(options).Run(); }

} // namespace next

#endif
