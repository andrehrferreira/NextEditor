#if !defined(_WIN32)

#include "bar/bar_call.h"
#include <algorithm>
#include <optional>
#include <ranges>

namespace next {
namespace {

struct ParsedKeys {
    bool ctrl = false;
    bool alt = false;
    bool shift = false;
    bool super = false;
    std::string key;
    bool operator==(const ParsedKeys&) const = default;
};

std::optional<ParsedKeys> ParseKeys(const std::string& text) {
    ParsedKeys out;
    for (const auto part : std::views::split(text, '+')) {
        std::string name;
        for (const char ch : part) {
            if (ch != ' ') name.push_back(static_cast<char>(ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch));
        }
        if (name == "CTRL") out.ctrl = true;
        else if (name == "ALT") out.alt = true;
        else if (name == "SHIFT") out.shift = true;
        else if (name == "WIN" || name == "SUPER") out.super = true;
        else if (!out.key.empty()) return std::nullopt;
        else if (name == "SPACE") out.key = name;
        else if (name.size() == 1 && ((name[0] >= 'A' && name[0] <= 'Z') || (name[0] >= '0' && name[0] <= '9'))) out.key = name;
        else if (name.size() > 1 && name.size() < 4 && name[0] == 'F' &&
                 std::ranges::all_of(name.substr(1), [](char c) { return c >= '0' && c <= '9'; })) {
            const int n = std::stoi(name.substr(1));
            if (n < 1 || n > 24) return std::nullopt;
            out.key = name;
        } else {
            return std::nullopt;
        }
    }
    if (out.key.empty() || !(out.ctrl || out.alt || out.super)) return std::nullopt;
    return out;
}

} // namespace

struct BarCall::State {
    void* window = nullptr;
    std::optional<Check> check;
    std::optional<std::string> wanted;
    std::optional<ParsedKeys> keys;
    std::string keyText;
    std::string micWord;
    unsigned micTint = 0;
    bool canMute = false;
    int waiting = 0;
    std::string problem;
};

BarCall::BarCall() : m_state(std::make_unique<State>()) {}
BarCall::~BarCall() { Close(); }

void BarCall::Open(void* window, const Check* check) {
    m_state->window = window;
    if (check) m_state->check = *check;
    else m_state->check.reset();
}

void BarCall::Close() {
    m_state->window = nullptr;
    m_state->keys.reset();
    m_state->wanted.reset();
}

bool BarCall::SetKeys(const std::string& keys) {
    if (m_state->wanted == keys) return false;
    const std::string before = m_state->problem;
    m_state->wanted = keys;
    if (keys.empty()) {
        m_state->keys.reset();
        m_state->keyText.clear();
        m_state->problem.clear();
        if (m_state->check && m_state->check->note) m_state->check->note({{"did", "keys"}, {"keys", ""}});
        return before != m_state->problem;
    }
    const auto parsed = ParseKeys(keys);
    if (!parsed) {
        m_state->problem = "The shortcut " + keys + " is not valid. Use Ctrl, Alt or Super with a letter, digit, Space or F1-F24";
        return before != m_state->problem;
    }
    if (m_state->check && std::ranges::find(m_state->check->taken, keys) != m_state->check->taken.end()) {
        m_state->problem = "Another program already uses " + keys;
        return before != m_state->problem;
    }
    m_state->keys = *parsed;
    m_state->keyText = keys;
    m_state->problem.clear();
    if (m_state->check && m_state->check->note) m_state->check->note({{"did", "keys"}, {"keys", keys}});
    return before != m_state->problem;
}

bool BarCall::SetMicrophone(const std::string& word, unsigned tint, bool canMute) {
    if (m_state->micWord == word && m_state->micTint == tint && m_state->canMute == canMute) return false;
    m_state->micWord = word;
    m_state->micTint = tint;
    m_state->canMute = canMute;
    if (m_state->check && m_state->check->note) {
        m_state->check->note({{"did", "microphone"}, {"word", word}, {"canMute", canMute}});
    }
    return false;
}

const std::string& BarCall::Problem() const { return m_state->problem; }

void BarCall::SetWaiting(int waiting) {
    if (m_state->waiting == waiting) return;
    m_state->waiting = waiting;
    if (m_state->check && m_state->check->note) {
        m_state->check->note({{"did", "waiting"}, {"count", waiting}});
    }
}

void BarCall::ShowAgain() {}

} // namespace next

#endif
