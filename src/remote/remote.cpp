#include "remote/remote.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/places.h"
#include "platform/process.h"
#include "remote/operations.h"
#include "settings/settings.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <imgui.h>

namespace next {
namespace {

/// The program is told by the editor before the channel gives up on the editor.
constexpr double kBeforeChannel = 5;
constexpr std::chrono::milliseconds kLongestGoodbye{1000};

std::string Line(const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); }
std::string Failure(const std::string& problem) { return Line({{"error", problem}}); }

/// Python finds the module of the editor, and the module finds this editor.
void PrepareScripts(const App& app) {
    const std::u8string native = std::filesystem::path(app.ProgramFile("python")).make_preferred().u8string();
    const std::string folder(native.begin(), native.end()), before = Variable("PYTHONPATH");
    const char* const between = *kProgramEnding ? ";" : ":"; // as each system separates the folders of a list
    if (!before.contains(folder)) SetVariable("PYTHONPATH", before.empty() ? folder : folder + between + before);
    SetVariable("NEXTEDITOR", std::to_string(OwnId()));
    ForgetVariable("NEXTEDITOR_SESSION"); // of the program that started this editor, if any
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
    if (!m_channel.Open(EditorPipe(OwnId()), [&host = app.host] { host.Wake(); })) return app.Log(LogLevel::Warning, "Remote", *kProgramEnding ? "Windows did not open the channel, so scripts and agents cannot control this editor" : "The channel did not open, so scripts and agents cannot control this editor");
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
    if (!m_closeBy && !std::ranges::contains(m_pending, m_closer, &Pending::request)) m_closeBy = std::chrono::steady_clock::now() + kLongestGoodbye;
    if ((m_leaving.empty() && m_pending.empty()) || (m_closeBy && std::chrono::steady_clock::now() > *m_closeBy)) app.host.CloseNow();
    app.host.Wake();
}

} // namespace next
