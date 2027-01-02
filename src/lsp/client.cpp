#include "lsp/client.h"
#include "lsp/json_read.h"
#include "lsp/protocol.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <mutex>
#include <set>
#include <utility>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace next {
namespace {

constexpr std::size_t kMostProblems = 1000;
constexpr std::size_t kMostMessages = 20;
constexpr std::size_t kMostText = 2000;
constexpr std::size_t kMostIndexes = 100;
constexpr std::size_t kMostUnsent = 64 << 20;
constexpr int kNoSuchMethod = -32601;

/// Not longer than a person reads, and not cut inside of a letter.
std::string Shortened(std::string text) {
    if (text.size() <= kMostText) return text;
    std::size_t size = kMostText;
    while (size && (static_cast<unsigned char>(text[size]) & 0xC0) == 0x80) --size;
    text.resize(size);
    return text += "...";
}

/// Only while it reads one, it can miss places. Other work, such as the search for them of pyright, is not of interest.
bool IsOfIndex(const std::string& name) {
    return std::ranges::search(name, std::string_view("index"), {}, [](char letter) { return std::tolower(static_cast<unsigned char>(letter)); }).begin() != name.end();
}

ServerProblems ProblemsFrom(const Json& params) {
    ServerProblems result;
    result.file = FileKeyOfAddress(TextOf(At(params, "uri")));
    if (const Json& version = At(params, "version"); version.is_number()) result.version = NumberOf(version, 0);
    const Json& all = At(params, "diagnostics");
    for (const Json& each : all.is_array() ? all : Json::array()) {
        if (result.problems.size() == kMostProblems) break;
        const Json& start = At(At(each, "range"), "start");
        const Json& end = At(At(each, "range"), "end");
        ServerProblem& problem = result.problems.emplace_back();
        problem.line = NumberOf(At(start, "line"), 0), problem.from = NumberOf(At(start, "character"), 0);
        problem.endLine = NumberOf(At(end, "line"), problem.line), problem.end = NumberOf(At(end, "character"), problem.from);
        problem.severity = std::clamp(NumberOf(At(each, "severity"), 1), 1, 4);
        problem.text = Shortened(TextOf(At(each, "message")));
        problem.source = Shortened(TextOf(At(each, "source")));
    }
    return result;
}

/// What the editor answers to a question of the server. Nothing for a question that it does not know.
std::optional<Json> AnswerTo(const std::string& method, const Json& params) {
    if (method == "workspace/configuration") {
        const Json& items = At(params, "items");
        return Json(std::min(items.is_array() ? items.size() : 0, kMostMessages), Json());
    }
    if (method == "workspace/applyEdit") return Json{{"applied", false}};
    if (method == "client/registerCapability" || method == "client/unregisterCapability" || method == "window/workDoneProgress/create" || method == "window/showMessageRequest") return Json();
    return {};
}

} // namespace

/// What the thread that reads the server gives to the one of the window.
struct LanguageClient::Shared {
    std::mutex mutex;
    std::function<void()> wake;
    bool isWoken = false;
    /// The questions whose answers somebody waits for, and the answers.
    std::set<int> awaited;
    std::vector<std::pair<int, Answer>> answers;
    std::set<std::string> open;
    std::map<std::string, ServerProblems> problems;
    std::vector<std::string> messages;
    /// The indexes that it reads now, by the name that it gave them, with the part that is done.
    std::map<std::string, std::optional<int>> indexes;
    int indexesBegun = 0;
    /// Why this side ended it. The first one counts.
    std::string fault;
    std::optional<std::string> ended;

    // Only of the thread that reads.
    FrameReader frames;
    Limits limits;
    Clock::time_point floodStart;
    int messagesInFlood = 0;

    PipedProgram program;

    /// To call with the mutex held.
    void News() {
        if (!std::exchange(isWoken, true) && wake) wake();
    }

    void Send(Json message) {
        program.Write(256, [message = std::move(message)] { return Framed(message); });
    }

    void SetFault(const std::string& reason) {
        const std::scoped_lock lock(mutex);
        if (fault.empty()) fault = reason;
    }

    bool Read(std::string_view text) {
        const bool isProtocol = frames.Read(text, [&](std::string_view message) {
            ++messagesInFlood;
            if (messagesInFlood > limits.messagesInFlood) return; // until the look below
            const Json json = Json::parse(message, nullptr, false);
            try {
                Hear(json);
            } catch (const std::exception&) { // a message with something else in it than the protocol says is not heard
            }
        });
        const Clock::time_point now = Clock::now();
        if (!isProtocol) SetFault("what it writes is not the protocol of language servers");
        else if (messagesInFlood > limits.messagesInFlood) SetFault("it sent too many messages");
        else if (program.Unsent() > kMostUnsent) SetFault("it does not read what it gets");
        else {
            if (now - floodStart > limits.flood) floodStart = now, messagesInFlood = 0;
            return true;
        }
        return false;
    }

