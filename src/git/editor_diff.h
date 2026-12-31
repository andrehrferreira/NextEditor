#pragma once
#include "agent/diff.h"
#include "app/editor.h"
#include "git/git.h"
#include "platform/later.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace next {

inline constexpr std::string_view kDiffDocument = "diff:";
inline constexpr std::string_view kDiffStagedPrefix = "staged:";
inline constexpr std::string_view kDiffCommitPrefix = "commit:";

/// Side-by-side and inline git diff viewer for a modified file. It follows the file, the index and the last commit. Git, the file
/// and the comparison are the work of another thread, and the diff before stays on the screen meanwhile.
class DiffEditor : public Editor {
public:
    DiffEditor(App& app, std::string path, bool isStaged, std::string commitHash = {});

    const char* Kind() const override { return "Diff"; }
    void Draw(App& app) override;
    bool CanSave() const override { return false; }
    std::string Status() const override;
    std::string State() const override;

private:
    /// What a diff was made of. With another value it has to be made again.
    struct Source {
        bool operator==(const Source&) const = default;

        std::filesystem::path root;
        std::filesystem::path file;
        /// From the root of the repository, and the name before when the file was renamed.
        std::string path;
        std::string from;
        /// The last commit, and what it and the index have of the file.
        std::string head;
        std::string committed;
        std::string indexed;
        /// The version on the disk.
        std::filesystem::file_time_type written{};
        std::uintmax_t bytes = 0;
    };
    /// A line, with its place in the text of all of them.
    struct Line {
        DiffLine::Kind kind = DiffLine::Kind::Same;
        int before = 0;
        int after = 0;
        size_t start = 0;
        size_t length = 0;
    };
    /// Lines that stand beside each other, -1 for none.
    struct SideRow {
        int left = -1;
        int right = -1;
    };
    struct LoadedDiff {
        std::string leftLabel;
        std::string rightLabel;
        /// Why there are no lines to show, empty when there are.
        std::string refusal;
        /// All the lines in one piece, because the window would stop to forget a million small ones.
        std::string text;
        std::vector<Line> lines;
        std::vector<SideRow> rows;
        int added = 0;
        int removed = 0;
        /// The widest line in letters, and the highest number of a line.
        int columns = 0;
        int lastNumber = 0;
    };
    /// The commits of the file, and for which root, last commit and name they were read.
    struct FileHistory {
        std::filesystem::path root;
        std::string head;
        std::string path;
        std::vector<GitCommit> commits;
    };

    static LoadedDiff Compare(const Source& source, bool isStaged, const std::string& commit);
    static void Fill(LoadedDiff& diff, const std::vector<DiffLine>& lines);
    Source SourceOf(App& app);
    void Refresh(App& app);
    void DrawHeader(App& app);
    void DrawLabels();
    void DrawLines();
    void DrawFileHistory(App& app);

    std::string m_path;
    bool m_isStaged = false;
    std::string m_commitHash;
    bool m_isSideBySide = true;
    bool m_showHistory = false;
    Later<LoadedDiff> m_loading;
    LoadedDiff m_loaded;
    bool m_hasLoaded = false;
    /// Of the diff that was made last or is being made, nothing before the first one.
    std::optional<Source> m_source;
    std::filesystem::file_time_type m_written{};
    std::uintmax_t m_bytes = 0;
    double m_nextLook = 0;
    /// How far the text is moved to the side, for the checks.
    float m_scrollX = 0;
    Later<FileHistory> m_readingHistory;
    std::optional<FileHistory> m_history;
};

} // namespace next
