#include "update/release.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "platform/process.h"
#include "platform/sha256.h"
#include "platform/web_send.h"
#include "platform/zip.h"
#include "settings/settings.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <ctime>
#include <format>
#include <fstream>
#include <json.hpp>
#include <optional>
#include <windows.h>

namespace next {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

/// Only the release workflow puts this into the program: "github". A check writes the address of a server of this computer there.
constexpr const wchar_t* kResource = L"RELEASES";
constexpr const char* kLook = "https://api.github.com/repos/andrehrferreira/NextEditor/releases/latest";
constexpr const char* kFiles = "https://github.com/andrehrferreira/NextEditor/releases/download/";
/// Where GitHub sends who asks for a file of a release.
constexpr std::array kKeepers{"https://release-assets.githubusercontent.com/", "https://objects.githubusercontent.com/"};
/// GitHub wants a name. This one says nothing about the person, and not the version either.
constexpr const char* kClient = "release-look";
constexpr const char* kSums = "SHA256SUMS.txt";

constexpr double kBetweenTurns = 60;
constexpr int64_t kDay = 24 * 3600, kHour = 3600;
constexpr size_t kMostAnswer = 2u << 20, kMostSums = 64u << 10, kMostUnpacked = size_t{1} << 30, kMostFiles = 4096, kMostNews = 4000;
constexpr uint64_t kMostFile = 512u << 20;
constexpr int kMostSteps = 3;

using Version = std::array<int, 3>;

/// Three numbers with a point between them, and nothing else.
std::optional<Version> VersionFrom(std::string_view text) {
    Version version{};
    const char *at = text.data(), *const end = at + text.size();
    for (size_t i = 0; i < version.size(); ++i) {
        if (i > 0) {
            if (at == end || *at != '.') return std::nullopt;
            ++at;
        }
        const auto [next, problem] = std::from_chars(at, end, version[i]);
        if (problem != std::errc() || next - at > 5 || *at == '-') return std::nullopt;
        at = next;
    }
    return at == end ? std::optional(version) : std::nullopt;
}

/// The version that a program says in its properties.
std::optional<Version> VersionOf(const fs::path& program) {
    const DWORD size = GetFileVersionInfoSizeW(program.c_str(), nullptr);
    std::vector<char> room(size);
    void* found = nullptr;
    UINT length = 0;
    if (!size || !GetFileVersionInfoW(program.c_str(), 0, size, room.data()) || !VerQueryValueW(room.data(), L"\\", &found, &length) || length < sizeof(VS_FIXEDFILEINFO)) return std::nullopt;
    const auto& info = *static_cast<const VS_FIXEDFILEINFO*>(found);
    return Version{HIWORD(info.dwFileVersionMS), LOWORD(info.dwFileVersionMS), HIWORD(info.dwFileVersionLS)};
}

std::string TextOfResource() {
    const HRSRC place = FindResourceW(nullptr, kResource, MAKEINTRESOURCEW(10)); // RT_RCDATA
    const HGLOBAL loaded = place ? LoadResource(nullptr, place) : nullptr;
    return loaded ? std::string(static_cast<const char*>(LockResource(loaded)), SizeofResource(nullptr, place)) : "";
}

/// If the MSI installed the editor in this folder.
bool IsInstalledByWindows(const fs::path& app) {
    wchar_t path[1024] = {};
    DWORD size = sizeof path;
    std::error_code problem;
    return RegGetValueW(HKEY_CURRENT_USER, L"Software\\NextEditor", L"AppFolder", RRF_RT_REG_SZ, nullptr, path, &size) == ERROR_SUCCESS && fs::equivalent(path, app, problem);
}

/// The part of the text of a release that tells what is new.
std::string NewsOf(std::string text) {
    std::erase(text, '\r');
    constexpr std::string_view kTitle = "## What is new\n";
    const size_t title = text.find(kTitle);
    if (title == std::string::npos) return "";
    std::string news = text.substr(title + kTitle.size());
    news.resize(std::min(news.find("\n## "), news.size()));
    news.erase(0, news.find_first_not_of('\n'));
    for (size_t at; (at = news.find("**")) != std::string::npos;) news.erase(at, 2); // a tip has no bold text
    if (news.size() > kMostNews) {
        news.resize(news.rfind('\n', kMostNews) == std::string::npos ? 0 : news.rfind('\n', kMostNews));
        news += "\n...";
    }
    while (news.ends_with('\n')) news.pop_back();
    return news;
}

std::string FileFor(const std::string& version, bool isInstalledByWindows) { return std::format("NextEditor-{}-windows-x64.{}", version, isInstalledByWindows ? "msi" : "zip"); }

/// The release in an answer of GitHub. Without a version when it is not a newer one that this program can install.
Release ReadRelease(const std::string& answer, bool isInstalledByWindows) {
    const json all = json::parse(answer, nullptr, false);
    if (!all.is_object()) return {};
    try {
        const std::string tag = all.at("tag_name");
        const std::optional<Version> version = tag.starts_with('v') ? VersionFrom(tag.substr(1)) : std::nullopt, own = VersionOf(OwnProgram());
        if (!version || !own || *version <= *own || all.value("draft", false) || all.value("prerelease", false)) return {};
        Release release{.version = tag.substr(1), .file = FileFor(tag.substr(1), isInstalledByWindows)};
        if (const auto text = all.find("body"); text != all.end() && text->is_string()) release.news = NewsOf(*text);
        for (const json& file : all.at("assets")) {
            if (file.at("name") != release.file || file.value("state", "") != "uploaded") continue;
            const std::string digest = file.at("digest");
            release.size = file.at("size");
            constexpr std::string_view kKind = "sha256:";
            if (!digest.starts_with(kKind) || digest.size() != kKind.size() + 64 || !release.size || release.size > kMostFile) return {};
            release.sha256 = digest.substr(kKind.size());
            return release;
        }
    } catch (const json::exception&) {
        return {}; // not the answer that GitHub describes
    }
    return {};
}

/// Asks an address of the releases. It goes on only to where GitHub keeps files.
WebReply Get(std::string address, const std::string& files, const WebSink& sink) {
    std::vector<std::string> allowed(kKeepers.begin(), kKeepers.end());
    if (IsOwnComputer(files)) allowed.clear();
    allowed.push_back(files);
    for (int step = 0;; ++step) {
        WebRequest request{.address = address};
        request.headers.emplace_back("User-Agent", kClient);
        request.staysThere = true;
        WebReply reply = StreamWeb(request, {}, [&](const WebReply& head, std::string_view piece) { return head.status != 200 || sink(head, piece); });
        const auto next = reply.headers.find("location");
        if (reply.status < 300 || reply.status >= 400 || next == reply.headers.end()) return reply;
        if (step == kMostSteps) return {.mayHaveArrived = true, .problem = "GitHub sent it from one address to the next too often"};
        address = next->second;
        if (!IsUnder(address, allowed)) return {.mayHaveArrived = true, .problem = "It was sent to an address that is not of GitHub, and did not go there"};
    }
}

std::string ProblemOf(const WebReply& reply) {
    if (!reply.problem.empty()) return reply.problem;
    return reply.status == 200 ? "" : std::format("the answer was {}", reply.status);
}

/// If a name of the zip stays in the folder where it is unpacked, and Windows writes it as it is.
bool StaysInside(std::string_view name) {
    if (name.empty() || name.size() > 200) return false;
    for (size_t at = 0; at <= name.size();) {
        const size_t end = std::min(name.find('/', at), name.size());
        const std::string_view part = name.substr(at, end - at);
        if (part.empty() || part.ends_with('.') || part.ends_with(' ')) return false; // also . and ..
        if (std::ranges::any_of(part, [](unsigned char letter) { return letter < ' ' || std::string_view("\\:*?\"<>|").contains(static_cast<char>(letter)); })) return false;
        at = end + 1;
    }
    return true;
}

/// Writes the files of the zip. Returns what is wrong with it.
std::string Unpack(const fs::path& zip, const fs::path& to) {
    std::string problem;
    const std::map<std::string, std::string> files = ReadZip(ReadFile(zip), problem, kMostUnpacked, kMostFiles);
    if (!problem.empty()) return problem;
    for (const auto& [name, text] : files)
        if (!StaysInside(name)) return "it has a file that would leave its folder";
    for (const auto& [name, text] : files) {
        const fs::path file = to / PathFrom(name);
        std::error_code failed;
        fs::create_directories(file.parent_path(), failed);
        std::ofstream stream(file, std::ios::binary);
        stream.write(text.data(), static_cast<std::streamsize>(text.size()));
        stream.close();
        if (!stream) return PathText(file) + " could not be written";
    }
    return "";
}

/// The SHA-256 of a file in the text that sha256sum writes.
std::string SumOf(const std::string& sums, const std::string& file) {
    const size_t at = sums.find("  " + file + "\n");
    return at != std::string::npos && at >= 64 && (at == 64 || sums[at - 65] == '\n') ? sums.substr(at - 64, 64) : "";
}

/// Downloads the file of a release into the folder and checks it. Returns what is wrong.
std::string Download(const Release& release, const std::string& files, const fs::path& to, std::atomic<uint64_t>& arrived) {
    const std::string from = files + "v" + release.version + "/";
    std::string sums;
    const WebReply read = Get(from + kSums, files, [&](const WebReply&, std::string_view piece) { return (sums += piece).size() <= kMostSums; });
    if (const std::string wrong = ProblemOf(read); !wrong.empty()) return std::string(kSums) + ": " + wrong;
    if (SumOf(sums, release.file) != release.sha256) return "GitHub and SHA256SUMS.txt do not name the same SHA-256";

    const fs::path file = to / release.file;
    std::ofstream stream(file, std::ios::binary);
    uint64_t size = 0;
    const WebReply reply = Get(from + release.file, files, [&](const WebReply&, std::string_view piece) {
        size += piece.size();
        arrived = size;
        return size <= release.size && stream.write(piece.data(), static_cast<std::streamsize>(piece.size())).good();
    });
    stream.close();
    if (const std::string wrong = ProblemOf(reply); !wrong.empty()) return wrong;
    if (!stream) return "it could not be written to the disk";
    if (size != release.size) return "it did not come whole";
    return HashOfFile(file) == release.sha256 ? "" : "its SHA-256 is another one";
}

} // namespace

