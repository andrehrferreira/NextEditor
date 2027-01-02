#include "agent/spending.h"
#include "agent/accounts.h"
#include "agent/claude_link.h"
#include "agent/transcripts.h"
#include "platform/files.h"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <ranges>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#ifdef _WIN32
#include <windows.h>
#endif

namespace next {
namespace {

namespace fs = std::filesystem;

using namespace price;
constexpr int64_t kWeek = 7 * 24 * 60 * 60;
/// Read at once, and the part of a file in which the search for the first day ends.
constexpr size_t kPart = 4 * 1024 * 1024;
constexpr size_t kBuffer = 512 * 1024;
/// Every line that counts has it.
constexpr std::string_view kCounted = "output_tokens\"";
/// Files that are read at the same time.
constexpr unsigned kMostReaders = 3;
/// A cache was lost when at least this was written, and more than what is new and this share of the context.
constexpr double kLeastLost = 20'000, kLostShare = 0.3;
/// With less than this part of the context before, the conversation was made shorter and did not lose its cache.
constexpr double kShorter = 0.7;
/// The pieces of work of dearer models that a smaller one is compared with, and how many more of its own may come back.
constexpr int kLeastBeside = 5;
constexpr double kMoreBack = 0.1;

/// One request to the model.
struct Request {
    std::string time, model;
    double input = 0, read = 0, written = 0, writtenHour = 0, context = 0, output = 0, thinking = 0;
    /// Letters of the text, and of what each kind of tool was given.
    double text = 0;
    std::array<double, SpendingDays::OutputCount> tools{};
    bool hasTools = false;
    /// A fork has the messages of the first conversation too, and they count once.
    bool isKnown = false;
};

std::string StampOf(int64_t seconds) { return std::format("{:%Y-%m-%dT%H:%M:%S}", std::chrono::sys_seconds(std::chrono::seconds(seconds))); }

/// Dollars for a million tokens of new input, and the part of it that reading the cache costs.
struct Listed {
    std::string_view name;
    double input, read;
};
constexpr Listed kPrices[] = {
    {"Fable 5.2", 8, 0.025}, {"Fable 5.1", 10, 0.025}, {"Fable 5", 10, 0.1},
    {"Mythos 5.2", 8, 0.025}, {"Mythos 5.1", 10, 0.025}, {"Mythos 5", 10, 0.1},
    {"Opus 5.6", kOpusInput, kRead}, {"Opus 5.5", 4, 0.05}, {"Opus 5", 5, 0.1}, {"Opus 4.8", 5, 0.1}, {"Opus 4.7", 5, 0.1}, {"Opus 4.6", 5, 0.1}, {"Opus 4.5", 5, 0.1},
    {"Sonnet 5.6", 2, 0.05}, {"Sonnet 5.5", 2, 0.05}, {"Sonnet 5", 2, 0.1}, {"Sonnet 4.6", 3, 0.1}, {"Sonnet 4.5", 3, 0.1},
    {"Haiku 5.5", 0.1, 0.1}, {"Haiku 4.5", 1, 0.1},
};
/// Haiku 5.5 costs 5 times as much for a request over this.
constexpr double kLongForHaiku = 100'000, kLongHaiku = 5;

std::string_view StampIn(std::string_view line) {
    constexpr std::string_view kStart = "\"timestamp\":\"";
    const size_t at = line.find(kStart);
    return at == std::string_view::npos ? "" : line.substr(at + kStart.size(), 19);
}

/// Claude Code writes the letter of the drive as the program that started it did, so one folder has two spellings.
std::string SmallLetters(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
    return text;
}

SpendingDays::Output KindOf(const std::string& tool) {
    if (tool == "Bash" || tool == "PowerShell") return SpendingDays::Commands;
    if (tool == "Write" || tool == "Edit" || tool == "MultiEdit" || tool == "NotebookEdit") return SpendingDays::Files;
    if (tool == "Agent" || tool == "Task" || tool == "SendMessage" || tool == "SubagentHandback") return SpendingDays::Agents;
    return SpendingDays::OtherTools;
}

/// The files are in the order of time. A place before the first line since then, without reading what is before it.
uintmax_t StartOf(std::ifstream& file, uintmax_t size, const std::string& since) {
    uintmax_t low = 0, high = size;
    std::string line;
    while (high - low > kPart) {
        const uintmax_t middle = low + (high - low) / 2;
        file.clear(), file.seekg(static_cast<std::streamoff>(middle));
        std::getline(file, line);
        std::string_view stamp;
        for (int i = 0; i < 40 && stamp.empty() && std::getline(file, line); ++i) stamp = StampIn(line);
        (!stamp.empty() && stamp < since ? low : high) = middle;
    }
    return low;
}

/// One file, whose requests are added at its end, when each is whole.
class FileReader {
public:
    void Take(std::string_view line, const std::string& since) {
        if (std::search(line.begin(), line.end(), m_counted) == line.end()) return; // the results of the tools are most of the file
        const Json record = Json::parse(line, nullptr, false);
        if (!record.is_object() || TextOf(record, "type") != "assistant") return;
        const std::string time = TextOf(record, "timestamp");
        const Json& message = PartOf(record, "message");
        const std::string id = TextOf(message, "id");
        if (time < since || id.empty()) return;
        const auto [found, isNew] = m_places.try_emplace(id, m_requests.size());
        if (isNew) m_requests.emplace_back().time = time, m_requests.back().model = NameOfModelId(TextOf(message, "model"));
        TakeUse(m_requests[found->second], PartOf(message, "usage"));
        TakeContent(m_requests[found->second], PartOf(message, "content"));
    }

