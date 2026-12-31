#pragma once
#include "app/editor.h"
#include "code/code_view.h"
#include "platform/disk_text.h"
#include "platform/later.h"
#include "platform/process.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next {

/// What the saved session keeps of a file that is open.
struct CodeState {
    Position cursor;
    /// Where the selection began, equal to the cursor when nothing is selected.
    Position anchor;
    /// In lines from the top, so that it does not depend on the scale.
    float scroll = 0;
    /// The text, only when it is not saved.
    std::optional<std::string> unsaved;
    /// Version of the file that it was written over.
    std::string version;
};

/// Editor of a file of text.
class CodeEditor : public Editor {
public:
    CodeEditor(App& app, std::string path);

    const char* Kind() const override { return "Code"; }
    void BeginFrame(App& app, float seconds) override;
    void Draw(App& app) override;

    const std::string* UndoLabel() const override { return m_buffer.UndoLabel(); }
    const std::string* RedoLabel() const override { return m_buffer.RedoLabel(); }
    void Undo(App&) override { m_buffer.Undo(); }
    void Redo(App&) override { m_buffer.Redo(); }
    /// A file that is not shown as text has nothing to save.
    bool CanSave() const override { return m_refusal.empty(); }
    bool IsDirty() const override { return m_buffer.IsDirty(); }
    /// Asks for a place first when it has no file yet.
    void Save(App& app) override;
    /// The text as it goes to a file, with the mark, the tabs and the ends of line of the one that it came from.
    std::string TextForDisk() const;
    /// Saving loses nothing that another program wrote.
    bool CanSaveAlone() const { return CanSave() && m_disk.IsAsRead(); }
    /// Another text for the whole file, with the tabs and ends of line that it has on the disk. It is saved at once and is one step
    /// of undo. For a document that CanSaveAlone and is not dirty. Returns why it was not done, empty when it was.
    std::string Rewrite(App& app, std::string text, std::string label);
    std::string Status() const override;
    std::string State() const override;

    /// Without the text it is quick for a file of any size.
    CodeState Keep(bool withText = true) const;
    /// Its own among all the editors that this window ever had.
    uint64_t Number() const { return m_number; }
    /// The text of the file that this one was written over.
    std::shared_ptr<const std::string> OnDisk() const { return m_disk.Shared(); }
    /// Takes a state of before. A place that is no longer in the file goes to the nearest one. `unsaved` becomes the text, not
    /// saved yet.
    void Restore(const CodeState& state);
    /// Reads the file again when another program changed it and nothing here would be lost.
    void FollowFile(App& app);
    /// The first line on the screen, counted from 0, with the part of it that is above.
    float FirstLine() const { return m_view.FirstLine(); }
    void ScrollTo(float line) { m_view.ScrollTo(line); }

    /// Lines count from 1.
    void GoToLine(int line) { m_view.GoTo(line); }
    /// Closes or opens the block around the cursor, or all of them. Nothing of it is in the file.
    void Fold(bool isClosed) { m_view.Fold(isClosed); }
    void FoldAll(bool isClosed) { m_view.FoldAll(isClosed); }
    void AddCursors(int direction) { m_view.AddCursors(direction); }
    void SelectNext() { m_view.SelectNext(); }
    bool SelectAllSame() { return m_view.SelectAllSame(); }
    /// Takes the keyboard.
    void Focus() { m_view.Focus(); }
    bool HasKeys() const { return m_view.HasKeys(); }
    TextBuffer& Buffer() { return m_buffer; }
    CodeView& View() { return m_view; }
    const CodeView& View() const { return m_view; }
    const TextBuffer& Buffer() const { return m_buffer; }
    const std::vector<CodeProblem>& Problems() const { return m_problems; }
    /// What the language server found in the text as it is now, in the place of what it found before.
    void SetServerProblems(std::vector<CodeProblem> problems);
    /// Keeps them with their lines after so many lines came at the cursor, or went. The server says the exact places soon.
    void MoveServerProblems(int lines);
    /// Functions and types of the file, looked for when somebody asks.
    const std::vector<Symbol>& Symbols() const;
    const std::string& Path() const { return m_path; }
    std::string File() const { return m_path.substr(m_path.find_last_of('/') + 1); }
    const Language& Speech() const { return m_language; }

private:
    /// Takes the text of the disk, or why it is not shown.
    void Load(const std::filesystem::path& file);
    /// What the buffer gets of the text of the disk.
    std::string_view TextOfDisk() const;
    /// Looks for the tabs of the file beside the window, for the arrows in their places.
    void ReadTabs();
    void Check();
    void ReadPythonCheck();
    void RefreshDiffMarks(App& app);
    void TakeShortcuts(App& app);
    void Run(App& app);
    void DrawGoToLine(ImVec2 top);

    std::string m_path;
    uint64_t m_number;
    const Language& m_language;
    DiskText m_disk;
    TextBuffer m_buffer{""};
    CodeView m_view;
    /// Why the file is not shown, and more about it. Empty when it is.
    std::string m_refusal;
    std::string m_refusalDetail;
    /// Spaces that each tab of the file became.
    int m_tab = 4;
    bool m_hasTabs = false;
    Later<std::shared_ptr<const TabbedLines>> m_readingTabs;
    bool m_hasReturns = false;
    /// The three bytes that some programs put before a text in UTF-8. The person does not see them.
    bool m_hasMark = false;

    std::vector<CodeProblem> m_problems;
    std::vector<CodeProblem> m_checked;
    /// What the editor, plugins and mods found, and what the language server did. m_problems is both.
    std::vector<CodeProblem> m_found;
    std::vector<CodeProblem> m_served;
    void JoinProblems();
    mutable std::vector<Symbol> m_symbols;
    mutable int m_symbolsRevision = -1;
    int m_checkedRevision = -1;
    int m_seenRevision = 0;
    /// The text of the last commit, null when it has none, and the commit that it was read of.
    std::shared_ptr<const std::string> m_headText;
    Later<std::optional<std::string>> m_headReading;
    std::filesystem::path m_headRoot;
    std::string m_headCommit;
    CodeDiffMarks m_diffMarks;
    Later<CodeDiffMarks> m_comparing;
    int m_diffRevision = -1;
    double m_comparisonStart = 0;
    double m_comparisonTook = 0;
    int m_typedRevision = -1;
    double m_typedAt = 0;
    /// Letters in the selections, counted when it changes.
    long long m_selected = 0;
    std::vector<Caret> m_seenCarets;
    /// Last frame in which this document was the active one.
    int m_lastFrame = -10;
    float m_quietSeconds = 0;
    ChildProcess m_python;
    std::string m_pythonAnswer;
    bool m_openGoTo = false;
    std::string m_goTo;
};

} // namespace next
