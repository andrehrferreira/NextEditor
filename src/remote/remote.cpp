#include "remote/remote.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <chrono>
#include <cstdlib>
#endif

namespace next {
namespace {

/// The program is told by the editor before the channel gives up on the editor.
constexpr double kBeforeChannel = 5;
constexpr uint64_t kLongestGoodbye = 1000; // milliseconds

inline uint64_t NowMs() {
#ifdef _WIN32
    return GetTickCount64();
#else
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

std::string Line(const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); }
std::string Failure(const std::string& problem) { return Line({{"error", problem}}); }

/// Python finds the module of the editor, and the module finds this editor.
void PrepareScripts(const App& app) {
#ifdef _WIN32
    const std::wstring folder = std::filesystem::path(app.ProgramFile("python")).make_preferred().wstring();
    wchar_t before[32767] = {};
    GetEnvironmentVariableW(L"PYTHONPATH", before, static_cast<DWORD>(std::size(before)));
    if (const std::wstring_view known = before; !known.contains(folder)) SetEnvironmentVariableW(L"PYTHONPATH", (known.empty() ? folder : folder + L";" + before).c_str());
    SetEnvironmentVariableW(L"NEXTEDITOR", std::to_wstring(OwnId()).c_str());
    SetEnvironmentVariableW(L"NEXTEDITOR_SESSION", nullptr); // of the program that started this editor, if any
#else
    const std::string folder = PathText(app.ProgramFile("python"));
    const char* prev = std::getenv("PYTHONPATH");
    const std::string known = prev ? prev : "";
    if (!known.contains(folder)) {
        const std::string next = known.empty() ? folder : folder + ":" + known;
        ::setenv("PYTHONPATH", next.c_str(), 1);
    }
    ::setenv("NEXTEDITOR", std::to_string(OwnId()).c_str(), 1);
    ::unsetenv("NEXTEDITOR_SESSION");
#endif
}

} // namespace

struct Remote::Pending {
    std::shared_ptr<RemoteRequest> request;
    const RemoteOperation* operation = nullptr;
    RemoteCall call;
    double arrived = 0;
};

Remote::Remote() = default;
Remote::~Remote() = default;

void Remote::Open(App& app) {
    if (!m_channel.Open(EditorPipe(OwnId()), [&host = app.host] { host.Wake(); })) return app.Log(LogLevel::Warning, "Remote", "Windows did not open the channel, so scripts and agents cannot control this editor");
    PrepareScripts(app);
}

void Remote::Begin(const std::shared_ptr<RemoteRequest>& request) {
    if (!GetSettings().On("remote.enabled")) return request->Answer(Failure("The settings of the editor do not let other programs control it"));
    try {
        const Json message = Json::parse(request->text);
        const std::string name = message.at("method").get<std::string>();
        const auto operation = std::ranges::find(RemoteOperations(), name, &RemoteOperation::name);
        if (operation == RemoteOperations().end()) throw std::runtime_error("There is no operation " + name);
        auto pending = std::make_unique<Pending>();
        pending->request = request;
        pending->operation = &*operation;
        pending->call.parameters = message.value("parameters", Json::object());
        pending->call.client = message.value("client", "Script");
        pending->call.process = request->process;
        pending->call.conversation = message.value("conversation", "");
        pending->arrived = ImGui::GetTime();
        CheckParameters(*operation, pending->call.parameters);
        if (operation->effect != RemoteEffect::Reads) WriteLog("info", "Remote", pending->call.client + " asks for " + name);
        m_pending.push_back(std::move(pending));
    } catch (const std::exception& problem) {
        request->Answer(Failure(problem.what()));
    }
}

bool Remote::Advance(App& app, Pending& pending) {
    RemoteCall& call = pending.call;
    std::string answer;
    const bool wasClosing = m_isClosing;
    try {
        call.seconds = ImGui::GetTime() - pending.arrived;
        const std::optional<Json> result = pending.operation->run(app, call);
        ++call.frames;
        if (result) answer = Line({{"result", *result}});
        else if (call.seconds > GetSettings().Number("remote.patience")) answer = Failure(std::string(pending.operation->name) + " took too long. Look at the log");
    } catch (const std::exception& problem) {
        answer = Failure(problem.what());
    }
    if (m_isClosing && !wasClosing) m_closer = pending.request;
    if (answer.empty()) return false;
    if (call.cleanup) call.cleanup(app);
    pending.request->Answer(std::move(answer));
    m_leaving.push_back(pending.request);
    return true;
}

void Remote::EndFrame(App& app) {
    m_channel.SetPatience(GetSettings().Number("remote.patience") + kBeforeChannel);
    for (const std::shared_ptr<RemoteRequest>& request : m_channel.Take()) Begin(request);
    const bool isHeld = ImGui::IsAnyMouseDown();
    bool isWindowTaken = false;
    std::vector<std::unique_ptr<Pending>> waiting;
    for (std::unique_ptr<Pending>& pending : std::exchange(m_pending, {})) {
        const RemoteEffect effect = pending->operation->effect;
        const bool hasToWait = (effect == RemoteEffect::Changes && isHeld) || (effect == RemoteEffect::UsesWindow && std::exchange(isWindowTaken, true));
        if (hasToWait) pending->arrived = std::max(pending->arrived, ImGui::GetTime()); // its time has not begun
        if (hasToWait || !Advance(app, *pending)) waiting.push_back(std::move(pending));
    }
    m_pending = std::move(waiting);
    if (!m_pending.empty()) app.host.Wake();

    std::erase_if(m_leaving, [](const auto& request) { return request->IsSent(); });
    if (!m_isClosing) return;
    // The time begins when the one that asked has its answer, and not with the frame, which was long when it started the updater.
    if (!m_closeBy && !std::ranges::contains(m_pending, m_closer, &Pending::request)) m_closeBy = NowMs() + kLongestGoodbye;
    if ((m_leaving.empty() && m_pending.empty()) || (m_closeBy && NowMs() > m_closeBy)) app.host.CloseNow();
    app.host.Wake();
}

} // namespace next
