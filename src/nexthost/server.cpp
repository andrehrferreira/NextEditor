#include "nexthost/server.h"
#include "agent/claude_link.h"
#include "nexthost/places.h"
#include "nexthost/sign_in.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/screen_taken.h"
#include "settings/settings.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <cstdint>
#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>
#endif

namespace next {
namespace {

constexpr unsigned long kLongestRest = 1000; // milliseconds
/// Seconds that an operation may wait before it is told that it took too long, and what the channel gives on top of it.
constexpr double kPatience = 600, kBeforeChannel = 5;
/// Seconds that a window has for an answer.
constexpr double kWindowPatience = 30;
constexpr double kLongestGoodbye = 1;
/// Seconds that a newer build waits for what is being done.
constexpr double kLongestLeave = 120;
constexpr double kBetweenWrites = 1;
constexpr int64_t kKeptEvents = 3600; // seconds
constexpr size_t kMostEvents = 2000;
constexpr uintmax_t kLongestLog = 1 << 20;
constexpr const char *kState = "state.json", *kLog = "log.txt", *kOldLog = "log.old.txt";

std::string Line(const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); }
std::string Failure(const std::string& problem) { return Line({{"error", problem}}); }

/// The members of an event that are a text, with their names.
template <typename Event>
auto TextsOf(Event& event) {
    return std::array{std::pair{"folder", &event.folder}, std::pair{"project", &event.project}, std::pair{"session", &event.session}, std::pair{"title", &event.title}, std::pair{"text", &event.text}};
}

Json ToJson(const HostEvent& event) {
    Json json = {{"number", event.number}, {"time", event.time}, {"kind", event.kind}};
    for (const auto& [name, value] : TextsOf(event))
        if (!value->empty()) json[name] = *value;
    for (const auto& [name, value] : event.more.items()) json[name] = value;
    return json;
}

HostEvent EventFrom(Json json) {
    HostEvent event;
    event.number = json.at("number").get<long long>(), event.time = json.at("time").get<int64_t>(), event.kind = json.at("kind").get<std::string>();
    for (const auto& [name, value] : TextsOf(event)) *value = json.value(name, ""), json.erase(name);
    for (const char* name : {"number", "time", "kind"}) json.erase(name);
    event.more = std::move(json);
    return event;
}

} // namespace

struct HostServer::Pending {
    std::shared_ptr<RemoteRequest> request;
    const HostOperation* operation = nullptr;
    HostCall call;
    double arrived = 0;
};

HostServer::HostServer(Options options, std::string build)
    : m_options(std::move(options)), m_build(std::move(build)), m_folder(m_options.store / nexthost::kFolder),
#ifdef _WIN32
      m_wake(CreateEventW(nullptr, FALSE, FALSE, nullptr)),
#else
      m_wake(reinterpret_cast<void*>(static_cast<intptr_t>(::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC) + 1))),
#endif
      m_roles(m_options.editor, m_options.owner != 0), m_windows([this](HostEvent event) { Publish(std::move(event)); }) {
#ifdef _WIN32
    if (m_options.owner) m_owner = OpenProcess(SYNCHRONIZE, FALSE, m_options.owner);
#else
    if (m_options.owner) m_owner = reinterpret_cast<void*>(static_cast<intptr_t>(m_options.owner));
#endif
}

HostServer::~HostServer() {
#ifdef _WIN32
    CloseHandle(m_wake);
    if (m_owner) CloseHandle(m_owner);
#else
    const int efd = static_cast<int>(reinterpret_cast<intptr_t>(m_wake)) - 1;
    if (efd >= 0) ::close(efd);
#endif
}

// ─── What the parts use ─────────────────────────────────────────────────────

void HostServer::Publish(HostEvent event) {
    event.number = ++m_lastEvent, event.time = Now();
    m_events.push_back(std::move(event));
    while (m_events.size() > kMostEvents || m_events.front().time < Now() - kKeptEvents) m_events.pop_front();
    m_hasChanged = true;
}