    void AddTo(const std::vector<SpendingWeeks*>& places, bool isAgent, const std::string& middle, std::unordered_set<std::string>& known) {
        for (const auto& [id, place] : m_places) m_requests[place].isKnown = !known.insert(id).second;
        const Request* before = nullptr;
        for (const Request& request : m_requests) {
            if (request.context <= 0) continue;
            if (!request.isKnown)
                for (SpendingWeeks* weeks : places) Add(request.time < middle ? weeks->before : weeks->now, request, before, isAgent);
            before = &request;
        }
    }

    /// What the requests from `since` on, which count here, would cost with this model and not with their own.
    double Difference(const std::string& model, const std::string& since) const {
        double all = 0;
        for (const Request& request : m_requests)
            if (request.context > 0 && !request.isKnown && request.time >= since) all += CostOf(request, OfModel(model, request.context)) - CostOf(request, OfModel(request.model, request.context));
        return all;
    }

    /// Of all that counts here, and the model of the first request.
    double Cost() const {
        double all = 0;
        for (const Request& request : m_requests)
            if (request.context > 0 && !request.isKnown) all += CostOf(request, OfModel(request.model, request.context));
        return all;
    }
    std::string FirstModel() const {
        const auto first = std::ranges::find_if(m_requests, [](const Request& request) { return request.context > 0 && !request.isKnown; });
        return first == m_requests.end() ? "" : first->model;
    }

    bool HasSince(const std::string& since) const {
        return std::ranges::any_of(m_requests, [&](const Request& request) { return request.context > 0 && !request.isKnown && request.time >= since; });
    }

private:
    static double CostOf(const Request& request, const Model& model) {
        return (request.input + request.written * kWritten + request.writtenHour * kWrittenHour + request.read * model.read + request.output * kOutput) * model.input;
    }

    static void TakeUse(Request& request, const Json& usage) {
        const Json& steps = PartOf(usage, "iterations");
        const Json one = Json::array({usage});
        request.input = request.read = request.written = request.writtenHour = 0;
        for (const Json& step : steps.is_array() && !steps.empty() ? steps : one) {
            const double hour = NumberOf(PartOf(step, "cache_creation"), "ephemeral_1h_input_tokens"), written = NumberOf(step, "cache_creation_input_tokens");
            const double input = NumberOf(step, "input_tokens"), read = NumberOf(step, "cache_read_input_tokens");
            request.input += input, request.read += read, request.writtenHour += hour, request.written += written - hour;
            request.context = input + read + written; // of the last step
        }
        request.output = std::max(request.output, NumberOf(usage, "output_tokens"));
        request.thinking = std::max(request.thinking, NumberOf(PartOf(usage, "output_tokens_details"), "thinking_tokens"));
    }

