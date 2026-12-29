#include "remote/channel.h"
#include "platform/process.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cwchar>
#include <filesystem>
#include <thread>
#include <utility>
#include <windows.h>

#include <bcrypt.h>
#include <sddl.h>

namespace next {
namespace {

constexpr std::wstring_view kPipes = L"\\\\.\\pipe\\";
/// The editors that talk to each other. The name of a pipe ends with the process of its editor.
struct EditorKind {
    std::string_view editor, pipe;
};
constexpr EditorKind kEditors[] = {{kOwnEditor, "NextEditor-"}, {"UzEditor", "UzEngine-Editor-"}};
constexpr const char* kHostName = "NextHost-";
constexpr size_t kHostIdSize = 16;
constexpr DWORD kPipeSize = 1 << 16;
/// Bytes for the names of all pipes. A computer that is full of programs has a thousand of them, with 150 bytes each.
constexpr size_t kPlaceForPipes = 1 << 21;
/// Milliseconds that another program has to give a place in its pipe.
constexpr DWORD kPipeWait = 2000;
/// A line longer than this is a mistake.
constexpr size_t kLongestLine = 1 << 24;
constexpr const char* kNoAnswer = R"({"error":"There was no answer in time. The program may be busy, or waiting for the person"})";

/// Lets only this user in. Empty when Windows does not say who that is.
std::wstring OnlyThisUser() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    alignas(TOKEN_USER) unsigned char buffer[256];
    DWORD size = 0;
    wchar_t* user = nullptr;
    std::wstring rule;
    if (GetTokenInformation(token, TokenUser, buffer, sizeof buffer, &size) && ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer)->User.Sid, &user))
        rule = std::wstring(L"D:P(A;;GA;;;") + user + L")";
    LocalFree(user);
    CloseHandle(token);
    return rule;
}

HANDLE CreatePipeOf(const std::wstring& name, const std::wstring& rule, bool isFirst, DWORD flags = 0) {
    SECURITY_ATTRIBUTES security{sizeof security, nullptr, FALSE};
    if (rule.empty() || !ConvertStringSecurityDescriptorToSecurityDescriptorW(rule.c_str(), SDDL_REVISION_1, &security.lpSecurityDescriptor, nullptr)) return INVALID_HANDLE_VALUE;
    // Bytes, and calls that wait, are what a pipe has when nothing is said.
    const HANDLE pipe = CreateNamedPipeW(name.c_str(), PIPE_ACCESS_DUPLEX | flags | (isFirst ? FILE_FLAG_FIRST_PIPE_INSTANCE : 0), PIPE_REJECT_REMOTE_CLIENTS, PIPE_UNLIMITED_INSTANCES, kPipeSize, kPipeSize, 0, &security);
    LocalFree(security.lpSecurityDescriptor);
    return pipe;
}

std::wstring PathOf(const std::string& name) { return std::wstring(kPipes) + std::filesystem::path(std::u8string(name.begin(), name.end())).wstring(); }

std::string PipeOf(const EditorKind& kind, unsigned long process) { return std::string(kind.pipe) + std::to_string(process); }

/// If the program of a process has the name of an editor, in small or big letters. Another build of it can have more after a _,
/// such as nexteditor_new.exe.
bool HasNameOf(std::string_view editor, unsigned long process) {
    const std::wstring name = ProgramOf(process).stem().wstring();
    return _wcsnicmp(name.c_str(), std::wstring(editor.begin(), editor.end()).c_str(), editor.size()) == 0 && (name.size() == editor.size() || name[editor.size()] == L'_');
}