void HostServer::AskWindow(unsigned long process, std::string method, Json parameters, std::function<void(Json answer, std::string problem)> reply) {
    const std::string line = Line({{"method", std::move(method)}, {"client", "Host"}, {"parameters", std::move(parameters)}});
    std::thread([this, process, line, reply = std::move(reply)] {
        const PipeAnswer said = AskPipe(EditorPipe(process), line, kWindowPatience);
        const Json answer = said.line ? Json::parse(*said.line, nullptr, false) : Json();
        Json result;
        std::string problem;
        if (!answer.is_object()) problem = said.process ? "That window did not answer in time" : "That window is closed";
        else if (!answer.contains("result")) problem = answer.value("error", "That window gave no reason");
        else result = answer["result"];
        {
            const std::scoped_lock lock(m_mutex);
            m_replies.emplace_back([reply, result = std::move(result), problem = std::move(problem)] { reply(result, problem); });
        }
        Wake();
    }).detach();
}

double HostServer::Setting(std::string_view name) const {
    const SettingValue& value = GetSettings().Value(name);
    if (const bool* isOn = std::get_if<bool>(&value)) return *isOn;
    if (const double* number = std::get_if<double>(&value)) return *number;
    throw std::logic_error(std::string(name) + " is a text");
}

std::string HostServer::SettingText(std::string_view name) const { return GetSettings().Text(name); }

void HostServer::Log(LogLevel level, std::string_view part, const std::string& text) {
    constexpr const char* kLevels[] = {"", "WARNING ", "ERROR "};
    const std::filesystem::path file = m_folder / kLog;
    std::error_code problem;
    if (const uintmax_t size = std::filesystem::file_size(file, problem); !problem && size > kLongestLog) std::filesystem::rename(file, m_folder / kOldLog, problem);
    if (std::ofstream stream(file, std::ios::binary | std::ios::app); stream)
        stream << std::format("{:%Y-%m-%d %H:%M:%S} {}{}: {}\n", std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()), kLevels[static_cast<int>(level)], part, text);
}

void HostServer::Wake() {
#ifdef _WIN32
    SetEvent(m_wake);
#else
    const int efd = static_cast<int>(reinterpret_cast<intptr_t>(m_wake)) - 1;
    const uint64_t one = 1;
    if (efd >= 0) (void)::write(efd, &one, sizeof(one));
#endif
}

// ─── The parts ──────────────────────────────────────────────────────────────

template <typename Work>
void HostServer::InPart(Part& part, Work work) {
    try {
        work(*part.part);
    } catch (const std::exception& wrong) {
        // Said once, because an Update that fails does it every second.
        if (std::exchange(part.problem, wrong.what()) != wrong.what()) Log(LogLevel::Error, part.name, wrong.what());
    }
}

void HostServer::OpenParts() {
    m_operations = Operations();
    std::vector<const HostPartEntry*> entries = HostPartEntry::All();
    std::ranges::sort(entries, {}, [](const HostPartEntry* entry) { return std::string_view(entry->name); });
    for (const HostPartEntry* entry : entries) {
        Part& part = m_parts.emplace_back(entry->name, entry->make(), "");
        for (HostOperation& operation : part.part->Operations()) {
            const bool isTaken = std::ranges::any_of(m_operations, [&](const HostOperation& each) { return std::string_view(each.name) == operation.name; });
            if (isTaken) Log(LogLevel::Error, entry->name, std::string("There are two operations with the name ") + operation.name);
            else m_operations.push_back(std::move(operation));
        }
        InPart(part, [&](HostPart& each) { each.Open(*this); });
    }
}

void HostServer::Deliver() {
    while (m_delivered < m_lastEvent) {
        const auto next = std::ranges::find_if(m_events, [&](const HostEvent& event) { return event.number > m_delivered; });
        if (next == m_events.end()) break;
        const auto event = std::make_unique<const HostEvent>(*next); // a copy: a part may publish another one, which lets the oldest go
        m_delivered = event->number;
        for (Part& part : m_parts) InPart(part, [&](HostPart& each) { each.TakeEvent(*this, *event); });
    }
    m_delivered = m_lastEvent;
}

// ─── The requests ───────────────────────────────────────────────────────────

