#pragma once
#include "platform/later.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>

namespace next {

class App;
class CodeEditor;

/// The texts that are not saved and are too large to be written with the session each time that it changes. Each one has a file of
/// its own beside the session, which gets the text when the person rests. The copy is made a bit in each frame, and another thread writes it.
class LargeTexts {
public:
    /// `session` is the file that names the ones of here, and `named` are those of before.
    void Open(std::filesystem::path session, std::set<std::string> named);
    /// Goes on with them, or with `now` writes all that is missing at once. Returns if the files have the texts as they are on the screen.
    bool Follow(App& app, double time, bool now);

    static bool IsLarge(const CodeEditor& editor);
    struct Kept {
        /// Without its folder. Empty before the first one is written.
        std::string name;
        /// Of the file that the text was written over.
        std::string version;
        /// How the text was called when it was written.
        int revision = -1;
    };
    Kept Of(const CodeEditor& editor) const;
    /// The path of a file that a session names. Empty when it is not there or cannot be read, and the log says so.
    std::filesystem::path Find(App& app, const std::string& name);
    /// Deletes the files that the session no longer names. Those that this window did not know stay for some days, because they may have
    /// the only copy of a text: an older editor does not know them and leaves them out of the session. Call it after the session was written.
    void DropOthers(const std::set<std::string>& named);

private:
    struct Written {
        std::string problem;
        std::string version;
    };
    struct Text {
        Kept kept;
        /// What another thread writes now.
        Kept next;
        Later<Written> writing;
        /// The change that the copy is of, and since when the text is as it is and the file is old.
        int seen = -1;
        double seenAt = 0;
        double oldSince = 0;
        std::string copy;
        size_t line = 0;
    };
    void Advance(App& app, const CodeEditor& editor, Text& text, double time);
    /// Tells the person why a text was not written, once for each reason. Empty when it was.
    void Note(App& app, const std::string& problem);
    std::string NewName();

    std::filesystem::path m_session;
    std::map<uint64_t, Text> m_texts;
    /// The names in the session, and those of before that could not be read.
    std::set<std::string> m_named, m_unread;
    /// There can be a file that nobody needs, although the names are the same.
    bool m_hasOthers = true;
    std::string m_problem;
    int m_count = 0;
};

} // namespace next