/// The pipes of all programs. Windows gives a long list in parts, and continues after as many names as it gave: when a pipe of any
/// program goes away between two parts, one that is still there is left out. So the place for the list holds all of it at once.
std::vector<std::wstring> PipeNames() {
    std::vector<std::wstring> names;
    const HANDLE folder = CreateFileW(std::wstring(kPipes).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (folder == INVALID_HANDLE_VALUE) return names;
    std::vector<uint64_t> list(kPlaceForPipes / sizeof(uint64_t));
    while (GetFileInformationByHandleEx(folder, FileFullDirectoryInfo, list.data(), static_cast<DWORD>(kPlaceForPipes)))
        for (const auto* at = reinterpret_cast<const unsigned char*>(list.data());;) {
            const auto* pipe = reinterpret_cast<const FILE_FULL_DIR_INFO*>(at);
            names.emplace_back(pipe->FileName, pipe->FileNameLength / sizeof(wchar_t));
            if (!pipe->NextEntryOffset) break;
            at += pipe->NextEntryOffset;
        }
    CloseHandle(folder);
    return names;
}

bool WriteAll(HANDLE pipe, const std::string& text) {
    for (size_t from = 0; from < text.size();) {
        DWORD written = 0;
        if (!WriteFile(pipe, text.data() + from, static_cast<DWORD>(std::min<size_t>(text.size() - from, kPipeSize)), &written, nullptr)) return false;
        from += written;
    }
    return true;
}

/// Next line of a program. Nothing when it left.
std::optional<std::string> ReadLine(HANDLE pipe, std::string& pending) {
    for (size_t looked = 0;;) {
        if (const size_t end = pending.find('\n', looked); end != std::string::npos) {
            std::string line = pending.substr(0, end);
            pending.erase(0, end + 1);
            return line;
        }
        looked = pending.size();
        char block[8192];
        DWORD read = 0;
        if (looked > kLongestLine || !ReadFile(pipe, block, sizeof block, &read, nullptr) || !read) return std::nullopt;
        pending.append(block, read);
    }
}

/// The end of a pipe of who asks. Every step of it has to be done by the same moment.
class Caller {
public:
    Caller(const std::wstring& name, double seconds) : m_isPatient(seconds <= 0), m_giveUp(GetTickCount64() + static_cast<ULONGLONG>(std::max(0.0, seconds) * 1000)) {
        const ULONGLONG noPlace = GetTickCount64() + kPipeWait;
        while (true) {
            m_pipe = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr);
            if (m_pipe != INVALID_HANDLE_VALUE || GetLastError() != ERROR_PIPE_BUSY || GetTickCount64() > noPlace) return;
            WaitNamedPipeW(name.c_str(), 100);
        }
    }
    ~Caller() {
        if (IsOpen()) CloseHandle(m_pipe);
        CloseHandle(m_event);
    }
    Caller(const Caller&) = delete;
    Caller& operator=(const Caller&) = delete;

    bool IsOpen() const { return m_pipe != INVALID_HANDLE_VALUE; }
    HANDLE Pipe() const { return m_pipe; }

    bool Write(const std::string& text) {
        for (size_t from = 0; from < text.size();) {
            const DWORD written = Finish([&](OVERLAPPED* work) { return WriteFile(m_pipe, text.data() + from, static_cast<DWORD>(std::min<size_t>(text.size() - from, kPipeSize)), nullptr, work); });
            if (!written) return false;
            from += written;
        }
        return true;
    }

    std::optional<std::string> ReadLine() {
        std::string line;
        char block[8192];
        while (line.size() <= kLongestLine) {
            const DWORD read = Finish([&](OVERLAPPED* work) { return ::ReadFile(m_pipe, block, sizeof block, nullptr, work); });
            if (!read) return std::nullopt;
            line.append(block, read);
            if (line.ends_with('\n')) return line.pop_back(), line; // one request has one line of answer
        }
        return std::nullopt;
    }

private:
    /// Bytes that went through, 0 when the other side left or the time is over.
    template <typename Begin>
    DWORD Finish(Begin begin) {
        OVERLAPPED work{};
        work.hEvent = m_event;
        DWORD size = 0;
        if (!begin(&work) && GetLastError() != ERROR_IO_PENDING) return 0;
        const ULONGLONG now = GetTickCount64();
        const DWORD left = m_isPatient ? INFINITE : static_cast<DWORD>(m_giveUp > now ? m_giveUp - now : 0);
        if (GetOverlappedResultEx(m_pipe, &work, &size, left, FALSE)) return size;
        // Windows writes in these places until the work is known to have ended.
        if (GetLastError() == WAIT_TIMEOUT || GetLastError() == WAIT_IO_COMPLETION || GetLastError() == ERROR_IO_INCOMPLETE) CancelIoEx(m_pipe, &work), GetOverlappedResult(m_pipe, &work, &size, TRUE);
        return 0;
    }

    HANDLE m_pipe = INVALID_HANDLE_VALUE;
    HANDLE m_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    bool m_isPatient;
    ULONGLONG m_giveUp;
};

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

    bool Add(const std::shared_ptr<RemoteRequest>& request) {
        const std::scoped_lock lock(mutex);
        if (isClosed) return false;
        requests.push_back(request);
        arrived();
        return true;
    }

    void Serve(HANDLE pipe) {
        ++clients;
        std::string pending;
        ULONG process = 0;
        GetNamedPipeClientProcessId(pipe, &process);
        while (std::optional<std::string> line = ReadLine(pipe, pending)) {
            const auto request = std::make_shared<RemoteRequest>(std::move(*line), process);
            if (!Add(request) || !WriteAll(pipe, request->Wait(patience).value_or(kNoAnswer) + "\n")) break;
            FlushFileBuffers(pipe);
            request->MarkSent();
        }
        --clients;
        DisconnectNamedPipe(pipe);
        CloseHandle(pipe);
    }
};

