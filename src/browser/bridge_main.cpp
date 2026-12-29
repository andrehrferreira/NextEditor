#include "browser/browser.h"
#include "platform/files.h"
#include "platform/process.h"
#include "remote/channel.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <fstream>
#include <map>
#include <mutex>
#include <json.hpp>
#include <thread>
#include <windows.h>

#include <shellapi.h>

/// nextbrowser.exe: between Chrome and the agents of the editor. Chrome starts it with the address of the extension, talks to it
/// through its input and output, and ends it. See docs/specs/browser.md. Started in another way it is the installer of itself:
///
///   nextbrowser.exe              asks the person, and connects Chrome of this user
///   nextbrowser.exe --remove     asks the person, and takes that out
///   nextbrowser.exe --refresh    puts the files of this build in the place of those of an older one, when Chrome was connected
///
/// For checks: --check and a folder, after the address of the extension, open a pipe that no agent looks for and watch that folder.
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace std::chrono_literals;

constexpr const wchar_t* kKey = L"Software\\Google\\Chrome\\NativeMessagingHosts\\com.nexteditor.browser";
constexpr const char* kHostName = "com.nexteditor.browser";
constexpr const wchar_t* kExtension = L"chrome-extension://jogacaaedmannddakooidjdlahimhblb/";
constexpr const wchar_t* kTitle = L"NextEditor";
constexpr int kWrongUse = 2;
/// Seconds for an answer. The person is asked in the middle of a call, and can be asked for more than one step.
constexpr double kPatience = 1800;
constexpr auto kBetweenLooks = 500ms;
constexpr auto kBetweenLooksAtFiles = 2s;
/// Bytes that Chrome takes in one message.
constexpr size_t kLongestMessage = 1 << 20;

std::string Line(const Json& json) { return json.dump(-1, ' ', false, Json::error_handler_t::replace); }

// ─── The bridge ─────────────────────────────────────────────────────────────

bool ReadBytes(void* to, size_t size) {
    for (auto* place = static_cast<char*>(to); size;) {
        DWORD read = 0;
        if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), place, static_cast<DWORD>(std::min<size_t>(size, 1 << 16)), &read, nullptr) || !read) return false;
        place += read, size -= read;
    }
    return true;
}

/// A message of Chrome is its size in four bytes, and the text.
bool Send(const Json& message) {
    const std::string text = Line(message);
    const auto size = static_cast<std::uint32_t>(text.size());
    const std::string all = std::string(reinterpret_cast<const char*>(&size), sizeof size) + text;
    for (size_t from = 0; from < all.size();) {
        DWORD written = 0;
        if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), all.data() + from, static_cast<DWORD>(all.size() - from), &written, nullptr)) return false;
        from += written;
    }
    return true;
}

bool IsRunning(unsigned long id) {
    const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, id);
    if (!process) return false;
    const bool isRunning = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return isRunning;
}

/// A number for what is in the files of a folder: the same names and texts give the same one. Empty when one cannot be read.
std::string MarkOf(const fs::path& folder) {
    std::error_code problem;
    std::vector<fs::path> files;
    for (fs::recursive_directory_iterator entry(folder, problem), end; !problem && entry != end; entry.increment(problem))
        if (std::error_code isGone; entry->is_regular_file(isGone)) files.push_back(entry->path());
    if (problem || files.empty()) return {};
    std::ranges::sort(files);
    std::uint64_t mark = 0xcbf29ce484222325; // FNV-1a
    const auto add = [&mark](std::string_view text) {
        for (const char letter : text) mark = (mark ^ static_cast<unsigned char>(letter)) * 0x100000001b3;
        mark = (mark ^ 0x100) * 0x100000001b3; // the end of a text
    };
    for (const auto& file : files) {
        std::ifstream stream(file, std::ios::binary);
        if (!stream) return {};
        add(next::PathText(file.lexically_relative(folder)));
        add(std::string(std::istreambuf_iterator(stream), {}));
    }
    return std::format("{:016x}", mark);
}