    void Hear(const Json& message) {
        const Json& id = At(message, "id");
        const std::string method = TextOf(At(message, "method"));
        const Json& params = At(message, "params");
        if (!method.empty() && (id.is_number() || id.is_string())) {
            Json reply{{"jsonrpc", "2.0"}, {"id", id}};
            if (std::optional<Json> answer = AnswerTo(method, params)) reply["result"] = std::move(*answer);
            else reply["error"] = {{"code", kNoSuchMethod}, {"message", "NextEditor does not do this"}};
            return Send(std::move(reply));
        }
        if (method == "textDocument/publishDiagnostics") {
            ServerProblems found = ProblemsFrom(params);
            const std::scoped_lock lock(mutex);
            if (!open.contains(found.file)) return;
            std::swap(problems[found.file], found); // what was there goes without the mutex
            return News();
        }
        if (method == "window/showMessage" && NumberOf(At(params, "type"), 4) <= 2) {
            const std::scoped_lock lock(mutex);
            if (messages.size() == kMostMessages) return;
            messages.push_back(Shortened(TextOf(At(params, "message"))));
            return News();
        }
        if (method == "$/progress") return HearProgress(At(params, "token"), At(params, "value"));
        if (!method.empty() || !id.is_number_integer()) return;
        const Json& error = At(message, "error");
        Answer answer = error.is_object() ? Answer(std::unexpect, Shortened(TextOf(At(error, "message")))) : Answer(At(message, "result"));
        const std::scoped_lock lock(mutex);
        if (!awaited.erase(id.get<int>())) return;
        answers.emplace_back(id.get<int>(), std::move(answer));
        News();
    }

    void HearProgress(const Json& token, const Json& value) {
        const std::string kind = TextOf(At(value, "kind")), name = token.dump();
        const Json& given = At(value, "percentage");
        const std::optional<int> percent = given.is_number() ? std::optional(std::clamp(NumberOf(given, 0), 0, 100)) : std::nullopt;
        const std::scoped_lock lock(mutex);
        if (kind == "begin") {
            if (indexes.size() == kMostIndexes || (!IsOfIndex(name) && !IsOfIndex(TextOf(At(value, "title"))))) return;
            indexes[name] = percent, ++indexesBegun;
            return News();
        }
        const auto known = indexes.find(name);
        if (known == indexes.end()) return;
        if (kind == "end") indexes.erase(known);
        else if (kind != "report" || !percent || std::exchange(known->second, percent) == percent) return; // one for each file wakes nobody
        News();
    }
};

LanguageClient::LanguageClient(Setup setup) : m_shared(std::make_shared<Shared>()), m_limits(setup.limits) {
    m_shared->wake = std::move(setup.wake);
    m_shared->limits = m_limits;
    m_shared->floodStart = Clock::now();
    PipedProgram::Calls calls;
    calls.find = std::move(setup.find);
    calls.read = [shared = m_shared](std::string_view text) { return shared->Read(text); };
    calls.ended = [shared = m_shared](const std::string& reason) {
        const std::scoped_lock lock(shared->mutex);
        shared->ended = reason;
        shared->News();
    };
    m_shared->program.Start(std::move(calls));
    Greet(setup.root);
}

LanguageClient::~LanguageClient() {
    m_shared->program.End();
    const std::scoped_lock lock(m_shared->mutex);
    m_shared->wake = nullptr;
}

unsigned long LanguageClient::ProcessId() const { return m_shared->program.Id(); }
std::size_t LanguageClient::Unsent() const { return m_shared->program.Unsent(); }

void LanguageClient::Greet(const std::filesystem::path& root) {
    const std::string address = AddressOf(root);
    const Json plain = Json::array({"plaintext"});
    Json text{{"synchronization", {{"didSave", true}}}, {"publishDiagnostics", {{"versionSupport", true}}}};
    text["completion"] = {{"contextSupport", true}, {"completionItem", {{"snippetSupport", false}, {"documentationFormat", plain}}}};
    text["hover"] = {{"contentFormat", plain}};
    text["definition"] = {{"linkSupport", true}};
    text["references"] = text["formatting"] = Json::object();
    text["rename"] = {{"prepareSupport", false}};
    text["signatureHelp"] = {{"contextSupport", true}, {"signatureInformation", {{"documentationFormat", plain}, {"parameterInformation", {{"labelOffsetSupport", true}}}, {"activeParameterSupport", true}}}};
    Json capabilities{{"general", {{"positionEncodings", Json::array({"utf-16"})}}},
                      {"textDocument", std::move(text)},
                      {"workspace", {{"configuration", true}, {"workspaceFolders", true}, {"workspaceEdit", {{"documentChanges", true}}}}},
                      {"window", {{"workDoneProgress", true}}}};
#ifdef _WIN32
    const auto pid = GetCurrentProcessId();
#else
    const auto pid = ::getpid();
#endif
    Json params{{"processId", pid}, {"clientInfo", {{"name", "NextEditor"}}}, {"rootUri", address}, {"capabilities", std::move(capabilities)}};
    params["workspaceFolders"] = Json::array({Json{{"uri", address}, {"name", PathText(root.filename())}}});
    Put("initialize", std::move(params), [this](const Answer& answer) {
        if (answer) BeReady(*answer);
        else EndAs(answer.error());
    }, m_limits.start);
}

