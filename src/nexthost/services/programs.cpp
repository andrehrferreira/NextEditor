#include "nexthost/services/programs.h"
#include "nexthost/local_http.h"
#include "platform/files.h"
#include <algorithm>
#include <array>
#include <format>
#include <stdexcept>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace next::services {
namespace {

constexpr size_t kLargestBody = 1 << 20;
constexpr ULONGLONG kLongestBody = 30000; // milliseconds for all of a request
constexpr int kMostConnections = 16;
constexpr std::chrono::milliseconds kLooksIfThere{500};
constexpr double kTriesAgain = 5; // seconds
constexpr const char *kTokens = "programs.dat", *kPlace = "programs.json";
/// A program library asks again by itself, which would be another question to the person.
constexpr const char* kNoRetry = "x-should-retry: false\r\n";
constexpr const char* kLater = "retry-after: 5\r\n";
/// What is passed on, and what only shapes how a model writes, which the services here do not take. Anything else could change what
/// the answer is, so it is refused and not forgotten.
constexpr std::array<std::string_view, 5> kTaken{"model", "messages", "stream", "max_tokens", "max_completion_tokens"};
constexpr std::array<std::string_view, 10> kLeftOut{"temperature", "top_p", "presence_penalty", "frequency_penalty", "seed", "user", "store", "metadata", "stream_options", "reasoning_effort"};

double Steady() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
int64_t Now() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
std::string OneLine(const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); }

void Refuse(SOCKET socket, int status, const std::string& why, const char* more = kNoRetry) {
    const char* type = status == 401 ? "authentication_error" : status == 403 ? "permission_error" : status == 429 ? "rate_limit_error" : status >= 500 ? "api_error" : "invalid_request_error";
    http::Answer(socket, status, OneLine({{"error", {{"message", why}, {"type", type}, {"param", nullptr}, {"code", nullptr}}}}), more);
}

/// The text of a message, which can be in parts.
std::string TextOf(const Json& content) {
    if (content.is_string()) return content.get<std::string>();
    std::string text;
    if (!content.is_array()) throw std::runtime_error("The content of a message is a text");
    for (const Json& part : content) {
        if (!part.is_object() || part.value("type", "") != "text" || !part.contains("text") || !part["text"].is_string()) throw std::runtime_error("Only text goes through here, no picture and no sound");
        text += part["text"].get<std::string>();
    }
    return text;
}

/// Throws what is wrong with it, for the program.
ProgramQuestion ReadChat(const Json& body, const std::string& project) {
    if (!body.is_object() || !body.contains("messages") || !body["messages"].is_array() || body["messages"].empty()) throw std::runtime_error("Give messages, as in the chat completions of OpenAI");
    for (const auto& [name, value] : body.items()) {
        const bool isUsual = value.is_null() || (name == "n" && value == 1) || (name == "response_format" && value.is_object() && value.value("type", "") == "text");
        if (!isUsual && !std::ranges::contains(kTaken, name) && !std::ranges::contains(kLeftOut, name)) throw std::runtime_error(std::format("\"{}\" does not go through here", name));
    }
    ProgramQuestion question{.project = project, .model = "auto", .messages = {}};
    if (body.contains("model")) question.model = body["model"].is_string() ? body["model"].get<std::string>() : throw std::runtime_error("The model is a text");
    for (const Json& each : body["messages"]) {
        const std::string role = each.is_object() && each.contains("role") && each["role"].is_string() ? each["role"].get<std::string>() : "";
        if (role != "system" && role != "developer" && role != "user" && role != "assistant") throw std::runtime_error("The role of a message is system, developer, user or assistant");
        question.messages.push_back({role == "developer" ? "system" : role, TextOf(each.value("content", Json()))});
    }
    for (const char* name : {"max_tokens", "max_completion_tokens"}) {
        if (!body.contains(name) || body[name].is_null()) continue;
        if (!body[name].is_number_integer() || body[name].get<int64_t>() < 1) throw std::runtime_error(std::format("{} is a number from 1", name));
        question.mostWritten = static_cast<int>(std::min<int64_t>(body[name].get<int64_t>(), 1 << 20));
    }
    return question;
}

