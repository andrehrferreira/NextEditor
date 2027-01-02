#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
// The two above come before what includes windows.h
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
using SOCKET = int;
inline constexpr SOCKET INVALID_SOCKET = -1;
using u_short = unsigned short;
#endif
#include "machines/ports.h"
#include "machines/docker.h"
#include "platform/files.h"
#include "platform/piped_program.h"
#include "platform/process.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <format>
#include <map>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

namespace next {
namespace {

using Clock = std::chrono::steady_clock;

// The same as in src/nextbox/wire.zig, which says what each kind of frame means.
constexpr std::uint32_t kVersion = 1, kDataLimit = 32 * 1024, kWindow = 256 * 1024;
constexpr size_t kHead = 9;

constexpr size_t kUnreadLimit = 4 * 1024 * 1024;
/// Above it nothing more is read from the connections here, so that what one of them sends does not make the others late.
constexpr size_t kUnsentLimit = 1024 * 1024;
constexpr size_t kConnectionsLimit = 1000; // nextbox has room for 1024
constexpr int kOpenBySelfLimit = 64;
constexpr int kTriesOfNumbers = 100;
constexpr auto kAnswersWithin = std::chrono::seconds(30);
/// What is no nextbox, and only says why nothing started, ends by itself.
constexpr auto kTextEndsWithin = std::chrono::seconds(3);
/// The head of the first frame.
constexpr std::string_view kHello("H\0\0\0\0\4\0\0\0", kHead);
/// A nextbox that dies more often in a minute is not started again.
constexpr size_t kDeathsInAMinute = 3;

std::uint32_t NumberAt(std::string_view bytes) {
    std::uint32_t number = 0;
    std::memcpy(&number, bytes.data(), sizeof number);
    return number;
}

std::string FrameOf(char kind, std::uint32_t id, std::string_view payload) {
    const auto size = static_cast<std::uint32_t>(payload.size());
    std::string frame(kHead + payload.size(), kind);
    std::memcpy(&frame[1], &id, sizeof id);
    std::memcpy(&frame[5], &size, sizeof size);
    std::ranges::copy(payload, frame.begin() + kHead);
    return frame;
}

template <class T> std::string BytesOf(T number) { return {reinterpret_cast<const char*>(&number), sizeof number}; }

bool IsName(std::string_view text, std::string_view more) {
    return !text.empty() && std::ranges::all_of(text, [&](char letter) { return (letter >= 'a' && letter <= 'z') || (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') || more.contains(letter); });
}

bool IsContainer(std::string_view text) { return IsName(text, "_.-") && text[0] != '-' && text[0] != '.'; }

sockaddr_in Here(int port) {
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(static_cast<u_short>(port));
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return address;
}

void DontWait(SOCKET socket) {
#ifdef _WIN32
    u_long yes = 1;
    ioctlsocket(socket, FIONBIO, &yes);
#else
    const int flags = ::fcntl(socket, F_GETFL, 0);
    if (flags >= 0) ::fcntl(socket, F_SETFL, flags | O_NONBLOCK);
#endif
}

void OnlyMine(SOCKET socket) {
#ifdef _WIN32
    const BOOL yes = TRUE;
    setsockopt(socket, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&yes), sizeof yes);
#else
    const int yes = 1;
    setsockopt(socket, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);
#endif
}

void CloseSocket(SOCKET socket) {
#ifdef _WIN32
    closesocket(socket);
#else
    ::close(socket);
#endif
}

bool WouldBlock() {
#ifdef _WIN32
    return WSAGetLastError() == WSAEWOULDBLOCK;
#else
    return errno == EAGAIN || errno == EWOULDBLOCK;
#endif
}

/// If another program has the number for any address of this PC. Windows gives 127.0.0.1 also to a second one then, and a browser that
/// opens "localhost" would reach one or the other. Nothing listens here, the number is only asked for.
bool IsTaken(int port) {
    for (const int family : {AF_INET6, AF_INET}) {
        const SOCKET asked = socket(family, SOCK_STREAM, IPPROTO_TCP);
        if (asked == INVALID_SOCKET) continue; // without IPv6
        OnlyMine(asked);
        sockaddr_in6 all{};
        all.sin6_family = static_cast<short>(family); // both kinds have the family and the port at the same places
        all.sin6_port = htons(static_cast<u_short>(port));
        const bool isFree = bind(asked, reinterpret_cast<const sockaddr*>(&all), family == AF_INET6 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in)) == 0;
        CloseSocket(asked);
        if (!isFree) return true;
    }
    return false;
}

/// A socket that listens on 127.0.0.1, INVALID_SOCKET when the number is not free. 0 is any number.
SOCKET Listen(int port) {
    if (port && IsTaken(port)) return INVALID_SOCKET;
    const SOCKET made = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (made == INVALID_SOCKET) return made;
    OnlyMine(made);
    DontWait(made);
    const sockaddr_in address = Here(port);
    if (bind(made, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0 && listen(made, SOMAXCONN) == 0) return made;
    CloseSocket(made);
    return INVALID_SOCKET;
}

int PortOf(SOCKET socket) {
    sockaddr_in address{};
#ifdef _WIN32
    int size = sizeof address;
#else
    socklen_t size = sizeof address;
#endif
    return getsockname(socket, reinterpret_cast<sockaddr*>(&address), &size) == 0 ? ntohs(address.sin_port) : 0;
}

/// Ends the wait of the thread of a link: a socket that only hears itself, because poll waits for nothing else.
class Bell {
public:
    Bell() {
#ifdef _WIN32
        WSADATA data;
        m_isStarted = WSAStartup(MAKEWORD(2, 2), &data) == 0;
#else
        m_isStarted = true;
#endif
        m_socket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        DontWait(m_socket);
        sockaddr_in address = Here(0);
        m_isGood = m_isStarted && bind(m_socket, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
        address = Here(PortOf(m_socket));
        m_isGood = m_isGood && connect(m_socket, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0;
    }
    ~Bell() {
        if (m_socket != INVALID_SOCKET) CloseSocket(m_socket);
#ifdef _WIN32
        if (m_isStarted) WSACleanup();
#endif
    }
    Bell(const Bell&) = delete;
    Bell& operator=(const Bell&) = delete;

    bool IsGood() const { return m_isGood; }
    SOCKET Socket() const { return m_socket; }
    void Ring() {
        if (!m_rings.exchange(true)) send(m_socket, "", 1, 0);
    }
    /// Before looking at what it rang for.
    void Hear() {
        char letter = 0;
        while (recv(m_socket, &letter, 1, 0) > 0) {}
        m_rings = false;
    }

private:
    SOCKET m_socket = INVALID_SOCKET;
    bool m_isStarted = false, m_isGood = false;
    std::atomic<bool> m_rings = false;
};

/// What comes from nextbox, between the thread that reads it and the one of the link.
struct Inbox {
    std::mutex mutex;
    std::condition_variable hasRoom;
    std::string bytes;
    bool isClosed = false;
    /// The program ended, and its last line.
    bool isEnded = false;
    std::string why;
};

} // namespace

struct ContainerPorts::State {
    struct Order {
        enum class Kind { Open, Close, EndRun } kind;
        unsigned short inside = 0, here = 0;
        std::string run;
    };

    PortPlaces places;
    Bell bell;
    std::atomic<unsigned long long> changes = 1;
    std::atomic<bool> isEnding = false;

    mutable std::mutex mutex;
    std::vector<Order> orders;
    std::vector<ContainerPort> list;
    std::vector<unsigned short> news;
    std::map<std::string, RunEnd> runs;
    bool isReady = false, isOver = false;
    std::string problem;
};

namespace {

Arguments WithContext(const PortPlaces& places, Arguments arguments) {
    if (!places.context.empty()) arguments.insert(arguments.begin(), {"--context", places.context});
    return arguments;
}

/// The end of a run where no nextbox can do it: by a shell in the container, which takes a second more. It goes on also without the link.
void EndByShell(const std::shared_ptr<ContainerPorts::State>& state, const std::string& run) {
    std::thread([state, run] {
        const PortPlaces& places = state->places;
        const bool isEnded = IsContainer(places.container) && RunProgram(places.docker, WithContext(places, StopArguments(places.container, {run}, false)), HomeOfUser()).code == 0;
        const std::scoped_lock lock(state->mutex);
        state->runs[run] = isEnded ? ContainerPorts::RunEnd::Ended : ContainerPorts::RunEnd::Left;
        ++state->changes;
    }).detach();
}

/// The whole work of a link, on a thread of its own, which alone has the sockets.
class Link {
public:
    using State = ContainerPorts::State;
    using RunEnd = ContainerPorts::RunEnd;

    Link(std::shared_ptr<State> state, PortRules rules) : m_state(std::move(state)), m_places(m_state->places), m_rules(std::move(rules)) {}
    ~Link() {
        CloseConnections();
        for (auto& [_, port] : m_ports) StopListening(port);
        Hangup();
    }
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;

    void Live() {
        for (const PortRules::Forward& each : m_rules.forwards) m_ports[each.inside] = {.isOfFile = true, .wanted = each.here, .problem = {}};
        Publish();
        Begin();
        while (!m_state->isEnding && m_problem.empty()) {
            Wait();
            TakeBytes();
            if (m_isReady) TakeOrders();
            else if (m_problem.empty() && Clock::now() > m_answersBy) m_problem = "nextbox does not answer from the container.";
            if (std::exchange(m_isChanged, false)) Publish();
        }
        for (auto& [_, port] : m_ports) port.isInside = false, StopListening(port);
        const std::scoped_lock lock(m_state->mutex);
        m_state->isReady = false, m_state->isOver = true, m_state->problem = m_problem;
        // Nextbox can have gone before it heard of these.
        for (const auto& [_, run] : m_runsAsked) EndByShell(m_state, run);
        for (const State::Order& order : m_state->orders)
            if (order.kind == State::Order::Kind::EndRun) EndByShell(m_state, order.run);
        m_state->list = ListNow();
        ++m_state->changes;
    }

private:
    struct Port {
        bool isInside = false, isOfFile = false;
        /// The person said so, which counts more than the rules.
        bool isOpened = false, isClosed = false;
        bool wasTold = false;
        unsigned short wanted = 0, here = 0;
        SOCKET listener = INVALID_SOCKET;
        std::string problem;
    };

    struct Connection {
        SOCKET socket = INVALID_SOCKET;
        unsigned short inside = 0;
        /// What the program here has still to take, from `at` on.
        std::string waiting;
        size_t at = 0;
        /// What it took and nextbox does not know yet, and what nextbox still has room for.
        std::uint32_t taken = 0, credit = kWindow;
        bool isEndedHere = false, isEndedThere = false, isShut = false;
        /// Nextbox has it no more: it goes when all that came was taken.
        bool isLeft = false;
        bool isGone = false;
    };

    /// Starts nextbox. Its name has the number of its bytes, so that a newer editor never talks to an older one.
    void Begin() {
        if (!IsContainer(m_places.container)) {
            m_problem = "The container has no right name.";
            return;
        }
        if (m_name.empty()) {
            std::uint64_t number = 14695981039346656037ull;
            for (const char* each : {"nextbox-x86_64", "nextbox-aarch64"}) {
                const std::string bytes = ReadFile(m_places.programs / each);
                if (bytes.empty()) {
                    m_problem = std::format("The file {} is not beside the editor. Install it again.", each);
                    return;
                }
                for (const unsigned char byte : bytes) number = (number ^ byte) * 1099511628211ull;
            }
            m_name = std::format("/.nextbox-{:016x}", number);
        }
        m_answersBy = Clock::now() + kAnswersWithin;
        m_inbox = std::make_shared<Inbox>();
        m_program = std::make_unique<PipedProgram>();
        // As root, because only root may end what other users started in it.
        const Arguments arguments = WithContext(m_places, {"exec", "-i", "--user", "0", m_places.container, m_name});
        m_program->Start({.find = [docker = m_places.docker, arguments] { return PipedProgram::Launch{docker, arguments, HomeOfUser(), docker.empty() ? "Docker is not installed." : ""}; },
                          .read = [inbox = m_inbox, state = m_state](std::string_view bytes) {
                              std::unique_lock lock(inbox->mutex);
                              inbox->hasRoom.wait(lock, [&] { return inbox->isClosed || inbox->bytes.size() < kUnreadLimit; });
                              if (inbox->isClosed) return false;
                              inbox->bytes += bytes;
                              state->bell.Ring();
                              return true; },
                          .ended = [inbox = m_inbox, state = m_state](const std::string& why) {
                              const std::scoped_lock lock(inbox->mutex);
                              inbox->isEnded = true, inbox->why = why;
                              state->bell.Ring(); }});
    }

    void CloseConnections() {
        for (const auto& [_, connection] : m_connections) CloseSocket(connection.socket);
        m_connections.clear();
    }

    /// It died while it worked. The container can be there still, so it starts again. What was open over it is closed, and the ports stop
    /// listening until it answers, so that a browser hears at once that nobody is there.
    void BeginAgain(const std::string& why) {
        const auto now = Clock::now();
        std::erase_if(m_deaths, [&](const auto& each) { return now - each > std::chrono::minutes(1); });
        m_deaths.push_back(now);
        if (!m_isReady || m_deaths.size() > kDeathsInAMinute) {
            m_problem = "The link to the container ended. " + why;
            return;
        }
        CloseConnections();
        for (auto& [_, port] : m_ports) port.isInside = false, StopListening(port);
        m_isReady = false, m_isChanged = true;
        {
            const std::scoped_lock lock(m_state->mutex);
            m_state->isReady = false;
        }
        Hangup();
        Begin();
    }

    void Hangup() {
        if (m_inbox) {
            const std::scoped_lock lock(m_inbox->mutex);
            m_inbox->isClosed = true;
            m_inbox->hasRoom.notify_all();
        }
        m_program.reset();
        m_unread.clear();
    }

    /// It did not start: it is not in the container yet, which is so once in the life of each. Returns why not, or nothing.
    std::string Copy(const std::string& why) {
        // The one of the computer of Docker, which runs also in a container of another processor.
        const ProgramResult said = RunProgram(m_places.docker, WithContext(m_places, {"version", "--format", "{{.Server.Arch}}"}), HomeOfUser());
        if (said.code) return why;
        const bool isArm = said.output.starts_with("arm64");
        if (!isArm && !said.output.starts_with("amd64")) return "nextbox is not made for the processor of this Docker.";
        const ProgramResult copied = RunProgram(m_places.docker, WithContext(m_places, {"cp", "--quiet", PathText(m_places.programs / (isArm ? "nextbox-aarch64" : "nextbox-x86_64")), m_places.container + ":" + m_name}), HomeOfUser());
        return copied.code ? "nextbox does not go into the container: " + copied.errors.substr(0, copied.errors.find_last_not_of("\r\n") + 1) : "";
    }

    void Send(char kind, std::uint32_t id, std::string_view payload = {}) {
        std::string frame = FrameOf(kind, id, payload);
        const size_t size = frame.size();
        m_program->Write(size, [frame = std::move(frame)] { return frame; });
    }

    void Wait() {
#ifdef _WIN32
        const short kRead = POLLRDNORM, kWrite = POLLWRNORM;
#else
        const short kRead = POLLIN, kWrite = POLLOUT;
#endif
        m_polled.assign(1, {m_state->bell.Socket(), kRead, 0});
        m_ofPolled.assign(1, 0);
        const auto watch = [&](SOCKET socket, short events, std::uint32_t of) { m_polled.push_back({socket, events, 0}), m_ofPolled.push_back(of); };
        const bool isFull = m_program && m_program->Unsent() > kUnsentLimit;
        if (m_connections.size() < kConnectionsLimit)
            for (const auto& [inside, port] : m_ports)
                if (port.listener != INVALID_SOCKET) watch(port.listener, kRead, inside);
        const size_t firstConnection = m_polled.size();
        for (const auto& [id, each] : m_connections) {
            // Nothing is asked of one that waits for the other side, because its end would be said again and again.
            const short events = static_cast<short>((each.at < each.waiting.size() ? kWrite : 0) | (!isFull && !each.isEndedHere && !each.isLeft && each.credit ? kRead : 0));
            if (events) watch(each.socket, events, id);
        }
#ifdef _WIN32
        WSAPoll(m_polled.data(), static_cast<ULONG>(m_polled.size()), isFull ? 5 : 1000);
#else
        ::poll(m_polled.data(), static_cast<nfds_t>(m_polled.size()), isFull ? 5 : 1000);
#endif
        if (m_polled[0].revents) m_state->bell.Hear();
        const size_t count = m_polled.size() - firstConnection;
        ++m_turn; // who always has data is not always the first
        for (size_t i = 0; i < count; ++i) {
            const size_t at = firstConnection + (i + m_turn) % count;
            if (m_polled[at].revents) Serve(m_ofPolled[at], m_connections.at(m_ofPolled[at]));
        }
        std::erase_if(m_connections, [](const auto& each) { return each.second.isGone; });
        for (size_t i = 1; i < firstConnection; ++i)
            if (m_polled[i].revents) Accept(static_cast<unsigned short>(m_ofPolled[i]));
    }

    void Accept(unsigned short inside) {
        while (m_connections.size() < kConnectionsLimit) {
            const SOCKET socket = accept(m_ports.at(inside).listener, nullptr, nullptr);
            if (socket == INVALID_SOCKET) return;
            DontWait(socket);
            const int yes = 1;
            setsockopt(socket, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
            m_connections[++m_lastId] = {.socket = socket, .inside = inside, .waiting = {}};
            Send('O', m_lastId, BytesOf(inside));
        }
    }

    void Drop(std::uint32_t id, Connection& one) {
        if (one.isGone) return;
        if (!one.isLeft) Send('C', id);
        CloseSocket(one.socket);
        one.isGone = true;
    }

    /// Moves what can be moved in both directions.
    void Serve(std::uint32_t id, Connection& one) {
        while (one.at < one.waiting.size()) {
            const auto sent = send(one.socket, one.waiting.data() + one.at, one.waiting.size() - one.at, 0);
            if (sent <= 0) {
                if (WouldBlock()) break;
                return Drop(id, one);
            }
            one.at += static_cast<size_t>(sent), one.taken += static_cast<std::uint32_t>(sent);
        }
        if (one.at == one.waiting.size()) one.waiting.clear(), one.at = 0;
        if (one.taken >= kWindow / 4 && !one.isLeft) Send('W', id, BytesOf(std::exchange(one.taken, 0)));
        if (one.isLeft) return Finish(id, one);
        if (!one.isEndedHere && one.credit && m_program->Unsent() <= kUnsentLimit) {
            const auto count = recv(one.socket, m_part.data(), std::min<std::uint32_t>(kDataLimit, one.credit), 0);
            if (count > 0) one.credit -= static_cast<std::uint32_t>(count), Send('D', id, {m_part.data(), static_cast<size_t>(count)});
            else if (count == 0) one.isEndedHere = true, Send('E', id);
            else if (!WouldBlock()) return Drop(id, one);
        }
        Finish(id, one);
    }

    /// Ends the directions that are over.
    void Finish(std::uint32_t id, Connection& one) {
        if (one.isGone || one.at < one.waiting.size()) return;
        if (one.isLeft) return Drop(id, one);
#ifdef _WIN32
        if (one.isEndedThere && !std::exchange(one.isShut, true)) shutdown(one.socket, SD_SEND);
#else
        if (one.isEndedThere && !std::exchange(one.isShut, true)) shutdown(one.socket, SHUT_WR);
#endif
        if (one.isShut && one.isEndedHere) one.isLeft = true, Drop(id, one); // nextbox sees the same and says nothing
    }

    void TakeBytes() {
        bool isEnded = false;
        std::string why;
        {
            const std::scoped_lock lock(m_inbox->mutex);
            if (m_unread.empty()) std::swap(m_unread, m_inbox->bytes);
            else m_unread += std::exchange(m_inbox->bytes, {});
            isEnded = m_inbox->isEnded, why = m_inbox->why;
            m_inbox->hasRoom.notify_all();
        }
        // Docker says on the output, and not among the errors, that a program is not in the container.
        const bool isText = !m_isReady && !m_unread.starts_with(kHello.substr(0, std::min(kHello.size(), m_unread.size())));
        if (isText && isEnded && why.empty()) why = m_unread.substr(0, m_unread.find_first_of("\r\n"));
        else if (isText && (m_unread.size() > kDataLimit || Clock::now() > m_answersBy)) m_problem = kWrong;
        else if (isText) m_answersBy = std::min(m_answersBy, Clock::now() + kTextEndsWithin);
        size_t from = 0;
        while (!isText && m_problem.empty() && m_unread.size() - from >= kHead) {
            const std::string_view rest = std::string_view(m_unread).substr(from);
            const std::uint32_t size = NumberAt(rest.substr(5));
            if (size > kDataLimit) m_problem = kWrong;
            else if (rest.size() < kHead + size) break;
            else Take(rest[0], NumberAt(rest.substr(1)), rest.substr(kHead, size));
            from += kHead + size;
        }
        m_unread.erase(0, std::min(from, m_unread.size()));
        std::erase_if(m_connections, [](const auto& each) { return each.second.isGone; });
        if (!isEnded || !m_problem.empty()) return;
        if (m_wasReady) BeginAgain(why);
        else if (std::exchange(m_isCopied, true)) m_problem = "nextbox does not run in the container: " + why;
        else if (m_problem = Copy(why); m_problem.empty() && !m_state->isEnding) Hangup(), Begin();
    }

    /// The container can have put another program in the place of ours, so nothing in a frame is taken for right.
    void Take(char kind, std::uint32_t id, std::string_view payload) {
        if (!m_isReady) {
            if (kind != 'H' || payload.size() != 4 || NumberAt(payload) != kVersion) return void(m_problem = kWrong);
            m_isReady = m_wasReady = m_isChanged = true;
            {
                const std::scoped_lock lock(m_state->mutex);
                m_state->isReady = true;
            }
            for (auto& [inside, port] : m_ports)
                if ((port.isOfFile || port.isOpened) && !port.isClosed) OpenHere(inside, port);
            for (const auto& [asked, run] : m_runsAsked) Send('R', asked, run); // the one before can have died with it
            return;
        }
        const auto found = m_connections.find(id);
        Connection* const one = found == m_connections.end() || found->second.isGone || found->second.isLeft ? nullptr : &found->second;
        if (kind == 'L' && payload.size() % 2 == 0) TakePorts(payload);
        else if (kind == 'R' && payload.size() == 2) TakeRun(id, payload[0] == 0 && payload[1] == 0);
        else if (kind == 'D') {
            if (!one) return;
            if (one->isEndedThere || one->waiting.size() - one->at + one->taken + payload.size() > kWindow) return void(m_problem = kWrong);
            if (one->at > kWindow) one->waiting.erase(0, std::exchange(one->at, 0));
            one->waiting += payload;
            Serve(id, *one);
        } else if (kind == 'W' && payload.size() == 4) {
            if (one) one->credit = static_cast<std::uint32_t>(std::min<std::uint64_t>(std::uint64_t{one->credit} + NumberAt(payload), kWindow));
        } else if (kind == 'E') {
            if (one) one->isEndedThere = true, Finish(id, *one);
        } else if (kind == 'C') {
            if (one) one->isLeft = true, Finish(id, *one);
        } else m_problem = kWrong;
    }

    void TakeRun(std::uint32_t id, bool isWhole) {
        const auto asked = m_runsAsked.find(id);
        if (asked == m_runsAsked.end()) return;
        const std::scoped_lock lock(m_state->mutex);
        m_state->runs[asked->second] = isWhole ? RunEnd::Ended : RunEnd::Left;
        m_runsAsked.erase(asked);
        ++m_state->changes;
    }

    void TakePorts(std::string_view payload) {
        m_isChanged = true;
        for (auto& [_, port] : m_ports) port.isInside = false;
        std::vector<unsigned short> all;
        for (size_t at = 0; at < payload.size(); at += 2) {
            unsigned short inside = 0;
            std::memcpy(&inside, payload.data() + at, sizeof inside);
            if (inside) all.push_back(inside), m_ports[inside].isInside = true; // all of them first: none takes the number of another
        }
        // What ended first, because its number is free then.
        for (auto& [_, port] : m_ports)
            if (!port.isInside && !port.isOfFile && !port.isOpened) StopListening(port);
        for (const unsigned short inside : all) {
            Port& port = m_ports[inside];
            if (port.isClosed || (m_rules.NewsOf(inside) == PortNews::Ignore && !port.isOfFile && !port.isOpened)) continue;
            OpenHere(inside, port);
            if (port.here && !std::exchange(port.wasTold, true) && m_rules.NewsOf(inside) == PortNews::Tell) m_news.push_back(inside);
        }
    }

    void OpenHere(unsigned short inside, Port& port) {
        if (port.listener != INVALID_SOCKET) return;
        m_isChanged = true;
        port.problem.clear();
        if (!port.isOfFile && !port.isOpened && std::ranges::count_if(m_ports, [](const auto& each) { return each.second.listener != INVALID_SOCKET; }) >= kOpenBySelfLimit) {
            port.problem = std::format("{} ports are open already. Open this one yourself when you need it.", kOpenBySelfLimit);
            return;
        }
        const int first = port.here ? port.here : port.wanted ? port.wanted : inside;
        port.listener = Listen(first);
        for (int number = first + 1; port.listener == INVALID_SOCKET && number <= std::min(first + kTriesOfNumbers, 65535); ++number)
            if (!m_ports.contains(static_cast<unsigned short>(number))) port.listener = Listen(number);
        if (port.listener == INVALID_SOCKET) port.listener = Listen(0);
        port.here = port.listener == INVALID_SOCKET ? 0 : static_cast<unsigned short>(PortOf(port.listener));
        if (!port.here) port.problem = "Windows gives no number for it.";
    }

    /// Keeps the number, for the next time that it listens inside.
    void StopListening(Port& port) {
        if (port.listener != INVALID_SOCKET) CloseSocket(std::exchange(port.listener, INVALID_SOCKET)), m_isChanged = true;
    }

    void TakeOrders() {
        std::vector<State::Order> orders;
        {
            const std::scoped_lock lock(m_state->mutex);
            orders.swap(m_state->orders);
        }
        for (const State::Order& order : orders) {
            if (order.kind == State::Order::Kind::EndRun) {
                m_runsAsked[++m_lastId] = order.run;
                Send('R', m_lastId, order.run);
                continue;
            }
            Port& port = m_ports[order.inside];
            port.isOpened = order.kind == State::Order::Kind::Open, port.isClosed = !port.isOpened;
            if (port.isOpened) {
                if (order.here && order.here != port.here) StopListening(port), port.here = 0, port.wanted = order.here;
                OpenHere(order.inside, port);
                continue;
            }
            StopListening(port);
            for (auto& [id, each] : m_connections)
                if (each.inside == order.inside) Drop(id, each);
            std::erase_if(m_connections, [](const auto& each) { return each.second.isGone; });
        }
    }

    std::vector<ContainerPort> ListNow() const {
        std::vector<ContainerPort> list;
        for (const auto& [inside, port] : m_ports) {
            const bool isOpen = port.listener != INVALID_SOCKET;
            if (!port.isInside && !port.isOfFile && !isOpen) continue;
            list.push_back({.inside = inside, .here = isOpen ? port.here : static_cast<unsigned short>(0), .label = m_rules.LabelOf(inside), .isInside = port.isInside, .isOfFile = port.isOfFile, .problem = port.problem});
        }
        return list;
    }

    /// The news go with the list that has their ports, because who reads them looks there.
    void Publish() {
        std::vector<ContainerPort> list = ListNow();
        const std::scoped_lock lock(m_state->mutex);
        m_state->list = std::move(list);
        m_state->news.insert(m_state->news.end(), m_news.begin(), m_news.end()), m_news.clear();
        ++m_state->changes;
    }

    static constexpr const char* kWrong = "What answers from the container is not nextbox.";

    const std::shared_ptr<State> m_state;
    const PortPlaces m_places;
    const PortRules m_rules;
    std::string m_name, m_problem;
    std::vector<unsigned short> m_news;
    std::unique_ptr<PipedProgram> m_program;
    std::shared_ptr<Inbox> m_inbox;
    std::string m_unread;
    std::map<unsigned short, Port> m_ports;
    std::map<std::uint32_t, Connection> m_connections;
    std::map<std::uint32_t, std::string> m_runsAsked;
    std::uint32_t m_lastId = 0;
#ifdef _WIN32
    std::vector<WSAPOLLFD> m_polled;
#else
    std::vector<struct pollfd> m_polled;
#endif
    /// The port or the connection of each one.
    std::vector<std::uint32_t> m_ofPolled;
    std::array<char, kDataLimit> m_part{};
    size_t m_turn = 0;
    Clock::time_point m_answersBy;
    std::vector<Clock::time_point> m_deaths;
    bool m_isReady = false, m_wasReady = false, m_isCopied = false, m_isChanged = false;
};

} // namespace

void ContainerPorts::Start(const PortPlaces& places, const PortRules& rules) {
    m_state = std::make_shared<State>();
    m_state->places = places;
    if (!m_state->bell.IsGood()) {
        m_state->isOver = true, m_state->problem = "Windows gives no connection for the ports of the container.";
        return;
    }
    std::thread([state = m_state, rules] { std::make_unique<Link>(state, rules)->Live(); }).detach();
}

unsigned long long ContainerPorts::Changes() const { return m_state ? m_state->changes.load() : 0; }

bool ContainerPorts::IsReady() const {
    if (!m_state) return false;
    const std::scoped_lock lock(m_state->mutex);
    return m_state->isReady;
}

bool ContainerPorts::IsOver() const {
    if (!m_state) return false;
    const std::scoped_lock lock(m_state->mutex);
    return m_state->isOver;
}

std::string ContainerPorts::Problem() const {
    if (!m_state) return {};
    const std::scoped_lock lock(m_state->mutex);
    return m_state->problem;
}

std::vector<ContainerPort> ContainerPorts::List() const {
    if (!m_state) return {};
    const std::scoped_lock lock(m_state->mutex);
    return m_state->list;
}

std::vector<unsigned short> ContainerPorts::TakeNews() {
    if (!m_state) return {};
    const std::scoped_lock lock(m_state->mutex);
    return std::exchange(m_state->news, {});
}

void ContainerPorts::Open(unsigned short inside, unsigned short here) {
    if (!m_state || !inside) return;
    const std::scoped_lock lock(m_state->mutex);
    m_state->orders.push_back({.kind = State::Order::Kind::Open, .inside = inside, .here = here, .run = {}});
    m_state->bell.Ring();
}

void ContainerPorts::Close(unsigned short inside) {
    if (!m_state || !inside) return;
    const std::scoped_lock lock(m_state->mutex);
    m_state->orders.push_back({.kind = State::Order::Kind::Close, .inside = inside, .run = {}});
    m_state->bell.Ring();
}

void ContainerPorts::EndRun(const std::string& run) {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    const bool isRun = run.size() <= 64 && IsName(run, "");
    m_state->runs[run] = isRun ? RunEnd::Ending : RunEnd::Left;
    ++m_state->changes;
    if (!isRun) return;
    if (!m_state->isReady) return EndByShell(m_state, run);
    m_state->orders.push_back({.kind = State::Order::Kind::EndRun, .run = run});
    m_state->bell.Ring();
}

ContainerPorts::RunEnd ContainerPorts::EndOf(const std::string& run) const {
    if (!m_state) return RunEnd::None;
    const std::scoped_lock lock(m_state->mutex);
    const auto found = m_state->runs.find(run);
    return found == m_state->runs.end() ? RunEnd::None : found->second;
}

void ContainerPorts::End() {
    if (!m_state) return;
    m_state->isEnding = true;
    m_state->bell.Ring();
    m_state.reset();
}

} // namespace next
