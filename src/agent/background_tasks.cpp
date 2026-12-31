#include "agent/background_tasks.h"
#include "agent/claude_link.h"
#include "agent/timeline.h"
#include "platform/files.h"
#include <algorithm>
#include <charconv>
#include <filesystem>
#include <format>
#include <fstream>
#include <imgui.h>
#include <ranges>
#include <utility>

namespace next {
namespace {

using State = BackgroundTask::State;

/// One that ended stays this long in the list, in seconds.
constexpr int64_t kSeenFor = 20;
constexpr int64_t kLookEvery = 5;
/// Some commands write only at their end, so after this long the person is told that it is silent.
constexpr int64_t kQuietAfter = 120;
constexpr std::streamoff kEndOfOutput = 32 * 1024;
constexpr std::string_view kWritesTo = "Output is being written to: ";

bool IsAgentKind(const std::string& kind) { return kind == "local_agent" || kind == "local_workflow" || kind == "in_process_teammate" || kind == "remote_agent"; }

/// From "... failed with exit code 3" and "... completed (exit code 0)". The words in front of it are of Claude, so the last one counts.
std::optional<int> ExitCodeIn(const std::string& summary) {
    constexpr std::string_view kCode = "exit code ";
    const size_t at = summary.rfind(kCode);
    if (at == std::string::npos) return {};
    int code = 0;
    const char* from = summary.data() + at + kCode.size();
    return std::from_chars(from, summary.data() + summary.size(), code).ec == std::errc() ? std::optional(code) : std::nullopt;
}

/// The path in the result of the tool, only if it is the file of this task.
std::string FileIn(const std::string& answer, const std::string& task) {
    const size_t at = answer.find(kWritesTo);
    if (at == std::string::npos) return "";
    const std::string end = task + ".output";
    const size_t from = at + kWritesTo.size(), to = answer.find(end, from);
    return to == std::string::npos || answer.substr(from, to - from).contains('\n') ? "" : answer.substr(from, to - from) + end;
}

/// "ambient" is for one that only watches, and nobody waits for it.
void TakeOwner(BackgroundTask& task, const Json& told) {
    if (const std::string owner = TextOf(told, "parent_task_id"); !owner.empty() && !FlagOf(told, "ambient")) task.owner = owner;
}

} // namespace

const BackgroundTask* BackgroundTasks::Find(const std::string& id) const {
    const auto found = std::ranges::find(m_tasks, id, &BackgroundTask::id);
    return found == m_tasks.end() ? nullptr : &*found;
}

BackgroundTask& BackgroundTasks::Get(const std::string& id, int64_t now) {
    const auto found = std::ranges::find(m_tasks, id, &BackgroundTask::id);
    if (found != m_tasks.end()) return *found;
    BackgroundTask& made = m_tasks.emplace_back();
    made.id = id, made.started = made.wrote = now;
    return made;
}

void BackgroundTasks::End(BackgroundTask& task, const std::string& status, int64_t now) {
    const bool isStopped = status == "stopped" || status == "killed" || (task.isStopping && status != "completed"); // one that is stopped can say that it failed
    task.state = isStopped ? State::Stopped : status == "failed" ? State::Failed : status == "ended" ? State::Ended : State::Done;
    if (!task.ended) task.ended = now;
}

void BackgroundTasks::Take(const Json& message, const FindTool& find, int64_t now) {
    const std::string type = TextOf(message, "type"), subtype = TextOf(message, "subtype");
    if (type == "user") { // the result says that the command went to the background, and where it writes
        const Json& details = PartOf(message, "tool_use_result");
        const std::string id = TextOf(details, "backgroundTaskId");
        if (id.empty()) return;
        for (const Json& part : PartOf(PartOf(message, "message"), "content")) {
            if (TextOf(part, "type") != "tool_result") continue;
            BackgroundTask& task = Get(id, now);
            task.isBackground = true, task.tool = TextOf(part, "tool_use_id");
            if (const std::string file = FileIn(AnswerText(PartOf(part, "content")), id); !file.empty()) task.file = file;
            if (const ToolUse* tool = find(task.tool); tool && task.about.empty()) task.about = TextOf(tool->input, "description");
        }
        return;
    }
    if (type != "system") return;
    if (subtype == "background_tasks_changed") { // all that live now
        const Json& tasks = PartOf(message, "tasks");
        if (!tasks.is_array()) return;
        for (const Json& each : tasks) {
            const std::string id = TextOf(each, "task_id"), kind = TextOf(each, "task_type");
            if (id.empty() || kind.empty() || IsAgentKind(kind) || m_hidden.contains(id)) continue;
            BackgroundTask& task = Get(id, now);
            task.isBackground = true;
            if (task.about.empty()) task.about = TextOf(each, "description");
            TakeOwner(task, each);
        }
        for (BackgroundTask& task : m_tasks)
            if (task.isBackground && !task.ended && std::ranges::none_of(tasks, [&](const Json& each) { return TextOf(each, "task_id") == task.id; })) End(task, "", now);
        return;
    }
    if (!subtype.starts_with("task_")) return;
    const std::string id = TextOf(message, "task_id");
    if (id.empty() || m_hidden.contains(id)) return;
    const Json& patch = PartOf(message, "patch");
    if (subtype == "task_started") {
        const std::string kind = TextOf(message, "task_type"), caller = TextOf(message, "tool_use_id");
        const ToolUse* tool = find(caller);
        if (kind.empty() ? !tool || IsOfAgent(*tool) : IsAgentKind(kind)) return;
        if (FlagOf(message, "skip_transcript")) return void(m_hidden.insert(id));
        BackgroundTask& task = Get(id, now);
        task.tool = caller, task.canStop = !FlagOf(message, "cannot_stop");
        const std::string about = tool ? TextOf(tool->input, "description") : "";
        task.about = about.empty() ? TextOf(message, "description") : about;
        TakeOwner(task, message);
        task.isBackground |= FlagOf(message, "is_backgrounded") || (tool && FlagOf(tool->input, "run_in_background"));
    }
    if (!Find(id)) return; // an agent
    BackgroundTask& task = Get(id, now);
    task.isBackground |= FlagOf(patch, "is_backgrounded");
    const std::string told = TextOf(message, "status"), status = told.empty() ? TextOf(patch, "status") : told;
    if (const std::string file = TextOf(message, "output_file"); !file.empty()) task.file = file;
    if (subtype != "task_notification" && status != "completed" && status != "failed" && status != "killed") return;
    if (!task.isBackground) return void(std::erase_if(m_tasks, [&](const BackgroundTask& each) { return each.id == id; }));
    End(task, status, now);
    if (const std::optional<int> code = ExitCodeIn(TextOf(message, "summary"))) task.exitCode = code;
}

std::vector<BackgroundTask> BackgroundTasks::Update(int64_t now) {
    if (now - m_looked >= kLookEvery) {
        m_looked = now;
        for (BackgroundTask& task : m_tasks) {
            if (task.ended || !task.isBackground || task.file.empty()) continue;
            std::error_code problem;
            const uintmax_t size = std::filesystem::file_size(PathFrom(task.file), problem);
            if (!problem && size != task.size) task.size = size, task.wrote = now;
        }
    }
    // How it ended can come a moment after that it ended, so the work gets it when the row goes away.
    std::vector<BackgroundTask> ends;
    for (const BackgroundTask& task : m_tasks)
        if (task.ended && now - *task.ended >= kSeenFor) ends.push_back(task);
    std::erase_if(m_tasks, [&](const BackgroundTask& task) { return task.ended && now - *task.ended >= kSeenFor; });
    return ends;
}

void BackgroundTasks::SetStopping(const std::string& id, bool isStopping) {
    if (const auto found = std::ranges::find(m_tasks, id, &BackgroundTask::id); found != m_tasks.end()) found->isStopping = isStopping;
}

std::vector<const BackgroundTask*> BackgroundTasks::Shown() const {
    std::vector<const BackgroundTask*> shown;
    for (const BackgroundTask& task : m_tasks)
        if (task.isBackground) shown.push_back(&task);
    return shown;
}

size_t BackgroundTasks::Working() const {
    return static_cast<size_t>(std::ranges::count_if(m_tasks, [](const BackgroundTask& task) { return task.isBackground && !task.ended; }));
}

const BackgroundTask* BackgroundTasks::WorkOf(const std::string& agent) const {
    const auto found = std::ranges::find_if(m_tasks, [&](const BackgroundTask& task) { return task.isBackground && !task.ended && !agent.empty() && task.owner == agent; });
    return found == m_tasks.end() ? nullptr : &*found;
}

int64_t TaskClock() { return static_cast<int64_t>(ImGui::GetTime()); }
int64_t SecondsOf(const BackgroundTask& task) { return std::max<int64_t>(0, task.ended.value_or(TaskClock()) - task.started); }

std::string LongText(int64_t seconds) {
    if (seconds >= 3600) return std::format("{}h {}m", seconds / 3600, seconds / 60 % 60);
    return seconds >= 60 ? std::format("{}m {}s", seconds / 60, seconds % 60) : std::format("{}s", seconds);
}

std::string StateText(const BackgroundTask& task) {
    const std::string code = task.exitCode ? std::format(" with exit code {}", *task.exitCode) : "";
    if (task.state == State::Failed) return "Failed" + code;
    if (task.state == State::Stopped) return "Stopped";
    if (task.state == State::Ended) return "Ended";
    if (task.state == State::Done) return "Done" + code;
    if (!task.canStop) return "In the background";
    if (task.isStopping) return "Stopping...";
    const int64_t quiet = TaskClock() - task.wrote;
    return !task.file.empty() && quiet >= kQuietAfter ? std::format("No output for {} min", quiet / 60) : "Working";
}

std::string EndText(const BackgroundTask& task) { return (task.about.empty() ? "A command" : "\"" + task.about + "\"") + " in the background: " + StateText(task) + ", after " + LongText(SecondsOf(task)); }

std::string BackgroundText(size_t count) { return count ? std::format("{} running in the background", count) : ""; }

std::string EndOfOutput(const std::string& file) {
    std::ifstream in(PathFrom(file), std::ios::binary | std::ios::ate);
    if (!in) return "";
    const std::streamoff size = in.tellg(), from = std::max<std::streamoff>(0, size - kEndOfOutput);
    std::string text(static_cast<size_t>(size - from), '\0');
    in.seekg(from);
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<size_t>(std::max<std::streamsize>(0, in.gcount())));
    if (const size_t line = from ? text.find('\n') : std::string::npos; line != std::string::npos) text.erase(0, line + 1);
    std::string shown;
    for (const auto part : std::views::split(text, '\n')) { // a line that a program writes again and again, such as a progress, is there as it is now
        std::string_view line(part.begin(), part.end());
        if (line.ends_with('\r')) line.remove_suffix(1);
        shown.append(line.substr(line.rfind('\r') + 1)) += '\n';
    }
    shown.erase(shown.find_last_not_of('\n') + 1);
    return AnswerText(Json(std::move(shown))); // without the codes that colour a terminal
}

} // namespace next