/// The whole answer, also for a program that wants it in pieces: it is one piece then.
void Send(SOCKET socket, const ProgramAnswer& answer, bool isStream) {
    const char* end = answer.isCut ? "length" : "stop";
#ifdef _WIN32
    const unsigned long long ticks = GetTickCount64();
#else
    const unsigned long long ticks = static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
    Json json = {{"id", std::format("nexteditor-{:x}", ticks)}, {"object", isStream ? "chat.completion.chunk" : "chat.completion"}, {"created", Now()}, {"model", answer.model}, {"nexteditor", {{"service", answer.service}, {"cost", answer.cost}}}};
    const Json usage = {{"prompt_tokens", answer.tokensIn}, {"completion_tokens", answer.tokensOut}, {"total_tokens", answer.tokensIn + answer.tokensOut}};
    const Json message = {{"role", "assistant"}, {"content", answer.text}};
    if (!isStream) {
        json["choices"] = Json::array({{{"index", 0}, {"message", message}, {"finish_reason", end}}}), json["usage"] = usage;
        return http::Answer(socket, 200, OneLine(json));
    }
    json["choices"] = Json::array({{{"index", 0}, {"delta", message}, {"finish_reason", nullptr}}});
    std::string text = "data: " + OneLine(json) + "\n\n";
    json["choices"] = Json::array({{{"index", 0}, {"delta", Json::object()}, {"finish_reason", end}}}), json["usage"] = usage;
    text += "data: " + OneLine(json) + "\n\ndata: [DONE]\n\n";
    http::SendAll(socket, std::format("HTTP/1.1 200 Answer\r\ncontent-type: text/event-stream\r\ncontent-length: {}\r\nconnection: close\r\n\r\n{}", text.size(), text));
}

} // namespace

void ProgramRequest::Give(ProgramAnswer answer) {
    const std::scoped_lock lock(m_mutex);
    m_answer = std::move(answer);
    m_isThere.notify_all();
}

std::optional<ProgramAnswer> ProgramRequest::Wait(std::chrono::milliseconds most) {
    std::unique_lock lock(m_mutex);
    m_isThere.wait_for(lock, most, [&] { return m_answer.has_value(); });
    return m_answer;
}

/// One time of listening. Its threads keep it, so it can be closed at any moment.
struct ProgramAddress::Door {
    SOCKET socket = INVALID_SOCKET;
    unsigned short port = 0;
    Take take;
    std::atomic<int> connections = 0;
    std::atomic<bool> isClosed = false;
    std::mutex guard;
    KeyBook::Secrets tokens;

    ~Door() { Close(); }
    void Close() {
        if (!isClosed.exchange(true)) {
#ifdef _WIN32
            closesocket(socket);
#else
            ::close(socket);
#endif
        }
    }
    /// The project of a token, empty when it is of none.
    std::string ProjectOf(const std::string& token) {
        std::string project;
        const std::scoped_lock lock(guard);
        for (const auto& [folder, kept] : tokens) {
            Wiped open;
            open.text.reserve(kept->Size());
            kept->AppendTo(open);
            if (IsSameSecret(open.text, token)) project = folder;
        }
        return project;
    }