void Releases::Open(const fs::path& store) {
    const std::string where = TextOfResource();
    if (where.empty()) return void(m_whyOff = "Off here: this editor was built on this computer. Only a release that was downloaded looks for the next one");
    if (AppFolder().empty() || store.empty()) return void(m_whyOff = "Off here: this copy is not in the folder app\\current of a release");
    if (where == "github") m_look = kLook, m_files = kFiles;
    else if (IsOwnComputer(where)) m_look = where + "latest", m_files = where + "download/";
    else return void(m_whyOff = "Off here: this program does not say where its releases are");
    m_whyOff.clear();
    m_store = store;
    m_isInstalledByWindows = IsInstalledByWindows(AppFolder());
}

const Release* Releases::Found() const { return m_whyOff.empty() && !m_found.version.empty() && GetSettings().On("updates.look") ? &m_found : nullptr; }

float Releases::Progress() const { return m_arrived && m_found.size ? static_cast<float>(static_cast<double>(m_arrived->load()) / static_cast<double>(m_found.size)) : 0; }

void Releases::Update(App& app, double now) {
    if (!m_whyOff.empty()) return;
    if (const std::optional<Seen> seen = m_looking.Take()) {
        if (seen->problem.empty()) m_found = ReadRelease(seen->answer, m_isInstalledByWindows);
        if (m_isOfPerson && !seen->problem.empty()) app.Notify(LogLevel::Warning, "Update", "GitHub could not be asked for a new release: " + seen->problem);
        else if (m_isOfPerson && m_found.version.empty()) app.Notify(LogLevel::Info, "Update", "There is no newer release that this editor can install");
        else if (!seen->problem.empty()) app.Log(LogLevel::Info, "Update", "No look for a new release: " + seen->problem);
        m_isOfPerson = false;
    }
    if (const std::optional<Ready> ready = m_download.Take()) {
        if (!ready->problem.empty()) app.Notify(LogLevel::Error, "Update", std::format("NextEditor {} was not installed, and nothing changed: {}", m_found.version, ready->problem));
        else m_ready = *ready, Upgrade(app);
    }
    if (m_looking.IsWorking() || m_download.IsWorking()) app.host.WakeIn(0.2);
    if (now < m_nextTurn) return;
    const bool isFirst = m_nextTurn == 0; // the updater that opened this window can still be at work
    m_nextTurn = now + kBetweenTurns;
    if (const fs::path folder = m_store / "updates"; !isFirst && !m_download.IsWorking() && m_ready.build.empty() && m_ready.installer.empty()) {
        std::error_code problem;
        if (const FileTurn turn(folder, 0); fs::exists(folder, problem) && turn.IsMine()) fs::remove_all(folder, problem); // of an upgrade that is over
    }
    if (GetSettings().On("updates.look") && !m_looking.IsWorking() && !m_download.IsWorking()) ReadLastLook(app);
}

