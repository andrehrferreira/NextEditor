#pragma once
#include "settings/settings.h"
#include <functional>
#include <string>
#include <vector>

namespace next {

/// Undo and redo for one document, by whole copies: the documents are small.
/// The value lives in its owner. Everything that changes it goes through Edit.
template <typename T>
class History {
public:
    explicit History(T& value) : m_value(value) {}
    History(const History&) = delete;
    History& operator=(const History&) = delete;

    /// Applies a change as one step of undo.
    void Edit(std::string label, const std::function<void(T&)>& change) {
        T before = m_value;
        change(m_value);
        Push(std::move(label), std::move(before));
    }

    const std::string* UndoLabel() const { return m_undo.empty() ? nullptr : &m_undo.back().label; }
    const std::string* RedoLabel() const { return m_redo.empty() ? nullptr : &m_redo.back().label; }
    void Undo() { Restore(m_undo, m_redo); }
    void Redo() { Restore(m_redo, m_undo); }

private:
    struct Step {
        std::string label;
        T value;
    };

    void Push(std::string label, T before) {
        m_undo.push_back({std::move(label), std::move(before)});
        while (m_undo.size() > static_cast<size_t>(GetSettings().Number("history.steps"))) m_undo.erase(m_undo.begin());
        m_redo.clear();
    }
    void Restore(std::vector<Step>& from, std::vector<Step>& to) {
        if (from.empty()) return;
        Step step = std::move(from.back());
        from.pop_back();
        to.push_back({step.label, std::move(m_value)});
        m_value = std::move(step.value);
    }

    T& m_value;
    std::vector<Step> m_undo;
    std::vector<Step> m_redo;
};

} // namespace next