/// Carries lines between the pipe and Chrome. It decides nothing: what is allowed is in the extension.
class Bridge {
public:
    /// `extension` is the folder that Chrome loaded.
    [[noreturn]] void Run(const std::string& pipe, const fs::path& extension) {
        // Before the first call, so that the extension knows if its files are still those that the person loaded.
        std::string mark = MarkOf(extension);
        Send({{"files", mark}});
        m_channel.SetPatience(kPatience);
        if (!m_channel.Open(pipe, [this] { Wake(); })) ExitProcess(EXIT_FAILURE);
        std::thread([this] { Listen(); }).detach();
        for (auto looked = std::chrono::steady_clock::now();;) {
            {
                std::unique_lock lock(m_mutex);
                m_wake.wait_for(lock, kBetweenLooks, [this] { return m_isAwake; });
                m_isAwake = false;
            }
            if (const auto now = std::chrono::steady_clock::now(); now - looked >= kBetweenLooksAtFiles) {
                looked = now;
                if (std::string found = MarkOf(extension); found != mark) Send({{"files", mark = std::move(found)}});
            }
            for (const auto& request : m_channel.Take()) Pass(request);
            DropGone();
        }
    }

private:
    void Wake() {
        const std::scoped_lock lock(m_mutex);
        m_isAwake = true;
        m_wake.notify_one();
    }

    void Pass(const std::shared_ptr<next::RemoteRequest>& request) {
        const Json asked = Json::parse(request->text, nullptr, false);
        if (!asked.is_object()) return request->Answer(R"({"error":"This is not JSON"})");
        const Json message = {{"id", ++m_last}, {"process", request->process}, {"request", asked}};
        if (Line(message).size() > kLongestMessage) return request->Answer(R"({"error":"This is more than Chrome takes at once"})");
        {
            const std::scoped_lock lock(m_mutex);
            m_waiting[m_last] = request;
        }
        if (!Send(message)) ExitProcess(EXIT_SUCCESS);
    }

    /// Ends the work of a conversation that is gone, such as one of an editor that was closed.
    void DropGone() {
        std::vector<long long> gone;
        {
            const std::scoped_lock lock(m_mutex);
            for (const auto& [id, request] : m_waiting)
                if (!IsRunning(request->process)) gone.push_back(id);
            for (const long long id : gone) m_waiting.erase(id);
        }
        for (const long long id : gone) Send({{"cancel", id}});
    }

    /// Reads what the extension answers, until Chrome closes. Then every call that waits ends with this process.
    void Listen() {
        std::uint32_t size = 0;
        while (ReadBytes(&size, sizeof size)) {
            std::string text(size, '\0');
            if (!ReadBytes(text.data(), size)) break;
            Json answer = Json::parse(text, nullptr, false);
            if (!answer.is_object() || !answer.contains("id") || !answer["id"].is_number_integer()) continue;
            std::shared_ptr<next::RemoteRequest> request;
            {
                const std::scoped_lock lock(m_mutex);
                if (const auto found = m_waiting.find(answer["id"].get<long long>()); found != m_waiting.end()) request = found->second, m_waiting.erase(found);
            }
            answer.erase("id");
            if (request) request->Answer(Line(answer));
        }
        ExitProcess(EXIT_SUCCESS);
    }

    next::RemoteChannel m_channel;
    std::mutex m_mutex;
    std::condition_variable m_wake;
    bool m_isAwake = false;
    long long m_last = 0;
    std::map<long long, std::shared_ptr<next::RemoteRequest>> m_waiting;
};

// ─── The installer ──────────────────────────────────────────────────────────

bool Ask(const std::wstring& text) { return MessageBoxW(nullptr, text.c_str(), kTitle, MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION | MB_SETFOREGROUND) == IDYES; }
int Say(const std::wstring& text, bool isProblem) {
    MessageBoxW(nullptr, text.c_str(), kTitle, MB_OK | MB_SETFOREGROUND | (isProblem ? MB_ICONERROR : MB_ICONINFORMATION));
    return isProblem ? EXIT_FAILURE : EXIT_SUCCESS;
}

