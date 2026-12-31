#include "nexthost/models/address.h"
#include "nexthost/models/answers.h"
#include "nexthost/models/router_list.h"
#include "nexthost/services/keys.h"
#include "platform/json_text.h"
#include "platform/web_send.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <winsock2.h>

#include <ws2tcpip.h>

namespace next::models {
namespace {

constexpr size_t kLargestHead = 1 << 16, kLargestBody = 64u << 20, kBlock = 1 << 16;
constexpr int kMostAtOnce = 64;
constexpr DWORD kPatience = 60000; // milliseconds that a program on this computer may be silent in the middle of its request
constexpr ULONGLONG kLongestHead = 10000; // milliseconds for all of the start of a request, which anybody on this computer can begin
constexpr ULONGLONG kLongestEnd = 2000;   // milliseconds until who asked closes the connection
constexpr std::chrono::seconds kWaitsForToken{5}; // that a request waits for the order of the window which opens its conversation
constexpr double kSilence = 600;   // seconds that a model may think without a word
constexpr DWORD kLooksAtKey = 1000;
constexpr DWORD kFirstLook = 500; // milliseconds that the start waits for who is writing the keys
constexpr double kRouterConnects = 1, kRouterAnswers = 5; // seconds of a look at the router
constexpr ULONGLONG kLooksAtRouter = 60000;               // milliseconds between two of them
constexpr size_t kLargestList = 8u << 20;
/// Claude Code asks again up to ten times when it does not get this. A router that is off or a plan that ended stays so.
constexpr const char* kNoRetry = "x-should-retry: false\r\n";
constexpr long kLongestWait = 60; // seconds that a router may ask to wait, and Claude Code asks again by itself
/// Of a request, only these go on. Those with a login do not.
constexpr std::string_view kPassed[] = {"content-type", "accept", "anthropic-version", "anthropic-beta"};
/// Of the body, these would let another model or a service with its own price answer. Claude Code sends none of them.
constexpr const char* kDearer[] = {"models", "fallbacks", "route", "provider", "plugins", "mcp_servers", "speed", "service_tier"};
/// Of an answer.
constexpr std::string_view kReturned[] = {"content-type", "retry-after", "request-id", "x-request-id", "x-generation-id"};

struct Request {
    std::string method, path;
    std::map<std::string, std::string> headers;
    /// After ReadHead only what came with the head.
    std::string body;
    std::string Header(const char* name) const {
        const auto found = headers.find(name);
        return found == headers.end() ? "" : found->second;
    }
};

struct Line {
    std::string id, model;
    const services::Service* service = nullptr;
};

std::string OneLine(const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); }

std::string Small(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

bool SendAll(SOCKET socket, const std::string& bytes) {
    for (size_t at = 0; at < bytes.size();) {
        const int sent = send(socket, bytes.c_str() + at, static_cast<int>(std::min(bytes.size() - at, kBlock)), 0);
        if (sent <= 0) return false;
        at += static_cast<size_t>(sent);
    }
    return true;
}

bool ReadMore(SOCKET socket, std::string& text, DWORD patience) {
    std::vector<char> block(kBlock);
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&patience), sizeof patience);
    const int read = recv(socket, block.data(), static_cast<int>(block.size()), 0);
    if (read > 0) text.append(block.data(), static_cast<size_t>(read));
    return read > 0;
}

/// The start of a request, up to its body. Nothing when it is not one.
std::optional<Request> ReadHead(SOCKET socket) {
    std::string text;
    const ULONGLONG until = GetTickCount64() + kLongestHead;
    size_t end;
    while ((end = text.find("\r\n\r\n")) == std::string::npos) {
        const ULONGLONG now = GetTickCount64();
        if (text.size() > kLargestHead || now >= until || !ReadMore(socket, text, static_cast<DWORD>(until - now))) return std::nullopt;
    }
    Request request;
    const std::string head = text.substr(0, end + 2);
    text.erase(0, end + 4);
    size_t at = head.find("\r\n");
    const std::string first = head.substr(0, at);
    const size_t one = first.find(' '), two = first.find(' ', one + 1);
    if (one == std::string::npos || two == std::string::npos) return std::nullopt;
    request.method = first.substr(0, one), request.path = first.substr(one + 1, two - one - 1);
    for (at += 2; at < head.size();) {
        const size_t stop = head.find("\r\n", at), colon = head.find(':', at);
        if (colon < stop) {
            const size_t value = std::min(head.find_first_not_of(' ', colon + 1), stop);
            request.headers[Small(head.substr(at, colon - at))] = head.substr(value, stop - value);
        }
        at = stop + 2;
    }
    request.body = std::move(text);
    return request;
}