    static void TakeContent(Request& request, const Json& content) {
        if (!content.is_array()) return;
        for (const Json& part : content) {
            const std::string type = TextOf(part, "type");
            if (type == "text") request.text += static_cast<double>(TextOf(part, "text").size());
            if (type != "tool_use") continue;
            request.tools[KindOf(TextOf(part, "name"))] += static_cast<double>(OneLine(PartOf(part, "input")).size());
            request.hasTools = true;
        }
    }

    static void Add(SpendingDays& days, const Request& request, const Request* before, bool isAgent) {
        const Model model = OfModel(request.model, request.context);
        const double written = (request.written * kWritten + request.writtenHour * kWrittenHour) * model.input, wrote = request.written + request.writtenHour;
        const double read = request.read * model.read * model.input, output = request.output * kOutput * model.input;
        const double cost = CostOf(request, model);
        ++days.requests;
        days.cost += cost, days.written += written, days.read += read, days.output += output;
        auto own = std::ranges::find(days.models, request.model, &SpendingModel::name);
        if (own == days.models.end()) own = days.models.insert(own, {.name = request.model, .isKnown = model.isKnown});
        own->cost += cost, own->input += request.input + wrote, own->read += request.read, own->output += request.output;
        days.bySize[request.context < 100'000 ? 0 : request.context < 200'000 ? 1 : 2] += cost;
        double lost = 0;
        if (before && request.context >= before->context * kShorter) {
            const double grown = std::max(0.0, request.context - before->context);
            if (wrote > std::max(kLeastLost, grown + kLostShare * before->context)) lost = wrote - grown;
        }
        if (lost > 0) days.again += lost * written / wrote, ++days.lost;
        if (isAgent) {
            days.agents += cost, own->agents += cost;
            if (request.writtenHour <= 0) days.hourCache += ((request.written - lost) * (kWrittenHour - kWritten) - lost * (kWritten - model.read)) * model.input;
        }
        double letters = request.text;
        for (const double each : request.tools) letters += each;
        const double rest = std::max(0.0, request.output - request.thinking);
        days.outputs[SpendingDays::Thinking] += request.thinking;
        if (letters <= 0) return;
        for (size_t i = 0; i < request.tools.size(); ++i) days.outputs[i] += rest * request.tools[i] / letters;
        days.outputs[request.hasTools ? SpendingDays::BetweenSteps : SpendingDays::Answers] += rest * request.text / letters;
    }

