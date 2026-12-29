#pragma once
#include "platform/later.h"
#include <filesystem>
#include <string>

namespace next {

class App;

/// A picture on its way to the clipboard. It belongs to the window and not to a tab, so that it also arrives when the person goes
/// to another tab at once, to paste it there.
class CopyPicture {
public:
    /// Copies the picture of a file in its own size. `moment` is which one of a file that moves, from 0.
    void Start(App& app, const std::filesystem::path& file, int moment);
    /// Once per frame.
    void Update(App& app);
    /// It was copied a moment ago, so its button says so.
    bool IsDone(const std::filesystem::path& file) const;
    /// How many arrived, for the checks.
    int Count() const { return m_count; }

private:
    std::filesystem::path m_file;
    /// Reads it and gives it to Windows, and says what went wrong.
    Later<std::string> m_copying;
    double m_giveUp = 0;
    double m_doneAt = -1;
    int m_count = 0;
};

} // namespace next
