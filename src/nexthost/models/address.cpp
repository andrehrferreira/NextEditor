#include "nexthost/models/address.h"
#include "nexthost/services/ceiling.h"
#include "nexthost/local_http.h"
#include "nexthost/models/answers.h"
#include "nexthost/models/router_list.h"
#include "nexthost/services/keys.h"
#include "platform/json_text.h"
#include "platform/web_send.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <ctime>
#include <format>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace next::models {
namespace {

constexpr size_t kLargestBody = 64u << 20, kBlock = 1 << 16;
constexpr int kMostAtOnce = 64;
constexpr std::chrono::seconds kWaitsForToken{5}; // that a request waits for the order of the window which opens its conversation
constexpr double kSilence = 600;   // seconds that a model may think without a word
constexpr std::uint32_t kLooksAtKey = 1000;
constexpr std::uint32_t kFirstLook = 500; // milliseconds that the start waits for who is writing the keys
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

struct Line {
    std::string id, model;
    const services::Service* service = nullptr;
};

/// Rather too many tokens than too few.
constexpr double kBytesOfToken = 3;
/// More than any model writes. A larger number in a request would leave no digits for what was counted before.
constexpr double kLongestAnswer = 1e7;

std::string OneLine(const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); }

/// What in a body would be paid at another price than the one of its model. Empty when there is nothing.
std::string DearerPart(const Json& body) {
    for (const char* name : kDearer)
        if (body.contains(name)) return name;
    if (!body.contains("tools") || !body["tools"].is_array()) return "";
    const bool isDearer = std::ranges::any_of(body["tools"], [](const auto& tool) { return tool.is_object() && (tool.contains("model") || (tool.contains("type") && tool["type"].is_string() && tool["type"].template get<std::string>().starts_with("openrouter:"))); });
    return isDearer ? "tools" : "";
}

/// A no in the words of the protocol of Anthropic, so that Claude Code understands it.
void Refuse(SOCKET socket, int status, const char* type, const std::string& message, const char* more = "") { http::Answer(socket, status, OneLine({{"type", "error"}, {"error", {{"type", type}, {"message", message}}}}), more); }

/// If an answer says to wait, and not for long.
bool IsShortWait(const WebReply& head) {
    const auto after = head.headers.find("retry-after");
    const long seconds = after == head.headers.end() ? 0 : std::strtol(after->second.c_str(), nullptr, 10);
    return seconds > 0 && seconds <= kLongestWait;
}

class Address {
public:
    explicit Address(AddressOptions options) : m_options(std::move(options)), m_openRouter{.id = "openrouter", .name = "OpenRouter", .kinds = {}, .addresses = {m_options.service}},
                                              m_router{.id = "router", .name = "Local router", .kinds = {}, .addresses = {m_options.router}} { m_keys.Open(m_options.keys), m_ceiling.Open(m_options.keys.parent_path() / services::kCeilingFile); }

    int Run() {
        m_socket = http::Listen(m_port = m_options.port);
        if (m_socket == INVALID_SOCKET) m_socket = http::Listen(m_port = 0);
        if (m_socket == INVALID_SOCKET) return EXIT_FAILURE;
        LookAtKeys(kFirstLook);
        Say({{"is", "ready"}, {"port", m_port}, {"hasKey", HasKey(m_openRouter)}, {"hasRouterKey", HasKey(m_router)}, {"looks", !m_options.router.empty()}});
        LookAtRouter();
        std::thread([this] { Accept(); }).detach();
        std::thread([this] {
            for (;; std::this_thread::sleep_for(std::chrono::milliseconds(kLooksAtKey)))
                for (const services::Service* service : LookAtKeys()) SayKey(*service, "");
        }).detach();
        ReadOrders();
        // The threads still use this, so nothing is taken apart: the process ends.
        std::_Exit(EXIT_SUCCESS);
    }

private:
    void Say(const Json& json) {
        const std::string line = OneLine(json) + "\n";
        const std::scoped_lock lock(m_saying);
#ifdef _WIN32
        DWORD written = 0;
        WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
#else
        size_t total = 0;
        while (total < line.size()) {
            const ssize_t n = ::write(STDOUT_FILENO, line.data() + total, line.size() - total);
            if (n <= 0) break;
            total += static_cast<size_t>(n);
        }
#endif
    }

    // ─── The key ────────────────────────────────────────────────────────────

    const services::Service& ServiceOf(const Json& order) const { return order.value("service", "") == m_router.id ? m_router : m_openRouter; }

    bool HasKey(const services::Service& service) {
        const std::scoped_lock lock(m_guard);
        return m_keys.Has(service.id);
    }

    void SayKey(const services::Service& service, const std::string& problem) { Say({{"is", "key"}, {"service", service.id}, {"hasKey", HasKey(service)}, {"problem", problem}}); }