void HostServer::Begin(const std::shared_ptr<RemoteRequest>& request) {
    try {
        const Json message = Json::parse(request->text);
        const std::string name = message.at("method").get<std::string>();
        auto pending = std::make_unique<Pending>();
        HostCall& call = pending->call;
        call.parameters = message.value("parameters", Json::object());
        call.client = message.value("client", "Script");
        if (const auto from = message.find("from"); from != message.end() && from->is_object()) call.from = {from->value("folder", ""), from->value("session", "")};
        call.process = request->process;
        // The program of a check stands for any of them, and for windows that it makes up.
        if (const auto as = message.find("as"); as != message.end() && m_options.owner && request->process == m_options.owner) {
            call.process = as->value("process", request->process);
            const std::string role = as->value("role", "agent");
            for (const HostRole each : {HostRole::Window, HostRole::Bar, HostRole::Assistant, HostRole::Agent})
                if (role == NameOf(each)) call.role = each;
        } else {
            call.role = m_roles.RoleOf(request->process);
        }
        const auto operation = std::ranges::find_if(m_operations, [&](const HostOperation& each) { return name == each.name; });
        if (operation == m_operations.end()) throw std::runtime_error("There is no operation " + name);
        if (!Has(operation->roles, call.role)) throw std::runtime_error(std::format("This program may not ask for {}. The host takes it for: {}", name, NameOf(call.role)));
        if (m_leavesSince && operation->effect != RemoteEffect::Reads) throw std::runtime_error("The host is giving its place to a newer build. Ask again in a moment");
        CheckParameters(operation->name, operation->parameters, operation->required, call.parameters);
        if (operation->effect != RemoteEffect::Reads) Log(LogLevel::Info, "Host", std::format("{} from {} {}", operation->name, NameOf(call.role), call.process));
        pending->request = request, pending->operation = &*operation, pending->arrived = SteadySeconds();
        m_pending.push_back(std::move(pending));
    } catch (const std::exception& problem) {
        request->Answer(Failure(problem.what()));
    }
}

bool HostServer::Advance(Pending& pending) {
    HostCall& call = pending.call;
    std::string answer;
    try {
        call.seconds = SteadySeconds() - pending.arrived;
        if (const std::optional<Json> result = pending.operation->run(*this, call)) answer = Line({{"result", *result}});
        else if (call.seconds > kPatience) answer = Failure(std::string(pending.operation->name) + " took too long");
    } catch (const std::exception& problem) {
        answer = Failure(problem.what());
        // Without the reason, which may have a part of what was asked in it.
        if (pending.operation->effect != RemoteEffect::Reads) Log(LogLevel::Warning, "Host", std::string(pending.operation->name) + " was refused or failed");
    }
    if (answer.empty()) return false;
    if (call.cleanup) call.cleanup(*this);
    pending.request->Answer(std::move(answer));
    m_leaving.push_back(pending.request);
    return true;
}

void HostServer::TakeReplies() {
    std::vector<std::function<void()>> replies;
    {
        const std::scoped_lock lock(m_mutex);
        replies.swap(m_replies);
    }
    for (const std::function<void()>& reply : replies) {
        try {
            reply();
        } catch (const std::exception&) {
            Log(LogLevel::Error, "Host", "The answer of a window was not understood");
        }
    }
}

std::vector<std::string> HostServer::EditorArguments() const {
    std::vector<std::string> arguments = {"--settings", PathText(m_options.store)};
    for (const std::string& value : m_options.forced) arguments.insert(arguments.end(), {"--set", value});
    if (m_options.isHidden) arguments.emplace_back("--hidden");
    if (m_options.owner) arguments.insert(arguments.end(), {"--host", std::format("--owner {} --idle {}", m_options.owner, m_options.idle)});
    return arguments;
}

// Without a stand-in a check would use the login of the person.
std::filesystem::path HostServer::Claude() const { return m_options.isHidden || m_options.owner ? m_options.claude : ClaudeLink::Find(); }
ForgePrograms HostServer::Forge() const { return {(m_options.isHidden || m_options.owner) && m_options.forge.empty(), m_options.forge}; }
// Without them a check would go to the network of the person.
TeamPrograms HostServer::Team() const { return m_options.isHidden || m_options.owner ? m_options.team : TeamPrograms{OwnProgram().parent_path() / nexthost::kLinkProgram, {}}; }
// Without them a check would open the microphone of the person.
VoicePrograms HostServer::Voice() const {
    VoicePrograms voice = m_options.isHidden || m_options.owner ? m_options.voice : VoicePrograms{OwnProgram().parent_path() / nexthost::kVoiceProgram};
    voice.files = m_options.store / "voice", voice.isCheck = m_options.isHidden || m_options.owner;
    return voice;
}
bool HostServer::IsScreenTaken() const {
    std::error_code failed;
    return m_options.isHidden || m_options.owner ? !m_options.voice.screen.empty() && std::filesystem::exists(m_options.voice.screen, failed) : next::IsScreenTaken();
}