/// The rest of the request. False when it does not say how long it is, or is too long, or ends before that.
bool ReadBody(SOCKET socket, Request& request) {
    const std::string size = request.Header("content-length");
    if (size.empty() || size.size() > 9 || !std::ranges::all_of(size, [](unsigned char letter) { return std::isdigit(letter); }) || std::stoul(size) > kLargestBody) return false;
    if (Small(request.Header("expect")) == "100-continue" && !SendAll(socket, "HTTP/1.1 100 Continue\r\n\r\n")) return false;
    const size_t whole = std::stoul(size);
    while (request.body.size() < whole)
        if (!ReadMore(socket, request.body, kPatience)) return false;
    request.body.resize(whole);
    return true;
}

/// What in a body would be paid at another price than the one of its model. Empty when there is nothing.
std::string DearerPart(const Json& body) {
    for (const char* name : kDearer)
        if (body.contains(name)) return name;
    if (!body.contains("tools") || !body["tools"].is_array()) return "";
    const bool isDearer = std::ranges::any_of(body["tools"], [](const auto& tool) { return tool.is_object() && (tool.contains("model") || (tool.contains("type") && tool["type"].is_string() && tool["type"].template get<std::string>().starts_with("openrouter:"))); });
    return isDearer ? "tools" : "";
}

/// Reads and forgets what still comes, or Windows would throw away an answer that was given before the end of the request.
void End(SOCKET socket) {
    shutdown(socket, SD_SEND);
    std::string rest;
    for (const ULONGLONG until = GetTickCount64() + kLongestEnd; GetTickCount64() < until && ReadMore(socket, rest, static_cast<DWORD>(kLongestEnd)); rest.clear()) {}
    closesocket(socket);
}

void Answer(SOCKET socket, int status, const std::string& body, const char* more = "") {
    SendAll(socket, std::format("HTTP/1.1 {} Answer\r\ncontent-type: application/json\r\ncontent-length: {}\r\n{}connection: close\r\n\r\n{}", status, body.size(), more, body));
}

/// A no in the words of the protocol of Anthropic, so that Claude Code understands it.
void Refuse(SOCKET socket, int status, const char* type, const std::string& message, const char* more = "") { Answer(socket, status, OneLine({{"type", "error"}, {"error", {{"type", type}, {"message", message}}}}), more); }

/// If an answer says to wait, and not for long.
bool IsShortWait(const WebReply& head) {
    const auto after = head.headers.find("retry-after");
    const long seconds = after == head.headers.end() ? 0 : std::strtol(after->second.c_str(), nullptr, 10);
    return seconds > 0 && seconds <= kLongestWait;
}

class Address {
public:
    explicit Address(AddressOptions options) : m_options(std::move(options)), m_openRouter{.id = "openrouter", .name = "OpenRouter", .kinds = {}, .addresses = {m_options.service}},
                                              m_router{.id = "router", .name = "Local router", .kinds = {}, .addresses = {m_options.router}} { m_keys.Open(m_options.keys); }

    int Run() {
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) || !Listen()) return EXIT_FAILURE;
        LookAtKeys(kFirstLook);
        Say({{"is", "ready"}, {"port", m_port}, {"hasKey", HasKey(m_openRouter)}, {"hasRouterKey", HasKey(m_router)}, {"looks", !m_options.router.empty()}});
        LookAtRouter();
        std::thread([this] { Accept(); }).detach();
        std::thread([this] {
            for (;; Sleep(kLooksAtKey))
                for (const services::Service* service : LookAtKeys()) SayKey(*service, "");
        }).detach();
        ReadOrders();
        // The threads still use this, so nothing is taken apart: the process ends.
        ExitProcess(EXIT_SUCCESS);
    }