    std::vector<Request> m_requests;
    std::unordered_map<std::string, size_t> m_places;
    /// It jumps over the text between. Not static, for the window can close while a thread reads.
    std::boyer_moore_horspool_searcher<std::string_view::iterator> m_counted{kCounted.begin(), kCounted.end()};
};

struct Found {
    fs::path path;
    uintmax_t size = 0;
    bool isOfProject = false;
    bool isAgent = false;
};

std::vector<Found> FilesSince(const std::vector<fs::path>& accounts, const fs::path& project, int64_t since) {
    std::vector<Found> files;
    const std::string own = SmallLetters(ProjectName(project));
    const auto oldest = fs::file_time_type::clock::now() - std::chrono::seconds(Now() - since);
    for (const fs::path& account : accounts) {
        std::error_code problem;
        const fs::path root = LongPath(account / "projects");
        for (fs::recursive_directory_iterator each(root, fs::directory_options::skip_permission_denied, problem), end; !problem && each != end; each.increment(problem)) {
            std::error_code gone; // a file can go away meanwhile
            if (each->path().extension() != ".jsonl" || !each->is_regular_file(gone) || each->last_write_time(gone) < oldest || gone) continue;
            const fs::path inside = each->path().lexically_relative(root);
            const bool isAgent = std::ranges::any_of(inside, [](const fs::path& part) { return part == "subagents"; });
            files.push_back({each->path(), each->file_size(gone), SmallLetters(PathText(*inside.begin())) == own, isAgent});
        }
    }
    // The first conversation before its forks, by the time of its first line, would need a look into each. The larger one is near to that.
    std::ranges::sort(files, [](const Found& a, const Found& b) { return a.size > b.size; });
    return files;
}

void ReadFile(const Found& found, const std::string& since, FileReader& reader, SpendingProgress& progress) {
    std::vector<char> buffer(kBuffer); // without it Windows is asked for each 4 KB
    std::ifstream file;
    file.rdbuf()->pubsetbuf(buffer.data(), static_cast<std::streamsize>(buffer.size()));
    file.open(found.path, std::ios::binary);
    if (!file) return void(progress.read += found.size);
    const uintmax_t start = StartOf(file, found.size, since);
    progress.read += start;
    file.clear(), file.seekg(static_cast<std::streamoff>(start));
    std::string text;
    size_t kept = 0;
    // The first line can be a part of one, and it is no JSON then.
    for (uintmax_t left = found.size - start; left > 0;) {
        const size_t part = static_cast<size_t>(std::min<uintmax_t>(left, kPart));
        text.resize(kept + part);
        file.read(text.data() + kept, static_cast<std::streamsize>(part));
        const size_t got = static_cast<size_t>(std::max<std::streamsize>(file.gcount(), 0));
        text.resize(kept + got);
        size_t from = 0;
        for (size_t end = text.find('\n', kept); end != std::string::npos; end = text.find('\n', from)) reader.Take(std::string_view(text).substr(from, end - from), since), from = end + 1;
        text.erase(0, from), kept = text.size();
        progress.read += part, left -= part;
        if (got < part) break;
    }
}

/// Each file by itself, in several threads that come after the window.
std::vector<FileReader> ReadFiles(const std::vector<Found>& files, const std::string& since, SpendingProgress& progress) {
    std::vector<FileReader> readers(files.size());
    std::atomic<size_t> next = 0;
    std::vector<std::jthread> threads;
    for (unsigned i = 0; i < std::clamp(std::thread::hardware_concurrency() / 4, 1u, kMostReaders); ++i)
        threads.emplace_back([&] {
#ifdef _WIN32
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
            for (size_t at = next++; at < files.size(); at = next++) ReadFile(files[at], since, readers[at], progress);
        });
    threads.clear(); // waits for them
    return readers;
}

/// An agent as python/nexteditor_model.py counted it.
struct Piece {
    std::string time, model;
    /// The call of the agent whose work this one began again.
    std::string of;
    WorkLine line;
    bool hasEnded = false, isAccepted = false, isOfProject = false;
};

/// What the table of models chose, by the id of the call that started the agent, and how the agents ended.
struct Counts {
    std::unordered_map<std::string, Json> choices;
    std::unordered_map<std::string, Piece> pieces;
    /// The calls in the order of time.
    std::vector<std::string> calls;
};

Counts CountsOf(const fs::path& path, const std::string& since) {
    Counts counts;
    std::ifstream file(path);
    for (std::string text; std::getline(file, text);) {
        const Json line = Json::parse(text, nullptr, false);
        if (!line.is_object() || TextOf(line, "time") < since) continue;
        const std::string call = TextOf(line, "call"), kind = TextOf(line, "kind"), ended = TextOf(line, "ended");
        const auto [found, isNew] = counts.pieces.try_emplace(call);
        Piece& piece = found->second;
        if (isNew) counts.calls.push_back(call);
        if (!kind.empty()) {
            counts.choices.insert_or_assign(call, line);
            piece.time = TextOf(line, "time"), piece.of = TextOf(line, "of"), piece.line.kind = line.contains("work") ? TextOf(line, "work") : kind;
        }
        if (!ended.empty()) piece.hasEnded = true, piece.isAccepted = ended == "done";
        if (FlagOf(line, "back")) piece.isAccepted = false;
        if (ended == "failed" || FlagOf(line, "back")) piece.line.back = 1;
        if (line.contains("up")) piece.line.failedTwice = 1;
        if (FlagOf(line, "raised")) piece.line.wentUp = 1;
    }
    return counts;
}

/// The call of the agent that the file is of. Claude Code keeps it in a small file beside its messages.
std::string CallOf(const Found& agent) {
    std::ifstream file(fs::path(agent.path).replace_extension(".meta.json"));
    return TextOf(Json::parse(file, nullptr, false), "toolUseId");
}

/// Dollars for new input, to order the models of one kind of work.
double PriceOf(const std::string& model) { return OfModel(model, 0).input; }

/// An agent that began a work again goes to the first one of it, and then each piece to its week.
void AddWork(Counts& counts, Spending& spending, const std::string& middle) {
    std::vector<const Piece*> firsts;
    for (const std::string& call : counts.calls) {
        Piece& piece = counts.pieces[call];
        const auto first = counts.pieces.find(piece.of);
        if (first == counts.pieces.end() || &first->second == &piece || first->second.line.kind.empty()) {
            if (!piece.line.kind.empty()) firsts.push_back(&piece);
            continue;
        }
        Piece& whole = first->second;
        whole.hasEnded = piece.hasEnded, whole.isAccepted = piece.isAccepted;
        whole.line.back = 1, whole.line.cost += piece.line.cost;
        whole.line.failedTwice |= piece.line.failedTwice, whole.line.wentUp |= piece.line.wentUp;
    }
    for (const Piece* piece : firsts) {
        if (!piece->hasEnded || piece->model.empty()) continue;
        WorkLine line = piece->line;
        line.model = piece->model, line.pieces = 1, line.accepted = piece->isAccepted;
        for (SpendingWeeks* weeks : {&spending.all, &spending.project}) {
            if (weeks == &spending.project && !piece->isOfProject) continue;
            std::vector<WorkLine>& work = (piece->time < middle ? weeks->before : weeks->now).work;
            const auto own = std::ranges::find_if(work, [&](const WorkLine& each) { return each.kind == line.kind && each.model == line.model; });
            if (own == work.end()) work.push_back(line);
            else own->Add(line);
        }
    }
    for (SpendingDays* days : {&spending.all.now, &spending.all.before, &spending.project.now, &spending.project.before})
        std::ranges::sort(days->work, [](const WorkLine& a, const WorkLine& b) { return a.kind != b.kind ? a.kind < b.kind : PriceOf(a.model) != PriceOf(b.model) ? PriceOf(a.model) > PriceOf(b.model) : a.model < b.model; });
}

/// The newest model of a family, such as "Haiku 5.5" for "haiku".
std::string NewestOf(const std::string& family) {
    const auto found = std::ranges::find_if(kPrices, [&](const Listed& each) { return !family.empty() && SmallLetters(std::string(each.name)).starts_with(family); });
    return found == std::end(kPrices) ? "" : std::string(found->name);
}

/// Adds an agent to what the table chose, and what it cost to its piece of work.
void AddChoice(Counts& counts, const Found& agent, const FileReader& reader, const std::string& since, const std::vector<SpendingWeeks*>& places) {
    const std::string call = CallOf(agent);
    const auto found = counts.choices.find(call);
    if (found == counts.choices.end()) return;
    Piece& piece = counts.pieces[call];
    piece.line.cost = reader.Cost(), piece.model = reader.FirstModel(), piece.isOfProject = agent.isOfProject;
    if (!reader.HasSince(since)) return;
    const Json& choice = found->second;
    const std::string kind = TextOf(choice, "kind"), model = NewestOf(TextOf(choice, "to")), from = NewestOf(TextOf(choice, "from"));
    const bool isChanged = FlagOf(choice, "changed");
    for (SpendingWeeks* weeks : places) {
        ++weeks->now.looked;
        if (model.empty() || from.empty()) continue;
        std::vector<TableLine>& table = weeks->now.table;
        auto line = std::ranges::find_if(table, [&](const TableLine& each) { return each.kind == kind && each.model == model; });
        if (line == table.end()) line = table.insert(line, {.kind = kind, .model = model});
        ++line->agents, line->changed += isChanged;
        if (isChanged) line->saved += reader.Difference(from, since);
        else line->saves -= reader.Difference(model, since);
    }
}

} // namespace

price::Model price::OfModel(std::string_view name, double context) {
    const auto found = std::ranges::find(kPrices, name, &Listed::name);
    if (found == std::end(kPrices)) return {};
    return {found->input / kOpusInput * (name == "Haiku 5.5" && context > kLongForHaiku ? kLongHaiku : 1), found->read, true};
}

std::string NameOfModelId(std::string_view id) {
    constexpr std::string_view kCompany = "claude-";
    if (!id.starts_with(kCompany)) return id.empty() ? "Not named" : std::string(id);
    std::string family, version;
    for (const auto each : id.substr(kCompany.size(), id.find('[') - kCompany.size()) | std::views::split('-')) {
        const std::string_view part(each.begin(), each.end());
        const bool isNumber = !part.empty() && std::ranges::all_of(part, [](unsigned char letter) { return std::isdigit(letter) != 0; });
        if (isNumber && part.size() > 2) break; // the day it was made
        std::string& text = isNumber ? version : family;
        (text += text.empty() ? "" : isNumber ? "." : " ") += part;
    }
    if (family.empty()) return std::string(id);
    family[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(family[0])));
    return version.empty() ? family : family + " " + version;
}

