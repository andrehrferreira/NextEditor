#pragma once
#include "nexthost/part.h"
#include <memory>

namespace next {

/// One thing that the voice needs and that is not in the editor: its library or a model.
struct VoicePiece {
    struct File {
        std::string name;
        uint64_t size = 0;
        std::string sha256;
    };
    std::string name = {}, address = {};
    uint64_t size = 0;
    std::string sha256 = {}, licence = {}, licenceAddress = {};
    /// It is an archive, and these files are in `inside` of it. Without this the download is the file itself.
    bool isArchive = false;
    std::string inside = {};
    /// Where they go, in voice/ of the folder of what the editor remembers.
    std::string folder = {};
    std::vector<File> files = {};
};

/// The pieces of this build, or in a check those that the check gave.
std::vector<VoicePiece> VoicePiecesOf(const VoicePrograms& programs);
/// If all the files are there and had the right SHA-256 when they came. Their sizes are looked at each time, and not their content.
bool HasVoiceFiles(const VoicePrograms& programs);

/// Brings the files of the voice to this computer. Nothing is asked of the network before the person pressed for it.
class VoiceFiles {
public:
    VoiceFiles();
    ~VoiceFiles();

    /// The person pressed: get what is missing, and go on with what came already.
    void Get(HostBase& host);
    /// The person does not want the rest now. What came stays for the next time.
    void Stop(HostBase& host);
    void Update(HostBase& host);
    /// The host ends. The next one goes on by itself.
    void Close();
    /// While the voice has no files: "microphone" becomes "downloading" or "unpacking" when they come, and "voiceFiles" has what the
    /// bar shows, when the bar is on the screen.
    void Describe(HostBase& host, Json& state, bool isShown) const;

private:
    struct Job;
    /// Of the running download, also of one that was told to stop and did not end yet.
    std::shared_ptr<Job> m_job;
    bool m_isWanted = false, m_hasLooked = false;
    std::string m_problem;
};

} // namespace next