/// Every window shows what one of them found, and one look a day is for all of them.
void Releases::ReadLastLook(App&) {
    const fs::path file = m_store / "release.json";
    const FileTurn turn(file, 0);
    if (!turn.IsMine()) return; // another window is at it
    const json last = json::parse(ReadFile(file), nullptr, false);
    const auto number = [&](const char* name) { return last.is_object() && last.contains(name) && last[name].is_number_integer() ? last[name].get<int64_t>() : 0; };
    if (last.is_object() && last.contains("answer") && last["answer"].is_string()) m_found = ReadRelease(last["answer"], m_isInstalledByWindows);
    const int64_t now = std::time(nullptr), next = number("next");
    if (now < next && next <= now + kDay) return; // a clock that was wrong does not stop it for years
    // Written before the look, so that no other window does the same.
    json mine = last.is_object() ? last : json::object();
    mine["next"] = now + kDay;
    if (WriteWhole(file, mine.dump()).empty()) StartLook(false);
}

void Releases::StartLook(bool isOfPerson) {
    m_isOfPerson = isOfPerson;
    m_looking.Start([look = m_look, files = m_files, file = m_store / "release.json"] {
        Seen seen;
        bool isTooLarge = false;
        const WebReply reply = Get(look, files, [&](const WebReply&, std::string_view piece) { return isTooLarge = (seen.answer += piece).size() > kMostAnswer, !isTooLarge; });
        seen.hasArrived = reply.mayHaveArrived || reply.status != 0;
        // Without any release GitHub says 404.
        if (reply.status == 404) seen.answer = "{}";
        else seen.problem = isTooLarge ? "the answer is too large" : ProblemOf(reply);
        const FileTurn turn(file, 2000);
        json known = json::parse(ReadFile(file), nullptr, false);
        if (!known.is_object()) known = json::object();
        known["next"] = std::time(nullptr) + (seen.hasArrived ? kDay : kHour);
        if (seen.problem.empty()) known["answer"] = seen.answer;
        WriteWhole(file, known.dump(-1, ' ', false, json::error_handler_t::replace));
        return seen;
    });
}

