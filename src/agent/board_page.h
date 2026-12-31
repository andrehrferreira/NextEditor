#pragma once
#include "app/editor.h"
#include <memory>
#include <string>

namespace next {

struct BoardItem;
struct BoardPart;

/// The board as a tab: what waits for the person, the work in progress and the queue. Only the person uses it, because an
/// answer here counts as a word of theirs.
class BoardPage : public Editor {
public:
    const char* Kind() const override { return "Board"; }
    void Draw(App& app) override;
    bool CanSave() const override { return false; }
    std::string State() const override;

private:
    void DrawItem(App& app, BoardItem& item, const std::string& key);
    void DrawAnswers(App& app, BoardItem& item);
    /// The commands of mods that asked for a button here.
    void DrawButtons(App& app);
    void Answer(App& app, BoardItem& item, const std::string& answer);

    /// The item whose box is open.
    std::string m_open;
    /// Taken away at the next frame, because this one still draws it.
    std::shared_ptr<const BoardItem> m_removed;
    /// For the checks of the editor.
    std::string m_state;
};

} // namespace next
