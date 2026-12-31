#include "app/app.h"
#include "code/editor_code.h"
#include "code/editor_picture.h"
#include "platform/files.h"
#include "remote/operations.h"
#include <algorithm>
#include <format>
#include <stdexcept>
#include <utility>

/// What is open in the middle of the window, and the text of the files as it is there.
namespace next {
namespace {

constexpr int kUsualLines = 400;

/// The path of a document, with one spelling. Throws for a file out of the open folder, unless the person has it open.
std::string InFolder(App& app, const std::string& path) {
    const std::string text = path.empty() ? "" : app.Relative(app.Resolve(path).lexically_normal());
    const bool isOutside = text.empty() || text == "." || text.starts_with("..") || PathFrom(text).has_root_path();
    if (isOutside && !std::ranges::contains(app.documents, text, &Document::path)) throw std::runtime_error("'" + path + "' is not in the open folder, and it is not open in a tab");
    return text;
}

Document* FindDocument(App& app, const std::string& name) {
    const auto found = std::ranges::find_if(app.documents, [&](const Document& document) { return document.path == name || document.file == name; });
    return found == app.documents.end() ? nullptr : &*found;
}

/// The editor of an open file of text, null when it is not open. A document that nobody looks at does not follow its
/// file, so one that another program changed meanwhile is read again. One that was deleted stays as it is on the screen.
CodeEditor* CodeOf(App& app, const std::string& path) {
    Document* document = FindDocument(app, path);
    CodeEditor* code = document ? dynamic_cast<CodeEditor*>(document->editor.get()) : nullptr;
    std::error_code problem;
    if (!code || code->IsDirty() || document == app.ActiveDocument() || !std::filesystem::exists(app.Resolve(path), problem) || TextBuffer(app.ReadText(path)).Text() == code->Buffer().Text()) return code;
    document->editor.reset();
    return dynamic_cast<CodeEditor*>((document->editor = document->create(app)).get());
}

std::optional<Json> ListDocuments(App& app, RemoteCall&) {
    Json list = Json::array();
    for (const Document& document : app.documents) {
        if (document.IsChat()) continue; // a conversation is no file to read or change
        Json each = {{"path", document.Name()}, {"kind", document.kind}};
        if (&document == app.ActiveDocument()) each["inFront"] = true;
        if (app.IsDirty(document)) each["unsaved"] = true;
        list.push_back(std::move(each));
    }
    return list;
}

std::optional<Json> CloseDocument(App& app, RemoteCall& call) {
    const std::string path = call.Get<std::string>("path", "");
    Document* document = FindDocument(app, path);
    if (!document) throw std::runtime_error(path + " is not open. The operation documents lists what is");
    if (app.IsDirty(*document) && !call.Get("discard", false)) throw std::runtime_error(path + " is not saved. Save first, or pass discard");
    document->editor.reset(); // nothing is left to ask about
    app.CloseDocument(static_cast<size_t>(document - app.documents.data()));
    return ListDocuments(app, call);
}

// ─── Text ───────────────────────────────────────────────────────────────────

Json Describe(const std::vector<CodeProblem>& problems) {
    Json list = Json::array();
    constexpr size_t kMost = 20; // each one costs tokens in every answer about the document
    const auto matters = [](const CodeProblem& problem) { return problem.level <= ProblemLevel::Warning; };
    for (const CodeProblem& problem : problems)
        if (matters(problem) && list.size() < kMost) list.push_back(std::format("{}: {}{}", problem.line, problem.level == ProblemLevel::Warning ? "warning: " : "", problem.text));
    if (const auto count = static_cast<size_t>(std::ranges::count_if(problems, matters)); count > kMost) list.push_back(std::format("and {} more", count - kMost));
    return list;
}

std::string LinesOf(const std::string& text, int from, int to) {
    std::string part;
    size_t at = 0;
    for (int line = 1; line <= to && at <= text.size(); ++line) {
        const size_t end = std::min(text.find('\n', at), text.size());
        if (line >= from) part.append(text, at, end - at).append("\n");
        at = end + 1;
    }
    return part;
}

std::optional<Json> ReadCode(App& app, RemoteCall& call) {
    const std::string path = InFolder(app, call.Get<std::string>("path", ""));
    if (IsPicture(path) && !IsSvg(path)) throw std::runtime_error(path + " is a picture, and has no text. The operation open shows it");
    CodeEditor* code = CodeOf(app, path);
    if (std::error_code problem; !code && !std::filesystem::is_regular_file(app.Resolve(path), problem)) throw std::runtime_error("There is no file " + path);
    const std::string text = code ? code->Buffer().Text() : app.ReadText(path);
    const int count = static_cast<int>(std::ranges::count(text, '\n')) + 1;
    const int from = std::clamp(call.Get("from", 1), 1, count), to = std::clamp(call.Get("to", from + kUsualLines - 1), from, count);
    Json answer = {{"path", path}, {"lines", count}, {"from", from}, {"to", to}, {"text", LinesOf(text, from, to)}};
    if (!code) return answer;
    const TextBuffer& buffer = code->Buffer();
    answer["open"] = true, answer["unsaved"] = code->IsDirty(), answer["cursor"] = buffer.cursor.line + 1;
    if (buffer.HasSelection()) answer["selected"] = {{"from", buffer.SelectionStart().line + 1}, {"to", buffer.SelectionEnd().line + 1}, {"text", buffer.SelectedText()}};
    if (Json problems = Describe(code->Problems()); !problems.empty()) answer["problems"] = std::move(problems);
    return answer;
}

/// Puts one text in the place of another, once or everywhere.
void Replace(std::string& text, const Json& change) {
    if (!change.is_object() || !change.contains("old") || !change["old"].is_string() || !change.contains("new") || !change["new"].is_string()) throw std::runtime_error("Each change has old and new, which are texts, and can have all");
    const std::string old = change["old"].get<std::string>(), with = change["new"].get<std::string>();
    if (old.empty()) throw std::runtime_error("old is empty. Pass text to write the whole file");
    size_t count = 0;
    for (size_t at = text.find(old); at != std::string::npos; at = text.find(old, at + old.size())) ++count;
    const std::string start = "'" + old.substr(0, old.find('\n')) + "'";
    if (!count) throw std::runtime_error("The text " + start + " is not in the file as it is in the editor. The operation code gives it");
    if (count > 1 && !change.value("all", false)) throw std::runtime_error(std::format("The text {} is in {} places. Give more of what is around it, or all", start, count));
    for (size_t at = text.find(old); at != std::string::npos; at = text.find(old, at + with.size())) text.replace(at, old.size(), with);
}

Position PlaceAt(const std::string& text, size_t offset) {
    const std::string_view before = std::string_view(text).substr(0, offset);
    const size_t line = before.rfind('\n');
    return {static_cast<int>(std::ranges::count(before, '\n')), static_cast<int>(line == std::string_view::npos ? offset : offset - line - 1)};
}

bool IsInsideLetter(const std::string& text, size_t at) { return at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80; }

/// Changes only what is different, so that the cursor of the person stays where it is.
void ChangeTo(TextBuffer& buffer, const std::string& before, const std::string& after, const std::string& label) {
    const size_t shortest = std::min(before.size(), after.size());
    size_t start = 0, end = 0;
    while (start < shortest && before[start] == after[start]) ++start;
    while (start > 0 && (IsInsideLetter(before, start) || IsInsideLetter(after, start))) --start;
    while (end < shortest - start && before[before.size() - 1 - end] == after[after.size() - 1 - end]) ++end;
    while (end > 0 && IsInsideLetter(before, before.size() - end)) --end;
    buffer.Replace(PlaceAt(before, start), PlaceAt(before, before.size() - end), std::string_view(after).substr(start, after.size() - end - start), label);
}

/// The editor of a file of text, open behind what the person looks at.
CodeEditor& OpenCode(App& app, const std::string& path, bool shows) {
    if (CodeEditor* code = CodeOf(app, path); code && !shows) return *code;
    const std::string before = app.HasDocument() ? app.ActiveDocument()->Name() : "";
    if (!app.OpenDocument(path)) throw std::runtime_error("There is no file " + path);
    CodeEditor* code = dynamic_cast<CodeEditor*>(app.ActiveEditor());
    if (!shows && !before.empty()) app.OpenDocument(before);
    if (!code) throw std::runtime_error(path + " is not a file of text");
    return *code;
}

std::string WithoutReturns(std::string text) {
    std::erase(text, '\r');
    return text;
}

std::optional<Json> ChangeCode(App& app, RemoteCall& call) {
    const std::string path = InFolder(app, call.Get<std::string>("path", ""));
    const bool isWhole = call.Has("text");
    if (isWhole == call.Has("changes")) throw std::runtime_error("Pass changes, or text for the whole file");
    std::error_code problem;
    const bool isNew = !std::filesystem::exists(app.Resolve(path), problem) && !CodeOf(app, path);
    if (IsUntitled(path) && isNew) throw std::runtime_error("There is no document " + path + ". The command file.new makes one");
    if (IsUntitled(path) && call.Get("save", false)) throw std::runtime_error("This document has no file yet, the person chooses its place");
    if (isNew && !isWhole) throw std::runtime_error("There is no file " + path + ". Pass text to make it");
    if (isNew)
        if (const std::string failure = WriteWhole(app.Resolve(path), ""); !failure.empty()) throw std::runtime_error(path + " was not made: " + failure);
    CodeEditor& code = OpenCode(app, path, call.Get("show", false));
    const std::string before = code.Buffer().Text();
    std::string after = isWhole ? WithoutReturns(call.parameters["text"].get<std::string>()) : before;
    if (!isWhole)
        for (const Json& change : call.parameters["changes"]) Replace(after, change);
    if (after != before) ChangeTo(code.Buffer(), before, after, call.Get<std::string>("label", "Change by " + call.client));
    if (isNew || call.Get("save", false)) {
        code.Save(app);
        if (code.IsDirty()) throw std::runtime_error(app.log.empty() ? path + " was not saved" : app.log.back().text);
        app.ScanNow();
    }
    return Json{{"path", path}, {"changed", after != before}, {"lines", code.Buffer().Lines().size()}, {"unsaved", code.IsDirty()}};
}

} // namespace

std::vector<RemoteOperation> DocumentOperations() {
    return {
        {"documents", "What is open in the tabs of the editor, which one is in front, and what is not saved.", "{}", {}, RemoteEffect::Reads, ListDocuments},
        {"close_document", "Closes a tab. Refuses when it is not saved.",
         R"({"path": {"type": "string", "description": "As the operation documents gives it"}, "discard": {"type": "boolean", "description": "Lose what is not saved in it"}})", {"path"}, RemoteEffect::Changes, CloseDocument},
        {"code", "The text of a file as it is in the editor, with what the person wrote and did not save, the cursor, the selection and the errors that the editor found.",
         R"({"path": {"type": "string", "description": "From the open folder"}, "from": {"type": "integer", "description": "First line, from 1"}, "to": {"type": "integer", "description": "400 lines by default"}})",
         {"path"}, RemoteEffect::Reads, ReadCode},
        {"change_code", "Changes a file of text inside the editor, as one step of undo, or makes a new one. Use it when the file is open with changes that are not saved. "
                        "Lines have spaces here also when the file has tabs, and saving gives the tabs back.",
         R"({"path": {"type": "string"}, "changes": {"type": "array", "items": {"type": "object"}, "description": "Each one {\"old\": text that is there, \"new\": text, \"all\": true for every place}"},
             "text": {"type": "string", "description": "The whole file, instead of changes"}, "label": {"type": "string", "description": "Name of the step of undo"}, "save": {"type": "boolean"},
             "show": {"type": "boolean", "description": "Bring the file to the front"}})",
         {"path"}, RemoteEffect::Changes, ChangeCode},
    };
}

} // namespace next
