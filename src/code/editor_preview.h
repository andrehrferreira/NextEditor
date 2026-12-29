#pragma once
#include "agent/draw_markdown.h"
#include "app/editor.h"
#include "platform/disk_text.h"
#include "platform/later.h"
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace next {

class CodeEditor;

/// A file of Markdown as it is read, beside the editor of its text or in its place.
class PreviewEditor : public Editor {
public:
    /// `path` is the one of the file, as in Document.
    explicit PreviewEditor(std::string path);

    const char* Kind() const override { return "Preview"; }
    void BeginFrame(App& app, float seconds) override;
    void Draw(App& app) override;
    bool CanSave() const override { return false; }
    std::string State() const override;

    /// The line of the file at the top of the page, counted from 0, with the part of it that is above.
    float FirstLine() const { return m_wantedLine >= 0 ? m_wantedLine : m_firstLine; }
    void ScrollTo(float line) { m_wantedLine = line; }
    /// Goes to the title that a link names, such as "what-is-inside", when the text is read.
    void ShowTitle(std::string name) { m_wantedTitle = std::move(name); }

private:
    /// What the page knows about each block.
    struct Shown {
        float height = 0;
        bool isMeasured = false;
        MarkState state;
    };
    /// A block that no closed <details> hides.
    struct Row {
        size_t block = 0;
        float top = 0;
    };

    // ─── The text ────────────────────────────────────────────────────────
    /// Takes the text of the editor of the file, also when it is not saved, or the one on the disk when no editor is open.
    void ReadText(App& app, const std::shared_ptr<Editor>& editor);
    void Read(std::string text);
    /// Puts the new blocks on the page. Those that are as before keep their heights and what is open.
    void Take(MarkFile file);
    // ─── The page ────────────────────────────────────────────────────────
    void DrawWhole(App& app);
    void DrawPage(App& app, CodeEditor* code);
    /// Finds the rows, with a guess for the height of those that were never drawn.
    void PlaceRows(float width);
    float GuessHeight(const MarkBlock& block, float width) const;
    /// `place` is where the page scrolls to.
    void DrawRows(App& app, float left, float width, float place);
    void HandleKeys();
    // ─── Places ──────────────────────────────────────────────────────────
    /// The preview and the code scroll together: the one that the person moves takes the other one with it. Returns where the page
    /// scrolls to.
    float ScrollWith(CodeEditor* code);
    float LineAt(float y) const;
    /// The line of the text, from 1, that the block at this place shows there.
    int LineUnder(float y) const;
    /// Everything over this place was drawn once, so that it does not move any more.
    bool IsMeasuredTo(float y) const;
    float PlaceOf(float line) const;
    // ─── Links and pictures ──────────────────────────────────────────────
    void Open(App& app, const std::string& link);
    void GoToTitle(App& app, const std::string& name);
    bool FindTitle(const std::string& name);
    /// The file that an address of the text means. Empty for one that is not on this computer.
    std::filesystem::path FileOf(const App& app, std::string address) const;
    const Picture* PictureOf(App& app, const std::string& address);

    std::string m_path;
    /// The editor that the text came from, and its version.
    std::weak_ptr<Editor> m_editor;
    int m_revision = -1;
    /// The text came from the disk.
    bool m_isFromDisk = false;
    DiskText m_disk;
    bool m_isMissing = false;
    /// The reading of a long text, and if another one came meanwhile.
    Later<MarkFile> m_reading;
    bool m_isStale = false;

    MarkFile m_file;
    std::vector<Shown> m_shown;
    std::vector<Row> m_rows;
    TextPage m_page;
    MarkLook m_look;
    /// Of all the rows, and the width and the size of text that they were measured with.
    float m_height = 0;
    float m_width = 0;
    float m_size = 0;

    float m_firstLine = 0;
    /// Place that somebody asked for, -1 for none. The page is held there while what is above it is measured.
    float m_wantedLine = -1;
    int m_held = 0;
    std::string m_wantedTitle;
    float m_scroll = 0;
    /// The line at the top of the code in the last frame, -1 before the first one.
    float m_codeLine = -1;
    /// The person moved the preview last, and not the code.
    bool m_leads = false;
    /// Frames until the page rests in the place that was asked for.
    int m_settling = 0;
    int m_clickedLine = 0;
    /// Last frame in which this document was the active one.
    int m_lastActive = -10;
    int m_lastDrawn = -10;
    bool m_wantsFocus = false;

    /// Files of the pictures, and when they are looked for again.
    struct PictureFile {
        std::filesystem::path file;
        bool isThere = false;
        double nextLook = 0;
    };
    std::map<std::string, PictureFile> m_pictures;
    /// The longest frame in milliseconds, for the checks.
    /// Milliseconds of the longest frame, and of the processor in the frame that took the most of it.
    float m_slowest = 0;
    float m_slowestWork = 0;
    /// The last link that was pressed, for the checks.
    std::string m_pressed;
};

bool IsMarkdown(const std::string& path);
/// The file is shown in another way than its text: one of Markdown, or a drawing in .svg.
bool HasPreview(const std::string& path);
/// Opens the preview of the file in front, in its place or beside it. In a preview, it goes back to the text.
void TogglePreview(App& app);
void OpenPreviewBeside(App& app);
/// The file in front has a preview, or is one.
bool CanPreview(const App& app);

} // namespace next
