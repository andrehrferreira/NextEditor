#include "remote/channel.h"
#include "platform/files.h"
#include "platform/places.h"
#include "platform/procfs_linux.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <csignal>
#include <poll.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <utility>

namespace next {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

/// The editors that talk to each other. The name of a socket ends with the process of its editor.
struct EditorKind {
    std::string_view editor, pipe;
};
constexpr EditorKind kEditors[] = {{kOwnEditor, "NextEditor-"}, {"UzEditor", "UzEngine-Editor-"}};
constexpr const char* kHostName = "NextHost-";
constexpr size_t kHostIdSize = 16;
/// Time that another program has to give a place in its socket.
constexpr auto kPipeWait = std::chrono::milliseconds(2000);
/// A line longer than this is a mistake.
constexpr size_t kLongestLine = 1 << 24;
constexpr const char* kNoAnswer = R"({"error":"There was no answer in time. The program may be busy, or waiting for the person"})";

/// Folder of the sockets, which only this user can enter. Empty when it cannot be made, or when somebody else has it: in /tmp
/// anybody can make a folder with that name first. python/nexteditor.py finds it by the same rule.
fs::path FolderOfSockets() {
    const fs::path runtime = PathFrom(Variable("XDG_RUNTIME_DIR"));
    const fs::path folder = runtime.is_absolute() ? runtime / "nexteditor" : fs::path("/tmp/nexteditor-" + std::to_string(getuid()));
    mkdir(folder.c_str(), 0700);
    struct stat found{};
    const bool isOwn = lstat(folder.c_str(), &found) == 0 && S_ISDIR(found.st_mode) && found.st_uid == getuid() && (found.st_mode & 07777) == 0700;
    return isOwn ? folder : fs::path();
}

/// False when the name does not fit in the 108 letters that Linux gives to it.
bool AddressOf(const fs::path& file, sockaddr_un& address) {
    const std::string path = file.string();
    address = {};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof address.sun_path) return false;
    std::memcpy(address.sun_path, path.c_str(), path.size());
    return true;
}

/// The other side, when it is a program of this user.
bool IsOfThisUser(int socket, unsigned long& process) {
    ucred other{};
    socklen_t size = sizeof other;
    if (getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &other, &size) != 0 || other.uid != getuid()) return false;
    process = static_cast<unsigned long>(other.pid);
    return true;
}

/// Waits until the socket can go on. False when the moment to give up came first, and there is none for max().
bool Await(int socket, short what, Clock::time_point giveUp) {
    while (true) {
        int left = -1;
        if (giveUp != Clock::time_point::max()) left = static_cast<int>(std::clamp<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(giveUp - Clock::now()).count(), 0, INT32_MAX));
        pollfd one{socket, what, 0};
        const int ready = poll(&one, 1, left);
        if (ready > 0) return true;
        if (ready == 0 || errno != EINTR) return false;
    }
}

bool WriteAll(int socket, const std::string& text, Clock::time_point giveUp) {
    for (size_t from = 0; from < text.size();) {
        const ssize_t written = send(socket, text.data() + from, text.size() - from, MSG_NOSIGNAL | MSG_DONTWAIT);
        if (written >= 0) from += static_cast<size_t>(written);
        else if (errno == EAGAIN) {
            if (!Await(socket, POLLOUT, giveUp)) return false;
        } else if (errno != EINTR) return false;
    }
    return true;
}

/// Next line of a program. Nothing when it left, or when the moment to give up came.
std::optional<std::string> ReadLine(int socket, std::string& pending, Clock::time_point giveUp) {
    for (size_t looked = 0;;) {
        if (const size_t end = pending.find('\n', looked); end != std::string::npos) {
            std::string line = pending.substr(0, end);
            pending.erase(0, end + 1);
            return line;
        }
        looked = pending.size();
        char block[8192];
        if (looked > kLongestLine || !Await(socket, POLLIN, giveUp)) return std::nullopt;
        const ssize_t read = recv(socket, block, sizeof block, 0);
        if (read > 0) pending.append(block, static_cast<size_t>(read));
        else if (read == 0 || (errno != EINTR && errno != EAGAIN)) return std::nullopt;
    }
}