    /// Reads the file again when somebody wrote it. Returns the services that have a key now and had none, or the other way.
    std::vector<const services::Service*> LookAtKeys(std::uint32_t wait = 0) {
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
#ifdef _WIN32
        const ULONGLONG now = GetTickCount64();
#else
        const ULONGLONG now = static_cast<ULONGLONG>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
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
#ifdef _WIN32
        for (DWORD read = 0; ReadFile(GetStdHandle(STD_INPUT_HANDLE), block.data(), static_cast<DWORD>(block.size()), &read, nullptr) && read;) {
            text.append(block.data(), read);
            for (size_t end; (end = text.find('\n')) != std::string::npos; text.erase(0, end + 1)) Obey(Json::parse(text.substr(0, end), nullptr, false));
        }
#else
        for (ssize_t read = 0; (read = ::read(STDIN_FILENO, block.data(), block.size())) > 0;) {
            text.append(block.data(), static_cast<size_t>(read));
            for (size_t end; (end = text.find('\n')) != std::string::npos; text.erase(0, end + 1)) Obey(Json::parse(text.substr(0, end), nullptr, false));
        }
#endif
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
                std::this_thread::sleep_for(std::chrono::milliseconds(10)); // such as too many of them at once
                continue;
            }
            if (m_atWork >= kMostAtOnce) {
#ifdef _WIN32
                closesocket(socket);
#else
                ::close(socket);
#endif
                continue;
            }
            ++m_atWork;
            std::thread([this, socket] {
                const int atOnce = 1;
                setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&atOnce), sizeof atOnce);
                try {
                    Serve(socket);
                } catch (const std::exception&) { Refuse(socket, 500, "api_error", "NextEditor could not pass this request on"); }
                http::End(socket);
                --m_atWork;
            }).detach();
        }
    }

    std::optional<Line> LineOf(const http::Request& request) {
        const std::string token = http::BearerOf(request);
        if (token.empty()) return std::nullopt;
        // The token comes from the window and the request from Claude Code, each by its own way, so nothing says which one is read
        // first. After a fall the window even gives the tokens only when it heard that this program is ready again, and Claude Code
        // asks at the same port before that. So a request with a token that is not known yet waits for it.
        std::unique_lock lock(m_guard);
        const auto isOpen = [&] { return m_lines.contains(token); };
        return m_opened.wait_for(lock, kWaitsForToken, isOpen) ? std::optional(m_lines.at(token)) : std::nullopt;
    }

    void Serve(SOCKET socket) {
        // Everything that needs no body is looked at before it is read, so whoever has no token takes no memory here.
        std::optional<http::Request> request = http::ReadHead(socket);
        if (!request) return Refuse(socket, 400, "invalid_request_error", "That is not a whole request");
        if (!http::IsFromHere(*request, m_port)) return Refuse(socket, 403, "permission_error", "This address is only for this computer");
        if (request->method == "HEAD") return http::Answer(socket, 200, ""); // Claude Code looks if somebody is there
        const std::optional<Line> line = LineOf(*request);
        if (!line) return Refuse(socket, 401, "authentication_error", "That token is not of an open conversation of NextEditor");
        const std::string path = request->path.substr(0, request->path.find('?'));
        if (request->method != "POST" || (path != "/v1/messages" && path != "/v1/messages/count_tokens")) return Refuse(socket, 404, "not_found_error", "Only messages go through here");
        if (!http::ReadBody(socket, *request, kLargestBody)) return Refuse(socket, 400, "invalid_request_error", "That is not a whole request");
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

    void PassOn(SOCKET socket, const http::Request& request, const std::string& path, const Line& line) {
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
        // To count the tokens of a message costs nothing there.
        services::Ceiling::Held held;
        if (path == "/v1/messages") {
            const Json asked = Json::parse(request.body, nullptr, false);
            const double most = static_cast<double>(request.body.size()) / kBytesOfToken + (asked.contains("max_tokens") && asked["max_tokens"].is_number() ? std::clamp(asked["max_tokens"].get<double>(), 0.0, kLongestAnswer) : 0);
            if (const std::string why = m_ceiling.Take(service.id, service.name, "chat", std::ceil(most), std::time(nullptr), held); !why.empty()) {
                Say({{"is", "answer"}, {"id", line.id}, {"status", 429}, {"cost", 0}, {"problem", why}});
                return Refuse(socket, 429, "rate_limit_error", why, kNoRetry);
            }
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
            isHere = http::SendAll(socket, text + "transfer-encoding: chunked\r\nconnection: close\r\n\r\n");
        };
        const WebReply reply = StreamWeb(out, keys, [&](const WebReply& head, std::string_view piece) {
            if (!hasHead) begin(head);
            reader.Take(piece);
            return isHere = isHere && http::SendAll(socket, std::format("{:x}\r\n{}\r\n", piece.size(), piece));
        });
        const bool isWhole = reply.problem.empty();
        if (isWhole && !hasHead) begin(reply);
        // Told before the end of the answer, so the window knows it before Claude Code says that it is done.
        const AnswerReader::Read read = reader.End(reply.status);
        // One that was refused took nothing. Of one that broke, or that does not say it, the most stays.
        const double tokens = read.tokensIn + read.tokensOut;
        const bool isRefused = isWhole && read.status >= 400 && tokens == 0;
        m_ceiling.Settle(held, isRefused ? services::Amount{} : services::Amount{isWhole && tokens > 0 ? tokens : held.most.things, read.saysCost ? read.cost : held.most.dollars});
        const std::string problem = !isHere ? "" : !isWhole ? WordsOf(service.id, 0, "", reply.problem, line.model) : read.status >= 400 ? WordsOf(service.id, read.status, read.type, read.message, line.model) : "";
        Say({{"is", "answer"}, {"id", line.id}, {"status", isWhole ? read.status : 0}, {"cost", isRouter ? 0 : read.cost}, {"problem", problem}});
        if (!hasHead) return Refuse(socket, 502, "api_error", problem, isRouter ? kNoRetry : "");
        // An answer that broke gets no end, so Claude Code sees that it is not whole.
        if (isWhole && isHere) http::SendAll(socket, "0\r\n\r\n");
    }

    AddressOptions m_options;
    const services::Service m_openRouter, m_router;
    ULONGLONG m_lookedAt = 0;
    SOCKET m_socket = INVALID_SOCKET;
    unsigned short m_port = 0;
    std::atomic<int> m_atWork = 0;

    /// The one of the host too. It keeps others out by itself.
    services::Ceiling m_ceiling;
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
