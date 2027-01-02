#if !defined(_WIN32)

#include "platform/agent_ceiling.h"
#include "platform/crash_report.h"
#include "platform/file_hash.h"
#include "platform/file_types.h"
#include "platform/files.h"
#include "platform/guard.h"
#include "platform/ico.h"
#include "platform/kept_process.h"
#include "platform/look_back.h"
#include "platform/move_files.h"
#include "platform/piped_program.h"
#include "platform/process.h"
#include "platform/processors.h"
#include "platform/read_picture.h"
#include "platform/recorder.h"
#include "platform/reports.h"
#include "platform/secret_text.h"
#include "platform/shortcut.h"
#include "platform/web.h"
#include "platform/web_send.h"
#include "platform/windows_log.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <sstream>
#include <stb_image.h>
#include <stb_image_write.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace next {

namespace fs = std::filesystem;

namespace {

// Real FIPS 180-4 SHA-256 implementation (zero external dependency).
std::array<unsigned char, 32> ComputeSha256(std::string_view data) {
    static constexpr uint32_t k[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
    };
    auto rotr = [](uint32_t x, uint32_t n) { return (x >> n) | (x << (32 - n)); };
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};

    std::vector<unsigned char> msg(data.begin(), data.end());
    const uint64_t bitLen = static_cast<uint64_t>(msg.size()) * 8;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) msg.push_back(0);
    for (int i = 7; i >= 0; --i) msg.push_back(static_cast<unsigned char>((bitLen >> (i * 8)) & 0xFF));

    for (size_t offset = 0; offset < msg.size(); offset += 64) {
        uint32_t w[64]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (uint32_t(msg[offset + i * 4]) << 24) | (uint32_t(msg[offset + i * 4 + 1]) << 16) |
                   (uint32_t(msg[offset + i * 4 + 2]) << 8) | uint32_t(msg[offset + i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = hh + S1 + ch + k[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = S0 + maj;
            hh = g; g = f; f = e; e = d + temp1;
            d = c; c = b; b = a; a = temp1 + temp2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    std::array<unsigned char, 32> out{};
    for (int i = 0; i < 8; ++i) {
        out[i * 4] = static_cast<unsigned char>((h[i] >> 24) & 0xFF);
        out[i * 4 + 1] = static_cast<unsigned char>((h[i] >> 16) & 0xFF);
        out[i * 4 + 2] = static_cast<unsigned char>((h[i] >> 8) & 0xFF);
        out[i * 4 + 3] = static_cast<unsigned char>(h[i] & 0xFF);
    }
    return out;
}

} // namespace

// secret_text.h is implemented in src/platform/secrets_linux.cpp (OpenSSL AES-256-GCM + libsecret-1).

// ─── file_hash.h ────────────────────────────────────────────────────────────

std::string HashOfFile(const fs::path& file) {
    std::error_code ec;
    if (!fs::exists(file, ec)) return {};
    const std::string data = ReadFile(file);
    const auto digest = ComputeSha256(data);
    return HexOf({reinterpret_cast<const char*>(digest.data()), digest.size()});
}

// ─── file_types.h / shortcut.h ──────────────────────────────────────────────

namespace {
fs::path DesktopFilePath() {
    fs::path dataHome;
    if (const char* xdg = std::getenv("XDG_DATA_HOME"); xdg && *xdg) dataHome = xdg;
    else if (const char* home = std::getenv("HOME"); home && *home) dataHome = fs::path(home) / ".local/share";
    return dataHome.empty() ? fs::path{} : dataHome / "applications/nexteditor.desktop";
}
fs::path NextCommandLink() {
    const char* home = std::getenv("HOME");
    return home && *home ? fs::path(home) / ".local/bin/next" : fs::path{};
}
} // namespace

std::string RegisterMenu(const fs::path& icon, const std::wstring&) {
    const fs::path desktop = DesktopFilePath();
    if (desktop.empty()) return "HOME is not set";
    const std::string content = std::format(
        "[Desktop Entry]\nType=Application\nName=NextEditor\nExec={} %F\nIcon={}\nCategories=Development;TextEditor;\nMimeType=text/plain;inode/directory;\nTerminal=false\n",
        PathText(OwnProgram()), PathText(icon));
    return WriteWhole(desktop, content);
}
std::string UnregisterMenu(const std::wstring&) {
    std::error_code ec;
    if (const fs::path desktop = DesktopFilePath(); !desktop.empty()) fs::remove(desktop, ec);
    return ec ? ec.message() : std::string{};
}
std::string RegisterWorkspaces(const fs::path& icon, const std::wstring& classes) { return RegisterMenu(icon, classes); }
std::string UnregisterWorkspaces(const std::wstring&) { return {}; }
bool OpensWorkspaces(const std::wstring&) {
    std::error_code ec;
    const fs::path desktop = DesktopFilePath();
    return !desktop.empty() && fs::exists(desktop, ec);
}
std::string AddToPath(const fs::path&, const std::wstring&) {
    const fs::path link = NextCommandLink();
    if (link.empty()) return "HOME is not set";
    std::error_code ec;
    fs::create_directories(link.parent_path(), ec);
    fs::remove(link, ec);
    fs::create_symlink(OwnProgram(), link, ec);
    return ec ? ec.message() : std::string{};
}
std::string RemoveFromPath(const fs::path&, const std::wstring&) {
    std::error_code ec;
    if (const fs::path link = NextCommandLink(); !link.empty()) fs::remove(link, ec);
    return ec ? ec.message() : std::string{};
}
std::string Register(const Registration& registration) {
    if (const std::string err = RegisterMenu(registration.icon, registration.classes); !err.empty()) return err;
    return AddToPath(registration.commands, registration.variables);
}
std::string Unregister(const Registration& registration) {
    UnregisterMenu(registration.classes);
    return RemoveFromPath(registration.commands, registration.variables);
}
bool IsRegistered(const Registration&) {
    std::error_code ec;
    const fs::path desktop = DesktopFilePath();
    const fs::path link = NextCommandLink();
    return !desktop.empty() && fs::exists(desktop, ec) && !link.empty() && fs::exists(link, ec);
}

void NameProgramForWindows() {}
fs::path StartMenuOfUser() { return DesktopFilePath().parent_path(); }
std::string KeepShortcut(const fs::path&, const fs::path&) { return {}; }

// ─── ico.h / read_picture.h ─────────────────────────────────────────────────

bool IsIco(const fs::path& file) {
    std::string ext = PathText(file.extension());
    std::ranges::transform(ext, ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return ext == ".ico";
}

Pixels ReadIco(const fs::path& file) {
    const std::string bytes = ReadFile(file);
    if (bytes.size() < 6) return {};
    const auto u16 = [&](size_t off) -> uint16_t {
        return uint16_t(static_cast<unsigned char>(bytes[off])) | (uint16_t(static_cast<unsigned char>(bytes[off + 1])) << 8);
    };
    const auto u32 = [&](size_t off) -> uint32_t {
        return uint32_t(static_cast<unsigned char>(bytes[off])) | (uint32_t(static_cast<unsigned char>(bytes[off + 1])) << 8) |
               (uint32_t(static_cast<unsigned char>(bytes[off + 2])) << 16) | (uint32_t(static_cast<unsigned char>(bytes[off + 3])) << 24);
    };
    if (u16(0) != 0 || u16(2) != 1) return {};
    const uint16_t count = u16(4);
    if (bytes.size() < 6 + static_cast<size_t>(count) * 16) return {};
    int bestScore = -1;
    uint32_t bestOffset = 0, bestSize = 0;
    for (uint16_t i = 0; i < count; ++i) {
        const size_t e = 6 + static_cast<size_t>(i) * 16;
        const int w = bytes[e] == 0 ? 256 : static_cast<unsigned char>(bytes[e]);
        const int h = bytes[e + 1] == 0 ? 256 : static_cast<unsigned char>(bytes[e + 1]);
        const uint32_t size = u32(e + 8);
        const uint32_t off = u32(e + 12);
        if (off + size > bytes.size()) continue;
        if (w * h > bestScore) {
            bestScore = w * h;
            bestOffset = off;
            bestSize = size;
        }
    }
    if (bestScore < 0 || bestSize == 0) return {};
    const std::vector<unsigned char> slice(bytes.begin() + bestOffset, bytes.begin() + bestOffset + bestSize);
    const PictureRead decoded = ReadPicture(slice, 0);
    return decoded.pixels;
}

bool IsTransparent(const std::vector<unsigned char>& rgba) {
    for (size_t i = 3; i < rgba.size(); i += 4)
        if (rgba[i] < 255) return true;
    return false;
}

PictureRead ReadPicture(const std::vector<unsigned char>& file, int /*moment*/) {
    PictureRead out;
    if (file.empty()) {
        out.problem = "Empty image";
        return out;
    }
    int w = 0, h = 0, ch = 0;
    unsigned char* data = stbi_load_from_memory(file.data(), static_cast<int>(file.size()), &w, &h, &ch, 4);
    if (!data) {
        out.problem = "Could not decode image";
        return out;
    }
    out.width = w;
    out.height = h;
    out.pixels.width = w;
    out.pixels.height = h;
    out.pixels.rgba.assign(data, data + static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    out.isTransparent = IsTransparent(out.pixels.rgba);
    stbi_image_free(data);
    return out;
}

struct PictureReel::State {
    std::vector<unsigned char> rgba;
    int width = 0;
    int height = 0;
};

PictureReel::PictureReel(const std::vector<unsigned char>& file) : m_state(std::make_unique<State>()) {
    const PictureRead read = ReadPicture(file, 0);
    m_state->rgba = read.pixels.rgba;
    m_state->width = read.width;
    m_state->height = read.height;
}

PictureReel::~PictureReel() = default;
bool PictureReel::Next() { return false; }
const std::vector<unsigned char>& PictureReel::Rgba() const { return m_state->rgba; }
int PictureReel::Width() const { return m_state->width; }
int PictureReel::Height() const { return m_state->height; }
int PictureReel::Moment() const { return 0; }
int PictureReel::Count() const { return m_state->rgba.empty() ? 0 : 1; }
int PictureReel::Milliseconds() const { return 100; }

namespace {
void WritePngToVector(void* context, void* data, int size) {
    auto* out = static_cast<std::vector<unsigned char>*>(context);
    const auto* bytes = static_cast<const unsigned char*>(data);
    out->insert(out->end(), bytes, bytes + size);
}
} // namespace

std::vector<unsigned char> PngOf(const Pixels& pixels) {
    std::vector<unsigned char> out;
    if (pixels.width <= 0 || pixels.height <= 0 || pixels.rgba.empty()) return out;
    stbi_write_png_to_func(WritePngToVector, &out, pixels.width, pixels.height, 4, pixels.rgba.data(), pixels.width * 4);
    return out;
}

// ─── move_files.h ───────────────────────────────────────────────────────────

std::string MoveOnDisk(const fs::path& from, const fs::path& to, bool* isOtherDisk) {
    std::error_code ec;
    if (fs::exists(to, ec)) return "Destination already exists";
    fs::rename(from, to, ec);
    if (ec == std::errc::cross_device_link && isOtherDisk) *isOtherDisk = true;
    return ec ? ec.message() : std::string{};
}

std::string CopyOnDisk(const fs::path& from, const fs::path& to, CopyWork& work) {
    std::error_code ec;
    if (work.isStopped) return "Canceled";
    const fs::file_status st = fs::symlink_status(from, ec);
    if (ec) return ec.message();
    if (st.type() == fs::file_type::symlink) {
        ++work.links;
        return {};
    }
    if (st.type() == fs::file_type::directory) {
        fs::create_directories(to, ec);
        if (ec) return ec.message();
        for (const auto& entry : fs::directory_iterator(from, ec)) {
            if (const std::string err = CopyOnDisk(entry.path(), to / entry.path().filename(), work); !err.empty()) return err;
        }
        return ec ? ec.message() : std::string{};
    }
    fs::copy_file(from, to, fs::copy_options::none, ec);
    if (!ec) {
        ++work.files;
        work.bytes += fs::file_size(from, ec);
    }
    return ec ? ec.message() : std::string{};
}

bool DeleteOnDisk(const fs::path& path) {
    std::error_code ec;
    const fs::file_status st = fs::symlink_status(path, ec);
    if (ec || st.type() == fs::file_type::not_found) return true;
    if (st.type() == fs::file_type::symlink) return fs::remove(path, ec);
    if (st.type() == fs::file_type::directory) {
        for (const auto& entry : fs::directory_iterator(path, ec)) {
            if (!DeleteOnDisk(entry.path())) return false;
        }
        return fs::remove(path, ec);
    }
    return fs::remove(path, ec);
}

fs::path FreeName(const fs::path& file) {
    std::error_code ec;
    if (!fs::exists(file, ec)) return file;
    const fs::path parent = file.parent_path();
    const std::string stem = PathText(file.stem());
    const std::string ext = PathText(file.extension());
    for (int i = 1; i < 10000; ++i) {
        const fs::path candidate = parent / PathFrom(i == 1 ? stem + " copy" + ext : std::format("{} copy {}{}", stem, i, ext));
        if (!fs::exists(candidate, ec)) return candidate;
    }
    return file;
}

bool IsWithin(const fs::path& path, const fs::path& folder) {
    std::error_code ec;
    const fs::path a = fs::weakly_canonical(path, ec);
    const fs::path b = fs::weakly_canonical(folder, ec);
    if (ec) return false;
    auto [bi, ai] = std::mismatch(b.begin(), b.end(), a.begin(), a.end());
    return bi == b.end();
}

// ─── processors.h / agent_ceiling.h / guard.h ──────────────────────────────

std::vector<Core> CoresOfComputer() {
    std::vector<Core> cores;
    const unsigned int count = std::min(64u, std::max(1u, std::thread::hardware_concurrency()));
    for (unsigned int i = 0; i < count; ++i) cores.push_back({1ull << i, 0});
    return cores;
}

void AgentCeiling::Open(const std::string&, const AgentLimits& limits) { m_limits = limits; }
void AgentCeiling::Update(const AgentLimits& limits) { m_limits = limits; }
void AgentCeiling::Hold(void*) {}
void AgentCeiling::Slow(bool isSlow, bool) { m_isSlow = isSlow; }
void AgentCeiling::Measure() {}
void AgentCeiling::Look(unsigned long) {}
void AgentCeiling::Fence() {}
void AgentCeiling::Cap() {}
uint64_t AgentCeiling::Processors() { return 0; }
void AgentCeiling::PutProcessors() {}
void AgentCeiling::FollowPerson(const std::stop_token&) {}

AgentCeiling& GetAgentCeiling() {
    static AgentCeiling instance;
    return instance;
}

// guard.h is implemented in src/platform/guard_linux.cpp.

// web.h / web_send.h are implemented in src/platform/web_linux.cpp (libcurl).

// ─── windows_log.h / recorder.h / reports.h / look_back.h ──────────────────

std::vector<WindowsEvent> ReadWindowsLog(const std::string&) { return {}; }

std::vector<WindowsEvent> ParseWindowsLog(std::string_view text, const std::string& from) {
    std::vector<WindowsEvent> out;
    std::istringstream in{std::string(text)};
    std::string line;
    while (std::getline(in, line)) {
        WindowsEvent ev;
        std::istringstream ls(line);
        std::string id;
        if (!std::getline(ls, ev.time, '\t')) continue;
        if (!from.empty() && ev.time < from) continue;
        std::getline(ls, ev.source, '\t');
        std::getline(ls, id, '\t');
        std::getline(ls, ev.text);
        ev.id = std::strtoul(id.c_str(), nullptr, 10);
        out.push_back(std::move(ev));
    }
    return out;
}

std::string TimeText() {
    using namespace std::chrono;
    const auto now = system_clock::now();
    const auto ms = duration_cast<milliseconds>(now.time_since_epoch()) % 1000;
    const time_t t = system_clock::to_time_t(now);
    struct tm local{};
    ::localtime_r(&t, &local);
    return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}:{:02d}.{:03d}",
                       local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                       local.tm_hour, local.tm_min, local.tm_sec, static_cast<int>(ms.count()));
}

std::string TimeBefore(const std::string& time, int seconds) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0, ms = 0;
    if (std::sscanf(time.c_str(), "%4d-%2d-%2d %2d:%2d:%2d.%3d", &y, &mo, &d, &h, &mi, &s, &ms) < 6) return {};
    struct tm t{};
    t.tm_year = y - 1900;
    t.tm_mon = mo - 1;
    t.tm_mday = d;
    t.tm_hour = h;
    t.tm_min = mi;
    t.tm_sec = s - seconds;
    t.tm_isdst = -1;
    const time_t epoch = std::mktime(&t);
    if (epoch < 0) return {};
    struct tm out{};
    ::localtime_r(&epoch, &out);
    return std::format("{:04d}-{:02d}-{:02d} {:02d}:{:02d}:{:02d}.{:03d}",
                       out.tm_year + 1900, out.tm_mon + 1, out.tm_mday,
                       out.tm_hour, out.tm_min, out.tm_sec, ms);
}

// recorder.h / reports.h / look_back.h are implemented in src/platform/reports_linux.cpp.

// ─── kept_process.h / piped_program.h ───────────────────────────────────────

struct KeptProcess::State {
    std::string id;
    std::string problem;
    uint64_t lastLine = 0;
    uint64_t lastBefore = 0;
};

KeptProcess::KeptProcess() : m_state(std::make_unique<State>()) {}
KeptProcess::~KeptProcess() = default;
KeptProcess::KeptProcess(KeptProcess&&) noexcept = default;
KeptProcess& KeptProcess::operator=(KeptProcess&&) noexcept = default;
bool KeptProcess::Start(const KeeperPlace&, const fs::path&, const std::vector<std::string>&, const fs::path&, const std::wstring&) {
    m_state->problem = "Keepers (nexthost) are not running on Linux yet";
    return false;
}
bool KeptProcess::Attach(const std::string&, uint64_t) { return false; }
bool KeptProcess::WasAlone(const fs::path&, const std::string&) { return false; }
void KeptProcess::Send(const std::vector<std::string>&) {}
void KeptProcess::SendLine(const std::string&) {}
void KeptProcess::SendAllAndClose(const std::string&) {}
std::vector<std::string> KeptProcess::ReadLines() { return {}; }
bool KeptProcess::IsRunning() const { return false; }
unsigned long KeptProcess::ExitCode() const { return 1; }
unsigned long KeptProcess::Id() const { return 0; }
void KeptProcess::Kill() {}
void KeptProcess::Leave() {}
const std::string& KeptProcess::Keeper() const { return m_state->id; }
uint64_t KeptProcess::LastLine() const { return m_state->lastLine; }
uint64_t KeptProcess::LastBefore() const { return m_state->lastBefore; }
void KeptProcess::Have(uint64_t) {}
bool KeptProcess::IsRefused() const { return false; }
bool KeptProcess::EndRefused(const std::string&) { return false; }
bool KeptProcess::Knows(const std::string&, unsigned long, std::string_view) { return false; }
std::vector<std::string> KeptProcess::HeldKeepers() { return {}; }
bool KeptProcess::IsTaken() const { return false; }
bool KeptProcess::TakesInput() const { return false; }
std::string KeptProcess::Problem() const { return m_state->problem; }
void KeptProcess::Open(std::string, std::string, const KeeperPlace*) {}

std::string KeptTerminal::Start(const KeeperPlace&, const fs::path&, const std::vector<std::string>&, const fs::path&, int, int, const std::wstring&) {
    return "Keepers (nexthost) are not running on Linux yet";
}
bool KeptTerminal::Attach(const std::string&) { return false; }
bool KeptTerminal::Write(std::string_view) { return false; }
std::string KeptTerminal::Read() { return {}; }
bool KeptTerminal::HasAllBefore() const { return true; }
void KeptTerminal::Resize(int, int) {}
KeptTerminal::Size KeptTerminal::SizeBefore() const { return {}; }

// PipedProgram is implemented in src/platform/piped_program_linux.cpp.

} // namespace next

#endif