void WorkLine::Add(const WorkLine& other) {
    pieces += other.pieces, accepted += other.accepted, back += other.back, failedTwice += other.failedTwice, wentUp += other.wentUp, cost += other.cost;
}

WorkVerdict JudgeWork(const SpendingWeeks& weeks, const std::string& kind, const std::string& model) {
    WorkVerdict verdict;
    for (const SpendingDays* days : {&weeks.before, &weeks.now})
        for (const WorkLine& each : days->work)
            if (each.kind == kind && each.model.starts_with(model)) verdict.smaller.kind = kind, verdict.smaller.model = each.model, verdict.smaller.Add(each);
    if (verdict.smaller.pieces == 0) return verdict;
    for (const SpendingDays* days : {&weeks.before, &weeks.now})
        for (const WorkLine& each : days->work)
            if (each.kind == kind && PriceOf(each.model) > PriceOf(verdict.smaller.model)) verdict.dearer.Add(each);
    const WorkLine &smaller = verdict.smaller, &dearer = verdict.dearer;
    verdict.isJudged = smaller.pieces >= kEnoughWork && dearer.pieces >= kLeastBeside;
    verdict.isPoor = verdict.isJudged && dearer.accepted > 0 && (smaller.accepted == 0 || smaller.Dollars() > dearer.Dollars() || smaller.BackShare() > dearer.BackShare() + kMoreBack);
    return verdict;
}

Spending ReadSpending(const std::vector<fs::path>& accounts, const fs::path& project, const fs::path& counts, int64_t now, SpendingProgress& progress) {
    Spending spending;
    const std::string since = StampOf(now - 2 * kWeek), middle = StampOf(now - kWeek);
    const std::vector<Found> files = FilesSince(accounts, project, now - 2 * kWeek);
    for (const Found& each : files) progress.all += each.size;
    std::unordered_set<std::string> known;
    std::vector<FileReader> readers = ReadFiles(files, since, progress);
    Counts counted = CountsOf(counts, since);
    for (size_t i = 0; i < files.size(); ++i) {
        std::vector<SpendingWeeks*> places = {&spending.all};
        if (files[i].isOfProject) places.push_back(&spending.project);
        readers[i].AddTo(places, files[i].isAgent, middle, known);
        if (files[i].isAgent && !counted.choices.empty()) AddChoice(counted, files[i], readers[i], middle, places);
        ++spending.files;
    }
    AddWork(counted, spending, middle);
    for (SpendingDays* days : {&spending.all.now, &spending.all.before, &spending.project.now, &spending.project.before}) std::ranges::sort(days->models, std::greater(), &SpendingModel::cost);
    return spending;
}

} // namespace next