/// A socket that is connected to the one with this file, or -1.
int Connect(const fs::path& file, std::chrono::milliseconds patience) {
    sockaddr_un address;
    if (!AddressOf(file, address)) return -1;
    const int socket = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (socket < 0) return -1;
    const auto giveUp = Clock::now() + patience;
    // Linux says EAGAIN while the other one has no place, and nothing tells when it has one again.
    while (connect(socket, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
        if ((errno != EAGAIN && errno != EINTR) || Clock::now() > giveUp) {
            const int problem = errno;
            close(socket);
            errno = problem;
            return -1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return socket;
}

std::string PipeOf(const EditorKind& kind, unsigned long process) { return std::string(kind.pipe) + std::to_string(process); }

/// If the program of a process has the name of an editor, in small or big letters. Another build of it can have more after a _,
/// such as nexteditor_new.
bool HasNameOf(std::string_view editor, unsigned long process) {
    const std::string name = ProgramOf(process).stem().string();
    return strncasecmp(name.c_str(), editor.data(), editor.size()) == 0 && (name.size() == editor.size() || name[editor.size()] == '_');
}

/// SHA-256, as 64 letters of hexadecimal. @ref NIST FIPS 180-4
std::string Sha256(std::string text) {
    constexpr uint32_t kRounds[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    std::array<uint32_t, 8> state = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint64_t bits = static_cast<uint64_t>(text.size()) * 8;
    text += '\x80';
    while (text.size() % 64 != 56) text += '\0';
    for (int i = 7; i >= 0; --i) text += static_cast<char>(bits >> (i * 8));
    for (size_t block = 0; block < text.size(); block += 64) {
        uint32_t words[64];
        for (size_t i = 0; i < 16; ++i) {
            words[i] = 0;
            for (size_t byte = 0; byte < 4; ++byte) words[i] = words[i] << 8 | static_cast<unsigned char>(text[block + i * 4 + byte]);
        }
        for (size_t i = 16; i < 64; ++i)
            words[i] = words[i - 16] + (std::rotr(words[i - 15], 7) ^ std::rotr(words[i - 15], 18) ^ (words[i - 15] >> 3)) + words[i - 7] + (std::rotr(words[i - 2], 17) ^ std::rotr(words[i - 2], 19) ^ (words[i - 2] >> 10));
        auto [a, b, c, d, e, f, g, h] = state;
        for (size_t i = 0; i < 64; ++i) {
            const uint32_t one = h + (std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25)) + ((e & f) ^ (~e & g)) + kRounds[i] + words[i];
            const uint32_t two = (std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g, g = f, f = e, e = d + one, d = c, c = b, b = a, a = one + two;
        }
        const std::array<uint32_t, 8> added = {a, b, c, d, e, f, g, h};
        for (size_t i = 0; i < 8; ++i) state[i] += added[i];
    }
    std::string hex;
    for (const uint32_t word : state)
        for (int shift = 28; shift >= 0; shift -= 4) hex += "0123456789abcdef"[word >> shift & 15];
    return hex;
}

} // namespace

void RemoteRequest::Answer(std::string line) {
    const std::scoped_lock lock(m_mutex);
    m_answer = std::move(line);
    m_arrived.notify_one();
}

std::optional<std::string> RemoteRequest::Wait(double seconds) {
    std::unique_lock lock(m_mutex);
    m_arrived.wait_for(lock, std::chrono::duration<double>(seconds), [this] { return m_answer.has_value(); });
    return std::exchange(m_answer, std::nullopt);
}

struct RemoteChannel::State {
    std::mutex mutex;
    std::vector<std::shared_ptr<RemoteRequest>> requests;
    std::function<void()> arrived;
    std::atomic<int> clients = 0;
    std::atomic<double> patience = 120;
    /// The program is closing, so nobody takes the requests any more.
    bool isClosed = false;
    /// The socket that takes the programs, and its file.
    int listening = -1;
    fs::path file;

    bool Add(const std::shared_ptr<RemoteRequest>& request) {
        const std::scoped_lock lock(mutex);
        if (isClosed) return false;
        requests.push_back(request);
        arrived();
        return true;
    }

    void Serve(int socket, unsigned long process) {
        ++clients;
        std::string pending;
        while (std::optional<std::string> line = ReadLine(socket, pending, Clock::time_point::max())) {
            const auto request = std::make_shared<RemoteRequest>(std::move(*line), process);
            if (!Add(request) || !WriteAll(socket, request->Wait(patience).value_or(kNoAnswer) + "\n", Clock::time_point::max())) break;
            request->MarkSent();
        }
        --clients;
        close(socket);
    }
};

RemoteChannel::~RemoteChannel() {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    m_state->isClosed = true;
    m_state->arrived = nullptr;
    if (m_state->listening < 0) return;
    unlink(m_state->file.c_str());
    shutdown(m_state->listening, SHUT_RDWR); // wakes the thread that waits for a program, which closes it
}

bool RemoteChannel::Open(const std::string& pipeName, std::function<void()> arrived) {
    m_state = std::make_shared<State>();
    m_state->arrived = std::move(arrived);
    const fs::path folder = FolderOfSockets();
    sockaddr_un address;
    const fs::path file = folder / PathFrom(pipeName), unready = folder / ("." + std::to_string(getpid()));
    if (folder.empty() || !AddressOf(file, address) || !AddressOf(unready, address)) return false;
    const int listening = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listening < 0) return false;
    // It listens before it gets its name. Others take a file that nobody listens at for one that was left, and remove it.
    unlink(unready.c_str());
    const bool listens = bind(listening, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0 && listen(listening, SOMAXCONN) == 0;
    const auto named = [&] { return link(unready.c_str(), file.c_str()) == 0; };
    bool isOpen = listens && named();
    if (listens && !isOpen && errno == EEXIST) {
        const int other = Connect(file, kPipeWait);
        // A file that nobody listens at is what a process left that ended without closing.
        if (other >= 0) close(other);
        else if (errno == ECONNREFUSED) unlink(file.c_str()), isOpen = named();
    }
    unlink(unready.c_str());
    if (!isOpen) {
        close(listening);
        return false;
    }
    m_state->listening = listening, m_state->file = file;
    std::thread([state = m_state, listening] {
        while (true) {
            const int socket = accept4(listening, nullptr, nullptr, SOCK_CLOEXEC);
            unsigned long process = 0;
            if (socket >= 0) {
                if (IsOfThisUser(socket, process)) std::thread([state, socket, process] { state->Serve(socket, process); }).detach();
                else close(socket);
                continue;
            }
            const int problem = errno;
            {
                const std::scoped_lock lock(state->mutex);
                if (state->isClosed) break;
            }
            if (problem != EINTR && problem != ECONNABORTED) std::this_thread::sleep_for(std::chrono::milliseconds(100)); // too many are open
        }
        close(listening);
    }).detach();
    return true;
}

std::vector<std::shared_ptr<RemoteRequest>> RemoteChannel::Take() {
    if (!m_state) return {};
    const std::scoped_lock lock(m_state->mutex);
    return std::exchange(m_state->requests, {});
}

int RemoteChannel::Clients() const { return m_state ? m_state->clients.load() : 0; }
void RemoteChannel::SetPatience(double seconds) {
    if (m_state) m_state->patience = seconds;
}

// ─── Asking another program ─────────────────────────────────────────────────

std::string EditorPipe(unsigned long process) { return PipeOf(kEditors[0], process); }

std::string HostIdOf(const fs::path& store) {
    if (store.empty()) return {};
    std::string path = PathText(fs::absolute(store).lexically_normal());
    while (path.ends_with('/')) path.pop_back();
    for (char& letter : path)
        if (letter >= 'A' && letter <= 'Z') letter += 'a' - 'A';
    return Sha256(std::move(path)).substr(0, kHostIdSize);
}

std::string HostPipe(const std::string& id) { return kHostName + id; }

PipeAnswer AskPipe(const std::string& name, const std::string& line, double seconds) {
    PipeAnswer answer;
    const auto giveUp = seconds <= 0 ? Clock::time_point::max() : Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(seconds));
    const fs::path folder = FolderOfSockets();
    const int socket = folder.empty() ? -1 : Connect(folder / PathFrom(name), kPipeWait);
    if (socket < 0) return answer;
    unsigned long process = 0;
    if (IsOfThisUser(socket, process)) {
        answer.process = process;
        std::string pending;
        if (WriteAll(socket, line + "\n", giveUp)) answer.line = ReadLine(socket, pending, giveUp);
    }
    close(socket);
    return answer;
}

fs::path ProgramOf(unsigned long process) { return process ? ExeOf(static_cast<pid_t>(process)) : fs::path(); }

// ─── The other editors ──────────────────────────────────────────────────────

std::vector<ListeningEditor> ListeningEditors() {
    std::vector<ListeningEditor> found;
    const fs::path folder = FolderOfSockets();
    if (folder.empty()) return found;
    std::error_code problem;
    for (fs::directory_iterator each(folder, problem); !problem && each != fs::directory_iterator(); each.increment(problem)) {
        const std::string name = each->path().filename().string();
        for (const EditorKind& kind : kEditors) {
            if (!name.starts_with(kind.pipe)) continue;
            const unsigned long process = std::strtoul(name.c_str() + kind.pipe.size(), nullptr, 10);
            if (!process || PipeOf(kind, process) != name) continue;
            // Its process ended and left the file behind.
            if (kill(static_cast<pid_t>(process), 0) != 0 && errno == ESRCH) unlink(each->path().c_str());
            else if (!std::ranges::contains(found, process, &ListeningEditor::process) && HasNameOf(kind.editor, process)) found.push_back({process, std::string(kind.editor)});
        }
    }
    std::ranges::sort(found, {}, &ListeningEditor::process);
    return found;
}

bool IsEditor(unsigned long process) { return HasNameOf(kOwnEditor, process); }

std::optional<std::string> AskEditor(const ListeningEditor& editor, const std::string& line) {
    const auto kind = std::ranges::find(kEditors, editor.editor, &EditorKind::editor);
    return kind == std::end(kEditors) ? std::nullopt : AskPipe(PipeOf(*kind, editor.process), line, 0).line;
}

} // namespace next