/// Copies this program and the extension to the folder of the person, which stays the same when the editor is updated.
/// Returns why it did not.
std::string CopyFiles(const fs::path& to) {
    const fs::path from = next::OwnProgram().parent_path(), program = to / next::browser::kProgram;
    if (!fs::exists(from / next::browser::kExtensionFolder / "manifest.json")) return "The folder extension is not beside this program";
    std::error_code problem;
    fs::create_directories(to, problem);
    // Those that were moved away when they were in use, some time before.
    for (const auto& entry : fs::directory_iterator(to, problem))
        if (std::error_code isInUse; entry.path().extension() == ".old") fs::remove(entry.path(), isInUse);
    // Chrome runs the one of before: Windows moves such a program, but does not write over it.
    if (fs::exists(program)) fs::rename(program, to / std::format("{}.old", GetTickCount64()), problem);
    if (!fs::copy_file(from / next::browser::kProgram, program, fs::copy_options::overwrite_existing, problem)) return problem.message();
    fs::remove_all(to / next::browser::kExtensionFolder, problem);
    fs::copy(from / next::browser::kExtensionFolder, to / next::browser::kExtensionFolder, fs::copy_options::recursive | fs::copy_options::overwrite_existing, problem);
    if (problem) return problem.message();
    std::ofstream(to / next::browser::kHostFile, std::ios::binary)
        << Json{{"name", kHostName}, {"description", "Joins NextEditor and its extension"}, {"path", next::PathText(fs::path(program).make_preferred())}, {"type", "stdio"}, {"allowed_origins", {next::PathText(kExtension)}}}.dump(4);
    return {};
}

int Install(const fs::path& folder) {
    if (!next::browser::kIsReady) return Say(L"The extension for Chrome is not ready yet. It comes with a later version of the editor.", false);
    if (!Ask(L"Connect Chrome with NextEditor?\n\nThe agents of the editor can then work in the tabs that you give them, as you, with what you are signed in to. "
             L"The extension asks you before they buy, send, publish or delete, and never lets them read passwords.\n\nThis writes one entry for Chrome in the registry of your user, and copies the extension to\n" + folder.wstring()))
        return EXIT_SUCCESS;
    if (const std::string problem = CopyFiles(folder); !problem.empty()) return Say(L"It could not be copied: " + next::PathFrom(problem).wstring(), true);
    const std::wstring file = fs::path(folder / next::browser::kHostFile).make_preferred().wstring();
    if (const LSTATUS code = RegSetKeyValueW(HKEY_CURRENT_USER, kKey, nullptr, REG_SZ, file.c_str(), static_cast<DWORD>((file.size() + 1) * sizeof(wchar_t))); code != ERROR_SUCCESS)
        return Say(L"Windows did not write the entry for Chrome: code " + std::to_wstring(code), true);
    const std::wstring extension = fs::path(folder / next::browser::kExtensionFolder).make_preferred().wstring();
    ShellExecuteW(nullptr, L"open", extension.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return Say(L"Almost done. In Chrome, only this first time:\n\n1. Open chrome://extensions\n2. Turn on \"Developer mode\", at the top right\n3. Press \"Load unpacked\" and choose this folder, which is open now in the Explorer:\n\n" + extension +
                   L"\n\nIf it was loaded before, press the round arrow on its card.", false);
}

int Remove(const fs::path& folder) {
    if (!Ask(L"Disconnect Chrome from NextEditor?\n\nTake the extension out in chrome://extensions too.")) return EXIT_SUCCESS;
    RegDeleteTreeW(HKEY_CURRENT_USER, kKey);
    std::error_code problem;
    for (const char* name : {next::browser::kProgram, next::browser::kHostFile}) fs::remove(folder / name, problem);
    fs::remove_all(folder / next::browser::kExtensionFolder, problem);
    return Say(L"Chrome is not connected any more.", false);
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    int count = 0;
    wchar_t** values = CommandLineToArgvW(GetCommandLineW(), &count);
    const std::wstring first = count > 1 ? values[1] : L"";
    const bool isCheck = count > 3 && std::wstring_view(values[2]) == L"--check";
    const fs::path watched = isCheck ? fs::path(values[3]) : next::OwnProgram().parent_path() / next::browser::kExtensionFolder;
    LocalFree(values);
    if (first.starts_with(L"chrome-extension://")) {
        // The Chrome of a check has this variable, and does not get the bridge of the person when that one is installed.
        if (first != kExtension || (!isCheck && _wgetenv(L"NEXTBROWSER_CHECK"))) return kWrongUse;
        (new Bridge)->Run((isCheck ? next::browser::kPipe + std::string("check-") : next::browser::kPipe) + std::to_string(next::OwnId()), watched);
    }
    const fs::path folder = next::browser::Folder();
    if (folder.empty()) return kWrongUse;
    if (first.empty()) return Install(folder);
    if (first == L"--remove") return Remove(folder);
    if (first != L"--refresh") return kWrongUse;
    return !fs::exists(folder / next::browser::kHostFile) || CopyFiles(folder).empty() ? EXIT_SUCCESS : EXIT_FAILURE;
}
