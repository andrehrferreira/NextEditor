#include "terminal/pseudo_console.h"
#include "platform/process.h"
#include "platform/programs.h"
#include <algorithm>
#include <condition_variable>
#include <format>
#include <mutex>
#include <thread>
#include <utility>
#include <windows.h>

namespace next {
namespace {

constexpr size_t kMostInFrame = 1 << 18;
constexpr size_t kMostAtOnce = 1 << 16;

COORD SizeOf(int columns, int rows) { return {static_cast<SHORT>(std::clamp(columns, 1, 1000)), static_cast<SHORT>(std::clamp(rows, 1, 1000))}; }

void Close(HANDLE& handle) {
    if (handle) CloseHandle(handle);
    handle = nullptr;
}

} // namespace

struct PseudoConsole::State {
    HPCON console = nullptr;
    HANDLE process = nullptr;
    HANDLE input = nullptr;
    HANDLE output = nullptr;
    DWORD id = 0;
    FolderOfShell folder;
    /// Closes the console when the program ends, for who waits for the last of its output.
    std::thread ender;
    /// A program that is busy may not read, and the editor cannot wait for it.
    std::thread writer;
    std::mutex mutex;
    std::condition_variable arrived;
    std::string waiting;
    bool isEnding = false;

    void WriteAll() {
        std::unique_lock lock(mutex);
        while (true) {
            arrived.wait(lock, [&] { return isEnding || !waiting.empty(); });
            if (isEnding) return;
            const std::string text = std::exchange(waiting, {});
            lock.unlock();
            for (size_t at = 0; at < text.size();) {
                DWORD written = 0;
                if (!WriteFile(input, text.data() + at, static_cast<DWORD>(text.size() - at), &written, nullptr) || !written) break;
                at += written;
            }
            lock.lock();
        }
    }

    /// Its last words come out before its output ends, so somebody has to read meanwhile.
    void CloseConsole() {
        HPCON closing = nullptr;
        {
            const std::lock_guard lock(mutex); // Resize may use it
            closing = std::exchange(console, nullptr);
        }
        if (closing) ClosePseudoConsole(closing);
    }

    ~State() {
        if (process && WaitForSingleObject(process, 0) == WAIT_TIMEOUT) TerminateProcess(process, 1);
        Close(output); // before the console, which waits until somebody reads its last words
        CloseConsole();
        if (ender.joinable()) ender.join();
        {
            const std::lock_guard lock(mutex);
            isEnding = true;
        }
        arrived.notify_one();
        if (writer.joinable()) CancelSynchronousIo(writer.native_handle()), writer.join();
        Close(input);
        Close(process);
    }
};

PseudoConsole::PseudoConsole() = default;
PseudoConsole::~PseudoConsole() = default;
PseudoConsole::PseudoConsole(PseudoConsole&&) noexcept = default;
PseudoConsole& PseudoConsole::operator=(PseudoConsole&&) noexcept = default;

std::string PseudoConsole::Start(const std::filesystem::path& program, const std::vector<std::string>& arguments, const std::filesystem::path& folder, int columns, int rows, std::wstring variables) {
    auto state = std::make_unique<State>();
    HANDLE childInput = nullptr, childOutput = nullptr;
    if (!CreatePipe(&childInput, &state->input, nullptr, 0)) return std::format("Windows error {}", GetLastError());
    if (!CreatePipe(&state->output, &childOutput, nullptr, 0)) return Close(childInput), std::format("Windows error {}", GetLastError());
    const HRESULT made = CreatePseudoConsole(SizeOf(columns, rows), childInput, childOutput, 0, &state->console);
    Close(childInput), Close(childOutput); // the console has its own
    if (FAILED(made)) return std::format("Windows error 0x{:08X}", static_cast<unsigned long>(made));

    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<unsigned char> storage(size);
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES; // empty ones, or it would write to those of the editor
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE, state->console, sizeof state->console, nullptr, nullptr);
    std::wstring command = CommandLineOf(program, arguments);
    if (variables.empty()) variables = OwnVariables();
    PROCESS_INFORMATION information{};
    SetConsoleCtrlHandler(nullptr, FALSE); // whoever started the editor may ignore Ctrl+C, and the shell would inherit that
    const BOOL started = CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, variables.data(),
                                        folder.empty() ? nullptr : folder.c_str(), &startup.StartupInfo, &information);
    const DWORD problem = GetLastError();
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!started) return std::format("Windows error {}", problem);
    EndWithEditor(information.hProcess);
    ResumeThread(information.hThread);
    CloseHandle(information.hThread);
    state->process = information.hProcess;
    state->id = information.dwProcessId;
    state->writer = std::thread([raw = state.get()] { raw->WriteAll(); });
    m_state = std::move(state);
    return "";
}

bool PseudoConsole::Write(std::string_view text) {
    if (!m_state || text.empty()) return true;
    {
        const std::lock_guard lock(m_state->mutex);
        if (m_state->waiting.size() + text.size() > kMostTyped) return false;
        m_state->waiting += text;
    }
    m_state->arrived.notify_one();
    return true;
}

std::string PseudoConsole::Read() {
    std::string text;
    DWORD available = 0;
    while (m_state && text.size() < kMostInFrame && PeekNamedPipe(m_state->output, nullptr, 0, nullptr, &available, nullptr) && available) {
        const size_t before = text.size();
        text.resize(before + available);
        DWORD read = 0;
        if (!ReadFile(m_state->output, text.data() + before, available, &read, nullptr)) read = 0;
        text.resize(before + read);
        if (!read) break;
    }
    return text;
}

std::string PseudoConsole::WaitForMore() {
    if (!m_state) return {};
    State& state = *m_state;
    // Windows leaves the output open when the program ends, also when what it started goes on.
    if (!state.ender.joinable()) state.ender = std::thread([&state] { WaitForSingleObject(state.process, INFINITE), state.CloseConsole(); });
    std::string text(kMostAtOnce, '\0');
    DWORD read = 0;
    if (!ReadFile(state.output, text.data(), static_cast<DWORD>(text.size()), &read, nullptr)) read = 0;
    text.resize(read);
    return text;
}

void PseudoConsole::Resize(int columns, int rows) {
    if (!m_state) return;
    const std::lock_guard lock(m_state->mutex);
    if (m_state->console) ResizePseudoConsole(m_state->console, SizeOf(columns, rows));
}

bool PseudoConsole::DrawsAgain() { return true; }

bool PseudoConsole::IsRunning() const { return m_state && WaitForSingleObject(m_state->process, 0) == WAIT_TIMEOUT; }

unsigned long PseudoConsole::ExitCode() const {
    DWORD code = 0;
    if (m_state) GetExitCodeProcess(m_state->process, &code);
    return code == STILL_ACTIVE ? 0 : code;
}

unsigned long PseudoConsole::Id() const { return m_state ? m_state->id : 0; }

std::filesystem::path PseudoConsole::Folder(bool ofChild) { return m_state ? m_state->folder.Read(m_state->id, ofChild) : std::filesystem::path(); }

} // namespace next
