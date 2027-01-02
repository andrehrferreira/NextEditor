#include "nexthost/services/lent_work.h"
#include "nexthost/services/file_kinds.h"
#include "nexthost/services/project_files.h"
#include "nexthost/services/questions.h"
#include "nexthost/services/work_checks.h"
#include "platform/json_text.h"
#include <algorithm>
#include <format>
#include <stdexcept>
#include <vector>

namespace next::services {
namespace {

constexpr size_t kLongestName = 1000;

/// The members that the file of a kind can have.
std::vector<std::string_view> MembersOf(Kind kind) {
    switch (kind) {
    case Kind::Image:
    case Kind::Model3d: return {"prompt", "size", "format", "count"};
    case Kind::Speech: return {"prompt", "format", "voice", "count"};
    case Kind::Sound: return {"prompt", "format", "seconds", "count"};
    case Kind::Chat: return {"prompt", "files", "messages", "mostWritten"};
    case Kind::Judge: return {"prompt", "files", "questions", "options", "levels"};
    }
    return {};
}

/// Throws for a member that is not one of these.
void CheckMembers(const Json& json, const std::vector<std::string_view>& members) {
    if (!json.is_object()) throw std::runtime_error("The work cannot be read");
    for (const auto& [name, value] : json.items())
        if (!std::ranges::contains(members, name)) throw std::runtime_error("The work has something in it that is not known here");
}

[[noreturn]] void Wrong(const char* name) { throw std::runtime_error(std::format("`{}` of the work cannot be read", name)); }

std::string TextOf(const Json& json, const char* name) {
    const auto found = json.find(name);
    if (found == json.end()) return {};
    if (!found->is_string()) Wrong(name);
    return found->get<std::string>();
}

double NumberOf(const Json& json, const char* name, double usual) {
    const auto found = json.find(name);
    if (found == json.end()) return usual;
    if (!found->is_number()) Wrong(name);
    return found->get<double>();
}

/// A whole number from `least` to `most`. It is compared before it is cut to an int.
int WholeOf(const Json& json, const char* name, int usual, int least, int most) {
    const auto found = json.find(name);
    if (found == json.end()) return usual;
    if (!found->is_number_integer()) Wrong(name);
    const double number = found->get<double>();
    if (number < least || number > most) throw std::runtime_error(std::format("`{}` of the work goes from {} to {}", name, least, most));
    return static_cast<int>(number);
}

const Json& ListOf(const Json& json, const char* name) {
    static const Json none = Json::array();
    const auto found = json.find(name);
    if (found == json.end()) return none;
    if (!found->is_array()) Wrong(name);
    return *found;
}

std::vector<std::string> TextsOf(const Json& json, const char* name) {
    std::vector<std::string> texts;
    for (const Json& each : ListOf(json, name)) {
        if (!each.is_string()) Wrong(name);
        texts.push_back(each.get<std::string>());
    }
    return texts;
}

/// The words of the files and of the messages count with those of the question. Each text is looked at by itself, because a key that
/// touches the word before it is not found.
void CheckTexts(const Work& work) {
    size_t bytes = 0;
    const auto look = [&](const std::string& text) { CheckWords(text), bytes += text.size(); };
    look(work.prompt);
    for (const std::vector<std::string>* list : {&work.questions, &work.options, &work.levels}) std::ranges::for_each(*list, look);
    for (const Work::File& file : work.files) {
        if (file.name.empty() || file.name.size() > kLongestName) Wrong("files");
        CheckWords(file.name);
        look(file.text);
    }
    for (const Work::Message& message : work.messages) look(message.text);
    if (bytes > kMostText) throw std::runtime_error(std::format("The text is longer than {} KB", kMostText >> 10));
}

} // namespace

std::string WriteWork(const Work& work, int count) {
    Json json = Json::object();
    const auto put = [&](const char* name, Json value) {
        if (std::ranges::contains(MembersOf(work.kind), name)) json[name] = std::move(value);
    };
    Json files = Json::array(), messages = Json::array();
    for (const Work::File& file : work.files) files.push_back({{"name", file.name}, {"text", file.text}});
    for (const Work::Message& message : work.messages) messages.push_back({{"role", message.role}, {"text", message.text}});
    put("prompt", work.prompt), put("size", work.size), put("format", work.format), put("voice", work.voice), put("seconds", work.seconds), put("count", count);
    put("files", std::move(files)), put("questions", work.questions), put("options", work.options), put("levels", work.levels);
    put("messages", std::move(messages)), put("mostWritten", work.mostWritten);
    return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

LentWork ReadWork(std::string_view bytes, Kind kind, size_t pictures) {
    if (bytes.size() > kMostWorkFile) throw std::runtime_error("The work is too large");
    const Json json = Json::parse(bytes, nullptr, false);
    CheckMembers(json, MembersOf(kind));
    LentWork read{.work = {.kind = kind, .prompt = TextOf(json, "prompt"), .size = TextOf(json, "size"), .format = TextOf(json, "format"), .voice = TextOf(json, "voice"), .seconds = NumberOf(json, "seconds", 0)}};
    Work& work = read.work;
    if (pictures && kind != Kind::Image && kind != Kind::Model3d) throw std::runtime_error("This kind of work takes no pictures");
    if (!IsAnswer(kind)) {
        read.count = WholeOf(json, "count", 1, 1, 1000);
        CheckMaking(work, pictures, read.count);
        if (!Makes(kind, work.format)) throw std::runtime_error(std::format("It can make {}", EndsOf(kind)));
        CheckTexts(work);
        return read;
    }
    for (const Json& each : ListOf(json, "files")) {
        CheckMembers(each, {"name", "text"});
        work.files.push_back({.name = TextOf(each, "name"), .text = TextOf(each, "text")});
    }
    for (const Json& each : ListOf(json, "messages")) {
        CheckMembers(each, {"role", "text"});
        work.messages.push_back({.role = TextOf(each, "role"), .text = TextOf(each, "text")});
        if (const std::string& role = work.messages.back().role; role != "system" && role != "user" && role != "assistant") Wrong("messages");
    }
    work.questions = TextsOf(json, "questions"), work.options = TextsOf(json, "options"), work.levels = TextsOf(json, "levels");
    work.mostWritten = WholeOf(json, "mostWritten", 0, 0, kMostWritten);
    if (work.messages.empty()) CheckAsking(work, work.files.size());
    else if (!work.prompt.empty() || !work.files.empty()) throw std::runtime_error("The work has a question or messages, not both");
    if (kind == Kind::Judge) read.count = static_cast<int>(work.questions.size());
    CheckTexts(work);
    return read;
}

} // namespace next::services
