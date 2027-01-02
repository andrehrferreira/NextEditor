#pragma once
#include "nexthost/local_http.h"
#include "platform/json_text.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

/// The address on this computer that gives the page of the phone. Tailscale brings it to the phone, with HTTPS and with the name of
/// who asks. Nothing else than 127.0.0.1 listens. See docs/specs/phone.md.
namespace next {

struct PhoneAnswer {
    /// Of HTTP.
    int status = 200;
    Json body = Json::object();
    /// A line of the head, such as a cookie. Empty for none.
    std::string more = {};
    /// A picture in the place of the body, with its type.
    std::string bytes = {};
    std::string type = {};
};

/// A request of the page, between the thread of its connection and the one of the host.
class PhoneRequest {
public:
    PhoneRequest(http::Request asked, std::string host, bool isLocal) : request(std::move(asked)), host(std::move(host)), isLocal(isLocal) {}
    void Give(PhoneAnswer answer);
    /// Nothing while there is no answer.
    std::optional<PhoneAnswer> Wait(std::chrono::milliseconds most);

    /// The path without what follows a "?".
    std::string Path() const { return request.path.substr(0, request.path.find('?')); }
    /// A value after the "?", empty for none.
    std::string Query(const std::string& name) const;
    std::string Cookie(const std::string& name) const;

    const http::Request request;
    /// As the browser named this computer, with the port.
    const std::string host;
    /// The browser is on this computer, and did not come through Tailscale.
    const bool isLocal;
    /// The browser closed its connection, so nobody waits for the answer.
    std::atomic<bool> hasLeft = false;

private:
    std::mutex m_mutex;
    std::condition_variable m_isThere;
    std::optional<PhoneAnswer> m_answer;
};

/// Listens while it lives. `take` runs on threads of its own.
class PhoneDoor {
public:
    using Take = std::function<void(std::shared_ptr<PhoneRequest>)>;
    ~PhoneDoor() { Close(); }
    /// False when another program has the port.
    bool Open(unsigned short port, Take take);
    void Close();
    unsigned short Port() const;

private:
    struct Shared;
    static void Accept(const std::shared_ptr<Shared>& shared);
    static void Serve(const std::shared_ptr<Shared>& shared, SOCKET from);
    std::shared_ptr<Shared> m_shared;
};

} // namespace next
