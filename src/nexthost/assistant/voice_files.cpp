#include "nexthost/assistant/voice_files.h"
#include "platform/file_hash.h"
#include "platform/files.h"
#include "platform/process.h"
#include "platform/web_send.h"
#include <algorithm>
#include <atomic>
#include <format>
#include <fstream>
#include <mutex>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

/// What came whole, with its sums. Written after each piece.
constexpr const char* kMark = "files.json";
/// There from the press until all is there, so that the next host goes on.
constexpr const char* kWanted = "wanted";
constexpr const char *kPartEnd = ".part", *kUnpacking = "unpacking";
/// Seconds before it asks again when the connection broke. A try that brought something begins them anew.
constexpr int kWaits[] = {2, 8, 30};
constexpr uint64_t kSpare = 100'000'000; // bytes that stay free on the disk
constexpr auto kLook = std::chrono::milliseconds(100);

struct Stopped {};

fs::path PartOfPiece(const fs::path& folder, const VoicePiece& piece) { return folder / (piece.folder + "-" + piece.sha256.substr(0, 8) + kPartEnd); }

uint64_t SizeOf(const fs::path& file) {
    std::error_code failed;
    const uint64_t size = fs::file_size(file, failed);
    return failed ? 0 : size;
}

std::string Megabytes(uint64_t bytes) { return std::format("{} MB", (bytes + 999'999) / 1'000'000); }

std::vector<VoicePiece> MissingOf(const VoicePrograms& programs) {
    const Json mark = Json::parse(ReadFile(programs.files / kMark), nullptr, false);
    std::vector<VoicePiece> missing = VoicePiecesOf(programs);
    std::erase_if(missing, [&](const VoicePiece& piece) {
        const bool isMarked = mark.is_array() && std::ranges::any_of(mark, [&](const Json& each) { return each.is_object() && each.value("sha256", "") == piece.sha256; });
        return isMarked && std::ranges::all_of(piece.files, [&](const VoicePiece::File& file) { return SizeOf(programs.files / piece.folder / file.name) == file.size; });
    });
    return missing;
}

} // namespace

bool HasVoiceFiles(const VoicePrograms& programs) {
    std::error_code failed;
    return fs::exists(programs.files / kMark, failed) && MissingOf(programs).empty();
}

// ─── One download, on a thread of its own ───────────────────────────────────

struct VoiceFiles::Job {
    VoicePrograms programs;
    std::vector<VoicePiece> missing;
    /// Wakes the host, and is empty after the host ended, which does not wait for this.
    std::function<void()> wake;
    std::mutex waking;
    std::atomic<bool> stops = false, hasEnded = false, isUnpacking = false;
    std::atomic<uint64_t> done = 0;
    uint64_t total = 0;
    /// Why it ended, to read after hasEnded.
    std::string problem;
    bool isWhole = false;

    void Run() {
        try {
            Prepare();
            for (const VoicePiece& piece : missing) Bring(piece);
            isWhole = true;
        } catch (const Stopped&) {
        } catch (const std::exception& wrong) {
            problem = wrong.what();
        }
        hasEnded = true;
        Wake();
    }

private:
    void Wake() {
        const std::lock_guard lock(waking);
        if (wake) wake();
    }

    void Prepare() {
        std::error_code failed;
        fs::create_directories(programs.files, failed);
        // Halves of files that this build does not want.
        for (const auto& each : fs::directory_iterator(programs.files, failed))
            if (each.path().extension() == kPartEnd && std::ranges::none_of(missing, [&](const VoicePiece& piece) { return PartOfPiece(programs.files, piece) == each.path(); })) fs::remove(each.path(), failed);
        uint64_t needs = kSpare;
        for (const VoicePiece& piece : missing) {
            needs += piece.size - std::min(piece.size, SizeOf(PartOfPiece(programs.files, piece)));
            if (piece.isArchive)
                for (const VoicePiece::File& file : piece.files) needs += file.size;
        }
        const uint64_t room = programs.room ? *programs.room : fs::space(programs.files, failed).available;
        if (room < needs) throw std::runtime_error(std::format("The disk has {} free, and the voice needs {}", Megabytes(room), Megabytes(needs)));
    }

    void Bring(const VoicePiece& piece) {
        const fs::path part = PartOfPiece(programs.files, piece);
        const uint64_t before = done;
        Download(piece, part, before);
        if (HashOfFile(part) != piece.sha256) Refuse(piece, part);
        if (stops) throw Stopped();
        isUnpacking = true, Wake();
        Place(piece, part);
        isUnpacking = false;
        Mark(piece);
    }

    [[noreturn]] static void Refuse(const VoicePiece& piece, const fs::path& part) {
        std::error_code failed;
        fs::remove(part, failed);
        throw std::runtime_error(std::format("{} is not the file that was expected, so it was deleted", piece.name));
    }

    void Tell(uint64_t now) {
        const auto percent = [&](uint64_t bytes) { return total ? bytes * 100 / total : 0; };
        if (percent(done.exchange(now)) != percent(now)) Wake();
    }

    void Rest(int seconds) const {
        for (const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds); std::chrono::steady_clock::now() < until; std::this_thread::sleep_for(kLook))
            if (stops) throw Stopped();
    }

    void Download(const VoicePiece& piece, const fs::path& part, uint64_t before) {
        std::error_code failed;
        for (size_t falls = 0;;) {
            const uint64_t from = SizeOf(part);
            Tell(before + std::min(from, piece.size));
            if (from == piece.size) return;
            if (from > piece.size) Refuse(piece, part);
            uint64_t have = from;
            const WebReply reply = Ask(piece, part, before, have);
            if (stops) throw Stopped();
            if (have > piece.size) Refuse(piece, part);
            if (have == piece.size) continue;
            if (reply.status == 416) { // nothing of ours is there to go on with
                fs::remove(part, failed);
                if (!from) throw std::runtime_error(std::format("The server has no {}", piece.name));
                continue;
            }
            const bool isRefused = reply.status >= 300 && reply.status < 500 && reply.status != 408 && reply.status != 429;
            if (isRefused) throw std::runtime_error(std::format("The server answered {} for {}", reply.status, piece.name));
            if (have > from) falls = 0;
            if (falls == std::size(kWaits)) throw std::runtime_error("The download stopped: " + (reply.problem.empty() ? "the server ended it too early" : reply.problem));
            Rest(kWaits[falls++]);
        }
    }

    /// One request. `have` grows with what came, and a byte too many ends it.
    WebReply Ask(const VoicePiece& piece, const fs::path& part, uint64_t before, uint64_t& have) {
        WebRequest request{.address = piece.address, .seconds = 30, .connects = 15};
        if (have) request.headers.emplace_back("Range", std::format("bytes={}-", have));
        std::ofstream file;
        bool isFull = false;
        WebReply reply = StreamWeb(request, {}, [&](const WebReply& head, std::string_view bytes) {
            if (stops) return false;
            if (!file.is_open()) {
                const auto range = head.headers.find("content-range");
                const bool goesOn = head.status == 206 && range != head.headers.end() && range->second.starts_with(std::format("bytes {}-", have));
                if (!goesOn && head.status != 200) return false;
                if (!goesOn) have = 0; // the server begins again
                file.open(part, std::ios::binary | (goesOn ? std::ios::app : std::ios::trunc));
            }
            file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            if (!file) return isFull = true, false;
            have += bytes.size();
            Tell(before + std::min(have, piece.size));
            return have <= piece.size;
        });
        file.close();
        if (isFull) throw std::runtime_error("The files of the voice cannot be written. Is the disk full?");
        return reply;
    }

    /// Only the files of the table leave the folder where an archive was opened, and only with the right sums.
    void Place(const VoicePiece& piece, const fs::path& part) const {
        const fs::path opened = programs.files / kUnpacking, folder = programs.files / piece.folder;
        std::error_code failed;
        fs::remove_all(opened, failed);
        fs::create_directories(folder, failed);
        if (piece.isArchive) Unpack(piece, part, opened);
        for (const VoicePiece::File& file : piece.files) {
            const fs::path from = piece.isArchive ? opened / PathFrom(piece.inside) / PathFrom(file.name) : part;
            if (!fs::is_regular_file(fs::symlink_status(from, failed)) || SizeOf(from) != file.size || HashOfFile(from) != file.sha256) throw std::runtime_error(std::format("{} of {} is not the file that was expected", file.name, piece.name));
            fs::rename(from, folder / PathFrom(file.name), failed);
            if (failed) throw std::runtime_error(std::format("{} cannot be written: {}", file.name, failed.message()));
        }
        fs::remove_all(opened, failed), fs::remove(part, failed);
    }

    void Unpack(const VoicePiece& piece, const fs::path& part, const fs::path& to) const {
        std::error_code failed;
        fs::create_directories(to, failed);
        // By names from that folder, because tar reads its arguments in the letters of old programs.
        std::vector<std::string> arguments{"-xf", "../" + PathText(part.filename())};
        for (const VoicePiece::File& file : piece.files) arguments.push_back(piece.inside + file.name);
        ChildProcess tar;
#ifdef _WIN32
        wchar_t system[MAX_PATH] = {};
        GetSystemDirectoryW(system, MAX_PATH);
        if (!tar.StartWithChildren(fs::path(system) / "tar.exe", arguments, to)) throw std::runtime_error("The program tar of Windows did not start, and the files of the voice need it");
#else
        if (!tar.StartWithChildren(fs::path("tar"), arguments, to)) throw std::runtime_error("The program tar did not start, and the files of the voice need it");
#endif
        for (; tar.IsRunning(); std::this_thread::sleep_for(kLook)) {
            tar.ReadLines();
            if (stops) {
                tar.Kill();
                throw Stopped();
            }
        }
        if (tar.ExitCode()) throw std::runtime_error(std::format("{} could not be unpacked", piece.name));
    }

    void Mark(const VoicePiece& piece) const {
        const fs::path file = programs.files / kMark;
        Json mark = Json::parse(ReadFile(file), nullptr, false);
        if (!mark.is_array()) mark = Json::array();
        mark.push_back({{"name", piece.name}, {"address", piece.address}, {"sha256", piece.sha256}, {"licence", piece.licence}, {"licence-address", piece.licenceAddress}});
        if (const std::string wrong = WriteWhole(file, mark.dump(1) + "\n"); !wrong.empty()) throw std::runtime_error(wrong);
    }
};

// ─── On the thread of the host ──────────────────────────────────────────────

VoiceFiles::VoiceFiles() = default;
VoiceFiles::~VoiceFiles() { Close(); }

void VoiceFiles::Close() {
    if (!m_job) return;
    m_job->stops = true;
    const std::lock_guard lock(m_job->waking);
    m_job->wake = nullptr;
}

void VoiceFiles::Get(HostBase& host) {
    const fs::path folder = host.Voice().files;
    std::error_code failed;
    fs::create_directories(folder, failed);
    m_problem = WriteWhole(folder / kWanted, "");
    m_isWanted = m_problem.empty(), m_hasLooked = true;
    Update(host);
}

void VoiceFiles::Stop(HostBase& host) {
    std::error_code failed;
    fs::remove(host.Voice().files / kWanted, failed);
    m_isWanted = false;
    if (m_job) m_job->stops = true;
}

void VoiceFiles::Update(HostBase& host) {
    const VoicePrograms programs = host.Voice();
    std::error_code failed;
    if (!std::exchange(m_hasLooked, true)) m_isWanted = fs::exists(programs.files / kWanted, failed);
    if (m_job && m_job->hasEnded) {
        const std::shared_ptr<Job> ended = std::exchange(m_job, nullptr);
        if (ended->isWhole || !ended->problem.empty()) {
            m_problem = ended->problem;
            if (!m_problem.empty()) host.Log(LogLevel::Warning, "assistant", "The files of the voice: " + m_problem);
            Stop(host);
        }
    }
    if (m_isWanted && (!host.Setting("assistant.enabled") || host.SettingText("assistant.voice") == "Off")) Stop(host);
    if (!m_isWanted || m_job) return;
    const auto job = std::make_shared<Job>();
    job->programs = programs, job->missing = MissingOf(programs), job->wake = [&host] { host.Wake(); };
    for (const VoicePiece& piece : job->missing) job->total += piece.size;
    m_problem.clear(), m_job = job;
    std::thread([job] { job->Run(); }).detach();
}

void VoiceFiles::Describe(HostBase& host, Json& state, bool isShown) const {
    if (m_isWanted) state["microphone"] = m_job && m_job->isUnpacking ? "unpacking" : "downloading";
    if (!isShown) return; // nobody wakes a hidden bar for a number
    const VoicePrograms programs = host.Voice();
    uint64_t total = 0, done = 0;
    Json pieces = Json::array();
    std::string from;
    for (const VoicePiece& piece : m_isWanted && m_job ? m_job->missing : MissingOf(programs)) {
        total += piece.size, done += std::min(piece.size, SizeOf(PartOfPiece(programs.files, piece)));
        pieces.push_back({{"name", piece.name}, {"licence", piece.licence}});
        const size_t start = piece.address.find("://") + 3;
        const std::string server = piece.address.substr(start, piece.address.find_first_of(":/", start) - start);
        if (!from.contains(server)) from += (from.empty() ? "" : ", ") + server;
    }
    if (m_isWanted && m_job) done = m_job->done;
    std::error_code failed;
    const bool hasProgram = !programs.program.empty() && fs::exists(programs.program, failed);
    constexpr uint64_t kMega = 1'000'000;
    state["voiceFiles"] = {{"size", (total + kMega - 1) / kMega}, {"done", done / kMega}, {"percent", total ? done * 100 / total : 0}, {"from", from}, {"pieces", pieces}, {"problem", m_problem}, {"hasProgram", hasProgram}};
}

} // namespace next
