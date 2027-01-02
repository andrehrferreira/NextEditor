#include "app/large_texts.h"
#include "app/app.h"
#include "code/editor_code.h"
#include "platform/files.h"
#include "platform/host.h"
#include "remote/keepers.h"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>
#include <fstream>
#include <thread>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace next {
namespace {

#ifdef _WIN32
inline unsigned long CurrentPid() { return GetCurrentProcessId(); }
#else
inline unsigned long CurrentPid() { return static_cast<unsigned long>(::getpid()); }
#endif

namespace fs = std::filesystem;

constexpr size_t kLarge = 1 << 20;
/// Seconds without a change before the copy begins, and the longest that a person who never rests goes without one.
constexpr double kRest = 0.3;
constexpr double kLongestWithout = 10;
constexpr double kNextTry = 5;
constexpr std::chrono::milliseconds kCopyTime{3};
constexpr size_t kBetweenLooks = 256;
constexpr const char* kEnd = ".text";
constexpr int kReadTries = 20;
constexpr unsigned long kBetweenReadTries = 50;
constexpr std::chrono::days kUnknownStay{14};

const CodeEditor* EditorOf(const Document& document) {
    const CodeEditor* code = dynamic_cast<const CodeEditor*>(document.editor.get());
    return code && code->IsDirty() && LargeTexts::IsLarge(*code) ? code : nullptr;
}

/// The window that wrote a file, from its name, which ends with ".<process>-<birth>-<number>.text".
struct Writer {
    unsigned long process = 0;
    std::string birth;
};
Writer WriterOf(std::string_view name) {
    name.remove_suffix(std::string_view(kEnd).size());
    name.remove_prefix(name.find_last_of('.') + 1);
    const size_t first = name.find('-'), last = name.find_last_of('-');
    if (first >= last) return {};
    return {std::strtoul(std::string(name).c_str(), nullptr, 10), std::string(name.substr(first + 1, last - first - 1))};
}

} // namespace

void LargeTexts::Open(fs::path session, std::set<std::string> named) {
    m_session = std::move(session);
    m_texts.clear();
    m_named = std::move(named);
    m_unread.clear();
    m_hasOthers = true;
}

bool LargeTexts::IsLarge(const CodeEditor& editor) {
    size_t size = 0;
    for (const std::string& line : editor.Buffer().Lines())
        if ((size += line.size() + 1) > kLarge) return true;
    return false;
}

std::string LargeTexts::NewName() { return std::format("{}.{}-{}-{}{}", PathText(m_session.stem()), CurrentPid(), OwnBirth(), ++m_count, kEnd); }

void LargeTexts::Note(App& app, const std::string& problem) {
    if (!problem.empty() && problem != m_problem) app.Log(LogLevel::Warning, "Session", "A text that is not saved was not written: " + problem);
    m_problem = problem;
}

bool LargeTexts::Follow(App& app, double time, bool now) {
    std::set<uint64_t> open;
    bool isComplete = true;
    for (const Document& document : app.documents) {
        const CodeEditor* editor = EditorOf(document);
        if (!editor) continue;
        open.insert(editor->Number());
        Text& text = m_texts[editor->Number()];
        const int revision = editor->Buffer().Revision();
        if (now && text.kept.revision != revision) {
            const Kept next{NewName(), VersionOf(*editor->OnDisk()), revision};
            const std::string problem = WriteWhole(m_session.parent_path() / PathFrom(next.name), editor->Buffer().Text());
            Note(app, problem);
            if (problem.empty()) text.kept = next, text.writing.Drop(), m_hasOthers = true;
        } else if (text.kept.revision != revision) {
            Advance(app, *editor, text, time);
            app.host.Wake();
        }
        isComplete &= text.kept.revision == revision;
    }
    std::erase_if(m_texts, [&](auto& each) {
        if (open.contains(each.first)) return false;
        // The file that is being written now is needed by nobody, but it goes away only when it is there.
        if (each.second.writing.Take()) m_hasOthers = true, each.second.next = {};
        return !each.second.writing.IsWorking();
    });
    return isComplete;
}

