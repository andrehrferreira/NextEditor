#if !defined(_WIN32)

#include "remote/kept_pipe.h"
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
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

fs::path KeeperSocket(const std::string& id) {
    return RuntimeDir() / (KeeperPipe(id) + ".sock");
}

bool FillSockAddr(struct sockaddr_un& addr, const fs::path& path) {
    const std::string s = path.string();
    if (s.size() >= sizeof(addr.sun_path)) return false;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, s.c_str(), s.size());
    return true;
}

int FdFromHandle(void* handle) {
    return handle ? static_cast<int>(reinterpret_cast<intptr_t>(handle)) - 1 : -1;
}

void* HandleFromFd(int fd) {
    return fd >= 0 ? reinterpret_cast<void*>(static_cast<intptr_t>(fd + 1)) : nullptr;
}

unsigned long PeerPid(int fd) {
    if (fd < 0) return 0;
    struct ucred cred{};
    socklen_t len = sizeof(cred);
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) == 0 && cred.pid > 0) {
        return static_cast<unsigned long>(cred.pid);
    }
    return 0;
}

} // namespace

std::string KeeperPipe(const std::string& id) {
    return std::format("NextKeep-{}", id);
}

fs::path MarkOfAlone(const fs::path& store, const std::string& id) {
    return store / "keepers" / (id + ".alone");
}

KeptPipe::KeptPipe(void* pipe) : m_pipe(pipe), m_isRead(nullptr), m_isWritten(nullptr), m_stops(nullptr) {}

KeptPipe::~KeptPipe() {
    Stop();
    const int fd = FdFromHandle(m_pipe);
    if (fd >= 0) ::close(fd);
    m_pipe = nullptr;
}

void* KeptPipe::Place(const std::string& id, bool isFirst) {
    const fs::path path = KeeperSocket(id);
    struct sockaddr_un addr{};
    if (!FillSockAddr(addr, path)) return nullptr;
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return nullptr;
    if (isFirst) {
        std::error_code ec;
        fs::remove(path, ec);
    }
    if (::bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return nullptr;
    }
    ::chmod(path.c_str(), 0600);
    if (::listen(fd, 8) != 0) {
        ::close(fd);
        return nullptr;
    }
    return HandleFromFd(fd);
}

void* KeptPipe::Connect(const std::string& id) {
    const fs::path path = KeeperSocket(id);
    struct sockaddr_un addr{};
    if (!FillSockAddr(addr, path)) return nullptr;
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return nullptr;
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        ::close(fd);
        return nullptr;
    }
    return HandleFromFd(fd);
}

bool KeptPipe::IsThere(const std::string& id) {
    return fs::exists(KeeperSocket(id));
}

bool KeptPipe::WaitForWindow() {
    const int listenFd = FdFromHandle(m_pipe);
    if (listenFd < 0 || m_stops != nullptr) return false;
    const int clientFd = ::accept(listenFd, nullptr, nullptr);
    if (clientFd < 0) return false;
    ::close(listenFd);
    m_pipe = HandleFromFd(clientFd);
    return true;
}

std::optional<std::string> KeptPipe::ReadLine() {
    const int fd = FdFromHandle(m_pipe);
    if (fd < 0 || m_stops != nullptr) return std::nullopt;
    char buf[4096];
    for (;;) {
        const size_t nl = m_pending.find('\n');
        if (nl != std::string::npos) {
            std::string line = m_pending.substr(0, nl);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            m_pending.erase(0, nl + 1);
            return line;
        }
        if (m_stops != nullptr) return std::nullopt;
        struct pollfd pfd{fd, POLLIN, 0};
        const int ready = ::poll(&pfd, 1, 100);
        if (ready == 0) continue;
        if (ready < 0) {
            if (errno == EINTR) continue;
            return std::nullopt;
        }
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n <= 0) return std::nullopt;
        m_pending.append(buf, static_cast<size_t>(n));
    }
}

bool KeptPipe::Write(std::string_view text) {
    const std::scoped_lock lock(m_writes);
    const int fd = FdFromHandle(m_pipe);
    if (fd < 0 || m_stops != nullptr) return false;
    size_t sent = 0;
    while (sent < text.size()) {
        const ssize_t n = ::write(fd, text.data() + sent, text.size() - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        sent += static_cast<size_t>(n);
    }
    return true;
}

void KeptPipe::Stop() {
    m_stops = reinterpret_cast<void*>(1);
    const int fd = FdFromHandle(m_pipe);
    if (fd >= 0) ::shutdown(fd, SHUT_RDWR);
}

unsigned long KeptPipe::Window() const {
    return PeerPid(FdFromHandle(m_pipe));
}

unsigned long KeptPipe::Keeper() const {
    return PeerPid(FdFromHandle(m_pipe));
}

std::string InOneLine(std::string_view bytes) {
    std::string out;
    out.reserve(bytes.size());
    for (char c : bytes) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\0') out += "\\0";
        else out.push_back(c);
    }
    return out;
}

std::string FromOneLine(std::string_view line) {
    std::string out;
    out.reserve(line.size());
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size()) {
            const char n = line[++i];
            if (n == 'n') out.push_back('\n');
            else if (n == 'r') out.push_back('\r');
            else if (n == '0') out.push_back('\0');
            else out.push_back(n);
        } else {
            out.push_back(line[i]);
        }
    }
    return out;
}

std::string_view TakeWord(std::string_view& message) {
    while (!message.empty() && message.front() == ' ') message.remove_prefix(1);
    const size_t space = message.find(' ');
    if (space == std::string_view::npos) {
        const std::string_view word = message;
        message = {};
        return word;
    }
    const std::string_view word = message.substr(0, space);
    message.remove_prefix(space + 1);
    return word;
}

} // namespace next

#endif