void LanguageClient::BeReady(const Json& answer) {
    m_stage = Stage::Ready;
    m_capabilities = At(answer, "capabilities");
    const Json& sync = At(m_capabilities, "textDocumentSync");
    if (sync.is_object()) {
        const Json& save = At(sync, "save");
        m_hearsFiles = At(sync, "openClose") == true;
        m_hearsChanges = NumberOf(At(sync, "change"), 0) != 0;
        m_hearsSaves = save == true || save.is_object();
        m_wantsTextOfSave = At(save, "includeText") == true;
    } else m_hearsFiles = m_hearsChanges = m_hearsSaves = NumberOf(sync, 0) != 0;
    Tell("initialized", Json::object());
    for (auto& [key, file] : m_files) SendOpen(file, std::exchange(file.text, {}));
}

int LanguageClient::Put(const std::string& method, Json params, std::function<void(Answer)> then, std::chrono::milliseconds patience) {
    const int id = ++m_lastQuestion;
    m_questions[id] = {std::move(then), Clock::now() + patience};
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->awaited.insert(id);
    }
    Json message{{"jsonrpc", "2.0"}, {"id", id}, {"method", method}};
    if (!params.is_null()) message["params"] = std::move(params);
    m_shared->Send(std::move(message));
    return id;
}

void LanguageClient::Tell(const std::string& method, Json params) {
    Json message{{"jsonrpc", "2.0"}, {"method", method}};
    if (!params.is_null()) message["params"] = std::move(params);
    m_shared->Send(std::move(message));
}

int LanguageClient::Ask(const std::string& method, Json params, std::function<void(Answer)> then, std::chrono::milliseconds patience) {
    return m_stage == Stage::Ready ? Put(method, std::move(params), std::move(then), patience) : 0;
}

void LanguageClient::Cancel(int question) {
    if (!m_questions.erase(question)) return;
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->awaited.erase(question);
    }
    Tell("$/cancelRequest", {{"id", question}});
}

void LanguageClient::SendOpen(const File& file, std::string text) {
    if (!m_hearsFiles) return;
    const std::size_t size = text.size();
    m_shared->program.Write(size, [address = file.address, language = file.language, version = file.version, text = std::move(text)] {
        return Framed({{"jsonrpc", "2.0"}, {"method", "textDocument/didOpen"}, {"params", {{"textDocument", {{"uri", address}, {"languageId", language}, {"version", version}, {"text", text}}}}}});
    });
}

void LanguageClient::Open(const std::filesystem::path& file, const std::string& language, std::string text) {
    if (m_stage != Stage::Starting && m_stage != Stage::Ready) return;
    const std::string key = FileKeyOf(file);
    if (m_files.contains(key)) return static_cast<void>(Change(file, std::move(text)));
    File& opened = m_files[key];
    opened.address = AddressOf(file), opened.language = language;
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->open.insert(key);
    }
    if (m_stage == Stage::Ready) SendOpen(opened, std::move(text));
    else opened.text = std::move(text);
}

int LanguageClient::Change(const std::filesystem::path& file, std::string text) {
    const auto found = m_files.find(FileKeyOf(file));
    if (found == m_files.end()) return 0;
    File& changed = found->second;
    ++changed.version;
    if (m_stage == Stage::Starting) changed.text = std::move(text);
    else if (m_stage == Stage::Ready && m_hearsChanges) {
        const std::size_t size = text.size();
        m_shared->program.Write(size, [address = changed.address, version = changed.version, text = std::move(text)] {
            return Framed({{"jsonrpc", "2.0"}, {"method", "textDocument/didChange"}, {"params", {{"textDocument", {{"uri", address}, {"version", version}}}, {"contentChanges", Json::array({Json{{"text", text}}})}}}});
        });
    }
    return changed.version;
}

void LanguageClient::Save(const std::filesystem::path& file, std::string text) {
    const auto found = m_files.find(FileKeyOf(file));
    if (found == m_files.end() || m_stage != Stage::Ready || !m_hearsSaves) return;
    if (!m_wantsTextOfSave) return Tell("textDocument/didSave", {{"textDocument", {{"uri", found->second.address}}}});
    const std::size_t size = text.size();
    m_shared->program.Write(size, [address = found->second.address, text = std::move(text)] {
        return Framed({{"jsonrpc", "2.0"}, {"method", "textDocument/didSave"}, {"params", {{"textDocument", {{"uri", address}}}, {"text", text}}}});
    });
}

