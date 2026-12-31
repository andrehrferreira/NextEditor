#pragma once
#include "code/text_buffer.h"
#include "platform/later.h"
#include "ui/find_text.h"
#include <atomic>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// Looks for a text in a buffer, and changes what it finds. After a change of the text only the lines that changed are looked at
/// again, and what would take longer than a frame can wait goes to another thread.
class TextFind {
public:
    struct Match {
        Position at;
        int size = 0;
        Position End() const { return {at.line, at.column + size}; }
    };

    explicit TextFind(TextBuffer& buffer) : m_buffer(buffer) {}
    ~TextFind() { Stop(); }
    TextFind(const TextFind&) = delete;
    TextFind& operator=(const TextFind&) = delete;

    /// What to look for from now on. An empty text finds nothing.
    void Ask(const TextQuery& query);
    /// Keeps the matches in step with the text. Once per frame, and after a change, with what the buffer says that changed.
    void Follow(ChangedLines changed);
    /// The matches are not known yet.
    bool IsWorking() const { return m_searching.IsWorking(); }
    /// In the order of the text.
    const std::vector<Match>& Matches() const { return m_matches; }
    /// Why nothing can be found, for a regular expression that is wrong.
    const std::string& Problem() const { return m_problem; }

    /// Looks only in the part that is selected now, or in all the text again.
    void KeepInSelection(bool keep);
    bool IsInSelection() const { return m_buffer.part.has_value(); }

    /// The match after the start of the selection, the one before it, or with 0 the first one from it on. Goes around the ends.
    const Match* Beside(int direction) const;
    /// Number of the selected match, from 1, and 0 when none is.
    size_t Selected() const;
    /// Puts a text in the place of the selected match. With a regular expression, $1 is a group and $& all that was found.
    void Replace(const std::string& with);
    /// The same for all the matches, as one step of undo.
    void ReplaceAll(const std::string& with);

private:
    struct Found {
        std::vector<Match> matches;
        std::string problem;
    };
    /// What can be looked at in a line, as its start and size. Nothing when the line is outside of the part.
    std::optional<std::pair<int, int>> RoomIn(int line) const;
    std::string_view PieceOf(int line) const;
    void Search();
    void Take(Found found);
    void Stop();

    TextBuffer& m_buffer;
    TextQuery m_query;
    /// Null while there is nothing to look for.
    std::shared_ptr<const TextFinder> m_finder;
    std::vector<Match> m_matches;
    std::string m_problem;
    /// Lines that were not looked at yet, up to the one before `m_to`.
    int m_from = 0;
    int m_to = 0;
    /// Lines of the text when it was seen last.
    int m_count = 0;
    Later<Found> m_searching;
    /// Tells the search of now to stop.
    std::shared_ptr<std::atomic<bool>> m_isOld;
};

} // namespace next
