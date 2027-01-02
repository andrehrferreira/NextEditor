#include "nextvoice/devices.h"
#include "nextvoice/listener.h"
#include "nextvoice/stand_in.h"
#include "nextvoice/wave_file.h"
#include "nextvoice/words.h"
#include "platform/json_text.h"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iostream>
#include <memory>
#include <mutex>

#ifdef _WIN32
#include <shellapi.h>
#include <windows.h>
#else
#include <cstdlib>
#include <fcntl.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

/// nextvoice.exe: hears its name, tells the host what was said after it, and says the answers. The host starts it and holds its stdin
/// and stdout: one JSON in each line (docs/specs/assistant.md, part Voice). It ends when its stdin closes. No sound and no text goes
/// to a file, a log or another computer.
///
///   --files <folder>    the library and the models, which the person downloaded
///   --name <name>       what it hears to
///   --voice <name>      a voice of Windows; without it, one in the language of the person
///
/// For checks, in which neither the microphone nor the loudspeakers are opened:
///   --sound <file>      is what the microphone hears
///   --speech <folder>   gets what it says, as 1.wav, 2.wav and so on
///   --echo <part>       how loud the microphone hears what it says, from 0 to 1
///   --fast              does not wait for the clock, and ends after the file
///   --rest <seconds>    how long the model of the text stays in the memory
namespace {

namespace fs = std::filesystem;
using namespace next::voice;
using next::Json;

struct Arguments {
    Files files;
    std::string name = "Jarvis", voice;
    fs::path sound, speech;
    float echo = 0;
    double rest = 5 * 60;
    bool isFast = false;
};

/// The pipe to the host. The library writes to the stdout of its own, so that one leads nowhere from here on.
class Host {
public:
#ifdef _WIN32
    Host() : m_output(GetStdHandle(STD_OUTPUT_HANDLE)) {
        HANDLE nowhere = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        SetStdHandle(STD_OUTPUT_HANDLE, nowhere);
        SetStdHandle(STD_ERROR_HANDLE, nowhere);
    }

    void Tell(const Json& json) {
        const std::string line = json.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
        const std::scoped_lock lock(m_mutex);
        DWORD written = 0;
        WriteFile(m_output, line.data(), static_cast<DWORD>(line.size()), &written, nullptr);
    }

    void TellState(const char* state) {
        if (m_state == state) return;
        m_state = state;
        // Waiting is work that nobody waits for. A sentence is.
        SetPriorityClass(GetCurrentProcess(), m_state == "hearing" ? NORMAL_PRIORITY_CLASS : BELOW_NORMAL_PRIORITY_CLASS);
        Tell({{"state", state}});
    }

private:
    HANDLE m_output;
#else
    Host() : m_output(::dup(STDOUT_FILENO)) {
        const int nowhere = ::open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (nowhere >= 0) {
            ::dup2(nowhere, STDOUT_FILENO);
            ::dup2(nowhere, STDERR_FILENO);
            ::close(nowhere);
        }
    }

    void Tell(const Json& json) {
        const std::string line = json.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";
        const std::scoped_lock lock(m_mutex);
        size_t total = 0;
        while (total < line.size()) {
            const ssize_t n = ::write(m_output, line.data() + total, line.size() - total);
            if (n <= 0) break;
            total += static_cast<size_t>(n);
        }
    }