private:
    bool Listen() {
        for (const unsigned short port : {m_options.port, static_cast<unsigned short>(0)}) {
            m_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            const BOOL alone = TRUE;
            setsockopt(m_socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&alone), sizeof alone);
            sockaddr_in place{};
            place.sin_family = AF_INET, place.sin_port = htons(port), place.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // no other computer
            int size = sizeof place;
            if (!bind(m_socket, reinterpret_cast<sockaddr*>(&place), size) && !listen(m_socket, SOMAXCONN) && !getsockname(m_socket, reinterpret_cast<sockaddr*>(&place), &size)) return m_port = ntohs(place.sin_port), true;
            closesocket(m_socket);
        }
        return false;
    }

    void Say(const Json& json) {
        const std::string line = OneLine(json) + "\n";
        const std::scoped_lock lock(m_saying);
        DWORD written = 0;
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    }

    // ─── The key ────────────────────────────────────────────────────────────

    const services::Service& ServiceOf(const Json& order) const { return order.value("service", "") == m_router.id ? m_router : m_openRouter; }

    bool HasKey(const services::Service& service) {
        const std::scoped_lock lock(m_guard);
        return m_keys.Has(service.id);
    }

    void SayKey(const services::Service& service, const std::string& problem) { Say({{"is", "key"}, {"service", service.id}, {"hasKey", HasKey(service)}, {"problem", problem}}); }

    /// Reads the file again when somebody wrote it. Returns the services that have a key now and had none, or the other way.
    std::vector<const services::Service*> LookAtKeys(DWORD wait = 0) {
        const std::scoped_lock lock(m_guard);
        std::vector<const services::Service*> changed = {&m_openRouter, &m_router};
        const bool had[] = {m_keys.Has(m_openRouter.id), m_keys.Has(m_router.id)};
        m_keys.Look(wait);
        std::erase_if(changed, [&](const auto* service) { return m_keys.Has(service->id) == had[service == &m_router]; });
        return changed;
    }

    void TakeKey(const Json& order) {
        std::string problem;
        const services::Service& service = ServiceOf(order);
        try {
            const std::scoped_lock lock(m_guard);
            if (order.contains("sealed")) m_keys.Set(service.id, order["sealed"].get<std::string>());
            else m_keys.Forget(service.id);
        } catch (const std::exception& wrong) { problem = wrong.what(); }
        SayKey(service, problem);
    }

    // ─── The router ─────────────────────────────────────────────────────────

    /// Asks what the router has, in a thread of its own. Only the thread of the orders calls this. The list needs no key.
    void LookAtRouter() {
        const ULONGLONG now = GetTickCount64();
        if (m_options.router.empty() || (m_lookedAt && now - m_lookedAt < kLooksAtRouter)) return;
        m_lookedAt = now;
        std::thread([this] {
            Json models = Json::array();
            bool isThere = false;
            try {
                const WebReply list = SendWeb({.address = m_options.router + "v1/models", .seconds = kRouterAnswers, .connects = kRouterConnects}, {}, kLargestList);
                isThere = list.status == 200;
                if (isThere) models = RouterModels(Json::parse(list.body, nullptr, false));
            } catch (const std::exception&) { isThere = false; }
            Say({{"is", "router"}, {"isThere", isThere}, {"models", models}});
        }).detach();
    }

    // ─── The window ─────────────────────────────────────────────────────────

    void ReadOrders() {
        std::string text;
        std::vector<char> block(kBlock);
        for (DWORD read = 0; ReadFile(GetStdHandle(STD_INPUT_HANDLE), block.data(), static_cast<DWORD>(block.size()), &read, nullptr) && read;) {
            text.append(block.data(), read);
            for (size_t end; (end = text.find('\n')) != std::string::npos; text.erase(0, end + 1)) Obey(Json::parse(text.substr(0, end), nullptr, false));
        }
    }

    void Obey(const Json& order) {
        if (!order.is_object()) return;
        const std::string what = order.value("do", ""), id = order.value("id", "");
        if (what == "key") return TakeKey(order);
        if (what == "look") return LookAtRouter();
        const std::scoped_lock lock(m_guard);
        std::erase_if(m_lines, [&](const auto& line) { return line.second.id == id; });
        if (const std::string token = order.value("token", ""); what == "open" && !token.empty()) m_lines[token] = {id, order.value("model", ""), &ServiceOf(order)}, m_opened.notify_all();
    }

    // ─── The requests ───────────────────────────────────────────────────────

    void Accept() {
        while (true) {
            const SOCKET socket = accept(m_socket, nullptr, nullptr);
            if (socket == INVALID_SOCKET) {
                Sleep(10); // such as too many of them at once
                continue;
            }
            if (m_atWork >= kMostAtOnce) {
                closesocket(socket);
                continue;
            }
            ++m_atWork;
            std::thread([this, socket] {
                const BOOL atOnce = TRUE;
                setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&atOnce), sizeof atOnce);
                try {
                    Serve(socket);
                } catch (const std::exception&) { Refuse(socket, 500, "api_error", "NextEditor could not pass this request on"); }
                End(socket);
                --m_atWork;
            }).detach();
        }
    }

    std::optional<Line> LineOf(const Request& request) {
        constexpr std::string_view kBearer = "bearer ";
        std::string token = request.Header("authorization");
        if (Small(token.substr(0, kBearer.size())) != kBearer) return std::nullopt;
        token.erase(0, kBearer.size());
        // The token comes from the window and the request from Claude Code, each by its own way, so nothing says which one is read
        // first. After a fall the window even gives the tokens only when it heard that this program is ready again, and Claude Code
        // asks at the same port before that. So a request with a token that is not known yet waits for it.
        std::unique_lock lock(m_guard);
        const auto isOpen = [&] { return m_lines.contains(token); };
        return m_opened.wait_for(lock, kWaitsForToken, isOpen) ? std::optional(m_lines.at(token)) : std::nullopt;
    }

    void Serve(SOCKET socket) {
        // Everything that needs no body is looked at before it is read, so whoever has no token takes no memory here.
        std::optional<Request> request = ReadHead(socket);
        if (!request) return Refuse(socket, 400, "invalid_request_error", "That is not a whole request");
        // A page of a browser says where it comes from, or the other name that it gives to this address.
        if (request->headers.contains("origin") || request->Header("host") != std::format("127.0.0.1:{}", m_port)) return Refuse(socket, 403, "permission_error", "This address is only for this computer");
        if (request->method == "HEAD") return Answer(socket, 200, ""); // Claude Code looks if somebody is there
        const std::optional<Line> line = LineOf(*request);
        if (!line) return Refuse(socket, 401, "authentication_error", "That token is not of an open conversation of NextEditor");
        const std::string path = request->path.substr(0, request->path.find('?'));
        if (request->method != "POST" || (path != "/v1/messages" && path != "/v1/messages/count_tokens")) return Refuse(socket, 404, "not_found_error", "Only messages go through here");
        if (!ReadBody(socket, *request)) return Refuse(socket, 400, "invalid_request_error", "That is not a whole request");
        // Whoever has the token has only the model that the person chose, so nothing dearer is ever paid.
        Json body = Json::parse(request->body, nullptr, false);
        const std::string model = body.is_object() && body.contains("model") && body["model"].is_string() ? PlainModel(body["model"].get<std::string>()) : "";
        if (model != line->model) return Refuse(socket, 403, "permission_error", "This conversation uses only the model " + line->model);
        // The router also has the accounts of Claude of the person, and those are for Claude Code itself.
        if (line->service == &m_router && !IsOfRouter(model)) return Refuse(socket, 403, "permission_error", "Only Grok and Kimi go through the router");
        if (const std::string part = DearerPart(body); !part.empty()) return Refuse(socket, 403, "permission_error", "This conversation uses only its own model, so nothing with \"" + part + "\" goes through here");
        // Written again, so that OpenRouter reads what was looked at here, also when a name was there two times.
        body["model"] = model;
        request->body = body.dump();
        PassOn(socket, *request, path, *line);
    }

    void PassOn(SOCKET socket, const Request& request, const std::string& path, const Line& line) {
        const services::Service& service = *line.service;
        const bool isRouter = &service == &m_router;
        WebKeys keys;
        {
            const std::scoped_lock lock(m_guard);
            keys = m_keys.For(service);
        }
        if (keys.keys.empty()) {
            Say({{"is", "answer"}, {"id", line.id}, {"status", 401}, {"cost", 0}, {"problem", WordsOf(service.id, 0, "no-key", "", line.model)}});
            return Refuse(socket, 401, "authentication_error", std::format("There is no key of {} in the editor", service.name), isRouter ? kNoRetry : "");
        }
        WebRequest out{.method = "POST", .address = service.addresses.front() + path.substr(1), .headers = {{"authorization", "Bearer {key}"}}, .body = request.body, .seconds = kSilence};
        for (const std::string_view name : kPassed)
            if (const std::string value = request.Header(std::string(name).c_str()); !value.empty() && !value.contains('{')) out.headers.emplace_back(name, value); // a brace would be the place of a key

        AnswerReader reader;
        bool hasHead = false, isHere = true;
        const auto begin = [&](const WebReply& head) {
            hasHead = true;
            std::string text = std::format("HTTP/1.1 {} Answer\r\n", head.status);
            for (const std::string_view name : kReturned)
                if (const auto found = head.headers.find(std::string(name)); found != head.headers.end()) text += std::format("{}: {}\r\n", name, found->second);
            if (isRouter && head.status >= 400 && !IsShortWait(head)) text += kNoRetry;
            isHere = SendAll(socket, text + "transfer-encoding: chunked\r\nconnection: close\r\n\r\n");
        };
        const WebReply reply = StreamWeb(out, keys, [&](const WebReply& head, std::string_view piece) {
            if (!hasHead) begin(head);
            reader.Take(piece);
            return isHere = isHere && SendAll(socket, std::format("{:x}\r\n{}\r\n", piece.size(), piece));
        });
        const bool isWhole = reply.problem.empty();
        if (isWhole && !hasHead) begin(reply);
        // Told before the end of the answer, so the window knows it before Claude Code says that it is done.
        const AnswerReader::Read read = reader.End(reply.status);
        const std::string problem = !isHere ? "" : !isWhole ? WordsOf(service.id, 0, "", reply.problem, line.model) : read.status >= 400 ? WordsOf(service.id, read.status, read.type, read.message, line.model) : "";
        Say({{"is", "answer"}, {"id", line.id}, {"status", isWhole ? read.status : 0}, {"cost", isRouter ? 0 : read.cost}, {"problem", problem}});
        if (!hasHead) return Refuse(socket, 502, "api_error", problem, isRouter ? kNoRetry : "");
        // An answer that broke gets no end, so Claude Code sees that it is not whole.
        if (isWhole && isHere) SendAll(socket, "0\r\n\r\n");
    }

    AddressOptions m_options;
    const services::Service m_openRouter, m_router;
    ULONGLONG m_lookedAt = 0;
    SOCKET m_socket = INVALID_SOCKET;
    unsigned short m_port = 0;
    std::atomic<int> m_atWork = 0;

    std::mutex m_saying;
    /// For what is below.
    std::mutex m_guard;
    services::KeyBook m_keys;
    /// By token.
    std::map<std::string, Line> m_lines;
    /// A conversation was opened.
    std::condition_variable m_opened;
};

} // namespace

int RunAddress(const AddressOptions& options) {
    static Address address(options);
    return address.Run();
}

} // namespace next::models