void LargeTexts::Advance(App& app, const CodeEditor& editor, Text& text, double time) {
    if (std::optional<Written> written = text.writing.Take()) {
        Note(app, written->problem);
        if (written->problem.empty()) text.kept = {text.next.name, std::move(written->version), text.next.revision}, text.oldSince = time;
        else text.seen = -1, text.seenAt = time + kNextTry;
    }
    if (text.writing.IsWorking()) return;
    const TextBuffer& buffer = editor.Buffer();
    if (text.seen != buffer.Revision()) {
        if (text.seen < 0) text.oldSince = time;
        text.seen = buffer.Revision(), text.seenAt = std::max(text.seenAt, time);
        text.copy.clear(), text.line = 0;
        text.copy.reserve(editor.OnDisk()->size() + kLarge); // to grow would copy what is there already, in one frame
    }
    const bool isLate = time - text.oldSince > kLongestWithout;
    if (time - text.seenAt < kRest && !isLate) return;
    const auto start = std::chrono::steady_clock::now();
    for (const std::vector<std::string>& lines = buffer.Lines(); text.line < lines.size(); ++text.line) {
        if (text.line > 0) text.copy += '\n';
        text.copy += lines[text.line];
        if (!isLate && text.line % kBetweenLooks == kBetweenLooks - 1 && std::chrono::steady_clock::now() - start > kCopyTime) return void(++text.line);
    }
    text.next = {NewName(), "", text.seen};
    text.seen = -1;
    text.writing.Start([file = m_session.parent_path() / PathFrom(text.next.name), copy = std::exchange(text.copy, {}), disk = editor.OnDisk()] { return Written{WriteWhole(file, copy), VersionOf(*disk)}; });
}

LargeTexts::Kept LargeTexts::Of(const CodeEditor& editor) const {
    const auto found = m_texts.find(editor.Number());
    return found == m_texts.end() ? Kept{} : found->second.kept;
}

fs::path LargeTexts::Find(App& app, const std::string& name) {
    fs::path file = m_session.parent_path() / PathFrom(name).filename();
    std::error_code problem;
    if (!fs::is_regular_file(file, problem)) return app.Log(LogLevel::Warning, "Session", "A text that was not saved is gone: " + name), fs::path();
    for (int i = 0; i < kReadTries; ++i) {
        if (std::ifstream(file, std::ios::binary).peek() != std::ifstream::traits_type::eof()) return file;
        std::this_thread::sleep_for(std::chrono::milliseconds(kBetweenReadTries)); // such as an antivirus that looks at it
    }
    m_unread.insert(name);
    app.Log(LogLevel::Warning, "Session", "A text that was not saved cannot be read. It is still in " + PathText(file));
    return {};
}

void LargeTexts::DropOthers(const std::set<std::string>& named) {
    if (named == m_named && !m_hasOthers) return;
    const std::set<std::string> before = std::exchange(m_named, named);
    m_hasOthers = false;
    const std::string start = PathText(m_session.stem()) + ".";
    std::error_code problem;
    std::vector<fs::path> old;
    for (const fs::directory_entry& each : fs::directory_iterator(m_session.parent_path(), problem)) {
        const std::string whole = PathText(each.path().filename());
        // One that was cut in the middle has more after the end.
        const size_t end = whole.starts_with(start) ? whole.find(kEnd, start.size()) : std::string::npos;
        if (end == std::string::npos) continue;
        const std::string name = whole.substr(0, end + std::string_view(kEnd).size());
        if (named.contains(name) || m_unread.contains(name)) continue;
        if (std::ranges::any_of(m_texts, [&](const auto& text) { return text.second.next.name == name || text.second.kept.name == name; })) continue;
        const Writer writer = WriterOf(name);
        if (writer.birth.empty() || IsAnotherWindow(writer.process, writer.birth)) continue;
        const bool isOwn = (writer.process == CurrentPid() && writer.birth == OwnBirth()) || before.contains(name);
        if (isOwn || fs::file_time_type::clock::now() - each.last_write_time(problem) > kUnknownStay) old.push_back(each.path());
    }
    for (const fs::path& each : old) fs::remove(each, problem);
}

} // namespace next
