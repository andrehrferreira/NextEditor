#pragma once
#include "ui/find_text.h"
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;

/// Puts one text in the place of another in files of the folder. A file with a tab gets it in its editor, as one step of undo,
/// and one with unsaved text stays unsaved. It belongs to the window and not to the search, so it goes on while the side bar
/// shows something else.
class ReplaceWork {
public:
    struct Job {
        TextQuery query;
        std::string with;
        /// Files with the matches as the person sees them. A line that is not like that any more stays as it is.
        std::vector<FileMatches> files;
        /// The search found more than it lists.
        bool isCut = false;
    };
    /// Does it now.
    void Start(Job job);
    /// Asks first, with the numbers of places and files.
    void Ask(Job job) { m_asked = std::move(job); }
    /// Does a part of the work and draws the question. Once per frame.
    void Draw(App& app);
    bool IsBusy() const { return m_job || m_asked; }
    /// Files that were worked on since the last call.
    std::vector<std::string> TakeChanged() { return std::exchange(m_changed, {}); }

private:
    void Work(App& app);
    void DrawQuestion(App& app);
    void Finish(App& app);

    std::optional<Job> m_asked;
    std::optional<Job> m_job;
    size_t m_next = 0;
    size_t m_places = 0;
    size_t m_files = 0;
    /// Files where something stayed as it was.
    size_t m_left = 0;
    std::vector<std::string> m_changed;
};

ReplaceWork& GetReplaceWork();

} // namespace next
