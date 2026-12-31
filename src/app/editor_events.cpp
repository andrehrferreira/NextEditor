#include "app/editor_events.h"
#include "app/app.h"
#include "code/editor_code.h"
#include <algorithm>
#include <utility>

namespace next {

std::vector<EditorEvent> EditorEvents::Take(const App& app) {
    Seen now;
    for (const Document& document : app.documents)
        if (!document.path.empty()) now.files.push_back(document.path);
    const Document* document = app.FileInFront();
    if (document) now.document = document->path;
    if (const CodeEditor* code = document ? dynamic_cast<const CodeEditor*>(document->editor.get()) : nullptr) now.cursor = code->Buffer().cursor, now.anchor = code->Buffer().anchor, now.revision = code->Buffer().Revision();
    std::vector<EditorEvent> events;
    for (std::string& saved : std::exchange(m_saved, {})) events.emplace_back("save", std::move(saved));
    if (!m_seen) return m_seen = std::move(now), events;
    const Seen before = std::exchange(*m_seen, now);
    if (now.files != before.files) {
        for (const std::string& file : now.files)
            if (!std::ranges::contains(before.files, file)) events.emplace_back("open", file);
        for (const std::string& file : before.files)
            if (!std::ranges::contains(now.files, file)) events.emplace_back("close", file);
    }
    if (now.document != before.document) events.emplace_back("document", now.document);
    else if (now.cursor != before.cursor || now.anchor != before.anchor || now.revision != before.revision) events.emplace_back("selection", now.document);
    return events;
}

} // namespace next
