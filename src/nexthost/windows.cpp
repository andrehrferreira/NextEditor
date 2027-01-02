#include "nexthost/windows.h"
#include "agent/claude_link.h"
#include <algorithm>
#include <chrono>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#include <cstdint>
#endif

namespace next {
namespace {

constexpr const char *kWorking = "working", *kWaits = "waits for the person", *kInterrupted = "interrupted", *kLimit = "stopped at the limit of the account";

/// A value of the wrong type is as one that is not there: a window of another build may say things in its own way.
std::string TextIn(const Json& from, const char* name) {
    const auto found = from.is_object() ? from.find(name) : from.end();
    return found != from.end() && found->is_string() ? found->get<std::string>() : "";
}
bool FlagIn(const Json& from, const char* name) {
    const auto found = from.is_object() ? from.find(name) : from.end();
    return found != from.end() && found->is_boolean() && found->get<bool>();
}
Json ArrayIn(const Json& from, const char* name) {
    const auto found = from.is_object() ? from.find(name) : from.end();
    return found != from.end() && found->is_array() ? *found : Json::array();
}

HostConversation ConversationFrom(const Json& from) {
    HostConversation conversation{TextIn(from, "session"), TextIn(from, "title"), TextIn(from, "account"), TextIn(from, "model"), TextIn(from, "state"), FlagIn(from, "active"), TextIn(from, "answer"), {}};
    if (const auto asked = from.is_object() ? from.find("question") : from.end(); asked != from.end() && asked->is_object()) {
        HostQuestion question{TextIn(*asked, "id"), TextIn(*asked, "kind"), TextIn(*asked, "title"), TextIn(*asked, "detail"), {}, FlagIn(*asked, "isRisky")};
        for (const Json& choice : ArrayIn(*asked, "choices"))
            if (choice.is_string()) question.choices.push_back(choice.get<std::string>());
        conversation.question = std::move(question);
    }
    return conversation;
}

/// A question is a pause of the work, and not its end.
bool IsInTurn(const HostConversation* conversation) { return conversation && (conversation->state == kWorking || conversation->state == kWaits); }

} // namespace

int64_t Now() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

double SteadySeconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

HostWindows::~HostWindows() {
#ifdef _WIN32
    for (const auto& [process, known] : m_known) CloseHandle(known.handle);
#endif
}

bool HostWindows::HasOther(HostRole role) const {
    return std::ranges::any_of(m_known, [&](const auto& each) { return each.second.role == role; });
}

bool HostWindows::Hold(unsigned long process, HostRole role) {
    if (const auto known = m_known.find(process); known != m_known.end()) return known->second.role = role, true;
#ifdef _WIN32
    const HANDLE handle = OpenProcess(SYNCHRONIZE, FALSE, process);
    if (!handle) return false;
    if (WaitForSingleObject(handle, 0) != WAIT_TIMEOUT) return CloseHandle(handle), false;
    m_known[process] = {handle, role};
#else
    if (process == 0 || ::kill(static_cast<pid_t>(process), 0) != 0) return false;
    m_known[process] = {reinterpret_cast<void*>(static_cast<intptr_t>(process)), role};
#endif
    return true;
}

void HostWindows::Hello(unsigned long process, HostRole role, const Json& parameters) {
    if (!Hold(process, role)) throw std::runtime_error("The program that asks is not running any more");
    if (role != HostRole::Window) return;
    auto window = std::ranges::find(m_windows, process, &HostWindow::process);
    const bool isNew = window == m_windows.end();
    if (isNew) window = m_windows.insert(window, HostWindow{.process = process});
    window->build = TextIn(parameters, "build"), window->folder = TextIn(parameters, "folder"), window->project = TextIn(parameters, "project");
    if (window->report.empty()) window->report = {{"folder", window->folder}, {"project", window->project}, {"process", process}, {"conversations", Json::array()}};
    if (isNew) m_publish({.kind = "window.opened", .folder = window->folder, .project = window->project});
}

void HostWindows::Report(unsigned long process, const Json& report) {
    const auto window = std::ranges::find(m_windows, process, &HostWindow::process);
    if (window == m_windows.end()) throw std::runtime_error("Say hello first");
    HostWindow now{.process = process, .build = window->build, .folder = TextIn(report, "folder"), .project = TextIn(report, "project"), .conversations = {}, .report = report};
    now.report["process"] = process;
    for (const Json& each : ArrayIn(report, "accounts")) now.accounts.push_back({TextIn(each, "name"), TextIn(each, "folder"), FlagIn(each, "isUsed"), TextIn(each, "held")});
    now.report.erase("accounts"); // `windows` gives the report to every agent, and the host keeps it on the disk
    now.frontAt = FlagIn(report, "inFront") ? SteadySeconds() : window->frontAt;
    for (const Json& each : ArrayIn(report, "conversations")) now.conversations.push_back(ConversationFrom(each));
    const std::vector<HostConversation> before = std::exchange(*window, now).conversations;
    // A conversation gets its session with its first answer, so until then it is known by its place.
    for (size_t i = 0; i < now.conversations.size(); ++i) {
        HostConversation& each = now.conversations[i];
        auto same = std::ranges::find_if(before, [&](const HostConversation& old) { return !old.session.empty() && old.session == each.session; });
        if (same == before.end() && i < before.size() && before[i].session.empty()) same = before.begin() + static_cast<std::ptrdiff_t>(i);
        const auto since = static_cast<int64_t>(NumberOf(ArrayIn(report, "conversations")[i], "since"));
        if (IsInTurn(&each)) each.turnSince = same != before.end() && same->turnSince ? same->turnSince : since > 0 ? std::min(since, Now()) : Now();
        window->conversations[i].turnSince = each.turnSince;
        Compare(now, same == before.end() ? nullptr : &*same, &each);
    }
    for (const HostConversation& old : before)
        if (old.question && !std::ranges::contains(now.conversations, old.session, &HostConversation::session)) Compare(now, &old, nullptr); // its tab closed
}

void HostWindows::Compare(const HostWindow& window, const HostConversation* before, const HostConversation* now) {
    const HostConversation& it = now ? *now : *before;
    const auto tell = [&](const char* kind, std::string text, Json more = Json::object()) {
        m_publish({.kind = kind, .folder = window.folder, .project = window.project, .session = it.session, .title = it.title, .text = std::move(text), .more = std::move(more)});
    };
    const std::string asked = now && now->question ? now->question->id : "", old = before && before->question ? before->question->id : "";
    if (asked != old) {
        if (!old.empty()) tell("person.answered", before->question->title, {{"question", old}});
        if (!asked.empty()) tell("person.needed", now->question->title, {{"question", asked}});
    }
    if (!now || !before || before->state == now->state) return;
    if (now->state == kLimit) return tell("account.limit", now->account);
    if (!IsInTurn(before) || IsInTurn(now)) return;
    tell(now->state == kInterrupted ? "turn.failed" : "turn.ended", now->answer, {{"seconds", Now() - before->turnSince}});
}

void HostWindows::Forget(unsigned long process, const char* kind, const std::string& text) {
#ifdef _WIN32
    if (const auto known = m_known.find(process); known != m_known.end()) CloseHandle(known->second.handle), m_known.erase(known);
#else
    m_known.erase(process);
#endif
    const auto window = std::ranges::find(m_windows, process, &HostWindow::process);
    if (window == m_windows.end()) return;
    const HostWindow gone = std::move(*window);
    m_windows.erase(window);
    m_publish({.kind = kind, .folder = gone.folder, .project = gone.project, .text = text});
}

void HostWindows::Bye(unsigned long process, const std::string& why) { Forget(process, "window.closed", why); }

void HostWindows::LookAtEnded() {
    std::vector<unsigned long> ended;
    for (const auto& [process, known] : m_known)
#ifdef _WIN32
        if (WaitForSingleObject(known.handle, 0) != WAIT_TIMEOUT) ended.push_back(process);
#else
        if (process == 0 || ::kill(static_cast<pid_t>(process), 0) != 0) ended.push_back(process);
#endif
    for (const unsigned long process : ended) Forget(process, "window.crashed", "");
}

std::vector<void*> HostWindows::Handles() const {
    std::vector<void*> handles;
    for (const auto& [process, known] : m_known) handles.push_back(known.handle);
    return handles;
}

Json HostWindows::Saved() const {
    Json saved = Json::array();
    for (const HostWindow& window : m_windows) saved.push_back({{"process", window.process}, {"build", window.build}, {"report", window.report}});
    return saved;
}

void HostWindows::Restore(const Json& saved, const std::function<bool(unsigned long process)>& isWindow) {
    for (const Json& each : saved) {
        const auto process = each.is_object() && each.contains("process") && each["process"].is_number_unsigned() ? each["process"].get<unsigned long>() : 0;
        if (!process || !each.contains("report") || !isWindow(process) || !Hold(process, HostRole::Window)) continue;
        m_windows.push_back({.process = process, .build = TextIn(each, "build"), .folder = TextIn(each["report"], "folder"), .project = TextIn(each["report"], "project")});
        const std::function<void(HostEvent)> publish = std::exchange(m_publish, [](const HostEvent&) {}); // nothing of it is new
        Report(process, each["report"]);
        m_publish = publish;
    }
}

} // namespace next
