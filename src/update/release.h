#pragma once
#include "platform/files.h"
#include "platform/later.h"
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace next {

class App;

/// A release that GitHub has and that is newer than this program.
struct Release {
    std::string version = {};
    /// What is new in it, in the words of the release.
    std::string news = {};
    /// The file for the way in which this one was installed.
    std::string file = {};
    uint64_t size = 0;
    /// As GitHub calculated it when the file was uploaded.
    std::string sha256 = {};
};

/// Looks for a newer release of the editor and, after a click of the person, downloads, checks and installs it. Only in a program that
/// the release workflow made. See "A release from GitHub" in docs/specs/update-and-reopen.md.
class Releases {
public:
    /// `store` is the folder of what the editor remembers.
    void Open(const std::filesystem::path& store);
    /// Call once per frame.
    void Update(App& app, double now);
    /// Why this program never looks. Empty when it does.
    const std::string& WhyOff() const { return m_whyOff; }
    /// Looks now, also when there was a look today.
    void Look(App& app);
    /// Downloads the release that was found and opens the editor again in it.
    void Upgrade(App& app);
    /// The release that the button offers. Null when there is none, or the person does not want to know.
    const Release* Found() const;
    bool IsDownloading() const { return m_download.IsWorking(); }
    /// How much of the file is here, from 0 to 1.
    float Progress() const;

private:
    struct Seen {
        std::string answer;
        std::string problem;
        bool hasArrived = false;
    };
    struct Ready {
        std::filesystem::path build = {}, installer = {};
        std::string problem = {};
        /// No other window changes the folder from the check until the updater has it.
        std::shared_ptr<FileTurn> turn = {};
    };

    void ReadLastLook(App& app);
    void StartLook(bool isOfPerson);

    std::filesystem::path m_store;
    std::string m_whyOff = "This program does not know its folder yet";
    /// Where the releases are: GitHub, or a server of this computer in a check.
    std::string m_look, m_files;
    bool m_isInstalledByWindows = false;
    Release m_found;
    Later<Seen> m_looking;
    bool m_isOfPerson = false;
    double m_nextTurn = 0;
    Later<Ready> m_download;
    std::shared_ptr<std::atomic<uint64_t>> m_arrived;
    /// What was downloaded and checked, while the windows cannot close yet.
    Ready m_ready;
};

} // namespace next