RemoteChannel::~RemoteChannel() {
    if (!m_state) return;
    const std::scoped_lock lock(m_state->mutex);
    m_state->isClosed = true;
    m_state->arrived = nullptr;
}

bool RemoteChannel::Open(const std::string& pipeName, std::function<void()> arrived) {
    m_state = std::make_shared<State>();
    m_state->arrived = std::move(arrived);
    const std::wstring name = PathOf(pipeName), rule = OnlyThisUser();
    const HANDLE first = CreatePipeOf(name, rule, true);
    if (first == INVALID_HANDLE_VALUE) return false;
    std::thread([state = m_state, name, rule, first] {
        for (HANDLE pipe = first; pipe != INVALID_HANDLE_VALUE;) {
            const bool isConnected = ConnectNamedPipe(pipe, nullptr) || GetLastError() == ERROR_PIPE_CONNECTED;
            // The next place comes first. Without one, the pipe and with it this editor would not be there after a short request.
            const HANDLE next = CreatePipeOf(name, rule, false);
            if (isConnected) std::thread([state, pipe] { state->Serve(pipe); }).detach();
            else CloseHandle(pipe);
            pipe = next;
        }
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

void* PlaceInPipe(const std::string& name, bool isFirst, unsigned long flags) {
    const HANDLE pipe = CreatePipeOf(PathOf(name), OnlyThisUser(), isFirst, flags);
    return pipe == INVALID_HANDLE_VALUE ? nullptr : pipe;
}

// ─── Asking another program ─────────────────────────────────────────────────

std::string EditorPipe(unsigned long process) { return PipeOf(kEditors[0], process); }

std::string HostIdOf(const std::filesystem::path& store) {
    if (store.empty()) return {};
    std::wstring path = std::filesystem::absolute(store).lexically_normal().generic_wstring();
    while (path.ends_with(L'/')) path.pop_back();
    LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, path.c_str(), static_cast<int>(path.size()), path.data(), static_cast<int>(path.size()), nullptr, nullptr, 0);
    std::u8string text = std::filesystem::path(path).u8string();
    unsigned char hash[32] = {};
    BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, reinterpret_cast<unsigned char*>(text.data()), static_cast<ULONG>(text.size()), hash, sizeof hash);
    std::string id;
    for (const unsigned char byte : hash) id += "0123456789abcdef"[byte >> 4], id += "0123456789abcdef"[byte & 15];
    return id.substr(0, kHostIdSize);
}

std::string HostPipe(const std::string& id) { return kHostName + id; }

PipeAnswer AskPipe(const std::string& name, const std::string& line, double seconds) {
    PipeAnswer answer;
    Caller caller(PathOf(name), seconds);
    if (!caller.IsOpen()) return answer;
    ULONG process = 0;
    GetNamedPipeServerProcessId(caller.Pipe(), &process);
    answer.process = process;
    if (caller.Write(line + "\n")) answer.line = caller.ReadLine();
    return answer;
}

std::filesystem::path ProgramOf(unsigned long process) {
    const HANDLE opened = process ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process) : nullptr;
    if (!opened) return {};
    std::wstring program(32767, L'\0');
    DWORD size = static_cast<DWORD>(program.size());
    program.resize(QueryFullProcessImageNameW(opened, 0, program.data(), &size) ? size : 0);
    CloseHandle(opened);
    return program;
}

// ─── The other editors ──────────────────────────────────────────────────────

std::vector<ListeningEditor> ListeningEditors() {
    std::vector<ListeningEditor> found;
    for (const std::wstring& name : PipeNames())
        for (const EditorKind& kind : kEditors) {
            if (!name.starts_with(std::wstring(kind.pipe.begin(), kind.pipe.end()))) continue;
            const unsigned long process = std::wcstoul(name.c_str() + kind.pipe.size(), nullptr, 10);
            if (process && PathOf(PipeOf(kind, process)).ends_with(name) && !std::ranges::contains(found, process, &ListeningEditor::process) && HasNameOf(kind.editor, process)) found.push_back({process, std::string(kind.editor)});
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
