#include "agent/board.h"
#include "agent/conversation.h"
#include "app/app.h"
#include "app/hands.h"
#include "platform/disk_text.h"
#include "platform/files.h"
#include <algorithm>
#include <format>
#include <imgui.h>
#include <iterator>
#include <stdexcept>
#include <utility>

namespace next {
namespace {

/// The person answers several things one after the other, and each message to a conversation that rests costs a turn.
constexpr double kSendsAfter = 4;
/// What the ids of the questions of the editor begin with.
constexpr std::string_view kOfEditor = "step:";
/// The same for a question with which a conversation rests.
constexpr std::string_view kOfWork = "work:";
constexpr double kSavesAfter = 0.5;
constexpr size_t kMostParts = 20, kMostRows = 50, kMostOptions = 8, kMostRemoved = 50;
constexpr size_t kLongestText = 300, kLongestDetail = 2000, kLongestOption = 120;

std::string TextIn(const Json& from, const char* name) { return from.contains(name) && from[name].is_string() ? from[name].get<std::string>() : ""; }

std::string Short(const Json& value, const char* what, size_t longest) {
    if (!value.is_string()) throw std::runtime_error(std::format("{} has to be a text", what));
    std::string text = value.get<std::string>();
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) throw std::runtime_error(std::format("{} is empty", what));
    if (text.size() > longest) throw std::runtime_error(std::format("{} has {} bytes, and the board takes at most {}", what, text.size(), longest));
    return text;
}

const Json& ListOf(const Json& given, const char* name) {
    const Json& list = given[name];
    if (!list.is_array()) throw std::runtime_error(std::format("{} has to be a list", name));
    if (list.size() > kMostRows) throw std::runtime_error(std::format("{} has {} rows, and the board takes at most {}", name, list.size(), kMostRows));
    return list;
}

BoardItem ItemOf(const Json& given) {
    if (!given.is_object()) throw std::runtime_error("Each one that waits is an object with id and text");
    BoardItem item;
    item.id = Short(given.value("id", Json()), "id", kLongestOption);
    if (item.id.starts_with(kOfEditor) || item.id.starts_with(kOfWork)) throw std::runtime_error("ids that begin with step: or work: are of the editor");
    item.text = Short(given.value("text", Json()), "text", kLongestText);
    if (given.contains("detail")) item.detail = Short(given["detail"], "detail", kLongestDetail);
    if (given.contains("look")) item.look = Short(given["look"], "look", kLongestText);
    if (!given.contains("options")) return item;
    const Json& options = ListOf(given, "options");
    if (options.size() > kMostOptions) throw std::runtime_error(std::format("{} has {} options, and at most {} fit", item.id, options.size(), kMostOptions));
    for (const Json& option : options) item.options.push_back(Short(option, "An option", kLongestOption));
    return item;
}

bool IsOfWork(const BoardItem& item) { return item.id.starts_with(kOfWork); }

BoardWork WorkOf(const Json& given) {
    if (!given.is_object()) throw std::runtime_error("Each one of work is an object with title and text");
    BoardWork work{Short(given.value("title", Json()), "title", kLongestOption), Short(given.value("text", Json()), "text", kLongestText), ""};
    if (given.contains("agent")) work.agent = Short(given["agent"], "agent", kLongestText);
    return work;
}

BoardLine LineOf(const Json& given) {
    if (given.is_string()) return {Short(given, "A line", kLongestText), ""};
    if (!given.is_object()) throw std::runtime_error("A line is a text, or an object with text and look");
    return {Short(given.value("text", Json()), "text", kLongestText), TextIn(given, "look")};
}

bool IsSameQuestion(const BoardItem& one, const BoardItem& other) { return one.text == other.text && one.detail == other.detail && one.options == other.options && one.look == other.look; }

Json Saved(const BoardPart& part) {
    Json work = Json::array(), waiting = Json::array(), lines = Json::array();
    for (const BoardWork& each : part.work) work.push_back({{"title", each.title}, {"text", each.text}, {"agent", each.agent}});
    for (const BoardItem& item : part.waiting)
        waiting.push_back({{"id", item.id}, {"text", item.text}, {"detail", item.detail}, {"options", item.options}, {"look", item.look}, {"draft", item.draft}, {"answer", item.answer}, {"sent", item.isSent}, {"ofEditor", item.isOfEditor}});
    for (const BoardLine& line : part.lines) lines.push_back({{"text", line.text}, {"look", line.look}});
    return {{"chat", part.chat}, {"session", part.session}, {"work", work}, {"waiting", waiting}, {"queue", part.queue}, {"lines", lines}, {"removed", part.removed}};
}

/// Throws Json::exception for a file that is not one of the board.
BoardPart Restored(const Json& saved) {
    BoardPart part{saved.at("chat").get<std::string>(), saved.at("session").get<std::string>(), {}, {}, saved.at("queue").get<std::vector<std::string>>(), {}, {}};
    // A file of an older editor has no work.
    for (const Json& work : saved.value("work", Json::array())) part.work.push_back({work.at("title").get<std::string>(), TextIn(work, "text"), TextIn(work, "agent")});
    for (const Json& item : saved.at("waiting"))
        part.waiting.push_back({item.at("id").get<std::string>(), item.at("text").get<std::string>(), TextIn(item, "detail"), item.at("options").get<std::vector<std::string>>(), TextIn(item, "look"), TextIn(item, "draft"), TextIn(item, "answer"), item.value("sent", false), 0, item.value("ofEditor", false)});
    for (const Json& line : saved.at("lines")) part.lines.push_back({line.at("text").get<std::string>(), TextIn(line, "look")});
    part.removed = saved.value("removed", part.removed);
    return part;
}

bool IsOf(const BoardPart& part, const App& app, const Conversation& chat) {
    if (!part.session.empty() && !chat.Session().empty()) return part.session == chat.Session() || std::ranges::contains(chat.Earlier(), part.session);
    return part.chat == app.chat.TabName(chat);
}

std::string KeyOf(const BoardItem& item) { return item.id + "\n" + item.text; }

bool IsAtWork(const Conversation& chat, const BoardWork& work) {
    return std::ranges::any_of(chat.Lines().Agents(), [&](const RunningAgent& agent) { return work.IsOf(agent); }) ||
           std::ranges::any_of(chat.Lines().Background().Shown(), [&](const BackgroundTask* task) { return work.IsOf(*task); });
}

/// Now the conversation can take a message without one of its own questions in the way.
bool Listens(const Conversation& chat) { return !chat.IsReading() && !chat.IsBlocked() && chat.Questions().empty(); }

} // namespace

