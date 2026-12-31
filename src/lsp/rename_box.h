#pragma once
#include "code/text_buffer.h"
#include "lsp/client.h"
#include "lsp/edits.h"
#include "platform/later.h"
#include <memory>
#include <string>
#include <vector>

namespace next {

class App;
class CodeEditor;
class Editor;

/// The dialog of a rename: it takes the new name, shows the files that the language server would change, and changes them after the yes
/// of the person. The rules are in docs/specs/language-servers.md.
class RenameBox {
public:
    /// For the name at the cursor of the file in front.
    void Open(App& app);
    void Draw(App& app);
    /// The answer to the question `number`, with the texts that it is about. From another thread come only the files.
    void Take(App& app, int number, const LanguageClient::Answer& answer, std::vector<GivenText> given);
    /// For the tests.
    std::string State() const;

private:
    enum class Stage { Closed, Name, Waiting, Files };

    void Ask(App& app);
    void DrawFiles() const;
    /// Changes all of the files, or none and says why.
    std::string Change(App& app);
    void Close();

    Stage m_stage = Stage::Closed;
    int m_number = 0;
    std::weak_ptr<Editor> m_editor;
    Position m_at;
    int m_revision = 0;
    std::string m_old;
    std::string m_new;
    std::string m_problem;
    bool m_takesFocus = false;
    Later<std::expected<std::vector<FileChanges>, std::string>> m_planning;
    std::vector<FileChanges> m_plan;
    std::size_t m_places = 0;
};

} // namespace next