// ─── The life ───────────────────────────────────────────────────────────────

bool HostServer::IsNeeded() const {
    if (!m_windows.All().empty() || m_windows.HasOther(HostRole::Bar)) return true;
    return std::ranges::any_of(m_parts, [](const Part& part) { return part.part->IsBusy() || part.part->IsNeeded(); });
}

bool HostServer::CanLeave() const {
    if (!m_leavesSince || m_windows.All().empty()) return false; // a window starts the new one, so without any this one stays
    if (SteadySeconds() - m_leavesSince > kLongestLeave) return true;
    return std::ranges::none_of(m_parts, [](const Part& part) { return part.part->IsBusy(); }) && std::ranges::none_of(m_pending, [](const auto& pending) { return pending->operation->effect != RemoteEffect::Reads; });
}

void HostServer::FollowSignIn() {
    const Settings& settings = GetSettings();
    const bool isCheck = m_options.owner || m_options.isHidden;
    if (isCheck && m_options.signIn.empty()) return; // a check changes nothing of Windows
    const bool stays = std::ranges::any_of(m_parts, [](const Part& part) { return part.part->IsNeeded(); });
    const bool isSame = std::exchange(m_settingsVersion, settings.Version()) == settings.Version();
    if (std::exchange(m_staysForPart, stays) == stays && isSame) return;
    const auto isOn = [&](const char* name) { return settings.Find(name) && settings.On(name); };
    const bool starts = isOn("host.enabled") && ((isOn("assistant.enabled") && isOn("host.with-windows")) || stays);
    const std::vector<std::string> arguments = {"--store", PathText(m_options.store), "--editor", PathText(m_options.editor)};
    const std::string wrong = isCheck ? StartWithWindows(starts, OwnProgram(), arguments, m_options.signIn) : StartWithWindows(starts, OwnProgram(), arguments);
    if (!wrong.empty()) Log(LogLevel::Warning, "Host", "Windows did not take the start at the sign-in: " + wrong);
}

void HostServer::Turn() {
    GetSettings().Update(SteadySeconds(), true);
    FollowSignIn();
    for (const std::shared_ptr<RemoteRequest>& request : m_channel.Take()) Begin(request);
    TakeReplies();
    m_windows.LookAtEnded();
    m_roles.LookAtEnded();
    for (Part& part : m_parts) InPart(part, [&](HostPart& each) { each.Update(*this); });
    for (long long seen = -1; seen != m_lastEvent;) { // an event can be what another request waits for
        seen = m_lastEvent;
        for (std::unique_ptr<Pending>& pending : std::exchange(m_pending, {}))
            if (!Advance(*pending)) m_pending.push_back(std::move(pending));
        Deliver();
    }
    std::erase_if(m_leaving, [](const auto& request) { return request->IsSent(); });
    if (m_hasChanged && SteadySeconds() - m_written > kBetweenWrites) Write();
}

void HostServer::Rest() {
#ifdef _WIN32
    std::vector<HANDLE> handles{m_wake};
    if (m_owner) handles.push_back(m_owner);
    std::ranges::copy(m_windows.Handles(), std::back_inserter(handles));
    WaitForMultipleObjects(std::min<DWORD>(static_cast<DWORD>(handles.size()), MAXIMUM_WAIT_OBJECTS), handles.data(), FALSE, kLongestRest);
#else
    const int efd = static_cast<int>(reinterpret_cast<intptr_t>(m_wake)) - 1;
    if (efd >= 0) {
        struct pollfd pfd{efd, POLLIN, 0};
        if (::poll(&pfd, 1, static_cast<int>(kLongestRest)) > 0) {
            uint64_t val = 0;
            (void)::read(efd, &val, sizeof(val));
        }
    } else {
        std::this_thread::sleep_for(std::chrono::milliseconds(kLongestRest));
    }
#endif
}