void LanguageClient::Close(const std::filesystem::path& file) {
    const auto found = m_files.find(FileKeyOf(file));
    if (found == m_files.end()) return;
    if (m_stage == Stage::Ready && m_hearsFiles) Tell("textDocument/didClose", {{"textDocument", {{"uri", found->second.address}}}});
    const std::scoped_lock lock(m_shared->mutex);
    m_shared->open.erase(found->first);
    m_shared->problems.erase(found->first);
    m_files.erase(found);
}

std::vector<ServerProblems> LanguageClient::TakeProblems() {
    std::map<std::string, ServerProblems> taken;
    {
        const std::scoped_lock lock(m_shared->mutex);
        taken.swap(m_shared->problems);
    }
    std::vector<ServerProblems> result;
    for (auto& [file, problems] : taken) result.push_back(std::move(problems));
    return result;
}

LanguageClient::Index LanguageClient::GetIndex() const {
    const std::scoped_lock lock(m_shared->mutex);
    Index index{.begun = m_shared->indexesBegun, .isReading = !m_shared->indexes.empty(), .percent = {}};
    for (const auto& [name, percent] : m_shared->indexes)
        if (percent && (!index.percent || *percent < *index.percent)) index.percent = percent;
    return index;
}

std::vector<std::string> LanguageClient::TakeMessages() {
    const std::scoped_lock lock(m_shared->mutex);
    return std::exchange(m_shared->messages, {});
}

void LanguageClient::GiveUp(const std::string& reason) {
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->awaited.clear();
        m_shared->answers.clear();
    }
    for (auto& [id, question] : std::exchange(m_questions, {})) question.then(Answer(std::unexpect, reason));
}

void LanguageClient::EndAs(const std::string& reason) {
    m_shared->SetFault(reason);
    m_shared->program.End();
}

void LanguageClient::Stop() {
    if (m_stage == Stage::Stopping || m_stage == Stage::Ended) return;
    const bool isReady = m_stage == Stage::Ready;
    m_stage = Stage::Stopping;
    m_stopsAt = Clock::now() + m_limits.stop;
    if (!isReady) {
        m_questions.clear(); // only `initialize`
        return m_shared->program.End();
    }
    GiveUp("the server stops");
    Put("shutdown", nullptr, [this](const Answer&) {
        Tell("exit", nullptr);
        m_shared->program.CloseInput();
    }, m_limits.stop);
}

void LanguageClient::Update() {
    std::vector<std::pair<int, Answer>> answers;
    std::optional<std::string> ended;
    std::string fault;
    {
        const std::scoped_lock lock(m_shared->mutex);
        m_shared->isWoken = false;
        answers.swap(m_shared->answers);
        ended = std::exchange(m_shared->ended, {});
        fault = m_shared->fault;
    }
    for (auto& [id, answer] : answers) {
        const auto found = m_questions.find(id);
        if (found == m_questions.end()) continue; // taken back meanwhile
        const Question question = std::move(found->second);
        m_questions.erase(found);
        question.then(std::move(answer));
    }
    if (ended) {
        if (m_stage != Stage::Stopping) m_reason = !fault.empty() ? fault : !ended->empty() ? *ended : "it ended and said nothing";
        const bool wasStarting = m_stage == Stage::Starting;
        m_stage = Stage::Ended;
        if (wasStarting) m_questions.clear();
        return GiveUp("the server ended");
    }
    const Clock::time_point now = Clock::now();
    if (m_stage == Stage::Stopping && now >= m_stopsAt) return m_shared->program.End();
    std::vector<int> late;
    for (const auto& [id, question] : m_questions)
        if (now >= question.until) late.push_back(id);
    for (const int id : late) {
        const auto found = m_questions.find(id);
        if (found == m_questions.end()) continue; // by the one before
        const Question question = std::move(found->second);
        Cancel(id);
        question.then(Answer(std::unexpect, "the server did not answer in time"));
    }
}

std::optional<LanguageClient::Clock::duration> LanguageClient::WaitTime() const {
    std::optional<Clock::time_point> next;
    const auto take = [&](Clock::time_point time) { next = next ? std::min(*next, time) : time; };
    if (m_stage == Stage::Ended) return {};
    for (const auto& [id, question] : m_questions) take(question.until);
    if (m_stage == Stage::Stopping && Clock::now() < m_stopsAt) take(m_stopsAt);
    if (!next) return {};
    return std::max(*next - Clock::now(), Clock::duration::zero());
}

} // namespace next
