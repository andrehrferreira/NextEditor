#pragma once
#include "platform/later.h"
#include "storage/folders.h"
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace next {

class App;

/// The question before a folder is moved or cleaned. Only the person answers it.
inline constexpr const char* kStorageQuestion = "###storageQuestion";

/// The folders of caches and temporary files of a project, under the settings of the section Storage: docs/specs/storage.md. It is
/// part of the App and not of the tab, because a move goes on when the tab closes.
class StoragePage {
public:
    StoragePage() = default;
    /// Stops what works, and gives a move some seconds to put all back.
    ~StoragePage();
    StoragePage(const StoragePage&) = delete;
    StoragePage& operator=(const StoragePage&) = delete;

    /// Takes what the other threads have. Once in each frame, also when the page is not shown.
    void Update(App& app);
    void Draw(App& app);
    void DrawQuestion(App& app);
    bool IsAsking() const { return m_question.has_value(); }
    /// For the checks of the editor, empty before the page was open.
    std::string State() const;

    /// Steps press the buttons, with the accounts of the person.
    bool isDriven = false;

private:
    enum class Deed { Move, Clean, PutBack };
    struct Question {
        Deed deed;
        StorageRow row;
        StorageScope scope;
        double shownAt = 0;
    };
    struct Done {
        std::string text;
        bool isGood = false;
    };
    struct Looking;

    void KeepScope(App& app);
    /// Counts again, but not what is in `known`.
    void Look(const App& app, std::vector<StorageRow> known);
    void Do(const Question& question);
    void Finish(App& app, const StorageResult& result);
    void DrawProject(App& app);
    void DrawWork();
    void DrawRows();
    void DrawRow(const StorageRow& row, bool isCounted);
    void DrawButton(Deed deed, const StorageRow& row, const std::string& reason);
    void Ask(Deed deed, const StorageRow& row);
    size_t Counted() const { return m_isDone ? m_rows.size() : m_counted; }

    static const char* NameOf(Deed deed);

    std::filesystem::path m_project;
    StorageScope m_scope;
    std::shared_ptr<Looking> m_looking;
    /// What the thread that counts had at the last look at it.
    std::vector<StorageRow> m_rows;
    size_t m_counted = 0;
    bool m_isFound = false, m_isDone = false, m_isMissing = false;
    int64_t m_countedAt = 0;
    bool m_showsSmall = false;

    std::optional<Question> m_question;
    /// What is done now, or was done last.
    std::optional<Question> m_deed;
    std::shared_ptr<StorageWork> m_work;
    Later<StorageResult> m_doing;
    std::optional<Done> m_last;
    double m_drawnAt = -1;
};

} // namespace next