bool BoardWork::IsOf(const RunningAgent& running) const { return !agent.empty() && (agent == running.name || agent == running.about); }
bool BoardWork::IsOf(const BackgroundTask& task) const { return !agent.empty() && !task.ended && agent == task.about; }

void Board::Open(std::filesystem::path file, bool isDriven) {
    m_file = std::move(file);
    m_isDriven = isDriven;
    m_parts.clear();
    const Json saved = Json::parse(m_file.empty() ? "" : ReadFile(m_file), nullptr, false);
    if (!saved.is_object()) return;
    try {
        m_wasShown = saved.value("shown", false);
        for (const Json& part : saved.at("parts")) m_parts.push_back(Restored(part));
    } catch (const Json::exception&) {
        m_parts.clear();
    }
    // An answer that the editor closed over goes out now.
    const auto isWaiting = [](const BoardItem& item) { return !item.answer.empty() && !item.isSent; };
    if (std::ranges::any_of(m_parts, [&](const BoardPart& part) { return std::ranges::any_of(part.waiting, isWaiting); })) m_sendAt = kSendsAfter;
}

BoardPart* Board::PartOf(const App& app, const Conversation& chat) {
    const auto part = std::ranges::find_if(m_parts, [&](const BoardPart& each) { return IsOf(each, app, chat); });
    return part == m_parts.end() ? nullptr : &*part;
}

bool Board::Waits(const App& app, const Conversation& chat) {
    const BoardPart* part = PartOf(app, chat);
    return part && std::ranges::any_of(part->waiting, [](const BoardItem& item) { return !item.isSent; });
}

std::vector<BoardPart*> Board::Parts(const App& app) {
    std::vector<BoardPart*> parts;
    for (const auto& tab : app.chat.Tabs())
        if (BoardPart* part = PartOf(app, *tab)) parts.push_back(part);
    return parts;
}

size_t Board::Waiting(const App& app) {
    size_t count = 0;
    for (const BoardPart* part : Parts(app)) count += static_cast<size_t>(std::ranges::count_if(part->waiting, [](const BoardItem& item) { return item.answer.empty(); }));
    return count;
}

std::vector<Conversation*> Board::Stuck(const App& app) {
    std::vector<Conversation*> stuck;
    for (const auto& tab : app.chat.Tabs())
        if (tab->StandsStill()) stuck.push_back(tab.get());
    return stuck;
}

