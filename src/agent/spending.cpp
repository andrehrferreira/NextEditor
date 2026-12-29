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
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <windows.h>

namespace next {
namespace {

namespace fs = std::filesystem;

constexpr double kWritten = 1.25, kWrittenHour = 2, kRead = 0.05, kOutput = 5;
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

/// One request to the model.
struct Request {
    std::string time;
    double input = 0, read = 0, written = 0, writtenHour = 0, context = 0, output = 0, thinking = 0;
    /// Letters of the text, and of what each kind of tool was given.
    double text = 0;
    std::array<double, SpendingDays::OutputCount> tools{};
    bool hasTools = false;
    /// A fork has the messages of the first conversation too, and they count once.
    bool isKnown = false;
};

std::string StampOf(int64_t seconds) { return std::format("{:%Y-%m-%dT%H:%M:%S}", std::chrono::sys_seconds(std::chrono::seconds(seconds))); }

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
        if (isNew) m_requests.emplace_back().time = time;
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

private:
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
        const double written = request.written * kWritten + request.writtenHour * kWrittenHour, wrote = request.written + request.writtenHour;
        const double cost = request.input + written + request.read * kRead + request.output * kOutput;
        ++days.requests;
        days.cost += cost, days.written += written, days.read += request.read * kRead, days.output += request.output * kOutput;
        days.bySize[request.context < 100'000 ? 0 : request.context < 200'000 ? 1 : 2] += cost;
        double lost = 0;
        if (before && request.context >= before->context * kShorter) {
            const double grown = std::max(0.0, request.context - before->context);
            if (wrote > std::max(kLeastLost, grown + kLostShare * before->context)) lost = wrote - grown;
        }
        if (lost > 0) days.again += lost * written / wrote, ++days.lost;
        if (isAgent) {
            days.agents += cost;
            if (request.writtenHour <= 0) days.hourCache += (request.written - lost) * (kWrittenHour - kWritten) - lost * (kWritten - kRead);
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
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            for (size_t at = next++; at < files.size(); at = next++) ReadFile(files[at], since, readers[at], progress);
        });
    threads.clear(); // waits for them
    return readers;
}

} // namespace

Spending ReadSpending(const std::vector<fs::path>& accounts, const fs::path& project, int64_t now, SpendingProgress& progress) {
    Spending spending;
    const std::string since = StampOf(now - 2 * kWeek), middle = StampOf(now - kWeek);
    const std::vector<Found> files = FilesSince(accounts, project, now - 2 * kWeek);
    for (const Found& each : files) progress.all += each.size;
    std::unordered_set<std::string> known;
    std::vector<FileReader> readers = ReadFiles(files, since, progress);
    for (size_t i = 0; i < files.size(); ++i) {
        std::vector<SpendingWeeks*> places = {&spending.all};
        if (files[i].isOfProject) places.push_back(&spending.project);
        readers[i].AddTo(places, files[i].isAgent, middle, known);
        ++spending.files;
    }
    return spending;
}

} // namespace next
