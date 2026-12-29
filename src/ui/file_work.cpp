#include "ui/file_work.h"
#include "app/app.h"
#include "platform/files.h"
#include "platform/host.h"
#include "ui/icons.h"
#include "ui/widgets.h"
#include <algorithm>
#include <chrono>
#include <format>
#include <imgui.h>
#include <thread>

namespace next {
namespace {

namespace fs = std::filesystem;

/// Another program holds the clipboard for a moment now and then.
constexpr std::chrono::seconds kPatience{3};
constexpr std::chrono::milliseconds kBetween{20};

std::string NameOf(const fs::path& file) { return PathText(file.filename()); }

bool IsOf(const std::string& path, const std::string& root) { return path == root || path.starts_with(root + "/"); }

/// A file here, or inside of this folder, whose changes are not saved. Empty when there is none.
std::string DirtyIn(const App& app, const std::string& root) {
    const auto dirty = std::ranges::find_if(app.documents, [&](const Document& document) { return IsOf(document.path, root) && app.IsDirty(document); });
    return dirty == app.documents.end() ? "" : dirty->path;
}

/// A name beside `to` for what is not whole yet.
fs::path PartOf(const fs::path& to) {
    static int number = 0;
    std::error_code unknown;
    fs::path part;
    do part = to.parent_path() / (to.filename().wstring() + L".part" + std::to_wstring(++number));
    while (fs::exists(part, unknown));
    return part;
}

} // namespace

void MoveDocuments(App& app, const std::string& from, const std::string& to) {
    for (size_t i = app.documents.size(); i-- > 0;) {
        const std::string path = app.documents[i].path;
        if (!IsOf(path, from)) continue;
        if (!to.empty()) app.MoveDocument(i, to + path.substr(from.size()));
        else if (!app.IsDirty(app.documents[i])) app.CloseDocument(i); // the person decides about the others in their tabs
    }
}

void MoveOpenFolders(App& app, const std::string& from, const std::string& to) {
    std::set<std::string> folders;
    for (const std::string& folder : app.openFolders) folders.insert(IsOf(folder, from) ? to + folder.substr(from.size()) : folder);
    app.openFolders = std::move(folders);
}

// ─── What the person asks for ───────────────────────────────────────────────

void FileWork::ToClipboard(std::vector<fs::path> files, bool isCut) {
    if (!files.empty()) m_steps.push_back({.files = std::move(files), .isCut = isCut});
}

void FileWork::Paste(const fs::path& folder) { m_steps.push_back({.folder = folder}); }

void FileWork::Duplicate(const fs::path& file) { m_jobs.push_back({.from = file, .to = file.parent_path()}); }

void FileWork::Drop(const fs::path& file, const fs::path& folder, bool isCopy) {
    std::error_code unknown;
    if (!isCopy && fs::equivalent(file.parent_path(), folder, unknown)) return;
    m_jobs.push_back({.from = file, .to = folder, .isCopy = isCopy, .isAsked = !isCopy});
}

bool FileWork::IsCut(const fs::path& file) const {
    return !m_cut.empty() && m_cutVersion == ClipboardVersion() && std::ranges::contains(m_cut, file);
}

std::string FileWork::Copying() const { return m_copying.IsWorking() ? NameOf(m_jobs.front().from) : ""; }

void FileWork::Stop() {
    if (m_work) m_work->isStopped = true;
    if (m_jobs.size() > 1) m_jobs.erase(m_jobs.begin() + 1, m_jobs.end());
}

void FileWork::WorkWithClipboard(App& app) {
    if (const std::optional<std::optional<FilesToPaste>> done = m_clipboard.Take()) {
        const ClipboardStep step = std::move(m_steps.front());
        m_steps.erase(m_steps.begin());
        if (!*done) {
            m_steps.clear(); // a paste that waited for this one would bring something else
            app.Notify(LogLevel::Warning, "Explorer", std::format("Not {}: another program holds the clipboard. Try it again", step.IsPaste() ? "pasted" : step.isCut ? "cut" : "copied"));
        } else if (step.IsPaste()) {
            for (const fs::path& file : (*done)->files) m_jobs.push_back({.from = file, .to = step.folder, .isCopy = !(*done)->isCut});
        } else {
            m_cut = step.isCut ? step.files : std::vector<fs::path>(), m_cutVersion = ClipboardVersion();
        }
    }
    if (m_steps.empty() || m_clipboard.IsWorking()) return;
    m_clipboard.Start([step = m_steps.front(), window = app.host.Window()]() -> std::optional<FilesToPaste> {
        for (const auto giveUp = std::chrono::steady_clock::now() + kPatience;; std::this_thread::sleep_for(kBetween)) {
            if (!step.IsPaste() && GiveFiles(step.files, step.isCut, window)) return FilesToPaste();
            if (std::optional<FilesToPaste> taken = step.IsPaste() ? TakeFiles() : std::nullopt) return taken;
            if (std::chrono::steady_clock::now() >= giveUp) return std::nullopt;
        }
    });
}

// ─── One job after the other ────────────────────────────────────────────────

void FileWork::Fail(App& app, const std::string& problem) {
    const Job& job = m_jobs.front();
    app.Notify(LogLevel::Error, "Explorer", std::format("{} was not {}: {}", NameOf(job.from), job.isCopy ? "copied" : "moved", problem));
    End();
}

void FileWork::Begin(App& app) {
    Job& job = m_jobs.front();
    std::error_code unknown;
    m_isBegun = true;
    if (!fs::exists(job.from, unknown)) return Fail(app, "it is not there any more");
    if (fs::is_directory(job.from, unknown) && IsWithin(job.to, job.from)) return Fail(app, "a folder cannot go into itself");
    const bool isSameFolder = fs::equivalent(job.from.parent_path(), job.to, unknown);
    if (isSameFolder && !job.isCopy) return End();
    job.to /= job.from.filename();
    if (isSameFolder) job.to = FreeName(job.to);
    m_isAsking = job.isAsked || (fs::exists(job.to, unknown) && m_forAll == Answer::None);
    if (!m_isAsking) Bring(app);
}

void FileWork::Bring(App& app) {
    Job& job = m_jobs.front();
    std::error_code unknown;
    if (fs::exists(job.to, unknown)) {
        if (m_forAll == Answer::Skip) return End();
        if (m_forAll == Answer::KeepBoth) job.to = FreeName(job.to);
        else job.replaces = true;
    }
    if (job.replaces) {
        if (IsWithin(job.from, job.to)) return Fail(app, "it is inside of the folder that it would replace");
        if (const std::string dirty = DirtyIn(app, app.Relative(job.to)); !dirty.empty()) return Fail(app, dirty + " has changes that are not saved");
    }
    job.part = job.isCopy || job.replaces ? PartOf(job.to) : job.to;
    if (!job.isCopy) {
        bool isOtherDisk = false;
        const std::string problem = MoveOnDisk(job.from, job.part, &isOtherDisk);
        if (!isOtherDisk) return problem.empty() ? Finish(app, "") : Fail(app, problem);
        job.part = PartOf(job.to);
    }
    m_work = std::make_shared<CopyWork>();
    m_copying.Start([from = job.from, part = job.part, work = m_work] { return CopyOnDisk(from, part, *work); });
}

void FileWork::Finish(App& app, const std::string& problem) {
    const std::shared_ptr<CopyWork> work = std::exchange(m_work, {});
    if (!problem.empty()) return Fail(app, problem);
    const Job job = m_jobs.front();
    std::error_code failure;
    // A move without a copy goes back, and a copy goes away.
    const auto giveUp = [&](const std::string& why) {
        if (work) fs::remove_all(job.part, failure);
        else if (!MoveOnDisk(job.part, job.from).empty()) return Fail(app, why + ". It is in " + PathText(job.part));
        Fail(app, why);
    };
    const std::string from = app.Relative(job.from), to = app.Relative(job.to);
    if (job.replaces) {
        // The person can write in it while a large copy goes on.
        if (const std::string dirty = DirtyIn(app, to); !dirty.empty()) return giveUp(dirty + " has changes that are not saved");
        if (const std::string kept = app.host.MoveToBin(job.to); !kept.empty()) return giveUp(NameOf(job.to) + " did not go to the Recycle Bin, " + kept);
        if (!job.isCopy) MoveDocuments(app, to, "");
    }
    if (job.part != job.to)
        if (const std::string moved = MoveOnDisk(job.part, job.to); !moved.empty()) return giveUp(moved);
    const int links = work ? work->links.load() : 0;
    if (links) app.Notify(LogLevel::Warning, "Explorer", std::format("{}: {} links to other folders were not copied{}", NameOf(job.to), links, job.isCopy ? "" : ", so the old folder stays"));
    if (!job.isCopy) {
        // From another disk it was a copy. The old one can have changed meanwhile, so it goes to the Recycle Bin too.
        const std::string kept = work && !links ? app.host.MoveToBin(job.from) : "";
        if (!kept.empty()) app.Notify(LogLevel::Warning, "Explorer", NameOf(job.from) + " was copied, but the old one is still there: " + kept);
        MoveDocuments(app, from, to);
        MoveOpenFolders(app, from, to);
    }
    app.ScanNow();
    m_arrived = to;
    End();
}

// ─── Each frame ─────────────────────────────────────────────────────────────

void FileWork::Draw(App& app) {
    WorkWithClipboard(app);
    if (m_isBegun && !m_isAsking)
        if (const std::optional<std::string> problem = m_copying.Take()) Finish(app, *problem);
    if (!m_isBegun && !m_jobs.empty()) Begin(app);
    if (m_jobs.empty()) m_forAll = Answer::None, m_isForAll = false;
    if (m_isAsking) DrawQuestion(app);
}

void FileWork::DrawQuestion(App& app) {
    Job& job = m_jobs.front();
    std::error_code unknown;
    const std::string folder = app.Relative(job.to.parent_path()), place = folder.empty() || folder == "." ? app.ProjectName() : folder;
    const char* title = job.isAsked ? "Move?" : "The name exists already";
    if (!ImGui::IsPopupOpen(title)) ImGui::OpenPopup(title);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({Px(520), 0});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(Px(metric::kDialogMargin), Px(metric::kDialogMargin)));
    Answer answer = Answer::None;
    bool isMoved = false;
    if (ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) {
        if (job.isAsked) {
            ImGui::TextWrapped("%s goes to %s.", NameOf(job.from).c_str(), place.c_str());
            ImGui::Spacing();
            isMoved = TextButton(icon::kCheck, "Move", true);
        } else {
            ImGui::TextWrapped("%s is in %s already. If you replace it, the old one goes to the Recycle Bin.", NameOf(job.to).c_str(), place.c_str());
            if (m_jobs.size() > 1) ImGui::Spacing(), Checkbox("The same for the others", &m_isForAll);
            ImGui::Spacing();
            if (TextButton(icon::kCopy, "Keep Both", true)) answer = Answer::KeepBoth;
            ImGui::SameLine();
            if (TextButton(icon::kTrash2, "Replace")) answer = Answer::Replace;
        }
        ImGui::SameLine();
        if (TextButton(icon::kX, !job.isAsked && m_jobs.size() > 1 ? "Skip" : "Cancel") || ImGui::Shortcut(ImGuiKey_Escape)) answer = Answer::Skip;
        if (isMoved || answer != Answer::None) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (!isMoved && answer == Answer::None) return;
    m_isAsking = false;
    if (std::exchange(job.isAsked, false)) {
        if (!isMoved) return End();
        m_isAsking = fs::exists(job.to, unknown);
        if (!m_isAsking) Bring(app);
        return;
    }
    const Answer before = std::exchange(m_forAll, answer);
    Bring(app);
    if (!m_isForAll) m_forAll = before;
}

FileWork& GetFileWork() {
    static FileWork work;
    return work;
}

} // namespace next