BoardPart& Board::PartFor(const App& app, const Conversation& chat) {
    BoardPart* part = PartOf(app, chat);
    if (!part) {
        if (m_parts.size() >= kMostParts) m_parts.erase(m_parts.begin());
        part = &m_parts.emplace_back();
    }
    part->chat = app.chat.TabName(chat);
    if (!chat.Session().empty()) part->session = chat.Session();
    return *part;
}

std::string Board::AskOfWork(const App& app, const Conversation& chat, Json question) {
    question["id"] = "question";
    BoardItem item = ItemOf(question);
    BoardPart& part = PartFor(app, chat);
    if (std::ranges::any_of(part.waiting, [&](const BoardItem& each) { return IsOfWork(each) && each.answer.empty() && IsSameQuestion(each, item); })) return "";
    // The person would have to answer both. Answers such as Yes and No fit any question, and a lost one is worse than one that is there twice.
    const bool areOwn = std::ranges::any_of(item.options, [](const std::string& option) { return std::ranges::count(option, ' ') >= 2; });
    const auto stands = [&](const BoardItem& each) { return !each.isOfEditor && !IsOfWork(each) && each.answer.empty() && each.options == item.options && (areOwn || each.text == item.text); };
    if (const auto own = std::ranges::find_if(part.waiting, stands); own != part.waiting.end()) {
        if (own->look.empty() && !item.look.empty()) own->look = item.look, m_hasChanged = true;
        return own->text;
    }
    int number = 1;
    while (std::ranges::contains(part.waiting, std::format("{}{}", kOfWork, number), &BoardItem::id)) ++number;
    if (number > static_cast<int>(kMostOptions)) throw std::runtime_error("Too many questions wait. Join them");
    item.id = std::format("{}{}", kOfWork, number), item.since = ImGui::GetTime();
    part.waiting.push_back(std::move(item));
    m_hasChanged = true;
    return "";
}

void Board::WithdrawOfWork(const App& app, const Conversation& chat) {
    if (BoardPart* part = PartOf(app, chat); part && std::erase_if(part->waiting, IsOfWork)) m_hasChanged = true;
}

void Board::AskOfEditor(const App& app, const Conversation& chat, BoardItem item) {
    Withdraw(item.id);
    item.isOfEditor = true, item.since = ImGui::GetTime();
    BoardPart& part = PartFor(app, chat);
    part.waiting.insert(part.waiting.begin(), std::move(item));
    m_hasChanged = true;
}

void Board::Withdraw(std::string_view id) {
    for (BoardPart& part : m_parts)
        if (std::erase_if(part.waiting, [&](const BoardItem& item) { return item.isOfEditor && item.id == id; })) m_hasChanged = true;
}

std::vector<std::pair<std::string, std::string>> Board::TakeAnswersOfEditor() {
    std::vector<std::pair<std::string, std::string>> answers;
    for (BoardPart& part : m_parts) {
        const auto isTaken = [](const BoardItem& item) { return item.isOfEditor && item.isSent; };
        for (const BoardItem& item : part.waiting)
            if (isTaken(item)) answers.emplace_back(item.id, item.answer);
        if (std::erase_if(part.waiting, isTaken)) m_hasChanged = true;
    }
    return answers;
}

void Board::ShowSteps(const App& app, const Conversation& chat, std::vector<BoardLine> lines) {
    if (lines.empty() && !PartOf(app, chat)) return;
    PartFor(app, chat).steps = std::move(lines);
}