bool HostServer::Run() {
    if (!m_channel.Open(HostPipe(HostIdOf(m_options.store)), [this] { Wake(); })) return false;
    m_channel.SetPatience(kPatience + kBeforeChannel);
    WriteWhole(m_folder / nexthost::kRunning, Line({{"process", OwnId()}, {"build", m_build}}) + "\n");
    Read();
    Log(LogLevel::Info, "Host", std::format("Started, build {}, process {}", m_build, OwnId()));
    OpenParts();
#ifdef _WIN32
    const auto isOver = [&] { return m_options.owner && (!m_owner || WaitForSingleObject(m_owner, 0) != WAIT_TIMEOUT); }; // without a handle it ended before this began
#else
    const auto isOver = [&] { return m_options.owner && ::kill(static_cast<pid_t>(m_options.owner), 0) != 0; };
#endif
    for (m_neededAt = SteadySeconds();; Rest()) {
        Turn();
        if (IsNeeded()) m_neededAt = SteadySeconds(); // before the look at the time, which goes on while the computer sleeps
        if (m_windows.All().empty()) m_leavesSince = 0;
        if (isOver() || CanLeave() || SteadySeconds() - m_neededAt >= m_options.idle || !GetSettings().On("host.enabled")) break;
    }
    FollowSignIn();
    for (Part& part : m_parts) InPart(part, [&](HostPart& each) { each.Close(*this); });
    for (const std::unique_ptr<Pending>& pending : m_pending) pending->request->Answer(Failure("The host is closing")), m_leaving.push_back(pending->request);
    for (const double giveUp = SteadySeconds() + kLongestGoodbye; !m_leaving.empty() && SteadySeconds() < giveUp; std::this_thread::sleep_for(std::chrono::milliseconds(1))) std::erase_if(m_leaving, [](const auto& request) { return request->IsSent(); });
    Write();
    std::error_code problem;
    std::filesystem::remove(m_folder / nexthost::kRunning, problem);
    Log(LogLevel::Info, "Host", "Ended");
    return true;
}

// ─── The file ───────────────────────────────────────────────────────────────

void HostServer::Read() {
    const std::string text = ReadFile(m_folder / kState);
    if (text.empty()) return;
    try {
        const Json state = Json::parse(text);
        for (const Json& event : state.at("events"))
            if (HostEvent each = EventFrom(event); each.time > Now() - kKeptEvents) m_events.push_back(std::move(each));
        m_delivered = m_lastEvent = state.at("last").get<long long>();
        m_windows.Restore(state.at("windows"), [this](unsigned long process) { return m_roles.RoleOf(process) == HostRole::Window; });
    } catch (const std::exception&) {
        Log(LogLevel::Warning, "Host", "What was kept cannot be read, so it starts without it");
    }
}

void HostServer::Write() {
    m_hasChanged = false, m_written = SteadySeconds();
    Json events = Json::array();
    for (const HostEvent& event : m_events) events.push_back(ToJson(event));
    const std::string problem = WriteWhole(m_folder / kState, Line({{"last", m_lastEvent}, {"windows", m_windows.Saved()}, {"events", std::move(events)}}) + "\n");
    if (!problem.empty()) Log(LogLevel::Error, "Host", "What it knows could not be written: " + problem);
}

Json HostServer::Status() const {
    Json status = {{"protocol", nexthost::kProtocol}, {"build", m_build}, {"process", OwnId()}, {"windows", m_windows.All().size()}};
    for (const Part& part : m_parts) part.part->Describe(status);
    return status;
}

std::optional<Json> HostServer::Events(HostCall& call) const {
    constexpr double kLongest = 60, kUsual = 30;
    if (!call.notes.contains("after")) call.notes["after"] = call.Get<long long>("after", m_lastEvent);
    const long long after = call.notes["after"].get<long long>();
    Json events = Json::array();
    for (const HostEvent& event : m_events)
        if (event.number > after) events.push_back(ToJson(event));
    // A number that was never given is of another life of the host, so who asks starts again from the last one.
    if (events.empty() && after <= m_lastEvent && call.seconds < std::min(kLongest, call.Get<double>("seconds", kUsual))) return std::nullopt;
    return Json{{"last", m_lastEvent}, {"events", std::move(events)}};
}

} // namespace next
