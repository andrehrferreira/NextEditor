#include "remote/kept_pipe.h"
#include "remote/channel.h"
#include <algorithm>
#include <windows.h>

namespace next {
namespace {

constexpr DWORD kMostAtOnce = 1 << 16;

std::wstring PathOf(const std::string& id) {
    const std::string name = KeeperPipe(id);
    return L"\\\\.\\pipe\\" + std::wstring(name.begin(), name.end());
}

} // namespace

std::string KeeperPipe(const std::string& id) { return "NextKeep-" + id; }

std::string InOneLine(std::string_view bytes) {
    std::string line;
    line.reserve(bytes.size() + bytes.size() / 16);
    for (const char each : bytes) {
        if (each == '\n') line += "\\n";
        else if (each == '\\') line += "\\\\";
        else line += each;
    }
    return line;
}

std::string FromOneLine(std::string_view line) {
    std::string bytes;
    bytes.reserve(line.size());
    for (size_t i = 0; i < line.size(); ++i) {
        const bool isMarked = line[i] == '\\' && i + 1 < line.size();
        if (isMarked) ++i;
        bytes += isMarked && line[i] == 'n' ? '\n' : line[i];
    }
    return bytes;
}

std::string_view TakeWord(std::string_view& message) {
    const std::string_view word = message.substr(0, message.find(' '));
    message.remove_prefix(std::min(message.size(), word.size() + 1));
    return word;
}

KeptPipe::KeptPipe(void* pipe)
    : m_pipe(pipe), m_isRead(CreateEventW(nullptr, TRUE, FALSE, nullptr)), m_isWritten(CreateEventW(nullptr, TRUE, FALSE, nullptr)), m_stops(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

KeptPipe::~KeptPipe() {
    for (const HANDLE each : {m_pipe, m_isRead, m_isWritten, m_stops})
        if (each) CloseHandle(each);
}

void* KeptPipe::Place(const std::string& id, bool isFirst) { return PlaceInPipe(KeeperPipe(id), isFirst, FILE_FLAG_OVERLAPPED); }

void* KeptPipe::Connect(const std::string& id) {
    // The keeper may know who asks, and may not act as them.
    const HANDLE pipe = CreateFileW(PathOf(id).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
    return pipe == INVALID_HANDLE_VALUE ? nullptr : pipe;
}

bool KeptPipe::IsThere(const std::string& id) { return WaitNamedPipeW(PathOf(id).c_str(), 1) || GetLastError() != ERROR_FILE_NOT_FOUND; }

template <typename Begin>
std::optional<unsigned long> KeptPipe::Finish(void* event, Begin begin) {
    if (!m_pipe || WaitForSingleObject(m_stops, 0) == WAIT_OBJECT_0) return std::nullopt;
    OVERLAPPED work{};
    work.hEvent = event;
    ResetEvent(event);
    if (!begin(&work) && GetLastError() != ERROR_IO_PENDING) {
        if (GetLastError() != ERROR_PIPE_CONNECTED) return std::nullopt;
        return 0; // the window came before anybody waited for it
    }
    const HANDLE either[] = {event, m_stops};
    if (WaitForMultipleObjects(2, either, FALSE, INFINITE) != WAIT_OBJECT_0) CancelIoEx(m_pipe, &work);
    DWORD size = 0;
    // Windows uses these places until the work is known to have ended.
    if (!GetOverlappedResult(m_pipe, &work, &size, TRUE)) return std::nullopt;
    return size;
}

bool KeptPipe::WaitForWindow() {
    return Finish(m_isRead, [&](OVERLAPPED* work) { return ConnectNamedPipe(m_pipe, work); }).has_value();
}

std::optional<std::string> KeptPipe::ReadLine() {
    char block[8192];
    for (size_t looked = 0;;) {
        if (const size_t end = m_pending.find('\n', looked); end != std::string::npos) {
            std::string line = m_pending.substr(0, end);
            m_pending.erase(0, end + 1);
            return line;
        }
        looked = m_pending.size();
        const auto read = Finish(m_isRead, [&](OVERLAPPED* work) { return ReadFile(m_pipe, block, sizeof block, nullptr, work); });
        if (!read || !*read) return std::nullopt;
        m_pending.append(block, *read);
    }
}

bool KeptPipe::Write(std::string_view text) {
    const std::scoped_lock lock(m_writes);
    while (!text.empty()) {
        const auto written = Finish(m_isWritten, [&](OVERLAPPED* work) { return WriteFile(m_pipe, text.data(), static_cast<DWORD>(std::min<size_t>(text.size(), kMostAtOnce)), nullptr, work); });
        if (!written || !*written) return false;
        text.remove_prefix(*written);
    }
    return true;
}

void KeptPipe::Stop() { SetEvent(m_stops); }

std::filesystem::path MarkOfAlone(const std::filesystem::path& store, const std::string& id) { return store / "host/keep" / (id + ".alone"); }

unsigned long KeptPipe::Window() const {
    ULONG process = 0;
    return GetNamedPipeClientProcessId(m_pipe, &process) ? process : 0;
}

unsigned long KeptPipe::Keeper() const {
    ULONG process = 0;
    return GetNamedPipeServerProcessId(m_pipe, &process) ? process : 0;
}

} // namespace next