std::string Board::Change(const App& app, const Conversation& chat, const Json& given) {
    // All of it is read before anything changes, so a mistake leaves the board as it was.
    std::vector<BoardWork> work;
    std::vector<BoardItem> waiting;
    std::vector<std::string> queue;
    std::vector<BoardLine> lines;
    if (given.contains("work"))
        for (const Json& each : ListOf(given, "work")) work.push_back(WorkOf(each));
    if (given.contains("waiting"))
        for (const Json& each : ListOf(given, "waiting")) {
            waiting.push_back(ItemOf(each));
            if (std::ranges::count(waiting, waiting.back().id, &BoardItem::id) > 1) throw std::runtime_error("Two that wait have the id " + waiting.back().id);
        }
    if (given.contains("queue"))
        for (const Json& each : ListOf(given, "queue")) queue.push_back(Short(each, "One of the queue", kLongestText));
    if (given.contains("lines"))
        for (const Json& each : ListOf(given, "lines")) lines.push_back(LineOf(each));

    BoardPart* part = &PartFor(app, chat);
    if (given.contains("waiting")) {
        std::erase_if(waiting, [&](const BoardItem& item) { return std::ranges::contains(part->removed, KeyOf(item)); });
        for (BoardItem& item : waiting) {
            item.since = ImGui::GetTime();
            // The same question again keeps what the person did with it. Another one with its id asks afresh, and what was typed stays.
            const auto before = std::ranges::find(part->waiting, item.id, &BoardItem::id);
            if (before == part->waiting.end()) continue;
            item.draft = before->draft;
            if (IsSameQuestion(*before, item)) item.answer = before->answer, item.isSent = before->isSent, item.since = before->since;
        }
        const auto ofEditor = std::ranges::stable_partition(part->waiting, [](const BoardItem& item) { return item.isOfEditor || IsOfWork(item); });
        part->waiting.erase(ofEditor.begin(), ofEditor.end());
        std::ranges::move(waiting, std::back_inserter(part->waiting));
    }
    if (given.contains("queue")) part->queue = std::move(queue);
    if (given.contains("lines")) part->lines = std::move(lines);
    m_hasChanged = true;
    if (!given.contains("work")) return "";
    part->work = std::move(work);
    std::string unknown;
    for (const BoardWork& each : part->work)
        if (!each.agent.empty() && !IsAtWork(chat, each)) unknown += (unknown.empty() ? "" : ", ") + each.agent;
    return unknown.empty() ? "" : "Hidden until an agent or a background command with this name works: " + unknown;
}

void Board::Remove(const BoardItem& item) {
    if (IsAgentInput() || m_isDriven || item.isOfEditor) return;
    const std::string key = KeyOf(item); // the item goes away here
    for (BoardPart& part : m_parts) {
        if (!std::erase_if(part.waiting, [&](const BoardItem& each) { return !each.isOfEditor && KeyOf(each) == key; })) continue;
        if (part.removed.size() >= kMostRemoved) part.removed.erase(part.removed.begin());
        part.removed.push_back(key);
        m_hasChanged = true;
    }
}

std::string Board::Answer(BoardItem& item, const std::string& answer) {
    if (IsAgentInput() || m_isDriven) return "Only the person answers on the board, and an agent uses the mouse or the keys of this window now";
    if (answer.empty() || (item.answer == answer && item.isSent)) return "";
    item.answer = answer, item.isSent = false, item.draft.clear();
    m_sendAt = ImGui::GetTime() + kSendsAfter;
    m_hasChanged = true;
    return "";
}

void Board::Send(App& app) {
    bool isLeft = false;
    // An answer for the editor waits for no conversation: TakeAnswersOfEditor gives it now.
    for (BoardPart& part : m_parts)
        for (BoardItem& item : part.waiting)
            if (item.isOfEditor && !item.answer.empty()) item.isSent = m_hasChanged = true;
    for (const auto& tab : app.chat.Tabs()) {
        BoardPart* part = PartOf(app, *tab);
        if (!part) continue;
        std::string text;
        for (const BoardItem& item : part->waiting)
            if (!item.isOfEditor && !item.answer.empty() && !item.isSent) text += std::format("\n- {}: {}", item.text, item.answer);
        if (text.empty()) continue;
        if (!Listens(*tab)) {
            isLeft = true;
            continue;
        }
        for (BoardItem& item : part->waiting)
            if (!item.isOfEditor) item.isSent = !item.answer.empty();
        std::erase_if(part->waiting, [](const BoardItem& item) { return IsOfWork(item) && item.isSent; });
        tab->Say(app, {std::string(kBoardAnswers) + text, {}, ""});
        m_hasChanged = true;
    }
    m_sendAt = isLeft ? ImGui::GetTime() + 1 : 0;
}

void Board::Update(App& app) {
    const double now = ImGui::GetTime();
    if (m_sendAt > 0 && now >= m_sendAt) Send(app);
    // The first time that something waits, the page comes by itself, but never under the hands of a person who writes.
    if (!m_wasShown && !ImGui::GetIO().WantTextInput && Waiting(app) > 0) m_wasShown = m_hasChanged = true, app.OpenDocument(kBoardDocument);
    if (m_hasChanged && now >= m_saveAt) Save(), m_saveAt = now + kSavesAfter;
}

void Board::Keep() {
    if (m_hasChanged) Save();
}

void Board::Save() {
    m_hasChanged = false;
    if (m_file.empty()) return;
    Json parts = Json::array();
    for (const BoardPart& part : m_parts) parts.push_back(Saved(part));
    if (!WriteWhole(m_file, JsonText({{"shown", m_wasShown}, {"parts", std::move(parts)}})).empty()) m_hasChanged = true; // it tries again later
}

} // namespace next
