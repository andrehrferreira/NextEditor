#include "nexthost/local_http.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#endif

namespace next::http {
namespace {

constexpr size_t kLargestHead = 1 << 16, kBlock = 1 << 16;
constexpr ULONGLONG kPatience = 60000;    // milliseconds that a program on this computer may be silent in the middle of its request
constexpr ULONGLONG kLongestHead = 10000; // milliseconds for all of the start of a request, which anybody on this computer can begin
constexpr ULONGLONG kLongestEnd = 2000;   // milliseconds until who asked closes the connection

std::string Small(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

ULONGLONG MonotonicMs() {
#ifdef _WIN32
    return GetTickCount64();
#else
    return static_cast<ULONGLONG>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

bool ReadMore(SOCKET socket, std::string& text, ULONGLONG patience) {
    std::vector<char> block(kBlock);
#ifdef _WIN32
    const auto wait = static_cast<DWORD>(patience);
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&wait), sizeof wait);
    const int read = recv(socket, block.data(), static_cast<int>(block.size()), 0);
#else
    struct timeval tv{};
    tv.tv_sec = static_cast<time_t>(patience / 1000);
    tv.tv_usec = static_cast<suseconds_t>((patience % 1000) * 1000);
    setsockopt(socket, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    const ssize_t read = recv(socket, block.data(), block.size(), 0);
#endif
    if (read > 0) text.append(block.data(), static_cast<size_t>(read));
    return read > 0;
}

} // namespace

std::string Request::Header(const char* name) const {
    const auto found = headers.find(name);
    return found == headers.end() ? "" : found->second;
}

SOCKET Listen(unsigned short& port) {
#ifdef _WIN32
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data)) return INVALID_SOCKET;
    const SOCKET listener = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    const BOOL alone = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&alone), sizeof alone);
    sockaddr_in place{};
    place.sin_family = AF_INET, place.sin_port = htons(port), place.sin_addr.s_addr = htonl(INADDR_LOOPBACK); // no other computer
    int size = sizeof place;
    if (!bind(listener, reinterpret_cast<sockaddr*>(&place), size) && !listen(listener, SOMAXCONN) && !getsockname(listener, reinterpret_cast<sockaddr*>(&place), &size)) return port = ntohs(place.sin_port), listener;
    closesocket(listener);
    return INVALID_SOCKET;
#else
    const SOCKET listener = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, IPPROTO_TCP);
    if (listener < 0) return INVALID_SOCKET;
    const int reuse = 1;
    setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof reuse);
    sockaddr_in place{};
    place.sin_family = AF_INET, place.sin_port = htons(port), place.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof place;
    if (!::bind(listener, reinterpret_cast<sockaddr*>(&place), size) && !::listen(listener, SOMAXCONN) && !::getsockname(listener, reinterpret_cast<sockaddr*>(&place), &size)) return port = ntohs(place.sin_port), listener;
    ::close(listener);
    return INVALID_SOCKET;
#endif
}

std::optional<Request> ReadHead(SOCKET socket) {
    std::string text;
    const ULONGLONG until = MonotonicMs() + kLongestHead;
    size_t end;
    while ((end = text.find("\r\n\r\n")) == std::string::npos) {
        const ULONGLONG now = MonotonicMs();
        if (text.size() > kLargestHead || now >= until || !ReadMore(socket, text, until - now)) return std::nullopt;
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

bool ReadBody(SOCKET socket, Request& request, size_t most, ULONGLONG longest) {
    const std::string size = request.Header("content-length");
    if (size.empty() || size.size() > 9 || !std::ranges::all_of(size, [](unsigned char letter) { return std::isdigit(letter); }) || std::stoul(size) > most) return false;
    if (Small(request.Header("expect")) == "100-continue" && !SendAll(socket, "HTTP/1.1 100 Continue\r\n\r\n")) return false;
    const size_t whole = std::stoul(size);
    const ULONGLONG until = MonotonicMs() + longest;
    while (request.body.size() < whole) {
        const ULONGLONG now = MonotonicMs();
        if (longest && now >= until) return false;
        if (!ReadMore(socket, request.body, longest ? std::min(kPatience, until - now) : kPatience)) return false;
    }
    request.body.resize(whole);
    return true;
}

bool IsFromHere(const Request& request, unsigned short port) { return !request.headers.contains("origin") && request.Header("host") == std::format("127.0.0.1:{}", port); }

std::string BearerOf(const Request& request) {
    constexpr std::string_view kBearer = "bearer ";
    std::string token = request.Header("authorization");
    if (Small(token.substr(0, kBearer.size())) != kBearer) return "";
    return token.erase(0, kBearer.size());
}

bool SendAll(SOCKET socket, const std::string& bytes) {
    for (size_t at = 0; at < bytes.size();) {
        const int sent = send(socket, bytes.c_str() + at, static_cast<int>(std::min(bytes.size() - at, kBlock)), 0);
        if (sent <= 0) return false;
        at += static_cast<size_t>(sent);
    }
    return true;
}

void Answer(SOCKET socket, int status, const std::string& body, const char* more) {
    SendAll(socket, std::format("HTTP/1.1 {} Answer\r\ncontent-type: application/json\r\ncontent-length: {}\r\n{}connection: close\r\n\r\n{}", status, body.size(), more, body));
}

bool HasLeft(SOCKET socket) {
#ifdef _WIN32
    WSAPOLLFD look{.fd = socket, .events = POLLRDNORM, .revents = 0};
    if (WSAPoll(&look, 1, 0) <= 0) return false;
#else
    struct pollfd look{.fd = socket, .events = POLLIN, .revents = 0};
    if (::poll(&look, 1, 0) <= 0) return false;
#endif
    char letter;
    return recv(socket, &letter, 1, MSG_PEEK) <= 0;
}

void End(SOCKET socket) {
#ifdef _WIN32
    shutdown(socket, SD_SEND);
    std::string rest;
    for (const ULONGLONG until = MonotonicMs() + kLongestEnd; MonotonicMs() < until && ReadMore(socket, rest, kLongestEnd); rest.clear()) {}
    closesocket(socket);
#else
    ::shutdown(socket, SHUT_WR);
    std::string rest;
    for (const ULONGLONG until = MonotonicMs() + kLongestEnd; MonotonicMs() < until && ReadMore(socket, rest, kLongestEnd); rest.clear()) {}
    ::close(socket);
#endif
}

} // namespace next::http