    void TellState(const char* state) {
        if (m_state == state) return;
        m_state = state;
        ::setpriority(PRIO_PROCESS, 0, m_state == "hearing" ? 0 : 10);
        Tell({{"state", state}});
    }

private:
    int m_output;
#endif
    std::mutex m_mutex;
    std::string m_state;
};

/// At once: the threads of the library and of the OS need no goodbye, and the microphone must be free now.
[[noreturn]] void End(unsigned int code) {
#ifdef _WIN32
    TerminateProcess(GetCurrentProcess(), code);
    std::abort();
#else
    std::_Exit(static_cast<int>(code));
#endif
}

[[noreturn]] void EndWith(Host& host, const std::string& problem) {
    host.Tell({{"problem", problem}});
    End(1);
}

Arguments Parse([[maybe_unused]] int argc, [[maybe_unused]] char** argv) {
    Arguments arguments;
#ifdef _WIN32
    int count = 0;
    wchar_t** values = CommandLineToArgvW(GetCommandLineW(), &count);
    const auto text = [](const wchar_t* value) {
        const std::u8string letters = fs::path(value).u8string();
        return std::string(letters.begin(), letters.end());
    };
    for (int i = 1; i < count; ++i) {
        const std::wstring_view option = values[i];
        if (option == L"--fast") arguments.isFast = true;
        else if (++i == count) break;
        else if (option == L"--files") arguments.files.folder = values[i];
        else if (option == L"--name") arguments.name = text(values[i]);
        else if (option == L"--voice") arguments.voice = text(values[i]);
        else if (option == L"--sound") arguments.sound = values[i];
        else if (option == L"--speech") arguments.speech = values[i];
        else if (option == L"--echo") arguments.echo = std::wcstof(values[i], nullptr);
        else if (option == L"--rest") arguments.rest = std::wcstod(values[i], nullptr);
    }
    LocalFree(values);
#else
    for (int i = 1; i < argc; ++i) {
        const std::string_view option = argv[i];
        if (option == "--fast") arguments.isFast = true;
        else if (++i == argc) break;
        else if (option == "--files") arguments.files.folder = argv[i];
        else if (option == "--name") arguments.name = argv[i];
        else if (option == "--voice") arguments.voice = argv[i];
        else if (option == "--sound") arguments.sound = argv[i];
        else if (option == "--speech") arguments.speech = argv[i];
        else if (option == "--echo") arguments.echo = std::strtof(argv[i], nullptr);
        else if (option == "--rest") arguments.rest = std::strtod(argv[i], nullptr);
    }
#endif
    return arguments;
}

/// The thread that hears. Everything that waits for a model waits here, never the orders of the host.
void Listen(Host& host, const Arguments& arguments, const Library& library, Speaker& speaker, next::voice::Microphone& microphone) {
    TextMaker text(library, arguments.files, arguments.rest);
    Listener listener(library, arguments.files, arguments.name, text, speaker,
                      {.state = [&](bool isHearing) { host.TellState(isHearing ? "hearing" : "listening"); },
                       .heard = [&](const Sentence& sentence) {
                           host.Tell({{"heard", {{"text", sentence.text.text}, {"confidence", std::round(static_cast<double>(sentence.text.confidence) * 100) / 100}, {"ms", sentence.ms}}}});
                       }});
    if (!listener.Works()) EndWith(host, "The model that tells speech from silence cannot be read. Download the voice again.");
    Sound sound;
    while (true) {
        const MicrophoneIs is = microphone.Read(sound);
        if (is == MicrophoneIs::Ended) End(0);
        if (is == MicrophoneIs::Missing) {
            listener.Lose();
            host.TellState("no-microphone");
            continue;
        }
        if (!listener.IsHearing()) host.TellState("listening");
        listener.Take(sound);
        if (text.IsBroken()) EndWith(host, "The model that writes the text cannot be read. Download the voice again.");
        std::ranges::fill(sound, 0.0f);
    }
}

} // namespace

#ifdef _WIN32
int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
    const Arguments arguments = Parse(0, nullptr);
#else
int main(int argc, char** argv) {
    const Arguments arguments = Parse(argc, argv);
#endif
    Host host;
    host.TellState("loading");
    if (Words(arguments.name).empty()) EndWith(host, "The name \"" + arguments.name + "\" cannot be heard. Choose one with letters.");
    if (const std::string missing = arguments.files.Missing(); !missing.empty()) EndWith(host, "A file of the voice is missing: " + missing + ". Download the voice again.");
    Library library{};
    if (const std::string problem = LoadLibraryOfVoice(arguments.files, library); !problem.empty()) EndWith(host, problem);

    const bool isCheck = !arguments.sound.empty();
    std::optional<Sound> said;
    if (isCheck && !(said = ReadWave(arguments.sound))) EndWith(host, "The file for --sound is not 16 bits, one channel and 16 kHz.");
    std::unique_ptr<StandIn> standIn;
    std::unique_ptr<Loudspeaker> own;
    if (isCheck) standIn = std::make_unique<StandIn>(std::move(*said), arguments.echo, arguments.isFast);
    if (!arguments.speech.empty()) own = std::make_unique<FileLoudspeaker>(arguments.speech);
    else if (!isCheck) own = std::make_unique<WindowsLoudspeaker>();
    Speaker speaker(own ? *own : *standIn, arguments.name, arguments.voice, [&](int64_t id) { host.Tell({{"spoke", id}}); });
    std::thread([&] {
        if (isCheck) return Listen(host, arguments, library, speaker, *standIn);
        WindowsMicrophone microphone;
        Listen(host, arguments, library, speaker, microphone);
    }).detach();

    for (std::string line; std::getline(std::cin, line);) {
        const Json order = Json::parse(line, nullptr, false);
        if (!order.is_object()) continue;
        if (const auto say = order.find("say"); say != order.end() && say->is_object()) {
            const auto id = say->find("id"), text = say->find("text");
            if (id != say->end() && id->is_number_integer() && text != say->end() && text->is_string()) speaker.Say(id->get<int64_t>(), text->get<std::string>());
        }
        if (order.contains("hush")) speaker.Hush();
    }
    End(0);
}
