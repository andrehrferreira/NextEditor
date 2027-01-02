#if !defined(_WIN32)

#include "platform/files.h"
#include "platform/json_text.h"
#include "platform/process.h"
#include "remote/channel.h"
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <string>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;

bool ReadExact(int fd, void* buffer, size_t count) {
    auto* ptr = static_cast<unsigned char*>(buffer);
    size_t got = 0;
    while (got < count) {
        const ssize_t n = ::read(fd, ptr + got, count - got);
        if (n <= 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

bool WriteExact(int fd, const void* buffer, size_t count) {
    const auto* ptr = static_cast<const unsigned char*>(buffer);
    size_t sent = 0;
    while (sent < count) {
        const ssize_t n = ::write(fd, ptr + sent, count - sent);
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

int RegisterManifest() {
    const char* home = std::getenv("HOME");
    if (!home || !*home) {
        std::cerr << "nextbrowser: HOME is not set\n";
        return 1;
    }
    const std::string exe = next::PathText(next::OwnProgram());
    const next::Json manifest{
        {"name", "com.nexteditor.browser"},
        {"description", "NextEditor Chrome bridge"},
        {"path", exe},
        {"type", "stdio"},
        {"allowed_origins", next::Json::array({"chrome-extension://nexteditor/"})},
    };
    const std::string text = manifest.dump(2) + "\n";
    for (const char* sub : {".config/google-chrome/NativeMessagingHosts", ".config/chromium/NativeMessagingHosts"}) {
        const fs::path file = fs::path(home) / sub / "com.nexteditor.browser.json";
        if (const std::string err = next::WriteWhole(file, text); !err.empty()) {
            std::cerr << "nextbrowser: " << err << '\n';
            return 1;
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--register") return RegisterManifest();

    next::RemoteChannel channel;
    const std::string pipeName = "NextBrowser-" + std::to_string(::getpid());
    if (!channel.Open(pipeName, nullptr)) return 1;

    for (;;) {
        uint32_t length = 0;
        if (!ReadExact(STDIN_FILENO, &length, sizeof(length))) break;
        if (length == 0 || length > (16u << 20)) break;

        std::string message(length, '\0');
        if (!ReadExact(STDIN_FILENO, message.data(), length)) break;

        const auto editors = next::ListeningEditors();
        std::string reply = R"({"error":"No NextEditor window is open"})";
        if (!editors.empty()) {
            if (auto answer = next::AskEditor(editors.front(), message)) {
                reply = *answer;
            }
        }

        const uint32_t outLen = static_cast<uint32_t>(reply.size());
        if (!WriteExact(STDOUT_FILENO, &outLen, sizeof(outLen))) break;
        if (!WriteExact(STDOUT_FILENO, reply.data(), reply.size())) break;
    }
    return 0;
}

#endif
