#if !defined(_WIN32)

#include "remote/channel.h"
#include "platform/files.h"
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <mutex>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace next {
namespace {

namespace fs = std::filesystem;

fs::path RuntimeDir() {
    fs::path dir;
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) {
        dir = fs::path(xdg) / "nexteditor";
    } else {
        dir = fs::path("/tmp") / ("nexteditor-" + std::to_string(::getuid()));
    }
    std::error_code ec;
    fs::create_directories(dir, ec);
    ::chmod(dir.c_str(), 0700);
    return dir;
}

fs::path SocketPathFor(const std::string& name) {
    std::string clean = name;
    for (char& c : clean) {
        if (c == '/' || c == '\\') c = '_';
    }
    return RuntimeDir() / (clean + ".sock");
}

unsigned long PeerPid(int fd) {
    struct ucred cred{};
    socklen_t len = sizeof(cred);
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 && cred.pid > 0) {
        return static_cast<unsigned long>(cred.pid);
    }
    return 0;
}

bool FillSockAddr(struct sockaddr_un& addr, const fs::path& path) {
    const std::string s = path.string();
    if (s.size() >= sizeof(addr.sun_path)) return false;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, s.c_str(), s.size());
    return true;
}

} // namespace

void RemoteRequest::Answer(std::string line) {
    {
        const std::scoped_lock lock(m_mutex);
        m_answer = std::move(line);
    }
    m_arrived.notify_all();
}

std::optional<std::string> RemoteRequest::Wait(double seconds) {
    std::unique_lock lock(m_mutex);
    if (seconds <= 0) {
        m_arrived.wait(lock, [this] { return m_answer.has_value(); });
    } else {
        const auto wait = std::chrono::duration<double>(seconds);
        m_arrived.wait_for(lock, wait, [this] { return m_answer.has_value(); });
    }
    return m_answer;
}

struct RemoteChannel::State {
    int listenFd = -1;
    fs::path sockPath;
    std::atomic<bool> stopping = false;
    std::atomic<int> clients = 0;
    std::atomic<double> patience = 30.0;
    std::function<void()> arrived;
    std::mutex mutex;
    std::vector<std::shared_ptr<RemoteRequest>> queue;
    std::thread acceptThread;

    void Stop() {
        stopping = true;
        if (listenFd >= 0) {
            ::shutdown(listenFd, SHUT_RDWR);
            ::close(listenFd);
            listenFd = -1;
        }
        if (acceptThread.joinable()) acceptThread.join();
        if (!sockPath.empty()) {
            std::error_code ec;
            fs::remove(sockPath, ec);
            sockPath.clear();
        }
    }

    void HandleClient(int fd) {
        ++clients;
        const unsigned long pid = PeerPid(fd);
        std::string buf;
        char chunk[4096];
        while (!stopping) {
            size_t nl = buf.find('\n');
            while (nl == std::string::npos) {
                const ssize_t n = ::read(fd, chunk, sizeof(chunk));
                if (n <= 0) {
                    if (n < 0 && errno == EINTR) continue;
                    ::close(fd);
                    --clients;
                    return;
                }
                buf.append(chunk, static_cast<size_t>(n));
                nl = buf.find('\n');
            }
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty()) continue;

            auto req = std::make_shared<RemoteRequest>(std::move(line), pid);
            {
                const std::scoped_lock lock(mutex);
                queue.push_back(req);
            }
            if (arrived) arrived();
            if (auto answer = req->Wait(patience.load())) {
                std::string out = *answer;
                if (out.empty() || out.back() != '\n') out.push_back('\n');
                size_t sent = 0;
                bool ok = true;
                while (sent < out.size()) {
                    const ssize_t n = ::write(fd, out.data() + sent, out.size() - sent);
                    if (n < 0) {
                        if (errno == EINTR) continue;
                        ok = false;
                        break;
                    }
                    sent += static_cast<size_t>(n);
                }
                req->MarkSent();
                if (!ok) break;
            }
        }
        ::close(fd);
        --clients;
    }

    void AcceptLoop() {
        while (!stopping) {
            struct pollfd pfd{listenFd, POLLIN, 0};
            const int ready = ::poll(&pfd, 1, 200);
            if (ready <= 0) continue;
            const int clientFd = ::accept(listenFd, nullptr, nullptr);
            if (clientFd < 0) continue;
            std::thread([this, clientFd] { HandleClient(clientFd); }).detach();
        }
    }
};

RemoteChannel::~RemoteChannel() {
    if (m_state) m_state->Stop();
}

bool RemoteChannel::Open(const std::string& name, std::function<void()> arrived) {
    if (m_state) m_state->Stop();
    const fs::path sockPath = SocketPathFor(name);
    struct sockaddr_un addr{};
    if (!FillSockAddr(addr, sockPath)) return false;

    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return false;

    std::error_code ec;
    fs::remove(sockPath, ec);
    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return false;
    }
    ::chmod(sockPath.c_str(), 0600);
    if (::listen(fd, 16) != 0) {
        ::close(fd);
        fs::remove(sockPath, ec);
        return false;
    }

    auto state = std::make_shared<State>();
    state->listenFd = fd;
    state->sockPath = sockPath;
    state->arrived = std::move(arrived);
    state->acceptThread = std::thread([state] { state->AcceptLoop(); });
    m_state = std::move(state);
    return true;
}