void Releases::Look(App& app) {
    if (!m_whyOff.empty()) return app.Notify(LogLevel::Info, "Update", m_whyOff);
    if (!m_looking.IsWorking() && !m_download.IsWorking()) StartLook(true);
    m_isOfPerson = true;
}

void Releases::Upgrade(App& app) {
    if (!m_whyOff.empty() || m_found.version.empty() || m_download.IsWorking()) return;
    const fs::path folder = m_store / "updates";
    std::error_code gone;
    if (!m_ready.problem.empty() || (!fs::exists(m_ready.build / "nexteditor.exe", gone) && !fs::exists(m_ready.installer, gone))) m_ready = {};
    if (!m_ready.build.empty() || !m_ready.installer.empty()) {
        app.updates.RestartInto(app, {.build = m_ready.build, .installer = m_ready.installer, .keep = folder});
        if (app.host.reopens) m_ready.turn.reset(); // the updater waits for it
        return;
    }
    m_arrived = std::make_shared<std::atomic<uint64_t>>(0);
    m_download.Start([release = m_found, files = m_files, folder, arrived = m_arrived, isInstalledByWindows = m_isInstalledByWindows]() -> Ready {
        const auto turn = std::make_shared<FileTurn>(folder, 0);
        if (!turn->IsMine()) return {.problem = "another window downloads or installs it now"};
        std::error_code problem;
        fs::remove_all(folder, problem);
        fs::create_directories(folder, problem);
        if (problem) return {.problem = PathText(folder) + ": " + problem.message()};
        std::string wrong = Download(release, files, folder, *arrived);
        const fs::path file = folder / release.file, build = folder / "files/app/current";
        if (wrong.empty() && !isInstalledByWindows) {
            wrong = Unpack(file, folder / "files");
            if (wrong.empty() && VersionOf(build / "nexteditor.exe") != VersionFrom(release.version)) wrong = "the program in it is not the version " + release.version;
        }
        if (wrong.empty()) return isInstalledByWindows ? Ready{.installer = file, .turn = turn} : Ready{.build = build, .turn = turn};
        fs::remove_all(folder, problem);
        return {.problem = wrong};
    });
}

} // namespace next