    void Serve(SOCKET from) {
        // Who has no token takes no memory here: all of this comes before the body.
        std::optional<http::Request> request = http::ReadHead(from);
        if (!request) return Refuse(from, 400, "That is not a whole request");
        if (!http::IsFromHere(*request, port)) return Refuse(from, 403, "This address is only for programs of this computer, as 127.0.0.1, and not for a page of a browser");
        const std::string project = ProjectOf(http::BearerOf(*request));
        if (project.empty()) return Refuse(from, 401, "That token is of no project. The person makes one in the page AI Services of NextEditor");
        if (request->method != "POST" || request->path.substr(0, request->path.find('?')) != "/v1/chat/completions") return Refuse(from, 404, "Only POST /v1/chat/completions is here");
        if (!http::ReadBody(from, *request, kLargestBody, kLongestBody)) return Refuse(from, 413, "The request has to say how long it is, be at most 1 MB and come within 30 seconds");
        std::shared_ptr<ProgramRequest> asked;
        bool isStream = false;
        try {
            const Json body = Json::parse(request->body, nullptr, false);
            asked = std::make_shared<ProgramRequest>(ReadChat(body, project));
            isStream = body.contains("stream") && body["stream"] == true;
        } catch (const std::exception& wrong) { return Refuse(from, 400, wrong.what()); }
        take(asked);
        for (;;) {
            if (const std::optional<ProgramAnswer> answer = asked->Wait(kLooksIfThere)) return answer->status == 200 ? Send(from, *answer, isStream) : Refuse(from, answer->status, answer->text, answer->status == 429 ? kLater : kNoRetry);
            if (http::HasLeft(from)) return void(asked->hasLeft = true);
        }
    }
};

void ProgramAddress::Accept(const std::shared_ptr<Door>& door) {
    while (!door->isClosed) {
        const SOCKET from = accept(door->socket, nullptr, nullptr);
        if (from == INVALID_SOCKET) {
            if (!door->isClosed) std::this_thread::sleep_for(std::chrono::milliseconds(10)); // such as too many of them at once
            continue;
        }
        if (door->connections >= kMostConnections) {
#ifdef _WIN32
            closesocket(from);
#else
            ::close(from);
#endif
            continue;
        }
        ++door->connections;
        std::thread([door, from] {
            try {
                door->Serve(from);
            } catch (const std::exception&) { Refuse(from, 500, "NextEditor could not pass this request on"); }
            http::End(from);
            --door->connections;
        }).detach();
    }
}

void ProgramAddress::Open(const std::filesystem::path& store, Take take) {
    constexpr unsigned long kFirstLook = 500; // milliseconds
    m_store = store, m_take = std::move(take);
    const Json place = Json::parse(ReadFile(store / kPlace), nullptr, false);
    if (place.is_object() && place.contains("port") && place["port"].is_number_unsigned()) m_port = place["port"].get<unsigned short>();
    m_tokens.Open(store / kTokens);
    m_tokens.Look(kFirstLook);
    Update();
}

void ProgramAddress::Refresh() {
    if (!m_door) return;
    const std::scoped_lock lock(m_door->guard);
    m_door->tokens = m_tokens.All();
}

void ProgramAddress::Update() {
    if (m_tokens.All().empty()) {
        if (m_door) m_door->Close();
        m_door.reset(), m_problem.clear();
        return;
    }
    if (m_door || Steady() < m_nextTry) return;
    m_nextTry = Steady() + kTriesAgain;
    unsigned short port = m_port;
    const SOCKET socket = http::Listen(port);
    if (socket == INVALID_SOCKET) {
        m_problem = std::format("Another program has the port {} now, so no program of yours can ask. A new token takes another port", m_port);
        return;
    }
    m_door = std::make_shared<Door>();
    m_door->socket = socket, m_door->port = port, m_door->take = m_take;
    m_problem.clear();
    if (port != m_port) m_port = port, m_problem = WriteWhole(m_store / kPlace, OneLine({{"port", port}}));
    Refresh();
    std::thread([door = m_door] { Accept(door); }).detach();
}

void ProgramAddress::Allow(const std::string& project, const std::string& sealed) {
    m_tokens.Set(project, sealed);
    if (!m_door) m_nextTry = 0, m_port = m_problem.empty() ? m_port : 0;
    Refresh();
    Update();
}

void ProgramAddress::Forget(const std::string& project) {
    m_tokens.Forget(project);
    Refresh();
    Update();
}

Json ProgramAddress::State() const {
    Json projects = Json::array();
    for (const auto& [folder, token] : m_tokens.All()) projects.push_back(folder);
    return {{"address", m_door ? std::format("http://127.0.0.1:{}/v1", m_door->port) : ""}, {"problem", m_problem.empty() ? m_tokens.Problem() : m_problem}, {"projects", std::move(projects)}};
}

} // namespace next::services
