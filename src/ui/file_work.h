#pragma once
#include "platform/clipboard.h"
#include "platform/later.h"
#include "platform/move_files.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;

/// The tabs of a file, or of what is inside of a folder, go where it went, and close when `to` is empty because it was deleted.
void MoveDocuments(App& app, const std::string& from, const std::string& to);
/// The folders that were open in the tree stay open under their new name.
void MoveOpenFolders(App& app, const std::string& from, const std::string& to);

/// Copies and moves files and folders, one after the other. A copy works on another thread. Nothing that exists is written over:
/// the person chooses, and what gives its place goes to the Recycle Bin.
class FileWork {
public:
    /// Puts files in the clipboard, for this tree, for another window or for the Explorer of Windows.
    void ToClipboard(std::vector<std::filesystem::path> files, bool isCut);
    /// Brings the files of the clipboard into a folder.
    void Paste(const std::filesystem::path& folder);
    /// A copy beside the file, with a name that is free.
    void Duplicate(const std::filesystem::path& file);
    /// Dropped on a folder of the tree. A move asks first, because a drag can happen by accident.
    void Drop(const std::filesystem::path& file, const std::filesystem::path& folder, bool isCopy);
    /// If this one waits to be moved by a paste.
    bool IsCut(const std::filesystem::path& file) const;
    /// The path of what came last, once, for the tree to show it.
    std::optional<std::string> TakeArrived() { return std::exchange(m_arrived, {}); }
    /// Something is not done yet, or waits for an answer.
    bool IsBusy() const { return !m_steps.empty() || !m_jobs.empty(); }
    /// Name of what is copied now, empty when nothing is.
    std::string Copying() const;
    int CopiedFiles() const { return m_work ? m_work->files.load() : 0; }
    void Stop();

    /// Goes on with the work and asks what it has to ask, once in each frame.
    void Draw(App& app);

private:
    enum class Answer { None, Replace, KeepBoth, Skip };
    struct Job {
        std::filesystem::path from;
        /// The folder first, and the whole name when the job begins.
        std::filesystem::path to;
        bool isCopy = true;
        /// The person has to say yes.
        bool isAsked = false;
        bool replaces = false;
        /// Where it waits beside its place until all of it is there.
        std::filesystem::path part = {};
    };
    /// Something for the clipboard: files that go there, or a folder that gets what is there.
    struct ClipboardStep {
        std::vector<std::filesystem::path> files = {};
        bool isCut = false;
        std::filesystem::path folder = {};
        bool IsPaste() const { return files.empty(); }
    };
    void WorkWithClipboard(App& app);
    void Begin(App& app);
    void Bring(App& app);
    /// Puts what is beside its place into it.
    void Finish(App& app, const std::string& problem);
    void End() { m_jobs.erase(m_jobs.begin()), m_isBegun = false; }
    void Fail(App& app, const std::string& problem);
    void DrawQuestion(App& app);

    std::vector<Job> m_jobs;
    /// The first job has its name, and is copied or waits for an answer.
    bool m_isBegun = false;
    bool m_isAsking = false;
    /// What the person answered for all that follows.
    Answer m_forAll = Answer::None;
    bool m_isForAll = false;
    std::shared_ptr<CopyWork> m_work;
    Later<std::string> m_copying;
    /// One after the other in the order of the person, or a paste would get what was there before.
    std::vector<ClipboardStep> m_steps;
    /// The first one. Nothing inside when another program did not let go of the clipboard.
    Later<std::optional<FilesToPaste>> m_clipboard;
    std::vector<std::filesystem::path> m_cut;
    /// Of the clipboard, when the cut files went there.
    unsigned long m_cutVersion = 0;
    std::optional<std::string> m_arrived;
};

FileWork& GetFileWork();

} // namespace next
