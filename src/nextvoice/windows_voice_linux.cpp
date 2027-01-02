#if !defined(_WIN32)
#include "nextvoice/windows_voice.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace next::voice {

namespace {

const char* FindEspeak() {
    for (const char* path : {"/usr/bin/espeak-ng", "/usr/bin/espeak", "/usr/local/bin/espeak-ng", "/usr/local/bin/espeak"}) {
        if (::access(path, X_OK) == 0) return path;
    }
    return nullptr;
}

uint16_t Le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t Le32(const uint8_t* p) { return static_cast<uint32_t>(p[0] | (p[1] << 8) | (p[2] << 16) | (p[3] << 24)); }

Sound ParseWav(const std::vector<uint8_t>& bytes) {
    if (bytes.size() < 44) return {};
    if (std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0) return {};
    uint32_t sampleRate = kRate;
    uint16_t channels = 1, bits = 16;
    size_t pos = 12;
    while (pos + 8 <= bytes.size()) {
        const uint32_t chunkSize = Le32(bytes.data() + pos + 4);
        const size_t dataPos = pos + 8;
        if (dataPos > bytes.size()) break;
        if (std::memcmp(bytes.data() + pos, "fmt ", 4) == 0 && chunkSize >= 16 && dataPos + 16 <= bytes.size()) {
            channels = Le16(bytes.data() + dataPos + 2);
            sampleRate = Le32(bytes.data() + dataPos + 4);
            bits = Le16(bytes.data() + dataPos + 14);
        } else if (std::memcmp(bytes.data() + pos, "data", 4) == 0) {
            const size_t available = std::min<size_t>(chunkSize, bytes.size() - dataPos);
            if (bits != 16 || channels == 0 || sampleRate == 0) return {};
            const size_t frames = available / (2u * channels);
            Sound raw(frames);
            for (size_t i = 0; i < frames; ++i) {
                int16_t sample = 0;
                std::memcpy(&sample, bytes.data() + dataPos + i * 2u * channels, sizeof(sample));
                raw[i] = static_cast<float>(sample) / 32768.0f;
            }
            if (sampleRate == static_cast<uint32_t>(kRate)) return raw;
            const size_t outFrames = static_cast<size_t>((static_cast<double>(frames) * kRate) / sampleRate);
            Sound resampled(outFrames);
            for (size_t i = 0; i < outFrames; ++i) {
                const double src = (static_cast<double>(i) * sampleRate) / kRate;
                const size_t idx = std::min<size_t>(static_cast<size_t>(src), frames > 0 ? frames - 1 : 0);
                resampled[i] = raw[idx];
            }
            return resampled;
        }
        pos = dataPos + chunkSize + (chunkSize & 1u);
    }
    return {};
}

} // namespace

WindowsVoice::WindowsVoice(const std::string& name) : m_name(name) {}
WindowsVoice::~WindowsVoice() = default;

Sound WindowsVoice::Say(const std::string& text, const std::atomic<bool>& stop) {
    if (text.empty() || stop) return {};
    const char* bin = FindEspeak();
    if (!bin) return {};

    int pipefd[2];
    if (::pipe(pipefd) != 0) return {};
    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        return {};
    }
    if (pid == 0) {
        ::close(pipefd[0]);
        ::dup2(pipefd[1], STDOUT_FILENO);
        ::close(pipefd[1]);
        std::vector<const char*> args;
        args.push_back(bin);
        args.push_back("--stdout");
        if (!m_name.empty()) {
            args.push_back("-v");
            args.push_back(m_name.c_str());
        }
        args.push_back("--");
        args.push_back(text.c_str());
        args.push_back(nullptr);
        ::execv(bin, const_cast<char* const*>(args.data()));
        ::_exit(127);
    }
    ::close(pipefd[1]);
    std::vector<uint8_t> bytes;
    uint8_t buf[4096];
    while (!stop) {
        const ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
        if (n <= 0) break;
        bytes.insert(bytes.end(), buf, buf + n);
    }
    ::close(pipefd[0]);
    if (stop) ::kill(pid, SIGTERM);
    int status = 0;
    ::waitpid(pid, &status, 0);
    if (stop) return {};
    return ParseWav(bytes);
}

} // namespace next::voice
#endif