std::vector<std::shared_ptr<RemoteRequest>> RemoteChannel::Take() {
    if (!m_state) return {};
    const std::scoped_lock lock(m_state->mutex);
    auto out = std::move(m_state->queue);
    m_state->queue.clear();
    return out;
}

int RemoteChannel::Clients() const {
    return m_state ? m_state->clients.load() : 0;
}

void RemoteChannel::SetPatience(double seconds) {
    if (m_state) m_state->patience = seconds;
}

void* PlaceInPipe(const std::string& name, bool isFirst, unsigned long /*flags*/) {
    const fs::path sockPath = SocketPathFor(name);
    struct sockaddr_un addr{};
    if (!FillSockAddr(addr, sockPath)) return nullptr;
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return nullptr;
    if (isFirst) {
        std::error_code ec;
        fs::remove(sockPath, ec);
    }
    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return nullptr;
    }
    ::chmod(sockPath.c_str(), 0600);
    if (::listen(fd, 8) != 0) {
        ::close(fd);
        return nullptr;
    }
    return reinterpret_cast<void*>(static_cast<intptr_t>(fd + 1));
}

std::string EditorPipe(unsigned long process) {
    return std::format("NextEditor-{}", process);
}

std::string HostIdOf(const fs::path& store) {
    if (store.empty()) return {};
    std::string normalized = PathText(store.lexically_normal());
    std::ranges::transform(normalized, normalized.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    uint64_t hash = 14695981039346656037ull;
    for (char c : normalized) hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
    return std::format("{:016x}", hash);
}

std::string HostPipe(const std::string& id) {
    return std::format("NextHost-{}", id);
}

PipeAnswer AskPipe(const std::string& name, const std::string& line, double seconds) {
    PipeAnswer answer;
    const fs::path sockPath = SocketPathFor(name);
    struct sockaddr_un addr{};
    if (!FillSockAddr(addr, sockPath)) return answer;

    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return answer;
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return answer;
    }
    answer.process = PeerPid(fd);

    std::string payload = line;
    if (payload.empty() || payload.back() != '\n') payload.push_back('\n');
    size_t sent = 0;
    while (sent < payload.size()) {
        const ssize_t n = ::write(fd, payload.data() + sent, payload.size() - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return answer;
        }
        sent += static_cast<size_t>(n);
    }

    std::string response;
    char buf[4096];
    const auto deadline = seconds > 0 ? std::chrono::steady_clock::now() + std::chrono::duration<double>(seconds) : std::chrono::steady_clock::time_point::max();
    for (;;) {
        int timeoutMs = -1;
        if (seconds > 0) {
            const auto rem = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now()).count();
            if (rem <= 0) break;
            timeoutMs = static_cast<int>(rem);
        }
        struct pollfd pfd{fd, POLLIN, 0};
        const int ready = ::poll(&pfd, 1, timeoutMs);
        if (ready <= 0) break;
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n <= 0) break;
        response.append(buf, static_cast<size_t>(n));
        if (response.find('\n') != std::string::npos) break;
    }
    ::close(fd);

    const size_t nl = response.find('\n');
    if (nl != std::string::npos) {
        std::string first = response.substr(0, nl);
        if (!first.empty() && first.back() == '\r') first.pop_back();
        answer.line = std::move(first);
    } else if (!response.empty()) {
        answer.line = std::move(response);
    }
    return answer;
}

fs::path ProgramOf(unsigned long process) {
    if (process == 0) return {};
    std::error_code ec;
    const fs::path exe = fs::read_symlink(fs::path("/proc") / std::to_string(process) / "exe", ec);
    return ec ? fs::path{} : exe;
}

std::vector<ListeningEditor> ListeningEditors() {
    std::vector<ListeningEditor> out;
    std::error_code ec;
    const fs::path dir = RuntimeDir();
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("NextEditor-") || !name.ends_with(".sock")) continue;
        const std::string pidText = name.substr(11, name.size() - 16);
        const unsigned long pid = std::strtoul(pidText.c_str(), nullptr, 10);
        if (pid == 0 || !IsEditor(pid)) continue;
        out.push_back({pid, std::string(kOwnEditor)});
    }
    return out;
}

bool IsEditor(unsigned long process) {
    const fs::path exe = ProgramOf(process);
    if (exe.empty()) return false;
    std::string stem = exe.stem().string();
    std::ranges::transform(stem, stem.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return stem == "nexteditor" || stem == "nexteditor-host-linux";
}

std::optional<std::string> AskEditor(const ListeningEditor& editor, const std::string& line) {
    return AskPipe(EditorPipe(editor.process), line, 0).line;
}

} // namespace next

#endif
