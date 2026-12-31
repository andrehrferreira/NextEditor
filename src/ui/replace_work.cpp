#include "ui/replace_work.h"
#include "app/app.h"
#include "code/editor_code.h"
#include "platform/files.h"
#include "platform/host.h"
#include "ui/icons.h"
#include "ui/item_names.h"
#include "ui/widgets.h"
#include <algorithm>
#include <chrono>
#include <format>

namespace next {
namespace {

/// The part of a frame that the files take, so that the window goes on.
constexpr std::chrono::milliseconds kPart{8};
/// Letters of a text in the question.
constexpr size_t kLongestText = 60;

std::string CountOf(size_t count, const char* name) { return std::format("{} {}{}", count, name, count == 1 ? "" : "s"); }

/// A text between quotes, cut when it is long.
std::string Shown(const std::string& text) {
    size_t end = std::min(text.size(), kLongestText);
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    return "\"" + text.substr(0, end) + (end < text.size() ? "\u2026" : "") + "\"";
}

/// The place of the tab of a file, or the end of the list.
size_t TabOf(const App& app, const std::string& path) { return static_cast<size_t>(std::ranges::find(app.documents, path, &Document::path) - app.documents.begin()); }

/// Changes one file. Returns how many places got the new text, and why others did not.
std::pair<size_t, std::string> ReplaceIn(App& app, const TextFinder& finder, const FileMatches& found, const std::string& with, const std::string& label) {
    Editor* const editor = app.EditorOf(TabOf(app, found.path));
    CodeEditor* const code = dynamic_cast<CodeEditor*>(editor);
    if (editor && !code && editor->IsDirty()) return {0, "it has changes that are not saved"};
    if (code && !code->CanSave()) return {0, "it is not open as text"};
    const bool isUnsaved = code && code->IsDirty();
    if (code && !isUnsaved) {
        code->FollowFile(app); // one that nobody looks at does not do that by itself
        if (!code->CanSaveAlone()) return {0, "another program changed it"};
    }
    const std::filesystem::path file = app.Resolve(found.path);
    const std::string before = isUnsaved ? code->Buffer().Text() : ReadFile(file);
    if (!IsUtf8(before)) return {0, "it is not in UTF-8"};
    const ReplacedText after = ReplaceMatches(finder, before, found.matches, with);
    const std::string missed = after.missed ? CountOf(after.missed, "place") + " changed since the search" : "";
    if (!after.count) return {0, missed};
    if (!IsUtf8(after.text)) return {0, "it would break a letter in two"};
    if (after.text == before) return {after.count, missed};
    if (isUnsaved) {
        code->Buffer().ReplaceAll(after.text, label);
        return {after.count, missed};
    }
    if (const std::string problem = code ? code->Rewrite(app, after.text, label) : WriteWhole(file, after.text); !problem.empty()) return {0, problem};
    if (!code) app.FileSaved(found.path);
    return {after.count, missed};
}

} // namespace

void ReplaceWork::Start(Job job) {
    if (m_job) return; // one after the other, and the buttons wait for it
    m_job = std::move(job);
    m_next = m_places = m_files = m_left = 0;
}

void ReplaceWork::Work(App& app) {
    const auto start = std::chrono::steady_clock::now();
    const TextFinder finder(m_job->query);
    const std::string label = "Replace " + m_job->query.text;
    while (m_next < m_job->files.size() && std::chrono::steady_clock::now() - start < kPart) {
        const FileMatches& file = m_job->files[m_next++];
        size_t count = 0;
        std::string problem;
        try {
            std::tie(count, problem) = ReplaceIn(app, finder, file, m_job->with, label);
        } catch (const std::regex_error&) {
            problem = "the regular expression is too much for it";
        }
        m_places += count, m_files += count > 0, m_left += !problem.empty();
        if (!problem.empty()) app.Log(LogLevel::Warning, "Replace", std::format("{}: {}", file.path, problem), file.path, file.matches.front().line);
        m_changed.push_back(file.path);
    }
    if (m_next == m_job->files.size()) Finish(app);
    else app.host.Wake();
}

void ReplaceWork::Finish(App& app) {
    const std::string done = std::format("Replaced {} in {}", CountOf(m_places, "place"), CountOf(m_files, "file"));
    const std::string left = m_left ? std::format(". {} {} not or only in part changed: see Output", CountOf(m_left, "file"), m_left == 1 ? "was" : "were") : "";
    const std::string more = m_job->isCut ? ". The search found more than it lists, so look again" : "";
    // One place, or one file, is seen where it was. Only the rest needs words.
    if (m_job->files.size() > 1 || m_left) app.Notify(m_left || m_job->isCut ? LogLevel::Warning : LogLevel::Info, "Replace", done + left + more);
    else app.Log(LogLevel::Info, "Replace", done);
    m_job.reset();
}

void ReplaceWork::DrawQuestion(App& app) {
    constexpr const char* kTitle = "Replace in all these files?";
    if (!ImGui::IsPopupOpen(kTitle)) ImGui::OpenPopup(kTitle);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(560), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    bool goes = false, stays = false;
    if (ImGui::BeginPopupModal(kTitle, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        size_t places = 0, closed = 0, unsaved = 0;
        for (const FileMatches& file : m_asked->files) {
            const size_t tab = TabOf(app, file.path);
            places += file.matches.size();
            closed += tab == app.documents.size();
            unsaved += tab < app.documents.size() && app.IsDirty(app.documents[tab]);
        }
        const auto say = [](const std::string& text) {
            ImGui::TextUnformatted(text.c_str());
            NameItem(text);
        };
        ImGui::PushTextWrapPos(0);
        const std::string count = std::format("{} in {}", CountOf(places, "place"), CountOf(m_asked->files.size(), "file"));
        say(m_asked->with.empty() ? std::format("{}: {} is removed.", count, Shown(m_asked->query.text)) : std::format("{}: {} becomes {}.", count, Shown(m_asked->query.text), Shown(m_asked->with)));
        ImGui::PushStyleColor(ImGuiCol_Text, color::kMuted);
        if (closed) say(std::format("{} without a tab: the change goes to the disk, and there is no undo for it here.", CountOf(closed, "file")));
        if (unsaved) say(std::format("{} with unsaved text: the change is in the tab, and you save it.", CountOf(unsaved, "file")));
        if (m_asked->isCut) say("The search found more than it lists. Only what is in the list changes.");
        ImGui::PopStyleColor();
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        goes = TextButton(icon::kRepeat, "Replace", true);
        ImGui::SameLine();
        stays = TextButton(icon::kX, "Cancel") || ImGui::Shortcut(ImGuiKey_Escape);
        if (goes || stays) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (goes) Start(std::move(*m_asked));
    if (goes || stays) m_asked.reset();
}

void ReplaceWork::Draw(App& app) {
    if (m_asked) DrawQuestion(app);
    if (m_job) Work(app);
}

ReplaceWork& GetReplaceWork() {
    static ReplaceWork work;
    return work;
}

} // namespace next
