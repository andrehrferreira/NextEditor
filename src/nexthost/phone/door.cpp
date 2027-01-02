#include "nexthost/phone/door.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <format>
#include <string_view>
#include <thread>

namespace next {
namespace {

constexpr int kMostConnections = 32;
/// A message can have pictures, and a phone on the way sends them slowly.
constexpr size_t kLargestBody = 64 << 10, kLargestMessage = 12 << 20;
constexpr ULONGLONG kLongestBody = 10000, kLongestMessage = 120000; // milliseconds
constexpr std::chrono::milliseconds kLooksIfThere{500};

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
constexpr unsigned char kPage[] = {
#embed "page.html"
};
constexpr unsigned char kScript[] = {
#embed "page.js"
};
constexpr unsigned char kStyle[] = {
#embed "page.css"
};
constexpr unsigned char kIcon[] = {
#embed "icon.svg"
};
constexpr unsigned char kPicture[] = {
#embed "icon.png"
};
constexpr unsigned char kManifest[] = {
#embed "manifest.json"
};
#pragma clang diagnostic pop

struct File {
    std::string_view path, type, text;
};
template <size_t kSize>
std::string_view TextIn(const unsigned char (&bytes)[kSize]) { return {reinterpret_cast<const char*>(bytes), kSize}; }

const File* FileAt(std::string_view path) {
    static const File kFiles[] = {
        {"/", "text/html; charset=utf-8", TextIn(kPage)},
        {"/page.js", "text/javascript; charset=utf-8", TextIn(kScript)},
        {"/page.css", "text/css; charset=utf-8", TextIn(kStyle)},
        {"/icon.svg", "image/svg+xml", TextIn(kIcon)},
        {"/icon.png", "image/png", TextIn(kPicture)},
        {"/manifest.json", "application/manifest+json", TextIn(kManifest)},
    };
    const auto found = std::ranges::find(kFiles, path, &File::path);
    return found == std::end(kFiles) ? nullptr : &*found;
}

/// The page runs only its own script, talks only to this address, and no other page can have it inside.
constexpr const char* kGuards = "content-security-policy: default-src 'none'; script-src 'self'; style-src 'self'; img-src 'self' blob:; connect-src 'self'; manifest-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'\r\n"
                                "x-content-type-options: nosniff\r\nreferrer-policy: no-referrer\r\ncache-control: no-store\r\ncross-origin-resource-policy: same-origin\r\n";

void Send(SOCKET socket, int status, std::string_view type, std::string_view body, const std::string& more = {}) {
    std::string head = std::format("HTTP/1.1 {} Answer\r\ncontent-type: {}\r\ncontent-length: {}\r\n{}{}connection: close\r\n\r\n", status, type, body.size(), kGuards, more);
    http::SendAll(socket, head.append(body));
}

void SendAnswer(SOCKET socket, const PhoneAnswer& answer) {
    if (!answer.bytes.empty()) return Send(socket, answer.status, answer.type, answer.bytes, answer.more);
    Send(socket, answer.status, "application/json", answer.body.dump(-1, ' ', false, Json::error_handler_t::replace), answer.more);
}
void Refuse(SOCKET socket, int status, const char* why) { SendAnswer(socket, {.status = status, .body = {{"error", why}}}); }

std::string Small(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

/// A value of an address, where a byte can be written as %2F.
std::string Decoded(std::string_view text) {
    std::string plain;
    for (size_t at = 0; at < text.size(); ++at) {
        unsigned int byte = 0;
        const bool isWritten = text[at] == '%' && at + 2 < text.size() && std::from_chars(text.data() + at + 1, text.data() + at + 3, byte, 16).ptr == text.data() + at + 3;
        plain += isWritten ? static_cast<char>(byte) : text[at];
        if (isWritten) at += 2;
    }
    return plain;
}

} // namespace

// ─── A request ──────────────────────────────────────────────────────────────

void PhoneRequest::Give(PhoneAnswer answer) {
    const std::scoped_lock lock(m_mutex);
    m_answer = std::move(answer);
    m_isThere.notify_all();
}

std::optional<PhoneAnswer> PhoneRequest::Wait(std::chrono::milliseconds most) {
    std::unique_lock lock(m_mutex);
    m_isThere.wait_for(lock, most, [&] { return m_answer.has_value(); });
    return m_answer;
}

std::string PhoneRequest::Query(const std::string& name) const {
    const size_t start = request.path.find('?');
    if (start == std::string::npos) return "";
    for (size_t at = start + 1; at < request.path.size();) {
        const size_t end = std::min(request.path.find('&', at), request.path.size());
        if (request.path.compare(at, name.size() + 1, name + "=") == 0) return Decoded(std::string_view(request.path).substr(at + name.size() + 1, end - at - name.size() - 1));
        at = end + 1;
    }
    return "";
}

std::string PhoneRequest::Cookie(const std::string& name) const {
    const std::string all = request.Header("cookie");
    for (size_t at = 0; at < all.size();) {
        const size_t from = std::min(all.find_first_not_of(' ', at), all.size()), end = std::min(all.find(';', from), all.size());
        if (all.compare(from, name.size() + 1, name + "=") == 0) return all.substr(from + name.size() + 1, end - from - name.size() - 1);
        at = end + 1;
    }
    return "";
}

// ─── The door ───────────────────────────────────────────────────────────────

/// One time of listening. Its threads keep it, so it can be closed at any moment.
struct PhoneDoor::Shared {
    SOCKET socket = INVALID_SOCKET;
    unsigned short port = 0;
    Take take;
    std::atomic<int> connections = 0;
    std::atomic<bool> isClosed = false;
    std::timed_mutex large;
};

bool PhoneDoor::Open(unsigned short port, Take take) {
    Close();
    const SOCKET socket = http::Listen(port);
    if (socket == INVALID_SOCKET) return false;
    m_shared = std::make_shared<Shared>();
    m_shared->socket = socket, m_shared->port = port, m_shared->take = std::move(take);
    std::thread([shared = m_shared] { Accept(shared); }).detach();
    return true;
}

void PhoneDoor::Close() {
    if (m_shared && !m_shared->isClosed.exchange(true)) closesocket(m_shared->socket);
    m_shared.reset();
}

unsigned short PhoneDoor::Port() const { return m_shared ? m_shared->port : 0; }

void PhoneDoor::Accept(const std::shared_ptr<Shared>& shared) {
    while (!shared->isClosed) {
        const SOCKET from = accept(shared->socket, nullptr, nullptr);
        if (from == INVALID_SOCKET) {
            if (!shared->isClosed) Sleep(10); // such as too many of them at once
            continue;
        }
        if (shared->connections >= kMostConnections) {
            closesocket(from);
            continue;
        }
        ++shared->connections;
        std::thread([shared, from] {
            try {
                Serve(shared, from);
            } catch (const std::exception&) { Refuse(from, 500, "NextEditor could not answer"); }
            http::End(from);
            --shared->connections;
        }).detach();
    }
}

void PhoneDoor::Serve(const std::shared_ptr<Shared>& shared, SOCKET from) {
    std::optional<http::Request> request = http::ReadHead(from);
    if (!request) return Refuse(from, 400, "That is not a whole request");
    const std::string host = Small(request->Header("host"));
    const bool isLocal = host == std::format("127.0.0.1:{}", shared->port) || host == std::format("localhost:{}", shared->port);
    const std::string name = host.substr(0, host.rfind(':'));
    // A page of the internet can give this address a name of its own, and would have the rights of this one then.
    if (!isLocal && !name.ends_with(".ts.net")) return Refuse(from, 403, "This address is only for this computer and for Tailscale");
    // Tailscale marks what comes from the internet. Another program that brings requests here names where they come from.
    if (!request->Header("tailscale-funnel-request").empty()) return Refuse(from, 403, "This page is not for the internet. Turn off Tailscale Funnel for it");
    if (isLocal && (request->headers.contains("x-forwarded-for") || request->headers.contains("x-forwarded-host") || request->headers.contains("forwarded"))) return Refuse(from, 403, "Only Tailscale may bring this page to another device");
    const std::string path = request->path.substr(0, request->path.find('?'));
    if (const File* file = FileAt(path); file && request->method == "GET") return Send(from, 200, file->type, file->text);
    if (!path.starts_with("/api/") || (request->method != "GET" && request->method != "POST")) return Refuse(from, 404, "There is nothing here");
    if (request->method == "POST") {
        // Another page can send a form here with the cookie of this one in an old browser, but cannot say that it comes from here.
        if (Small(request->Header("origin")) != (isLocal ? "http://" : "https://") + host || !Small(request->Header("content-type")).starts_with("application/json")) return Refuse(from, 403, "Only the page of this address may ask for that");
        // Nobody looked at yet who this is, so no more than one large message is in the memory at a time.
        const bool isLarge = path == "/api/say" && request->Header("content-length").size() > 5;
        const std::unique_lock turn = isLarge ? std::unique_lock(shared->large, std::chrono::seconds(20)) : std::unique_lock<std::timed_mutex>();
        if (isLarge && !turn) return Refuse(from, 503, "Another message with pictures is on its way. Try again");
        if (!http::ReadBody(from, *request, isLarge ? kLargestMessage : kLargestBody, isLarge ? kLongestMessage : kLongestBody)) return Refuse(from, 413, "That is too long");
    }
    const auto asked = std::make_shared<PhoneRequest>(std::move(*request), host, isLocal);
    shared->take(asked);
    while (!shared->isClosed) {
        if (const std::optional<PhoneAnswer> answer = asked->Wait(kLooksIfThere)) return SendAnswer(from, *answer);
        if (http::HasLeft(from)) return void(asked->hasLeft = true);
    }
    asked->hasLeft = true;
    Refuse(from, 503, "NextEditor is closing");
}

} // namespace next
